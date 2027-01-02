#include "checkfollowuptags.h"
#include "appcontroller.h"
#include "databaseworker.h"

#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QSettings>
#include <QThread>
#include <algorithm>
#include <cassert>
#include <cmath>

namespace {
QVariantList withoutFields(const QVariantList &items,const QStringList &fields)
{
    QVariantList result;
    result.reserve(items.size());
    for (const QVariant &item:items) {
        QVariantMap value=item.toMap();
        for (const QString &field:fields) (void)value.remove(field);
        result.append(value);
    }
    return result;
}

QVariantList selectFields(const QVariantList &items,const QStringList &fields)
{
    QVariantList result;
    result.reserve(items.size());
    for (const QVariant &item:items) {
        const QVariantMap source=item.toMap();
        QVariantMap value;
        for (const QString &field:fields) if (source.contains(field)) value.insert(field,source.value(field));
        result.append(value);
    }
    return result;
}
}

AppController::AppController(const QString &storageDir,QObject *parent)
    : QObject(parent),m_worker(new DatabaseWorker(QDir(storageDir).filePath(QStringLiteral("betterflash.sqlite")))),
      m_thread(new QThread(this)),m_storagePath(QDir(storageDir).filePath(QStringLiteral("betterflash.sqlite")))
{
    QSettings settings;
    const QString storedOrder=settings.value(QStringLiteral("review/order"),QStringLiteral("weakest")).toString();
    m_reviewOrder=(storedOrder==QStringLiteral("due")||storedOrder==QStringLiteral("weakest"))?storedOrder:QStringLiteral("weakest");
    m_worker->moveToThread(m_thread);
    connect(m_thread,&QThread::started,m_worker,&DatabaseWorker::initialize);
    connect(m_worker,&DatabaseWorker::snapshotReady,this,&AppController::handleSnapshot);
    connect(m_worker,&DatabaseWorker::collectionIssuesReady,this,[this](const QVariantList &issues) {
        if (m_collectionIssues == issues) return;
        m_collectionIssues = issues;
        emit collectionIssuesChanged();
    });
    connect(m_worker,&DatabaseWorker::historyClearedForRecovery,this,&AppController::historyInvalidated);
    connect(m_worker,&DatabaseWorker::operationFinished,this,&AppController::handleOperation);
    connect(m_worker,&DatabaseWorker::reviewQueueReady,this,&AppController::handleQueue);
    connect(m_worker,&DatabaseWorker::startupReviewCandidateReady,this,[this](const QVariantMap &card,const QVariantMap &error) {
        if (m_startupReviewDismissed || m_reviewing || m_startupReviewActive) return;
        if (!error.isEmpty()) { setError(error); return; }
        if (card.isEmpty()) return;
        m_startupReviewCard=card;
        emit startupReviewCardChanged();
    });

    connect(m_worker,&DatabaseWorker::atomicSplitApplied,this,&AppController::atomicSplitApplied);
    connect(m_worker,&DatabaseWorker::syncConnectionReset,this,&AppController::syncConnectionReset);
    connect(m_worker,&DatabaseWorker::syncBatchReady,this,&AppController::syncBatchReady);
    connect(m_worker,&DatabaseWorker::syncBatchFailed,this,&AppController::syncBatchFailed);
    connect(m_worker,&DatabaseWorker::syncBatchFailedForRequest,this,&AppController::syncBatchFailedForRequest);
    connect(m_worker,&DatabaseWorker::syncResponseApplied,this,&AppController::syncResponseApplied);
    connect(m_worker,&DatabaseWorker::syncApplied,this,&AppController::syncApplied);
    connect(m_worker,&DatabaseWorker::cardTimelineReady,this,&AppController::cardTimelineReady);
    connect(m_worker,&DatabaseWorker::studyAnalyticsReady,this,&AppController::studyAnalyticsReady);
    connect(m_worker,&DatabaseWorker::deckTagVocabularySaved,this,&AppController::deckTagVocabularySaved);
    connect(m_worker,&DatabaseWorker::suggestedTagsApplied,this,&AppController::suggestedTagsApplied);
    connect(m_worker,&DatabaseWorker::checkReviewMarked,this,&AppController::checkReviewMarked);
    connect(m_worker,&DatabaseWorker::checkFollowUpDismissed,this,&AppController::checkFollowUpDismissed);
    connect(m_worker,&DatabaseWorker::moveCardsFinished,this,&AppController::moveCardsFinished);
    connect(m_worker,&DatabaseWorker::moveDeckFinished,this,&AppController::moveDeckFinished);
    connect(m_worker,&DatabaseWorker::deckCheckpointsReady,this,&AppController::deckCheckpointsReady);
    connect(m_worker,&DatabaseWorker::checkpointChangesReady,this,&AppController::checkpointChangesReady);
    connect(m_worker,&DatabaseWorker::deckCheckpointFinished,this,&AppController::deckCheckpointFinished);
    connect(m_worker,&DatabaseWorker::cardSaved,this,&AppController::cardSaved);
    connect(m_worker,&DatabaseWorker::cardNarrationSaved,this,&AppController::cardNarrationSaved);
    connect(m_worker,&DatabaseWorker::actionRecorded,this,[this](const QString &id,const QString &label) {
        emit actionRecorded(id,label,m_completedOperationContext,historyContext());
    });
    connect(m_worker,&DatabaseWorker::syncNoticesChanged,this,[this](const QVariantMap &notices) {
        m_syncNotices=notices;
        emit syncNoticesChanged(notices);
    });
    connect(m_worker,&DatabaseWorker::historyApplied,this,&AppController::historyApplied);
    connect(m_worker,&DatabaseWorker::historyError,this,[this](const QString &code,const QString &message,const QString &detail) {
        emit historyInvalidated();
        setError({{"code",code},{"message",message},{"detail",detail}});
    });
    connect(m_thread,&QThread::finished,m_worker,&QObject::deleteLater);
    m_elapsedTick.setInterval(250);
    connect(&m_elapsedTick,&QTimer::timeout,this,&AppController::updateElapsed);
    m_dueRefreshTimer.setSingleShot(true);
    connect(&m_dueRefreshTimer,&QTimer::timeout,this,&AppController::checkDueRefresh);
    m_thread->start();
}
AppController::~AppController()
{
    m_elapsedTick.stop();
    m_dueRefreshTimer.stop();
    // SQLite connections are closed and removed by the thread that owns them.
    QMetaObject::invokeMethod(m_worker,[worker=m_worker]{worker->shutdown();},Qt::BlockingQueuedConnection);
    m_thread->quit();m_thread->wait();
}
QString AppController::mediaPath() const { return QDir(QFileInfo(m_storagePath).absolutePath()).filePath(QStringLiteral("media")); }
QString AppController::clozePlainText(const QString &source) const
{
    const auto parts = betterflash::model::parseCloze(source);
    if (!parts) return source;
    QString result;
    qsizetype offset = 0;
    for (const struct betterflash::model::ClozePart &part : *parts) {
        result += source.mid(offset, part.start - offset);
        result += part.answer;
        offset = part.start + part.length;
    }
    return result + source.mid(offset);
}
int AppController::answerPartCount(const QString &source) const
{
    return betterflash::model::parseAnswerParts(source).count;
}

bool AppController::hasClozeMarkers(const QString &source) const
{
    for (qsizetype offset = source.indexOf(QStringLiteral("[cloze")); offset >= 0;
         offset = source.indexOf(QStringLiteral("[cloze"), offset + 1)) {
        qsizetype slashes = 0;
        for (qsizetype index = offset - 1; index >= 0 && source.at(index) == QLatin1Char('\\'); --index) ++slashes;
        if (slashes % 2 == 0) return true;
    }
    return false;
}
bool AppController::clozeSelectionOverlaps(const QString &source, const int start, const int end) const
{
    if (start < 0 || end < start || end > source.size()) return true;
    const auto parts = betterflash::model::parseCloze(source);
    if (!parts) return hasClozeMarkers(source);
    return std::any_of(parts->cbegin(), parts->cend(), [start, end](const struct betterflash::model::ClozePart &part) {
        return start < part.start + part.length && end > part.start;
    });
}
bool AppController::invoke(const std::function<void(DatabaseWorker *)> &call,const QVariantMap &context)
{
    assert(thread()==QThread::currentThread());
    m_operationContexts.append(context.isEmpty()?historyContext():context);
    ++m_pendingOperations;++m_pendingCompletions;setBusy(true);
    const bool queued=QMetaObject::invokeMethod(m_worker,[this,worker=m_worker,call]{
        call(worker);
        QMetaObject::invokeMethod(this,[this]{
            assert(m_pendingCompletions>0);
            --m_pendingCompletions;
            setBusy(m_pendingOperations>0||m_pendingCompletions>0);
        },Qt::QueuedConnection);
    },Qt::QueuedConnection);
    if (!queued) {
        --m_pendingCompletions;
        handleOperation(false,"Could not queue the operation. Restart the application.",{{"code","WORKER_UNAVAILABLE"},{"message","Could not queue the operation. Restart the application."},{"detail",QString()}});
        return false;
    }
    return true;
}
void AppController::setBusy(bool value) { if (m_busy!=value) {m_busy=value;emit busyChanged();} }
void AppController::setError(const QVariantMap &error) {m_lastError=error;emit lastErrorChanged();}
void AppController::setSelectedDeckId(const QString &id)
{ if (m_selectedDeckId!=id) {m_selectedDeckId=id;emit selectedDeckIdChanged();} }
void AppController::setReviewOrder(const QString &order)
{
    const QString normalized=order==QStringLiteral("due")?QStringLiteral("due"):order==QStringLiteral("weakest")?QStringLiteral("weakest"):QString();
    if (normalized.isEmpty()||normalized==m_reviewOrder) return;
    m_reviewOrder=normalized;
    QSettings().setValue(QStringLiteral("review/order"),m_reviewOrder);
    emit reviewOrderChanged();
}
void AppController::createDeck(const QString &name,const QString &description,const QString &parentId)
{ invoke([=](DatabaseWorker *worker){worker->createDeck(name,description,parentId);}); }
void AppController::updateDeck(const QString &id,const QString &name,const QString &description,const QString &parentId)
{ invoke([=](DatabaseWorker *worker){worker->updateDeck(id,name,description,parentId);}); }
void AppController::setDeckLocalOnly(const QString &id,const bool localOnly)
{ invoke([=](DatabaseWorker *worker){worker->setLocalOnly(QStringLiteral("deck"),id,localOnly);}); }
void AppController::setCardLocalOnly(const QString &id,const bool localOnly)
{ invoke([=](DatabaseWorker *worker){worker->setLocalOnly(QStringLiteral("card"),id,localOnly);}); }
bool AppController::setDeckTagVocabulary(const QString &deckId, const QStringList &tags, const QString &requestId, const QStringList &expectedVocabulary)
{
    if (m_busy) {
        setError({{"code","OPERATION_BUSY"},{"message","Finish the current operation before saving deck tags."},{"detail",QString()}});
        emit deckTagVocabularySaved(deckId,requestId,false); return false;
    }
    const bool queued=invoke([=](DatabaseWorker *worker) { worker->setDeckTagVocabulary(deckId,tags,requestId,expectedVocabulary); });
    if (!queued) emit deckTagVocabularySaved(deckId,requestId,false);
    return queued;
}
bool AppController::applySuggestedTags(const QVariantList &proposals, const QString &requestId, const QString &deckId, const QStringList &expectedVocabulary)
{
    if (m_busy) {
        setError({{"code","OPERATION_BUSY"},{"message","Finish the current operation before applying suggested tags."},{"detail",QString()}});
        emit suggestedTagsApplied(requestId,false); return false;
    }
    const bool queued=invoke([=](DatabaseWorker *worker) { worker->applySuggestedTags(proposals,requestId,deckId,expectedVocabulary); });
    if (!queued) emit suggestedTagsApplied(requestId,false);
    return queued;
}
bool AppController::moveDeck(const QString &id, const QString &parentId)
{
    if (m_busy) {
        setError({{"code", "OPERATION_BUSY"}, {"message", "Finish the current operation before moving a deck."}, {"detail", QString()}});
        emit moveDeckFinished(false, id, parentId);
        return false;
    }
    if (!betterflash::model::validUuid(id) || (!parentId.isEmpty() && !betterflash::model::validUuid(parentId))) {
        setError({{"code", "INVALID_DECK_MOVE"}, {"message", "Choose a valid deck and destination."}, {"detail", QString()}});
        emit moveDeckFinished(false, id, parentId);
        return false;
    }
    const bool queued = invoke([=](DatabaseWorker *worker) { worker->moveDeck(id, parentId); });
    if (!queued) emit moveDeckFinished(false, id, parentId);
    return queued;
}
void AppController::deleteDeck(const QString &id)
{ invoke([=](DatabaseWorker *worker){worker->deleteDeck(id);}); }
bool AppController::loadDeckCheckpoints(const QString &deckId, const QString &requestId)
{
    return QMetaObject::invokeMethod(m_worker, [worker = m_worker, deckId, requestId] {
        worker->loadDeckCheckpoints(deckId, requestId);
    }, Qt::QueuedConnection);
}
bool AppController::loadCheckpointChanges(const QString &deckId, const QString &checkpointId, const QString &requestId)
{
    return QMetaObject::invokeMethod(m_worker, [worker = m_worker, deckId, checkpointId, requestId] {
        worker->loadCheckpointChanges(deckId, checkpointId, requestId);
    }, Qt::QueuedConnection);
}
bool AppController::createDeckCheckpoint(const QString &deckId, const QString &note, const QString &summary,
                                         const QString &expectedToken, const QString &requestId)
{
    if (m_busy) return false;
    return invoke([=](DatabaseWorker *worker) {
        worker->createDeckCheckpoint(deckId, note, summary, expectedToken, requestId);
    });
}
bool AppController::deleteDeckCheckpoint(const QString &deckId, const QString &checkpointId, const QString &requestId)
{
    if (m_busy) return false;
    return invoke([=](DatabaseWorker *worker) {
        worker->deleteDeckCheckpoint(deckId, checkpointId, requestId);
    });
}
bool AppController::restoreDeckCheckpoint(const QString &deckId, const QString &checkpointId,
                                          const QString &expectedToken, const QString &requestId)
{
    if (m_busy) return false;
    if (m_reviewing) {
        setError({{"code", "CHECKPOINT_REVIEW_ACTIVE"},
                  {"message", "End the current review before restoring a checkpoint."}, {"detail", QString()}});
        return false;
    }
    return invoke([=](DatabaseWorker *worker) {
        worker->restoreDeckCheckpoint(deckId, checkpointId, expectedToken, requestId);
    });
}
bool AppController::saveCard(const QString &id,const QString &deckId,const QString &kind,const QString &front,const QString &back,const QString &tags,int points,const QString &requestId,const bool localOnly)
{
    const QString savedTags=id.isEmpty()?tags:betterflash::checkfollowup::withoutTags(tags);
    const struct betterflash::model::Card candidate{id.isEmpty()?betterflash::model::uuid():id,deckId,kind,front,back,savedTags,points};
    const auto valid=betterflash::model::cardFromMap(betterflash::model::toMap(candidate));
    if (!valid) {
        setError({{"code",kind==QStringLiteral("cloze")?"INVALID_CLOZE":"INVALID_CARD"},{"message","Could not save the card. Correct the card fields."},{"detail",valid.error()}});
        emit cardSaved(id,requestId,false);
        return false;
    }
    const int derivedPoints = betterflash::model::answerPoints(back);
    const bool queued = invoke([=](DatabaseWorker *worker){worker->saveCard(id,deckId,kind,front,back,savedTags,derivedPoints,requestId,localOnly);});
    if (!queued) emit cardSaved(id,requestId,false);
    return queued;
}
bool AppController::setCardNarration(const QString &cardId,const QString &variantKey,const QString &side,const QString &mediaName,const QString &requestId,const QString &fingerprint)
{
    if (m_busy) {
        setError({{"code","OPERATION_BUSY"},{"message","Finish the current operation before saving narration."},{"detail",QString()}});
        emit cardNarrationSaved(cardId,variantKey,side,requestId,false);
        return false;
    }
    if (!betterflash::model::validUuid(cardId) || variantKey.isEmpty()
        || (side != QStringLiteral("front") && side != QStringLiteral("back"))) {
        setError({{"code","NARRATION_REQUEST_INVALID"},{"message","Choose a valid card narration target."},{"detail",QString()}});
        emit cardNarrationSaved(cardId,variantKey,side,requestId,false);
        return false;
    }
    const bool queued = invoke([=](DatabaseWorker *worker) {
        worker->setCardNarration(cardId,variantKey,side,mediaName,requestId,fingerprint);
    });
    if (!queued) emit cardNarrationSaved(cardId,variantKey,side,requestId,false);
    return queued;
}
bool AppController::confirmCardNarration(const QString &cardId,const QString &variantKey,const QString &side,const QString &mediaName,const QString &expectedFingerprint,const QString &requestId)
{
    if (m_busy) {
        setError({{"code","OPERATION_BUSY"},{"message","Finish the current operation before confirming narration."},{"detail",QString()}});
        emit cardNarrationSaved(cardId,variantKey,side,requestId,false);
        return false;
    }
    if (!betterflash::model::validUuid(cardId) || variantKey.isEmpty()
        || (side != QStringLiteral("front") && side != QStringLiteral("back"))) {
        setError({{"code","NARRATION_REQUEST_INVALID"},{"message","Choose a valid card narration target."},{"detail",QString()}});
        emit cardNarrationSaved(cardId,variantKey,side,requestId,false);
        return false;
    }
    const bool queued = invoke([=](DatabaseWorker *worker) {
        worker->confirmCardNarration(cardId,variantKey,side,mediaName,expectedFingerprint,requestId);
    });
    if (!queued) emit cardNarrationSaved(cardId,variantKey,side,requestId,false);
    return queued;
}
bool AppController::markCardsForCheckReview(const QVariantList &expectedCards, const QString &mode, const QString &requestId)
{
    if (m_busy) {
        setError({{"code","OPERATION_BUSY"},{"message","Finish the current operation before marking cards for review."},{"detail",QString()}});
        emit checkReviewMarked(requestId,false);
        return false;
    }
    if (expectedCards.isEmpty() || expectedCards.size() > betterflash::model::maxCollectionRecords
        || (mode != QStringLiteral("correctness") && mode != QStringLiteral("completeness"))) {
        setError({{"code","CHECK_REVIEW_REQUEST"},{"message","Choose at least one card from a correctness or completeness check."},{"detail",QString()}});
        emit checkReviewMarked(requestId,false);
        return false;
    }
    const bool queued=invoke([=](DatabaseWorker *worker) { worker->markCardsForCheckReview(expectedCards,mode,requestId); });
    if (!queued) emit checkReviewMarked(requestId,false);
    return queued;
}
QString AppController::withoutCheckFollowUpTags(const QString &tags) const
{
    return betterflash::checkfollowup::withoutTags(tags);
}
bool AppController::dismissCheckFollowUp(const QString &cardId, const QString &requestId,
                                         const QVariantMap &expectedSavedCard)
{
    const bool queued=invoke([=](DatabaseWorker *worker) { worker->dismissCheckFollowUp(cardId,requestId,expectedSavedCard); });
    if (!queued) emit checkFollowUpDismissed(cardId,requestId,false);
    return queued;
}
void AppController::deleteCard(const QString &id)
{ invoke([=](DatabaseWorker *worker){worker->deleteCard(id);}); }
bool AppController::moveCards(const QVariantList &cardIds, const QString &destinationDeckId, const QString &requestId)
{
    if (m_busy) {
        setError({{"code", "OPERATION_BUSY"}, {"message", "Finish the current operation before moving cards."}, {"detail", QString()}});
        emit moveCardsFinished(false, destinationDeckId, requestId);
        return false;
    }
    if (cardIds.isEmpty() || cardIds.size() > betterflash::model::maxCollectionRecords
        || !betterflash::model::validUuid(destinationDeckId)) {
        setError({{"code", "INVALID_CARD_MOVE"}, {"message", "Choose one or more cards and a valid destination deck."}, {"detail", QString()}});
        emit moveCardsFinished(false, destinationDeckId, requestId);
        return false;
    }
    const bool queued = invoke([=](DatabaseWorker *worker) { worker->moveCards(cardIds, destinationDeckId, requestId); });
    if (!queued) emit moveCardsFinished(false, destinationDeckId, requestId);
    return queued;
}
bool AppController::developmentToolsEnabled() const
{
#ifdef BETTERFLASH_DEVELOPMENT_TOOLS
    return true;
#else
    return false;
#endif
}
void AppController::resetDeck(const QString &id)
{
    if (m_busy) return;
    invoke([=](DatabaseWorker *worker){worker->resetReviewState(id,true);});
}
void AppController::resetCard(const QString &id)
{
    if (m_busy) return;
    invoke([=](DatabaseWorker *worker){worker->resetReviewState(id,false);});
}
bool AppController::replaceCardWithAtomicCards(const QVariantMap &expectedSource,const QVariantList &proposals)
{
    const auto source=betterflash::model::cardFromMap(expectedSource);
    if (!source) {
        setError({{"code","INVALID_ATOMIC_SPLIT"},{"message","Could not replace the card. Choose a valid source card."},{"detail",source.error()}});return false;
    }
    const auto valid=betterflash::model::atomicCardsFromProposals(*source,proposals);
    if (!valid) {
        setError({{"code","INVALID_ATOMIC_SPLIT"},{"message","Could not replace the card. Correct the proposed cards."},{"detail",valid.error()}});return false;
    }
    return invoke([=](DatabaseWorker *worker){worker->replaceCardWithAtomicCards(expectedSource,proposals);});
}
void AppController::requestStartupReview()
{
    if (!m_collectionLoaded || m_startupReviewRequested) return;
    m_startupReviewRequested=true;
    if (m_reviewing || m_startupReviewActive || m_startupReviewDismissed) {
        m_startupReviewDismissed=true;
        return;
    }
    const bool queued=QMetaObject::invokeMethod(m_worker,[worker=m_worker] {
        worker->selectStartupReviewCandidate();
    },Qt::QueuedConnection);
    if (!queued)
        setError({{"code","STARTUP_REVIEW_UNAVAILABLE"},{"message","Could not request a quick review. Continue with a regular review or restart the application."},{"detail",QString()}});
}
void AppController::startStartupReview()
{
    if (m_busy) return;
    if (m_reviewing || m_startupReviewActive || m_startupReviewCard.isEmpty()) {
        setError({{"code","STARTUP_REVIEW_UNAVAILABLE"},
                  {"message","This quick review is no longer available. Start a regular review instead."},
                  {"detail",QString()}});
        return;
    }
    const QVariantMap expected=m_startupReviewCard;
    QVariantMap context=historyContext();
    context.insert("startupReviewStart",true);
    m_reviewedCount=0;m_sessionTotal=0;m_spokenAnswer.clear();m_paused=false;m_leftReviewedVariants.clear();clearPendingGradeCorrection();
    m_startupReviewActive=true;
    emit startupReviewActiveChanged();
    emit spokenAnswerChanged();emit pausedChanged();emit reviewStateChanged();
    (void)invoke([expected](DatabaseWorker *worker){worker->beginStartupReview(expected);},context);
}
void AppController::dismissStartupReview()
{
    if (!m_startupReviewActive) {
        m_startupReviewDismissed=true;
        const bool queued=QMetaObject::invokeMethod(m_worker,[worker=m_worker] {
            worker->cancelStartupReviewCandidate();
        },Qt::QueuedConnection);
        if (!queued)
            setError({{"code","STARTUP_REVIEW_UNAVAILABLE"},{"message","Could not cancel quick review preparation. Restart the application if it continues."},{"detail",QString()}});
        if (!m_startupReviewCard.isEmpty()) {
            m_startupReviewCard.clear();
            emit startupReviewCardChanged();
        }
        return;
    }
    if (m_busy) return;
    m_startupReviewDismissed=true;
    clearPendingGradeCorrection();freezeElapsed();
    QVariantMap context=historyContext();
    context.insert("startupReviewEnd",true);
    (void)invoke([](DatabaseWorker *worker){worker->endStartupReview();},context);
}
void AppController::startReview(const QString &deckId)
{
    if (m_busy) return;
    if (m_startupReviewActive) {
        setError({{"code","STARTUP_REVIEW_ACTIVE"},{"message","Close the quick review before starting another review."},{"detail",QString()}});
        return;
    }
    m_startupReviewDismissed=true;
    if (!m_startupReviewCard.isEmpty()) {m_startupReviewCard.clear();emit startupReviewCardChanged();}
    const QVariantMap context=historyContext();
    m_reviewedCount=0;m_sessionTotal=0;m_spokenAnswer.clear();m_paused=false;m_leftReviewedVariants.clear();clearPendingGradeCorrection();
    emit spokenAnswerChanged();emit pausedChanged();emit reviewStateChanged();
    const QString requestedOrder=m_reviewOrder;
    invoke([deckId,requestedOrder](DatabaseWorker *worker){worker->beginReview(deckId,requestedOrder);},context);
}
void AppController::selectReviewCard(const QString &variantId)
{
    if (m_busy) return;
    if (!m_reviewing) {
        setError({{"code","REVIEW_INACTIVE"},{"message","Start a review before choosing a card."},{"detail",QString()}});return;
    }
    if (variantId==m_currentCard.value("variantId").toString()) return;
    clearPendingGradeCorrection();
    invoke([=](DatabaseWorker *worker){worker->selectReviewCard(variantId);});
}
void AppController::navigateReview(int offset)
{
    if (m_busy||m_paused||!m_reviewing||offset==0||m_reviewCards.isEmpty()) return;
    const QString current=m_currentCard.value("variantId").toString();
    const auto found=std::find_if(m_reviewCards.cbegin(),m_reviewCards.cend(),[&](const QVariant &value){return value.toMap().value("variantId").toString()==current;});
    if (found==m_reviewCards.cend()) return;
    const qint64 index=found-m_reviewCards.cbegin();
    const qint64 target=std::clamp(index+static_cast<qint64>(offset),qint64(0),static_cast<qint64>(m_reviewCards.size()-1));
    if (target!=index) selectReviewCard(m_reviewCards.at(target).toMap().value("variantId").toString());
}
void AppController::updateElapsed()
{
    if (m_elapsed.isValid()) {
        m_responseSeconds=std::min(86400.0,m_accumulatedSeconds+m_elapsed.nsecsElapsed()/1.0e9);
        emit responseSecondsChanged();
    }
}
void AppController::freezeElapsed()
{
    updateElapsed();m_accumulatedSeconds=m_responseSeconds;m_elapsed.invalidate();m_elapsedTick.stop();
}
void AppController::resetElapsed()
{
    m_elapsed.invalidate();m_accumulatedSeconds=0;m_responseSeconds=0;
    if (m_reviewing&&!m_paused&&!m_reviewingCompletedCard&&m_currentCard.value("sessionGrade",-1).toInt()<0) {m_elapsed.start();m_elapsedTick.start();}
    else { m_elapsedTick.stop(); }
    emit responseSecondsChanged();
}
bool AppController::reviewActionReady(bool needsAnswer, bool allowPaused)
{
    if (m_busy||(m_paused&&!allowPaused)) return false;
    if (!m_reviewing||m_currentCard.isEmpty()||(needsAnswer&&!m_answerRevealed)) {
        setError({{"code","REVIEW_NOT_READY"},{"message",needsAnswer?"Reveal the answer before grading this card.":"Start a review first."},{"detail",QString()}});return false;
    }
    return true;
}
void AppController::revealAnswer()
{
    if (!reviewActionReady(false)||m_answerRevealed) return;
    if (m_startupReviewActive) {
        freezeElapsed();m_answerRevealed=true;emit answerRevealedChanged();
        return;
    }
    QVariantMap context=historyContext();context.insert("restoreOnFailure",true);
    freezeElapsed();m_answerRevealed=true;emit answerRevealedChanged();
    invoke([](DatabaseWorker *worker){worker->recordReviewUiAction(QStringLiteral("Reveal answer"));},context);
}
void AppController::grade(int grade,double recall)
{
    if (grade<0||grade>4||!std::isfinite(recall)||(recall!=-1.0&&(recall<0||recall>1))) {
        setError({{"code","INVALID_GRADE"},{"message","Choose a grade from 0 to 4 and a recall fraction between 0 and 1."},{"detail",QString()}});return;
    }
    if (!reviewActionReady(true)) return;
    const double fraction=recall==-1.0?(grade==0?0.0:grade==1?0.5:1.0):recall;
    const int existing=m_currentCard.value("sessionGrade",-1).toInt();
    const double currentRecall=m_currentCard.value("sessionRecall",-1.0).toDouble();
    if (existing>=0&&m_leftReviewedVariants.contains(m_currentCard.value("variantId").toString())
        &&(existing!=grade||!qFuzzyCompare(currentRecall+1.0,fraction+1.0))) {
        m_pendingGradeCorrection={{"variantId",m_currentCard.value("variantId")},{"card",m_currentCard},{"currentGrade",existing},{"currentRecall",m_currentCard.value("sessionRecall",-1.0)},{"requestedGrade",grade},{"requestedRecall",fraction}};
        emit pendingGradeCorrectionChanged();
        return;
    }
    clearPendingGradeCorrection();
    const double seconds=m_responseSeconds;
    const QString expectedVariant=m_currentCard.value("variantId").toString();
    invoke([=](DatabaseWorker *worker){worker->gradeCard(grade,fraction,seconds,expectedVariant);});
}
void AppController::confirmGradeCorrection()
{
    if (m_pendingGradeCorrection.isEmpty()||m_busy||m_paused||!m_reviewing||!m_answerRevealed) return;
    const QVariantMap pending=m_pendingGradeCorrection;
    if (pending.value("variantId").toString()!=m_currentCard.value("variantId").toString()
        ||pending.value("card").toMap().value("sessionReviewId")!=m_currentCard.value("sessionReviewId")
        ||pending.value("currentGrade").toInt()!=m_currentCard.value("sessionGrade",-1).toInt()
        ||!qFuzzyCompare(pending.value("currentRecall").toDouble()+1.0,m_currentCard.value("sessionRecall",-1.0).toDouble()+1.0)) { clearPendingGradeCorrection(); return; }
    clearPendingGradeCorrection();
    const QString expected=pending.value("variantId").toString();
    invoke([=](DatabaseWorker *worker){worker->gradeCard(pending.value("requestedGrade").toInt(),pending.value("requestedRecall").toDouble(),pending.value("card").toMap().value("responseSeconds",0.0).toDouble(),expected);});
}
void AppController::cancelGradeCorrection()
{ clearPendingGradeCorrection(); }
void AppController::clearPendingGradeCorrection()
{
    if (m_pendingGradeCorrection.isEmpty()) return;
    m_pendingGradeCorrection.clear();emit pendingGradeCorrectionChanged();
}
void AppController::deferCard()
{
    if (m_reviewingCompletedCard) {
        setError({{"code","REVIEW_INSPECTION"},{"message","Choose an unreviewed queue card before deferring."},{"detail",QString()}});
        return;
    }
    if (reviewActionReady(false, true)) {clearPendingGradeCorrection();invoke([](DatabaseWorker *worker){worker->defer();});}
}
void AppController::postponeCard(const QString &date)
{
    if (m_reviewingCompletedCard) {
        setError({{"code","REVIEW_INSPECTION"},{"message","Choose an unreviewed queue card before postponing."},{"detail",QString()}});
        return;
    }
    if (reviewActionReady(false, true)) {clearPendingGradeCorrection();invoke([=](DatabaseWorker *worker){worker->postpone(date);});}
}
void AppController::postponeDays(int days)
{
    if (days<1||days>36500) {setError({{"code","INVALID_POSTPONE_DATE"},{"message","Choose between 1 and 36500 days."},{"detail",QString()}});return;}
    postponeCard(QDate::currentDate().addDays(days).toString(Qt::ISODate));
}
void AppController::pauseReview()
{
    if (m_busy||!m_reviewing||m_paused) return;
    if (m_startupReviewActive) {
        clearPendingGradeCorrection();freezeElapsed();m_paused=true;emit pausedChanged();
        return;
    }
    QVariantMap context=historyContext();context.insert("restoreOnFailure",true);
    clearPendingGradeCorrection();freezeElapsed();m_paused=true;emit pausedChanged();
    invoke([](DatabaseWorker *worker){worker->recordReviewUiAction(QStringLiteral("Pause review"));},context);
}
void AppController::resumeReview()
{
    if (m_busy||!m_reviewing||!m_paused) return;
    if (m_startupReviewActive) {
        m_paused=false;
        if (!m_answerRevealed&&!m_reviewingCompletedCard&&m_currentCard.value("sessionGrade",-1).toInt()<0) {
            m_elapsed.start();m_elapsedTick.start();
        }
        emit pausedChanged();
        return;
    }
    QVariantMap context=historyContext();context.insert("restoreOnFailure",true);
    m_paused=false;
    if (!m_answerRevealed&&!m_reviewingCompletedCard&&m_currentCard.value("sessionGrade",-1).toInt()<0) {m_elapsed.start();m_elapsedTick.start();}
    emit pausedChanged();
    invoke([](DatabaseWorker *worker){worker->recordReviewUiAction(QStringLiteral("Resume review"));},context);
}
void AppController::stopReview()
{
    if (m_startupReviewActive) { dismissStartupReview(); return; }
    if (!m_reviewing) return;
    clearPendingGradeCorrection();freezeElapsed();invoke([](DatabaseWorker *worker){worker->endReview();});
}
void AppController::setSpokenAnswer(const QString &answer)
{m_spokenAnswer=answer.left(1024*1024);emit spokenAnswerChanged();}
void AppController::refresh() {invoke([](DatabaseWorker *worker){worker->snapshot();});}
void AppController::acknowledgeSyncNotices(const QString &revision) {invoke([revision](DatabaseWorker *worker){worker->acknowledgeSyncNotices(revision);});}
void AppController::resetSyncConnection(const QString &requestId)
{
    if (!invoke([requestId](DatabaseWorker *worker) { worker->resetSyncConnection(requestId); }))
        emit syncConnectionReset(requestId, QStringLiteral("WORKER_UNAVAILABLE: Could not queue the sync reset. Restart BetterFlash and retry."));
}
void AppController::requestSyncIdentity(const QString &requestId) {invoke([=](DatabaseWorker *worker){worker->requestSyncBatch(requestId,true);});}
void AppController::requestSyncBatch(const QString &requestId) {invoke([=](DatabaseWorker *worker){worker->requestSyncBatch(requestId);});}
void AppController::applySyncResponse(const QVariantMap &response)
{invoke([=](DatabaseWorker *worker){worker->applySyncResponse(response);});}
void AppController::exportCollection(const QString &path)
{invoke([=](DatabaseWorker *worker){worker->exportCollection(path);});}
void AppController::importCollection(const QString &path)
{invoke([=](DatabaseWorker *worker){worker->importCollection(path);});}
void AppController::loadExampleDeck() {invoke([](DatabaseWorker *worker){worker->loadExample();});}
void AppController::loadCardTimeline(const QString &cardId, int offset, const QString &requestId)
{
    const QString requestedId=cardId;
    const int requestedOffset=offset;
    const QString requestedRequestId=requestId;
    const bool queued=QMetaObject::invokeMethod(m_worker,[worker=m_worker,requestedId,requestedOffset,requestedRequestId]{
        worker->loadCardTimeline(requestedId,requestedOffset,requestedRequestId);
    },Qt::QueuedConnection);
    if (!queued) emit cardTimelineReady(requestedId,{{"requestId",requestedRequestId},{"offset",requestedOffset},{"events",QVariantList{}},{"totalEvents",0},{"hasMore",false},{"nextOffset",0},{"reviewCount",0},{"successfulCount",0},{"averageRecall",0.0},{"averageSeconds",0.0},{"firstRecordedAt",QString()},{"firstSavedAt",QString()},{"error",QVariantMap{{"code","WORKER_UNAVAILABLE"},{"message","Could not load card history. Restart the application."},{"details",QString()}}}});
}
void AppController::loadStudyAnalytics(const QStringList &deckIds, const QString &requestId)
{
    const QStringList requestedDeckIds = deckIds;
    const QString requestedRequestId = requestId;
    const QString requestedToday = QDate::currentDate().toString(Qt::ISODate);
    const bool queued = QMetaObject::invokeMethod(m_worker, [worker = m_worker, requestedDeckIds, requestedRequestId] {
        worker->loadStudyAnalytics(requestedDeckIds, requestedRequestId);
    }, Qt::QueuedConnection);
    if (!queued) {
        emit studyAnalyticsReady(requestedDeckIds, {{"requestId", requestedRequestId}, {"deckIds", QVariant::fromValue(requestedDeckIds)},
            {"today", requestedToday}, {"firstDate", requestedToday},
            {"days", QVariantList{}}, {"stats", QVariantMap{{"practiceScore", QVariant{}}, {"averageRecall", QVariant{}}, {"averageGrade", QVariant{}},
                {"eligibleDecks", 0}, {"reviewedDecks", 0}, {"totalVariants", 0}, {"reviewedVariants", 0}, {"activeDays", 0},
                {"windowDays", 30}, {"recallChange", QVariant{}}, {"currentReviewCount", 0}}},
            {"error", QVariantMap{{"code", "WORKER_UNAVAILABLE"}, {"message", "Could not load study analytics. Restart the application."}, {"detail", QString()}}}});
    }
}
void AppController::handleSnapshot(const QVariantList &decks,const QVariantList &cards,const QVariantList &history,const QVariantList &reviewSessions)
{
    if (!m_collectionLoaded) { m_collectionLoaded = true; emit collectionLoadedChanged(); }
    static const QStringList deckDueFields{
        QStringLiteral("ownDueCount"),QStringLiteral("ownLaterCount"),QStringLiteral("ownNewDueCount"),
        QStringLiteral("ownReviewDueCount"),QStringLiteral("dueCount"),QStringLiteral("laterCount"),
        QStringLiteral("newDueCount"),QStringLiteral("reviewDueCount")};
    static const QStringList cardDueFields{QStringLiteral("dueCount")};
    const bool cardsContentChanged=withoutFields(m_cards,cardDueFields)!=withoutFields(cards,cardDueFields);
    const bool decksContentChanged=withoutFields(m_decks,deckDueFields)!=withoutFields(decks,deckDueFields);
    const bool dueCountsChanged=selectFields(m_cards,cardDueFields)!=selectFields(cards,cardDueFields)
        ||selectFields(m_decks,deckDueFields)!=selectFields(decks,deckDueFields);
    const bool historySnapshotChanged=m_history!=history;
    const bool sessionsChanged=m_reviewSessions!=reviewSessions;
    m_decks=decks;m_cards=cards;m_history=history;m_reviewSessions=reviewSessions;
    m_localOnlyIndex=LocalOnlyIndex(m_decks,m_cards);
    emit decksSnapshotChanged();emit cardsSnapshotChanged();
    if (decksContentChanged) emit decksChanged();
    if (cardsContentChanged) emit cardsChanged();
    if (dueCountsChanged) emit this->dueCountsChanged();
    if (historySnapshotChanged) emit historyChanged();
    if (sessionsChanged) emit reviewSessionsChanged();
    if (!m_selectedDeckId.isEmpty()) {
        const bool exists=std::any_of(m_decks.begin(),m_decks.end(),[&](const QVariant &d){return d.toMap().value("id").toString()==m_selectedDeckId;});
        if (!exists) setSelectedDeckId({});
    }
    if (!m_automaticDueRefreshPending) scheduleDueRefresh();
}
void AppController::handleOperation(bool ok,const QString &message,const QVariantMap &error)
{
    assert(!m_operationContexts.isEmpty());
    m_completedOperationContext=m_operationContexts.takeFirst();
    const bool automaticDueRefresh=m_completedOperationContext.value("automaticDueRefresh").toBool();
    const bool startupReviewStart=m_completedOperationContext.value("startupReviewStart").toBool();
    const bool startupReviewEnd=m_completedOperationContext.value("startupReviewEnd").toBool();
    assert(m_pendingOperations>0);--m_pendingOperations;setBusy(m_pendingOperations>0||m_pendingCompletions>0);
    if ((startupReviewStart && !ok) || (startupReviewEnd && ok)) {
        m_startupReviewDismissed=true;
        if (m_startupReviewActive) {m_startupReviewActive=false;emit startupReviewActiveChanged();}
        if (!m_startupReviewCard.isEmpty()) {m_startupReviewCard.clear();emit startupReviewCardChanged();}
    }
    if (automaticDueRefresh) m_automaticDueRefreshPending=false;
    if (automaticDueRefresh&&ok) {
        scheduleDueRefresh();
        return;
    }
    if (!message.isEmpty()) {m_statusMessage=message;emit statusMessageChanged();}
    if (!ok) {
        if (m_completedOperationContext.value("restoreOnFailure").toBool()) restoreHistoryContext(m_completedOperationContext);
        setError(error);
        if (automaticDueRefresh) scheduleDueRefresh(true);
    }
    else if (!m_lastError.isEmpty()) {m_lastError.clear();emit lastErrorChanged();}
}
void AppController::scheduleDueRefresh(bool retry)
{
    m_dueRefreshTimer.stop();
    if (retry) {
        m_dueRefreshTimer.start(30000);
        return;
    }
    const QDateTime now=QDateTime::currentDateTimeUtc();
    QDateTime earliest;
    const bool countsMismatch=dueCountsMismatch(now,&earliest);
    if (countsMismatch) {
        m_dueRefreshTimer.start(1);
        return;
    }
    if (earliest.isValid()) {
        const qint64 remaining=now.msecsTo(earliest);
        m_dueRefreshTimer.start(static_cast<int>(std::clamp<qint64>(remaining,1,60000)));
    } else if (!m_cards.isEmpty()) {
        m_dueRefreshTimer.start(60000);
    }
}
bool AppController::dueCountsMismatch(const QDateTime &now,QDateTime *earliestFutureDue) const
{
    assert(earliestFutureDue);
    bool mismatch=false;
    for (const QVariant &cardValue : m_cards) {
        const QVariantMap card=cardValue.toMap();
        if (card.value("syncConflict").toBool()||!card.value("loadError").toMap().isEmpty()) continue;
        int actualDueCount=0;
        for (const QVariant &variantValue : card.value("variants").toList()) {
            const QString text=variantValue.toMap().value("due").toString();
            QDateTime due=QDateTime::fromString(text,Qt::ISODateWithMs);
            if (!due.isValid()) due=QDateTime::fromString(text,Qt::ISODate);
            if (!due.isValid()) continue;
            if (due<=now) ++actualDueCount;
            else if (!earliestFutureDue->isValid()||due<*earliestFutureDue) *earliestFutureDue=due;
        }
        if (actualDueCount!=card.value("dueCount").toInt()) mismatch=true;
    }
    return mismatch;
}
void AppController::checkDueRefresh()
{
    if (m_busy||m_automaticDueRefreshPending) {
        m_dueRefreshTimer.start(500);
        return;
    }
    const QDateTime now=QDateTime::currentDateTimeUtc();
    QDateTime earliest;
    if (dueCountsMismatch(now,&earliest)) {
        refreshDueCounts();
        return;
    }
    if (earliest.isValid()) {
        const qint64 remaining=now.msecsTo(earliest);
        m_dueRefreshTimer.start(static_cast<int>(std::clamp<qint64>(remaining,1,60000)));
    } else if (!m_cards.isEmpty()) {
        m_dueRefreshTimer.start(60000);
    }
}
void AppController::refreshDueCounts()
{
    if (m_busy||m_automaticDueRefreshPending) {
        m_dueRefreshTimer.start(500);
        return;
    }
    QVariantMap context=historyContext();
    context.insert("automaticDueRefresh",true);
    m_automaticDueRefreshPending=true;
    if (!invoke([](DatabaseWorker *worker){worker->snapshot();},context)) {
        assert(!m_automaticDueRefreshPending);
        return;
    }
}
QVariantMap AppController::historyContext() const
{
    QStringList left=m_leftReviewedVariants.values();
    std::sort(left.begin(),left.end());
    const double seconds=m_elapsed.isValid()?std::min(86400.0,m_accumulatedSeconds+m_elapsed.nsecsElapsed()/1.0e9):m_responseSeconds;
    return {{"selectedDeck",m_selectedDeckId},{"variant",m_currentCard.value("variantId")},
            {"revealed",m_answerRevealed},{"paused",m_paused},{"seconds",seconds},
            {"spokenAnswer",m_spokenAnswer},{"leftReviewed",left},{"navigation",m_navigationContext}};
}
void AppController::restoreHistoryContext(const QVariantMap &context)
{
    if (context.isEmpty()) return;
    const QString deck=context.value("selectedDeck").toString();
    if (deck.isEmpty()||std::any_of(m_decks.cbegin(),m_decks.cend(),[&deck](const QVariant &value){return value.toMap().value("id").toString()==deck;}))
        setSelectedDeckId(deck);
    clearPendingGradeCorrection();
    emit historyNavigationRequested(context.value("navigation").toMap());
    if (context.value("variant").toString()!=m_currentCard.value("variantId").toString()) return;
    m_elapsed.invalidate();m_elapsedTick.stop();
    m_answerRevealed=m_reviewing&&context.value("revealed").toBool();
    m_paused=m_reviewing&&context.value("paused").toBool();
    m_spokenAnswer=context.value("spokenAnswer").toString();
    m_leftReviewedVariants.clear();
    for (const QString &id:context.value("leftReviewed").toStringList()) m_leftReviewedVariants.insert(id);
    m_accumulatedSeconds=std::clamp(context.value("seconds").toDouble(),0.0,86400.0);
    m_responseSeconds=m_accumulatedSeconds;
    if (m_reviewing&&!m_paused&&!m_answerRevealed&&!m_reviewingCompletedCard) {m_elapsed.start();m_elapsedTick.start();}
    emit answerRevealedChanged();emit pausedChanged();emit spokenAnswerChanged();emit responseSecondsChanged();
}
bool AppController::applyHistory(const QString &id,bool redo)
{
    if (m_busy) return false;
    clearPendingGradeCorrection();freezeElapsed();
    return invoke([=](DatabaseWorker *worker){worker->applyHistory(id,redo);});
}
void AppController::forgetHistory(const QStringList &ids)
{
    QMetaObject::invokeMethod(m_worker,[worker=m_worker,ids]{worker->forgetHistory(ids);},Qt::QueuedConnection);
}
void AppController::reportHistoryError(const QString &code,const QString &message)
{ setError({{"code",code},{"message",message},{"detail",QString{}}}); }
void AppController::handleQueue(const QVariantList &cards,int total,bool resetCurrent,const QVariantMap &selectedCard,
                                bool inspecting,const QString &cursorVariantId)
{
    const bool moved=m_currentCard.value("variantId")!=selectedCard.value("variantId");
    const bool contentChanged=m_currentCard.value("front")!=selectedCard.value("front")||m_currentCard.value("back")!=selectedCard.value("back");
    const bool changed=resetCurrent||moved||contentChanged;
    if (moved) {
        const QString previous=m_currentCard.value("variantId").toString();
        const bool graded=m_currentCard.value("sessionGrade",-1).toInt()>=0||std::any_of(cards.cbegin(),cards.cend(),[&](const QVariant &value){
            const QVariantMap card=value.toMap();return card.value("variantId").toString()==previous&&card.value("sessionGrade",-1).toInt()>=0;
        });
        if (graded) m_leftReviewedVariants.insert(previous);
    }
    if (changed||m_currentCard.value("sessionReviewId")!=selectedCard.value("sessionReviewId")
        ||m_currentCard.value("sessionGrade")!=selectedCard.value("sessionGrade")||m_currentCard.value("sessionRecall")!=selectedCard.value("sessionRecall")) clearPendingGradeCorrection();
    const bool wasCompleted=m_reviewingCompletedCard;
    m_reviewCards=cards;m_pendingCards.clear();
    for (const QVariant &value : cards) if (value.toMap().value("sessionGrade",-1).toInt()<0) m_pendingCards.append(value);
    m_queueCount=m_pendingCards.size();m_sessionTotal=total;m_currentCard=selectedCard;
    int removedReviewed=0;
    if (!cards.isEmpty()||total==0) {
        QSet<QString> activeVariants;
        for (const QVariant &value:cards) activeVariants.insert(value.toMap().value("variantId").toString());
        for (const QString &variantId:m_leftReviewedVariants) if (!activeVariants.contains(variantId)) ++removedReviewed;
        m_reviewedCount=cards.size()-m_pendingCards.size()+removedReviewed;
    }
    m_reviewingCompletedCard=inspecting;if (!inspecting) m_reviewCursorVariantId=cursorVariantId;
    m_sessionTotal=total+removedReviewed;
    const bool reviewing=!cards.isEmpty();
    if (reviewing!=m_reviewing) {m_reviewing=reviewing;emit reviewingChanged();}
    if (changed) {
        m_answerRevealed=inspecting;m_spokenAnswer.clear();
        if (!m_reviewing&&m_paused) {m_paused=false;emit pausedChanged();}
        resetElapsed();
        emit answerRevealedChanged();emit spokenAnswerChanged();
    }
    if (inspecting) {
        m_elapsed.invalidate();m_elapsedTick.stop();
        m_accumulatedSeconds=selectedCard.value("responseSeconds",0.0).toDouble();m_responseSeconds=m_accumulatedSeconds;
        emit responseSecondsChanged();
        if (!m_answerRevealed) {m_answerRevealed=true;emit answerRevealedChanged();}
    } else if (wasCompleted&&!changed) resetElapsed();
    emit currentCardChanged();emit reviewStateChanged();
}
