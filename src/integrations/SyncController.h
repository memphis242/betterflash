#pragma once

#include "SecretStore.h"
#include <QNetworkAccessManager>
#include <QPointer>
#include <QSettings>
#include <QVariantMap>
#include <QTimer>

class AppController;
class QNetworkReply;

class SyncController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString endpoint READ endpoint WRITE setEndpoint NOTIFY configurationChanged)
    Q_PROPERTY(bool hasToken READ hasToken NOTIFY keyChanged)
    Q_PROPERTY(QString keyStorageStatus READ keyStorageStatus NOTIFY keyChanged)
    Q_PROPERTY(QString keyStorageState READ keyStorageState NOTIFY keyChanged)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString errorDetail READ errorDetail NOTIFY changed)
    Q_PROPERTY(QVariantMap syncNotices READ syncNotices NOTIFY changed)
    Q_PROPERTY(QVariantMap conflictReview READ conflictReview NOTIFY changed)
    Q_PROPERTY(QString reviewError READ reviewError NOTIFY changed)
    Q_PROPERTY(QString lastSync READ lastSync NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool autoSync READ autoSync WRITE setAutoSync NOTIFY configurationChanged)
public:
    explicit SyncController(AppController *app, const QString &mediaDirectory, QObject *parent = nullptr);
    QString endpoint() const { return m_endpoint; }
    bool hasToken() const { return m_credentials->hasKey(); }
    QString keyStorageStatus() const { return m_credentials->status(); }
    QString keyStorageState() const { return m_credentials->storageState(); }
    QString status() const { return m_status; }
    QString error() const { return m_error.isEmpty() ? m_notice : m_error + (m_notice.isEmpty() ? QString() : QLatin1Char(' ') + m_notice); }
    QString errorDetail() const { return m_errorDetail; }
    QVariantMap syncNotices() const { return m_syncNotices; }
    QVariantMap conflictReview() const { return m_review; }
    QString reviewError() const { return m_error; }
    QString lastSync() const { return m_lastSync; }
    bool busy() const { return m_busy; }
    bool autoSync() const { return m_autoSync; }
    void setAutoSync(bool enabled);
    void setEndpoint(const QString &endpoint);
    Q_INVOKABLE bool saveEndpoint(const QString &endpoint);
    Q_INVOKABLE void setToken(const QString &token);
    Q_INVOKABLE void clearToken();
    Q_INVOKABLE void synchronize();
    Q_INVOKABLE void reviewConflicts(const QString &status, qint64 offset);
    Q_INVOKABLE void resolveConflict(const QString &choice, const QVariantMap &edits = {});
    Q_INVOKABLE void closeConflictReview();
    Q_INVOKABLE void cancel();
signals:
    void configurationChanged();
    void keyChanged();
    void changed();
private:
    enum class Phase { Idle, Preparing, Identifying, Uploading, Exchanging, Downloading, ValidatingImage, Applying };
    bool active(const QString &requestId, Phase phase) const;
    void beginBatch();
    void resetPending();
    void handleBatch(const QVariantMap &batch);
    void identifyCollection();
    void uploadNext();
    void postBatch();
    void downloadNext();
    void finishApply(const QString &requestId, bool success, bool hasMore);
    void fail(const QString &code, const QString &message, const QString &detail = {});
    QString responseDetail(const QNetworkReply *reply, const QByteArray &body) const;
    void configureCredentials();
    bool rejectAccountChangeDuringApply();
    void reportAccountChangeBlocked(const QString &error);
    void setSyncNotices(const QVariantMap &notices);
    void scheduleAutoSync(int delayMs);
    QUrl mediaUrl(const QString &name) const;
    QNetworkRequest request(const QUrl &url) const;
    AppController *const m_app;
    const QString m_mediaDirectory;
    SecretStore *m_credentials = nullptr;
    QNetworkAccessManager m_network;
    QPointer<QNetworkReply> m_reply;
    QSettings m_settings;
    QTimer m_autoSyncTimer;
    bool m_autoSync = false;
    int m_retryDelayMs = 60000;
    QString m_endpoint;
    QString m_status = QStringLiteral("Stored on this device.");
    QString m_error;
    QString m_errorDetail;
    QString m_notice;
    QString m_lastSync;
    QString m_requestId;
    QString m_collectionId;
    QVariantMap m_syncNotices;
    QVariantMap m_review;
    QVariantMap m_reviewRequest;
    QVariantMap m_batch;
    QVariantMap m_response;
    QStringList m_uploads;
    QStringList m_downloads;
    bool m_busy = false;
    bool m_batchWasFull = false;
    bool m_cancelRequested = false;
    bool m_reportingAccountChange = false;
    int m_rounds = 0;
    qint64 m_reviewClockOffsetMs = 0;
    qint64 m_contentConflicts = 0;
    qint64 m_hierarchyResolutions = 0;
    QStringList m_conflictedRecords;
    qint64 m_downloadedBytes = 0;
    Phase m_phase = Phase::Idle;
};
