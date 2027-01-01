#include "ApiKeyTransfer.h"

#include "ApiKeyRegistry.h"
#include "UsbKeyChannel.h"
#include "UsbKeyTls.h"

#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <algorithm>
#include <utility>

namespace {
constexpr qsizetype maxMessage = 440 * 1024;
constexpr auto timeoutMs = 120000;
const QString retry = QStringLiteral("Close the transfer on both devices and reconnect over USB.");
}

ApiKeyTransfer::ApiKeyTransfer(ApiKeyRegistry *const registry, QObject *parent)
    : QObject(parent), m_registry(registry) {
    Q_ASSERT(registry);
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this] {
        if (m_phase == Done || m_phase == Failed) stop();
        else fail(QStringLiteral("USB_TIMEOUT: The two-minute transfer window expired. ") + retry);
    });
    connect(registry, &ApiKeyRegistry::changed, this, &ApiKeyTransfer::choicesChanged);
    connect(registry, &ApiKeyRegistry::changed, this, &ApiKeyTransfer::preflight, Qt::QueuedConnection);
#ifdef Q_OS_ANDROID
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state != Qt::ApplicationActive && m_channel && m_phase != Done && m_phase != Failed)
            fail(QStringLiteral("USB_BACKGROUND: Keep BetterFlash open on the phone during transfer. ") + retry);
    });
#endif
}

ApiKeyTransfer::~ApiKeyTransfer() { stop(); }

bool ApiKeyTransfer::receiver() const {
#ifdef Q_OS_ANDROID
    return true;
#else
    return false;
#endif
}

QVariantList ApiKeyTransfer::choices() const {
    return receiver() ? QVariantList{} : m_registry->transferableKeys();
}

QString ApiKeyTransfer::code() const {
    return m_tls && m_tls->ready() && m_phase != Done && m_phase != Failed ? m_tls->code() : QString();
}

void ApiKeyTransfer::setPhase(Phase phase, const QString &status) {
    m_phase = phase;
    m_status = status;
    emit changed();
}

void ApiKeyTransfer::stop() {
    if (receiver()) m_registry->cancelImport();
    m_timeout.stop();
    if (m_channel) {
        m_channel->disconnect(this);
        m_channel->stop();
        m_channel->deleteLater();
        m_channel = nullptr;
    }
    m_tls.reset();
    m_buffer.clear();
}

void ApiKeyTransfer::cancel() {
    stop();
    m_rows.clear();
    m_ids.clear();
    m_test = false;
    setPhase(Idle, {});
}

void ApiKeyTransfer::fail(const QString &reason) {
    const bool uncertain = m_phase == Sending && !m_test;
    stop();
    setPhase(Failed, reason + (uncertain ? QStringLiteral(" Delivery was not confirmed. Check the phone before retrying.") : QString()));
}

void ApiKeyTransfer::receiveUsb() {
    if (!receiver() || m_phase != Idle) return;
    begin();
    m_channel->listen();
}

void ApiKeyTransfer::connectUsb(const QStringList &ids, bool test) {
    if (receiver() || m_phase != Idle) return;
    if (test != ids.isEmpty() || ids.size() > 24 || QSet<QString>(ids.begin(), ids.end()).size() != ids.size()) {
        fail(QStringLiteral("USB_SELECTION: Choose between 1 and 24 distinct saved keys, or test without keys."));
        return;
    }
    const QVariantList available = choices();
    for (const QString &id : ids) {
        const auto it = std::find_if(available.begin(), available.end(), [&id](const QVariant &row) {
            return row.toMap().value("id").toString() == id;
        });
        if (it == available.end()) {
            fail(QStringLiteral("USB_SELECTION: A selected key is no longer saved. Check the desktop keyring and select again."));
            return;
        }
        const QVariantMap row = it->toMap();
        m_rows.append(QVariantMap{{"source", row.value("source")}, {"origin", row.value("origin")}});
    }
    m_ids = ids;
    m_test = test;
    begin();
    m_channel->connectUsb(m_adbPort);
}

void ApiKeyTransfer::begin() {
    Q_ASSERT(!m_channel && !m_tls);
    m_tls = std::make_unique<UsbKeyTls>();
    m_channel = new UsbKeyChannel(this);
    connect(m_channel, &UsbKeyChannel::connected, this, [this] {
        if (!m_tls->start(receiver())) { fail(m_tls->error()); return; }
        const QByteArray wire = m_tls->takeWire();
        if (!wire.isEmpty()) m_channel->send(wire);
    });
    connect(m_channel, &UsbKeyChannel::received, this, &ApiKeyTransfer::pump);
    connect(m_channel, &UsbKeyChannel::failed, this, [this](const QString &reason) {
        if (m_phase == Done || m_phase == Failed) stop();
        else fail(reason);
    });
    connect(m_channel, &UsbKeyChannel::drained, this, [this] {
        if (m_phase == Done || m_phase == Failed) stop();
    });
    m_timeout.start(timeoutMs);
    setPhase(Connecting, receiver()
        ? QStringLiteral("Ready for two minutes. On your computer, choose saved keys and connect, or test USB.")
        : QStringLiteral("Connecting to BetterFlash over USB…"));
}

void ApiKeyTransfer::pump(const QByteArray &wire) {
    if (!m_tls->receive(wire)) { fail(m_tls->error()); return; }
    const QByteArray response = m_tls->takeWire();
    if (!response.isEmpty()) m_channel->send(response);
    if (!m_tls || !m_tls->ready()) return;
    if (m_phase == Connecting)
        setPhase(Compare, receiver() ? QStringLiteral("Compare this code with the computer. Wait for the request.")
             : QStringLiteral("Compare all four groups with the code in BetterFlash on your phone. Cancel if they differ."));
    m_buffer += m_tls->takePlaintext();
    if (m_buffer.size() > maxMessage || (m_buffer.contains('\n') && m_buffer.indexOf('\n') != m_buffer.size() - 1)) {
        fail(QStringLiteral("USB_FRAME: Invalid transfer length or framing. ") + retry);
        return;
    }
    if (m_buffer.endsWith('\n')) {
        m_buffer.chop(1);
        process(std::exchange(m_buffer, {}));
    }
}

void ApiKeyTransfer::write(const QByteArray &data) {
    Q_ASSERT(m_tls && m_tls->ready());
    if (data.isEmpty() || data.size() >= maxMessage || data.contains('\n')) {
        fail(QStringLiteral("USB_SIZE: The transfer could not be encoded. Select fewer keys and try again."));
        return;
    }
    if (!m_tls->send(data + '\n')) { fail(m_tls->error()); return; }
    m_channel->send(m_tls->takeWire());
}

void ApiKeyTransfer::confirm() {
    if (!receiver() && m_phase == Compare) {
        setPhase(Waiting, QStringLiteral("Review the request on your phone. No keys have been sent yet."));
        write(m_test ? QByteArray("test") : QJsonDocument::fromVariant(m_rows).toJson(QJsonDocument::Compact));
    } else if (receiver() && m_phase == Approve) {
        if (m_test) {
            setPhase(Saving, QStringLiteral("Testing USB…"));
            write("approved");
        } else {
            setPhase(Loading, QStringLiteral("Checking stored keys on this phone…"));
            preflight();
        }
    }
}

void ApiKeyTransfer::preflight() {
    if (m_phase != Loading) return;
    const QString error = m_registry->checkImport(m_rows);
    if (error.startsWith("KEY_LOADING")) return;
    if (!error.isEmpty()) {
        setPhase(Failed, error);
        write("blocked");
        return;
    }
    setPhase(Saving, QStringLiteral("Waiting for the selected keys…"));
    write("approved");
}

void ApiKeyTransfer::process(const QByteArray &data) {
    if (receiver() && m_phase == Compare) {
        if (data == "test") {
            m_test = true;
            setPhase(Approve, QStringLiteral("Test only. Confirm that both codes match. No keys will be transferred."));
            return;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(data);
        if (doc.isArray() && !doc.array().isEmpty() && doc.array().size() <= 24) {
            const QVariantList manifest = doc.array().toVariantList();
            const QString error = ApiKeyRegistry::validateTransferManifest(manifest);
            if (!error.isEmpty()) { fail(error); return; }
            m_rows = manifest;
            setPhase(Approve, QStringLiteral("Save these keys only if you started this transfer and both codes match. Existing keys will be kept."));
            return;
        }
    } else if (!receiver() && m_phase == Waiting && data == "blocked") {
        fail(QStringLiteral("USB_BLOCKED: The phone could not accept this selection. Check the phone for details. No keys were sent."));
        return;
    } else if (!receiver() && m_phase == Waiting && data == "approved") {
        QString error;
        const QByteArray payload = m_test ? QByteArray("probe") : m_registry->exportKeys(m_ids, &error);
        if (!error.isEmpty()) { fail(error); return; }
        setPhase(Sending, m_test ? QStringLiteral("Testing USB…") : QStringLiteral("Waiting for the phone to confirm storage…"));
        write(payload);
        return;
    } else if (receiver() && m_phase == Saving && (m_test ? data == "probe" : data.startsWith('['))) {
        QString error;
        const QStringList saved = m_test ? QStringList{} : m_registry->importKeys(data, m_rows, &error);
        if (!error.isEmpty() || saved.size() != m_rows.size()) {
            setPhase(Failed, QStringLiteral("Saved %1 of %2 keys. %3").arg(saved.size()).arg(m_rows.size()).arg(error)
                + (saved.isEmpty() ? QString() : QStringLiteral("\nSaved: ") + saved.join(", ")));
            write("failed");
            return;
        }
        setPhase(Done, m_test ? QStringLiteral("USB test passed. No keys were transferred.")
            : QStringLiteral("Saved %1 key(s). Choose the matching provider in Settings and test the connection.").arg(saved.size()));
        write("saved");
        return;
    } else if (!receiver() && m_phase == Sending && data == "saved") {
        stop();
        setPhase(Done, m_test ? QStringLiteral("USB test passed. No keys were transferred.")
            : QStringLiteral("The phone confirmed secure storage of %1 key(s). Provider settings remain unchanged.").arg(m_ids.size()));
        return;
    } else if (!receiver() && m_phase == Sending && data == "failed") {
        fail(QStringLiteral("USB_STORAGE: The phone could not save all keys. Check its transfer screen for the cause and saved entries."));
        return;
    }
    fail(QStringLiteral("USB_PROTOCOL: Unexpected transfer message. Update both apps and reconnect."));
}
