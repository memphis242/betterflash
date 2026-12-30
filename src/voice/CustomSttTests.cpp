#include "CustomSttTests.h"

#include "VoiceAudio.h"
#include "VoiceWorker.h"
#include "TranscriptCorrector.h"

#include <QAudioFormat>
#include <QAudioSource>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMediaDevices>
#include <QMetaType>
#include <QRegularExpression>
#include <QSettings>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QUuid>
#include <QtEndian>
#include <algorithm>
#include <cmath>

namespace {
constexpr qsizetype MaxRecordingBytes = VoiceUtteranceBuffer::MaxBytes;
constexpr qsizetype MaxSourceBytes = 64 * 1024 * 1024;
constexpr int MaxEntries = 5;
static_assert(MaxRecordingBytes % 2 == 0);
static_assert(MaxSourceBytes >= MaxRecordingBytes);

bool managedDestination(const QString &directory, const QString &path) {
    const QFileInfo rootInfo(directory);
    const QFileInfo candidateInfo(path);
    const QString root = rootInfo.canonicalFilePath();
    static const QRegularExpression fileName(QStringLiteral(R"(^[0-9a-f]{8}-[0-9a-f]{4}-[1-5][0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}\.wav$)"));
    return !root.isEmpty() && rootInfo.isDir() && !candidateInfo.isSymLink()
        && path == QDir(directory).absoluteFilePath(candidateInfo.fileName())
        && QFileInfo(candidateInfo.absolutePath()).canonicalFilePath() == root
        && fileName.match(candidateInfo.fileName()).hasMatch();
}

bool managedPath(const QString &directory, const QString &path) {
    const QFileInfo rootInfo(QDir::cleanPath(directory));
    const QFileInfo candidateInfo(QDir::cleanPath(path));
    const QString root = rootInfo.canonicalFilePath() + QDir::separator();
    const QString candidate = candidateInfo.canonicalFilePath();
    static const QRegularExpression fileName(QStringLiteral(R"(^[0-9a-f]{8}-[0-9a-f]{4}-[1-5][0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}\.wav$)"));
    return !root.isEmpty() && !candidate.isEmpty() && candidateInfo.isFile() && !candidateInfo.isSymLink()
        && candidate.startsWith(root) && fileName.match(candidateInfo.fileName()).hasMatch();
}

bool canonicalRecording(const QByteArray &wave, double *duration) {
    const qsizetype pcmSize = wave.size() - 44;
    if (pcmSize < VoiceUtteranceBuffer::FrameBytes || pcmSize > MaxRecordingBytes || pcmSize % 2 != 0)
        return false;
    const QByteArrayView pcm = QByteArrayView(wave).sliced(44);
    if (voiceWav(pcm) != wave) return false;
    if (duration) *duration = static_cast<double>(pcmSize) / (VoiceUtteranceBuffer::SampleRate * 2.0);
    return true;
}

QString normalizedWords(const QString &text) {
    QString value = text.toCaseFolded();
    value.replace(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N}]+")), QStringLiteral(" "));
    return value.simplified();
}

bool localModelReady(const QString &modelPath) {
    const QFileInfo modelInfo(modelPath);
    if (!modelInfo.exists()) return false;
    if (modelInfo.isDir()) {
        return QFileInfo::exists(QDir(modelPath).filePath(QStringLiteral("../runtime/libvosk.so")))
            || QFileInfo::exists(QDir(modelPath).filePath(QStringLiteral("../runtime/libvosk.dll")))
            || !qEnvironmentVariableIsEmpty("BETTERFLASH_VOSK_LIBRARY");
    }
    if (modelInfo.isFile() && modelInfo.suffix().compare(QStringLiteral("bin"), Qt::CaseInsensitive) == 0) {
        const QFileInfo environmentExecutable(qEnvironmentVariable("BETTERFLASH_WHISPER_EXECUTABLE"));
        const QFileInfo bundledExecutable(QCoreApplication::applicationDirPath() + QStringLiteral("/betterflash-whisper"));
        return (environmentExecutable.isFile() && environmentExecutable.isExecutable())
            || (bundledExecutable.isFile() && bundledExecutable.isExecutable());
    }
    return false;
}

struct WaveData {
    QAudioFormat format;
    QByteArray bytes;
};

bool decodeWave(const QByteArray &wave, WaveData *output, QString *error) {
    if (!output || wave.size() < 44 || wave.mid(0, 4) != QByteArrayLiteral("RIFF")
        || wave.mid(8, 4) != QByteArrayLiteral("WAVE")) {
        if (error) *error = QStringLiteral("Import a PCM WAV recording.");
        return false;
    }
    int offset = 12;
    quint16 formatCode = 0;
    quint16 channels = 0;
    quint16 bits = 0;
    quint32 sampleRate = 0;
    int dataOffset = -1;
    quint32 dataSize = 0;
    while (offset + 8 <= wave.size()) {
        const QByteArray id = wave.mid(offset, 4);
        const quint32 size = qFromLittleEndian<quint32>(reinterpret_cast<const uchar *>(wave.constData() + offset + 4));
        offset += 8;
        if (size > static_cast<quint32>(wave.size() - offset)) break;
        if (id == QByteArrayLiteral("fmt ") && size >= 16) {
            const uchar *const data = reinterpret_cast<const uchar *>(wave.constData() + offset);
            formatCode = qFromLittleEndian<quint16>(data);
            channels = qFromLittleEndian<quint16>(data + 2);
            sampleRate = qFromLittleEndian<quint32>(data + 4);
            bits = qFromLittleEndian<quint16>(data + 14);
        } else if (id == QByteArrayLiteral("data")) {
            dataOffset = offset;
            dataSize = size;
            break;
        }
        offset += static_cast<int>(size) + static_cast<int>(size & 1U);
    }
    if (formatCode != 1 || channels < 1 || channels > 8 || sampleRate < 8000 || sampleRate > 192000
        || (bits != 8 && bits != 16 && bits != 32) || dataOffset < 0 || dataSize == 0
        || dataSize > static_cast<quint32>(MaxSourceBytes)) {
        if (error) *error = QStringLiteral("The WAV must contain bounded PCM audio at 8-192 kHz.");
        return false;
    }
    QAudioFormat format;
    format.setSampleRate(static_cast<int>(sampleRate));
    format.setChannelCount(static_cast<int>(channels));
    format.setSampleFormat(bits == 8 ? QAudioFormat::UInt8 : bits == 16 ? QAudioFormat::Int16 : QAudioFormat::Int32);
    if (dataSize % format.bytesPerFrame() != 0) {
        if (error) *error = QStringLiteral("The WAV contains an incomplete audio frame. Export it as PCM WAV again.");
        return false;
    }
    const double sourceDuration = static_cast<double>(dataSize) / (sampleRate * channels * (bits / 8));
    if (sourceDuration > 60.0) {
        if (error) *error = QStringLiteral("The recording must be no longer than 60 seconds.");
        return false;
    }
    output->format = format;
    output->bytes = wave.mid(dataOffset, static_cast<qsizetype>(dataSize));
    return true;
}
}

CustomSttTests::CustomSttTests(QObject *parent)
    : QObject(parent), m_directory(QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(QStringLiteral("voice/custom-tests"))) {
    QDir().mkpath(m_directory);
    load();
}

CustomSttTests::~CustomSttTests() {
    cancelTests();
    if (m_audioSource) {
        QAudioSource *const source = m_audioSource;
        m_audioSource = nullptr;
        m_audioDevice = nullptr;
        source->stop();
        source->deleteLater();
    }
    const QDeadlineTimer deadline(1000);
    for (const QPointer<QThread> &thread : std::as_const(m_threads))
        if (thread && thread->isRunning() && !deadline.hasExpired()) thread->wait(deadline);
}

QVariantList CustomSttTests::entries() const {
    QVariantList result;
    for (const struct Entry &entry : m_entries) {
        QVariantMap item{{QStringLiteral("id"), entry.id}, {QStringLiteral("label"), entry.label},
            {QStringLiteral("expected"), entry.expected}, {QStringLiteral("transcript"), entry.transcript},
            {QStringLiteral("rawTranscript"), entry.rawTranscript}, {QStringLiteral("correctedTranscript"), entry.correctedTranscript},
            {QStringLiteral("correctionStatus"), entry.correctionStatus}, {QStringLiteral("correctionError"), entry.correctionError},
            {QStringLiteral("status"), entry.status}, {QStringLiteral("error"), entry.error},
            {QStringLiteral("errorDetail"), entry.errorDetail}, {QStringLiteral("correctionErrorDetail"), entry.correctionErrorDetail},
            {QStringLiteral("duration"), entry.duration}, {QStringLiteral("wordErrorRate"), entry.wordErrorRate},
            {QStringLiteral("accuracy"), entry.wordErrorRate < 0.0 ? -1.0 : std::max(0.0, 1.0 - entry.wordErrorRate)},
            {QStringLiteral("substitutions"), entry.substitutions}, {QStringLiteral("deletions"), entry.deletions},
            {QStringLiteral("insertions"), entry.insertions}, {QStringLiteral("source"), entry.path},
            {QStringLiteral("correctedWordErrorRate"), entry.correctedWordErrorRate},
            {QStringLiteral("correctedAccuracy"), entry.correctedWordErrorRate < 0.0 ? -1.0 : std::max(0.0, 1.0 - entry.correctedWordErrorRate)},
            {QStringLiteral("correctedSubstitutions"), entry.correctedSubstitutions}, {QStringLiteral("correctedDeletions"), entry.correctedDeletions},
            {QStringLiteral("correctedInsertions"), entry.correctedInsertions},
            {QStringLiteral("hasRecording"), !entry.path.isEmpty()}};
        result.append(item);
    }
    return result;
}

QVariant CustomSttTests::userConfiguration() const {
    Q_ASSERT(m_entries.size() == MaxEntries);
    QVariantList result;
    result.reserve(m_entries.size());
    for (const struct Entry &entry : m_entries) {
        result.append(QVariantMap{{QStringLiteral("id"), entry.id}, {QStringLiteral("label"), entry.label},
            {QStringLiteral("path"), entry.path}, {QStringLiteral("expected"), entry.expected},
            {QStringLiteral("duration"), entry.duration}, {QStringLiteral("waveBytes"), entry.waveBytes}});
    }
    return result;
}

bool CustomSttTests::restoreUserConfiguration(const QVariant &configuration) {
    if (m_busy || m_recording || m_interactionBlocked) {
        setState(m_busy, QStringLiteral("Custom recordings cannot change now."),
            QStringLiteral("VOICE_CUSTOM_BUSY: Finish recording, testing, or editing narration before undoing custom recordings."));
        return false;
    }
    const auto reject = [this](const QString &message) {
        setState(false, QStringLiteral("Custom recordings could not be restored."), message);
        return false;
    };
    if (configuration.metaType().id() != QMetaType::QVariantList)
        return reject(QStringLiteral("VOICE_CUSTOM_HISTORY: The saved recording configuration is invalid."));
    const QVariantList items = configuration.toList();
    if (items.size() != MaxEntries || m_entries.size() != MaxEntries)
        return reject(QStringLiteral("VOICE_CUSTOM_HISTORY: The saved recording slots do not match this session."));
    const QStringList fields{QStringLiteral("duration"), QStringLiteral("expected"), QStringLiteral("id"),
        QStringLiteral("label"), QStringLiteral("path"), QStringLiteral("waveBytes")};
    QVector<struct Entry> restored;
    restored.reserve(MaxEntries);
    QSet<QString> paths;
    for (qsizetype i = 0; i < items.size(); ++i) {
        if (items.at(i).metaType().id() != QMetaType::QVariantMap)
            return reject(QStringLiteral("VOICE_CUSTOM_HISTORY: A saved recording slot is invalid."));
        const QVariantMap item = items.at(i).toMap();
        if (item.keys() != fields || item.value(QStringLiteral("id")).metaType().id() != QMetaType::QString
            || item.value(QStringLiteral("label")).metaType().id() != QMetaType::QString
            || item.value(QStringLiteral("path")).metaType().id() != QMetaType::QString
            || item.value(QStringLiteral("expected")).metaType().id() != QMetaType::QString
            || item.value(QStringLiteral("duration")).metaType().id() != QMetaType::Double
            || item.value(QStringLiteral("waveBytes")).metaType().id() != QMetaType::QByteArray)
            return reject(QStringLiteral("VOICE_CUSTOM_HISTORY: A saved recording slot has invalid fields."));
        const QString id = item.value(QStringLiteral("id")).toString();
        const QString path = item.value(QStringLiteral("path")).toString();
        const QString expected = item.value(QStringLiteral("expected")).toString();
        const QByteArray wave = item.value(QStringLiteral("waveBytes")).toByteArray();
        const double duration = item.value(QStringLiteral("duration")).toDouble();
        double actualDuration = 0.0;
        if (id != m_entries.at(i).id || !std::isfinite(duration)
            || expected.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts).size() > 512
            || (path.isEmpty() ? (!wave.isEmpty() || duration != 0.0)
                : (!managedDestination(m_directory, path) || paths.contains(path)
                    || !canonicalRecording(wave, &actualDuration) || std::abs(duration - actualDuration) > 0.000001)))
            return reject(QStringLiteral("VOICE_CUSTOM_HISTORY: A saved recording is invalid or exceeds the 60-second limit."));
        if (!path.isEmpty()) paths.insert(path);
        struct Entry entry = m_entries.at(i);
        if (entry.path != path || entry.expected != expected || entry.waveBytes != wave) {
            entry = Entry{};
            entry.id = id;
            entry.status = path.isEmpty() ? QStringLiteral("Need recording")
                : expected.isEmpty() ? QStringLiteral("Needs expected transcript") : QStringLiteral("Ready");
        }
        entry.label = item.value(QStringLiteral("label")).toString();
        entry.path = path;
        entry.expected = expected;
        entry.duration = duration;
        entry.waveBytes = wave;
        restored.append(std::move(entry));
    }
    QStringList created;
    const auto removeCreated = [&created] { for (const QString &path : created) QFile::remove(path); };
    for (const struct Entry &entry : std::as_const(restored)) {
        if (entry.path.isEmpty()) continue;
        if (QFileInfo::exists(entry.path)) {
            QFile file(entry.path);
            if (!managedPath(m_directory, entry.path) || !file.open(QIODevice::ReadOnly)
                || file.size() != entry.waveBytes.size() || file.read(MaxRecordingBytes + 45) != entry.waveBytes) {
                removeCreated();
                return reject(QStringLiteral("VOICE_CUSTOM_HISTORY_CONFLICT: A recording file changed outside the application. Restore it before retrying."));
            }
            continue;
        }
        QSaveFile file(entry.path);
        if (!file.open(QIODevice::WriteOnly) || file.write(entry.waveBytes) != entry.waveBytes.size() || !file.commit()) {
            file.cancelWriting();
            removeCreated();
            return reject(QStringLiteral("VOICE_CUSTOM_SAVE: Check application storage permissions and available space."));
        }
        created.append(entry.path);
    }
    const QVector<struct Entry> previous = m_entries;
    m_entries = std::move(restored);
    if (!persist()) {
        m_entries = previous;
        persist();
        removeCreated();
        return reject(QStringLiteral("VOICE_CUSTOM_SAVE: Check application storage permissions and available space."));
    }
    for (const struct Entry &entry : previous)
        if (!entry.path.isEmpty() && !paths.contains(entry.path) && managedPath(m_directory, entry.path)) QFile::remove(entry.path);
    notifyEntries();
    setState(false, QStringLiteral("Custom recording configuration restored."));
    return true;
}

bool CustomSttTests::canRun() const {
    if (m_busy || m_recording || m_entries.isEmpty()) return false;
    if (m_provider == QStringLiteral("local") && !localModelReady(m_modelPath)) return false;
    if (m_provider == QStringLiteral("groq") && m_apiKey.isEmpty()) return false;
    bool found = false;
    for (const struct Entry &entry : m_entries) {
        if (entry.path.isEmpty()) continue;
        found = true;
        if (entry.expected.trimmed().isEmpty()) return false;
    }
    return found;
}

void CustomSttTests::setConfiguration(QString provider, QString modelPath, QString model, QString apiKey, QString vocabulary, QString acceleration) {
    provider = provider.trimmed().toLower();
    modelPath = modelPath.trimmed();
    model = model.trimmed();
    apiKey = apiKey.trimmed();
    vocabulary = vocabulary.trimmed();
    acceleration = acceleration.trimmed().toLower();
    if (acceleration.isEmpty()) acceleration = QStringLiteral("automatic");
    if (m_provider == provider && m_modelPath == modelPath && m_model == model && m_apiKey == apiKey && m_vocabulary == vocabulary && m_acceleration == acceleration) return;
    if (m_busy) cancelTests();
    const QString nextCredentialHash = QString::fromLatin1(QCryptographicHash::hash(apiKey.toUtf8(), QCryptographicHash::Sha256).toHex());
    const QString correctorConfiguration = m_corrector ? m_corrector->configuration() : QStringLiteral("correction-unconfigured");
    const QString nextConfiguration = provider + QLatin1Char('|') + modelPath + QLatin1Char('|') + model + QLatin1Char('|') + vocabulary + QLatin1Char('|') + acceleration + QLatin1Char('|') + correctorConfiguration;
    bool resultsChanged = false;
    for (struct Entry &entry : m_entries) {
        if (!entry.resultConfiguration.isEmpty() && (entry.resultConfiguration != nextConfiguration || entry.resultCredentialHash != nextCredentialHash)) {
            resultsChanged = true;
            entry.transcript.clear();
            entry.rawTranscript.clear();
            entry.correctedTranscript.clear();
            entry.correctionStatus.clear();
            entry.correctionError.clear();
            entry.status = entry.path.isEmpty() ? QStringLiteral("Need recording") : entry.expected.isEmpty() ? QStringLiteral("Needs expected transcript") : QStringLiteral("Ready");
            entry.error.clear();
            entry.wordErrorRate = -1.0;
            entry.substitutions = entry.deletions = entry.insertions = 0;
            entry.correctedWordErrorRate = -1.0;
            entry.correctedSubstitutions = entry.correctedDeletions = entry.correctedInsertions = 0;
            entry.resultConfiguration.clear();
            entry.resultCredentialHash.clear();
        }
    }
    m_provider = std::move(provider);
    m_modelPath = std::move(modelPath);
    m_model = std::move(model);
    m_apiKey = std::move(apiKey);
    m_vocabulary = std::move(vocabulary);
    m_acceleration = std::move(acceleration);
    persist();
    if (resultsChanged) emit entriesChanged();
    emit stateChanged();
}

void CustomSttTests::setTranscriptCorrector(TranscriptCorrector *corrector) {
    if (m_corrector == corrector) return;
    if (m_busy) cancelTests();
    disconnect(m_correctorConfigurationConnection);
    ++m_correctionGeneration;
    if (m_corrector && m_correctionJob != 0) m_corrector->cancel(m_correctionJob);
    m_correctionJob = 0;
    m_corrector = corrector;
    if (m_corrector) {
        m_correctorConfigurationConnection = connect(m_corrector, &TranscriptCorrector::configurationChanged, this, [this] {
            if (m_busy) cancelTests();
            bool invalidated = false;
            for (struct Entry &entry : m_entries) {
                if (entry.resultConfiguration.isEmpty()) continue;
                entry.transcript.clear(); entry.rawTranscript.clear(); entry.correctedTranscript.clear();
                entry.correctionStatus.clear(); entry.correctionError.clear(); entry.wordErrorRate = -1.0;
                entry.substitutions = entry.deletions = entry.insertions = 0; entry.correctedWordErrorRate = -1.0;
                entry.correctedSubstitutions = entry.correctedDeletions = entry.correctedInsertions = 0;
                entry.resultConfiguration.clear(); entry.resultCredentialHash.clear();
                entry.status = entry.path.isEmpty() ? QStringLiteral("Need recording") : entry.expected.isEmpty() ? QStringLiteral("Needs expected transcript") : QStringLiteral("Ready");
                invalidated = true;
            }
            if (invalidated) { persist(); emit entriesChanged(); }
            emit stateChanged();
        });
    }
    bool invalidated = false;
    for (struct Entry &entry : m_entries) {
        if (entry.resultConfiguration.isEmpty()) continue;
        entry.transcript.clear();
        entry.rawTranscript.clear();
        entry.correctedTranscript.clear();
        entry.correctionStatus.clear();
        entry.correctionError.clear();
        entry.wordErrorRate = -1.0;
        entry.substitutions = entry.deletions = entry.insertions = 0;
        entry.correctedWordErrorRate = -1.0;
        entry.correctedSubstitutions = entry.correctedDeletions = entry.correctedInsertions = 0;
        entry.resultConfiguration.clear();
        entry.resultCredentialHash.clear();
        entry.status = entry.path.isEmpty() ? QStringLiteral("Need recording") : entry.expected.isEmpty() ? QStringLiteral("Needs expected transcript") : QStringLiteral("Ready");
        invalidated = true;
    }
    if (invalidated) { persist(); emit entriesChanged(); }
    emit stateChanged();
}

void CustomSttTests::addRecording(const QUrl &source) {
    if (m_recording || m_busy) return;
    const auto it = std::find_if(m_entries.cbegin(), m_entries.cend(), [](const struct Entry &entry) { return entry.path.isEmpty(); });
    if (it == m_entries.cend()) return;
    replaceRecording(it->id, source);
}

void CustomSttTests::replaceRecording(const QString &id, const QUrl &source) {
    if (m_recording || m_busy) return;
    struct Entry *const entry = find(id);
    if (!entry) return;
    QString path;
    double duration = 0.0;
    QByteArray waveBytes;
    QString error;
    if (!importWave(source, &path, &duration, &waveBytes, &error)) {
        setState(false, QStringLiteral("Recording import failed."), error);
        return;
    }
    const struct Entry previous = *entry;
    const QString oldPath = previous.path;
    const QString oldLabel = previous.label;
    entry->label = QFileInfo(source.toLocalFile()).completeBaseName();
    if (entry->label.isEmpty()) entry->label = oldLabel;
    entry->path = path;
    entry->waveBytes = std::move(waveBytes);
    entry->duration = duration;
    entry->transcript.clear();
    entry->rawTranscript.clear();
    entry->correctedTranscript.clear();
    entry->correctionStatus.clear();
    entry->correctionError.clear();
    entry->error.clear();
    entry->status = entry->expected.isEmpty() ? QStringLiteral("Needs expected transcript") : QStringLiteral("Ready");
    entry->wordErrorRate = -1.0;
    entry->substitutions = entry->deletions = entry->insertions = 0;
    entry->correctedWordErrorRate = -1.0;
    entry->correctedSubstitutions = entry->correctedDeletions = entry->correctedInsertions = 0;
    entry->resultConfiguration.clear();
    entry->resultCredentialHash.clear();
    if (!persist()) { *entry = previous; QFile::remove(path); setState(false, QStringLiteral("Recording import failed."), QStringLiteral("VOICE_CUSTOM_SAVE: Check application storage.")); return; }
    if (managedPath(m_directory, oldPath)) QFile::remove(oldPath);
    notifyEntries();
    setState(false, entry->expected.isEmpty() ? QStringLiteral("Add an expected transcript before running the test.") : QStringLiteral("Recording updated."));
}

bool CustomSttTests::setExpected(const QString &id, const QString &text) {
    if (m_busy || m_recording) {
        setState(m_busy, QStringLiteral("Expected transcript rejected."), QStringLiteral("VOICE_CUSTOM_BUSY: Finish recording or testing before changing expected transcription."));
        return false;
    }
    struct Entry *const entry = find(id);
    if (!entry) {
        setState(false, QStringLiteral("Expected transcript rejected."), QStringLiteral("VOICE_CUSTOM_SLOT: The recording slot no longer exists."));
        return false;
    }
    const QString value = text.trimmed();
    if (value.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts).size() > 512) {
        setState(false, QStringLiteral("Expected transcript rejected."), QStringLiteral("VOICE_CUSTOM_WORD_LIMIT: Use at most 512 words per recording."));
        return false;
    }
    if (entry->expected == value) return true;
    const struct Entry previous = *entry;
    entry->expected = value;
    entry->transcript.clear();
    entry->rawTranscript.clear();
    entry->correctedTranscript.clear();
    entry->correctionStatus.clear();
    entry->correctionError.clear();
    entry->status = entry->path.isEmpty() ? QStringLiteral("Need recording") : value.isEmpty() ? QStringLiteral("Needs expected transcript") : QStringLiteral("Ready");
    entry->error.clear();
    entry->wordErrorRate = -1.0;
    entry->substitutions = entry->deletions = entry->insertions = 0;
    entry->correctedWordErrorRate = -1.0;
    entry->correctedSubstitutions = entry->correctedDeletions = entry->correctedInsertions = 0;
    entry->resultConfiguration.clear();
    if (!persist()) {
        *entry = previous;
        setState(false, QStringLiteral("Expected transcript could not be saved."), QStringLiteral("VOICE_CUSTOM_SAVE: Check application storage permissions and available space."));
        return false;
    }
    setState(false, QStringLiteral("Expected transcription saved."));
    notifyEntries();
    return true;
}

void CustomSttTests::setLabel(const QString &id, const QString &text) {
    if (m_busy || m_recording) return;
    struct Entry *const entry = find(id);
    if (!entry) return;
    const QString value = text.trimmed();
    if (value.isEmpty() || entry->label == value) return;
    const QString previous = entry->label;
    entry->label = value;
    if (!persist()) { entry->label = previous; setState(false, QStringLiteral("Label could not be saved."), QStringLiteral("VOICE_CUSTOM_SAVE: Check application storage.")); return; }
    notifyEntries();
}

void CustomSttTests::removeRecording(const QString &id) {
    if (m_busy || m_recording) return;
    struct Entry *const entry = find(id);
    if (!entry) return;
    const struct Entry previous = *entry;
    entry->path.clear();
    entry->waveBytes.clear();
    entry->label.clear();
    entry->duration = 0.0;
    entry->transcript.clear();
    entry->rawTranscript.clear();
    entry->correctedTranscript.clear();
    entry->correctionStatus.clear();
    entry->correctionError.clear();
    entry->error.clear();
    entry->status = QStringLiteral("Need recording");
    entry->wordErrorRate = -1.0;
    entry->substitutions = entry->deletions = entry->insertions = 0;
    entry->correctedWordErrorRate = -1.0;
    entry->correctedSubstitutions = entry->correctedDeletions = entry->correctedInsertions = 0;
    entry->resultConfiguration.clear();
    entry->resultCredentialHash.clear();
    if (!persist()) { *entry = previous; setState(false, QStringLiteral("Recording removal failed."), QStringLiteral("VOICE_CUSTOM_SAVE: Check application storage.")); return; }
    const QString removedPath = previous.path;
    if (managedPath(m_directory, removedPath)) QFile::remove(removedPath);
    notifyEntries();
    emit stateChanged();
}

void CustomSttTests::runTests() {
    runTest(QString());
}

void CustomSttTests::runTest(const QString &id) {
    if (m_interactionBlocked) { setState(false, QStringLiteral("Voice activity unavailable."), QStringLiteral("Close the card narration editor before starting speech tests or recording a test sample.")); return; }
    if (m_busy || m_recording) return;
    m_queue.clear();
    for (const struct Entry &entry : m_entries) {
        if (!entry.path.isEmpty() && (id.isEmpty() || entry.id == id)) {
            if (entry.expected.trimmed().isEmpty()) {
                setState(false, QStringLiteral("Test cannot run."), QStringLiteral("Add an expected transcript first."));
                return;
            }
            m_queue.append(entry.id);
        }
    }
    if (m_queue.isEmpty()) return;
    if (m_provider == QStringLiteral("local") && !localModelReady(m_modelPath)) { setState(false, QStringLiteral("Tests cannot run."), QStringLiteral("Select a ready local speech model first.")); return; }
    if (m_provider == QStringLiteral("groq") && m_apiKey.isEmpty()) { setState(false, QStringLiteral("Tests cannot run."), QStringLiteral("Add a Groq API key first.")); return; }
    if (id.isEmpty() && !canRun()) return;
    const quint64 generation = ++m_generation;
    const QVector<struct Entry> savedEntries = m_entries;
    m_busy = true;
    m_current = -1;
    for (const QString &queuedId : std::as_const(m_queue)) if (struct Entry *const entry = find(queuedId)) {
        entry->transcript.clear(); entry->rawTranscript.clear(); entry->correctedTranscript.clear(); entry->correctionStatus.clear(); entry->correctionError.clear(); entry->correctionErrorDetail.clear(); entry->error.clear(); entry->errorDetail.clear(); entry->status = QStringLiteral("Queued"); entry->wordErrorRate = -1.0; entry->substitutions = entry->deletions = entry->insertions = 0; entry->correctedWordErrorRate = -1.0; entry->correctedSubstitutions = entry->correctedDeletions = entry->correctedInsertions = 0; entry->resultConfiguration.clear(); entry->resultCredentialHash.clear(); }
    if (!persist()) {
        m_entries = savedEntries;
        m_busy = false;
        setState(false, QStringLiteral("Custom tests could not start."), QStringLiteral("VOICE_CUSTOM_SAVE: Check application storage."));
        notifyEntries();
        return;
    }
    notifyEntries();
    setState(true, QStringLiteral("Running custom speech tests."));
    startNext(generation);
}

void CustomSttTests::cancelTests() {
    if (!m_busy && !m_recording) return;
    if (m_recording) stopRecording();
    ++m_generation;
    ++m_correctionGeneration;
    if (m_corrector && m_correctionJob != 0) m_corrector->cancel(m_correctionJob);
    m_correctionJob = 0;
    m_busy = false;
    retireWorker();
    for (struct Entry &entry : m_entries) if (entry.status == QStringLiteral("Queued") || entry.status == QStringLiteral("Running")) entry.status = QStringLiteral("Canceled");
    notifyEntries();
    if (!persist()) setState(false, QStringLiteral("Custom tests canceled."), QStringLiteral("VOICE_CUSTOM_SAVE: Check application storage."));
    else setState(false, QStringLiteral("Custom tests canceled."));
}

void CustomSttTests::startRecording() {
    const auto it = std::find_if(m_entries.cbegin(), m_entries.cend(), [](const struct Entry &entry) { return entry.path.isEmpty(); });
    if (it == m_entries.cend()) { setState(false, QStringLiteral("Recording unavailable."), QStringLiteral("Clear a slot before recording another sample.")); return; }
    startRecordingForSlot(it->id);
}

void CustomSttTests::startRecordingForSlot(const QString &id) {
    if (m_interactionBlocked) { setState(false, QStringLiteral("Voice activity unavailable."), QStringLiteral("Close the card narration editor before starting speech tests or recording a test sample.")); return; }
    if (m_busy || m_recording || !find(id)) return;
    const QAudioDevice device = QMediaDevices::defaultAudioInput();
    if (device.isNull()) { setState(false, QStringLiteral("Recording unavailable."), QStringLiteral("No microphone is available.")); return; }
    const QAudioFormat format = device.preferredFormat();
    if (!m_converter.configure(format)) { setState(false, QStringLiteral("Recording unavailable."), QStringLiteral("The default microphone format is unsupported.")); return; }
    m_recordingId = id;
    m_recordedPcm.clear();
    resetRecordingMetrics();
    m_audioSource = new QAudioSource(device, format, this);
    const QPointer<QAudioSource> source = m_audioSource;
    m_audioDevice = source->start();
    if (!m_audioDevice) { delete m_audioSource; m_audioSource = nullptr; m_recordingId.clear(); setState(false, QStringLiteral("Recording unavailable."), QStringLiteral("The microphone could not be opened.")); return; }
    connect(m_audioDevice, &QIODevice::readyRead, this, [this] {
        if (!m_audioDevice) return;
        const QByteArray input = m_audioDevice->readAll();
        if (m_recordingPaused) return;
        const QByteArray converted = m_converter.convert(input);
        const qsizetype available = MaxRecordingBytes - m_recordedPcm.size();
        const qsizetype appended = available > 0 ? std::min(available & ~qsizetype(1), converted.size()) : 0;
        if (appended > 0) {
            m_recordedPcm.append(converted.constData(), appended);
            for (qsizetype offset = 0; offset + static_cast<qsizetype>(sizeof(qint16)) <= appended; offset += sizeof(qint16)) {
                const qint16 sample = qFromLittleEndian<qint16>(converted.constData() + offset);
                const double normalized = static_cast<double>(sample) / 32768.0;
                m_meterSquareSum += normalized * normalized;
                ++m_meterSampleCount;
            }
        }
        if (m_recordedPcm.size() >= MaxRecordingBytes) stopRecording();
    });
    connect(source, &QAudioSource::stateChanged, this, [this, source](const QAudio::State) {
        if (source && m_audioSource == source && source->error() != QAudio::NoError) {
            const QString message = QStringLiteral("The microphone reported an audio capture error.");
            m_audioSource = nullptr;
            m_audioDevice = nullptr;
            source->stop();
            source->deleteLater();
            m_recordedPcm.clear();
            m_recording = false;
            m_recordingPaused = false;
            m_recordingId.clear();
            if (m_recordingMeterTimer) {
                m_recordingMeterTimer->stop();
                m_recordingMeterTimer->deleteLater();
                m_recordingMeterTimer = nullptr;
            }
            resetRecordingMetrics();
            setState(false, QStringLiteral("Recording failed."), message);
        }
    });
    m_recordingMeterTimer = new QTimer(this);
    m_recordingMeterTimer->setInterval(100);
    connect(m_recordingMeterTimer, &QTimer::timeout, this, &CustomSttTests::updateRecordingMetrics);
    m_recordingMeterTimer->start();
    m_recording = true;
    m_recordingPaused = false;
    setState(false, QStringLiteral("Recording. Stop when the phrase is complete."));
}

void CustomSttTests::stopRecording() {
    if (!m_recording) return;
    QAudioSource *const source = m_audioSource;
    m_audioSource = nullptr;
    m_audioDevice = nullptr;
    if (m_recordingMeterTimer) {
        m_recordingMeterTimer->stop();
        m_recordingMeterTimer->deleteLater();
        m_recordingMeterTimer = nullptr;
    }
    if (source) source->stop();
    m_recording = false;
    m_recordingPaused = false;
    if (source) source->deleteLater();
    emit recordingMetricsChanged();
    if (m_recordedPcm.size() < VoiceUtteranceBuffer::FrameBytes) { m_recordedPcm.clear(); m_recordingId.clear(); resetRecordingMetrics(); setState(false, QStringLiteral("Recording discarded."), QStringLiteral("Record at least 20 ms of audio.")); return; }
    struct Entry *const entry = find(m_recordingId);
    if (!entry) { m_recordingId.clear(); m_recordedPcm.clear(); resetRecordingMetrics(); setState(false, QStringLiteral("Recording discarded."), QStringLiteral("The selected slot is no longer available.")); return; }
    const struct Entry previous = *entry;
    const QString oldPath = previous.path;
    const QString path = QDir(m_directory).filePath(QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".wav"));
    const QByteArray waveBytes = voiceWav(m_recordedPcm);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(waveBytes) != waveBytes.size() || !file.commit()) { file.cancelWriting(); QFile::remove(path); m_recordedPcm.clear(); m_recordingId.clear(); resetRecordingMetrics(); setState(false, QStringLiteral("Recording could not be saved."), QStringLiteral("Check available application storage.")); return; }
    entry->path = path;
    entry->waveBytes = waveBytes;
    entry->label = QStringLiteral("Microphone recording %1").arg(static_cast<int>(std::distance(m_entries.data(), entry)) + 1);
    entry->duration = static_cast<double>(m_recordedPcm.size()) / (VoiceUtteranceBuffer::SampleRate * 2.0);
    entry->transcript.clear(); entry->rawTranscript.clear(); entry->correctedTranscript.clear(); entry->correctionStatus.clear(); entry->correctionError.clear(); entry->error.clear(); entry->wordErrorRate = -1.0;
    entry->substitutions = entry->deletions = entry->insertions = 0;
    entry->correctedWordErrorRate = -1.0;
    entry->correctedSubstitutions = entry->correctedDeletions = entry->correctedInsertions = 0;
    entry->status = entry->expected.isEmpty() ? QStringLiteral("Needs expected transcript") : QStringLiteral("Ready");
    entry->resultConfiguration.clear(); entry->resultCredentialHash.clear();
    m_recordedPcm.clear();
    if (!persist()) { *entry = previous; QFile::remove(path); m_recordingId.clear(); resetRecordingMetrics(); setState(false, QStringLiteral("Recording could not be saved."), QStringLiteral("VOICE_CUSTOM_SAVE: Check application storage.")); return; }
    if (managedPath(m_directory, oldPath)) QFile::remove(oldPath);
    m_recordingId.clear();
    resetRecordingMetrics();
    notifyEntries();
    setState(false, entry->expected.isEmpty() ? QStringLiteral("Add an expected transcript before running the test.")
        : QStringLiteral("Recording updated. Ready to test."));
}

void CustomSttTests::pauseRecording() {
    if (!m_recording || m_recordingPaused || !m_audioSource) return;
    const QPointer<QAudioSource> source = m_audioSource;
    m_recordingPaused = true;
    source->suspend();
    if (!m_recording || m_audioSource != source) return;
    if (m_audioDevice) m_audioDevice->readAll();
    if (!m_recording || m_audioSource != source) return;
    m_converter.reset();
    resetRecordingSignal();
    setState(false, QStringLiteral("Recording paused. Resume when ready."));
}

void CustomSttTests::resumeRecording() {
    if (!m_recording || !m_recordingPaused || !m_audioSource) return;
    const QPointer<QAudioSource> source = m_audioSource;
    source->resume();
    if (!m_recording || m_audioSource != source) return;
    if (m_audioDevice) m_audioDevice->readAll();
    if (!m_recording || m_audioSource != source) return;
    m_converter.reset();
    m_recordingPaused = false;
    resetRecordingSignal();
    setState(false, QStringLiteral("Recording. Stop when the phrase is complete."));
}

struct CustomSttTests::Entry *CustomSttTests::find(const QString &id) { for (struct Entry &entry : m_entries) if (entry.id == id) return &entry; return nullptr; }
const struct CustomSttTests::Entry *CustomSttTests::find(const QString &id) const { for (const struct Entry &entry : m_entries) if (entry.id == id) return &entry; return nullptr; }

void CustomSttTests::load() {
    QSettings settings;
    settings.beginGroup(QStringLiteral("voice/customTests"));
    const QStringList ids = settings.value(QStringLiteral("ids")).toStringList();
    bool unavailableRecording = false;
    for (const QString &id : ids) {
        struct Entry entry;
        entry.id = id;
        entry.label = settings.value(id + QStringLiteral("/label")).toString();
        entry.path = settings.value(id + QStringLiteral("/path")).toString();
        entry.expected = settings.value(id + QStringLiteral("/expected")).toString();
        entry.rawTranscript = settings.value(id + QStringLiteral("/rawTranscript"), settings.value(id + QStringLiteral("/transcript"))).toString();
        entry.transcript = entry.rawTranscript;
        entry.correctedTranscript = settings.value(id + QStringLiteral("/correctedTranscript")).toString();
        entry.correctionStatus = settings.value(id + QStringLiteral("/correctionStatus")).toString();
        entry.correctionError = settings.value(id + QStringLiteral("/correctionError")).toString();
        if (!entry.path.isEmpty()) {
            QFile recordingFile(entry.path);
            if (!managedPath(m_directory, entry.path) || !managedDestination(m_directory, entry.path)
                || !recordingFile.open(QIODevice::ReadOnly) || recordingFile.size() > MaxRecordingBytes + 44) {
                entry.path.clear();
                unavailableRecording = true;
            } else {
                entry.waveBytes = recordingFile.read(MaxRecordingBytes + 45);
                if (!canonicalRecording(entry.waveBytes, nullptr)) {
                    entry.path.clear();
                    entry.waveBytes.clear();
                    unavailableRecording = true;
                }
            }
        }
        entry.duration = settings.value(id + QStringLiteral("/duration")).toDouble();
        if (!entry.path.isEmpty()) {
            const bool valid = canonicalRecording(entry.waveBytes, &entry.duration);
            Q_ASSERT(valid);
            Q_UNUSED(valid);
        }
        entry.status = entry.path.isEmpty() ? QStringLiteral("Need recording") : entry.expected.isEmpty() ? QStringLiteral("Needs expected transcript") : QStringLiteral("Ready");
        entry.transcript = entry.rawTranscript;
        entry.error = settings.value(id + QStringLiteral("/error")).toString();
        entry.wordErrorRate = settings.value(id + QStringLiteral("/wer"), -1.0).toDouble();
        entry.substitutions = settings.value(id + QStringLiteral("/substitutions")).toInt();
        entry.deletions = settings.value(id + QStringLiteral("/deletions")).toInt();
        entry.insertions = settings.value(id + QStringLiteral("/insertions")).toInt();
        entry.correctedWordErrorRate = settings.value(id + QStringLiteral("/correctedWer"), -1.0).toDouble();
        entry.correctedSubstitutions = settings.value(id + QStringLiteral("/correctedSubstitutions")).toInt();
        entry.correctedDeletions = settings.value(id + QStringLiteral("/correctedDeletions")).toInt();
        entry.correctedInsertions = settings.value(id + QStringLiteral("/correctedInsertions")).toInt();
        entry.resultConfiguration = settings.value(id + QStringLiteral("/resultConfiguration")).toString();
        entry.resultCredentialHash = settings.value(id + QStringLiteral("/resultCredentialHash")).toString();
        if (!entry.transcript.isEmpty() && !entry.resultConfiguration.isEmpty()) entry.status = settings.value(id + QStringLiteral("/status"), QStringLiteral("Completed")).toString();
        if (entry.status == QStringLiteral("Queued") || entry.status == QStringLiteral("Running")) entry.status = QStringLiteral("Canceled");
        if (entry.id.isEmpty()) entry.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (entry.path.isEmpty()) {
            entry.waveBytes.clear();
            entry.label.clear();
            entry.duration = 0.0;
            entry.transcript.clear();
            entry.rawTranscript.clear();
            entry.correctedTranscript.clear();
            entry.correctionStatus.clear();
            entry.correctionError.clear();
            entry.error.clear();
            entry.status = QStringLiteral("Need recording");
            entry.wordErrorRate = -1.0;
            entry.substitutions = entry.deletions = entry.insertions = 0;
            entry.correctedWordErrorRate = -1.0;
            entry.correctedSubstitutions = entry.correctedDeletions = entry.correctedInsertions = 0;
            entry.resultConfiguration.clear();
            entry.resultCredentialHash.clear();
        }
        m_entries.append(std::move(entry));
        if (m_entries.size() == MaxEntries) break;
    }
    while (m_entries.size() < MaxEntries) {
        struct Entry entry;
        entry.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        entry.status = QStringLiteral("Need recording");
        m_entries.append(std::move(entry));
    }
    persist();
    if (unavailableRecording)
        setState(false, QStringLiteral("A custom recording is unavailable."),
            QStringLiteral("VOICE_CUSTOM_RECORDING: Add the affected recording again. Its managed WAV file is missing or invalid."));
}

bool CustomSttTests::persist() {
    QSettings settings;
    settings.beginGroup(QStringLiteral("voice/customTests"));
    QStringList ids;
    for (const struct Entry &entry : m_entries) {
        ids.append(entry.id);
        settings.setValue(entry.id + QStringLiteral("/label"), entry.label);
        settings.setValue(entry.id + QStringLiteral("/path"), entry.path);
        settings.setValue(entry.id + QStringLiteral("/expected"), entry.expected);
        settings.setValue(entry.id + QStringLiteral("/duration"), entry.duration);
        settings.setValue(entry.id + QStringLiteral("/transcript"), entry.transcript);
        settings.setValue(entry.id + QStringLiteral("/rawTranscript"), entry.rawTranscript);
        settings.setValue(entry.id + QStringLiteral("/correctedTranscript"), entry.correctedTranscript);
        settings.setValue(entry.id + QStringLiteral("/correctionStatus"), entry.correctionStatus);
        settings.setValue(entry.id + QStringLiteral("/correctionError"), entry.correctionError);
        settings.setValue(entry.id + QStringLiteral("/status"), entry.status);
        settings.setValue(entry.id + QStringLiteral("/error"), entry.error);
        settings.setValue(entry.id + QStringLiteral("/wer"), entry.wordErrorRate);
        settings.setValue(entry.id + QStringLiteral("/substitutions"), entry.substitutions);
        settings.setValue(entry.id + QStringLiteral("/deletions"), entry.deletions);
        settings.setValue(entry.id + QStringLiteral("/insertions"), entry.insertions);
        settings.setValue(entry.id + QStringLiteral("/correctedWer"), entry.correctedWordErrorRate);
        settings.setValue(entry.id + QStringLiteral("/correctedSubstitutions"), entry.correctedSubstitutions);
        settings.setValue(entry.id + QStringLiteral("/correctedDeletions"), entry.correctedDeletions);
        settings.setValue(entry.id + QStringLiteral("/correctedInsertions"), entry.correctedInsertions);
        settings.setValue(entry.id + QStringLiteral("/resultConfiguration"), entry.resultConfiguration);
        settings.setValue(entry.id + QStringLiteral("/resultCredentialHash"), entry.resultCredentialHash);
    }
    settings.setValue(QStringLiteral("ids"), ids);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        m_status = QStringLiteral("Custom test data could not be saved.");
        m_error = QStringLiteral("VOICE_CUSTOM_SAVE: Check application storage permissions and available space.");
        emit stateChanged();
        return false;
    }
    return true;
}

void CustomSttTests::resetRecordingMetrics() {
    resetRecordingSignal();
    m_recordingActivity.clear();
    emit recordingActivityChanged();
}

void CustomSttTests::resetRecordingSignal() {
    m_recordingLevel = 0.0;
    m_meterSquareSum = 0.0;
    m_meterSampleCount = 0;
    emit recordingMetricsChanged();
}

void CustomSttTests::updateRecordingMetrics() {
    if (!m_recording || m_recordingPaused) return;
    const double level = m_meterSampleCount > 0
        ? std::clamp(std::sqrt(m_meterSquareSum / static_cast<double>(m_meterSampleCount)), 0.0, 1.0)
        : 0.0;
    m_recordingLevel = level;
    m_meterSquareSum = 0.0;
    m_meterSampleCount = 0;
    m_recordingActivity.append(level);
    while (m_recordingActivity.size() > 48) m_recordingActivity.removeFirst();
    emit recordingMetricsChanged();
    emit recordingActivityChanged();
}

void CustomSttTests::notifyEntries() { emit entriesChanged(); emit stateChanged(); }
void CustomSttTests::setState(const bool busy, QString status, QString error) { m_busy = busy; m_status = std::move(status); m_error = std::move(error); emit stateChanged(); }

bool CustomSttTests::importWave(const QUrl &source, QString *path, double *duration, QByteArray *waveBytes, QString *error) const {
    if (!path || !duration || !waveBytes || !source.isLocalFile()) { if (error) *error = QStringLiteral("Choose a local WAV recording."); return false; }
    QFile sourceFile(source.toLocalFile());
    if (!sourceFile.open(QIODevice::ReadOnly) || sourceFile.size() > MaxSourceBytes) { if (error) *error = QStringLiteral("The recording could not be opened or is too large."); return false; }
    WaveData wave;
    if (!decodeWave(sourceFile.readAll(), &wave, error)) return false;
    VoicePcmConverter converter;
    if (!converter.configure(wave.format)) { if (error) *error = QStringLiteral("The WAV format is not supported."); return false; }
    QByteArray pcm = converter.convert(wave.bytes);
    if (pcm.size() > MaxRecordingBytes || pcm.size() < VoiceUtteranceBuffer::FrameBytes) { if (error) *error = QStringLiteral("The recording must be between 20 ms and 60 seconds."); return false; }
    const QByteArray normalizedWave = voiceWav(pcm);
    const QString target = QDir(m_directory).filePath(QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".wav"));
    QSaveFile targetFile(target);
    if (!targetFile.open(QIODevice::WriteOnly) || targetFile.write(normalizedWave) != normalizedWave.size() || !targetFile.commit()) { targetFile.cancelWriting(); QFile::remove(target); if (error) *error = QStringLiteral("The normalized recording could not be saved."); return false; }
    *path = target;
    *duration = static_cast<double>(pcm.size()) / (VoiceUtteranceBuffer::SampleRate * 2.0);
    *waveBytes = normalizedWave;
    return true;
}

void CustomSttTests::startNext(const quint64 generation) {
    if (!m_busy || generation != m_generation) return;
    ++m_current;
    if (m_current >= m_queue.size()) {
        m_busy = false;
        m_status = QStringLiteral("Custom speech tests complete.");
        m_error.clear();
        if (!persist()) m_error = QStringLiteral("VOICE_CUSTOM_SAVE: Check application storage.");
        emit stateChanged();
        emit entriesChanged();
        return;
    }
    struct Entry *const entry = find(m_queue.at(m_current));
    if (!entry) {
        m_busy = false;
        m_error = QStringLiteral("VOICE_CUSTOM_TEST: Recording slot disappeared.");
        m_status = QStringLiteral("Custom speech tests stopped.");
        persist();
        emit stateChanged();
        emit entriesChanged();
        return;
    }
    entry->status = QStringLiteral("Running");
    notifyEntries();
    auto *const thread = new QThread;
    auto *const worker = new VoiceWorker(m_modelPath);
    worker->setProvider(m_provider);
    worker->setSttModel(m_model);
    worker->setApiKey(m_apiKey);
    worker->setRecognitionVocabulary(m_vocabulary);
    worker->setWhisperAcceleration(m_acceleration);
    worker->setRuntimePath(QDir::cleanPath(QDir(m_modelPath).filePath(QStringLiteral("../runtime"))));
    worker->setOpenTranscriptionTest(true);
    const QString id = entry->id;
    const QString recordingPath = entry->path;
    worker->moveToThread(thread);
    m_thread = thread;
    m_worker = worker;
    m_threads.append(thread);
    connect(thread, &QThread::started, worker, &VoiceWorker::initializeForTest);
    const quint64 workerEpoch = ++m_nextWorkerGeneration;
    Q_ASSERT(workerEpoch != 0);
    m_workerGeneration = workerEpoch;
    connect(worker, &VoiceWorker::ready, worker, [worker, recordingPath] {
        QFile file(recordingPath);
        if (!file.open(QIODevice::ReadOnly)) { emit worker->testFinished({}, false, QStringLiteral("The recording could not be opened.")); return; }
        worker->testAudio(file.readAll());
    });
    connect(worker, &VoiceWorker::testErrorDetail, this, [this, generation, workerEpoch, id](const QString &detail) {
        if (!m_busy || generation != m_generation || workerEpoch != m_workerGeneration) return;
        if (struct Entry *const entry = find(id)) entry->errorDetail = detail;
    });
    connect(worker, &VoiceWorker::testFinished, this, [this, generation, workerEpoch, id](const QString &transcript, const bool, const QString &workerError) { finishCurrent(generation, workerEpoch, id, transcript, workerError); });
    connect(worker, &VoiceWorker::errorOccurred, this, [this, generation, workerEpoch, id](const QString &code, const QString &message, const bool) { finishCurrent(generation, workerEpoch, id, {}, code + QStringLiteral(": ") + message); });
    connect(thread, &QThread::finished, worker, &QObject::deleteLater);
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
    QTimer::singleShot(45000, this, [this, generation, workerEpoch, id] {
        if (m_busy && generation == m_generation && workerEpoch == m_workerGeneration && m_current >= 0
            && m_current < m_queue.size() && m_queue.at(m_current) == id)
            finishCurrent(generation, workerEpoch, id, {}, QStringLiteral("VOICE_CUSTOM_TEST_TIMEOUT: The recognition request timed out."));
    });
}

void CustomSttTests::finishCurrent(const quint64 generation, const quint64 workerEpoch, const QString &id, const QString &transcript, const QString &workerError) {
    if (!m_busy || generation != m_generation || workerEpoch != m_workerGeneration) return;
    struct Entry *const entry = find(id);
    if (!entry || m_current < 0 || m_current >= m_queue.size() || m_queue.at(m_current) != id) return;
    m_workerGeneration = 0;
    const QString boundedTranscript = transcript.left(16384);
    entry->transcript = boundedTranscript;
    entry->rawTranscript = boundedTranscript;
    entry->correctedTranscript.clear();
    entry->correctionStatus.clear();
    entry->correctionError.clear();
    entry->correctionErrorDetail.clear();
    entry->error = workerError;
    entry->correctedWordErrorRate = -1.0;
    entry->correctedSubstitutions = entry->correctedDeletions = entry->correctedInsertions = 0;
    if (boundedTranscript.isEmpty()) {
        entry->status = QStringLiteral("Failed");
        entry->wordErrorRate = -1.0;
    } else {
        score(entry->expected, boundedTranscript, &entry->substitutions, &entry->deletions, &entry->insertions, &entry->wordErrorRate);
        entry->status = workerError.isEmpty() && entry->wordErrorRate == 0.0 ? QStringLiteral("Passed") : QStringLiteral("Completed");
    }
    const QString correctionConfiguration = m_corrector ? m_corrector->configuration() : QStringLiteral("correction-unconfigured");
    entry->resultConfiguration = m_provider + QLatin1Char('|') + m_modelPath + QLatin1Char('|') + m_model + QLatin1Char('|') + m_vocabulary + QLatin1Char('|') + m_acceleration + QLatin1Char('|') + correctionConfiguration;
    entry->resultCredentialHash = QString::fromLatin1(QCryptographicHash::hash(m_apiKey.toUtf8(), QCryptographicHash::Sha256).toHex());
    retireWorker();
    notifyEntries();
    if (boundedTranscript.isEmpty() || !workerError.isEmpty() || !m_corrector || !m_corrector->enabled()) {
        entry->correctionStatus = !m_corrector || !m_corrector->enabled() ? QStringLiteral("Disabled") : QStringLiteral("Skipped");
        persist();
        QTimer::singleShot(0, this, [this, generation] { if (m_busy && generation == m_generation) startNext(generation); });
        return;
    }
    entry->correctionStatus = QStringLiteral("Running");
    persist();
    const quint64 correctionGeneration = ++m_correctionGeneration;
    m_correctionJob = m_corrector->correct(boundedTranscript, ContentScope::withoutCollection(), this,
        [this, generation, correctionGeneration, id](std::expected<QString, struct ProviderError> result) {
            if (!m_busy || generation != m_generation || correctionGeneration != m_correctionGeneration
                || m_current < 0 || m_current >= m_queue.size() || m_queue.at(m_current) != id) return;
            struct Entry *const current = find(id);
            if (!current) return;
            m_correctionJob = 0;
            if (result) {
                current->correctedTranscript = result.value().left(16384);
                score(current->expected, current->correctedTranscript, &current->correctedSubstitutions,
                    &current->correctedDeletions, &current->correctedInsertions, &current->correctedWordErrorRate);
                current->correctionStatus = QStringLiteral("Applied");
            } else {
                current->correctionStatus = QStringLiteral("Failed");
                current->correctionError = result.error().code + QStringLiteral(": ") + result.error().message;
                current->correctionErrorDetail = result.error().detail;
            }
            persist();
            notifyEntries();
            QTimer::singleShot(0, this, [this, generation] { if (m_busy && generation == m_generation) startNext(generation); });
        }, true);
}

void CustomSttTests::retireWorker() {
    const QPointer<VoiceWorker> worker = m_worker;
    const QPointer<QThread> thread = m_thread;
    m_worker = nullptr;
    m_thread = nullptr;
    if (worker && thread) {
        thread->requestInterruption();
        QMetaObject::invokeMethod(worker, [worker, thread] { if (worker) worker->shutdown(); if (thread) thread->quit(); }, Qt::QueuedConnection);
    }
}

void CustomSttTests::score(const QString &expected, const QString &actual, int *substitutions, int *deletions, int *insertions, double *wer) {
    const QStringList a = normalizedWords(expected).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const QStringList b = normalizedWords(actual).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const int rows = a.size() + 1;
    const int columns = b.size() + 1;
    QVector<int> cost(rows * columns);
    QVector<char> operation(rows * columns, 0);
    for (int i = 0; i < rows; ++i) cost[i * columns] = i;
    for (int j = 0; j < columns; ++j) cost[j] = j;
    for (int i = 1; i < rows; ++i) for (int j = 1; j < columns; ++j) {
        const int substitution = cost[(i - 1) * columns + j - 1] + (a.at(i - 1) == b.at(j - 1) ? 0 : 1);
        const int deletion = cost[(i - 1) * columns + j] + 1;
        const int insertion = cost[i * columns + j - 1] + 1;
        const int value = std::min({substitution, deletion, insertion});
        cost[i * columns + j] = value;
        operation[i * columns + j] = value == substitution ? 0 : value == deletion ? 1 : 2;
    }
    int i = a.size(), j = b.size(), s = 0, d = 0, ins = 0;
    while (i > 0 || j > 0) { const char op = i > 0 && j > 0 ? operation[i * columns + j] : i > 0 ? 1 : 2; if (op == 0) { if (a.at(i - 1) != b.at(j - 1)) ++s; --i; --j; } else if (op == 1) { ++d; --i; } else { ++ins; --j; } }
    *substitutions = s; *deletions = d; *insertions = ins;
    *wer = a.isEmpty() ? (b.isEmpty() ? 0.0 : 1.0) : static_cast<double>(s + d + ins) / a.size();
}
