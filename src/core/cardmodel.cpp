#include "cardmodel.h"
#include "mediabackup.h"
#include "deckcheckpoints.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <limits>

namespace betterflash::model {
namespace {
bool text(const QVariantMap &map, const QString &key, int maximum, bool required = false)
{
    const QVariant value = map.value(key);
    return value.metaType().id() == QMetaType::QString && value.toString().size() <= maximum
        && (!required || !value.toString().trimmed().isEmpty())
        && !value.toString().contains(QChar::Null);
}
bool number(const QVariantMap &map, const QString &key, double low, double high, bool integral = false)
{
    const QVariant value = map.value(key);
    switch (value.metaType().id()) {
    case QMetaType::Double: case QMetaType::Float: case QMetaType::Int:
    case QMetaType::UInt: case QMetaType::LongLong: case QMetaType::ULongLong: break;
    default: return false;
    }
    const double n = value.toDouble();
    return std::isfinite(n) && n >= low && n <= high && (!integral || std::floor(n) == n);
}
QString decodeBracketEscapes(const QString &text)
{
    QString result;
    result.reserve(text.size());
    for (qsizetype index = 0; index < text.size(); ++index) {
        const QChar current = text.at(index);
        if (current != QLatin1Char('\\') || index + 1 >= text.size()) {
            result.append(current);
            continue;
        }
        const QChar next = text.at(index + 1);
        if (next == QLatin1Char('\\') || next == QLatin1Char('[') || next == QLatin1Char(']')
            || next == QLatin1Char('|')) {
            result.append(next);
            ++index;
            continue;
        }
        result.append(current);
    }
    return result;
}
bool escapedCharacter(const QString &source, qsizetype index)
{
    qsizetype slashes = 0;
    for (qsizetype cursor = index - 1; cursor >= 0 && source.at(cursor) == QLatin1Char('\\'); --cursor)
        ++slashes;
    return slashes % 2 != 0;
}
bool numberedOpeningAt(const QString &source, qsizetype index)
{
    return index >= 0 && index < source.size() && source.at(index) == QLatin1Char('[')
        && source.mid(index + 1, 5) == QStringLiteral("cloze");
}
QString clozeText(const struct Card &card, const QString &key, bool hide)
{
    const auto parsed = parseCloze(card.front);
    assert(parsed.has_value());
    bool ok = false;
    const int group = key.mid(1).toInt(&ok);
    assert(ok);
    QString result;
    int offset = 0;
    for (const struct ClozePart &part : *parsed) {
        result += card.front.mid(offset, part.start - offset);
        result += hide && part.group == group
            ? QStringLiteral("[%1]").arg(part.hint.isEmpty() ? QStringLiteral("...") : part.hint)
            : part.answer;
        offset = part.start + part.length;
    }
    result += card.front.mid(offset);
    return result;
}
}

QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
bool validUuid(const QString &value)
{
    const QUuid parsed(value);
    return !parsed.isNull() && value == parsed.toString(QUuid::WithoutBraces);
}
QString nowUtc() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }
std::expected<QString, QString> utcInstant(const QString &value)
{
    static const QRegularExpression offset(QStringLiteral("[+-]\\d{2}:\\d{2}$"));
    if (value.size() > 40 || !(value.endsWith(QLatin1Char('Z')) || offset.match(value).hasMatch()))
        return std::unexpected(QStringLiteral("Timestamp must include a UTC offset."));
    const QDateTime date = QDateTime::fromString(value, Qt::ISODateWithMs);
    if (!date.isValid()) return std::unexpected(QStringLiteral("Timestamp date is invalid."));
    const QDateTime utc = date.toUTC();
    if (!utc.isValid() || utc.date().year() < 1 || utc.date().year() > 9999)
        return std::unexpected(QStringLiteral("Timestamp UTC instant must be within years 0001 through 9999."));
    return utc.toString(Qt::ISODateWithMs);
}

int answerPoints(const QString &back)
{
    return std::max(1, parseAnswerParts(back).count);
}

struct MarkedAnswer parseAnswerParts(const QString &source, const QString &partDelimiter)
{
    struct MarkedAnswer result{source, 0};
    if (!source.contains(QStringLiteral("[part:"))) return result;

    static const QRegularExpression fence(QStringLiteral(R"(^ {0,3}(`{3,}|~{3,})(.*)$)"));
    static const QRegularExpression token(QStringLiteral(R"((`+).*?\1|\[part:([^\[\]\n]+)\](?!\())"));
    Q_ASSERT(fence.isValid() && token.isValid());
    QString delimiter;
    qsizetype copied = 0;
    result.markdown.clear();
    for (qsizetype start = 0; start < source.size();) {
        const qsizetype newline = source.indexOf(u'\n', start);
        const QStringView line = QStringView(source).mid(start, newline < 0 ? -1 : newline - start);
        const qsizetype offset = start;
        start += line.size() + 1;
        const auto boundary = fence.matchView(line);
        if (boundary.hasMatch()) {
            if (delimiter.isEmpty()) delimiter = boundary.captured(1);
            else if (boundary.capturedView(1).startsWith(delimiter) && boundary.capturedView(2).trimmed().isEmpty())
                delimiter.clear();
            continue;
        }
        if (!delimiter.isEmpty()) continue;
        auto matches = token.globalMatchView(line);
        while (matches.hasNext()) {
            const auto match = matches.next();
            const qsizetype open = offset + match.capturedStart();
            if (match.capturedView(2).trimmed().isEmpty() || escapedCharacter(source, open)
                || escapedCharacter(source, offset + match.capturedEnd() - 1)) continue;
            result.markdown += QStringView(source).mid(copied, open - copied);
            result.markdown += partDelimiter;
            result.markdown += match.capturedView(2);
            result.markdown += partDelimiter;
            copied = offset + match.capturedEnd();
            ++result.count;
        }
    }
    result.markdown += QStringView(source).mid(copied);
    return result;
}

std::expected<QList<struct ClozePart>, QString> parseCloze(const QString &source)
{
    QList<struct ClozePart> parts;
    qsizetype offset = 0;
    while (offset < source.size()) {
        qsizetype open = offset;
        while (open < source.size() && !numberedOpeningAt(source, open)) ++open;
        if (open >= source.size()) break;
        if (escapedCharacter(source, open)) {
            offset = open + 1;
            continue;
        }
        qsizetype digitsStart = open + 6;
        qsizetype digitsEnd = digitsStart;
        while (digitsEnd < source.size() && source.at(digitsEnd) >= QLatin1Char('0')
               && source.at(digitsEnd) <= QLatin1Char('9'))
            ++digitsEnd;
        const qsizetype digitCount = digitsEnd - digitsStart;
        if (digitCount < 1 || digitCount > 3 || source.at(digitsStart) == QLatin1Char('0')
            || digitsEnd >= source.size() || source.at(digitsEnd) != QLatin1Char(':'))
            return std::unexpected(QStringLiteral("Use [cloze1:answer] or [cloze1:answer|hint], with groups 1 through 999."));
        const int group = source.mid(digitsStart, digitCount).toInt();
        const qsizetype answerStart = digitsEnd + 1;
        qsizetype close = -1;
        qsizetype separator = -1;
        for (qsizetype index = answerStart; index < source.size(); ++index) {
            if (source.at(index) == QLatin1Char(']') && !escapedCharacter(source, index)) {
                close = index;
                break;
            }
            if (source.at(index) == QLatin1Char('[') && !escapedCharacter(source, index))
                return std::unexpected(QStringLiteral("Escape literal opening brackets in a cloze answer as \\[."));
            if (source.at(index) == QLatin1Char('|') && !escapedCharacter(source, index) && separator < 0)
                separator = index;
        }
        if (close < 0)
            return std::unexpected(QStringLiteral("Numbered cloze marker has no unescaped closing bracket. Escape a literal ] as \\]."));
        if (separator >= close) separator = -1;
        const qsizetype answerEnd = separator < 0 ? close : separator;
        const qsizetype hintStart = separator < 0 ? -1 : separator + 1;
        const QString rawAnswer = source.mid(answerStart, answerEnd - answerStart);
        const QString rawHint = hintStart < 0 ? QString{} : source.mid(hintStart, close - hintStart);
        if (rawAnswer.trimmed().isEmpty() || (hintStart >= 0 && rawHint.trimmed().isEmpty()))
            return std::unexpected(QStringLiteral("A cloze answer and an optional hint cannot be empty."));
        const QString answer = decodeBracketEscapes(rawAnswer);
        const QString hint = hintStart < 0 ? QString{} : decodeBracketEscapes(rawHint);
        parts.append(ClozePart{static_cast<int>(open), static_cast<int>(close + 1 - open), group, answer, hint,
                               static_cast<int>(answerStart), static_cast<int>(answerEnd - answerStart)});
        offset = close + 1;
    }
    if (parts.isEmpty()) return std::unexpected(QStringLiteral("A cloze card needs at least one [cloze1:answer] marker."));
    return parts;
}
std::expected<QStringList, QString> variantKeys(const struct Card &card)
{
    if (card.kind == QStringLiteral("basic")) return QStringList{QStringLiteral("forward")};
    if (card.kind == QStringLiteral("reverse")) return QStringList{QStringLiteral("forward"), QStringLiteral("reverse")};
    if (card.kind != QStringLiteral("cloze")) return std::unexpected(QStringLiteral("Unsupported card kind."));
    const auto parts = parseCloze(card.front);
    if (!parts) return std::unexpected(parts.error());
    QSet<int> groups;
    for (const struct ClozePart &part : *parts) groups.insert(part.group);
    QList<int> ordered = groups.values();
    std::sort(ordered.begin(), ordered.end());
    QStringList keys;
    for (const int group : ordered) keys.append(QStringLiteral("c%1").arg(group));
    return keys;
}
QString variantId(const QString &cardId, const QString &key)
{
    assert(validUuid(cardId));
    return QUuid::createUuidV5(QUuid(cardId), key.toUtf8()).toString(QUuid::WithoutBraces);
}
QString question(const struct Card &card, const QString &key)
{
    if (card.kind == QStringLiteral("cloze")) return clozeText(card, key, true);
    return key == QStringLiteral("reverse")
        ? QStringLiteral("Ask the question that this answers based on deck context: \n\n") + card.back
        : card.front;
}
QString answer(const struct Card &card, const QString &key)
{
    if (card.kind != QStringLiteral("cloze")) return key == QStringLiteral("reverse") ? card.front : card.back;
    return clozeText(card, key, false) + (card.back.trimmed().isEmpty() ? QString() : QStringLiteral("\n\n") + card.back);
}
QString narrationFingerprint(const struct Card &card, const QString &variantKey, const QString &side)
{
    if (side != QStringLiteral("front") && side != QStringLiteral("back")) return {};
    const auto keys = variantKeys(card);
    if (!keys || !keys->contains(variantKey)) return {};
    const QString key = variantKey + QLatin1Char('/') + side;
    const QVariant asset = card.narrations.value(key);
    if (asset.metaType().id() != QMetaType::QString || !validNarrationMediaName(asset.toString())) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const QString markdown = side == QStringLiteral("front") ? question(card,variantKey) : answer(card,variantKey);
    for (const QString &part : {QStringLiteral("betterflash-card-narration-v1"),variantKey,side,asset.toString(),markdown}) {
        const QByteArray bytes = part.toUtf8();
        hash.addData(QByteArray::number(bytes.size()) + ':');
        hash.addData(bytes);
    }
    return QString::fromLatin1(hash.result().toHex());
}
bool narrationIsStale(const struct Card &card, const QString &variantKey, const QString &side)
{
    const QString key = variantKey + QLatin1Char('/') + side;
    if (!card.narrations.contains(key)) return false;
    const QString expected = narrationFingerprint(card,variantKey,side);
    return expected.isEmpty() || card.narrationFingerprints.value(key).toString() != expected;
}
double readingBudget(const QString &question)
{
    const int words = question.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts).size();
    const int mathCharacters = question.count(QLatin1Char('$'));
    const int codeLines = question.contains(QStringLiteral("```")) ? question.count(QLatin1Char('\n')) : 0;
    return std::clamp(4.0 + words / 3.0 + mathCharacters * 1.5 + codeLines * 0.75, 4.0, 180.0);
}
QString gradeLabel(int grade)
{
    assert(grade >= 0 && grade <= 4);
    return QStringList{QStringLiteral("Missed"), QStringLiteral("Partial"), QStringLiteral("Hard"), QStringLiteral("Good"), QStringLiteral("Easy")}.at(grade);
}
QVariantMap toMap(const struct Deck &r)
{ return {{"id",r.id},{"name",r.name},{"description",r.description},{"createdAt",r.createdAt},{"parentId",r.parentId},{"tagVocabulary",QJsonArray::fromStringList(r.tagVocabulary).toVariantList()},{"localOnly",r.localOnly}}; }
QVariantMap toMap(const struct Card &r)
{ return {{"id",r.id},{"deckId",r.deckId},{"kind",r.kind},{"front",r.front},{"back",r.back},{"tags",r.tags},{"pointCount",r.pointCount},{"narrations",r.narrations},{"narrationFingerprints",r.narrationFingerprints},{"createdAt",r.createdAt.isNull()?QStringLiteral(""):r.createdAt},{"modifiedAt",r.modifiedAt.isNull()?QStringLiteral(""):r.modifiedAt},{"localOnly",r.localOnly}}; }
bool sameDeckContent(const struct Deck &left, const struct Deck &right)
{
    return left.id==right.id && left.name==right.name && left.description==right.description
        && left.createdAt==right.createdAt && left.parentId==right.parentId
        && left.tagVocabulary==right.tagVocabulary;
}
QSet<QString> effectiveLocalOnlyDecks(const QList<struct Deck> &decks)
{
    QHash<QString,const struct Deck *> records;
    bool anyMarked=false;
    for (const struct Deck &deck : decks) { records.insert(deck.id,&deck); anyMarked|=deck.localOnly; }
    QSet<QString> result;
    if (!anyMarked) return result;
    QSet<QString> open;
    for (const struct Deck &deck : decks) {
        QStringList path;
        QSet<QString> seen;
        QString current=deck.id;
        bool marked=false;
        while (!current.isEmpty() && !open.contains(current)) {
            const struct Deck *const record=records.value(current);
            if (!record || seen.contains(current) || record->localOnly || result.contains(current)) { marked=true; break; }
            seen.insert(current); path.append(current); current=record->parentId;
        }
        if (marked) result.insert(deck.id);
        // Only an unmarked chain proves the same outcome for every deck on it.
        else for (const QString &id : path) open.insert(id);
    }
    return result;
}
bool sameCardContent(const struct Card &left, const struct Card &right)
{
    return left.id==right.id && left.deckId==right.deckId && left.kind==right.kind
        && left.front==right.front && left.back==right.back && left.tags==right.tags
        && left.pointCount==right.pointCount && left.narrations==right.narrations
        && left.narrationFingerprints==right.narrationFingerprints;
}
void setCardEditDates(struct Card &record, const struct Card *previous, const QString &when)
{
    assert(utcInstant(when));
    if (!previous) { record.createdAt=when; record.modifiedAt=when; return; }
    record.createdAt=previous->createdAt;
    record.modifiedAt=previous->modifiedAt;
    if (!sameCardContent(record,*previous)) {
        record.modifiedAt=std::max(when,previous->modifiedAt);
        if (!record.createdAt.isEmpty()) record.modifiedAt=std::max(record.modifiedAt,record.createdAt);
    }
    record.dateMetadataError=previous->dateMetadataError;
}
QVariantMap toMap(const struct Variant &r)
{ return {{"id",r.id},{"cardId",r.cardId},{"key",r.key},{"due",r.due},{"reviewCount",r.reviewCount},{"stability",r.stability},{"difficulty",r.difficulty},{"graduated",r.graduated}}; }
QVariantMap toMap(const struct Review &r)
{ QVariantMap result{{"id",r.id},{"cardId",r.cardId},{"variantId",r.variantId},{"deckName",r.deckName},{"grade",r.grade},{"recallFraction",r.recallFraction},{"responseSeconds",r.responseSeconds},{"reviewedAt",r.reviewedAt},{"due",r.due}}; if (!r.sessionId.isEmpty()) { result.insert("sessionId",r.sessionId);result.insert("sessionDeckName",r.sessionDeckName);result.insert("sessionStartedAt",r.sessionStartedAt); } return result; }

std::expected<QStringList, QString> tagVocabularyFromVariant(const QVariant &value)
{
    if (value.metaType().id() != QMetaType::QVariantList && value.metaType().id() != QMetaType::QStringList)
        return std::unexpected(QStringLiteral("The deck tag list must be an array of strings."));
    const QVariantList values = value.toList();
    if (values.size() > 100) return std::unexpected(QStringLiteral("A deck can have at most 100 tags."));
    QStringList tags;
    QSet<QString> seen;
    for (const QVariant &entry : values) {
        if (entry.metaType().id() != QMetaType::QString)
            return std::unexpected(QStringLiteral("Every deck tag must be text."));
        const QString rawTag = entry.toString();
        const QString tag = rawTag.trimmed();
        if (tag.isEmpty() || tag.size() > 80 || tag.contains(QLatin1Char(',')))
            return std::unexpected(QStringLiteral("Tags must have 1 to 80 characters and cannot contain commas."));
        for (const QChar character : rawTag) {
            if (character.category() == QChar::Other_Control || character.category() == QChar::Separator_Line || character.category() == QChar::Separator_Paragraph)
                return std::unexpected(QStringLiteral("Tags cannot contain line breaks or control characters."));
        }
        const QString key = tag.toCaseFolded();
        if (key == QStringLiteral("check-correctness") || key == QStringLiteral("check-completeness"))
            return std::unexpected(QStringLiteral("Check follow-up tags are reserved for check results."));
        if (seen.contains(key)) return std::unexpected(QStringLiteral("Tags cannot be repeated, even with different capitalization."));
        seen.insert(key);
        tags.append(tag);
    }
    return tags;
}
std::expected<struct Deck, QString> deckFromMap(const QVariantMap &m)
{
    if (!validUuid(m.value("id").toString()) || !text(m,"name",256,true) || !text(m,"description",65536)
        || !text(m,"createdAt",40,true)) return std::unexpected(QStringLiteral("Deck fields are invalid or exceed their limits."));
    const QString parentId=m.contains("parentId") ? m.value("parentId").toString() : QString();
    if (m.contains("parentId") && m.value("parentId").metaType().id()!=QMetaType::QString)
        return std::unexpected(QStringLiteral("Deck parentId must be a UUID or an empty string."));
    if (!parentId.isEmpty() && (!validUuid(parentId)||parentId==m.value("id").toString()))
        return std::unexpected(QStringLiteral("Deck parentId must reference another deck."));
    const auto time = utcInstant(m.value("createdAt").toString());
    if (!time) return std::unexpected(time.error());
    const auto vocabulary = m.contains("tagVocabulary") ? tagVocabularyFromVariant(m.value("tagVocabulary"))
                                                          : std::expected<QStringList, QString>{QStringList{}};
    if (!vocabulary) return std::unexpected(vocabulary.error());
    if (m.contains("localOnly") && m.value("localOnly").metaType().id()!=QMetaType::Bool)
        return std::unexpected(QStringLiteral("Deck localOnly must be true or false."));
    return Deck{m.value("id").toString(),m.value("name").toString(),m.value("description").toString(),*time,parentId,*vocabulary,{},m.value("localOnly").toBool()};
}
std::expected<struct Card, QString> cardFromMap(const QVariantMap &m)
{
    if (!validUuid(m.value("id").toString()) || !validUuid(m.value("deckId").toString())
        || !text(m,"kind",16,true) || !text(m,"front",maxTextLength,true) || !text(m,"back",maxTextLength)
        || !text(m,"tags",4096) || !number(m,"pointCount",1,1000,true))
        return std::unexpected(QStringLiteral("Card fields are invalid or exceed their limits."));
    const QVariantMap narrations = m.contains("narrations") ? m.value("narrations").toMap() : QVariantMap{};
    if (m.contains("narrations") && m.value("narrations").metaType().id() != QMetaType::QVariantMap)
        return std::unexpected(QStringLiteral("Card narrations must be an object."));
    const QVariantMap fingerprints = m.contains("narrationFingerprints") ? m.value("narrationFingerprints").toMap() : QVariantMap{};
    if (m.contains("narrationFingerprints") && m.value("narrationFingerprints").metaType().id() != QMetaType::QVariantMap)
        return std::unexpected(QStringLiteral("Card narration fingerprints must be an object."));
    QString createdAt;
    QString modifiedAt;
    for (const QString &field : {QStringLiteral("createdAt"), QStringLiteral("modifiedAt")}) {
        if (!m.contains(field)) continue;
        if (m.value(field).metaType().id() != QMetaType::QString)
            return std::unexpected(QStringLiteral("Card %1 must be a UTC timestamp or an empty string.").arg(field));
        const QString value = m.value(field).toString();
        if (value.isEmpty()) continue;
        const auto parsed = utcInstant(value);
        if (!parsed) return std::unexpected(QStringLiteral("Card %1 is invalid: %2").arg(field, parsed.error()));
        if (field == QStringLiteral("createdAt")) createdAt = *parsed;
        else modifiedAt = *parsed;
    }
    if (!createdAt.isEmpty() && !modifiedAt.isEmpty() && modifiedAt < createdAt)
        return std::unexpected(QStringLiteral("Card last-modified time %1 precedes its creation time %2. Check the source clock and preserve the original record.").arg(modifiedAt,createdAt));
    if (m.contains("localOnly") && m.value("localOnly").metaType().id()!=QMetaType::Bool)
        return std::unexpected(QStringLiteral("Card localOnly must be true or false."));
    const struct Card card{m.value("id").toString(),m.value("deckId").toString(),m.value("kind").toString(),m.value("front").toString(),m.value("back").toString(),m.value("tags").toString(),m.value("pointCount").toInt(),narrations,fingerprints,createdAt,modifiedAt,{},m.value("localOnly").toBool()};
    if (card.kind != QStringLiteral("cloze") && card.back.trimmed().isEmpty())
        return std::unexpected(QStringLiteral("A basic or reverse card needs both sides."));
    const auto keys = variantKeys(card);
    if (!keys) return std::unexpected(keys.error());
    const QSet<QString> allowedKeys(keys->cbegin(),keys->cend());
    for (auto it = card.narrations.cbegin(); it != card.narrations.cend(); ++it) {
        const QStringList parts = it.key().split(QLatin1Char('/'));
        if (parts.size() != 2 || !allowedKeys.contains(parts.at(0))
            || (parts.at(1) != QStringLiteral("front") && parts.at(1) != QStringLiteral("back")))
            return std::unexpected(QStringLiteral("Card narration key is invalid."));
        if (it.value().metaType().id() != QMetaType::QString || !validNarrationMediaName(it.value().toString()))
            return std::unexpected(QStringLiteral("Card narration must reference a content-addressed WAV asset."));
    }
    static const QRegularExpression fingerprintPattern(QStringLiteral("^[0-9a-f]{64}$"));
    for (auto it = card.narrationFingerprints.cbegin(); it != card.narrationFingerprints.cend(); ++it) {
        if (!card.narrations.contains(it.key()) || it.value().metaType().id() != QMetaType::QString
            || !fingerprintPattern.match(it.value().toString()).hasMatch())
            return std::unexpected(QStringLiteral("Card narration fingerprints must reference an attached narration and contain a SHA-256 digest."));
    }
    const auto references=cardMediaReferences(card);
    if (!references) return std::unexpected(references.error());
    return card;
}
std::expected<QVariantMap, QString> normalizeAtomicProposal(const QVariantMap &proposal)
{
    const auto hasMarkers = [](const QString &source) {
        for (qsizetype offset = source.indexOf(QStringLiteral("[cloze")); offset >= 0;
             offset = source.indexOf(QStringLiteral("[cloze"), offset + 1)) {
            if (!escapedCharacter(source, offset)) return true;
        }
        return false;
    };
    if (!text(proposal,"front",10000,true) || !text(proposal,"back",10000))
        return std::unexpected(QStringLiteral("Each proposed side must be Markdown text of at most 10000 characters, with a nonempty front."));
    QString front = proposal.value(QStringLiteral("front")).toString();
    const QString back = proposal.value(QStringLiteral("back")).toString();
    if (hasMarkers(back))
        return std::unexpected(QStringLiteral("Cloze markers belong on the front. Move them to the front or escape literal markers in the back."));
    QVariantMap normalized = proposal;
    if (!hasMarkers(front)) {
        if (back.trimmed().isEmpty())
            return std::unexpected(QStringLiteral("A basic proposed card needs both a front and a back."));
        normalized.insert(QStringLiteral("kind"), QStringLiteral("basic"));
        return normalized;
    }
    const auto parts = parseCloze(front);
    if (!parts) return std::unexpected(parts.error());
    QSet<int> groups;
    for (const struct ClozePart &part : *parts) groups.insert(part.group);
    QList<int> ordered = groups.values();
    std::sort(ordered.begin(), ordered.end());
    for (auto it = parts->crbegin(); it != parts->crend(); ++it) {
        const qsizetype index = ordered.indexOf(it->group);
        assert(index >= 0);
        const int digitsStart = it->start + 6;
        const int digitsLength = it->answerStart - digitsStart - 1;
        assert(digitsLength > 0);
        front.replace(digitsStart, digitsLength, QString::number(index + 1));
    }
    normalized.insert(QStringLiteral("front"), front);
    normalized.insert(QStringLiteral("kind"), QStringLiteral("cloze"));
    return normalized;
}
std::expected<QList<struct Card>,QString> atomicCardsFromProposals(const struct Card &source,const QVariantList &proposals)
{
    if (proposals.size()<2||proposals.size()>maxAtomicReplacementCards)
        return std::unexpected(QStringLiteral("A replacement needs between 2 and %1 focused cards; received %2.")
            .arg(maxAtomicReplacementCards).arg(proposals.size()));
    const auto original=cardFromMap(toMap(source));
    if (!original) return std::unexpected(original.error());
    const QStringList originalMedia=*cardMediaReferences(source);
    QSet<QString> allowedImages;
    for (const QString &name : originalMedia) if (validImageName(name)) allowedImages.insert(name);
    QSet<QString> usedImages,questions;
    QList<struct Card> result;
    for (const QVariant &value:proposals) {
        if (value.metaType().id()!=QMetaType::QVariantMap)
            return std::unexpected(QStringLiteral("Each proposed card must contain a question and answer."));
        QVariantMap fields=value.toMap();
        if (!fields.contains("pointCount")) fields.insert("pointCount",1);
        if (!number(fields,"pointCount",1,1000,true))
            return std::unexpected(QStringLiteral("Each proposed card needs a whole answer-point count from 1 through 1000."));
        const auto normalized = normalizeAtomicProposal(fields);
        if (!normalized) return std::unexpected(normalized.error());
        const struct Card proposed{uuid(),source.deckId,normalized->value("kind").toString(),normalized->value("front").toString(),
            normalized->value("back").toString(),source.tags,answerPoints(normalized->value("back").toString()),{},{},{},{},{},source.localOnly};
        const auto valid=cardFromMap(toMap(proposed));
        if (!valid) return std::unexpected(valid.error());
        const QString question=proposed.front.simplified().toCaseFolded();
        if (questions.contains(question))
            return std::unexpected(QStringLiteral("Give every proposed card a distinct question."));
        questions.insert(question);
        const auto references = cardMediaReferences(proposed);
        if (!references) return std::unexpected(references.error());
        for (const QString &name : *references) {
            if (!validImageName(name)) continue;
            if (!allowedImages.contains(name))
                return std::unexpected(QStringLiteral("A proposed card references an image that is absent from the original card."));
            usedImages.insert(name);
        }
        result.append(proposed);
    }
    if (usedImages!=allowedImages)
        return std::unexpected(QStringLiteral("Keep every attached image on a relevant proposed card before replacing the original."));
    return result;
}
std::expected<struct Variant, QString> variantFromMap(const QVariantMap &m)
{
    if (!validUuid(m.value("id").toString()) || !validUuid(m.value("cardId").toString()) || !text(m,"key",16,true)
        || !text(m,"due",40,true) || !number(m,"reviewCount",0,1000000000,true)
        || !number(m,"stability",scheduler::minimumStabilityDays,scheduler::maximumStabilityDays) || !number(m,"difficulty",0,1)
        || (m.contains("graduated") && m.value("graduated").metaType().id() != QMetaType::Bool))
        return std::unexpected(QStringLiteral("Variant fields are invalid or exceed their limits."));
    const QString key = m.value("key").toString();
    if (key != QStringLiteral("forward") && key != QStringLiteral("reverse")
        && !QRegularExpression(QStringLiteral("^c[1-9][0-9]{0,2}$")).match(key).hasMatch())
        return std::unexpected(QStringLiteral("Variant key is invalid."));
    const auto due = utcInstant(m.value("due").toString());
    if (!due) return std::unexpected(due.error());
    if (m.value("id").toString() != variantId(m.value("cardId").toString(),key))
        return std::unexpected(QStringLiteral("Variant identifier does not match its source note and key."));
    const int reviewCount = m.value("reviewCount").toInt();
    const bool graduated = m.contains("graduated") ? m.value("graduated").toBool() : reviewCount > 0;
    const double stability = m.value("stability").toDouble();
    if ((graduated && reviewCount == 0) || (!graduated && reviewCount > 0 && stability >= 1.0))
        return std::unexpected(QStringLiteral("Variant %1 has inconsistent graduation: graduated=%2, reviewCount=%3, stability=%4 days. A graduated direction needs a saved review; a reviewed learning direction must have stability below one day.")
            .arg(m.value("id").toString(), graduated ? QStringLiteral("true") : QStringLiteral("false")).arg(reviewCount).arg(stability, 0, 'g', 17));
    return Variant{m.value("id").toString(),m.value("cardId").toString(),key,*due,reviewCount,stability,m.value("difficulty").toDouble(),graduated};
}
std::expected<struct Review, QString> reviewFromMap(const QVariantMap &m)
{
    if (!validUuid(m.value("id").toString()) || !validUuid(m.value("cardId").toString())
        || !validUuid(m.value("variantId").toString()) || !text(m,"deckName",256,true)
        || !number(m,"grade",0,4,true) || !number(m,"recallFraction",0,1)
        || !number(m,"responseSeconds",0,86400) || !text(m,"reviewedAt",40,true) || !text(m,"due",40,true))
        return std::unexpected(QStringLiteral("Review fields are invalid or exceed their limits."));
    const auto reviewed = utcInstant(m.value("reviewedAt").toString());
    const auto due = utcInstant(m.value("due").toString());
    if (!reviewed || !due) return std::unexpected(QStringLiteral("Review timestamp is invalid."));
    const QStringList sessionFields{QStringLiteral("sessionId"),QStringLiteral("sessionDeckName"),QStringLiteral("sessionStartedAt")};
    int sessionFieldCount=0;
    for (const QString &field : sessionFields) if (m.contains(field)) ++sessionFieldCount;
    if (sessionFieldCount!=0&&sessionFieldCount!=sessionFields.size())
        return std::unexpected(QStringLiteral("Review session metadata must be supplied as a complete set."));
    QString sessionId,sessionDeckName,sessionStartedAt;
    if (sessionFieldCount==sessionFields.size()) {
        if (m.value("sessionId").metaType().id()!=QMetaType::QString
            ||m.value("sessionDeckName").metaType().id()!=QMetaType::QString
            ||m.value("sessionStartedAt").metaType().id()!=QMetaType::QString)
            return std::unexpected(QStringLiteral("Review session metadata has an invalid type."));
        sessionId=m.value("sessionId").toString();sessionDeckName=m.value("sessionDeckName").toString();sessionStartedAt=m.value("sessionStartedAt").toString();
        const auto started=utcInstant(sessionStartedAt);
        if (!validUuid(sessionId)||!text(m,"sessionDeckName",256,true)||!text(m,"sessionStartedAt",40,true)||!started)
            return std::unexpected(QStringLiteral("Review session fields are invalid."));
        sessionStartedAt=*started;
    }
    return Review{m.value("id").toString(),m.value("cardId").toString(),m.value("variantId").toString(),m.value("deckName").toString(),m.value("grade").toInt(),m.value("recallFraction").toDouble(),m.value("responseSeconds").toDouble(),*reviewed,*due,sessionId,sessionDeckName,sessionStartedAt};
}
std::expected<QVariantMap, QString> checkpointFromMap(const QVariantMap &value)
{
    if (!validUuid(value.value("id").toString()) || !validUuid(value.value("deckId").toString())
        || !text(value,"createdAt",40,true) || !text(value,"note",checkpoints::maxNoteLength)
        || !text(value,"summary",checkpoints::maxSummaryLength)
        || value.value("snapshot").metaType().id() != QMetaType::QVariantMap
        || value.value("changes").metaType().id() != QMetaType::QVariantMap)
        return std::unexpected(QStringLiteral("Checkpoint metadata is invalid or exceeds its limits."));
    const auto createdAt = utcInstant(value.value("createdAt").toString());
    if (!createdAt) return std::unexpected(createdAt.error());
    const auto snapshot = checkpoints::validateSnapshot(value.value("snapshot").toMap());
    if (!snapshot) return std::unexpected(snapshot.error());
    if (snapshot->rootId != value.value("deckId").toString())
        return std::unexpected(QStringLiteral("Checkpoint root does not match its deck identifier."));
    const QVariantMap changes = value.value("changes").toMap();
    if (QJsonDocument(QJsonObject::fromVariantMap(changes)).toJson(QJsonDocument::Compact).size() > checkpoints::maxSnapshotBytes)
        return std::unexpected(QStringLiteral("Checkpoint changes exceed the 64 MiB limit."));
    const auto validChanges = checkpoints::validateChanges(changes);
    if (!validChanges) return std::unexpected(validChanges.error());
    return QVariantMap{{"id",value.value("id")},{"deckId",value.value("deckId")},
        {"createdAt",*createdAt},{"note",value.value("note")},{"summary",value.value("summary")},
        {"snapshot",checkpoints::snapshotMap(*snapshot)},{"changes",changes}};
}
std::expected<struct Collection, QString> collectionFromJson(const QJsonObject &object)
{
    const int version = object.value("version").toInt();
    if (version < 2 || version > 8 || !object.value("decks").isArray()
        || !object.value("cards").isArray() || !object.value("variants").isArray() || !object.value("history").isArray())
        return std::unexpected(QStringLiteral("Expected a BetterFlash version 2 through 8 collection with decks, cards, variants, and history arrays."));
    if (object.contains("checkpoints") && (version < 5 || !object.value("checkpoints").isArray()))
        return std::unexpected(QStringLiteral("Checkpoint entries require a version 5 through 8 collection and an array."));
    int count = 0;
    for (const QString &key : {QStringLiteral("decks"),QStringLiteral("cards"),QStringLiteral("variants"),QStringLiteral("history")}) {
        count += object.value(key).toArray().size();
        if (count > maxCollectionRecords) return std::unexpected(QStringLiteral("Collection exceeds 100000 records."));
    }
    struct Collection result;
    QSet<QString> deletedCards,deletedVariants,deletedDecks;
    if (object.contains("deleted") && !object.value("deleted").isArray())
        return std::unexpected(QStringLiteral("Deleted records must be an array."));
    if (object.value("deleted").toArray().size()+count>maxCollectionRecords)
        return std::unexpected(QStringLiteral("Collection exceeds 100000 records."));
    QSet<QString> deletionKeys;
    for (const QJsonValue &value : object.value("deleted").toArray()) {
        if (!value.isObject()) return std::unexpected(QStringLiteral("Deleted record must be an object."));
        const QString type=value.toObject().value("type").toString();
        const QString id=value.toObject().value("id").toString();
        const QString key=type+QLatin1Char(':')+id;
        if (!validUuid(id)||!QStringList{"deck","card","variant"}.contains(type)||deletionKeys.contains(key))
            return std::unexpected(QStringLiteral("Deleted record has an invalid or duplicate identifier."));
        deletionKeys.insert(key);
        if (type==QStringLiteral("deck")) deletedDecks.insert(id);
        else if (type==QStringLiteral("card")) deletedCards.insert(id);
        else deletedVariants.insert(id);
        result.deleted.append(DeletedRecord{type,id});
    }
    QSet<QString> deckIds,cardIds,variantIds,reviewIds;
    QHash<QString,struct Card> cards;
    QHash<QString,struct Variant> variants;
    for (const QJsonValue &value : object.value("decks").toArray()) {
        if (!value.isObject()) return std::unexpected(QStringLiteral("Deck record must be an object."));
        const auto record = deckFromMap(value.toObject().toVariantMap());
        if (!record) return std::unexpected(record.error());
        if (deletedDecks.contains(record->id)||deckIds.contains(record->id)) return std::unexpected(QStringLiteral("Duplicate deck identifier."));
        deckIds.insert(record->id);result.decks.append(*record);
    }
    QHash<QString,QString> parents;
    for (const struct Deck &deck : result.decks) parents.insert(deck.id,deck.parentId);
    for (const struct Deck &deck : result.decks) {
        QSet<QString> seen;QString current=deck.parentId;
        while (!current.isEmpty()) {
            if (!parents.contains(current)||seen.contains(current)) return std::unexpected(QStringLiteral("Deck hierarchy has a missing parent or cycle."));
            seen.insert(current);current=parents.value(current);
        }
    }
    for (const QJsonValue &value : object.value("cards").toArray()) {
        if (!value.isObject()) return std::unexpected(QStringLiteral("Card record must be an object."));
        const auto record = cardFromMap(value.toObject().toVariantMap());
        if (!record) return std::unexpected(record.error());
        if (deletedCards.contains(record->id)||cardIds.contains(record->id) || !deckIds.contains(record->deckId))
            return std::unexpected(QStringLiteral("Duplicate card identifier or missing deck."));
        cardIds.insert(record->id);cards.insert(record->id,*record);result.cards.append(*record);
    }
    for (const QJsonValue &value : object.value("variants").toArray()) {
        if (!value.isObject()) return std::unexpected(QStringLiteral("Variant record must be an object."));
        const auto record = variantFromMap(value.toObject().toVariantMap());
        if (!record) return std::unexpected(record.error());
        if (version >= 6 && !value.toObject().contains(QStringLiteral("graduated")))
            return std::unexpected(QStringLiteral("Version %1 backup variant %2 is missing its graduated field. Re-export from the source collection or restore a complete backup; its learning phase cannot be inferred safely.").arg(version).arg(record->id));
        if (deletedVariants.contains(record->id)||variantIds.contains(record->id) || !cardIds.contains(record->cardId)
            || !variantKeys(cards.value(record->cardId))->contains(record->key))
            return std::unexpected(QStringLiteral("Duplicate variant identifier or invalid source note dependency."));
        variantIds.insert(record->id);variants.insert(record->id,*record);result.variants.append(*record);
    }
    for (const struct Card &card : result.cards) {
        const auto keys = variantKeys(card);
        if (!keys) return std::unexpected(keys.error());
        for (const QString &key : *keys) {
            if (!variantIds.contains(variantId(card.id,key)))
                return std::unexpected(QStringLiteral("Source note is missing a review variant."));
        }
    }
    for (const QJsonValue &value : object.value("history").toArray()) {
        if (!value.isObject()) return std::unexpected(QStringLiteral("History record must be an object."));
        const auto record = reviewFromMap(value.toObject().toVariantMap());
        if (!record) return std::unexpected(record.error());
        if (reviewIds.contains(record->id)) return std::unexpected(QStringLiteral("Duplicate review identifier."));
        // Deleted note and variant identifiers authorize retained historical references.
        if ((!cardIds.contains(record->cardId)&&!deletedCards.contains(record->cardId))
            || (!variantIds.contains(record->variantId)&&!deletedVariants.contains(record->variantId)&&!deletedCards.contains(record->cardId)))
            return std::unexpected(QStringLiteral("Review refers to an unknown source note or variant."));
        if (variantIds.contains(record->variantId) && variants.value(record->variantId).cardId != record->cardId)
            return std::unexpected(QStringLiteral("Review source note and variant do not match."));
        reviewIds.insert(record->id);result.reviews.append(*record);
    }
    if (object.contains("media")&&!object.value("media").isArray())
        return std::unexpected(QStringLiteral("Media entries must be an array."));
    if (count+result.deleted.size()+object.value("media").toArray().size()+object.value("checkpoints").toArray().size()>maxCollectionRecords)
        return std::unexpected(QStringLiteral("Collection exceeds 100000 records."));
    QList<struct Card> mediaCards = result.cards;
    QSet<QString> checkpointIds;
    qint64 checkpointRecords = 0;
    for (const QJsonValue &value : object.value("checkpoints").toArray()) {
        if (!value.isObject()) return std::unexpected(QStringLiteral("Checkpoint entry must be an object."));
        const auto record = checkpointFromMap(value.toObject().toVariantMap());
        if (!record) return std::unexpected(record.error());
        const QString id = record->value("id").toString();
        if (checkpointIds.contains(id)) return std::unexpected(QStringLiteral("Duplicate checkpoint identifier."));
        const QVariantMap snapshot = record->value("snapshot").toMap();
        checkpointRecords += snapshot.value("cards").toList().size() + snapshot.value("decks").toList().size();
        if (checkpointRecords > maxCollectionRecords)
            return std::unexpected(QStringLiteral("Checkpoint snapshots exceed 100000 stored deck and card records."));
        for (const QVariant &cardValue : snapshot.value("cards").toList()) {
            const auto card = cardFromMap(cardValue.toMap());
            assert(card.has_value());
            mediaCards.append(*card);
        }
        checkpointIds.insert(id);
        result.checkpoints.append(*record);
    }
    const auto media=mediaFromJson(object.value("media").toArray());
    if (!media) return std::unexpected(media.error());
    const auto references=mediaReferences(mediaCards);
    if (!references) return std::unexpected(references.error());
    QSet<QString> mediaNames;for (const struct MediaAttachment &image:*media) mediaNames.insert(image.name);
    for (const QString &name:*references)
        if (!mediaNames.contains(name)) return std::unexpected(QStringLiteral("Referenced image %1 is missing from the backup.").arg(name));
    result.media=*media;
    return result;
}
}
