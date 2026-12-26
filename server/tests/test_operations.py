"""Exercise offline recovery and transactional account limits."""
from contextlib import closing, redirect_stdout, redirect_stderr
import hashlib
import io
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
from uuid import uuid4

sys.path.insert(0, str(Path(__file__).parents[1]))
import backup
import main
import budget


class Operations(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.source = self.root / "account"
        self.copy = self.root / "copy"
        self.db = self.source / "collection.sqlite3"
        self.media = self.source / "media"
        self.store = main.Store(self.db, self.media)
        self.device = str(uuid4())
        stamp = "2026-11-08T00:00:00Z"
        self.event = dict(id=str(uuid4()), deviceId=self.device, type="deck.upsert", createdAt=stamp,
                          payload=dict(deck=dict(id=str(uuid4()), name="Study", description="", createdAt=stamp)))
        self.push = dict(deviceId=self.device, cursor=0, events=[self.event])
        self.name = hashlib.sha256(b"abc").hexdigest() + ".png"
        self.file = self.media / self.name

    def cli(self, *args):
        old = os.umask(0o077)
        try:
            with patch.object(sys, "argv", ["backup", *map(str, args)]), redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
                backup.run()
        finally:
            os.umask(old)

    def test_restore_preserves_bindings_and_retries(self):
        self.file.write_bytes(b"abc")
        self.store.sync(self.push)
        self.cli("create", self.source, self.copy)
        self.cli("verify", self.copy)
        restored = self.root / "restored"
        self.cli("restore", self.copy, restored)
        reopened = main.Store(restored / self.db.name, restored / "media", initialize=False)
        self.assertEqual(reopened.collection_id, self.store.collection_id)
        self.assertEqual(reopened.sync(self.push)["cursor"], 1)
        self.assertEqual((reopened.media / self.name).read_bytes(), b"abc")
        with self.assertRaises(SystemExit):
            self.cli("restore", self.copy, restored)
        with self.assertRaises(SystemExit):
            self.cli("verify", self.copy, restored)
        (self.copy / "media" / self.name).write_bytes(b"bad")
        with self.assertRaisesRegex(SystemExit, "checksum"):
            self.cli("verify", self.copy)

    def test_incomplete_and_changed_snapshots(self):
        (self.media / "tmp").touch()
        self.file.symlink_to(self.db)
        with self.assertRaisesRegex(ValueError, "attachment"):
            backup.inspect_account(self.source)
        self.file.unlink()
        backup.snapshot(self.source, self.copy)
        (self.copy / "manifest.json").write_text("{}")
        with self.assertRaisesRegex(ValueError, "manifest"):
            backup.verify(self.copy)
        with patch.object(backup, "inspect_account", side_effect=[dict(media={}), dict(database="x", media={}, cursor=1)]):
            with self.assertRaisesRegex(ValueError, "changed"):
                backup.snapshot(self.source, self.root / "other")
        with closing(self.store.connect()) as db:
            db.execute("DELETE FROM server_metadata")
        with self.assertRaisesRegex(ValueError, "identity"):
            backup.inspect_account(self.source)
        with self.assertRaisesRegex(ValueError, "directory"):
            backup.inspect_account(self.root)

    def test_database_limit_rolls_back_and_allows_reads(self):
        self.store.budget.database_limit = 1
        with self.assertRaises(main.ProtocolError) as caught:
            self.store.sync(self.push)
        self.assertEqual(caught.exception.status, 507)
        self.assertEqual(self.store.sync(dict(self.push, events=[]))["cursor"], 0)
        self.store.budget.database_limit = 10**8
        self.assertEqual(self.store.sync(self.push)["cursor"], 1)
        self.store.budget.database_limit = 1
        self.assertEqual(self.store.sync(self.push)["cursor"], 1)

    def test_media_limits_and_failed_publish(self):
        self.file.write_bytes(b"abc")
        limits = budget.StorageBudget(self.media)
        limits.file_limit = 1
        limits.media_limit = 3
        with limits.upload(self.file, 3, main.ProtocolError):
            self.file.write_bytes(b"abc")
        other = self.media / "other"
        for target, size in [(other, 1), (self.file, 4)]:
            with self.assertRaises(main.ProtocolError), limits.upload(target, size, main.ProtocolError):
                self.fail("exceeded limit")
        limits.file_limit = 2
        limits.media_limit = 4
        with self.assertRaises(OSError), limits.upload(other, 1, main.ProtocolError):
            raise OSError("write failed")
        self.assertEqual((limits.files, limits.used), (1, 3))
        with patch.dict(os.environ, BETTERFLASH_SYNC_MEDIA_FILES="0"), self.assertRaises(SystemExit):
            budget.StorageBudget(self.media)

    def test_backup_lock_no_replace_and_durability(self):
        with main.storage.exclusive(self.source), self.assertRaisesRegex(SystemExit, "in use"):
            self.cli("create", self.source, self.copy)
        with patch.object(backup.os, "fsync", side_effect=OSError("disk full")), self.assertRaisesRegex(SystemExit, "disk full"):
            self.cli("create", self.source, self.copy)
        self.assertFalse(self.copy.exists())
        self.copy.mkdir()
        other = self.root / "other"
        other.mkdir()
        with self.assertRaises(FileExistsError):
            backup.publish(other, self.copy)
        self.assertTrue(other.exists())

    def test_failures_preserve_source_and_cursor(self):
        for body in [None, dict(self.push, cursor=True), dict(self.push, collectionId="wrong"),
                     dict(self.push, events=[self.event] * 101)]:
            with self.assertRaises(main.ProtocolError):
                self.store.sync(body)
        with patch.object(main, "MAX_RESPONSE_BYTES", 1), self.assertRaises(main.ProtocolError):
            self.store.sync(self.push)
        self.assertEqual(self.store.sync(dict(self.push, events=[]))["cursor"], 0)
        self.store.sync(self.push)
        with patch.object(main, "event_media", return_value={self.name}), self.assertRaisesRegex(ValueError, "Missing"):
            backup.inspect_account(self.source)
        with closing(self.store.connect()) as db:
            db.execute("UPDATE events SET event_json = 'bad'")
        with self.assertRaises(SystemExit):
            self.cli("create", self.source, self.copy)
        self.assertFalse(self.copy.exists())

    def test_registry_and_service_startup(self):
        import json
        registry = self.root / "registry"
        state = self.root / "state"
        for content in ["{", "[]", '{"accounts":[{}]}']:
            registry.write_text(content)
            with self.assertRaises(SystemExit):
                main.Accounts(registry, state)
        registry.write_text(json.dumps({"accounts": [dict(id=self.device, tokenSha256=[])]}))
        args = ["server", "--accounts-file", str(registry), "--data-dir", str(state)]
        with patch.object(main, "TOKEN", ""), patch.object(sys, "argv", args + ["--initialize-storage"]), \
                patch.object(main.diagnostics, "configure"), patch.object(main.diagnostics, "record"), \
                patch.object(main.Handler, "accounts", None), patch.object(main.Handler, "store", None), \
                redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
            main.main()
            with patch.object(sys, "argv", args), main.storage.exclusive(state / self.device), self.assertRaisesRegex(SystemExit, "in use"):
                main.main()
            with patch.object(sys, "argv", ["server"]), self.assertRaisesRegex(SystemExit, "SYNC_TOKEN"):
                main.main()
            with patch.object(main.diagnostics, "configure", side_effect=RuntimeError("denied")), self.assertRaisesRegex(SystemExit, "SYNC_LOG"):
                main.main()
        self.assertIsNone(main.Accounts(registry, state).authorize("Bearer "))

    def test_media_storage_failures_and_cache(self):
        from media_fixture import png_bytes
        data = png_bytes()
        path = self.media / (hashlib.sha256(data).hexdigest() + ".png")
        path.touch()
        with patch.object(main, "event_media", return_value={path.name}):
            with self.assertRaises(main.ProtocolError):
                self.store.media_sizes(self.event)
            path.write_bytes(data)
            for target in [patch.object(Path, "lstat", side_effect=PermissionError(13, "denied")),
                           patch.object(main.os, "open", side_effect=OSError(5, "io")),
                           patch.object(main.os, "fstat", return_value=self.media.stat())]:
                with target, self.assertRaises(main.ProtocolError):
                    self.store.media_sizes(self.event)
            self.store._validated_media.update(dict.fromkeys(range(256)))
            with patch.object(main, "MEDIA_CACHE_ENTRIES", 256):
                self.assertEqual(self.store.media_sizes(self.event), {path.name: len(data)})
            self.assertEqual(len(self.store._validated_media), 256)

    def test_process_exit_before_commit_preserves_last_acknowledged_event(self):
        import subprocess
        self.store.sync(self.push)
        result = subprocess.run([sys.executable, "-c", """
import os, sqlite3, sys
db = sqlite3.connect(sys.argv[1])
db.execute('BEGIN IMMEDIATE')
db.execute('DELETE FROM events')
os._exit(17)
""", str(self.db)], timeout=10, check=False)
        self.assertEqual(result.returncode, 17)
        reopened = main.Store(self.db, self.media, initialize=False)
        self.assertEqual(reopened.sync(self.push)["cursor"], 1)
        self.assertEqual(reopened.collection_id, self.store.collection_id)

    def test_existing_cycle_and_inconsistent_deletion_are_contained(self):
        with closing(self.store.connect()) as db:
            db.execute("BEGIN IMMEDIATE")
            db.executemany("INSERT INTO deck_parents VALUES(?,?,0)", [("a", "b"), ("b", "a")])
            self.assertTrue(main.Store.deck_would_cycle(db, "other", "a"))
            scopes = {}
            main.Store.mark_deleted(db, "a", scopes)
            self.assertEqual(set(scopes["a"]["decks"]), {"a", "b"})
            self.store.append_card_deletion(db, self.event, str(uuid4()))
            with self.assertRaises(main.ProtocolError):
                self.store.append_card_deletion(db, self.event, str(uuid4()))

    def test_valid_optional_card_and_deck_metadata(self):
        digest = 'a' * 64
        card = dict(id=str(uuid4()), deckId=str(uuid4()), front="Front", back="Back", kind="basic",
                    tags="", pointCount=1, modifiedAt="", narrations={"forward/front": digest + ".wav"},
                    narrationFingerprints={"forward/front": digest})
        self.assertEqual(main.card_keys(card), ["forward"])
        main.validate_deck(dict(self.event["payload"]["deck"], tagVocabulary=["study", "reading"]))

    def test_rollback_when_storage_identity_changes_during_startup(self):
        for values in [[], ["invalid"], [self.device, self.device]]:
            with closing(self.store.connect()) as db:
                db.execute("DELETE FROM server_metadata")
                db.executemany("INSERT INTO server_metadata VALUES(?)", [(value,) for value in values])
            with patch.object(main.storage, "require_existing"), self.assertRaises(main.ProtocolError):
                main.Store(self.db, self.media, initialize=False)
            with closing(self.store.connect()) as db:
                self.assertEqual([row[0] for row in db.execute("SELECT collection_id FROM server_metadata")], values)

    def test_unavailable_journal_mode_is_actionable(self):
        with self.assertRaisesRegex(SystemExit, "journal mode"):
            main.Store(self.db, self.media, initialize=False, journal_mode="UNAVAILABLE")

    def test_batch_deduplication_and_resolution_restore(self):
        import json
        response = self.store.sync(dict(self.push, events=[self.event, self.event]))
        self.assertEqual(response["acceptedIds"], [self.event["id"]])
        self.assertEqual(len(response["events"]), 1)
        source = dict(self.event, payload=dict(self.event["payload"], restore=True))
        with closing(self.store.connect()) as db:
            db.execute("BEGIN IMMEDIATE")
            self.store.append_repairs(db, source, [(self.event["payload"]["deck"], False)])
            raw = db.execute("SELECT event_json FROM events ORDER BY seq DESC LIMIT 1").fetchone()[0]
            self.assertTrue(json.loads(raw)["payload"]["restore"])

    def test_deletion_scope_limits_roll_back(self):
        with closing(self.store.connect()) as db:
            for table, insert in [("card_locations", "INSERT INTO card_locations VALUES(?, 'root', 0)"),
                                  ("deck_parents", "INSERT INTO deck_parents VALUES(?, 'root', 0)")]:
                with self.subTest(table=table):
                    db.execute("BEGIN IMMEDIATE")
                    try:
                        db.executemany(insert, ((str(index),) for index in range(100001)))
                        with self.assertRaises(main.ProtocolError) as caught:
                            self.store.mark_deleted(db, "root", {})
                        self.assertEqual(caught.exception.code, "DELETION_SCOPE_LIMIT")
                    finally:
                        db.rollback()
                    self.assertEqual(db.execute("SELECT count(*) FROM " + table).fetchone()[0], 0)
