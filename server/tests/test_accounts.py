import hashlib
import json
from pathlib import Path
import sys
import tempfile
import threading
import unittest
import urllib.error
import urllib.request
from http.server import ThreadingHTTPServer
from uuid import UUID, uuid4, uuid5

sys.path.insert(0, str(Path(__file__).parents[1]))
import main
from media_fixture import png_bytes


def digest(token):
    return hashlib.sha256(token.encode()).hexdigest()


class AccountTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        root = Path(self.temporary.name)
        self.accounts = {
            "accounts": [
                {"id": "11111111-1111-4111-8111-111111111111", "tokenSha256": [digest("alpha-token")]},
                {"id": "22222222-2222-4222-8222-222222222222", "tokenSha256": [digest("beta-token"), digest("beta-old")]},
            ]
        }
        self.accounts_path = root / "accounts.json"
        self.accounts_path.write_text(json.dumps(self.accounts))
        handler = type("TestHandler", (main.Handler,), {})
        handler.store = None
        handler.accounts = main.Accounts(self.accounts_path, root / "data")
        self.stores = handler.accounts.stores
        self.server = ThreadingHTTPServer(("127.0.0.1", 0), handler)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.base = f"http://127.0.0.1:{self.server.server_port}"

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(timeout=5)
        self.temporary.cleanup()

    def request(self, method, path, data=None, token="alpha-token", raw=False):
        headers = {"Authorization": "Bearer " + token, "X-BetterFlash-Protocol": "5"}
        if method == "PUT":
            account_id = "22222222-2222-4222-8222-222222222222" if token.startswith("beta") else "11111111-1111-4111-8111-111111111111"
            headers["X-BetterFlash-Collection"] = self.stores[account_id].collection_id
        body = data if raw else json.dumps(data).encode() if data is not None else None
        if not raw and data is not None:
            headers["Content-Type"] = "application/json"
        request = urllib.request.Request(self.base + path, body, headers, method=method)
        try:
            with urllib.request.urlopen(request, timeout=5) as response:
                output = response.read()
                return response.status, output if raw else json.loads(output)
        except urllib.error.HTTPError as failure:
            with failure:
                return failure.code, json.loads(failure.read())

    def event(self, device="33333333-3333-4333-8333-333333333333"):
        return {"id": str(uuid4()), "deviceId": device, "type": "deck.upsert",
                "payload": {"deck": {"id": str(uuid4()), "name": "A deck", "description": "",
                                      "createdAt": "2026-01-01T00:00:00Z"}},
                "createdAt": "2026-01-01T00:00:00Z"}

    def sync(self, events, token="alpha-token", cursor=0, device="33333333-3333-4333-8333-333333333333"):
        return self.request("POST", "/v1/sync", {"deviceId": device,
                                                   "cursor": cursor, "events": events}, token)

    def test_conflict_review_requires_authentication_and_matching_collection(self):
        change = self.event()
        self.assertEqual(self.sync([change])[0], 200)
        change["id"] = str(uuid4())
        change["payload"]["deck"]["name"] = "Second"
        self.assertEqual(self.sync([change])[0], 200)
        request = {"deviceId": change["deviceId"], "cursor": 0, "events": [],
                   "conflictReview": {"status": "open", "offset": 0}}
        self.assertEqual(self.request("POST", "/v1/sync", request)[0], 400)
        request["collectionId"] = self.request("GET", "/v1/info")[1]["collectionId"]
        for token, expected in (("invalid", 401), ("beta-token", 409)):
            status, response = self.request("POST", "/v1/sync", request, token)
            self.assertEqual(status, expected)
            self.assertNotIn("conflictReview", response)
        status, response = self.request("POST", "/v1/sync", request)
        self.assertEqual(status, 200)
        self.assertEqual(response["conflictReview"]["incoming"]["record"]["name"], "Second")

    def test_timestamp_vectors_reject_atomically_and_replay(self):
        vectors = json.loads((Path(__file__).parents[2] / "tests/fixtures/sync-timestamps.json").read_text())
        for vector in vectors:
            for field in ("event", "payload"):
                with self.subTest(timestamp=vector["value"], field=field):
                    event = self.event()
                    if field == "event":
                        event["createdAt"] = vector["value"]
                    else:
                        event["payload"]["deck"]["createdAt"] = vector["value"]
                    cursor = self.sync([])[1]["cursor"]
                    prior = self.event()
                    status, body = self.sync([event] if vector["serverAccepted"] else [prior, event], cursor=cursor)
                    if vector["serverAccepted"]:
                        self.assertEqual(status, 200)
                        self.assertEqual(body["events"][0]["event"], event)
                        self.assertEqual(self.sync([], cursor=cursor)[1]["events"][0]["event"], event)
                        self.assertEqual(main.instant(vector["value"]).isoformat(timespec="milliseconds").replace("+00:00", "Z"), vector["utc"])
                    else:
                        self.assertEqual(status, 400)
                        self.assertEqual(body["error"]["code"], "INVALID_EVENT")
                        page = self.sync([], cursor=cursor)[1]
                        self.assertEqual(page["cursor"], cursor)
                        self.assertEqual(page["events"], [])

    def test_media_reference_vectors_reject_atomically_and_replay(self):
        data = png_bytes()
        image = hashlib.sha256(data).hexdigest() + ".png"
        self.assertEqual(self.request("PUT", "/v1/media/" + image, data, raw=True)[0], 201)
        deck = self.event()
        self.assertEqual(self.sync([deck])[0], 200)
        vectors = json.loads((Path(__file__).parents[2] / "tests/fixtures/sync-media-references.json").read_text())
        for vector in vectors:
            for side in ("front", "back"):
                with self.subTest(text=vector["text"], side=side):
                    card_id = str(uuid4())
                    card = {"id": card_id, "deckId": deck["payload"]["deck"]["id"], "kind": "basic",
                            "front": "Question", "back": "Answer", "tags": "", "pointCount": 1}
                    card[side] = vector["text"].replace("{image}", image)
                    variant = {"id": str(uuid5(UUID(card_id), "forward")), "cardId": card_id, "key": "forward",
                               "due": "2026-01-01T00:00:00Z", "reviewCount": 0, "stability": 1, "difficulty": 0.5}
                    event = self.event()
                    event.update(type="card.upsert", payload={"card": card, "variants": [variant]})
                    cursor = self.sync([])[1]["cursor"]
                    prior = self.event()
                    status, body = self.sync([event] if vector["valid"] else [prior, event], cursor=cursor)
                    if vector["valid"]:
                        self.assertEqual(status, 200)
                        self.assertEqual(body["events"][0]["event"], event)
                        self.assertEqual(self.sync([], cursor=cursor)[1]["events"][0]["event"], event)
                        self.assertEqual(main.card_media(card), {name.replace("{image}", image) for name in vector["references"]})
                    else:
                        self.assertEqual(status, 400)
                        self.assertEqual(body["error"]["code"], "MEDIA_REFERENCE")
                        page = self.sync([], cursor=cursor)[1]
                        self.assertEqual(page["cursor"], cursor)
                        self.assertEqual(page["events"], [])

    def test_history_card_media_validation_in_both_snapshots(self):
        deck = self.event()
        self.assertEqual(self.sync([deck])[0], 200)
        for side in ("before", "after"):
            for excessive in (False, True):
                with self.subTest(side=side, excessive=excessive):
                    card_id = str(uuid4())
                    front = (" ".join("media:" + format(n, "064x") + ".png" for n in range(65))
                             if excessive else "Question media:invalid")
                    card = {"id": card_id, "deckId": deck["payload"]["deck"]["id"], "kind": "basic",
                            "front": front, "back": "Answer", "tags": "", "pointCount": 1}
                    change = {"entity": "card", "id": card_id, "before": None, "after": None}
                    change[side] = card
                    event = self.event()
                    event.update(type="history.apply", payload={"changes": [change]})
                    cursor = self.sync([])[1]["cursor"]
                    status, body = self.sync([self.event(), event], cursor=cursor)
                    self.assertEqual(status, 413 if excessive else 400)
                    self.assertEqual(body["error"]["code"], "MEDIA_EVENT_LIMIT" if excessive else "MEDIA_REFERENCE")
                    page = self.sync([], cursor=cursor)[1]
                    self.assertEqual(page["cursor"], cursor)
                    self.assertEqual(page["events"], [])

    def test_history_before_card_does_not_require_old_media(self):
        deck = self.event()
        self.assertEqual(self.sync([deck])[0], 200)
        card_id = str(uuid4())
        card = {"id": card_id, "deckId": deck["payload"]["deck"]["id"], "kind": "basic",
                "front": "Question media:" + "a" * 64 + ".png", "back": "Answer", "tags": "", "pointCount": 1}
        event = self.event()
        event.update(type="history.apply", payload={"changes": [{"entity": "card", "id": card_id,
                                                                   "before": card, "after": None}]})
        cursor = self.sync([])[1]["cursor"]
        status, body = self.sync([event], cursor=cursor)
        self.assertEqual(status, 200)
        self.assertEqual(body["events"][0]["event"], event)
        self.assertEqual(self.sync([], cursor=cursor)[1]["events"][0]["event"], event)

    def test_accounts_have_independent_logs_and_media(self):
        event = self.event()
        self.assertEqual(self.sync([event])[0], 200)
        status, page = self.sync([], token="beta-token")
        self.assertEqual(status, 200)
        self.assertEqual(page["events"], [])
        data = png_bytes()
        filename = hashlib.sha256(data).hexdigest() + ".png"
        self.assertEqual(self.request("PUT", "/v1/media/" + filename, data, raw=True)[0], 201)
        self.assertEqual(self.request("GET", "/v1/media/" + filename, token="beta-token")[0], 404)
        self.assertEqual(self.request("GET", "/v1/media/" + filename, raw=True)[1], data)
        self.assertEqual(self.sync([], token="beta-old")[0], 200)

    def test_media_upload_requires_matching_collection(self):
        data = b"bound media"
        filename = hashlib.sha256(data).hexdigest() + ".png"
        headers = {"Authorization": "Bearer alpha-token", "X-BetterFlash-Protocol": "5",
                   "X-BetterFlash-Collection": self.stores["22222222-2222-4222-8222-222222222222"].collection_id}
        request = urllib.request.Request(self.base + "/v1/media/" + filename, data, headers, method="PUT")
        with self.assertRaises(urllib.error.HTTPError) as raised:
            urllib.request.urlopen(request, timeout=5)
        self.assertEqual(raised.exception.code, 409)
        raised.exception.close()
        self.assertFalse((self.stores["11111111-1111-4111-8111-111111111111"].media / filename).exists())

    def test_info_identity_is_stable_and_collection_mismatch_is_atomic(self):
        status, info = self.request("GET", "/v1/info")
        self.assertEqual(status, 200)
        self.assertEqual(info["protocolVersion"], 5)
        self.assertIs(type(info["serverTimeMs"]), int)
        self.assertGreater(info["serverTimeMs"], 0)
        self.assertIn("short-interval-schedules", info["capabilities"])
        self.assertIn("numbered-cloze-markers", info["capabilities"])
        collection_id = info["collectionId"]
        self.assertEqual(collection_id, self.stores["11111111-1111-4111-8111-111111111111"].collection_id)
        event = self.event()
        status, response = self.sync([event])
        self.assertEqual(status, 200)
        self.assertEqual(response["collectionId"], collection_id)
        mismatch = self.request("POST", "/v1/sync", {"deviceId": event["deviceId"], "cursor": 0,
                                                        "collectionId": "22222222-2222-4222-8222-222222222222",
                                                        "events": [self.event()]})
        self.assertEqual(mismatch[0], 409)
        self.assertEqual(self.sync([], cursor=0)[1]["cursor"], 1)
        restarted = main.Store(self.stores["11111111-1111-4111-8111-111111111111"].path,
                               self.stores["11111111-1111-4111-8111-111111111111"].media)
        self.assertEqual(restarted.collection_id, collection_id)

    def test_info_reports_authenticated_read_only_conflict_summary(self):
        first = self.event()
        self.assertEqual(self.sync([first])[0], 200)
        second = json.loads(json.dumps(first))
        second["id"] = str(uuid4())
        second["payload"]["deck"]["name"] = "Another edit"
        self.assertEqual(self.sync([second])[0], 200)
        self.assertEqual(self.request("GET", "/v1/info", token="invalid")[0], 401)
        self.assertEqual(self.request("GET", "/v1/info", token="beta-token")[1]["conflictSummary"]["open"], 0)
        for _ in range(2):
            status, info = self.request("GET", "/v1/info")
            self.assertEqual(status, 200)
            self.assertEqual(info["conflictSummary"], {"open": 1, "resolved": 0, "scheduleRepairs": 0})
        self.assertEqual(self.sync([], cursor=2)[1]["cursor"], 2)

    def test_old_protocol_cannot_append_events(self):
        event = self.event()
        body = json.dumps({"deviceId": event["deviceId"], "cursor": 0, "events": [event]}).encode()
        request = urllib.request.Request(self.base + "/v1/sync", body,
                                         {"Authorization": "Bearer alpha-token", "X-BetterFlash-Protocol": "3"},
                                         method="POST")
        with self.assertRaises(urllib.error.HTTPError) as raised:
            urllib.request.urlopen(request, timeout=5)
        with raised.exception as failure:
            self.assertEqual(failure.code, 426)
            self.assertEqual(json.loads(failure.read())["error"]["code"], "CLIENT_UPGRADE_REQUIRED")
        self.assertEqual(self.sync([])[1]["events"], [])

    def test_wrong_credentials_are_rejected(self):
        status, body = self.sync([], token="wrong")
        self.assertEqual(status, 401)
        self.assertEqual(body["error"]["code"], "UNAUTHORIZED")

    def test_offline_content_edits_report_conflict_but_review_does_not(self):
        first = self.event()
        self.assertEqual(self.sync([first])[0], 200)
        second = self.event("44444444-4444-4444-8444-444444444444")
        second["payload"]["deck"]["id"] = first["payload"]["deck"]["id"]
        second["payload"]["deck"]["name"] = "Edited offline"
        status, response = self.sync([second], token="alpha-token", device=second["deviceId"])
        self.assertEqual(status, 200)
        conflicts = response["contentConflicts"]
        self.assertEqual(len(conflicts), 1)
        self.assertEqual(conflicts[0]["entity"], "deck")
        self.assertEqual(conflicts[0]["id"], first["payload"]["deck"]["id"])
        review = self.event("44444444-4444-4444-8444-444444444444")
        review["type"] = "review.add"
        card_id, review_id = str(uuid4()), str(uuid4())
        variant_id = str(uuid4())
        review["payload"] = {"review": {"id": review_id, "cardId": card_id, "variantId": variant_id,
                                         "deckName": "A deck", "grade": 3, "recallFraction": 1.0,
                                         "responseSeconds": 1.0, "reviewedAt": "2026-01-01T00:00:00Z",
                                         "due": "2026-01-01T00:00:00Z"}, "historyOnly": True}
        status, review_response = self.sync([review], token="alpha-token", device=review["deviceId"])
        self.assertEqual(status, 200)
        self.assertTrue(all(conflict["entity"] == "deck" for conflict in review_response["contentConflicts"]))

    def test_accounts_validation_fails_closed(self):
        root = Path(self.temporary.name)
        cases = [
            {"accounts": [{"id": "not-a-uuid", "tokenSha256": [digest("x")]}]},
            {"accounts": [{"id": "11111111-1111-4111-8111-111111111111", "tokenSha256": ["A" * 64]}]},
            {"accounts": [{"id": "11111111-1111-4111-8111-111111111111", "tokenSha256": [digest("x")]},
                           {"id": "11111111-1111-4111-8111-111111111111", "tokenSha256": [digest("y")]}]},
            {"accounts": [{"id": "11111111-1111-4111-8111-111111111111", "tokenSha256": [digest("x")]},
                           {"id": "22222222-2222-4222-8222-222222222222", "tokenSha256": [digest("x")]}]},
        ]
        for index, document in enumerate(cases):
            path = root / f"invalid-{index}.json"
            path.write_text(json.dumps(document))
            with self.assertRaises(SystemExit):
                main.Accounts(path, root / f"invalid-data-{index}")


if __name__ == "__main__":
    unittest.main()
