#include "SyncTokenTransfer.h"
#include "SyncController.h"
#include "UsbKeyChannel.h"

#include <QUrl>
#include <algorithm>
#include <utility>
#ifdef Q_OS_ANDROID
#include <QGuiApplication>
#include <QJniObject>
#endif

namespace {
bool validToken(const QByteArray &data) {
    return data.size() == 43 && std::ranges::all_of(data, [](const char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
            || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}

bool validAddress(const QByteArray &address) {
    const QUrl url = QUrl::fromEncoded(address, QUrl::StrictMode);
    const bool local = url.host() == "localhost" || url.host() == "127.0.0.1";
    return url.isValid() && !url.host().isEmpty() && url.userInfo().isEmpty()
        && !url.hasQuery() && !url.hasFragment() && url.path().endsWith("/v1/sync")
        && (url.scheme() == "https" || (local && url.scheme() == "http"))
        && url.toEncoded() == address;
}
}

SyncTokenTransfer::SyncTokenTransfer(SyncController *sync) : m_sync(sync) {
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this] {
        fail("USB transfer timed out after two minutes. Reopen Receive token and retry.");
    });
#ifdef Q_OS_ANDROID
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state != Qt::ApplicationActive && m_channel)
            fail("Transfer interrupted. Keep BetterFlash open during transfer.");
    });
#endif
}

QString SyncTokenTransfer::code() const {
    return m_tls && m_tls->ready() && (m_phase == Compare || m_phase == Approve || m_phase == Waiting)
        ? m_tls->code() : QString{};
}

void SyncTokenTransfer::setPhase(const Phase phase, const QString &status) {
    m_phase = phase;
    m_status = status;
    emit changed();
}

void SyncTokenTransfer::stop() {
    m_timeout.stop();
    if (m_channel) {
        m_channel->disconnect(this);
        m_channel->stop();
        m_channel->deleteLater();
        m_channel = nullptr;
    }
    m_tls.reset();
    m_buffer.clear();
    m_token.fill(0);
    m_token.clear();
}

void SyncTokenTransfer::cancel() {
    stop();
    m_endpoint.clear();
    m_target.clear();
    setPhase(Idle, {});
}

void SyncTokenTransfer::fail(const QString &reason) {
    stop();
    if (m_phase == Done || m_phase == Failed) return;
    setPhase(Failed, !m_sync && m_phase == Sending
        ? reason + " Save unconfirmed. Check token status on the phone before retrying." : reason);
}

void SyncTokenTransfer::startSender(QByteArray token) {
    if (m_sync || m_phase != Idle) return;
    if (!validToken(token)) {
        fail("Expected a 43-character device token containing only letters, digits, - and _.");
        return;
    }
    m_token = std::move(token);
    begin();
    m_channel->connectUsb(m_adbPort);
}

void SyncTokenTransfer::receiveUsb() {
    if (!m_sync || m_phase != Idle) return;
#ifdef Q_OS_ANDROID
    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid()) { fail("Android context unavailable. Restart BetterFlash and retry."); return; }
    const QString package = context.callObjectMethod("getPackageName", "()Ljava/lang/String;").toString();
    if (package == "org.betterflash.app.preview") m_target = "BetterFlash Preview";
    else if (package == "org.betterflash.app") m_target = "BetterFlash";
    else { fail("Unknown Android package. Install BetterFlash or BetterFlash Preview."); return; }
    m_endpoint = m_sync->endpoint();
    if (!validAddress(QUrl(m_endpoint).toEncoded()) || m_sync->busy() || m_sync->hasToken()
        || (m_sync->keyStorageState() != "missing" && m_sync->keyStorageState() != "removed")) {
        fail("Save the connection and wait for secure storage to be ready. Clear an existing token before replacing it.");
        return;
    }
    begin();
    m_channel->listen();
#else
    fail("Receive token is available on Android only.");
#endif
}

void SyncTokenTransfer::begin() {
    Q_ASSERT(!m_channel && !m_tls);
    m_tls = std::make_unique<UsbKeyTls>();
    m_channel = new UsbKeyChannel(this, UsbKeyChannel::Purpose::SyncToken);
    connect(m_channel, &UsbKeyChannel::connected, this, [this] {
        if (!m_tls->start(m_sync != nullptr)) { fail(m_tls->error()); return; }
        const QByteArray wire = m_tls->takeWire();
        if (!wire.isEmpty()) m_channel->send(wire);
    });
    connect(m_channel, &UsbKeyChannel::received, this, &SyncTokenTransfer::pump);
    connect(m_channel, &UsbKeyChannel::failed, this, &SyncTokenTransfer::fail);
    connect(m_channel, &UsbKeyChannel::drained, this, [this] {
        if (m_phase == Done || m_phase == Failed) stop();
    });
    m_timeout.start(120000);
    setPhase(Connecting, m_sync
        ? "Connect by USB and run scripts/send-sync-token.sh on your computer within two minutes. Keep this screen open."
        : "Connecting to the Android token receiver over USB...");
}

void SyncTokenTransfer::pump(const QByteArray &wire) {
    if (!m_tls->receive(wire)) { fail(m_tls->error()); return; }
    const QByteArray response = m_tls->takeWire();
    if (!response.isEmpty()) m_channel->send(response);
    if (!m_tls || !m_tls->ready()) return;
    if (m_sync && m_phase == Connecting) {
        setPhase(Compare, "Compare all four groups on the computer. Cancel if they differ.");
        write(m_target.toLatin1() + '|' + QUrl(m_endpoint).toEncoded());
        if (!m_tls) return;
    }
    m_buffer += m_tls->takePlaintext();
    if (m_buffer.size() > 4096 || (m_buffer.contains('\n') && m_buffer.indexOf('\n') != m_buffer.size() - 1)) {
        fail("Invalid USB token message. Restart the transfer on both devices.");
        return;
    }
    if (m_buffer.endsWith('\n')) {
        m_buffer.chop(1);
        process(std::exchange(m_buffer, {}));
    }
}

void SyncTokenTransfer::write(const QByteArray &message) {
    Q_ASSERT(m_tls && m_tls->ready());
    if (!m_tls->send(message + '\n')) { fail(m_tls->error()); return; }
    m_channel->send(m_tls->takeWire());
}

void SyncTokenTransfer::confirm() {
    if (!m_sync && m_phase == Compare) {
        setPhase(Waiting, "Confirm the matching code on your phone.");
        write("request");
    } else if (m_sync && m_phase == Approve) {
        if (m_sync->endpoint() != m_endpoint || m_sync->hasToken() || m_sync->busy()) {
            fail("Sync settings changed. Check the server and token status before retrying.");
            return;
        }
        setPhase(Sending, "Receiving token...");
        write("approved");
    }
}

void SyncTokenTransfer::process(const QByteArray &message) {
    if (!m_sync && m_phase == Connecting) {
        const auto fields = message.split('|');
        if (fields.size() == 2 && (fields[0] == "BetterFlash" || fields[0] == "BetterFlash Preview")
            && validAddress(fields[1])) {
            m_target = QString::fromLatin1(fields[0]);
            m_endpoint = QString::fromLatin1(fields[1]);
            setPhase(Compare, "Check the app, server and matching code on your phone.");
            return;
        }
    } else if (m_sync && m_phase == Compare && message == "request") {
        setPhase(Approve, "Save this device token only if the codes match and the server is correct.");
        return;
    } else if (!m_sync && m_phase == Waiting && message == "approved") {
        setPhase(Sending, "Waiting for secure storage on Android...");
        write(std::exchange(m_token, {}));
        return;
    } else if (m_sync && m_phase == Sending && validToken(message)) {
        const QString error = m_sync->storeTransferredToken(m_endpoint, QString::fromLatin1(message));
        setPhase(error.isEmpty() ? Done : Failed, error.isEmpty()
            ? QStringLiteral("Token saved. Choose Synchronize now when ready.") : error);
        write(error.isEmpty() ? "saved" : "failed");
        return;
    } else if (!m_sync && m_phase == Sending && message == "saved") {
        stop();
        setPhase(Done, "Android confirmed the token was saved.");
        return;
    } else if (!m_sync && m_phase == Sending && message == "failed") {
        fail("Phone could not confirm secure storage. See the error on Android.");
        return;
    }
    fail("Unexpected USB token message. Cancel and restart on both devices.");
}
