"""Plan and install selected device review histories for conflict resolutions."""

from collections import Counter
from datetime import datetime, timedelta, timezone
import json
import math
from uuid import UUID, uuid5

if __package__:
    from .scheduler import schedule
else:
    from scheduler import schedule


MIN_STABILITY = 1.0 / 144.0


class HistorySelectionError(ValueError):
    """An invalid selection or an unreadable review prevents a schedule preview."""


def initialize(database):
    """Create durable ancestry links inside the caller's transaction."""
    database.execute(
        "CREATE TABLE IF NOT EXISTS resolution_review_sources("
        "review_id TEXT PRIMARY KEY,card_id TEXT NOT NULL,original_review_id TEXT NOT NULL,"
        "device_id TEXT NOT NULL,decision_id TEXT NOT NULL,allowance REAL NOT NULL,offset_ms INTEGER,imported INTEGER NOT NULL)"
    )


def _instant(value):
    try:
        parsed = datetime.fromisoformat(value.replace("Z", "+00:00"))
        if parsed.tzinfo is None:
            raise ValueError("timezone missing")
        return parsed.astimezone(timezone.utc)
    except (AttributeError, TypeError, ValueError, OverflowError) as error:
        raise HistorySelectionError(f"Review date {value!r} is invalid. Preserve the account database and inspect its ledger.") from error


def _timestamp(value):
    return value.isoformat(timespec="milliseconds").replace("+00:00", "Z")


def _validate_ids(card_id, devices):
    try:
        UUID(card_id)
        if not isinstance(devices, list) or len(devices) > 10000 or len(set(devices)) != len(devices):
            raise ValueError("device selection must be a unique list")
        for value in devices:
            UUID(value)
    except (ValueError, TypeError, AttributeError) as error:
        raise HistorySelectionError("Select distinct device identifiers for the card's review history.") from error


def _reviews(database, card_id):
    """Return active ledger reviews keyed by their original review identifier."""
    ancestry = {}
    if database.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='resolution_review_sources'").fetchone():
        for row in database.execute("SELECT review_id,original_review_id,device_id,allowance,offset_ms,imported FROM resolution_review_sources WHERE card_id=?", (card_id,)):
            ancestry[row[0]] = (row[1], row[2], row[3], row[4], bool(row[5]))
    entries = {}
    query = ("SELECT event_json FROM events WHERE "
             "(json_extract(event_json,'$.type') IN ('review.add','review.correct') AND "
             "json_extract(event_json,'$.payload.review.cardId')=?) OR "
             "(json_extract(event_json,'$.type')='history.apply' AND EXISTS "
             "(SELECT 1 FROM json_each(event_json,'$.payload.changes') WHERE "
             "json_extract(value,'$.entity')='review' AND "
             "(json_extract(value,'$.before.cardId')=? OR json_extract(value,'$.after.cardId')=?))) "
             "ORDER BY seq")
    for row in database.execute(query, (card_id, card_id, card_id)):
        try:
            event = json.loads(row[0])
            event_type = event["type"]
            payload = event["payload"]
            changes = [(payload["review"], event_type != "review.add", payload)] if event_type != "history.apply" else [
                (change.get("after"), True, change) for change in payload["changes"]
                if change.get("entity") == "review" and (change.get("before") or change.get("after") or {}).get("cardId") == card_id
            ]
            for review, correction, context in changes:
                review_id = (review or context.get("before") or {})["id"]
                source = ancestry.get(review_id)
                original_id, device = source[:2] if source else (review_id, event["deviceId"])
                previous = entries.get(original_id)
                if review is None:
                    if previous and previous["reviewId"] == review_id:
                        previous["active"] = False
                    continue
                if correction and previous:
                    device = previous["deviceId"]
                elif correction and not previous and review_id not in ancestry:
                    raise HistorySelectionError(f"Review {review_id} has no attributable original event. Preserve the account database and inspect its ledger.")
                offset_row = database.execute("SELECT offset_ms,allowance FROM ratings WHERE review_id=?", (review_id,)).fetchone()
                offset = source[3] if source else offset_row[0] if offset_row else previous["offsetMs"] if previous else None
                allowance = source[2] if source else offset_row[1] if offset_row else previous["allowance"] if previous else context.get("readingBudgetSeconds", 12.0)
                entries[original_id] = {
                    "review": review, "reviewId": review_id, "originalId": original_id,
                    "deviceId": device, "active": True,
                    "allowance": allowance,
                    "offsetMs": offset,
                    "imported": previous["imported"] if previous else source[4] if source else bool(context.get("historyOnly", False)),
                }
        except (KeyError, TypeError, json.JSONDecodeError) as error:
            raise HistorySelectionError(f"A review event for card {card_id} is unreadable. Preserve the account database and inspect its ledger.") from error
    return [item for item in entries.values() if item["active"]]


def prepare_history(database, source_card_id, result_card, selected_devices, now, card_keys):
    """Return a read-only schedule plan and review provenance for one result card.

    card_keys validates the result and returns its independent directions. The
    caller must hold the same transaction for preview validation and commit.
    """
    _validate_ids(source_card_id, selected_devices)
    try:
        result_id = result_card["id"]
        result_uuid = UUID(result_id)
        keys = tuple(card_keys(result_card))
        source_uuid = UUID(source_card_id)
        instant = _instant(now)
    except (KeyError, TypeError, ValueError, AttributeError) as error:
        raise HistorySelectionError("The resulting card or its review directions are invalid. Review the result and retry.") from error
    if not keys or len(set(keys)) != len(keys):
        raise HistorySelectionError("The resulting card must have distinct review directions.")
    reviews = _reviews(database, source_card_id)
    counts = Counter(item["deviceId"] for item in reviews)
    unknown = set(selected_devices) - counts.keys()
    if unknown:
        raise HistorySelectionError("The selected device no longer has review history for this card. Refresh the conflict and retry.")
    variants = []
    ratings = []
    warnings = set()
    compatible = {str(uuid5(source_uuid, key)) for key in keys}
    if any(item['deviceId'] in selected_devices and item['review'].get('variantId') not in compatible for item in reviews):
        warnings.add("Reviews for directions absent from the resulting card are preserved but excluded from its schedule.")
    for key in keys:
        variant_id = str(uuid5(result_uuid, key))
        original_variant = str(uuid5(source_uuid, key))
        initial = {"id": variant_id, "cardId": result_id, "key": key, "due": _timestamp(instant),
                   "reviewCount": 0, "stability": MIN_STABILITY, "difficulty": 0.5, "graduated": False}
        variant = dict(initial)
        selected = [item for item in reviews if item["deviceId"] in selected_devices
                    and item["review"].get("variantId") == original_variant]
        def sort_key(item):
            offset = item["offsetMs"]
            try:
                effective = _instant(item["review"]["reviewedAt"]) + timedelta(milliseconds=offset or 0)
            except (KeyError, OverflowError) as error:
                raise HistorySelectionError("A review time is outside the supported range. Preserve the account database and inspect its ledger.") from error
            review_id = item["reviewId"] if result_id == source_card_id else str(uuid5(result_uuid, item["originalId"]))
            return (effective, review_id)
        for item in sorted(selected, key=sort_key):
            review = item["review"]
            grade = review.get("grade")
            recall = review.get("recallFraction")
            latency = review.get("responseSeconds")
            allowance = item["allowance"]
            if (type(grade) is not int or not 0 <= grade <= 4
                    or type(recall) not in (int, float) or not math.isfinite(recall) or not 0 <= recall <= 1
                    or type(latency) not in (int, float) or not math.isfinite(latency) or not 0 <= latency <= 86400
                    or type(allowance) not in (int, float) or not math.isfinite(allowance) or not 1 <= allowance <= 180):
                raise HistorySelectionError(f"Review {item['originalId']} has an invalid grade, recall, duration or reading allowance. Preserve the account database and inspect its ledger.")
            if item["offsetMs"] is None:
                warnings.add("Some historical reviews lack a saved clock adjustment. Their original timestamps are used.")
            if item["imported"]:
                warnings.add("Imported review history is attributed to the device that imported it.")
            try:
                stability, difficulty, seconds, graduated = schedule(
                    variant["stability"], variant["difficulty"], review["grade"], review["recallFraction"],
                    review["responseSeconds"], variant["reviewCount"], variant["graduated"], item["allowance"])
                effective = sort_key(item)[0]
                due = effective + timedelta(seconds=seconds)
                review_id = item["reviewId"] if result_id == source_card_id else str(uuid5(result_uuid, item["originalId"]))
                variant.update(stability=stability, difficulty=difficulty, reviewCount=variant["reviewCount"] + 1,
                               graduated=graduated, due=_timestamp(due))
                copy = dict(review, id=review_id, cardId=result_id, variantId=variant_id, due=variant["due"])
                ratings.append({"review": copy, "originalId": item["originalId"], "deviceId": item["deviceId"],
                                "effectiveAt": effective.isoformat(timespec="milliseconds"), "offsetMs": item["offsetMs"] or 0,
                                "allowance": item["allowance"], "result": dict(variant), "base": initial,
                                "createHistory": result_id != source_card_id, "imported": item["imported"],
                                "originalOffsetMs": item["offsetMs"]})
            except (KeyError, TypeError, ValueError, OverflowError) as error:
                raise HistorySelectionError(f"Review {item['originalId']} cannot be replayed. Preserve the account database and inspect its ledger.") from error
        variants.append(variant)
    sources = [{"reviewId": item["reviewId"], "cardId": source_card_id, "originalId": item["originalId"],
                "deviceId": item["deviceId"], "allowance": item["allowance"], "offsetMs": item["offsetMs"],
                "imported": item["imported"]} for item in reviews]
    return {"devices": [{"deviceId": device, "reviewCount": count} for device, count in sorted(counts.items())],
            "variants": variants, "ratings": ratings, "sources": sources,
            "reviewCount": len(ratings), "warnings": sorted(warnings)}


def install_history(database, plan, decision_id):
    """Install a validated plan after authoritative variant reset changes are projected."""
    assert database.in_transaction
    initialize(database)
    for source in plan["sources"]:
        database.execute("INSERT INTO resolution_review_sources(review_id,card_id,original_review_id,device_id,decision_id,allowance,offset_ms,imported) "
                         "VALUES(?,?,?,?,?,?,?,?) ON CONFLICT(review_id) DO NOTHING",
                         (source["reviewId"], source["cardId"], source["originalId"], source["deviceId"],
                          decision_id, source["allowance"], source["offsetMs"], int(source["imported"])))
    by_variant = {}
    for rating in plan["ratings"]:
        by_variant.setdefault(rating["review"]["variantId"], []).append(rating)
    for variant in plan["variants"]:
        identifier = variant["id"]
        database.execute("DELETE FROM ratings WHERE variant_id=?", (identifier,))
        database.execute("DELETE FROM rating_base WHERE variant_id=?", (identifier,))
        selected = by_variant.get(identifier, [])
        if selected:
            database.execute("INSERT INTO rating_base(variant_id,variant_json) VALUES(?,?)",
                             (identifier, json.dumps(selected[0]["base"], sort_keys=True, separators=(",", ":"))))
        for item in selected:
            review = item["review"]
            database.execute("INSERT INTO ratings(variant_id,reviewed_at,review_id,grade,recall,latency,allowance,offset_ms,result) "
                             "VALUES(?,?,?,?,?,?,?,?,?)", (identifier, item["effectiveAt"], review["id"], review["grade"],
                              review["recallFraction"], review["responseSeconds"], item["allowance"], item["offsetMs"],
                              json.dumps(item["result"], sort_keys=True, separators=(",", ":"))))
            if item["createHistory"]:
                database.execute("INSERT INTO resolution_review_sources(review_id,card_id,original_review_id,device_id,decision_id,allowance,offset_ms,imported) "
                                 "VALUES(?,?,?,?,?,?,?,?)", (review["id"], review["cardId"], item["originalId"], item["deviceId"], decision_id,
                                                              item["allowance"], item["originalOffsetMs"], int(item["imported"])))
