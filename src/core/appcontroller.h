#pragma once
#include "contentscope.h"

#include <QElapsedTimer>
#include <QObject>
#include <QDateTime>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QSet>
#include <functional>

class QThread;
class DatabaseWorker;

class AppController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList decks READ decks NOTIFY decksSnapshotChanged)
    Q_PROPERTY(QVariantList cards READ cards NOTIFY cardsSnapshotChanged)
    Q_PROPERTY(QVariantList collectionIssues READ collectionIssues NOTIFY collectionIssuesChanged)
    Q_PROPERTY(bool collectionLoaded READ collectionLoaded NOTIFY collectionLoadedChanged)
    Q_PROPERTY(QVariantList history READ history NOTIFY historyChanged)
    Q_PROPERTY(QVariantList reviewSessions READ reviewSessions NOTIFY reviewSessionsChanged)
    Q_PROPERTY(QString selectedDeckId READ selectedDeckId WRITE setSelectedDeckId NOTIFY selectedDeckIdChanged)
    Q_PROPERTY(QString storagePath READ storagePath CONSTANT)
    Q_PROPERTY(QString mediaPath READ mediaPath CONSTANT)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusMessageChanged)
    Q_PROPERTY(QVariantMap currentCard READ currentCard NOTIFY currentCardChanged)
    Q_PROPERTY(QVariantMap lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(bool developmentToolsEnabled READ developmentToolsEnabled CONSTANT)
    Q_PROPERTY(bool reviewing READ reviewing NOTIFY reviewingChanged)
    Q_PROPERTY(QVariantMap startupReviewCard READ startupReviewCard NOTIFY startupReviewCardChanged)
    Q_PROPERTY(bool startupReviewActive READ startupReviewActive NOTIFY startupReviewActiveChanged)
    Q_PROPERTY(bool reviewingCompletedCard READ reviewingCompletedCard NOTIFY reviewStateChanged)
    Q_PROPERTY(QString reviewCursorVariantId READ reviewCursorVariantId NOTIFY reviewStateChanged)
    Q_PROPERTY(bool answerRevealed READ answerRevealed NOTIFY answerRevealedChanged)
    Q_PROPERTY(bool paused READ paused NOTIFY pausedChanged)
    Q_PROPERTY(int queueCount READ queueCount NOTIFY reviewStateChanged)
    Q_PROPERTY(int reviewedCount READ reviewedCount NOTIFY reviewStateChanged)
    Q_PROPERTY(int sessionTotal READ sessionTotal NOTIFY reviewStateChanged)
    Q_PROPERTY(double responseSeconds READ responseSeconds NOTIFY responseSecondsChanged)
    Q_PROPERTY(QString spokenAnswer READ spokenAnswer NOTIFY spokenAnswerChanged)
    Q_PROPERTY(QVariantList pendingCards READ pendingCards NOTIFY reviewStateChanged)
    Q_PROPERTY(QVariantList reviewCards READ reviewCards NOTIFY reviewStateChanged)
    Q_PROPERTY(QVariantMap pendingGradeCorrection READ pendingGradeCorrection NOTIFY pendingGradeCorrectionChanged)
    Q_PROPERTY(QVariantMap navigationContext READ navigationContext WRITE setNavigationContext)
    Q_PROPERTY(QString reviewOrder READ reviewOrder WRITE setReviewOrder NOTIFY reviewOrderChanged)
public:
    explicit AppController(const QString &storageDir, QObject *parent = nullptr);
    ~AppController() override;

    const LocalOnlyIndex &localOnlyIndex() const { return m_localOnlyIndex; }
    QVariantList decks() const { return m_decks; }
    QVariantList collectionIssues() const { return m_collectionIssues; }
    bool collectionLoaded() const { return m_collectionLoaded; }
    QVariantList cards() const { return m_cards; }
    QVariantList history() const { return m_history; }
    QVariantList reviewSessions() const { return m_reviewSessions; }
    QString selectedDeckId() const { return m_selectedDeckId; }
    QString storagePath() const { return m_storagePath; }
    QString mediaPath() const;
    QString statusMessage() const { return m_statusMessage; }
    QVariantMap currentCard() const { return m_currentCard; }
    QVariantMap syncNotices() const { return m_syncNotices; }
    QVariantMap lastError() const { return m_lastError; }
    bool busy() const { return m_busy; }
    bool developmentToolsEnabled() const;
    bool reviewing() const { return m_reviewing; }
    [[nodiscard]] QVariantMap startupReviewCard() const { return m_startupReviewCard; }
    [[nodiscard]] bool startupReviewActive() const { return m_startupReviewActive; }
    bool reviewingCompletedCard() const { return m_reviewingCompletedCard; }
    QString reviewCursorVariantId() const { return m_reviewCursorVariantId; }
    bool answerRevealed() const { return m_answerRevealed; }
    bool paused() const { return m_paused; }
    int queueCount() const { return m_queueCount; }
    int reviewedCount() const { return m_reviewedCount; }
    int sessionTotal() const { return m_sessionTotal; }
    double responseSeconds() const { return m_responseSeconds; }
    QString spokenAnswer() const { return m_spokenAnswer; }
    QVariantList pendingCards() const { return m_pendingCards; }
    QVariantList reviewCards() const { return m_reviewCards; }
    QVariantMap pendingGradeCorrection() const { return m_pendingGradeCorrection; }
    QVariantMap navigationContext() const { return m_navigationContext; }
    void setNavigationContext(const QVariantMap &context) { m_navigationContext=context; }
    QString reviewOrder() const { return m_reviewOrder; }
    Q_INVOKABLE void setReviewOrder(const QString &order);

    Q_INVOKABLE void setSelectedDeckId(const QString &id);
    Q_INVOKABLE void createDeck(const QString &name, const QString &description = {}, const QString &parentId = {});
    Q_INVOKABLE void updateDeck(const QString &id, const QString &name, const QString &description = {}, const QString &parentId = {});
    Q_INVOKABLE void setDeckLocalOnly(const QString &id, bool localOnly);
    Q_INVOKABLE void setCardLocalOnly(const QString &id, bool localOnly);
    Q_INVOKABLE bool setDeckTagVocabulary(const QString &deckId, const QStringList &tags, const QString &requestId, const QStringList &expectedVocabulary);
    Q_INVOKABLE bool applySuggestedTags(const QVariantList &proposals, const QString &requestId, const QString &deckId, const QStringList &expectedVocabulary);
    Q_INVOKABLE bool moveDeck(const QString &id, const QString &parentId = {});
    Q_INVOKABLE void deleteDeck(const QString &id);
    Q_INVOKABLE bool loadDeckCheckpoints(const QString &deckId, const QString &requestId);
    Q_INVOKABLE bool loadCheckpointChanges(const QString &deckId, const QString &checkpointId, const QString &requestId);
    Q_INVOKABLE bool createDeckCheckpoint(const QString &deckId, const QString &note, const QString &summary,
                                         const QString &expectedToken, const QString &requestId);
    Q_INVOKABLE bool deleteDeckCheckpoint(const QString &deckId, const QString &checkpointId, const QString &requestId);
    Q_INVOKABLE bool restoreDeckCheckpoint(const QString &deckId, const QString &checkpointId,
                                          const QString &expectedToken, const QString &requestId);
    // localOnly marks a new card. An existing card keeps its saved mark.
    Q_INVOKABLE bool saveCard(const QString &id, const QString &deckId, const QString &kind,
                              const QString &front, const QString &back, const QString &tags,
                              int pointCount = 1, const QString &requestId = {}, bool localOnly = false);
    Q_INVOKABLE QString clozePlainText(const QString &source) const;
    Q_INVOKABLE int answerPartCount(const QString &source) const;
    Q_INVOKABLE bool hasClozeMarkers(const QString &source) const;
    Q_INVOKABLE bool clozeSelectionOverlaps(const QString &source, int start, int end) const;
    Q_INVOKABLE bool setCardNarration(const QString &cardId, const QString &variantKey, const QString &side,
                                      const QString &mediaName, const QString &requestId = {}, const QString &fingerprint = {});
    Q_INVOKABLE bool confirmCardNarration(const QString &cardId, const QString &variantKey, const QString &side,
                                         const QString &mediaName, const QString &expectedFingerprint, const QString &requestId = {});
    Q_INVOKABLE bool markCardsForCheckReview(const QVariantList &expectedCards, const QString &mode, const QString &requestId = {});
    Q_INVOKABLE bool dismissCheckFollowUp(const QString &cardId, const QString &requestId = {},
                                         const QVariantMap &expectedSavedCard = {});
    Q_INVOKABLE QString withoutCheckFollowUpTags(const QString &tags) const;
    Q_INVOKABLE void deleteCard(const QString &id);
    Q_INVOKABLE bool moveCards(const QVariantList &cardIds, const QString &destinationDeckId, const QString &requestId = {});
    Q_INVOKABLE void resetDeck(const QString &id);
    Q_INVOKABLE void resetCard(const QString &id);
    Q_INVOKABLE bool replaceCardWithAtomicCards(const QVariantMap &expectedSource,const QVariantList &proposals);
    Q_INVOKABLE void requestStartupReview();
    Q_INVOKABLE void startStartupReview();
    Q_INVOKABLE void dismissStartupReview();
    Q_INVOKABLE void startReview(const QString &deckId = {});
    Q_INVOKABLE void selectReviewCard(const QString &variantId);
    Q_INVOKABLE void navigateReview(int offset);
    Q_INVOKABLE void revealAnswer();
    Q_INVOKABLE void grade(int grade, double recallFraction = -1.0);
    Q_INVOKABLE void confirmGradeCorrection();
    Q_INVOKABLE void cancelGradeCorrection();
    Q_INVOKABLE void deferCard();
    Q_INVOKABLE void postponeCard(const QString &date);
    Q_INVOKABLE void postponeDays(int days);
    Q_INVOKABLE void pauseReview();
    Q_INVOKABLE void resumeReview();
    Q_INVOKABLE void stopReview();
    Q_INVOKABLE void setSpokenAnswer(const QString &answer);
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void exportCollection(const QString &path);
    Q_INVOKABLE void importCollection(const QString &path);
    Q_INVOKABLE void loadExampleDeck();
    Q_INVOKABLE void loadCardTimeline(const QString &cardId, int offset = 0, const QString &requestId = {});
    Q_INVOKABLE void loadStudyAnalytics(const QStringList &deckIds = {}, const QString &requestId = {});
    Q_INVOKABLE void acknowledgeSyncNotices(const QString &revision);
    void resetSyncConnection(const QString &requestId);
    void requestSyncIdentity(const QString &requestId);
    Q_INVOKABLE void requestSyncBatch(const QString &requestId = {});
    Q_INVOKABLE void applySyncResponse(const QVariantMap &response);
    bool applyHistory(const QString &id, bool redo);
    void forgetHistory(const QStringList &ids);
    [[nodiscard]] QVariantMap historyContext() const;
    void restoreHistoryContext(const QVariantMap &context);
    void reportHistoryError(const QString &code, const QString &message);

signals:
    void collectionIssuesChanged();
    void collectionLoadedChanged();
    void decksChanged(); void cardsChanged(); void decksSnapshotChanged(); void cardsSnapshotChanged();
    void dueCountsChanged(); void historyChanged(); void reviewSessionsChanged(); void reviewOrderChanged();
    void selectedDeckIdChanged(); void statusMessageChanged(); void currentCardChanged();
    void lastErrorChanged(); void busyChanged(); void reviewingChanged();
    void startupReviewCardChanged(); void startupReviewActiveChanged();
    void answerRevealedChanged(); void pausedChanged(); void reviewStateChanged();
    void responseSecondsChanged(); void spokenAnswerChanged();
    void pendingGradeCorrectionChanged();
    void atomicSplitApplied(const QString &sourceId,bool success,const QStringList &newIds);
    void syncNoticesChanged(const QVariantMap &notices);
    void syncConnectionReset(const QString &requestId, const QString &error);
    void syncBatchReady(const QVariantMap &batch);
    void syncBatchFailed(const QString &code, const QString &message);
    void syncBatchFailedForRequest(const QString &requestId,const QString &code,const QString &message);
    void syncResponseApplied(const QString &requestId,bool success,bool hasMore);
    void syncApplied(bool success, bool hasMore);
    void cardTimelineReady(const QString &cardId, const QVariantMap &result);
    void studyAnalyticsReady(const QStringList &deckIds, const QVariantMap &result);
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
    // Success reports durable persistence. Check the refreshed snapshot and
    // lastError before navigating to the saved card.
    void cardSaved(const QString &cardId, const QString &requestId, bool success);
    void cardNarrationSaved(const QString &cardId, const QString &variantKey, const QString &side,
                            const QString &requestId, bool success);
    void actionRecorded(const QString &id, const QString &label, const QVariantMap &beforeContext,
                        const QVariantMap &afterContext);
    void historyApplied(const QString &id, bool redo, bool success);
    void historyNavigationRequested(const QVariantMap &context);
    void historyInvalidated();

private slots:
    void checkDueRefresh();

private:
    bool invoke(const std::function<void(DatabaseWorker *)> &call, const QVariantMap &context = {});
    void handleSnapshot(const QVariantList &decks, const QVariantList &cards, const QVariantList &history, const QVariantList &reviewSessions);
    void handleOperation(bool ok, const QString &message, const QVariantMap &error);
    void scheduleDueRefresh(bool retry = false);
    void refreshDueCounts();
    bool dueCountsMismatch(const QDateTime &now, QDateTime *earliestFutureDue) const;
    void handleQueue(const QVariantList &cards, int total, bool resetCurrent, const QVariantMap &selectedCard,
                     bool inspecting, const QString &cursorVariantId);
    void setBusy(bool value);
    void setError(const QVariantMap &error);
    void updateElapsed();
    void freezeElapsed();
    void resetElapsed();
    bool reviewActionReady(bool needsAnswer, bool allowPaused = false);

    DatabaseWorker *m_worker = nullptr;
    QThread *m_thread = nullptr;
    QString m_storagePath;
    QString m_selectedDeckId;
    QString m_statusMessage;
    QString m_spokenAnswer;
    QString m_reviewCursorVariantId;
    QVariantList m_decks,m_cards,m_history,m_reviewSessions,m_pendingCards,m_reviewCards;
    QVariantList m_collectionIssues;
    LocalOnlyIndex m_localOnlyIndex{};
    bool m_collectionLoaded = false;
    QVariantMap m_syncNotices;
    QVariantMap m_currentCard,m_lastError,m_pendingGradeCorrection;
    QSet<QString> m_leftReviewedVariants;
    bool m_busy = true;
    bool m_reviewing = false;
    QVariantMap m_startupReviewCard{};
    bool m_startupReviewRequested = false;
    bool m_startupReviewDismissed = false;
    bool m_startupReviewActive = false;
    bool m_reviewingCompletedCard = false;
    bool m_answerRevealed = false;
    bool m_paused = false;
    int m_queueCount = 0;
    int m_reviewedCount = 0;
    int m_sessionTotal = 0;
    int m_pendingOperations = 1;
    int m_pendingCompletions = 0;
    QList<QVariantMap> m_operationContexts{QVariantMap{}};
    QVariantMap m_completedOperationContext;
    QVariantMap m_navigationContext;
    QString m_reviewOrder = QStringLiteral("weakest");
    double m_responseSeconds = 0.0;
    double m_accumulatedSeconds = 0.0;
    QElapsedTimer m_elapsed;
    QTimer m_elapsedTick;
    QTimer m_dueRefreshTimer;
    bool m_automaticDueRefreshPending = false;
    void clearPendingGradeCorrection();
};
