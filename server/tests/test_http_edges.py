import errno
import hashlib
import json
from pathlib import Path
import sqlite3
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import patch
import urllib.error
import urllib.request
from uuid import uuid4

sys.path.insert(0, str(Path(__file__).parents[1]))
import main
from media_fixture import png_bytes

TOKEN = 'test-token-' + 'x' * 32


class HttpEdges(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        main.TOKEN = TOKEN
        handler = type('EdgeHandler', (main.Handler,), {})
        handler.accounts = None
        handler.store = main.Store(Path(self.temp.name) / 'db', Path(self.temp.name) / 'media')
        self.store = handler.store
        self.server = main.BoundedHTTPServer(('127.0.0.1', 0), handler)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.base = f'http://127.0.0.1:{self.server.server_port}'

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join()
        self.temp.cleanup()

    def request(self, method, route, data=None):
        headers = {'Authorization': 'Bearer ' + TOKEN, 'X-BetterFlash-Protocol': '5',
                   'X-BetterFlash-Collection': self.store.collection_id}
        request = urllib.request.Request(self.base + route, data=data, headers=headers, method=method)
        try:
            response = urllib.request.urlopen(request, timeout=5)
        except urllib.error.HTTPError as failure:
            response = failure
        with response:
            return response.status, response.headers, response.read()

    def test_storage_failures_preserve_specific_code_and_correlation(self):
        payload = json.dumps({'deviceId': str(uuid4()), 'cursor': 0, 'events': []}).encode()
        for failure, expected in [(OSError(errno.ENOSPC, 'secret'), 'STORAGE_FULL'),
                                  (sqlite3.OperationalError('secret'), 'STORAGE_ERROR')]:
            with self.subTest(expected=expected), patch.object(self.store, 'sync', side_effect=failure):
                status, headers, body = self.request('POST', '/v1/sync', payload)
                error = json.loads(body)['error']
                self.assertEqual((status, error['code']), (507 if expected == 'STORAGE_FULL' else 500, expected))
                self.assertEqual(headers['X-Request-ID'], error['requestId'])
                self.assertNotIn('secret', body.decode())

    def test_media_storage_error_and_missing_media_are_distinct(self):
        route = '/v1/media/' + 'a' * 64 + '.png'
        status, _, _ = self.request('GET', route)
        self.assertEqual(status, 404)
        original = main.os.open
        def denied(path, *args, **kwargs):
            if str(path).endswith('a' * 64 + '.png'):
                raise PermissionError(errno.EACCES, 'denied')
            return original(path, *args, **kwargs)
        with patch.object(main.os, 'open', side_effect=denied):
            status, _, body = self.request('GET', route)
        self.assertEqual((status, json.loads(body)['error']['code']), (500, 'MEDIA_STORAGE'))

    def test_media_write_failure_reports_error(self):
        data = png_bytes()
        route = '/v1/media/' + hashlib.sha256(data).hexdigest() + '.png'
        with patch.object(main.tempfile, 'NamedTemporaryFile', side_effect=OSError(errno.ENOSPC, 'full')):
            status, _, body = self.request('PUT', route, data)
        self.assertEqual((status, json.loads(body)['error']['code']), (507, 'STORAGE_FULL'))

    def test_account_saturation_explains_retry(self):
        for _ in range(main.ACCOUNT_WORKERS):
            self.store.request_slots.acquire()
        try:
            status, headers, body = self.request('GET', '/v1/info')
            self.assertEqual((status, json.loads(body)['error']['code']), (429, 'ACCOUNT_BUSY'))
            self.assertEqual(headers['Retry-After'], '5')
        finally:
            for _ in range(main.ACCOUNT_WORKERS):
                self.store.request_slots.release()

    def test_global_saturation_explains_retry(self):
        for _ in range(main.MAX_WORKERS):
            self.server.worker_slots.acquire()
        try:
            status, headers, body = self.request('GET', '/health')
            self.assertEqual((status, json.loads(body)['error']['code']), (503, 'SERVER_BUSY'))
            self.assertEqual(headers['Retry-After'], '5')
        finally:
            for _ in range(main.MAX_WORKERS):
                self.server.worker_slots.release()

    def test_invalid_request_bodies(self):
        from io import BytesIO
        handler = object.__new__(main.Handler)
        cases = [({'Transfer-Encoding': 'chunked'}, BytesIO(), 'BODY_ENCODING'),
                 ({'Content-Length': 'oops'}, BytesIO(), 'BODY_LENGTH'),
                 ({'Content-Length': '9'}, BytesIO(), 'BODY_LIMIT'),
                 ({'Content-Length': '3'}, BytesIO(b'a'), 'BODY_INCOMPLETE')]
        for headers, stream, expected in cases:
            with self.subTest(expected=expected):
                handler.headers, handler.rfile = headers, stream
                with self.assertRaises(main.ProtocolError) as caught:
                    handler.read_body(4)
                self.assertEqual(caught.exception.code, expected)
        handler.headers = {'Content-Length': '1'}
        with patch.object(handler, 'rfile', create=True) as stream:
            stream.read.side_effect = TimeoutError()
            with self.assertRaises(main.ProtocolError) as caught:
                handler.read_body(4)
            self.assertEqual(caught.exception.code, 'BODY_TIMEOUT')

    def test_ready_failure_and_head(self):
        status, _, body = self.request('HEAD', '/health')
        self.assertEqual((status, body), (200, b''))
        with patch.object(main.storage, 'readiness', side_effect=OSError(errno.EIO, 'bad')):
            status, headers, body = self.request('GET', '/ready')
        self.assertEqual((status, json.loads(body)['error']['code']), (503, 'STORAGE_UNAVAILABLE'))
        self.assertEqual(headers['Retry-After'], '5')

    def test_health_names_the_running_release(self):
        status, _, body = self.request('GET', '/health')
        self.assertEqual((status, json.loads(body)), (200, {'ok': True, 'tag': None, 'commit': None}))
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'RELEASE'
            path.write_text('id=x\ncommit=abc\ntag=deploy-1\ncaddy_patched=a=b\n', encoding='utf-8')
            release = main.read_release(path)
            path.write_text('commit=abc\ntag=\n', encoding='utf-8')
            self.assertEqual(dict(main.read_release(path)), {'tag': None, 'commit': 'abc'})
        with patch.object(main, 'RELEASE', release):
            _, _, body = self.request('GET', '/health')
        self.assertEqual(json.loads(body), {'ok': True, 'tag': 'deploy-1', 'commit': 'abc'})

    def test_readiness_success_and_invalid_media_size(self):
        status, _, _ = self.request('GET', '/ready')
        self.assertEqual(status, 200)
        filename = 'f' * 64 + '.png'
        (self.store.media / filename).touch()
        status, _, body = self.request('GET', '/v1/media/' + filename)
        self.assertEqual((status, json.loads(body)['error']['code']), (413, 'MEDIA_SIZE'))

    def test_disconnect_and_server_scheduling_failure_release_resources(self):
        from unittest.mock import Mock
        handler = object.__new__(main.Handler)
        handler.connection = Mock()
        handler.connection.shutdown.side_effect = OSError(errno.ENOTCONN, 'closed')
        handler.expire_request()
        request = Mock()
        self.server.worker_slots.acquire = Mock(return_value=False)
        request.settimeout.side_effect = OSError(errno.EPIPE, 'closed')
        self.server.process_request(request, ('127.0.0.1', 1))
        request.close.assert_called_once()

    def test_unauthorized_requests_and_correlated_log(self):
        import os
        with patch.object(main, 'TOKEN', ''):
            for method, path in [('GET', '/ready'), ('PUT', '/v1/media/' + 'a' * 64 + '.png')]:
                self.assertEqual(self.request(method, path)[0], 503)
        with patch.dict(os.environ, {'BETTERFLASH_SYNC_LOG_LEVEL': 'INFO'}), \
                patch.object(main.diagnostics, '_directory', None), patch.object(main.diagnostics, '_level', 30):
            main.diagnostics.configure(self.temp.name)
            with patch.object(main.storage, 'readiness', side_effect=OSError(errno.EIO, TOKEN)):
                _, headers, _ = self.request('GET', '/ready')
            raw = (Path(self.temp.name) / 'logs' / 'sync.log').read_text()
            self.assertNotIn(TOKEN, raw)
            rows = [json.loads(line) for line in raw.splitlines()]
            self.assertTrue(any(row.get('errno') == errno.EIO and row['request_id'] == headers['X-Request-ID'] for row in rows))

    def test_failed_publication_leaves_no_files_and_retry_works(self):
        data = png_bytes()
        route = '/v1/media/' + hashlib.sha256(data).hexdigest() + '.png'
        with patch.object(main.os, 'replace', side_effect=OSError(errno.EIO, 'io')):
            self.assertEqual(self.request('PUT', route, data)[0], 500)
        # The answer goes out just before the handler removes its staged file.
        deadline = time.monotonic() + 5
        while list(self.store.media.iterdir()) and time.monotonic() < deadline:
            time.sleep(0.01)
        self.assertEqual(list(self.store.media.iterdir()), [])
        self.assertEqual(self.request('PUT', route, data)[0], 201)
        self.assertEqual(self.request('GET', route)[2], data)

    def test_thread_start_failure_releases_slot(self):
        from unittest.mock import Mock
        with patch.object(main.ThreadingHTTPServer, 'process_request', side_effect=RuntimeError('thread limit')), self.assertRaises(RuntimeError):
            self.server.process_request(Mock(), ('127.0.0.1', 1))
        for _ in range(main.MAX_WORKERS):
            self.assertTrue(self.server.worker_slots.acquire(blocking=False))

    def test_reject_nonfinite_numbers_and_wrong_collection(self):
        self.assertEqual(self.request('POST', '/v1/sync', b'{"cursor": NaN}')[0], 400)
        with patch.object(self.store, 'collection_id', 'different'):
            request = urllib.request.Request(self.base + '/v1/media/' + 'a' * 64 + '.png',
                headers={'Authorization': 'Bearer ' + TOKEN, 'X-BetterFlash-Collection': 'wrong'})
            with self.assertRaises(urllib.error.HTTPError) as caught:
                urllib.request.urlopen(request, timeout=5)
            with caught.exception as response:
                self.assertEqual(response.code, 409)

    def test_unexpected_failure_is_correlated_without_private_text(self):
        import http.client
        with patch.object(main.diagnostics, 'record') as record, patch.object(self.store, 'sync', side_effect=RuntimeError(TOKEN)):
            with self.assertRaises(http.client.RemoteDisconnected):
                self.request('POST', '/v1/sync', b'{}')
            self.assertTrue(any('request_exception' in call.args for call in record.call_args_list))
            self.assertNotIn(TOKEN, str(record.call_args_list))

    def test_fallback_reports_handler_startup_error(self):
        with patch.object(main.diagnostics, 'record') as record:
            try:
                raise OSError(errno.EMFILE, TOKEN)
            except OSError:
                self.server.handle_error(None, None)
            self.assertEqual(record.call_args.kwargs['errno'], errno.EMFILE)
            self.assertNotIn(TOKEN, str(record.call_args))
