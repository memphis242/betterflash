import contextlib
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).parents[1]))
import provision


class ProvisionEdgeTests(unittest.TestCase):
    def test_same_destination_rejected_without_writes(self):
        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / 'secret'
            with self.assertRaisesRegex(ValueError, 'different paths'):
                provision.provision(path, path)
            self.assertFalse(path.exists())

    def test_second_publication_failure_rolls_back_first(self):
        with tempfile.TemporaryDirectory() as root:
            accounts = Path(root) / 'accounts'
            token = Path(root) / 'token'
            original_link = provision.os.link
            def link(source, target):
                if target == accounts:
                    raise OSError('injected publication failure')
                return original_link(source, target)
            with mock.patch.object(provision.os, 'link', side_effect=link):
                with self.assertRaisesRegex(OSError, 'injected publication failure'):
                    provision.provision(accounts, token)
            self.assertEqual(list(Path(root).iterdir()), [])

    def test_rollback_failure_reports_paths_and_preserves_evidence(self):
        with tempfile.TemporaryDirectory() as root:
            accounts = Path(root) / 'accounts'
            token = Path(root) / 'token'
            original_link = provision.os.link
            original_unlink = Path.unlink
            def link(source, target):
                if target == accounts:
                    raise OSError('publish failed')
                return original_link(source, target)
            def unlink(path, *args, **kwargs):
                if path == token:
                    raise PermissionError('rollback blocked')
                return original_unlink(path, *args, **kwargs)
            with mock.patch.object(provision.os, 'link', side_effect=link), mock.patch.object(Path, 'unlink', unlink), mock.patch.object(provision, 'sync_directory', side_effect=OSError('sync failed')):
                with self.assertRaisesRegex(OSError, 'publish failed') as caught:
                    provision.provision(accounts, token)
            notes = ' '.join(caught.exception.__notes__)
            self.assertIn(str(token), notes)
            self.assertIn('rollback blocked', notes)
            self.assertIn('sync failed', notes)
            self.assertTrue(token.exists())
            self.assertFalse(accounts.exists())

    def test_rollback_keeps_competing_replacement(self):
        with tempfile.TemporaryDirectory() as root:
            accounts, token = Path(root) / 'accounts', Path(root) / 'token'
            original_link = provision.os.link
            def link(source, target):
                if target == accounts:
                    token.unlink()
                    token.write_text('replacement')
                    raise OSError('publication conflict')
                return original_link(source, target)
            with mock.patch.object(provision.os, 'link', side_effect=link):
                with self.assertRaisesRegex(OSError, 'publication conflict'):
                    provision.provision(accounts, token)
            self.assertEqual(token.read_text(), 'replacement')

    def test_rollback_accepts_already_removed_file(self):
        with tempfile.TemporaryDirectory() as root:
            accounts, token = Path(root) / 'accounts', Path(root) / 'token'
            original_link = provision.os.link
            def link(source, target):
                if target == accounts:
                    token.unlink()
                    raise OSError('publication conflict')
                return original_link(source, target)
            with mock.patch.object(provision.os, 'link', side_effect=link):
                with self.assertRaisesRegex(OSError, 'publication conflict'):
                    provision.provision(accounts, token)
            self.assertFalse(token.exists())

    def test_cli_reports_failure_and_preserves_existing_output(self):
        with tempfile.TemporaryDirectory() as root:
            accounts = Path(root) / 'accounts'
            token = Path(root) / 'token'
            token.write_text('existing')
            with mock.patch.object(sys, 'argv', ['provision', '--accounts-file', str(accounts), '--token-file', str(token)]):
                with self.assertRaisesRegex(SystemExit, 'SYNC_PROVISION'):
                    provision.main()
            self.assertEqual(token.read_text(), 'existing')
            self.assertFalse(accounts.exists())

    def test_cli_success_does_not_print_token(self):
        with tempfile.TemporaryDirectory() as root:
            accounts = Path(root) / 'accounts'
            token = Path(root) / 'token'
            output = io.StringIO()
            with mock.patch.object(sys, 'argv', ['provision', '--accounts-file', str(accounts), '--token-file', str(token)]), contextlib.redirect_stdout(output):
                provision.main()
            self.assertIn('Account created', output.getvalue())
            self.assertNotIn(token.read_text().strip(), output.getvalue())
