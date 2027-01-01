#pragma once

#include <QObject>
#include <QQueue>
#include <QStringList>
#include <functional>

// The secret is readable only from native code. QML sees availability and status.
class SecretStore final : public QObject {
    Q_OBJECT
public:
    explicit SecretStore(QString service, QString environmentVariable = {}, QObject *parent = nullptr);
    ~SecretStore() override;
    QString key() const;
    bool hasKey() const { return !m_key.isEmpty(); }
    QString status() const { return m_status; }
    QString storageState() const { return m_storageState; }
    void setKey(const QString &key);
    bool setKeyPersistently(const QString &key);
    void clear();
    bool finishPending(int timeoutMs = 10000);
signals:
    void changed();
private:
    void load();
    void run(const QStringList &arguments, const QByteArray &input,
             const std::function<void(int, const QByteArray &)> &callback);
    void runNext();
    struct Operation {
        QStringList arguments;
        QByteArray input;
        std::function<void(int, const QByteArray &)> callback;
    };
    const QString m_service;
    QQueue<struct Operation> m_operations;
    QString m_key;
    QString m_status;
    QString m_storageState = QStringLiteral("loading");
    quint64 m_revision = 0;
    bool m_running = false;
    bool m_environment = false;
};
