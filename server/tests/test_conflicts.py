from contextlib import closing
import copy
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
from uuid import UUID, uuid4, uuid5

sys.path.insert(0, str(Path(__file__).parents[1]))
import main


class ConflictTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        root = Path(self.temporary.name)
        self.store = main.Store(root / "collection.sqlite", root / "media")
        self.device = str(uuid4())

    def tearDown(self):
        self.temporary.cleanup()

    def event(self, kind, payload, device=None):
        return {"id": str(uuid4()), "deviceId": device or self.device, "type": kind,
                "createdAt": "2026-10-20T00:00:00Z", "payload": payload}

    def deck(self):
        return {"id": str(uuid4()), "name": "Offline deck", "description": "",
                "createdAt": "2026-10-20T00:00:00Z"}

    def sync(self, events, cursor=0, device=None):
        return self.store.sync({"deviceId": device or self.device, "cursor": cursor, "events": events})

    def test_more_than_a_thousand_conflicts_have_an_exact_count_and_idempotent_journal(self):
        decks = [self.deck() for _ in range(1001)]
        initial = self.event("history.apply", {"changes": [
            {"entity": "deck", "id": deck["id"], "before": None, "after": deck} for deck in decks]})
        self.sync([initial])
        other_device = str(uuid4())
        changes = []
        for deck in decks:
            edited = {**deck, "description": "Concurrent offline edit"}
            changes.append({"entity": "deck", "id": deck["id"], "before": deck, "after": edited})
        concurrent = self.event("history.apply", {"changes": changes}, other_device)
        page = self.sync([concurrent], device=other_device)
        self.assertEqual(page["contentConflictCount"], 1001)
        self.assertEqual(len(page["contentConflicts"]), 1000)
        self.assertEqual({item["id"] for item in page["activeConflicts"]}, {deck["id"] for deck in decks})
        retry = self.sync([concurrent], device=other_device)
        self.assertEqual(retry["contentConflictCount"], 1001)
        with closing(self.store.connect()) as database:
            self.assertEqual(database.execute("SELECT COUNT(*) FROM content_conflicts").fetchone()[0], 1001)
        restarted = main.Store(self.store.path, self.store.media)
        self.assertEqual(restarted.collection_id, self.store.collection_id)
        self.assertEqual(restarted.sync({"deviceId": other_device, "cursor": 0, "events": []})["contentConflictCount"], 1001)

    def test_cloned_device_reports_conflicts_but_ordered_writes_in_one_batch_do_not(self):
        deck = self.deck()
        original = self.event("deck.upsert", {"deck": deck})
        changed = self.event("deck.upsert", {"deck": {**deck, "name": "Second edit"}})
        self.assertEqual(self.sync([original, changed])["contentConflictCount"], 0)
        cloned = self.event("deck.upsert", {"deck": {**deck, "name": "Cloned offline edit"}})
        self.assertEqual(self.sync([cloned])["contentConflictCount"], 1)

    def test_original_position_survives_an_intervening_download(self):
        deck = self.deck()
        base = self.sync([self.event("deck.upsert", {"deck": deck})])["cursor"]
        other = str(uuid4())
        competing = self.event("deck.upsert", {"deck": {**deck, "name": "Phone"}}, other)
        cursor = self.sync([competing], base, other)["cursor"]
        edit = self.event("deck.upsert", {"deck": {**deck, "name": "Desktop"}})
        request = {"deviceId": self.device, "cursor": cursor, "events": [edit],
                   "changeOrigins": {edit["id"]: {"cursor": base}}}
        page = self.store.sync(request)
        self.assertEqual(page["contentConflictCount"], 1)
        self.assertEqual(page["contentConflicts"][0]["previousEventId"], competing["id"])
        self.assertEqual(self.store.sync(request), page)
        followup = self.event("deck.upsert", {"deck": {**deck, "name": "Desktop again"}})
        request.update(cursor=page["cursor"], events=[followup],
                       changeOrigins={followup["id"]: {"cursor": base, "previousId": edit["id"]}})
        self.assertEqual(self.store.sync(request)["contentConflictCount"], 0)

    def test_malformed_origins_reject_the_batch(self):
        change = self.event("deck.upsert", {"deck": self.deck()})
        for origin in (None, {}, {"cursor": -1}, {"cursor": 1}, {"cursor": False},
                       {"cursor": 0, "previousId": change["id"]}, {"cursor": 0, "other": 1}):
            with self.subTest(origin=origin), self.assertRaises(main.ProtocolError):
                self.store.sync({"deviceId": self.device, "cursor": 0, "events": [change],
                                 "changeOrigins": {change["id"]: origin}})
        with self.assertRaises(main.ProtocolError):
            self.store.sync({"deviceId": self.device, "cursor": 0, "events": [],
                             "changeOrigins": {change["id"]: {"cursor": 0}}})
        self.assertEqual(self.sync([])["cursor"], 0)

    def review(self, cursor, status="open", offset=0, **extra):
        return self.store.sync({"deviceId": self.device, "collectionId": self.store.collection_id,
                                "cursor": cursor, "events": [],
                                "conflictReview": {"status": status, "offset": offset, **extra}})

    def workspace(self, cursor, **request):
        return self.store.sync({"deviceId": self.device, "collectionId": self.store.collection_id,
                                "cursor": cursor, "events": [],
                                "conflictWorkspace": {"status": "open", "offset": 0,
                                                      "limit": 20, **request}})

    def test_workspace_reads_grouped_versions_without_advancing_cursor(self):
        deck = self.deck()
        base = self.sync([self.event("deck.upsert", {"deck": deck})])["cursor"]
        peer = str(uuid4())
        edit_a = self.event("deck.upsert", {"deck": {**deck, "name": "First"}})
        edit_b = self.event("deck.upsert", {"deck": {**deck, "name": "Second"}}, peer)
        for event in (edit_a, edit_b):
            self.store.sync({"deviceId": event["deviceId"], "cursor": base, "events": [event],
                             "changeOrigins": {event["id"]: {"cursor": base}}})
        target = {"entity": "deck", "id": deck["id"]}
        page = self.workspace(base, target=target)
        self.assertEqual(page["cursor"], base)
        self.assertEqual(page["events"], [])
        listing = page["conflictWorkspace"]
        self.assertEqual(listing["total"], 1)
        self.assertEqual(listing["rows"][0]["id"], deck["id"])
        self.assertEqual(listing["detail"]["ancestor"]["record"], deck)
        self.assertEqual({v["record"]["name"] for v in listing["detail"]["versions"]}, {"First", "Second"})
        revision = listing["rows"][0]["revision"]
        update = self.event("deck.upsert", {"deck": {**deck, "name": "Third"}}, peer)
        self.sync([update], 3, peer)
        updated = self.workspace(base, target=target)["conflictWorkspace"]
        self.assertNotEqual(updated["rows"][0]["revision"], revision)
        self.assertEqual({v["record"]["name"] for v in updated["detail"]["versions"]}, {"First", "Third"})
        restarted = main.Store(self.store.path, self.store.media)
        self.assertEqual(restarted.sync({"deviceId": self.device, "collectionId": restarted.collection_id,
            "cursor": base, "events": [], "conflictWorkspace": {"status": "open", "offset": 0, "limit": 20, "target": target}})["conflictWorkspace"], updated)

    def test_workspace_rejects_invalid_requests_and_writes(self):
        for workspace in (None, {}, {"status": "open", "offset": -1, "limit": 20},
                          {"status": "open", "offset": 0, "limit": 0},
                          {"status": "open", "offset": 0, "limit": 101},
                          {"status": "open", "offset": 0, "limit": 1, "target": {"entity": "card", "id": "bad"}}):
            with self.subTest(workspace=workspace), self.assertRaises(main.ProtocolError):
                self.store.sync({"deviceId": self.device, "collectionId": self.store.collection_id,
                                 "cursor": 0, "events": [], "conflictWorkspace": workspace})
        event = self.event("deck.upsert", {"deck": self.deck()})
        with self.assertRaises(main.ProtocolError):
            self.store.sync({"deviceId": self.device, "collectionId": self.store.collection_id,
                             "cursor": 0, "events": [event],
                             "conflictWorkspace": {"status": "open", "offset": 0, "limit": 1}})
        self.assertEqual(self.sync([])["cursor"], 0)

    def test_workspace_batch_is_atomic_and_retries_are_idempotent(self):
        decks = [self.deck(), self.deck()]
        base = self.sync([self.event("deck.upsert", {"deck": deck}) for deck in decks])["cursor"]
        other = str(uuid4())
        self.sync([self.event("deck.upsert", {"deck": {**deck, "name": "Local"}}) for deck in decks], base)
        for deck in decks:
            self.sync([self.event("deck.upsert", {"deck": {**deck, "name": "Peer"}}, other)], base, other)
        listing = self.workspace(base)["conflictWorkspace"]
        batch = str(uuid4())
        items = [{"seq": row["seq"], "entity": row["entity"], "id": row["id"],
                  "revision": row["revision"], "results": [{"sourceSeq": row["versions"][0]["seq"],
                     "edits": {}, "devices": []}]} for row in listing["rows"]]
        operation = {"kind": "resolve", "batchId": batch, "cursor": listing["cursor"], "items": items}
        request = {"deviceId": self.device, "collectionId": self.store.collection_id,
                   "cursor": listing["cursor"], "events": [],
                   "conflictWorkspace": {"status": "open", "offset": 0, "limit": 20, "operation": operation}}
        stale = copy.deepcopy(request)
        stale["conflictWorkspace"]["operation"]["items"][1]["revision"] = "0" * 64
        with self.assertRaises(main.ProtocolError) as failure:
            self.store.sync(stale)
        self.assertEqual(failure.exception.code, "CONFLICT_CHANGED")
        self.assertEqual(self.workspace(base)["conflictWorkspace"]["total"], 2)
        result = self.store.sync(request)
        self.assertEqual(result["workspaceBatchId"], batch)
        self.assertEqual(result["conflictSummary"]["open"], 0)
        self.assertEqual(self.store.sync(request), result)
        changed = copy.deepcopy(request)
        changed["conflictWorkspace"]["operation"]["items"].pop()
        with self.assertRaises(main.ProtocolError):
            self.store.sync(changed)

    def test_resolution_writes_one_shared_version_and_guards_retries(self):
        for choice in ("use-earlier", "use-incoming", "merge-earlier"):
            with self.subTest(choice=choice):
                deck = self.deck()
                start = self.sync([])["cursor"]
                self.sync([self.event("deck.upsert", {"deck": deck})], start)
                other = str(uuid4())
                incoming = dict(deck, name="Phone")
                self.sync([self.event("deck.upsert", {"deck": incoming}, other)], start, other)
                page = self.review(start + 2)["conflictReview"]
                decision = {key: page[key] for key in ("seq", "id", "entity", "cursor")}
                decision["choice"] = choice
                expected = incoming if choice == "use-incoming" else deck
                if choice == "merge-earlier":
                    decision["edits"] = {"name": "Combined"}
                    expected = dict(deck, name="Combined")
                    with self.assertRaises(main.ProtocolError):
                        self.review(start + 2, decision={**decision, "edits": {"id": str(uuid4())}})
                result = self.review(start + 2, decision=decision)
                self.assertEqual(self.review(start + 2, decision=decision), result)
                self.assertEqual(result["conflictSummary"]["open"], 0)
                changes = self.sync([], start + 2, other)["events"]
                self.assertEqual(len(changes), 1)
                self.assertEqual(changes[0]["event"]["payload"]["deck"], expected)
                if choice == "merge-earlier":
                    with self.assertRaises(main.ProtocolError):
                        self.review(start + 2, decision={**decision, "edits": {"name": "Different"}})

    def test_recovery_is_shared_idempotent_and_bound_to_the_preview(self):
        deck = self.deck()
        first = self.event("deck.upsert", {"deck": deck})
        self.sync([first])
        self.sync([self.event("deck.upsert", {"deck": {**deck, "name": "Updated"}})])
        with patch.object(main, "RESPONSE_BYTES", 1):
            deferred = self.review(1)
            self.assertTrue(deferred["hasMore"])
            self.assertNotIn("conflictReview", deferred)
            self.assertEqual(deferred["cursor"], 2)
        view = self.review(2)["conflictReview"]
        self.assertEqual(view["earlier"]["record"], deck)
        self.assertEqual(view["incoming"]["record"]["name"], "Updated")
        decision = {key: view[key] for key in ("seq", "id", "entity", "cursor")}
        decision["choice"] = "earlier"
        self.sync([self.event("deck.upsert", {"deck": self.deck()})], 2)
        with self.assertRaises(main.ProtocolError) as stale:
            self.review(2, decision=decision)
        self.assertEqual(stale.exception.status, 409)
        decision["cursor"] = 3
        result = self.review(3, decision=decision)
        self.assertEqual(self.review(3, decision=decision), result)
        self.assertEqual(result["acceptedIds"], [])
        self.assertEqual(result["conflictSummary"], {"open": 0, "resolved": 1, "scheduleRepairs": 0})
        copy_deck = result["events"][0]["event"]["payload"]["deck"]
        self.assertNotEqual(copy_deck["id"], deck["id"])
        self.assertEqual(copy_deck["name"], deck["name"])
        with self.assertRaises(main.ProtocolError):
            self.review(4, decision={**decision, "choice": "keep"})
        self.store = main.Store(self.store.path, self.store.media)
        self.device = str(uuid4())
        resolved = self.review(0, "resolved")["conflictReview"]
        self.assertEqual(resolved["copyId"], copy_deck["id"])
        self.assertEqual(resolved["earlier"], view["earlier"])
        self.assertEqual(self.sync([])["cursor"], 4)

    def card(self, deck_id):
        return {"id": str(uuid4()), "deckId": deck_id, "kind": "basic", "front": "Question", "back": "Answer",
                "tags": "", "pointCount": 1, "createdAt": "2026-10-20T00:00:00Z",
                "modifiedAt": "2026-10-20T00:00:00Z"}

    def upsert_card(self, card, device=None):
        variant = {"id": str(uuid5(UUID(card["id"]), "forward")), "cardId": card["id"], "key": "forward",
                   "due": "2026-10-20T00:00:00Z", "reviewCount": 0, "stability": main.MIN_STABILITY_DAYS,
                   "difficulty": 0.5, "graduated": False}
        return self.event("card.upsert", {"card": card, "variants": [variant]}, device)

    def resolve(self, choice, **extra):
        cursor = self.sync([])["cursor"]
        while True:
            page = self.sync([], cursor)
            if page["cursor"] == cursor:
                break
            cursor = page["cursor"]
        view = self.review(cursor)["conflictReview"]
        decision = {key: view[key] for key in ("seq", "id", "entity", "cursor")}
        result = self.review(cursor, decision={**decision, "choice": choice, **extra})
        return [wrapper["event"] for wrapper in result["events"]]

    def published(self, events, entity):
        return [event["payload"][entity] for event in events if event["type"] == entity + ".upsert"]

    def concurrent_card_edit(self, deck_mark, card_marks):
        deck = self.deck()
        if deck_mark:
            deck["localOnly"] = True
        card = self.card(deck["id"])
        base = self.sync([self.event("deck.upsert", {"deck": deck}), self.upsert_card(card)])["cursor"]
        other = str(uuid4())
        if card_marks:
            self.sync([self.upsert_card(dict(card, localOnly=mark)) for mark in card_marks], base)
        else:
            self.sync([self.upsert_card(dict(card, front="First edit"))], base)
        self.sync([self.upsert_card(dict(card, front="Second edit"), other)], base, other)
        return deck, card

    def test_recovery_copy_of_a_card_in_a_marked_deck_carries_its_own_mark(self):
        for choice in ("earlier", "incoming"):
            with self.subTest(choice=choice):
                self.tearDown()
                self.setUp()
                _, card = self.concurrent_card_edit(True, [])
                copies = self.published(self.resolve(choice), "card")
                self.assertEqual(len(copies), 1)
                self.assertNotEqual(copies[0]["id"], card["id"])
                self.assertIs(copies[0].get("localOnly"), True)

    def test_recovery_copy_follows_the_last_ordered_card_mark(self):
        for marks, expected in (([True], True), ([True, False], False)):
            with self.subTest(marks=marks):
                self.tearDown()
                self.setUp()
                self.concurrent_card_edit(False, marks)
                copy_of_card = self.published(self.resolve("incoming"), "card")[0]
                self.assertIs(copy_of_card.get("localOnly", False), expected)

    def test_missing_parent_recovery_keeps_inherited_protection(self):
        for choice in ("use-incoming", "incoming"):
            with self.subTest(choice=choice):
                self.tearDown()
                self.setUp()
                deck = dict(self.deck(), localOnly=True)
                card = self.card(deck["id"])
                base = self.sync([self.event("deck.upsert", {"deck": deck}), self.upsert_card(card)])["cursor"]
                self.sync([self.event("card.delete", {"id": card["id"]}),
                           self.event("deck.delete", {"id": deck["id"]})], base)
                other = str(uuid4())
                self.sync([self.upsert_card(dict(card, front="Offline edit"), other)], base, other)
                events = self.resolve(choice)
                recovered = self.published(events, "card")[0]
                self.assertNotEqual(recovered["deckId"], deck["id"])
                self.assertIs(recovered.get("localOnly"), True)

    def test_choosing_an_older_version_never_replays_its_unmark(self):
        deck = self.deck()
        card = self.card(deck["id"])
        base = self.sync([self.event("deck.upsert", {"deck": deck}), self.upsert_card(card)])["cursor"]
        self.sync([self.upsert_card(dict(card, front="Earlier", localOnly=False))], base)
        other = str(uuid4())
        self.sync([self.upsert_card(dict(card, front="Offline", localOnly=True), other)], base, other)
        chosen = self.published(self.resolve("use-earlier"), "card")[0]
        self.assertEqual(chosen["front"], "Earlier")
        self.assertIs(chosen.get("localOnly"), True)

    def test_restoring_a_deleted_marked_card_keeps_its_mark(self):
        # Devices that applied the deletion have no saved mark left to preserve,
        # so the restoring event has to carry it.
        deck = self.deck()
        card = self.card(deck["id"])
        base = self.sync([self.event("deck.upsert", {"deck": deck}), self.upsert_card(card)])["cursor"]
        self.sync([self.upsert_card(dict(card, localOnly=True)), self.event("card.delete", {"id": card["id"]})], base)
        other = str(uuid4())
        self.sync([self.upsert_card(dict(card, front="Offline edit"), other)], base, other)
        restored = self.published(self.resolve("use-incoming"), "card")[0]
        self.assertEqual(restored["id"], card["id"])
        self.assertIs(restored.get("localOnly"), True)

    def test_keep_is_shared_without_rewriting_content_and_pages_are_bounded(self):
        decks = [self.deck(), self.deck()]
        self.sync([self.event("deck.upsert", {"deck": d}) for d in decks])
        self.sync([self.event("deck.upsert", {"deck": {**d, "name": "Edit"}}) for d in decks])
        view = self.review(4, offset=1)["conflictReview"]
        self.assertNotEqual(view["id"], self.review(4)["conflictReview"]["id"])
        target = {"entity": "deck", "id": view["id"]}
        self.assertEqual(self.review(4, target=target)["conflictReview"], view)
        decision = {key: view[key] for key in ("seq", "id", "entity", "cursor")}
        page = self.review(4, offset=1, decision={**decision, "choice": "keep"})
        self.assertEqual(page["events"], [])
        with self.assertRaises(main.ProtocolError) as rejected:
            self.review(4, target=target)
        self.assertEqual(rejected.exception.code, "CONFLICT_CHANGED")
        self.assertEqual(page["conflictReview"]["offset"], 0)
        self.assertEqual(self.sync([], 4, str(uuid4()))["conflictSummary"]["open"], 1)
        self.assertEqual(self.review(4, "resolved")["conflictReview"]["choice"], "keep")

    def test_active_conflicts_are_complete_distinct_and_follow_decisions(self):
        deck = self.deck()
        self.sync([self.event("deck.upsert", {"deck": deck})])
        for name in ("Phone", "Tablet"):
            other = str(uuid4())
            self.sync([self.event("deck.upsert", {"deck": {**deck, "name": name}}, other)], device=other)
        page = self.sync([], 3)
        self.assertEqual(page["activeConflicts"], [{"entity": "deck", "id": deck["id"]}])
        self.assertEqual(page["conflictSummary"]["open"], 2)
        view = self.review(3)["conflictReview"]
        decision = {key: view[key] for key in ("seq", "id", "entity", "cursor")}
        self.review(3, decision={**decision, "choice": "keep"})
        self.assertEqual(self.sync([], 3)["activeConflicts"], [{"entity": "deck", "id": deck["id"]}])
        view = self.review(3)["conflictReview"]
        decision = {key: view[key] for key in ("seq", "id", "entity", "cursor")}
        self.review(3, decision={**decision, "choice": "keep"})
        self.assertEqual(self.sync([], 3)["activeConflicts"], [])

    def test_newer_proposal_cannot_be_replaced_by_historical_preview(self):
        deck = self.deck()
        self.sync([self.event("deck.upsert", {"deck": deck})])
        other = str(uuid4())
        self.sync([self.event("deck.upsert", {"deck": {**deck, "name": "Phone"}}, other)], device=other)
        self.sync([self.event("deck.upsert", {"deck": {**deck, "name": "Updated"}})], 2)
        view = self.review(3)["conflictReview"]
        self.assertTrue(view["newer"])
        decision = {key: view[key] for key in ("seq", "id", "entity", "cursor")}
        with self.assertRaises(main.ProtocolError) as rejected:
            self.review(3, decision={**decision, "choice": "use-earlier"})
        self.assertEqual(rejected.exception.code, "NEWER_PROPOSAL")
        self.assertEqual(self.sync([], 3)["conflictSummary"]["open"], 1)

    def test_oversized_active_conflicts_rolls_back_uploaded_events(self):
        deck = self.deck()
        self.sync([self.event("deck.upsert", {"deck": deck})])
        other = str(uuid4())
        edit = self.event("deck.upsert", {"deck": {**deck, "name": "Phone"}}, other)
        with patch.object(main, "MAX_ACTIVE_CONFLICT_BYTES", 1):
            with self.assertRaises(main.ProtocolError) as raised:
                self.sync([edit], device=other)
        self.assertEqual(raised.exception.code, "CONFLICT_INDEX_LIMIT")
        self.assertEqual(self.sync([])["cursor"], 1)

    def test_invalid_recovery_requests_leave_ledger_untouched(self):
        for review in (None, {}, {"status": "open", "offset": True}, {"status": "open", "offset": -1},
                       {"status": "open", "offset": 0, "decision": {}},
                       {"status": "resolved", "offset": 0, "decision": None}):
            with self.subTest(review=review), self.assertRaises(main.ProtocolError):
                self.store.sync({"deviceId": self.device, "collectionId": self.store.collection_id,
                                 "cursor": 0, "events": [], "conflictReview": review})
        self.assertEqual(self.sync([])["cursor"], 0)

    def test_invalid_batch_rolls_back_heads_and_conflicts(self):
        deck = self.deck()
        original = self.event("deck.upsert", {"deck": deck})
        self.sync([original])
        other_device = str(uuid4())
        concurrent = self.event("deck.upsert", {"deck": {**deck, "name": "Concurrent"}}, other_device)
        reused = copy.deepcopy(original)
        reused["deviceId"] = other_device
        with self.assertRaises(main.Conflict):
            self.sync([concurrent, reused], device=other_device)
        with closing(self.store.connect()) as database:
            self.assertEqual(database.execute("SELECT COUNT(*) FROM content_conflicts").fetchone()[0], 0)
            self.assertEqual(database.execute("SELECT event_id FROM content_heads").fetchone()[0], original["id"])

    def test_settings_and_invalid_event_type_are_rejected(self):
        for kind in ("settings.upsert", [], {}):
            with self.assertRaises(main.ProtocolError):
                self.sync([self.event(kind, {})])
