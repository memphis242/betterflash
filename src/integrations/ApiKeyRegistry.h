#pragma once

#include <QByteArray>
#include <QObject>
#include <QStringList>
#include <QVariantList>

#include <memory>

class ApiKeyBinding;
class SecretStore;

// Owns named credential entries while keeping their values in SecretStore.
class ApiKeyRegistry final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList keyChoices READ keyChoices NOTIFY changed)
public:
    explicit ApiKeyRegistry(QObject *parent = nullptr);
    ~ApiKeyRegistry() override;

    QVariantList keyChoices() const;
    ApiKeyBinding *binding(const QString &source, QObject *parent = nullptr);

    static QString canonicalOrigin(const QString &endpoint);
    static bool validSource(const QString &source);
    static QString validateTransferManifest(const QVariantList &manifest);
    bool canSelectKey(const QString &id, const QString &endpoint) const;
    QString error() const;
    QString credentialScope(const QString &id) const;

    // Native transfer interfaces. Secret values never become QML properties.
    QVariantList transferableKeys() const;
    QByteArray exportKeys(const QStringList &ids, QString *error) const;
    QString checkImport(const QVariantList &expected);
    QStringList importKeys(const QByteArray &payload, const QVariantList &expected, QString *error);
    void cancelImport();

signals:
    void changed();
    void credentialEdited(const QString &id);

private:
    friend class ApiKeyBinding;

    struct Entry;
    Entry *ensureEntry(const QString &source, const QString &origin, bool legacy = false);
    QString ensureOwnEntryId(const QString &source, const QString &origin, QString *error = nullptr);
    Entry *entry(const QString &id) const;
    bool entryMatches(const QString &id, const QString &origin) const;
    QString entrySource(const QString &id) const;
    SecretStore *entryStore(const QString &id) const;
    QVariantList choicesFor(const QString &source, const QString &origin, const QString &selectedId) const;
    bool selectFor(const QString &source, const QString &origin, const QString &id, QString *error = nullptr);
    QString selectionFor(const QString &source, const QString &origin) const;
    bool rotateCredentialScope(const QString &id, QString *error);
    bool persist(QString *error = nullptr);
    void migrateLegacy();
    void connectEntry(Entry *entry);

    struct Private;
    std::unique_ptr<Private> d;
};
