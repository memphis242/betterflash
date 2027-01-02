#pragma once

#include "UsbKeyTls.h"
#include <QObject>
#include <QTimer>

class SyncController;
class UsbKeyChannel;

class SyncTokenTransfer final : public QObject {
    Q_OBJECT
    Q_PROPERTY(Phase phase READ phase NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString code READ code NOTIFY changed)
    Q_PROPERTY(QString target READ target NOTIFY changed)
    Q_PROPERTY(QString endpoint READ endpoint NOTIFY changed)
public:
    enum Phase { Idle, Connecting, Compare, Waiting, Approve, Sending, Done, Failed };
    Q_ENUM(Phase)
    explicit SyncTokenTransfer(SyncController *sync);
    Phase phase() const { return m_phase; }
    QString status() const { return m_status; }
    QString code() const;
    QString endpoint() const { return m_endpoint; }
    QString target() const { return m_target; }
    void startSender(QByteArray token);
    Q_INVOKABLE void receiveUsb();
    Q_INVOKABLE void confirm();
    Q_INVOKABLE void cancel();

signals:
    void changed();

private:
    friend class UsbKeyProtocolTest;
    void begin();
    void stop();
    void setPhase(Phase phase, const QString &status);
    void fail(const QString &reason);
    void pump(const QByteArray &wire);
    void process(const QByteArray &message);
    void write(const QByteArray &message);
    SyncController *const m_sync;
    UsbKeyChannel *m_channel = nullptr;
    std::unique_ptr<UsbKeyTls> m_tls;
    QTimer m_timeout{};
    quint16 m_adbPort = 5037;
    Phase m_phase = Idle;
    QString m_status{}, m_endpoint{}, m_target{};
    QByteArray m_buffer{}, m_token{};
};
