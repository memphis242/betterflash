#pragma once

#include <QByteArray>
#include <QObject>

class QIODevice;
class QLocalServer;
class QLocalSocket;
class QTcpSocket;

// A bounded message channel over an Android Debug Bridge USB transport.
class UsbKeyChannel final : public QObject {
    Q_OBJECT
public:
    enum class Purpose { ApiKeys, SyncToken };
    explicit UsbKeyChannel(QObject *parent = nullptr, Purpose purpose = Purpose::ApiKeys);
    ~UsbKeyChannel() override;

    void listen();
    void connectUsb(quint16 port);
    void send(const QByteArray &message);
    void stop();

signals:
    void connected();
    void received(const QByteArray &message);
    void drained();
    void failed(const QString &reason);

private:
    enum class State { Idle, Listening, ConnectingAdb, SelectingDevice, SelectingService, Connected };
    void acceptPeer();
    void startDevice();
    void readAvailable();
    void fail(const QString &reason);
    void sendAdbRequest(const QByteArray &request);
    void watchSocket(QLocalSocket *socket);
    void watchSocket(QTcpSocket *socket);

    const QByteArray m_socketName;
    State m_state = State::Idle;
    QLocalServer *m_server = nullptr;
    QIODevice *m_device = nullptr;
    QByteArray m_input;
};
