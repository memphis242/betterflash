#include "contentscope.h"
#include "appcontroller.h"

#include <algorithm>

ContentScope ContentScope::withoutCollection() { return {}; }

ContentScope ContentScope::unattributed()
{
    ContentScope scope;
    scope.m_unattributed = true;
    return scope;
}

ContentScope ContentScope::of(const QStringList &cardIds, const QStringList &deckIds)
{
    ContentScope scope;
    scope.m_cardIds = QSet<QString>(cardIds.cbegin(), cardIds.cend());
    scope.m_deckIds = QSet<QString>(deckIds.cbegin(), deckIds.cend());
    // An empty identifier means the caller lost track of the content's origin.
    const bool lostCard = scope.m_cardIds.remove(QString());
    const bool lostDeck = scope.m_deckIds.remove(QString());
    scope.m_unattributed = lostCard || lostDeck || (scope.m_cardIds.isEmpty() && scope.m_deckIds.isEmpty());
    return scope;
}

ContentScope ContentScope::withLocalOnly(const bool localOnly) const
{
    ContentScope scope = *this;
    scope.m_localOnly = m_localOnly || localOnly;
    return scope;
}

ContentScope ContentScope::united(const ContentScope &other) const
{
    ContentScope scope = *this;
    scope.m_cardIds.unite(other.m_cardIds);
    scope.m_deckIds.unite(other.m_deckIds);
    scope.m_unattributed = m_unattributed || other.m_unattributed;
    scope.m_localOnly = m_localOnly || other.m_localOnly;
    return scope;
}

LocalOnlyIndex::LocalOnlyIndex(const AppController *const app)
{
    if (app) *this = app->localOnlyIndex();
}

LocalOnlyIndex::LocalOnlyIndex(const QVariantList &decks, const QVariantList &cards) : m_collectionAvailable(true)
{
    const auto collect = [](const QVariantList &records, QSet<QString> &known, QSet<QString> &marked) {
        for (const QVariant &value : records) {
            const QVariantMap record = value.toMap();
            const QString id = record.value(QStringLiteral("id")).toString();
            known.insert(id);
            // A record without a computed mark is treated as marked.
            if (record.value(QStringLiteral("localOnlyEffective"), true).toBool()) marked.insert(id);
        }
    };
    collect(decks, m_decks, m_markedDecks);
    collect(cards, m_cards, m_markedCards);
}

bool LocalOnlyIndex::restrictsCard(const QString &id) const
{
    return m_markedCards.contains(id) || (!m_cards.contains(id) && anyMarked());
}

bool LocalOnlyIndex::restrictsDeck(const QString &id) const
{
    return m_markedDecks.contains(id) || (!m_decks.contains(id) && anyMarked());
}

bool LocalOnlyIndex::restricts(const ContentScope &scope) const
{
    if (scope.isLocalOnly() || (scope.isUnattributed() && anyMarked())) return true;
    return std::any_of(scope.cardIds().cbegin(), scope.cardIds().cend(), [this](const QString &id) { return restrictsCard(id); })
        || std::any_of(scope.deckIds().cbegin(), scope.deckIds().cend(), [this](const QString &id) { return restrictsDeck(id); });
}

namespace betterflash::localonly {
QString errorCode() { return QString::fromLatin1(ErrorCode); }
QString modelMessage()
{
    return QStringLiteral("This content is marked local only, so it was not sent to the remote language model.");
}
QString modelAction()
{
    return QStringLiteral("Select the local provider in Settings > Language model and try again, or remove the local only mark from the card or its deck.");
}
QString skippedMessage(const qsizetype count)
{
    Q_ASSERT(count >= 0);
    if (count == 0) return {};
    return count == 1 ? QStringLiteral("1 local only card was skipped and not sent to the remote model.")
                      : QStringLiteral("%1 local only cards were skipped and not sent to the remote model.").arg(count);
}
}
