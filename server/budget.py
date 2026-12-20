"""Per-account logical storage limits. Run one service per state directory."""
from contextlib import contextmanager
import os
import threading


def limit(name, default):
    value = os.environ.get("BETTERFLASH_SYNC_" + name, str(default))
    if len(value) > 19 or not value.isascii() or not value.isdecimal() or not 0 < int(value) < 2**63:
        raise SystemExit(f"SYNC_LIMIT: Set BETTERFLASH_SYNC_{name} to a positive byte or file count below 2^63.")
    return int(value)


class StorageBudget:
    def __init__(self, media):
        self.database_limit = limit("DATABASE_BYTES", 2 * 1024**3)
        self.media_limit = limit("MEDIA_BYTES", 8 * 1024**3)
        self.file_limit = limit("MEDIA_FILES", 100000)
        self.lock = threading.Lock()
        self.files = self.used = 0
        for entry in media.iterdir():
            self.files += 1
            self.used += entry.lstat().st_size

    def check_database(self, database, error):
        pages = database.execute("PRAGMA page_count").fetchone()[0]
        size = database.execute("PRAGMA page_size").fetchone()[0]
        if pages * size > self.database_limit:
            raise error("STORAGE_QUOTA", "Account database limit reached. Ask the administrator to raise DATABASE_BYTES and retry.", 507)

    @contextmanager
    def upload(self, target, size, error):
        with self.lock:
            try:
                previous = target.lstat().st_size
            except FileNotFoundError:
                previous = None
            delta = size - (previous or 0)
            if ((previous is None and self.files >= self.file_limit)
                    or (delta > 0 and self.used + delta > self.media_limit)):
                raise error("STORAGE_QUOTA", "Attachment storage limit reached. Ask the administrator to raise the media limits and retry.", 507)
            try:
                yield
            finally:
                # A directory fsync can fail after the rename succeeded.
                if target.exists():
                    self.used += target.lstat().st_size - (previous or 0)
                    self.files += int(previous is None)
