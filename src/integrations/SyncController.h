#pragma once

#include "SecretStore.h"
#include <QNetworkAccessManager>
#include <QPointer>
#include <QSettings>
#include <QVariantMap>
#include <QTimer>
#include <QElapsedTimer>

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
    Q_PROPERTY(QVariantMap workspace READ workspace NOTIFY changed)
    Q_PROPERTY(QString workspaceError READ workspaceError NOTIFY changed)
    Q_PROPERTY(QString draftError READ draftError NOTIFY draftChanged)
    Q_PROPERTY(QVariantMap conflictReview READ conflictReview NOTIFY changed)
    Q_PROPERTY(QString reviewError READ reviewError NOTIFY changed)
    Q_PROPERTY(QString lastSync READ lastSync NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool resetting READ resetting NOTIFY changed)
    Q_PROPERTY(bool autoSync READ autoSync WRITE setAutoSync NOTIFY configurationChanged)
    Q_PROPERTY(bool alwaysManual READ alwaysManual WRITE setAlwaysManual NOTIFY configurationChanged)
    Q_PROPERTY(bool conflictPaused READ conflictPaused NOTIFY changed)
    Q_PROPERTY(bool conflictResolvedRemotely READ conflictResolvedRemotely NOTIFY changed)
    Q_PROPERTY(bool resolutionPendingSync READ resolutionPendingSync NOTIFY changed)
    Q_PROPERTY(qint64 openConflictCount READ openConflictCount NOTIFY changed)
    Q_PROPERTY(bool automaticFailure READ automaticFailure NOTIFY changed)
    Q_PROPERTY(bool outageReminder READ outageReminder NOTIFY changed)
    Q_PROPERTY(QString syncOutcome READ syncOutcome NOTIFY changed)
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
    QVariantMap workspace() const { return m_workspace; }
    QString workspaceError() const { return m_workspaceError; }
    QString draftError() const { return m_draftError; }
    Q_INVOKABLE void loadWorkspace(const QString &status, const QVariantMap &target={}, int offset=0);
    Q_INVOKABLE void submitWorkspace(const QString &kind, qint64 cursor, const QVariantList &items);
    Q_INVOKABLE void previewHistory(const QVariantMap &target, const QVariantMap &result);
    Q_INVOKABLE QVariantMap readDraft(const QString &key);
    Q_INVOKABLE bool saveDraft(const QString &key, const QVariantMap &draft);
    Q_INVOKABLE bool restartDrafts();
    Q_INVOKABLE QString newRecordId() const;
    QVariantMap conflictReview() const { return m_review; }
    QString reviewError() const { return m_error; }
    QString lastSync() const { return m_lastSync; }
    bool busy() const { return m_busy; }
    bool resetting() const { return m_resetting; }
    bool autoSync() const { return m_autoReady && !m_alwaysManual && !m_requireManualSync; }
    bool alwaysManual() const { return m_alwaysManual; }
    bool conflictPaused() const { return m_conflictPaused; }
    bool conflictResolvedRemotely() const { return m_conflictResolvedRemotely; }
    bool resolutionPendingSync() const { return m_localResolutionPending; }
    qint64 openConflictCount() const { return m_openConflictCount; }
    bool automaticFailure() const { return m_automaticFailure; }
    bool outageReminder() const { return m_outageReminder; }
    QString syncOutcome() const { return m_syncOutcome; }
    void setAutoSync(bool enabled);
    void setAlwaysManual(bool enabled) { setAutoSync(!enabled); }
    void setEndpoint(const QString &endpoint);
    Q_INVOKABLE bool saveEndpoint(const QString &endpoint);
    Q_INVOKABLE void setToken(const QString &token);
    QString storeTransferredToken(const QString &expectedEndpoint, const QString &token);
    Q_INVOKABLE void clearToken();
    Q_INVOKABLE void synchronize();
    Q_INVOKABLE void reviewRecordConflict(const QString &entity, const QString &id);
    Q_INVOKABLE void reviewConflicts(const QString &status, qint64 offset);
    Q_INVOKABLE void resolveConflict(const QString &choice, const QVariantMap &edits = {});
    Q_INVOKABLE void closeConflictReview();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void resetConnection();
signals:
    void connectionReset();
    void workspaceCommitted(const QString &kind);
    void draftChanged();
    void configurationChanged();
    void keyChanged();
    void changed();
private:
    enum class Phase { Idle, Preparing, Identifying, Uploading, Exchanging, Downloading, ValidatingImage, Applying };
    bool active(const QString &requestId, Phase phase) const;
    void beginBatch();
    bool browsing() const { return !m_workspaceRequest.isEmpty() && m_workspaceKind.isEmpty(); }
    void receiveWorkspace(const QVariantMap &page);
    QString draftDirectory() const;
    QString draftPath(const QString &key) const;
    bool draftFailure(const QString &message);
    void clearWorkspaceRequest();
    void resetPending();
    void handleBatch(const QVariantMap &batch);
    void identifyCollection();
    void uploadNext();
    void postBatch();
    void downloadNext();
    void finishApply(const QString &requestId, bool success, bool hasMore);
    void fail(const QString &code, const QString &message, const QString &detail = {},
              int httpStatus = -1, bool transientNetwork = false);
    QString responseDetail(const QNetworkReply *reply, const QByteArray &body) const;
    void configureCredentials();
    bool rejectAccountChangeDuringApply();
    void reportAccountChangeBlocked(const QString &error);
    void setSyncNotices(const QVariantMap &notices);
    void scheduleAutoSync(int delayMs);
    void scheduleConflictCheck(int delayMs);
    Q_INVOKABLE void checkConflictStatus();
    void pauseForConflicts(qint64 count);
    void updateOutageClock(bool active);
    QString stateKey(const QString &name) const;
    QString preferenceKey(const QString &name) const;
    QUrl mediaUrl(const QString &name) const;
    QNetworkRequest request(const QUrl &url) const;
    AppController *const m_app;
    const QString m_mediaDirectory;
    SecretStore *m_credentials = nullptr;
    QNetworkAccessManager m_network;
    QPointer<QNetworkReply> m_reply;
    QPointer<QNetworkReply> m_pollReply;
    QSettings m_settings;
    QTimer m_autoSyncTimer;
    QTimer m_conflictCheckTimer;
    QTimer m_successTimer;
    QTimer m_outageTimer;
    QElapsedTimer m_outageActiveTimer;
    bool m_autoReady = false;
    bool m_requireManualSync = false;
    bool m_resetting = false;
    QString m_resetRequestId;
    QString m_resetEndpoint;
    bool m_alwaysManual = false;
    bool m_conflictPaused = false;
    bool m_conflictResolvedRemotely = false;
    bool m_localResolutionPending = false;
    bool m_automaticFailure = false;
    bool m_outageReminder = false;
    bool m_outageInProgress = false;
    bool m_startingAutomatic = false;
    bool m_operationAutomatic = false;
    bool m_operationReview = false;
    bool m_operationDecision = false;
    qint64 m_openConflictCount = 0;
    qint64 m_outageActiveMs = 0;
    QString m_pollCollectionId;
    QString m_pollLookupRequestId;
    QString m_syncOutcome = QStringLiteral("idle");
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
    QVariantMap m_workspace;
    QVariantMap m_workspaceRequest;
    QVariantMap m_workspacePages;
    QString m_workspaceError;
    QString m_workspaceKind;
    QStringList m_submittedDrafts;
    QString m_draftError;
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
