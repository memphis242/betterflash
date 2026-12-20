import sqlite3
from contextlib import closing
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from server import main, storage


class StorageTests(unittest.TestCase):
    def test_sqlite_journal_selection(self):
        for version, expected in [((3, 51, 2), 'DELETE'), ((3, 51, 3), 'WAL'),
                                  ((3, 50, 7), 'WAL'), ((3, 44, 6), 'WAL'),
                                  ((3, 44, 5), 'DELETE')]:
            with self.subTest(version=version), patch.object(sqlite3, 'sqlite_version_info', version):
                self.assertEqual(storage.require_sqlite(), expected)
                self.assertEqual(storage.require_sqlite(True), 'WAL')

    def test_missing_and_partial_storage_fail_closed(self):
        with tempfile.TemporaryDirectory() as tmp:
            db, media = Path(tmp) / 'db', Path(tmp) / 'media'
            with self.assertRaisesRegex(SystemExit, 'Expected database'):
                main.Store(db, media, initialize=False)
            media.mkdir()
            with self.assertRaisesRegex(SystemExit, 'Partial storage'):
                main.Store(db, media)
            with closing(sqlite3.connect(db)) as connection, connection:
                connection.execute('CREATE TABLE server_metadata (collection_id TEXT)')
            with self.assertRaisesRegex(SystemExit, 'exactly one'):
                main.Store(db, media, initialize=False)
            with closing(sqlite3.connect(db)) as connection, connection:
                connection.execute("INSERT INTO server_metadata VALUES ('invalid')")
            with self.assertRaisesRegex(SystemExit, 'canonical UUID'):
                main.Store(db, media, initialize=False)
            with closing(sqlite3.connect(db)) as connection, connection:
                connection.execute('DELETE FROM server_metadata')
                connection.execute("INSERT INTO server_metadata VALUES ('11111111-1111-4111-8111-111111111111')")
            with closing(sqlite3.connect(db)) as connection, connection:
                connection.execute("UPDATE server_metadata SET collection_id='AAAAAAAA-AAAA-4AAA-8AAA-AAAAAAAAAAAA'")
            with self.assertRaisesRegex(SystemExit, 'canonical UUID'):
                main.Store(db, media, initialize=False)
            with patch.object(storage, 'UUID', side_effect=TypeError('invalid UUID')):
                with self.assertRaisesRegex(SystemExit, 'canonical UUID'):
                    main.Store(db, media, initialize=False)
            db.write_text('invalid')
            with self.assertRaisesRegex(SystemExit, 'Cannot open existing database'):
                main.Store(db, media, initialize=False)

    def test_readiness_and_identity(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            store = main.Store(root / 'db', root / 'media')
            storage.readiness(store)
            store.collection_id = 'different'
            with self.assertRaisesRegex(ValueError, 'identity'):
                storage.readiness(store)
            (root / 'db').unlink()
            with self.assertRaises(sqlite3.Error):
                storage.readiness(store)

    def test_existing_database_missing_events_or_identity_is_never_recreated(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            store = main.Store(root / 'db', root / 'media')
            with closing(sqlite3.connect(store.path)) as db, db:
                db.execute('DROP TABLE events')
            with self.assertRaisesRegex(SystemExit, 'events'):
                main.Store(store.path, store.media)
            with closing(sqlite3.connect(store.path)) as db, db:
                self.assertIsNone(db.execute("SELECT name FROM sqlite_master WHERE name='events'").fetchone())
                db.execute('DELETE FROM server_metadata')
            with self.assertRaisesRegex(SystemExit, 'exactly one'):
                main.Store(store.path, store.media)

    def test_accounts_preflight_precedes_initialization(self):
        import json
        from uuid import uuid4
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            first, second = str(uuid4()), str(uuid4())
            registry = root / 'accounts.json'
            registry.write_text(json.dumps({'accounts': [{'id': first, 'tokenSha256': []},
                                                         {'id': second, 'tokenSha256': []}]}))
            (root / 'state' / second / 'media').mkdir(parents=True)
            with self.assertRaisesRegex(SystemExit, 'Expected database'):
                main.Accounts(registry, root / 'state')
            self.assertFalse((root / 'state' / first).exists())

    def test_readiness_rolls_back_and_detects_lock(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            store = main.Store(root / 'db', root / 'media')
            storage.readiness(store)
            with closing(sqlite3.connect(store.path)) as db, db:
                self.assertEqual(db.execute('SELECT collection_id FROM server_metadata').fetchone()[0], store.collection_id)
                db.execute('BEGIN IMMEDIATE')
                with self.assertRaises(sqlite3.OperationalError):
                    storage.readiness(store)
                db.rollback()

    def test_cli_initialize_then_serve_and_missing_state(self):
        import sys
        from contextlib import redirect_stdout, redirect_stderr
        from io import StringIO
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            arguments = ['server', '--database', str(root / 'db'), '--media', str(root / 'media')]
            with patch.object(main, 'TOKEN', 'x' * 32), patch.object(main.diagnostics, 'configure'), \
                 patch.object(main.diagnostics, 'record'), redirect_stdout(StringIO()), redirect_stderr(StringIO()):
                with patch.object(sys, 'argv', arguments):
                    with self.assertRaisesRegex(SystemExit, 'Expected database'):
                        main.main()
                with patch.object(sys, 'argv', arguments + ['--initialize-storage']):
                    main.main()
                with patch.object(sys, 'argv', arguments), patch.object(main, 'BoundedHTTPServer') as server:
                    server.return_value.server_port = 12345
                    server.return_value.serve_forever.side_effect = KeyboardInterrupt
                    main.main()
                    server.return_value.server_close.assert_called_once()

    def test_cli_rejects_invalid_options(self):
        import sys
        with patch.object(sys, 'argv', ['server', '--data-dir', '/tmp/state']):
            with self.assertRaisesRegex(SystemExit, 'supplied together'):
                main.main()
        with patch.object(main, 'TOKEN', 'secret'), patch.object(sys, 'argv', ['server', '--data-dir', '/tmp/state', '--accounts-file', '/tmp/accounts']):
            with self.assertRaisesRegex(SystemExit, 'cannot be combined'):
                main.main()
