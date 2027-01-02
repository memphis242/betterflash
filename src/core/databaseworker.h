#pragma once

#include "cardmodel.h"

#include <QObject>
#include <QHash>
#include <QSet>
#include <QSqlDatabase>
#include <QStringList>
#include <QVariantList>
#include <functional>
#include <optional>

class DatabaseWorker final : public QObject {
    Q_OBJECT
public:
    explicit DatabaseWorker(QString path);
    ~DatabaseWorker() override;
    void initialize();
    void shutdown();
    void snapshot();
    void createDeck(const QString &name, const QString &description, const QString &parentId);
    void updateDeck(const QString &id, const QString &name, const QString &description, const QString &parentId);
    void setLocalOnly(const QString &entity, const QString &id, bool localOnly);
    void setDeckTagVocabulary(const QString &deckId, const QStringList &tags, const QString &requestId, const QStringList &expectedVocabulary);
    void applySuggestedTags(const QVariantList &proposals, const QString &requestId, const QString &deckId, const QStringList &expectedVocabulary);
    void moveDeck(const QString &id, const QString &parentId);
    void deleteDeck(const QString &id);
    void loadDeckCheckpoints(const QString &deckId, const QString &requestId);
    void loadCheckpointChanges(const QString &deckId, const QString &checkpointId, const QString &requestId);
    void createDeckCheckpoint(const QString &deckId, const QString &note, const QString &summary,
                              const QString &expectedToken, const QString &requestId);
    void restoreDeckCheckpoint(const QString &deckId, const QString &checkpointId,
                               const QString &expectedToken, const QString &requestId);
    void deleteDeckCheckpoint(const QString &deckId, const QString &checkpointId, const QString &requestId);
    void saveCard(const QString &id, const QString &deckId, const QString &kind,
                  const QString &front, const QString &back, const QString &tags, int points,
                  const QString &requestId = {}, bool localOnly = false);
    void setCardNarration(const QString &cardId, const QString &variantKey, const QString &side,
                          const QString &mediaName, const QString &requestId, const QString &fingerprint = {});
    void confirmCardNarration(const QString &cardId, const QString &variantKey, const QString &side,
                              const QString &mediaName, const QString &expectedFingerprint, const QString &requestId);
    void markCardsForCheckReview(const QVariantList &expectedCards, const QString &mode, const QString &requestId);
    void dismissCheckFollowUp(const QString &cardId, const QString &requestId,
                              const QVariantMap &expectedSavedCard = {});
    void deleteCard(const QString &id);
    void moveCards(const QVariantList &cardIds, const QString &destinationDeckId, const QString &requestId = {});
    void resetReviewState(const QString &id, bool deckScope);
    void replaceCardWithAtomicCards(const QVariantMap &expectedSource,const QVariantList &proposals);
    void selectStartupReviewCandidate();
    void cancelStartupReviewCandidate();
    void beginStartupReview(const QVariantMap &expected);
    void endStartupReview();
    void beginReview(const QString &deckId, const QString &order = QStringLiteral("due"));
    void selectReviewCard(const QString &variantId);
    void endReview();
    void defer();
    void postpone(const QString &date);
    void gradeCard(int grade, double recall, double seconds, const QString &expectedVariant);
    void exportCollection(const QString &path);
    void importCollection(const QString &path);
    void loadExample();
    void applyHistory(const QString &id, bool redo);
    void recordReviewUiAction(const QString &label);
    void forgetHistory(const QStringList &ids);
    void loadCardTimeline(const QString &cardId, int offset = 0, const QString &requestId = {});
    void loadStudyAnalytics(const QStringList &deckIds = {}, const QString &requestId = {});
    void acknowledgeSyncNotices(const QString &revision);
    void requestSyncBatch(const QString &requestId, bool identityOnly=false);
    void resetSyncConnection(const QString &requestId);
    void applySyncResponse(const QVariantMap &response);

signals:
    void collectionIssuesReady(const QVariantList &issues);
    void historyClearedForRecovery();
    void actionRecorded(const QString &id, const QString &label);
    void historyError(const QString &code, const QString &message, const QString &detail);
    void historyApplied(const QString &id, bool redo, bool success);
    void snapshotReady(const QVariantList &decks, const QVariantList &cards, const QVariantList &history, const QVariantList &reviewSessions);
    void operationFinished(bool ok, const QString &message, const QVariantMap &error);
    void deckTagVocabularySaved(const QString &deckId, const QString &requestId, bool success);
    void suggestedTagsApplied(const QString &requestId, bool success);
    void checkReviewMarked(const QString &requestId, bool success);
    void checkFollowUpDismissed(const QString &cardId, const QString &requestId, bool success);
    void moveCardsFinished(bool success, const QString &destinationDeckId, const QString &requestId);
    void moveDeckFinished(bool success, const QString &deckId, const QString &parentId);
    void deckCheckpointsReady(const QString &deckId, const QVariantMap &result, const QString &requestId);
    void checkpointChangesReady(const QString &deckId, const QString &checkpointId,
                                const QVariantMap &result, const QString &requestId);
    void deckCheckpointFinished(const QString &deckId, const QString &checkpointId,
                                const QString &action, bool success, const QString &requestId);
    // Success reports a committed card, schedules, and outbox event. Refresh
    // errors are reported separately through operationFinished.
    void cardSaved(const QString &cardId, const QString &requestId, bool success);
    void cardNarrationSaved(const QString &cardId, const QString &variantKey, const QString &side,
                            const QString &requestId, bool success);
    void startupReviewCandidateReady(const QVariantMap &card, const QVariantMap &error);
    void reviewQueueReady(const QVariantList &cards, int total, bool resetCurrent, const QVariantMap &selectedCard,
                          bool inspecting, const QString &cursorVariantId);
    void gradeCommitted(bool correction);
    void atomicSplitApplied(const QString &sourceId,bool success,const QStringList &newIds);
    void syncNoticesChanged(const QVariantMap &notices);
    void syncBatchReady(const QVariantMap &batch);
    void syncBatchFailed(const QString &code, const QString &message);
    void syncBatchFailedForRequest(const QString &requestId,const QString &code,const QString &message);
    void syncResponseApplied(const QString &requestId,bool success,bool hasMore);
    void syncConnectionReset(const QString &requestId, const QString &error);
    void syncApplied(bool success, bool hasMore);
    void cardTimelineReady(const QString &cardId, const QVariantMap &result);
    void studyAnalyticsReady(const QStringList &deckIds, const QVariantMap &result);

private:
    QString m_path;
    QString m_connectionName;
    QSqlDatabase m_db;
    struct StartupCandidate {
        QString id{};
        QString cardId{};
        QByteArray fingerprint{};
        double readingBudget=0;
        double meanSeconds=0;
        qsizetype sampleCount=0;
        bool excluded=false;
        int rotationGroup=0;
        qint64 rotationOrder=0;
        QString rotationToken{};
    };
    struct StartupScan {
        enum class Phase { Due, History, Rotation, Rank, Pool, Pick };
        quint64 generation=0;
        Phase phase=Phase::Due;
        QString now{};
        qint64 rowCursor=0;
        bool hasCursor=false;
        QList<struct StartupCandidate> candidates{};
        QHash<QString,qsizetype> positions{};
        QSet<QString> invalidRotationCards{};
        qint64 sequence=-1;
        int oldestGroup=3;
        qint64 oldestOrder=0;
        qsizetype rotationCount=0;
        qsizetype rotationHistoricCount=0;
        qsizetype activeCount=0;
        bool useHistory=false;
        qsizetype index=0;
        qsizetype rankLimit=0;
        QList<double> fastest{};
        double threshold=0;
        QList<qsizetype> pool{};
    };
    std::optional<struct StartupScan> m_startupScan{};
    quint64 m_startupScanGeneration=0;
    void queueStartupReviewSlice(quint64 generation);
    void processStartupReviewSlice(quint64 generation);
    void finishStartupReviewScan(quint64 generation, const QVariantMap &card, const QVariantMap &error);
    QString m_deviceId;
    QString m_collectionId;
    bool m_allowHierarchyRepair = false;
    bool m_hierarchyPageIncomplete = false;
    bool m_finalizingHierarchyOrphans = false;
    qint64 m_cursor = 0;
    struct SyncRequest {
        QSet<QString> submittedIds;
        qint64 cursor=0;
    };
    QHash<QString,struct SyncRequest> m_requests;
    QStringList m_requestOrder;
    QStringList m_queue;
    QStringList m_sessionOrder;
    QHash<QString,QVariantMap> m_queueCache;
    QHash<QString,QVariantMap> m_weaknessByVariant;
    struct SessionGrade {
        struct betterflash::model::Variant baseline;
        struct betterflash::model::Variant savedSchedule;
        struct betterflash::model::Review savedReview;
        double readingBudget = 12.0;
    };
    QHash<QString,struct SessionGrade> m_sessionGrades;
    QStringList m_syncReviewConflicts;
    QString m_selectedVariant;
    bool m_queueDirty = true;
    int m_sessionTotal = 0;
    bool m_sessionActive = false;
    bool m_startupSession = false;
    QString m_sessionId;
    QString m_sessionDeckName;
    QString m_sessionStartedAt;
    QString m_sqlDetail;
    QHash<QString, QVariantMap> m_cardLoadErrors;
    QSet<QString> m_cardDateErrors;
    QSet<QString> m_conflictedCards;
    QVariantList m_collectionIssues;
    QString m_lastRecoveryBackup;
    QSet<QString> m_invalidScheduleValues;
    QString m_historySetupError;
    QString m_guidanceSetupError;
    bool m_hasUnreadableHistory=false;
    bool m_hasOrphanSchedules=false;
    QVariantList m_recoveryNotices;
    struct HistorySession {
        QStringList queue;
        QStringList order;
        QHash<QString, struct SessionGrade> grades;
        QString selected;
        int total = 0;
        bool active = false;
        QString id;
        QString deckName;
        QString startedAt;
    };
    struct HistoryFrame {
        QString id;
        QString label;
        QSet<QString> checkpointMedia;
        struct HistorySession beforeSession;
        struct HistorySession afterSession;
        bool applied = true;
    };
    struct HistoryScope {
        DatabaseWorker *worker = nullptr;
        bool valid = true;
        explicit operator bool() const { return valid; }
        HistoryScope(DatabaseWorker *value, const QString &label, bool capture = true);
        ~HistoryScope();
        HistoryScope(const struct HistoryScope &) = delete;
        struct HistoryScope &operator=(const struct HistoryScope &) = delete;
    };
    QHash<QString, struct HistoryFrame> m_historyFrames;
    QStringList m_historyOrder;
    // Decks that are marked local-only themselves or through an ancestor.
    QSet<QString> m_localOnlyDecks;
    QString m_historyLabel;
    struct HistorySession m_historyBeforeSession;
    bool m_historyCapturing = false;
    bool m_historyReady = false;
    bool m_historyCommitted = false;
    bool m_historyRuntimeChanged = false;
    bool m_historySuppressSession = false;
    QStringList m_syncHistoryConflicts;
    bool m_historyValidationFailure = false;
    enum class HistoryFailure { Conflict, MissingParent, MissingDeck, MissingReview, PendingRestore, Cycle };
    HistoryFailure m_historyFailure = HistoryFailure::Conflict;

    bool initializeHistory();
    struct HistoryScope historyScope(const QString &label);
    void finishHistory();
    struct HistorySession historySession() const;
    void restoreHistorySession(const struct HistorySession &session);
    QSet<QString> historyMediaNames() const;
    QVariantMap historyRow(const QString &entity, const QString &id);
    bool applyHistoryChanges(const QVariantList &changes, bool remote, qint64 seq = 0, const QString &eventTime = {});
    bool historyEventEffects(const QVariantList &changes, qint64 seq, bool executeEffects, bool &applied, const QString &eventTime);
    bool enqueueHistory(const QVariantList &changes);
    bool pendingHistoryEntity(const QString &type, const QString &id, bool restoreOnly = false);


    void assertThread() const;
    bool ready();
    bool execute(const QString &sql, const QVariantList &parameters = {});
    bool mutate(const std::function<bool()> &work);
    bool completePendingChangeOrigins();
    bool pendingContentHead(const QString &entity, const QString &target, QString &previousId);
    // Whether an outgoing record deliberately sets its local-only mark.
    enum class LocalOnlyIntent { Unchanged, Explicit };
    bool appendLocalChange(const QString &type, const QVariantMap &payload,
                           LocalOnlyIntent intent = LocalOnlyIntent::Unchanged);
    // Whether a deleted record was marked when it was deleted; true if that cannot be read.
    bool deletedLocalOnly(const QString &entity, const QString &id);
    bool pendingLocalOnly(const QString &entity, const QString &id);
    bool applyLocalOnly(const QString &entity, const QVariantMap &record, qint64 seq, bool executeEffects);
    bool validateMedia(const struct betterflash::model::Card &record);
    void fail(const QString &code, const QString &message, const QString &detail = {});
    void done(const QString &message = {});
    bool publishSnapshot();
    bool createRecoveryBackup();
    void clearHistoryForRecovery(const QString &message, const QString &backupPath = {});
    bool initializeStudyGuidance();
    bool refreshStudyGuidance();
    bool publishQueue(bool resetCurrent);
    void advanceAfterRemoval(qsizetype position);
    void advanceReview(const QString &variantId);
    QVariantMap sessionCard(const QString &variantId, const QVariantMap &card) const;
    std::optional<struct betterflash::model::Deck> deck(const QString &id);
    std::optional<struct betterflash::model::Card> card(const QString &id);
    std::optional<struct betterflash::model::Variant> variant(const QString &id, bool validateStored = false);
    QList<struct betterflash::model::Variant> cardVariants(const QString &id);
    bool upsertDeck(const struct betterflash::model::Deck &record);
    bool upsertCard(const struct betterflash::model::Card &record);
    bool upsertVariant(const struct betterflash::model::Variant &record,const QString &reviewId = {});
    QString reviewOwner(const QString &variantId);
    bool insertReview(const struct betterflash::model::Review &record);
    std::optional<struct betterflash::model::Review> review(const QString &id);
    bool correctReview(const struct betterflash::model::Review &record,
                       const struct betterflash::model::Review &previous);
    bool replaceVariants(const struct betterflash::model::Card &record,
                         const QList<struct betterflash::model::Variant> &variants);
    bool tombstone(const QString &type, const QString &id, qint64 seq = 0);
    bool isDeleted(const QString &type, const QString &id);
    qint64 deletionSequence(const QString &type, const QString &id);
    bool eraseCard(const QString &id, qint64 seq = 0);
    bool eraseDeck(const QString &id, qint64 seq = 0);
    bool validDeckParent(const QString &id, const QString &parentId);
    QVariantMap cardPayload(const struct betterflash::model::Card &record);
    QVariantMap reviewCard(const struct betterflash::model::Card &record,
                           const struct betterflash::model::Variant &variant, const QString &deckName);
    std::optional<QVariantMap> reviewCardByVariant(const QString &variantId);
    bool migrate();
    bool applyRemoteEvent(const QVariantMap &event, qint64 seq, bool &applied);
    bool retryRemoteEvents(bool &unresolvedDependencies);
    QVariantMap syncNotices();
    bool pendingEntity(const QString &type, const QString &id);
    bool pendingRestore(const QString &type, const QString &id, bool authoritativeOnly = false);
    bool applyDeckDelete(const QString &id, qint64 seq, bool &applied, bool applyUnscoped = true);
    qint64 entitySequence(const QString &type, const QString &id);
    bool recordSequence(const QString &type, const QString &id, qint64 seq);
    bool eventEffects(const QVariantMap &event, qint64 seq, bool executeEffects, bool &applied);
    bool importRecords(const struct betterflash::model::Collection &records);
    std::expected<QVariantList, QString> reviewSessions();
};
