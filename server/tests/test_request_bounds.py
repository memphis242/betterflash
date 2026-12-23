"""Bounds on what one request, device or caller can make the server do."""
from contextlib import redirect_stderr
import hashlib
import http.client
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import patch
import warnings
from uuid import uuid4

from PIL import Image

sys.path.insert(0, str(Path(__file__).parents[1]))
import main
from media_fixture import png_bytes

STAMP = "2026-11-08T00:00:00Z"


def deck_event(device, **payload):
    return dict(id=str(uuid4()), deviceId=device, type="deck.upsert", createdAt=STAMP,
                payload=dict(deck=dict(id=str(uuid4()), name="Study", description="", createdAt=STAMP), **payload))


class StoreCase(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        root = Path(temporary.name)
        self.store = main.Store(root / "collection.sqlite3", root / "media")
        self.device = str(uuid4())

    def add(self, index):
        data = png_bytes(index)
        name = hashlib.sha256(data).hexdigest() + ".png"
        (self.store.media / name).write_bytes(data)
        return name

    def rejected(self, call, *args, **kwargs):
        with self.assertRaises(main.ProtocolError) as raised:
            call(*args, **kwargs)
        return raised.exception.status, raised.exception.code


class EventAuthorship(StoreCase):
    def test_server_identity_is_reserved(self):
        server = self.store.collection_id
        body = dict(deviceId=server, cursor=0, events=[deck_event(server)])
        self.assertEqual(self.rejected(self.store.sync, body), (400, "INVALID_REQUEST"))
        self.assertEqual(self.store.sync(dict(deviceId=self.device, cursor=0, events=[]))["events"], [])

    def test_clients_cannot_author_repairs(self):
        repair = deck_event(self.device, resolvedEventId=str(uuid4()))
        main.validate_event(repair, self.device)  # the shape of the server's own repairs
        body = dict(deviceId=self.device, cursor=0, events=[repair])
        self.assertEqual(self.rejected(self.store.sync, body), (400, "INVALID_EVENT"))
        self.assertEqual(self.store.sync(dict(deviceId=self.device, cursor=0, events=[]))["events"], [])

    def test_undefined_fields_are_rejected(self):
        envelope, payload = deck_event(self.device), deck_event(self.device, reset=True)
        envelope["note"] = "undefined"
        for event in (envelope, payload, deck_event(self.device, note="undefined")):
            with self.subTest(fields=sorted(event) + sorted(event["payload"])):
                self.assertEqual(self.rejected(main.validate_event, event, self.device), (400, "INVALID_EVENT"))


class AttachmentChecks(StoreCase):
    def setUp(self):
        super().setUp()
        self.event = deck_event(self.device)

    def sizes(self, names, deadline=None):
        with patch.object(main, "event_media", return_value=set(names)):
            return self.store.media_sizes(self.event, deadline)

    def test_limits_apply_before_any_attachment_is_read(self):
        names = [self.add(index) for index in range(main.PAGE_MEDIA_COUNT + 1)]
        with patch.object(main, "valid_media_bytes") as decoded:
            with patch.object(main, "event_media", return_value=set(names)):
                self.assertEqual(self.rejected(self.store.media_sizes, self.event), (413, "MEDIA_EVENT_LIMIT"))
            with patch.object(main, "event_media", return_value=set(names[:2])), patch.object(main, "PAGE_MEDIA_LIMIT", 1):
                self.assertEqual(self.rejected(self.store.media_sizes, self.event), (413, "MEDIA_EVENT_LIMIT"))
        decoded.assert_not_called()
        self.assertEqual(len(self.store._validated_media), 0)

    def test_deadline_stops_checking_and_keeps_progress(self):
        names = [self.add(index) for index in range(3)]
        clock = [0.0]

        def decode(_name, _data):
            clock[0] += 10
            return True

        with patch.object(main.time, "monotonic", side_effect=lambda: clock[0]), \
                patch.object(main, "valid_media_bytes", side_effect=decode) as decoded:
            with patch.object(main, "event_media", return_value=set(names)):
                self.assertEqual(self.rejected(self.store.media_sizes, self.event, 15), (503, "REQUEST_TIMEOUT"))
            self.assertEqual(decoded.call_count, 2)
            self.assertEqual(len(self.sizes(names)), 3)
            self.assertEqual(decoded.call_count, 3)

    def test_checked_attachments_are_remembered_least_recently_used(self):
        first, second, third = (self.add(index) for index in range(3))
        with patch.object(main, "MEDIA_CACHE_ENTRIES", 2):
            for name in (first, second, first, third):
                self.sizes([name])
        self.assertEqual(list(self.store._validated_media), [first, third])

    def test_busy_decoders_answer_retry(self):
        data = png_bytes()
        name = hashlib.sha256(data).hexdigest() + ".png"
        with main.decode_slot(self.store._decode_slots, None), main.decode_slot(self.store._decode_slots, None):
            self.assertEqual(self.rejected(self.store.valid_media, name, data, time.monotonic()), (503, "SERVER_BUSY"))
        self.assertTrue(self.store.valid_media(name, data, time.monotonic() + 5))
        self.assertFalse(self.store.valid_media("0" * 64 + ".png", data))
        narration = b"not a recording"
        self.assertFalse(self.store.valid_media(hashlib.sha256(narration).hexdigest() + ".wav", narration))

    def test_only_the_named_decoder_parses_an_image(self):
        data = png_bytes()
        with patch.object(main.Image, "open", wraps=Image.open) as opened:
            self.assertTrue(main.valid_media_bytes("0" * 64 + ".png", data))
            self.assertFalse(main.valid_media_bytes("0" * 64 + ".gif", data))
        self.assertEqual([call.kwargs["formats"] for call in opened.call_args_list], [("PNG",), ("PNG",), ("GIF",)])

    def test_metadata_warnings_from_the_decoder_are_not_printed(self):
        # A JPEG whose EXIF directory names tags that lie outside the data.
        plain = io.BytesIO()
        Image.new("L", (1, 1)).save(plain, "JPEG")
        entries = b"".join((0xC000 + index).to_bytes(2, "little") + (7).to_bytes(2, "little")
                           + (60000).to_bytes(4, "little") + (8).to_bytes(4, "little") for index in range(3))
        exif = b"Exif\0\0II*\0" + (8).to_bytes(4, "little") + (3).to_bytes(2, "little") + entries + bytes(4)
        data = plain.getvalue()[:2] + b"\xff\xe1" + (len(exif) + 2).to_bytes(2, "big") + exif + plain.getvalue()[2:]
        with warnings.catch_warnings(record=True) as raised:
            warnings.simplefilter("always")
            Image.open(io.BytesIO(data)).close()
        self.assertTrue(any(issubclass(warning.category, UserWarning) for warning in raised),
                        "this file no longer makes Pillow warn, so it proves nothing")
        printed = io.StringIO()
        # A test runner may put filters of its own ahead of the server's.
        with warnings.catch_warnings(), redirect_stderr(printed):
            main.filter_decoder_warnings()
            self.assertTrue(main.valid_media_bytes("a.jpg", data))
        self.assertEqual(printed.getvalue(), "")

    def test_upload_checks_attachments_before_the_write_lock(self):
        name = self.add(0)
        order = []
        check, connect = self.store.check_stored_media, self.store.connect
        body = dict(deviceId=self.device, cursor=0, events=[self.event])
        with patch.object(main, "event_media", return_value={name}), \
                patch.object(self.store, "check_stored_media", side_effect=lambda *args: order.append("check") or check(*args)), \
                patch.object(self.store, "connect", side_effect=lambda: order.append("connect") or connect()):
            self.assertEqual(self.store.sync(body)["acceptedIds"], [self.event["id"]])
        self.assertEqual(order, ["check", "connect"])

    def test_upload_reports_attachment_errors_from_the_transaction(self):
        body = dict(deviceId=self.device, cursor=0, events=[self.event])
        with patch.object(main, "event_media", return_value={"0" * 64 + ".png"}):
            self.assertEqual(self.rejected(self.store.sync, body), (422, "MEDIA_MISSING"))
        name = self.add(0)
        with patch.object(main, "event_media", return_value={name}), patch.object(self.store, "connect") as connect:
            self.assertEqual(self.rejected(self.store.sync, body, time.monotonic() - 1), (503, "REQUEST_TIMEOUT"))
        connect.assert_not_called()


class ProxyBoundary(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        root = Path(temporary.name)
        registry = root / "accounts.json"
        self.digest = hashlib.sha256(b"alpha").hexdigest()
        registry.write_text(json.dumps({"accounts": [{"id": "11111111-1111-4111-8111-111111111111", "tokenSha256": [self.digest]}]}))
        handler = type("BoundaryHandler", (main.Handler,), {})
        handler.accounts = main.Accounts(registry, root / "state")
        self.store = handler.accounts.authorize("Bearer alpha")
        self.server = main.BoundedHTTPServer(("127.0.0.1", 0), handler)
        thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        thread.start()
        self.addCleanup(thread.join, 5)
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)

    def request(self, method, target, token="alpha", **headers):
        connection = http.client.HTTPConnection("127.0.0.1", self.server.server_port, timeout=5)
        try:
            # The client library would refuse to derive a Host header from an invalid target.
            connection.putrequest(method, target, skip_host=True)
            connection.putheader("Host", "localhost")
            connection.putheader("Authorization", "Bearer " + token)
            connection.putheader("Content-Length", "0")
            for name, value in headers.items():
                connection.putheader(name.replace("_", "-"), value)
            connection.endheaders()
            response = connection.getresponse()
            body = response.read()
            return response.status, json.loads(body) if body else None
        finally:
            connection.close()

    def test_authorize_answers_from_the_token_alone(self):
        self.assertEqual(self.request("GET", "/v1/authorize"), (200, {"ok": True}))
        self.assertEqual(self.request("HEAD", "/v1/authorize"), (200, None))
        self.assertEqual(self.request("GET", "/v1/authorize", token="wrong")[0], 401)
        for _ in range(main.ACCOUNT_WORKERS):
            self.assertTrue(self.store.request_slots.acquire(blocking=False))
            self.addCleanup(self.store.request_slots.release)
        self.assertEqual(self.request("GET", "/v1/info")[0], 429)
        self.assertEqual(self.request("GET", "/v1/authorize")[0], 200)

    def test_unparsable_target_is_a_client_error(self):
        for method in ("GET", "PUT", "POST"):
            with self.subTest(method=method):
                status, body = self.request(method, "http://[x/")
                self.assertEqual((status, body["error"]["code"]), (400, "INVALID_REQUEST"))

    def test_failures_name_the_client_and_the_token(self):
        with patch.object(main.diagnostics, "record_limited") as limited:
            self.assertEqual(self.request("GET", "/v1/info", token="wrong", X_Forwarded_For="203.0.113.9, 100.64.0.7")[0], 401)
            self.assertEqual(self.request("GET", "/v1/info", token="wrong", X_Forwarded_For="not an address")[0], 401)
            self.assertEqual(self.request("PUT", "/v1/media/" + "0" * 64 + ".png", X_BetterFlash_Collection=str(uuid4()))[0], 409)
        forwarded, unparsed, known = (call for call in limited.call_args_list)
        self.assertEqual(forwarded.args[2], ("100.64.0.7", "UNAUTHORIZED"))
        self.assertEqual((forwarded.kwargs["client"], "token" in forwarded.kwargs), ("100.64.0.7", False))
        self.assertEqual(unparsed.kwargs["client"], "127.0.0.1")
        self.assertEqual((known.kwargs["code"], known.kwargs["token"]), ("COLLECTION_MISMATCH", self.digest[:12]))


class TemporaryFiles(unittest.TestCase):
    def test_sqlite_temporary_directory_is_created_or_refused(self):
        with tempfile.TemporaryDirectory() as root:
            target = Path(root) / "tmp"
            with patch.dict(os.environ, {"SQLITE_TMPDIR": str(target)}):
                self.assertEqual(main.storage.require_temporary_directory(), target)
                self.assertEqual(target.stat().st_mode & 0o777, 0o700)
                target.chmod(0o755)
                with self.assertRaises(ValueError):
                    main.storage.require_temporary_directory()
                target.rmdir()
                target.write_text("")
                with self.assertRaises(OSError):
                    main.storage.require_temporary_directory()
        with patch.dict(os.environ, {"SQLITE_TMPDIR": ""}):
            self.assertIsNone(main.storage.require_temporary_directory())
        self.addCleanup(os.umask, os.umask(0o077))
        with patch.dict(os.environ, {"SQLITE_TMPDIR": "relative"}), patch.object(sys, "argv", ["server"]), \
                redirect_stderr(io.StringIO()), self.assertRaisesRegex(SystemExit, "SYNC_SQLITE_TMPDIR"):
            main.main()


if __name__ == "__main__":
    unittest.main()
