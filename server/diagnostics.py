"""Bounded private operational diagnostics without request bodies or credentials."""
from collections import OrderedDict
import datetime
import json
import os
from pathlib import Path
import sys
import threading
import time

_lock = threading.Lock()
_context = threading.local()
_directory = None
_level = 30
_max_bytes = 4 * 1024 * 1024
_backups = 14
_retain_days = 14
# record_limited keeps this many records for one key in each window.
REPEAT_LIMIT = 5
REPEAT_SECONDS = 60.0
REPEAT_KEYS = 1024
_repeat_lock = threading.Lock()
_repeats = OrderedDict()


def configure(data_dir):
    global _directory, _level, _max_bytes, _backups, _retain_days
    _directory = Path(os.environ.get('BETTERFLASH_SYNC_LOG_DIR', str(Path(data_dir) / 'logs')))
    levels = {'DEBUG': 10, 'INFO': 20, 'WARNING': 30, 'ERROR': 40}
    name = os.environ.get('BETTERFLASH_SYNC_LOG_LEVEL', 'WARNING').upper()
    if name not in levels:
        raise ValueError('BETTERFLASH_SYNC_LOG_LEVEL must be DEBUG, INFO, WARNING or ERROR')
    _level = levels[name]
    _max_bytes = int(os.environ.get('BETTERFLASH_SYNC_LOG_MAX_BYTES', str(4 * 1024 * 1024)))
    _backups = int(os.environ.get('BETTERFLASH_SYNC_LOG_BACKUPS', '14'))
    _retain_days = int(os.environ.get('BETTERFLASH_SYNC_LOG_RETAIN_DAYS', '14'))
    if not 1 <= _retain_days <= 365:
        raise ValueError('Log retention must be 1..365 days')
    if not 4096 <= _max_bytes <= 1024 * 1024 * 1024 or not 1 <= _backups <= 365:
        raise ValueError('Log size must be 4096..1073741824 bytes and backups 1..365')
    try:
        _directory.mkdir(mode=0o700, parents=True, exist_ok=True)
        if _directory.is_symlink() or _directory.stat().st_mode & 0o077:
            raise PermissionError(f"Use a dedicated private directory with mode 0700: {_directory}")
        fd = os.open(_directory / 'sync.log', os.O_WRONLY | os.O_APPEND | os.O_CREAT | os.O_NOFOLLOW, 0o600)
        try:
            os.fchmod(fd, 0o600)
        finally:
            os.close(fd)
    except OSError as failure:
        raise RuntimeError(f'Cannot initialize sync log at {_directory}: {failure}') from failure


def record(level, event, **fields):
    if _directory is None or level < _level:
        return
    now = datetime.datetime.now(datetime.timezone.utc)
    if 'request_id' not in fields and getattr(_context, 'request_id', None):
        fields['request_id'] = _context.request_id
    payload = {'time': now.isoformat(timespec='milliseconds'), 'level': level,
               'event': event, **fields}
    encoded = (json.dumps(payload, ensure_ascii=True, separators=(',', ':')) + '\n').encode()
    with _lock:
        path = _directory / 'sync.log'
        try:
            for index in range(1, _backups + 1):
                archived = _directory / f'sync.log.{index}'
                if archived.exists() and now.timestamp() - archived.stat().st_mtime > _retain_days * 86400:
                    archived.unlink()
            if path.exists() and (path.stat().st_size + len(encoded) > _max_bytes or
                                  datetime.datetime.fromtimestamp(path.stat().st_mtime, datetime.timezone.utc).date() != now.date()):
                for index in range(_backups - 1, 0, -1):
                    old = _directory / f'sync.log.{index}'
                    if old.exists():
                        os.replace(old, _directory / f'sync.log.{index + 1}')
                os.replace(path, _directory / 'sync.log.1')
            fd = os.open(path, os.O_WRONLY | os.O_APPEND | os.O_CREAT | os.O_NOFOLLOW, 0o600)
            with os.fdopen(fd, 'ab') as output:
                output.write(encoded)
        except OSError as failure:
            print(f'SYNC_LOG: Cannot write {path}: {failure}', file=sys.stderr, flush=True)


def record_limited(level, event, key, **fields):
    """Record an event that one key may repeat, keeping REPEAT_LIMIT of them per window.

    The record that reaches the limit carries limited=True, so the log shows
    that dropping began. The first record of a later window carries the number
    dropped as suppressed. A caller that repeats one failure therefore cannot
    rotate older records out of the bounded log.
    """
    if _directory is None or level < _level:
        return
    now = time.monotonic()
    with _repeat_lock:
        started, count, dropped = _repeats.get(key, (now, 0, 0))
        if now - started >= REPEAT_SECONDS:
            started, count = now, 0
        count += 1
        keep = count <= REPEAT_LIMIT
        _repeats[key] = (started, count, 0 if keep else dropped + 1)
        _repeats.move_to_end(key)
        while len(_repeats) > REPEAT_KEYS:
            _repeats.popitem(last=False)
    if not keep:
        return
    if dropped:
        fields["suppressed"] = dropped
    if count == REPEAT_LIMIT:
        fields["limited"] = True
    record(level, event, **fields)


def cause(failure):
    # Error messages can contain input or secrets. Codes retain useful evidence.
    return {'exception': type(failure).__name__, 'errno': getattr(failure, 'errno', None),
            'sqlite_code': getattr(failure, 'sqlite_errorname', None)}


def set_request_id(value):
    _context.request_id = value
