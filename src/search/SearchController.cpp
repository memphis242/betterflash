#include "SearchController.h"
#include "SearchWorker.h"
#include "core/appcontroller.h"
#include "core/contentscope.h"
#include "core/DiagnosticLog.h"
#include "integrations/ApiKeyBinding.h"
#include "integrations/ApiKeyRegistry.h"
#include "integrations/Summarizer.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QSet>
#include <QStandardPaths>
#include <QUrl>
#include <utility>

namespace {
bool geminiEndpoint(const QUrl &url, const QString &model) {
    return url.scheme() == QStringLiteral("https") && url.host() == QStringLiteral("generativelanguage.googleapis.com")
        && url.port(-1) == -1 && url.path() == QStringLiteral("/v1beta/models/gemini-embedding-2:batchEmbedContents")
        && model == QStringLiteral("gemini-embedding-2");
}
QJsonObject embeddingPayload(const QJsonArray &texts, const QList<bool> &queries, const QString &model, const bool gemini) {
    if (!gemini) return {{QStringLiteral("model"), model}, {QStringLiteral("input"), texts}, {QStringLiteral("encoding_format"), QStringLiteral("float")}};
    Q_ASSERT(texts.size() == queries.size());
    QJsonArray requests;
    for (qsizetype i = 0; i < texts.size(); ++i) {
        const QString prefix = queries.at(i) ? QStringLiteral("task: search result | query: ") : QStringLiteral("title: none | text: ");
        requests.append(QJsonObject{{QStringLiteral("model"), QStringLiteral("models/gemini-embedding-2")},
            {QStringLiteral("content"), QJsonObject{{QStringLiteral("parts"), QJsonArray{QJsonObject{{QStringLiteral("text"), prefix + texts.at(i).toString()}}}}}}});
    }
    return {{QStringLiteral("requests"), requests}};
}
QJsonArray embeddingData(const QJsonDocument &document, bool gemini) {
    if (!gemini) return document.object().value(QStringLiteral("data")).toArray();
    const QJsonArray entries = document.object().value(QStringLiteral("embeddings")).toArray();
    QJsonArray result;
    for (qsizetype i = 0; i < entries.size(); ++i)
        result.append(QJsonObject{{QStringLiteral("index"), int(i)}, {QStringLiteral("embedding"), entries.at(i).toObject().value(QStringLiteral("values"))}});
    return result;
}
QString digest(const QString &value) {
    return QString::fromLatin1(QCryptographicHash::hash(value.toUtf8(), QCryptographicHash::Sha256).toHex());
}
QString remoteFailureDetail(const QNetworkReply *reply, const QByteArray &body, const QString &credential) {
    QString response = QString::fromUtf8(body);
    QString network = reply->errorString();
    if (!credential.isEmpty()) {
        response.replace(credential, QStringLiteral("[redacted]"));
        network.replace(credential, QStringLiteral("[redacted]"));
    }
    if (auto *const log = DiagnosticLog::instance()) {
        response = log->redact(response);
        network = log->redact(network);
    }
    const bool truncated = response.size() > 16000;
    response = response.left(16000);
    return QStringLiteral("Endpoint: %1\nHTTP status: %2\nNetwork: %3\nResponse body%4:\n%5")
        .arg(reply->url().toString(QUrl::RemoveUserInfo | QUrl::RemoveQuery | QUrl::RemoveFragment))
        .arg(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt())
        .arg(network.left(1000), truncated ? QStringLiteral(" (truncated)") : QString(),
             response.isEmpty() ? QStringLiteral("(empty)") : response);
}
QString remoteFailureMessage(const int code) {
    if (code == 401) return QStringLiteral("The embedding provider rejected the API key (HTTP 401). Replace the key in Search settings.");
    if (code == 403) return QStringLiteral("The embedding provider denied access (HTTP 403). Check the key's permissions and model access.");
    if (code == 429) return QStringLiteral("The embedding provider rate limit was reached (HTTP 429). Wait and retry.");
    if (code >= 500) return QStringLiteral("The embedding provider returned HTTP %1. Try again or check its service status.").arg(code);
    if (code > 0) return QStringLiteral("The embedding provider returned HTTP %1. Check the endpoint and model compatibility.").arg(code);
    return QStringLiteral("The embedding provider could not be reached. Check the endpoint and connection, then retry.");
}
bool validEndpoint(const QUrl &url) {
    const bool loopback = url.host() == QStringLiteral("localhost") || url.host() == QStringLiteral("127.0.0.1") || url.host() == QStringLiteral("::1");
    return url.isValid() && !url.host().isEmpty() && url.userInfo().isEmpty() && !url.hasFragment() && !url.hasQuery()
        && (url.scheme() == QStringLiteral("https") || (loopback && url.scheme() == QStringLiteral("http")));
}
}

SearchController::SearchController(AppController *app, Summarizer *ai, const QString &dataDirectory, QObject *parent, ApiKeyRegistry *registry)
    : QObject(parent), m_app(app), m_registry(registry ? registry : (ai ? ai->credentialRegistry() : nullptr)),
      m_modelRoot(qEnvironmentVariable("BETTERFLASH_MODEL_DIR", QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/BetterFlash/models"))) {
    Q_ASSERT(m_app && m_registry);
    Q_ASSERT(m_registry);
#ifdef Q_OS_ANDROID
    constexpr bool defaultEnabled = false;
    const QString defaultProvider = QStringLiteral("remote");
#else
    constexpr bool defaultEnabled = true;
    const QString defaultProvider = QStringLiteral("local");
#endif
    m_enabled = m_settings.value(QStringLiteral("search/semanticEnabled"), defaultEnabled).toBool();
    m_provider = m_settings.value(QStringLiteral("search/provider"), defaultProvider).toString();
    if (m_provider != QStringLiteral("remote")) m_provider = QStringLiteral("local");
    m_profile = m_settings.value(QStringLiteral("search/localProfile"), QStringLiteral("automatic")).toString();
    if (m_profile != QStringLiteral("desktop") && m_profile != QStringLiteral("compact")) m_profile = QStringLiteral("automatic");
    m_endpoint = m_settings.value(QStringLiteral("search/endpoint")).toString();
    m_model = m_settings.value(QStringLiteral("search/model")).toString();
#ifdef Q_OS_ANDROID
    if (!m_settings.contains(QStringLiteral("search/endpoint")) && !m_settings.contains(QStringLiteral("search/model"))) {
        m_endpoint = QStringLiteral("https://generativelanguage.googleapis.com/v1beta/models/gemini-embedding-2:batchEmbedContents");
        m_model = QStringLiteral("gemini-embedding-2");
    }
#endif
    configureCredentials();
    static_assert(SearchWorker::channelCount == std::tuple_size_v<decltype(m_channels)>);
    m_worker = new SearchWorker(dataDirectory + QStringLiteral("/search/embeddings.sqlite"),
                                {m_channels[0].epoch, m_channels[1].epoch}, m_testEpoch);
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &SearchWorker::literalReady, this, [this](int channel, quint64 epoch, const QVariantList &hits) {
        struct QueryState &search = state(channel);
        if (epoch != search.epoch->load()) return;
        search.literal = hits; publish(channel);
    });
    connect(m_worker, &SearchWorker::fuzzyReady, this, [this](int channel, quint64 epoch, const QVariantList &hits) {
        struct QueryState &search = state(channel);
        if (epoch != search.epoch->load()) return;
        search.fuzzy = hits; search.lexicalComplete = true; publish(channel);
        if (m_enabled && !search.cards.isEmpty()) {
            search.status = QStringLiteral("Finding related cards"); search.semanticDelay.start();
        } else { search.busy = false; search.status.clear(); }
        notify(channel);
    });
    connect(m_worker, &SearchWorker::semanticReady, this, [this](int channel, quint64 epoch, const QVariantList &hits) {
        struct QueryState &search = state(channel);
        if (epoch != search.epoch->load()) return;
        search.semantic = hits; publish(channel); search.busy = false;
        search.status = search.textOnly == 0 ? QString()
            : QStringLiteral("%1 local only %2 matched by text only").arg(search.textOnly)
                .arg(search.textOnly == 1 ? QStringLiteral("card was") : QStringLiteral("cards were"));
        notify(channel);
    });
    connect(m_worker, &SearchWorker::progress, this, [this](int channel, quint64 epoch, int complete, int total) {
        struct QueryState &search = state(channel);
        if (epoch != search.epoch->load()) return;
        search.status = total ? QStringLiteral("Preparing semantic search: %1 of %2 passages").arg(complete).arg(total)
                              : QStringLiteral("Finding related cards");
        notify(channel);
    });
    connect(m_worker, &SearchWorker::failed, this, [this](int channel, quint64 epoch, const QString &error) {
        if (epoch == state(channel).epoch->load()) setFailure(error, channel);
    });
    connect(m_worker, &SearchWorker::remoteNeeded, this, &SearchController::requestRemote);
    connect(m_worker, &SearchWorker::testFinished, this, [this](quint64 epoch, bool success, const QVariantMap &report, const QString &message) {
        if (epoch != m_testEpoch->load()) return;
        m_testBusy = false;
        m_testReport = report;
        m_testStatus = success ? message : QString();
        m_testError = success ? QString() : message;
        emit testChanged();
    });
    m_thread.setObjectName(QStringLiteral("library-search")); m_thread.start();
    for (int channel = 0; channel < int(m_channels.size()); ++channel) {
        struct QueryState &search = state(channel);
        search.debounce.setSingleShot(true); search.debounce.setInterval(25);
        search.semanticDelay.setSingleShot(true); search.semanticDelay.setInterval(180);
        connect(&search.debounce, &QTimer::timeout, this, [this, channel] { runSearch(channel); });
        connect(&search.semanticDelay, &QTimer::timeout, this, [this, channel] { runSemantic(channel); });
    }
    connect(m_app, &AppController::cardsChanged, this, [this] { restartAll(true); });
    connect(m_app, &AppController::decksChanged, this, [this] { restartAll(true); });
    connect(m_app, &AppController::dueCountsChanged, this, &SearchController::refreshDueCountMetadata);
    m_initialized = true;
}
SearchController::~SearchController() {
    for (int channel = 0; channel < int(m_channels.size()); ++channel) {
        ++*state(channel).epoch; abortRemote(channel);
    }
    stopDownload();
    cancelTest();
    m_thread.quit(); m_thread.wait();
}
struct SearchController::QueryState &SearchController::state(int channel) {
    Q_ASSERT(channel >= 0 && channel < int(m_channels.size()));
    Q_ASSERT(QThread::currentThread() == thread());
    return m_channels[channel];
}
void SearchController::notify(int channel) {
    Q_ASSERT(channel >= 0 && channel < int(m_channels.size()));
    if (channel == 0) emit changed();
    else emit deckChanged();
}
QString SearchController::resolvedProfile() const {
    if (m_profile != QStringLiteral("automatic")) return m_profile;
#ifdef Q_OS_ANDROID
    return QStringLiteral("compact");
#else
    return QStringLiteral("desktop");
#endif
}
QString SearchController::modelLabel() const { return LocalEmbedder::spec(resolvedProfile()).label; }
QString SearchController::modelDirectory() const { return m_modelRoot + QLatin1Char('/') + LocalEmbedder::spec(resolvedProfile()).id; }
bool SearchController::modelReady() const {
    const struct LocalModelSpec spec = LocalEmbedder::spec(resolvedProfile());
    for (const struct ModelAsset &asset : spec.assets) {
        const QFileInfo file(modelDirectory() + QLatin1Char('/') + asset.filename);
        if (!file.isFile() || file.size() != asset.bytes) return false;
    }
    return !spec.assets.isEmpty();
}
bool SearchController::hasApiKey() const { return m_credentials && m_credentials->hasKey(); }
QString SearchController::keyStorageStatus() const { return m_credentials ? m_credentials->storageStatus() : QString(); }
QString SearchController::keyStorageState() const { return m_credentials ? m_credentials->storageState() : QStringLiteral("loading"); }
void SearchController::configureCredentials() {
    if (!m_credentials) {
        m_credentials = m_registry->binding(QStringLiteral("embedding"), this);
        const auto changedExplicitly = [this] {
            if (!m_initialized || m_provider != QStringLiteral("remote")) return;
            m_enabled = false;
            m_settings.setValue(QStringLiteral("search/semanticEnabled"), false);
            cancelTest(); resetTestReport();
            restartAll();
            emit changed();
        };
        connect(m_credentials, &ApiKeyBinding::selectionEdited, this, changedExplicitly);
        connect(m_registry, &ApiKeyRegistry::credentialEdited, this, [this, changedExplicitly](const QString &id) {
            if (id == m_credentials->selectedKeyId() || id == m_credentials->ownKeyId()) changedExplicitly();
        });
        connect(m_credentials, &ApiKeyBinding::changed, this, [this] {
            const QString id = m_credentials->selectedKeyId();
            const QString key = m_credentials->key();
            const bool resolvedChanged = id != m_lastCredentialId || key != m_lastCredentialKey;
            m_lastCredentialId = id;
            m_lastCredentialKey = key;
            if (resolvedChanged && m_initialized && m_provider == QStringLiteral("remote")) {
                cancelTest(); resetTestReport(); restartAll();
            }
            emit changed();
        });
    }
    m_credentials->setEndpoint(m_endpoint);
}
void SearchController::setSemanticEnabled(bool enabled) {
    if (m_enabled == enabled) return;
    cancelTest(); resetTestReport();
    m_enabled = enabled; m_settings.setValue(QStringLiteral("search/semanticEnabled"), enabled);
    if (!enabled) stopDownload();
    restartAll(); emit changed();
}
void SearchController::setProvider(const QString &provider) {
    if (provider == m_provider || (provider != QStringLiteral("local") && provider != QStringLiteral("remote"))) return;
    cancelTest(); resetTestReport();
    if (provider == QStringLiteral("remote")) {
        m_enabled = false; m_settings.setValue(QStringLiteral("search/semanticEnabled"), false);
    }
    m_provider = provider; m_settings.setValue(QStringLiteral("search/provider"), provider);
    stopDownload(); restartAll(); emit changed();
}
void SearchController::setLocalProfile(const QString &profile) {
    if (profile == m_profile || (profile != QStringLiteral("automatic") && profile != QStringLiteral("desktop") && profile != QStringLiteral("compact"))) return;
    cancelTest(); resetTestReport(); stopDownload(); m_profile = profile; m_downloadCanceled = false;
    m_settings.setValue(QStringLiteral("search/localProfile"), profile); restartAll(); emit changed();
}
bool SearchController::setRemoteConnection(const QString &endpoint, const QString &model) {
    const QString cleanEndpoint = endpoint.trimmed();
    const QString cleanModel = model.trimmed();
    const QUrl url(cleanEndpoint);
    if (!cleanEndpoint.isEmpty() && !validEndpoint(url)) { setFailure(QStringLiteral("SEARCH_ENDPOINT: Enter an HTTPS embeddings endpoint, or HTTP on localhost, without credentials or query parameters.")); return false; }
    if (cleanModel.size() > 256) { setFailure(QStringLiteral("SEARCH_MODEL: Use a model identifier of at most 256 characters.")); return false; }
    if (m_provider == QStringLiteral("remote") && (m_endpoint != cleanEndpoint || m_model != cleanModel)) {
        m_enabled = false; m_settings.setValue(QStringLiteral("search/semanticEnabled"), false);
    }
    m_endpoint = cleanEndpoint; m_model = cleanModel;
    m_settings.setValue(QStringLiteral("search/endpoint"), m_endpoint);
    m_settings.setValue(QStringLiteral("search/model"), m_model);
    configureCredentials();
    cancelTest(); resetTestReport(); restartAll(); emit changed();
    return true;
}
void SearchController::clearApiKey() {
    if (m_provider == QStringLiteral("remote")) { cancelTest(); resetTestReport(); }
    m_credentials->clearKey();
}
void SearchController::rebuildIndex() {
    restartAll(true);
    for (struct QueryState &search : m_channels) search.debounce.stop();
    QMetaObject::invokeMethod(m_worker, [worker = m_worker] { worker->clearCache(); }, Qt::QueuedConnection);
    for (int channel = 0; channel < int(m_channels.size()); ++channel) {
        struct QueryState &search = state(channel);
        if (search.active && !search.query.trimmed().isEmpty()) search.debounce.start();
        search.status = QStringLiteral("Rebuilding the search cache"); notify(channel);
    }
}
void SearchController::resetTestReport() {
    m_testReport.clear();
    m_testStatus.clear();
    m_testError.clear();
    emit testChanged();
}

void SearchController::testModel() {
    cancelTest();
    const quint64 epoch = ++*m_testEpoch;
    m_testBusy = true;
    m_testReport = QVariantMap{{QStringLiteral("outcome"), QStringLiteral("running")},
        {QStringLiteral("input"), QStringLiteral("Multiplication combines equal groups of quantities.")},
        {QStringLiteral("expected"), QStringLiteral("The related sentence should be more similar than the unrelated sentence; vectors should be normalized.")}};
    m_testStatus = QStringLiteral("Testing model connection and embeddings");
    m_testError.clear();
    emit testChanged();
    if (m_provider != QStringLiteral("remote")) {
        if (!modelReady()) {
            m_testBusy = false;
            m_testReport.insert(QStringLiteral("outcome"), QStringLiteral("failed"));
            m_testReport.insert(QStringLiteral("details"), QStringLiteral("SEARCH_TEST_MODEL_MISSING: Download the selected local embedding model before testing it."));
            m_testError = QStringLiteral("SEARCH_TEST_MODEL_MISSING: Download the selected local embedding model before testing it.");
            m_testStatus.clear();
            emit testChanged();
            return;
        }
        QMetaObject::invokeMethod(m_worker, [worker = m_worker, epoch, profile = resolvedProfile(), directory = modelDirectory()] {
            worker->testLocal(epoch, profile, directory);
        }, Qt::QueuedConnection);
        return;
    }
    const QUrl endpoint(m_endpoint);
    if (!validEndpoint(endpoint) || m_model.isEmpty()) {
        m_testBusy = false; m_testStatus.clear();
        m_testError = QStringLiteral("SEARCH_TEST_ENDPOINT: Configure a valid embedding endpoint and model before testing.");
        m_testReport.insert(QStringLiteral("outcome"), QStringLiteral("failed"));
        m_testReport.insert(QStringLiteral("details"), m_testError);
        emit testChanged(); return;
    }
    QByteArray authorization;
    if (m_credentials->hasKey()) authorization = "Bearer " + m_credentials->key().toUtf8();
    if (authorization.isEmpty() && endpoint.scheme() != QStringLiteral("http")) {
        m_testBusy = false; m_testStatus.clear();
        m_testError = QStringLiteral("SEARCH_TEST_KEY: Configure an embedding API key before testing this endpoint.");
        m_testReport.insert(QStringLiteral("outcome"), QStringLiteral("failed"));
        m_testReport.insert(QStringLiteral("details"), m_testError);
        emit testChanged(); return;
    }
    QNetworkRequest request(endpoint);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(30000);
    const bool gemini = geminiEndpoint(endpoint, m_model);
    if (!authorization.isEmpty()) {
        if (gemini) request.setRawHeader("x-goog-api-key", m_credentials->key().toUtf8());
        else request.setRawHeader("Authorization", authorization);
    }
    const QJsonArray input{
        QStringLiteral("Multiplication combines equal groups of quantities."),
        QStringLiteral("Multiplying numbers finds the total in repeated groups."),
        QStringLiteral("A recipe uses flour, water, yeast, and a warm oven.")};
    const QJsonObject payload = embeddingPayload(input, {true, false, false}, m_model, gemini);
    m_testBody.clear();
    m_testReport.insert(QStringLiteral("input"), input.at(0).toString());
    m_testReport.insert(QStringLiteral("expected"), QStringLiteral("The related sentence should be more similar than the unrelated sentence. Usable vectors are normalized locally for cosine comparison."));
    m_testReply = m_network.post(request, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    QNetworkReply *const reply = m_testReply;
    reply->setReadBufferSize(1024 * 1024);
    QTimer::singleShot(30000, reply, [this, reply] {
        if (m_testReply == reply && !reply->isFinished()) reply->abort();
    });
    connect(reply, &QIODevice::readyRead, this, [this, reply] {
        if (m_testReply != reply) return;
        m_testBody.append(reply->readAll());
        if (m_testBody.size() > 1024 * 1024) reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, epoch, input, gemini] {
        if (m_testReply != reply) return;
        m_testBody.append(reply->readAll());
        m_testReply = nullptr; reply->deleteLater();
        const QByteArray body = std::exchange(m_testBody, {});
        if (epoch != m_testEpoch->load()) return;
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        auto fail = [this](const QString &message) {
            m_testBusy = false; m_testStatus.clear(); m_testError = message;
            m_testReport.insert(QStringLiteral("outcome"), QStringLiteral("failed"));
            m_testReport.insert(QStringLiteral("details"), message); emit testChanged();
        };
        if (body.size() > 1024 * 1024) {
            fail(QStringLiteral("SEARCH_TEST_RESPONSE_LIMIT: The embedding test response exceeded 1 MiB. Check the endpoint and model.")); return;
        }
        if (reply->error() != QNetworkReply::NoError || code < 200 || code >= 300) {
            const QString message = remoteFailureMessage(code);
            m_testBusy = false; m_testStatus.clear();
            m_testError = QStringLiteral("SEARCH_TEST_HTTP_%1: %2").arg(code).arg(message);
            m_testReport.insert(QStringLiteral("outcome"), QStringLiteral("failed"));
            m_testReport.insert(QStringLiteral("errorCode"), QStringLiteral("SEARCH_TEST_HTTP_%1").arg(code));
            m_testReport.insert(QStringLiteral("errorMessage"), message);
            m_testReport.insert(QStringLiteral("details"), remoteFailureDetail(reply, body, m_credentials->key()));
            emit testChanged(); return;
        }
        QJsonParseError parse;
        const QJsonArray data = embeddingData(QJsonDocument::fromJson(body, &parse), gemini);
        if (parse.error != QJsonParseError::NoError || data.size() != 3) {
            fail(QStringLiteral("SEARCH_TEST_RESPONSE: The endpoint did not return three indexed embedding vectors.")); return;
        }
        std::array<QVector<float>, 3> vectors;
        QSet<int> indices;
        for (const QJsonValue &entry : data) {
            const QJsonObject object = entry.toObject();
            const QJsonValue position = object.value(QStringLiteral("index"));
            const int index = position.toInt(-1);
            if (!position.isDouble() || position.toDouble() != index || index < 0 || index >= 3 || indices.contains(index)) {
                fail(QStringLiteral("SEARCH_TEST_RESPONSE: The endpoint returned invalid vector indexes.")); return;
            }
            indices.insert(index);
            const QJsonArray values = object.value(QStringLiteral("embedding")).toArray();
            if (values.isEmpty() || values.size() > 16384) { fail(QStringLiteral("SEARCH_TEST_RESPONSE: The endpoint returned an invalid embedding vector.")); return; }
            QVector<float> vector; vector.reserve(values.size()); double norm = 0;
            for (const QJsonValue &value : values) {
                if (!value.isDouble() || !std::isfinite(value.toDouble())) { fail(QStringLiteral("SEARCH_TEST_RESPONSE: The endpoint returned a nonnumeric vector.")); return; }
                const float number = float(value.toDouble()); vector.append(number); norm += double(number) * number;
            }
            if (!std::isfinite(norm) || norm <= 1e-20) { fail(QStringLiteral("SEARCH_TEST_RESPONSE: The endpoint returned a zero vector.")); return; }
            const float scale = float(1.0 / std::sqrt(norm)); for (float &value : vector) value *= scale;
            vectors[static_cast<size_t>(index)] = std::move(vector);
        }
        if (vectors[1].size() != vectors[0].size() || vectors[2].size() != vectors[0].size()) {
            fail(QStringLiteral("SEARCH_TEST_DIMENSIONS: The endpoint returned inconsistent vector dimensions.")); return;
        }
        double self = 0, related = 0, unrelated = 0;
        for (qsizetype index = 0; index < vectors[0].size(); ++index) {
            self += double(vectors[0][index]) * vectors[0][index];
            related += double(vectors[0][index]) * vectors[1][index];
            unrelated += double(vectors[0][index]) * vectors[2][index];
        }
        QVariantMap relatedReport{{QStringLiteral("label"), QStringLiteral("Related text")}, {QStringLiteral("query"), input.at(0).toString()},
            {QStringLiteral("text"), input.at(1).toString()}, {QStringLiteral("similarity"), related}};
        QVariantMap unrelatedReport{{QStringLiteral("label"), QStringLiteral("Unrelated text")}, {QStringLiteral("query"), input.at(0).toString()},
            {QStringLiteral("text"), input.at(2).toString()}, {QStringLiteral("similarity"), unrelated}};
        m_testReport.insert(QStringLiteral("comparisons"), QVariantList{relatedReport, unrelatedReport});
        m_testReport.insert(QStringLiteral("output"), QStringLiteral("%1-dimensional vectors; normalized locally for cosine comparison").arg(vectors[0].size()));
        if (indices.size() != 3 || !std::isfinite(self) || std::abs(self - 1.0) > 0.01
            || !std::isfinite(related) || !std::isfinite(unrelated) || related <= unrelated) {
            fail(QStringLiteral("SEARCH_TEST_RESPONSE: The endpoint did not preserve related-text similarity.")); return;
        }
        m_testBusy = false;
        m_testReport.insert(QStringLiteral("outcome"), QStringLiteral("passed"));
        m_testStatus = QStringLiteral("Endpoint returned %1-dimensional vectors. Normalized locally; related-text similarity: %2; unrelated-text similarity: %3.")
            .arg(vectors[0].size()).arg(related, 0, 'f', 3).arg(unrelated, 0, 'f', 3);
        m_testError.clear(); emit testChanged();
    });
}

void SearchController::cancelTest() {
    ++*m_testEpoch;
    if (m_testReply) { m_testReply->disconnect(this); m_testReply->abort(); m_testReply->deleteLater(); m_testReply = nullptr; }
    m_testBody.clear();
    m_testAfterDownload = false;
    if (!m_testBusy) return;
    m_testBusy = false; m_testStatus = QStringLiteral("Model test canceled");
    m_testReport.insert(QStringLiteral("outcome"), QStringLiteral("canceled")); emit testChanged();
}
void SearchController::setActive(bool active) {
    struct QueryState &search = state(0);
    if (search.active == active) return;
    search.active = active; restart(0);
}
void SearchController::setSearch(const QString &deckId, const QString &query) {
    struct QueryState &search = state(0);
    if (search.deck == deckId && search.query == query && search.scope == QStringLiteral("deck")) return;
    search.deck = deckId; search.query = query; search.scope = QStringLiteral("deck"); restart(0, true);
}
void SearchController::setSearchScope(const QString &deckId, const QString &query, const QString &scope) {
    if (scope != QStringLiteral("deck") && scope != QStringLiteral("subdecks")
        && scope != QStringLiteral("collection")) {
        setFailure(QStringLiteral("SEARCH_SCOPE: Choose this deck, its subdecks, or the whole collection."));
        return;
    }
    struct QueryState &search = state(0);
    if (search.deck == deckId && search.query == query && search.scope == scope) return;
    search.deck = deckId;
    search.query = query;
    search.scope = scope;
    restart(0, true);
}
void SearchController::setCardFilter(const QVariantList &cardIds, bool enabled, bool preserveContext) {
    QSet<QString> ids;
    if (enabled) {
        for (const QVariant &entry : cardIds) {
            const QString id = entry.toString();
            if (!id.isEmpty()) ids.insert(id);
        }
    }
    if (m_cardFilterEnabled == enabled && m_cardFilter == ids) return;
    m_cardFilterEnabled = enabled; m_cardFilter = ids; restart(0, !preserveContext, preserveContext);
}
void SearchController::setDeckSearchActive(bool active) {
    struct QueryState &search = state(1);
    if (search.active == active) return;
    search.active = active; restart(1);
}
void SearchController::setDeckSearch(const QString &query) {
    struct QueryState &search = state(1);
    if (search.query == query) return;
    search.query = query; restart(1, true);
}
void SearchController::retryDeckSearch() {
    m_downloadCanceled = false; restart(1);
}
void SearchController::restartAll(bool clearResults) {
    for (int channel = 0; channel < int(m_channels.size()); ++channel) restart(channel, clearResults);
}
void SearchController::refreshDueCountMetadata() {
    QHash<QString, int> dueCountByCard;
    for (const QVariant &entry : m_app->cards()) {
        const QVariantMap card = entry.toMap();
        const QString id = card.value(QStringLiteral("id")).toString();
        if (!id.isEmpty()) dueCountByCard.insert(id, card.value(QStringLiteral("dueCount")).toInt());
    }
    for (int channel = 0; channel < int(m_channels.size()); ++channel) {
        struct QueryState &search = state(channel);
        for (auto it = search.cards.begin(); it != search.cards.end(); ++it) {
            const auto latest = dueCountByCard.constFind(it.key());
            if (latest == dueCountByCard.cend() || it.value().value(QStringLiteral("dueCount")).toInt() == *latest) continue;
            it.value().insert(QStringLiteral("dueCount"), *latest);
        }
        bool resultsUpdated = false;
        for (qsizetype index = 0; index < search.results.size(); ++index) {
            QVariantMap result = search.results.at(index).toMap();
            const auto latest = dueCountByCard.constFind(result.value(QStringLiteral("id")).toString());
            if (latest == dueCountByCard.cend() || result.value(QStringLiteral("dueCount")).toInt() == *latest) continue;
            result.insert(QStringLiteral("dueCount"), *latest);
            search.results[index] = result;
            resultsUpdated = true;
        }
        if (!resultsUpdated) continue;
        if (channel == 0) emit resultsSnapshotChanged();
        else emit deckResultsSnapshotChanged();
    }
}
void SearchController::restart(int channel, bool clearResults, bool preserveContext) {
    Q_ASSERT(!preserveContext || !clearResults);
    struct QueryState &search = state(channel);
    search.preserveContext = preserveContext;
    ++*search.epoch; search.debounce.stop(); search.semanticDelay.stop(); abortRemote(channel);
    search.busy = false; search.lexicalComplete = false; search.semanticStarted = false;
    search.error.clear(); search.errorDetail.clear(); search.status.clear();
    if (!preserveContext) { search.literal.clear(); search.fuzzy.clear(); search.semantic.clear(); }
    if (clearResults) {
        if (channel == 0) emit resultsAboutToChange();
        search.results.clear();
        if (channel == 0) { emit resultsSnapshotChanged(); emit resultsChanged(); }
        else { emit deckResultsSnapshotChanged(); emit deckResultsChanged(); }
    }
    if (search.query.size() > 256) { setFailure(QStringLiteral("SEARCH_QUERY_LENGTH: Keep the search query to 256 characters or fewer."), channel); return; }
    if (search.active && !search.query.trimmed().isEmpty()) {
        search.busy = true; search.status = QStringLiteral("Finding text matches"); search.debounce.start();
    }
    notify(channel);
}
void SearchController::runSearch(int channel) {
    struct QueryState &search = state(channel);
    const quint64 epoch = search.epoch->load();
    const QVariantList snapshot = m_app->cards(); const QVariantList decks = m_app->decks();
    QVariantList cards;
    QSet<QString> allowedDecks;
    if (channel == 0 && !search.deck.isEmpty() && search.scope != QStringLiteral("collection")) {
        allowedDecks.insert(search.deck);
        if (search.scope == QStringLiteral("subdecks")) {
            QHash<QString, QStringList> children;
            for (const QVariant &entry : decks) {
                const QVariantMap deck = entry.toMap();
                const QString id = deck.value(QStringLiteral("id")).toString();
                const QString parentId = deck.value(QStringLiteral("parentId")).toString();
                if (!id.isEmpty() && !parentId.isEmpty()) children[parentId].append(id);
            }
            QStringList pending{search.deck};
            while (!pending.isEmpty()) {
                const QString parentId = pending.takeLast();
                for (const QString &childId : children.value(parentId)) {
                    if (allowedDecks.contains(childId)) continue;
                    allowedDecks.insert(childId);
                    pending.append(childId);
                }
            }
        }
    }
    search.cards.clear();
    for (const QVariant &entry : snapshot) {
        const QVariantMap card = entry.toMap();
        const QString id = card.value(QStringLiteral("id")).toString();
        if (channel == 1 && !search.deck.isEmpty() && card.value(QStringLiteral("deckId")).toString() != search.deck) continue;
        if (channel == 0 && search.scope != QStringLiteral("collection") && !search.deck.isEmpty()
            && !allowedDecks.contains(card.value(QStringLiteral("deckId")).toString())) continue;
        if (channel == 0 && m_cardFilterEnabled && !m_cardFilter.contains(id)) continue;
        search.cards.insert(id, card); cards.append(card);
    }
    QMetaObject::invokeMethod(m_worker, [worker = m_worker, channel, epoch, cards, decks, snapshot, deck = channel == 0 ? QString{} : search.deck, query = search.query] {
        worker->search(channel, epoch, cards, decks, deck, query, snapshot);
    }, Qt::QueuedConnection);
}
void SearchController::publish(int channel) {
    struct QueryState &search = state(channel);
    static const QStringList tiers{QStringLiteral("exact"), QStringLiteral("prefix"), QStringLiteral("contains"), QStringLiteral("fuzzy"), QStringLiteral("semantic")};
    static const QStringList groups{QStringLiteral("Exact matches"), QStringLiteral("Prefix matches"), QStringLiteral("Contains your query"), QStringLiteral("Similar spelling"), QStringLiteral("Related meaning")};
    QVariantList next; QSet<QString> seen; int previousTier = -1;
    const QVariantList all = search.literal + search.fuzzy + search.semantic;
    for (const QVariant &entry : all) {
        const QVariantMap hit = entry.toMap(); const QString id = hit.value(QStringLiteral("id")).toString();
        const int tier = hit.value(QStringLiteral("tier")).toInt();
        if (seen.contains(id) || !search.cards.contains(id) || tier < 0 || tier >= tiers.size()) continue;
        seen.insert(id); QVariantMap card = search.cards.value(id);
        card.insert(QStringLiteral("searchTier"), tiers[tier]); card.insert(QStringLiteral("searchGroup"), groups[tier]);
        card.insert(QStringLiteral("searchScore"), hit.value(QStringLiteral("score")));
        card.insert(QStringLiteral("groupStart"), tier != previousTier); previousTier = tier;
        next.append(card);
    }
    if (channel == 0 && !search.preserveContext) emit resultsAboutToChange();
    search.results = next;
    if (channel == 0) {
        emit resultsSnapshotChanged();
        if (!search.preserveContext) emit resultsChanged();
    } else {
        emit deckResultsSnapshotChanged();
        if (!search.preserveContext) emit deckResultsChanged();
    }
}
void SearchController::runSemantic(int channel) {
    struct QueryState &search = state(channel);
    if (!search.active || !m_enabled || !search.lexicalComplete || search.semanticStarted || search.query.trimmed().isEmpty() || search.cards.isEmpty()) return;
    const bool remote = m_provider == QStringLiteral("remote");
    if (!remote && !modelReady()) {
        if (m_downloading) { search.status = QStringLiteral("Downloading semantic model: %1%").arg(qRound(m_downloadProgress * 100)); notify(channel); return; }
        if (m_downloadCanceled) { search.busy = false; search.status = QStringLiteral("Text matches only. Resume the model download in Search settings."); notify(channel); return; }
        prepareModel(); return;
    }
    search.busy = true; search.semanticStarted = true;
    const quint64 epoch = search.epoch->load();
    const QString profile = resolvedProfile(); const QString directory = modelDirectory();
    QString scope;
    if (remote) {
        const QString id = m_credentials->selectedKeyId();
        const QJsonArray identity{m_endpoint, m_model, id, m_registry->credentialScope(id)};
        scope = QStringLiteral("remote-v3:") + digest(QString::fromUtf8(QJsonDocument(identity).toJson(QJsonDocument::Compact)));
    } else {
        const struct LocalModelSpec spec = LocalEmbedder::spec(profile);
        QString identity = spec.id;
        for (const struct ModelAsset &asset : spec.assets) identity += QString::fromLatin1(asset.sha256);
        scope = QStringLiteral("local-cls-v1:") + digest(identity);
    }
    // Mark changes emit cardsChanged or decksChanged, which restart the search
    // under a new epoch before another batch can be requested.
    QSet<QString> excluded;
    if (remote) {
        const LocalOnlyIndex marks(m_app);
        for (auto it = search.cards.cbegin(); it != search.cards.cend(); ++it)
            if (marks.restrictsCard(it.key())) excluded.insert(it.key());
    }
    search.textOnly = excluded.size();
    QMetaObject::invokeMethod(m_worker, [worker = m_worker, channel, epoch, profile, directory, scope, remote, excluded] {
        worker->semantic(channel, epoch, profile, directory, scope, remote, excluded);
    }, Qt::QueuedConnection);
}
void SearchController::setFailure(const QString &message, int channel, const QString &detail) {
    struct QueryState &search = state(channel);
    search.error = message; search.errorDetail = detail; search.busy = false; search.status = QStringLiteral("Text matches remain available"); notify(channel);
}
void SearchController::setSharedFailure(const QString &message) {
    for (int channel = 0; channel < int(m_channels.size()); ++channel) setFailure(message, channel);
}
void SearchController::setDownloadStatus(const QString &message) {
    for (int channel = 0; channel < int(m_channels.size()); ++channel) {
        struct QueryState &search = state(channel);
        if ((search.busy && search.lexicalComplete && !search.semanticStarted)
            || (channel == 0 && (!search.active || search.query.trimmed().isEmpty()))) {
            search.status = message;
        }
        notify(channel);
    }
}
void SearchController::abortRemote(int channel) {
    struct QueryState &search = state(channel);
    if (search.remoteReply) {
        search.remoteReply->disconnect(this); search.remoteReply->abort(); search.remoteReply->deleteLater(); search.remoteReply = nullptr;
    }
    search.remoteBody.clear();
}
void SearchController::requestRemote(int channel, quint64 epoch, const QStringList &texts, const QList<bool> &queries) {
    Q_ASSERT(texts.size() == queries.size());
    struct QueryState &search = state(channel);
    if (epoch != search.epoch->load() || m_provider != QStringLiteral("remote") || !m_enabled) return;
    const QUrl endpoint(m_endpoint);
    if (!validEndpoint(endpoint) || m_model.isEmpty()) { setFailure(QStringLiteral("SEARCH_ENDPOINT: Configure an embedding endpoint and model in Search settings."), channel); return; }
    QByteArray authorization;
    if (m_credentials->hasKey()) authorization = "Bearer " + m_credentials->key().toUtf8();
    if (authorization.isEmpty() && endpoint.scheme() != QStringLiteral("http")) { setFailure(QStringLiteral("SEARCH_KEY: Add a key for the embedding service in Search settings."), channel); return; }
    QNetworkRequest request(endpoint);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(45000);
    const bool gemini = geminiEndpoint(endpoint, m_model);
    if (!authorization.isEmpty()) {
        if (gemini) request.setRawHeader("x-goog-api-key", m_credentials->key().toUtf8());
        else request.setRawHeader("Authorization", authorization);
    }
    QJsonArray input; for (const QString &text : texts) input.append(text);
    const QJsonObject payload = embeddingPayload(input, queries, m_model, gemini);
    search.remoteBody.clear(); search.remoteReply = m_network.post(request, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    QNetworkReply *const reply = search.remoteReply;
    reply->setReadBufferSize(1024 * 1024);
    connect(reply, &QIODevice::readyRead, this, [this, reply, channel] {
        struct QueryState &search = state(channel);
        if (search.remoteReply != reply) return;
        search.remoteBody.append(reply->readAll());
        if (search.remoteBody.size() > 8 * 1024 * 1024) reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, channel, epoch, count = texts.size(), gemini] {
        struct QueryState &search = state(channel);
        if (search.remoteReply != reply) return;
        search.remoteBody.append(reply->readAll());
        const QByteArray body = std::exchange(search.remoteBody, {});
        search.remoteReply = nullptr; reply->deleteLater();
        if (epoch != search.epoch->load()) return;
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (body.size() > 8 * 1024 * 1024) {
            setFailure(QStringLiteral("SEARCH_RESPONSE_LIMIT: The embedding response exceeded 8 MiB. Check the endpoint and model."), channel); return;
        }
        if (reply->error() != QNetworkReply::NoError || code < 200 || code >= 300) {
            setFailure(QStringLiteral("SEARCH_HTTP_%1: %2").arg(code).arg(remoteFailureMessage(code)), channel,
                       remoteFailureDetail(reply, body, m_credentials->key())); return;
        }
        QJsonParseError parse;
        const QJsonDocument document = QJsonDocument::fromJson(body, &parse);
        const QJsonArray data = embeddingData(document, gemini);
        if (parse.error != QJsonParseError::NoError || data.size() != count) { setFailure(QStringLiteral("SEARCH_RESPONSE: The provider did not return the expected embedding list. Use a compatible embeddings endpoint."), channel); return; }
        QVariantList vectors; vectors.resize(count); QSet<int> indices;
        for (const QJsonValue &entry : data) {
            const QJsonObject item = entry.toObject();
            const QJsonValue position = item.value(QStringLiteral("index"));
            const int index = position.toInt(-1); const QJsonArray values = item.value(QStringLiteral("embedding")).toArray();
            if (!position.isDouble() || position.toDouble() != index || index < 0 || index >= count || indices.contains(index) || values.isEmpty() || values.size() > 16384) { setFailure(QStringLiteral("SEARCH_RESPONSE: The provider returned malformed embeddings. Check model compatibility."), channel); return; }
            for (const QJsonValue &value : values) if (!value.isDouble()) { setFailure(QStringLiteral("SEARCH_RESPONSE: The provider returned nonnumeric embeddings."), channel); return; }
            indices.insert(index); vectors[index] = values.toVariantList();
        }
        QMetaObject::invokeMethod(m_worker, [worker = m_worker, channel, epoch, vectors] { worker->acceptRemote(channel, epoch, vectors); }, Qt::QueuedConnection);
    });
}
void SearchController::prepareModel() {
    if (m_downloading) return;
    m_downloadCanceled = false;
    for (struct QueryState &search : m_channels) { search.error.clear(); search.errorDetail.clear(); }
    m_downloadDirectory = modelDirectory();
    if (!QDir().mkpath(m_downloadDirectory)) { setSharedFailure(QStringLiteral("SEARCH_MODEL_DIRECTORY: Cannot create the model directory. Check storage permissions.")); return; }
    m_downloadAssets = LocalEmbedder::spec(resolvedProfile()).assets;
    m_assetIndex = 0; m_downloadBytes = 0; m_downloadProgress = 0; m_downloading = true;
    downloadNext();
}
void SearchController::downloadNext() {
    if (m_assetIndex >= m_downloadAssets.size()) {
        m_downloading = false; m_downloadProgress = 1; setDownloadStatus(QStringLiteral("Local model ready"));
        if (m_testAfterDownload) {
            m_testAfterDownload = false;
            const quint64 epoch = m_testEpoch->load();
            m_testStatus = QStringLiteral("Testing model connection and embeddings");
            emit testChanged();
            QMetaObject::invokeMethod(m_worker, [worker = m_worker, epoch, profile = resolvedProfile(), directory = modelDirectory()] {
                worker->testLocal(epoch, profile, directory);
            }, Qt::QueuedConnection);
        }
        for (int channel = 0; channel < int(m_channels.size()); ++channel) runSemantic(channel);
        return;
    }
    const struct ModelAsset asset = m_downloadAssets[m_assetIndex];
    const QString path = m_downloadDirectory + QLatin1Char('/') + asset.filename;
    m_downloadFile = std::make_unique<QSaveFile>(path);
    if (!m_downloadFile->open(QIODevice::WriteOnly)) { downloadFailure(QStringLiteral("SEARCH_MODEL_WRITE: Cannot save the model. Check free space and retry.")); return; }
    m_downloadHash = std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);
    m_assetBytes = 0;
    QNetworkRequest request(asset.url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(60000);
    m_downloadReply = m_network.get(request);
    QNetworkReply *const reply = m_downloadReply;
    reply->setReadBufferSize(1024 * 1024);
    setDownloadStatus(QStringLiteral("Downloading %1").arg(modelLabel()));
    connect(reply, &QIODevice::readyRead, this, [this, reply, asset] {
        if (m_downloadReply != reply) return;
        const QByteArray bytes = reply->readAll();
        m_assetBytes += bytes.size();
        if (m_assetBytes > asset.bytes || m_downloadFile->write(bytes) != bytes.size()) { reply->abort(); return; }
        m_downloadHash->addData(bytes);
        qint64 total = 0; for (const struct ModelAsset &part : m_downloadAssets) total += part.bytes;
        m_downloadProgress = total ? double(m_downloadBytes + m_assetBytes) / total : 0;
        setDownloadStatus(QStringLiteral("Downloading semantic model: %1%").arg(qRound(m_downloadProgress * 100)));
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, asset] {
        if (m_downloadReply != reply) return;
        m_downloadReply = nullptr; reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error() != QNetworkReply::NoError || status < 200 || status >= 300) { downloadFailure(QStringLiteral("SEARCH_MODEL_DOWNLOAD: Model download failed. Check the connection and free space, then retry.")); return; }
        if (m_assetBytes != asset.bytes || m_downloadHash->result().toHex() != asset.sha256.toLower()) { downloadFailure(QStringLiteral("SEARCH_MODEL_CHECKSUM: Downloaded model did not match its pinned checksum. Retry the download.")); return; }
        if (!m_downloadFile->commit()) { downloadFailure(QStringLiteral("SEARCH_MODEL_WRITE: Cannot finish saving the model. Check free space and retry.")); return; }
        m_downloadFile.reset(); m_downloadHash.reset();
        m_downloadBytes += m_assetBytes; ++m_assetIndex; downloadNext();
    });
}
void SearchController::stopDownload() {
    if (m_downloadReply) { m_downloadReply->disconnect(this); m_downloadReply->abort(); m_downloadReply->deleteLater(); m_downloadReply = nullptr; }
    m_downloadFile.reset(); m_downloadHash.reset(); m_downloading = false;
}
void SearchController::downloadFailure(const QString &message) {
    stopDownload(); m_downloadCanceled = true; setSharedFailure(message);
    if (m_testAfterDownload) {
        m_testAfterDownload = false; m_testBusy = false; m_testStatus.clear(); m_testError = message; emit testChanged();
    }
}
void SearchController::cancelDownload() {
    stopDownload(); m_downloadCanceled = true;
    if (m_testAfterDownload) {
        m_testAfterDownload = false; m_testBusy = false; m_testStatus.clear();
        m_testError = QStringLiteral("SEARCH_TEST_MODEL: Local model download canceled before testing."); emit testChanged();
    }
    for (int channel = 0; channel < int(m_channels.size()); ++channel) {
        struct QueryState &search = state(channel);
        search.busy = false; search.status = QStringLiteral("Download canceled. Text search is available."); notify(channel);
    }
}
void SearchController::retry() {
    m_downloadCanceled = false; restart(0);
    if (!state(0).active || state(0).query.trimmed().isEmpty()) prepareModel();
}
