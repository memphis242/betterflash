#pragma once

#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantMap>

class AppController;

// Names the saved cards and decks whose content a service request carries.
// Every request that can leave this device states its scope, so content marked
// local only is recognized no matter which feature sends it.
class ContentScope final {
public:
    // Settings tests, fixed phrases, and other requests without study content.
    [[nodiscard]] static ContentScope withoutCollection();
    // Text whose originating card or deck is not known.
    [[nodiscard]] static ContentScope unattributed();
    [[nodiscard]] static ContentScope of(const QStringList &cardIds, const QStringList &deckIds = {});

    // Records content that is already known to be local only, such as an unsaved
    // draft derived from a marked card.
    [[nodiscard]] ContentScope withLocalOnly(bool localOnly) const;
    [[nodiscard]] ContentScope united(const ContentScope &other) const;

    [[nodiscard]] const QSet<QString> &cardIds() const { return m_cardIds; }
    [[nodiscard]] const QSet<QString> &deckIds() const { return m_deckIds; }
    [[nodiscard]] bool isUnattributed() const { return m_unattributed; }
    [[nodiscard]] bool isLocalOnly() const { return m_localOnly; }

private:
    ContentScope() = default;
    QSet<QString> m_cardIds{};
    QSet<QString> m_deckIds{};
    bool m_unattributed = false;
    bool m_localOnly = false;
};

// The local only marks in the current collection snapshot, including marks
// inherited from a parent deck.
class LocalOnlyIndex final {
public:
    // Until a collection is loaded nothing can be confirmed, so attributed content is restricted.
    LocalOnlyIndex() = default;
    LocalOnlyIndex(const QVariantList &decks, const QVariantList &cards);
    // The index the application keeps for its current snapshot; copies share its data.
    explicit LocalOnlyIndex(const AppController *app);

    [[nodiscard]] bool anyMarked() const { return !m_collectionAvailable || !m_markedCards.isEmpty() || !m_markedDecks.isEmpty(); }
    [[nodiscard]] bool knowsCard(const QString &id) const { return m_cards.contains(id); }
    [[nodiscard]] bool knowsDeck(const QString &id) const { return m_decks.contains(id); }
    // A record missing from the snapshot could have been marked, so it is
    // restricted whenever the collection has any mark.
    [[nodiscard]] bool restrictsCard(const QString &id) const;
    [[nodiscard]] bool restrictsDeck(const QString &id) const;
    [[nodiscard]] bool restricts(const ContentScope &scope) const;

private:
    QSet<QString> m_cards{};
    QSet<QString> m_decks{};
    QSet<QString> m_markedCards{};
    QSet<QString> m_markedDecks{};
    bool m_collectionAvailable = false;
};

namespace betterflash::localonly {
inline constexpr auto ErrorCode = "LOCAL_ONLY_CONTENT";
[[nodiscard]] QString errorCode();
// What was refused, why, and how to continue, for a remote language model.
[[nodiscard]] QString modelMessage();
[[nodiscard]] QString modelAction();
[[nodiscard]] QString skippedMessage(qsizetype count);
}
