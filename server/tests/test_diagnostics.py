import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
from server import diagnostics


class DiagnosticTests(unittest.TestCase):
    def test_private_logs_rotate_and_exclude_unprovided_secrets(self):
        with tempfile.TemporaryDirectory() as root, patch.dict(os.environ, {'BETTERFLASH_SYNC_LOG_MAX_BYTES': '4096', 'BETTERFLASH_SYNC_LOG_BACKUPS': '2'}, clear=True):
            diagnostics.configure(root)
            for index in range(110):
                diagnostics.record(40, 'failed', request_id=str(index), errno=28)
            path = Path(root) / 'logs' / 'sync.log'
            self.assertEqual(path.stat().st_mode & 0o777, 0o600)
            self.assertTrue((path.parent / 'sync.log.1').exists())
            self.assertLessEqual(len(list(path.parent.iterdir())), 3)
            self.assertEqual(json.loads(path.read_text().splitlines()[-1])['errno'], 28)

    def test_invalid_configuration_and_safe_cause(self):
        with tempfile.TemporaryDirectory() as root, patch.dict(os.environ, {'BETTERFLASH_SYNC_LOG_LEVEL': 'invalid'}, clear=True):
            with self.assertRaises(ValueError):
                diagnostics.configure(root)
        self.assertNotIn('secret', str(diagnostics.cause(OSError(5, 'secret'))))

    def test_limits_disabled_logging_and_failed_io(self):
        for option, value in [('BETTERFLASH_SYNC_LOG_MAX_BYTES', '1'),
                              ('BETTERFLASH_SYNC_LOG_BACKUPS', '0'),
                              ('BETTERFLASH_SYNC_LOG_RETAIN_DAYS', '0')]:
            with tempfile.TemporaryDirectory() as root, patch.dict(os.environ, {option: value}, clear=True):
                with self.assertRaises(ValueError):
                    diagnostics.configure(root)
        with tempfile.TemporaryDirectory() as root, patch.dict(os.environ, {}, clear=True):
            with patch('server.diagnostics.os.open', side_effect=PermissionError(13, 'denied')):
                with self.assertRaisesRegex(RuntimeError, 'Cannot initialize sync log'):
                    diagnostics.configure(root)
            diagnostics.configure(root)
            diagnostics.record(10, 'ignored')
            with patch('server.diagnostics.os.open', side_effect=OSError(28, 'full')), patch('sys.stderr') as error:
                diagnostics.record(40, 'failure')
                self.assertTrue(error.write.called)

    def test_expired_archive_removed(self):
        with tempfile.TemporaryDirectory() as root, patch.dict(os.environ, {}, clear=True):
            diagnostics.configure(root)
            archived = Path(root) / 'logs' / 'sync.log.1'
            archived.write_text('old')
            os.utime(archived, (1, 1))
            diagnostics.record(40, 'new')
            self.assertFalse(archived.exists())

    def test_refuse_shared_directory_without_changing_permissions(self):
        with tempfile.TemporaryDirectory() as root, patch.dict(os.environ, {}, clear=True):
            path = Path(root) / 'logs'
            path.mkdir()
            path.chmod(0o755)
            with self.assertRaisesRegex(RuntimeError, '0700'):
                diagnostics.configure(root)
            self.assertEqual(path.stat().st_mode & 0o777, 0o755)
