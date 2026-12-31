#pragma once

#include "schedulelimits.h"

#include <QDateTime>
#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QString>
#include <QVariantMap>
#include <QVariantList>
#include <expected>

namespace betterflash::model {

inline constexpr int maxTextLength = 1024 * 1024;
inline constexpr int maxCollectionRecords = 100000;
inline constexpr int maxAtomicReplacementCards = 20;
static_assert(maxAtomicReplacementCards >= 2);
inline constexpr qsizetype maxSyncEventBytes = 3 * 1024 * 1024;
inline constexpr qsizetype maxSyncBatchBytes = 3584 * 1024;
static_assert(maxSyncBatchBytes > maxSyncEventBytes);

struct MarkedAnswer {
    QString markdown;
    int count = 0;
};
[[nodiscard]] struct MarkedAnswer parseAnswerParts(const QString &source, const QString &delimiter = {});

[[nodiscard]] int answerPoints(const QString &back);

struct ClozePart {
    int start = 0;
    int length = 0;
    int group = 1;
    QString answer;
    QString hint;
    int answerStart = 0;
    int answerLength = 0;
};
struct Deck {
    QString id;
    QString name;
    QString description;
    QString createdAt;
    QString parentId = {};
    QStringList tagVocabulary{};
    QString tagVocabularyError{};
    // Marks this deck, its subdecks, and all of their cards as off limits to remote services.
    bool localOnly = false;
};
struct Card {
    QString id;
    QString deckId;
    QString kind;
    QString front;
    QString back;
    QString tags;
    int pointCount = 1;
    // Content-addressed narration assets keyed by "<variantKey>/<front|back>".
    QVariantMap narrations{};
    // Accepted text-and-audio baselines keyed by the same narration side.
    QVariantMap narrationFingerprints{};
    QString createdAt{};
    QString modifiedAt{};
    QString dateMetadataError{};
    // Marks this card as off limits to remote services, whichever deck holds it.
    bool localOnly = false;
};
struct Variant {
    QString id;
    QString cardId;
    QString key;
    QString due;
    int reviewCount = 0;
    double stability = scheduler::minimumStabilityDays;
    double difficulty = 0.5;
    bool graduated = false;
};
struct Review {
    QString id;
    QString cardId;
    QString variantId;
    QString deckName;
    int grade = 0;
    double recallFraction = 0.0;
    double responseSeconds = 0.0;
    QString reviewedAt;
    QString due;
    QString sessionId{};
    QString sessionDeckName{};
    QString sessionStartedAt{};
};
struct DeletedRecord {
    QString type;
    QString id;
};
struct MediaAttachment {
    QString name;
    QByteArray bytes;
};
struct Collection {
    QList<struct Deck> decks;
    QList<struct Card> cards;
    QList<struct Variant> variants;
    QList<struct Review> reviews;
    QList<struct DeletedRecord> deleted;
    QList<struct MediaAttachment> media;
    QList<QVariantMap> checkpoints;
};

QString uuid();
bool validUuid(const QString &value);
QString nowUtc();
std::expected<QString, QString> utcInstant(const QString &value);
std::expected<QList<struct ClozePart>, QString> parseCloze(const QString &source);
std::expected<QStringList, QString> variantKeys(const struct Card &card);
QString variantId(const QString &cardId, const QString &key);
QString question(const struct Card &card, const QString &key);
QString answer(const struct Card &card, const QString &key);
QString narrationFingerprint(const struct Card &card, const QString &variantKey, const QString &side);
bool narrationIsStale(const struct Card &card, const QString &variantKey, const QString &side);
double readingBudget(const QString &question);
QString gradeLabel(int grade);
QVariantMap toMap(const struct Deck &record);
QVariantMap toMap(const struct Card &record);
// Compares study content. The local-only mark is a permission, so it neither
// changes the edit date nor makes an imported copy a different card.
bool sameDeckContent(const struct Deck &left, const struct Deck &right);
bool sameCardContent(const struct Card &left, const struct Card &right);
// Identifiers of decks marked local-only directly or through an ancestor. A deck
// whose ancestry is missing or cyclic counts as marked when any deck is marked.
QSet<QString> effectiveLocalOnlyDecks(const QList<struct Deck> &decks);
void setCardEditDates(struct Card &record, const struct Card *previous, const QString &when);
QVariantMap toMap(const struct Variant &record);
QVariantMap toMap(const struct Review &record);
std::expected<QStringList, QString> tagVocabularyFromVariant(const QVariant &value);
std::expected<struct Deck, QString> deckFromMap(const QVariantMap &value);
std::expected<struct Card, QString> cardFromMap(const QVariantMap &value);
std::expected<QVariantMap, QString> normalizeAtomicProposal(const QVariantMap &proposal);
std::expected<QList<struct Card>,QString> atomicCardsFromProposals(const struct Card &source,const QVariantList &proposals);
std::expected<struct Variant, QString> variantFromMap(const QVariantMap &value);
std::expected<struct Review, QString> reviewFromMap(const QVariantMap &value);
std::expected<QVariantMap, QString> checkpointFromMap(const QVariantMap &value);
std::expected<struct Collection, QString> collectionFromJson(const QJsonObject &value);

}
