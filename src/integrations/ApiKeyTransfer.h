#pragma once

#include <QObject>
#include <QTimer>
#include <QVariantList>
#include <memory>

class ApiKeyRegistry;
class UsbKeyChannel;
class UsbKeyTls;

class ApiKeyTransfer final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList choices READ choices NOTIFY choicesChanged)
    Q_PROPERTY(QVariantList requested READ requested NOTIFY changed)
    Q_PROPERTY(QString code READ code NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(bool receiver READ receiver CONSTANT)
    Q_PROPERTY(bool testing READ testing NOTIFY changed)
    Q_PROPERTY(Phase phase READ phase NOTIFY changed)
public:
    enum Phase { Idle, Connecting, Compare, Waiting, Loading, Approve, Sending, Saving, Done, Failed };
    Q_ENUM(Phase)
    explicit ApiKeyTransfer(ApiKeyRegistry *registry, QObject *parent = nullptr);
    ~ApiKeyTransfer() override;
    QVariantList choices() const;
    QVariantList requested() const { return m_rows; }
    QString status() const { return m_status; }
    QString code() const;
    bool receiver() const;
    bool testing() const { return m_test; }
    Phase phase() const { return m_phase; }
    Q_INVOKABLE void receiveUsb();
    Q_INVOKABLE void connectUsb(const QStringList &ids, bool test);
    Q_INVOKABLE void confirm();
    Q_INVOKABLE void cancel();

signals:
    void choicesChanged();
    void changed();

private:
    friend class UsbKeyProtocolTest;
    quint16 m_adbPort = 5037;
    void setPhase(Phase phase, const QString &status);
    void begin();
    void stop();
    void fail(const QString &reason);
    void pump(const QByteArray &wire);
    void write(const QByteArray &data);
    void process(const QByteArray &data);
    void preflight();
    ApiKeyRegistry *const m_registry;
    UsbKeyChannel *m_channel = nullptr;
    std::unique_ptr<UsbKeyTls> m_tls;
    QTimer m_timeout;
    Phase m_phase = Idle;
    bool m_test = false;
    QString m_status;
    QStringList m_ids;
    QVariantList m_rows;
    QByteArray m_buffer;
};
