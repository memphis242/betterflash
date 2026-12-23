#!/usr/bin/env python3
"""Create or verify a private account snapshot. Stop sync before copying."""
import argparse
import ctypes
from contextlib import closing
import hashlib
import json
import os
from pathlib import Path
import shutil
import sqlite3
import tempfile

if __package__:
    from . import main
else:
    import main


def inspect_account(root):
    path = root / "collection.sqlite3"
    media = root / "media"
    if not media.is_dir() or media.is_symlink() or path.is_symlink():
        raise ValueError(f"Expected a database and real media directory at {root}")
    with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
        if db.execute("PRAGMA integrity_check").fetchall() != [("ok",)]:
            raise ValueError(f"SQLite integrity check failed at {path}")
        identities = db.execute("SELECT collection_id FROM server_metadata").fetchall()
        if len(identities) != 1 or not main.valid_uuid(identities[0][0]):
            raise ValueError(f"Invalid collection identity at {path}")
        required = set()
        count = cursor = 0
        for cursor, raw in db.execute("SELECT seq,event_json FROM events ORDER BY seq"):
            required.update(main.event_media(main.decode_json(raw)))
            count += 1
    files = {}
    for item in media.iterdir():
        if not main.MEDIA_RE.fullmatch("/v1/media/" + item.name):
            continue
        if item.is_symlink() or not item.is_file() or item.stat().st_size > main.MEDIA_LIMIT:
            raise ValueError(f"Invalid attachment at {item}")
        with item.open("rb") as source:
            digest = hashlib.file_digest(source, "sha256").hexdigest()
        if digest != item.stem:
            raise ValueError(f"Attachment checksum mismatch at {item}")
        files[item.name] = digest
    if required.difference(files):
        raise ValueError(f"Missing {len(required.difference(files))} referenced attachments at {media}")
    with path.open("rb") as database:
        checksum = hashlib.file_digest(database, "sha256").hexdigest()
    return dict(collectionId=identities[0][0], events=count, cursor=cursor, media=files, database=checksum)


def sync_path(path):
    descriptor = os.open(path, os.O_RDONLY | os.O_NOFOLLOW)
    try:
        os.fsync(descriptor)
    finally:
        os.close(descriptor)


def publish(stage, destination):
    # Linux renameat2 with RENAME_NOREPLACE preserves concurrent destinations.
    rename = ctypes.CDLL(None, use_errno=True).renameat2
    if rename(-100, os.fsencode(stage), -100, os.fsencode(destination), 1):
        number = ctypes.get_errno()
        raise OSError(number, os.strerror(number), destination)
    sync_path(destination.parent)


def snapshot(source, destination):
    if destination.exists() or destination.is_relative_to(source) or destination.is_symlink():
        raise ValueError(f"Choose a new destination outside {source}: {destination}")
    expected = inspect_account(source)
    with tempfile.TemporaryDirectory(dir=destination.parent) as temporary:
        stage = Path(temporary) / "snapshot"
        stage.mkdir(mode=0o700)
        (stage / "media").mkdir()
        with closing(sqlite3.connect((source / "collection.sqlite3").as_uri() + "?mode=ro", uri=True)) as db, \
                closing(sqlite3.connect(stage / "collection.sqlite3")) as copy:
            db.backup(copy)
            copy.execute("PRAGMA journal_mode=DELETE")
        for name in expected["media"]:
            shutil.copyfile(source / "media" / name, stage / "media" / name)
        actual = inspect_account(stage)
        expected["database"] = actual["database"]
        if actual != expected:
            raise ValueError("Account changed during backup. Stop sync and retry.")
        (stage / "manifest.json").write_text(json.dumps(actual, sort_keys=True), encoding="utf-8")
        verify(stage)
        for item in (stage / "media").iterdir():
            sync_path(item)
        for item in (stage / "media", stage / "collection.sqlite3", stage / "manifest.json", stage):
            sync_path(item)
        publish(stage, destination)
    return actual


def verify(root):
    manifest = json.loads((root / "manifest.json").read_text(encoding="utf-8"))
    actual = inspect_account(root)
    if actual != manifest:
        raise ValueError(f"Snapshot does not match manifest at {root}")
    return actual


def run():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("operation", choices=("create", "verify", "restore"))
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path, nargs="?")
    args = parser.parse_args()
    os.umask(0o077)
    if (args.operation == "verify") != (args.destination is None):
        parser.error("create and restore require a new destination. verify takes only a snapshot.")
    try:
        main.storage.require_temporary_directory()
        source = args.source.resolve()
        with main.storage.exclusive(source):
            if args.operation != "create":
                result = verify(source)
            if args.destination:
                result = snapshot(source, args.destination.parent.resolve() / args.destination.name)
        print(f"Verified collection {result['collectionId']}, {result['events']} events, "
              f"cursor {result['cursor']}, {len(result['media'])} attachments.")
    except (OSError, sqlite3.Error, ValueError, KeyError, TypeError, main.ProtocolError) as failure:
        raise SystemExit(f"SYNC_BACKUP: {args.operation} failed for {args.source}: {failure}. "
                         "Preserve the source and check storage and the last trusted snapshot.") from None


if __name__ == "__main__":
    run()
