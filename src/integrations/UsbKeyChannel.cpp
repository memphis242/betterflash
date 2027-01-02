#include "UsbKeyChannel.h"

#include <QHostAddress>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QTcpSocket>
#include <QtEndian>

#ifdef Q_OS_ANDROID
#include <sys/socket.h>
#include <sys/types.h>
#endif

namespace {
constexpr quint32 MaximumMessage = 512U * 1024U;
constexpr qint64 ReadChunk = 65536;
constexpr int MaximumAdbError = 4096;

QString adbError(const QByteArray &body) {
    QString detail = QString::fromUtf8(body).trimmed();
    detail.replace(QLatin1Char('\n'), QLatin1Char(' '));
    detail.replace(QLatin1Char('\r'), QLatin1Char(' '));
    return detail.isEmpty() ? QStringLiteral("The ADB server rejected the request.") : detail;
}
}

UsbKeyChannel::UsbKeyChannel(QObject *parent, const Purpose purpose)
    : QObject(parent), m_socketName(purpose == Purpose::SyncToken
          ? "org.betterflash.sync-token.v1" : "org.betterflash.keys.v1") {}
UsbKeyChannel::~UsbKeyChannel() { stop(); }

void UsbKeyChannel::listen() {
    if (m_state != State::Idle) { fail(QStringLiteral("USB receiver is already in use.")); return; }
#ifdef Q_OS_ANDROID
    m_server = new QLocalServer(this);
    m_server->setSocketOptions(QLocalServer::AbstractNamespaceOption);
    m_server->setMaxPendingConnections(1);
    connect(m_server, &QLocalServer::newConnection, this, &UsbKeyChannel::acceptPeer);
    if (!m_server->listen(QString::fromLatin1(m_socketName))) {
        fail(QStringLiteral("Cannot open the Android USB receiver (%1). Close another transfer and retry.")
                 .arg(m_server->errorString()));
        return;
    }
    m_state = State::Listening;
#else
    fail(QStringLiteral("The USB receiver is available on Android only."));
#endif
}

void UsbKeyChannel::connectUsb([[maybe_unused]] const quint16 port) {
    if (m_state != State::Idle) { fail(QStringLiteral("USB channel is already in use.")); return; }
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    auto *const socket = new QTcpSocket(this);
    m_device = socket;
    m_state = State::ConnectingAdb;
    watchSocket(socket);
    connect(socket, &QTcpSocket::connected, this, [this] {
        if (m_state != State::ConnectingAdb) return;
        m_state = State::SelectingDevice;
        sendAdbRequest(QByteArrayLiteral("host:transport-usb"));
    });
    socket->connectToHost(QHostAddress::LocalHost, port);
#else
    fail(QStringLiteral("Connecting through the local ADB server is supported on Linux desktop."));
#endif
}

void UsbKeyChannel::acceptPeer() {
    Q_ASSERT(m_server);
    if (m_state != State::Listening) return;
    auto *const socket = m_server->nextPendingConnection();
    if (!socket) { fail(QStringLiteral("Android USB receiver could not accept the connection.")); return; }
#ifdef Q_OS_ANDROID
    struct ucred peer {};
    socklen_t length = sizeof(peer);
    if (::getsockopt(static_cast<int>(socket->socketDescriptor()), SOL_SOCKET, SO_PEERCRED, &peer, &length) != 0
        || length != sizeof(peer) || peer.uid != 2000) {
        socket->deleteLater();
        fail(QStringLiteral("Android USB receiver rejected a connection that was not from the device shell."));
        return;
    }
#endif
    m_server->close();
    m_device = socket;
    socket->setParent(this);
    watchSocket(socket);
    startDevice();
}

void UsbKeyChannel::watchSocket(QLocalSocket *socket) {
    socket->setReadBufferSize(MaximumMessage + 4);
    connect(socket, &QLocalSocket::readyRead, this, &UsbKeyChannel::readAvailable);
    connect(socket, &QLocalSocket::bytesWritten, this, [this, socket] {
        if (m_state == State::Connected && socket->bytesToWrite() == 0) emit drained();
    });
    connect(socket, &QLocalSocket::disconnected, this, [this] {
        if (m_state != State::Idle) fail(QStringLiteral("The USB connection closed before the transfer completed."));
    });
    connect(socket, &QLocalSocket::errorOccurred, this, [this, socket](QLocalSocket::LocalSocketError error) {
        if (m_state != State::Idle && error != QLocalSocket::PeerClosedError)
            fail(QStringLiteral("Android USB connection failed (%1).").arg(socket->errorString()));
    });
}

void UsbKeyChannel::watchSocket(QTcpSocket *socket) {
    socket->setReadBufferSize(MaximumMessage + 4);
    connect(socket, &QTcpSocket::readyRead, this, &UsbKeyChannel::readAvailable);
    connect(socket, &QTcpSocket::bytesWritten, this, [this, socket] {
        if (m_state == State::Connected && socket->bytesToWrite() == 0) emit drained();
    });
    connect(socket, &QTcpSocket::disconnected, this, [this] {
        if (m_state != State::Idle) fail(QStringLiteral("The USB connection closed before the transfer completed."));
    });
    connect(socket, &QTcpSocket::errorOccurred, this, [this, socket](QAbstractSocket::SocketError error) {
        if (m_state == State::Idle || error == QAbstractSocket::RemoteHostClosedError) return;
        const QString hint = m_state == State::ConnectingAdb
            ? QStringLiteral(" Start the local ADB server with 'adb start-server' and retry.") : QString();
        fail(QStringLiteral("Local ADB connection failed (%1).%2").arg(socket->errorString(), hint));
    });
}

void UsbKeyChannel::sendAdbRequest(const QByteArray &request) {
    Q_ASSERT(m_device && request.size() <= 65535);
    const QByteArray packet = QByteArray::number(request.size(), 16).rightJustified(4, '0') + request;
    if (m_device->write(packet) != packet.size()) fail(QStringLiteral("Could not send a request to the local ADB server."));
}

void UsbKeyChannel::startDevice() {
    Q_ASSERT(m_device);
    m_state = State::Connected;
    emit connected();
}

void UsbKeyChannel::readAvailable() {
    QPointer<UsbKeyChannel> guard(this);
    while (m_device && m_device->bytesAvailable() > 0 && m_state != State::Idle) {
        const QByteArray chunk = m_device->read(ReadChunk);
        if (chunk.isEmpty()) break;
        m_input.append(chunk);
        while (m_state != State::Idle) {
            if (m_state == State::SelectingDevice || m_state == State::SelectingService) {
                if (m_input.size() < 4) break;
                if (m_input.startsWith("FAIL")) {
                    if (m_input.size() < 8) break;
                    bool valid = false;
                    const int length = m_input.mid(4, 4).toInt(&valid, 16);
                    if (!valid || length < 0 || length > MaximumAdbError) {
                        fail(QStringLiteral("The local ADB server returned an invalid error response.")); return;
                    }
                    if (m_input.size() < 8 + length) break;
                    fail(QStringLiteral("ADB could not open the USB connection (%1). Check USB debugging and the phone receiver, then retry.")
                             .arg(adbError(m_input.mid(8, length))));
                    return;
                }
                if (!m_input.startsWith("OKAY")) {
                    fail(QStringLiteral("The local ADB server returned an invalid response.")); return;
                }
                m_input.remove(0, 4);
                if (m_state == State::SelectingDevice) {
                    m_state = State::SelectingService;
                    sendAdbRequest(QByteArrayLiteral("localabstract:") + m_socketName);
                } else {
                    startDevice();
                    if (!guard || m_state == State::Idle) return;
                }
            } else if (m_state == State::Connected) {
                if (m_input.size() < 4) break;
                const quint32 length = qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(m_input.constData()));
                if (length > MaximumMessage) {
                    fail(QStringLiteral("The USB peer sent a message exceeding the transfer limit.")); return;
                }
                if (m_input.size() < 4 + static_cast<qsizetype>(length)) break;
                const QByteArray message = m_input.mid(4, static_cast<qsizetype>(length));
                m_input.remove(0, 4 + static_cast<qsizetype>(length));
                emit received(message);
                if (!guard || m_state == State::Idle) return;
            } else {
                fail(QStringLiteral("Unexpected USB data arrived before the channel was ready.")); return;
            }
        }
        if (m_input.size() > static_cast<qsizetype>(MaximumMessage) + 4) {
            fail(QStringLiteral("The USB peer sent too much buffered data.")); return;
        }
    }
}

void UsbKeyChannel::send(const QByteArray &message) {
    if (m_state != State::Connected || !m_device) {
        fail(QStringLiteral("Cannot send a USB message before the channel is connected.")); return;
    }
    if (message.size() > MaximumMessage) {
        fail(QStringLiteral("The USB message exceeds the transfer limit.")); return;
    }
    if (m_device->bytesToWrite() > static_cast<qint64>(MaximumMessage)) {
        fail(QStringLiteral("The USB peer is not receiving data.")); return;
    }
    QByteArray frame(4, Qt::Uninitialized);
    qToBigEndian<quint32>(static_cast<quint32>(message.size()), reinterpret_cast<uchar *>(frame.data()));
    frame.append(message);
    if (m_device->write(frame) != frame.size()) fail(QStringLiteral("Could not write the USB message."));
}

void UsbKeyChannel::stop() {
    m_state = State::Idle;
    m_input.clear();
    if (m_server) { m_server->close(); m_server->deleteLater(); m_server = nullptr; }
    if (m_device) { m_device->close(); m_device->deleteLater(); m_device = nullptr; }
}

void UsbKeyChannel::fail(const QString &reason) {
    stop();
    emit failed(reason);
}
