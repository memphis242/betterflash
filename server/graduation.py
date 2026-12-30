"""Replay dated ratings and project the current schedule of each card direction."""

from datetime import datetime, timedelta
import json
from uuid import uuid4


if __package__:
    from .scheduler import schedule
    from .storage import append_master_change
else:
    from scheduler import schedule
    from storage import append_master_change


class GraduationProjection:
    def __init__(self, database, collection_id, validate_event, instant, protocol_error, replay=False):
        self.database = database
        self.collection_id = collection_id
        self.validate_event = validate_event
        self.instant = instant
        self.protocol_error = protocol_error
        self.replay = replay
        self.deleted_cards = set()
        self.deleted_decks = set()
        self.known_cards = set()

    def initialize(self):
        self.database.execute("CREATE TABLE IF NOT EXISTS rating_base(variant_id TEXT PRIMARY KEY,variant_json TEXT NOT NULL)")
        self.database.execute("CREATE TABLE IF NOT EXISTS ratings("
                              "variant_id TEXT NOT NULL,reviewed_at TEXT NOT NULL,review_id TEXT PRIMARY KEY,"
                              "grade INTEGER NOT NULL,recall REAL NOT NULL,latency REAL NOT NULL,"
                              "allowance REAL NOT NULL,result TEXT,offset_ms INTEGER NOT NULL DEFAULT 0)")
        if not any(row[1] == "offset_ms" for row in self.database.execute("PRAGMA table_info(ratings)")):
            self.database.execute("ALTER TABLE ratings ADD COLUMN offset_ms INTEGER NOT NULL DEFAULT 0")
        self.database.execute("CREATE INDEX IF NOT EXISTS rating_order ON ratings(variant_id,reviewed_at,review_id)")
        self.database.execute("CREATE TABLE IF NOT EXISTS graduation_heads("
                              "variant_id TEXT PRIMARY KEY,card_id TEXT NOT NULL,variant_json TEXT NOT NULL,"
                              "owner_id TEXT NOT NULL,seq INTEGER NOT NULL,event_id TEXT NOT NULL)")
        self.database.execute("CREATE INDEX IF NOT EXISTS graduation_heads_card ON graduation_heads(card_id)")
        self.database.execute("CREATE TABLE IF NOT EXISTS graduation_resolutions("
                              "original_event_id TEXT PRIMARY KEY,resolution_seq INTEGER UNIQUE NOT NULL)")

    def head(self, identifier):
        row = self.database.execute("SELECT variant_json,owner_id,seq,event_id FROM graduation_heads WHERE variant_id=?",
                                    (identifier,)).fetchone()
        if row is None:
            return None
        return {"variant": json.loads(row[0]), "owner": row[1], "seq": row[2], "event_id": row[3]}

    @staticmethod
    def is_graduated(variant):
        return variant.get("graduated", variant["reviewCount"] > 0)

    def same_variant(self, first, second):
        def normalize(value):
            result = {key: value[key] for key in ("id", "cardId", "key", "due", "reviewCount", "stability", "difficulty")}
            result["graduated"] = self.is_graduated(value)
            result["due"] = self.instant(result["due"]).isoformat(timespec="milliseconds")
            return result
        return normalize(first) == normalize(second)

    def store(self, variant, owner, seq, event_id):
        encoded = json.dumps(variant, sort_keys=True, separators=(",", ":"), ensure_ascii=False)
        self.database.execute("INSERT OR REPLACE INTO graduation_heads VALUES(?,?,?,?,?,?)",
                              (variant["id"], variant["cardId"], encoded, owner, seq, event_id))

    def deleted(self, card_id):
        if self.replay:
            return card_id in self.deleted_cards
        row = self.database.execute("SELECT deleted FROM card_locations WHERE card_id=?", (card_id,)).fetchone()
        return row is not None and bool(row[0])

    def known_card(self, card_id):
        if self.replay:
            return card_id in self.known_cards
        row = self.database.execute("SELECT deleted FROM card_locations WHERE card_id=?", (card_id,)).fetchone()
        return row is not None and not row[0]

    def delete_cards(self, card_ids, barriers):
        for card_id in card_ids:
            for row in self.database.execute("SELECT variant_id FROM graduation_heads WHERE card_id=?", (card_id,)):
                barriers.add(row[0])
            self.database.execute("DELETE FROM graduation_heads WHERE card_id=?", (card_id,))
            if self.replay:
                self.deleted_cards.add(card_id)
                self.known_cards.discard(card_id)

    def apply_change(self, event, seq, timeline=False, clock_offset_ms=0):
        """Project dated ratings within the current incarnation of each direction."""
        payload = event["payload"]
        kind = event["type"]
        if kind in ("review.add", "review.correct") and not payload.get("historyOnly"):
            identifier = payload["variant"]["id"]
            current = self.head(identifier)
            if current and not self.deleted(payload["variant"]["cardId"]) and (
                    timeline or "readingBudgetSeconds" in payload or self.database.execute(
                        "SELECT 1 FROM rating_base WHERE variant_id=?", (identifier,)).fetchone()):
                self.rate(event, seq, current, clock_offset_ms)
                return None
        repair, barriers = self.consume(event, seq)
        if kind != "variant.upsert" or payload.get("reset", True):
            self.database.executemany("DELETE FROM rating_base WHERE variant_id=?", ((key,) for key in barriers))
            self.database.executemany("DELETE FROM ratings WHERE variant_id=?", ((key,) for key in barriers))
        return repair

    def publish_current_schedule(self, event):
        """Restore the selected schedule after clients replay an excluded offline grade."""
        current = self.head(event["payload"]["review"]["variantId"])
        if current is None or self.deleted(current["variant"]["cardId"]):
            return
        change = {"id": str(uuid4()), "deviceId": self.collection_id, "type": "variant.upsert",
                  "createdAt": event["createdAt"], "payload": {"variant": current["variant"]}}
        seq = append_master_change(self.database, change, self.validate_event(change, self.collection_id))
        self.store(current["variant"], current["owner"], seq, change["id"])

    def rate(self, event, seq, current, clock_offset_ms):
        payload = event["payload"]
        review = payload["review"]
        identifier = review["variantId"]
        existing = self.database.execute("SELECT variant_id,reviewed_at,latency,offset_ms FROM ratings WHERE review_id=?",
                                         (review["id"],)).fetchone()
        # A correction keeps the clock estimate from the original rating's first admission.
        offset = existing["offset_ms"] if existing else clock_offset_ms
        try:
            effective = self.instant(review["reviewedAt"]) + timedelta(milliseconds=offset)
        except OverflowError as error:
            raise self.protocol_error("INVALID_EVENT", "Clock adjustment puts the review outside the supported dates.") from error
        key = (identifier, effective.isoformat(timespec="milliseconds"), review["id"])
        if event["type"] == "review.correct":
            if not existing:
                # The corrected grade belongs to a closed schedule generation.
                return
            if tuple(existing[:2]) != key[:2] or existing["latency"] != review["responseSeconds"]:
                raise self.protocol_error("INVALID_EVENT", "A rating correction cannot change its time, duration or direction.")
            self.database.execute("UPDATE ratings SET grade=?,recall=? WHERE review_id=?",
                                  (review["grade"], review["recallFraction"], review["id"]))
        else:
            if existing:
                raise self.protocol_error("INVALID_EVENT", "This review identifier already has a rating.")
            self.database.execute("INSERT OR IGNORE INTO rating_base VALUES(?,?)",
                                  (identifier, json.dumps(current["variant"])))
            self.database.execute("INSERT INTO ratings(variant_id,reviewed_at,review_id,grade,recall,latency,allowance,offset_ms) "
                                  "VALUES(?,?,?,?,?,?,?,?)",
                                  (*key, review["grade"], review["recallFraction"], review["responseSeconds"],
                                   payload.get("readingBudgetSeconds", 12.0), offset))
        # Only a late review or correction requires replaying a suffix.
        prior = self.database.execute(
            "SELECT result FROM ratings WHERE variant_id=? AND (reviewed_at,review_id)<(?,?) "
            "ORDER BY reviewed_at DESC,review_id DESC LIMIT 1", key).fetchone()
        if not prior:
            prior = self.database.execute("SELECT variant_json FROM rating_base WHERE variant_id=?", (identifier,)).fetchone()
        if not prior or not prior[0]:
            raise self.protocol_error("STORAGE_ERROR", "The review baseline is missing. Restore the account backup.", 500)
        variant = json.loads(prior[0])
        owner = ""
        for row in self.database.execute(
                "SELECT * FROM ratings WHERE variant_id=? AND (reviewed_at,review_id)>=(?,?) "
                "ORDER BY reviewed_at,review_id", key):
            stability, difficulty, seconds, graduated = schedule(
                variant["stability"], variant["difficulty"], row["grade"], row["recall"], row["latency"],
                variant["reviewCount"], self.is_graduated(variant), row["allowance"])
            try:
                due = datetime.fromisoformat(row["reviewed_at"]) + timedelta(seconds=seconds)
            except OverflowError as error:
                raise self.protocol_error("INVALID_EVENT", "The calculated review date is outside the supported range.") from error
            variant.update(stability=stability, difficulty=difficulty, reviewCount=variant["reviewCount"] + 1,
                           graduated=graduated, due=due.isoformat(timespec="milliseconds").replace("+00:00", "Z"))
            owner = row["review_id"]
            self.database.execute("UPDATE ratings SET result=? WHERE review_id=?", (json.dumps(variant), owner))
        assert owner
        if not self.same_variant(variant, payload["variant"]) or event["type"] == "review.correct":
            change = {"id": str(uuid4()), "deviceId": self.collection_id, "type": "variant.upsert",
                      "createdAt": event["createdAt"], "payload": {"variant": variant}}
            seq = append_master_change(self.database, change, self.validate_event(change, self.collection_id))
            event = change
        self.store(variant, owner, seq, event["id"])

    def consume(self, event, seq):
        """Apply an ordered event; return a repair and explicit barrier identifiers."""
        kind, payload = event["type"], event["payload"]
        barriers = set()
        if kind == "card.delete":
            self.delete_cards((payload["id"],), barriers)
        if kind in ("deck.delete", "history.apply"):
            scope = self.database.execute("SELECT scope_json FROM deletion_scopes WHERE seq=?", (seq,)).fetchone()
            if scope is not None:
                scopes = json.loads(scope[0]).values()
                cards = {card_id for value in scopes for card_id in value["cards"]}
                self.delete_cards(cards, barriers)
                if self.replay:
                    self.deleted_decks.update(deck_id for value in scopes for deck_id in value["decks"])
        if self.replay and kind == "deck.upsert" and payload.get("restore", False):
            self.deleted_decks.discard(payload["deck"]["id"])
        if kind == "history.apply":
            if self.replay:
                for change in payload["changes"]:
                    if change["entity"] == "deck" and change["after"] is not None:
                        self.deleted_decks.discard(change["id"])
            for change in payload["changes"]:
                if change["entity"] != "card" or change.get("contextOnly"):
                    continue
                if (change["after"] is None or (self.replay
                        and change["after"]["deckId"] in self.deleted_decks)):
                    self.delete_cards((change["id"],), barriers)
                elif self.replay:
                    self.deleted_cards.discard(change["id"])
                    self.known_cards.add(change["id"])
        if kind == "card.upsert":
            card_id = payload["card"]["id"]
            if self.replay and payload.get("restore", False):
                self.deleted_cards.discard(card_id)
            elif self.replay and payload["card"]["deckId"] in self.deleted_decks:
                self.delete_cards((card_id,), barriers)
                return None, barriers
            if self.deleted(card_id):
                self.delete_cards((card_id,), barriers)
                return None, barriers
            if self.replay:
                self.known_cards.add(card_id)
            variants = {variant["id"]: variant for variant in payload["variants"]}
            existing = self.database.execute("SELECT variant_id FROM graduation_heads WHERE card_id=?", (card_id,)).fetchall()
            for row in existing:
                if row[0] not in variants:
                    self.database.execute("DELETE FROM graduation_heads WHERE variant_id=?", (row[0],))
                    barriers.add(row[0])
            fresh = set(payload.get("freshVariantIds", []))
            for identifier, variant in variants.items():
                if identifier in fresh or self.head(identifier) is None:
                    self.store(variant, "", seq, event["id"])
                    barriers.add(identifier)
            return None, barriers
        if kind == "history.apply":
            for change in payload["changes"]:
                if change["entity"] != "variant":
                    continue
                identifier, after = change["id"], change["after"]
                if change.get("contextOnly") and self.head(identifier) is not None:
                    continue
                if after is not None and not self.known_card(after["cardId"]):
                    continue
                if after is None:
                    self.database.execute("DELETE FROM graduation_heads WHERE variant_id=?", (identifier,))
                elif not self.deleted(after["cardId"]):
                    self.store(after, "", seq, event["id"])
                if not change.get("contextOnly"):
                    barriers.add(identifier)
            for change in payload["changes"]:
                if change["entity"] != "owner":
                    continue
                head = self.head(change["id"])
                if head is None or (change.get("contextOnly") and head["owner"]):
                    continue
                after = change["after"]
                self.store(head["variant"], after["reviewId"] if after else "", head["seq"], head["event_id"])
            return None, barriers
        if kind not in ("review.add", "review.correct", "variant.upsert") or payload.get("historyOnly", False):
            return None, barriers
        variant = payload["variant"]
        if self.deleted(variant["cardId"]):
            return None, barriers
        current = self.head(variant["id"])
        if current is None:
            return None, barriers
        owner = payload["review"]["id"] if kind in ("review.add", "review.correct") else ""
        if kind == "review.correct":
            matches_unowned = not current["owner"] and self.same_variant(current["variant"], payload["previousVariant"])
            if ((current["owner"] != owner and not matches_unowned)
                    or current["variant"]["reviewCount"] != variant["reviewCount"]):
                return None, barriers
            self.store(variant, owner, seq, event["id"])
            if self.is_graduated(current["variant"]) and not self.is_graduated(variant):
                barriers.add(variant["id"])
            return None, barriers
        if kind == "variant.upsert" and event["deviceId"] == self.collection_id:
            # A master-ledger repair is authoritative even if replay first saw
            # a stale snapshot from a different learning phase.
            self.store(variant, "", seq, event["id"])
            barriers.add(variant["id"])
            return None, barriers
        old = current["variant"]
        old_graduated, new_graduated = self.is_graduated(old), self.is_graduated(variant)
        legacy_reset = (self.replay and "reset" not in payload and "graduated" not in variant
                        and variant["reviewCount"] == 0)
        reset = kind == "variant.upsert" and (payload.get("reset", False) or legacy_reset)
        if kind == "variant.upsert" and payload.get("reset") is False and not self.replay:
            # A postponement owns only the due date. Publish a full authoritative
            # snapshot so the originating device and fresh replay agree.
            postponed = dict(old)
            if old_graduated == new_graduated:
                postponed["due"] = variant["due"]
            if not self.same_variant(postponed, variant):
                return {"variant": postponed, "previous_seq": current["seq"],
                        "previous_event_id": current["event_id"]}, barriers
        if not reset and ((old_graduated and not new_graduated)
                          or (not old_graduated and new_graduated and old["reviewCount"] > variant["reviewCount"])):
            winner = dict(old if old_graduated else variant)
            winner["graduated"] = True
            winner["reviewCount"] = max(old["reviewCount"], variant["reviewCount"])
            self.store(winner, "", seq, event["id"])
            return {"variant": winner, "previous_seq": current["seq"], "previous_event_id": current["event_id"]}, barriers
        if kind == "variant.upsert" or variant["reviewCount"] >= old["reviewCount"]:
            self.store(variant, owner, seq, event["id"])
        if kind == "variant.upsert":
            barriers.add(variant["id"])
        return None, barriers

    def append_repair(self, source_event, conflict):
        existing = self.database.execute("SELECT resolution_seq FROM graduation_resolutions WHERE original_event_id=?",
                                         (source_event["id"],)).fetchone()
        if existing is not None:
            raise self.protocol_error("STORAGE_ERROR", f"Graduation resolution for event {source_event['id']} "
                                      f"already references sequence {existing[0]}. Preserve the account database and inspect its master ledger.", 500)
        identifier = str(uuid4())
        variant = dict(conflict["variant"])
        variant["due"] = self.instant(variant["due"]).isoformat(timespec="milliseconds").replace("+00:00", "Z")
        created_at = self.instant(source_event["createdAt"]).isoformat(timespec="milliseconds").replace("+00:00", "Z")
        event = {"id": identifier, "deviceId": self.collection_id, "type": "variant.upsert",
                 "createdAt": created_at, "payload": {"variant": variant}}
        canonical = self.validate_event(event, self.collection_id)
        seq = append_master_change(self.database, event, canonical)
        self.database.execute("INSERT INTO graduation_resolutions VALUES(?,?)", (source_event["id"], seq))
        self.database.execute("INSERT INTO content_conflicts(seq,entity,entity_id,previous_seq,previous_event_id,event_id) "
                              "VALUES(?,'card',?,?,?,?)",
                              (seq, conflict["variant"]["cardId"], conflict["previous_seq"],
                               conflict["previous_event_id"], identifier))
        self.consume(event, seq)
