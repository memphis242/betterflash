"""Storage admission and readiness checks for the sync service."""

from contextlib import closing, contextmanager
import fcntl
from pathlib import Path
import os
import sqlite3
import stat
import tempfile
from uuid import UUID, uuid4


def append_master_change(database, change, canonical):
    """Append a validated change object to the account's master ledger."""
    assert database.in_transaction
    result = database.execute("INSERT INTO events(event_id,device_id,event_json,created_at) VALUES(?,?,?,?)",
                              (change["id"], change["deviceId"], canonical, change["createdAt"]))
    assert result.lastrowid is not None
    return result.lastrowid


def require_sqlite(verified_backport=False):
    version = sqlite3.sqlite_version_info
    fixed = (version >= (3, 51, 3) or (version[:2] == (3, 50) and version >= (3, 50, 7))
             or (version[:2] == (3, 44) and version >= (3, 44, 6)) or verified_backport)
    return "WAL" if fixed else "DELETE"


def require_temporary_directory():
    """Make the directory SQLITE_TMPDIR names usable, and return it.

    SQLite silently writes its temporary files to /var/tmp when that directory
    is missing or not writable. A deployment that sets the variable chose where
    such files may land (on an encrypted volume, say), so a directory that
    cannot be used is an error. Unset, SQLite keeps its own default.
    """
    configured = os.environ.get("SQLITE_TMPDIR")
    if not configured:
        return None
    directory = Path(configured)
    if not directory.is_absolute():
        raise ValueError(f"SQLITE_TMPDIR must be an absolute path, not {configured}")
    directory.mkdir(mode=0o700, exist_ok=True)
    metadata = directory.lstat()
    if not stat.S_ISDIR(metadata.st_mode) or metadata.st_mode & 0o077 or not os.access(directory, os.W_OK | os.X_OK):
        raise ValueError(f"SQLITE_TMPDIR {directory} must be a private writable directory (mode 0700), not a link")
    return directory


def require_existing(path, media):
    path, media = Path(path), Path(media)
    if not path.is_file() or not media.is_dir():
        raise SystemExit(f"SYNC_STORAGE: Expected database {path} and media directory {media}. "
                         "Restore the complete account storage, or explicitly initialize a new account.")
    try:
        with closing(sqlite3.connect(path.resolve().as_uri() + '?mode=rw', uri=True, timeout=2)) as db:
            rows = db.execute('SELECT collection_id FROM server_metadata').fetchall()
            if len(rows) != 1:
                raise ValueError('expected exactly one collection identity')
            identity = rows[0][0]
            try:
                if not isinstance(identity, str) or str(UUID(identity)) != identity:
                    raise ValueError('collection identity is not a canonical UUID')
            except (ValueError, TypeError, AttributeError) as error:
                raise ValueError('collection identity is not a canonical UUID') from error
            db.execute('SELECT seq,event_id,device_id,event_json,created_at FROM events LIMIT 1').fetchone()
    except (sqlite3.Error, OSError, ValueError) as error:
        raise SystemExit(f"SYNC_STORAGE: Cannot open existing database {path}: {error}. Preserve and restore the account storage.") from error


def readiness(store):
    """Check a bounded read and actual media filesystem write for one account."""
    with closing(sqlite3.connect(Path(store.path).resolve().as_uri() + '?mode=rw', uri=True, timeout=1)) as db:
        db.execute('BEGIN IMMEDIATE')
        row = db.execute('SELECT collection_id FROM server_metadata').fetchone()
        if row is None or row[0] != store.collection_id:
            db.rollback()
            raise ValueError('collection identity does not match the running server')
        try:
            db.execute('UPDATE server_metadata SET collection_id = ?', (str(uuid4()),))
        finally:
            db.rollback()
    with tempfile.TemporaryFile(dir=store.media) as output:
        output.write(b'check')
        output.flush()
        os.fsync(output.fileno())

@contextmanager
def exclusive(root):
    """Serialize service ownership and offline copies on local Linux storage."""
    descriptor = os.open(root, os.O_DIRECTORY | os.O_RDONLY | os.O_NOFOLLOW)
    try:
        try:
            fcntl.flock(descriptor, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError as failure:
            raise OSError(f"Storage in use at {root}. Stop sync or wait for backup to finish.") from failure
        yield
    finally:
        os.close(descriptor)
