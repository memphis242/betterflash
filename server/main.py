#!/usr/bin/env python3
"""Private master ledger and attachment transport for BetterFlash."""

import argparse
from collections import OrderedDict
import errno
import ipaddress
import time
from contextlib import closing, contextmanager, ExitStack
from datetime import datetime, timedelta, timezone
import hashlib
import hmac
import io
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import math
import os
from pathlib import Path
import re
import sqlite3
import socket
import stat
import sys
import tempfile
import threading
import unicodedata
import warnings

try:
    from PIL import Image, UnidentifiedImageError, features
except ImportError as failure:
    raise SystemExit(f"SYNC_IMAGE_DECODER: Pillow cannot be imported ({failure}). Install it for the Python that runs the server, "
                     "such as python3-pillow (Fedora) or python3-pil (Debian), before starting the server.") from None
Image.init()
if not features.check("jpg") or not features.check("webp") or not {"PNG", "GIF"}.issubset(Image.OPEN):
    raise SystemExit("SYNC_IMAGE_DECODER: Install Pillow with PNG, GIF, JPEG and WebP decoding support before starting the server.")
from types import MappingProxyType

if __package__:
    from . import conflict_workspace, diagnostics, history_selection, storage
    from .budget import StorageBudget
else:
    import diagnostics
    import storage
    import conflict_workspace
    import history_selection
    from budget import StorageBudget
from urllib.parse import urlsplit
from uuid import UUID, uuid4, uuid5

if __package__:
    from .graduation import GraduationProjection
else:
    from graduation import GraduationProjection

TOKEN = os.environ.get("BETTERFLASH_SYNC_TOKEN", "")
PROTOCOL_VERSION = 5
MIN_STABILITY_DAYS = 1.0 / 144.0
MAX_STABILITY_DAYS = 3650.0
EVENT_LIMIT = 100
RESPONSE_LIMIT = 1000
BODY_LIMIT = 4 * 1024 * 1024
EVENT_BYTES = 3 * 1024 * 1024
RESPONSE_BYTES = 6 * 1024 * 1024
DELETION_SCOPE_BYTES = 24 * 1024 * 1024
MAX_RESPONSE_BYTES = 31 * 1024 * 1024
MAX_ACTIVE_CONFLICT_BYTES = 4 * 1024 * 1024
MEDIA_LIMIT = 20 * 1024 * 1024
NARRATION_SAMPLE_RATE = 16000
NARRATION_CHANNELS = 1
NARRATION_BYTES_PER_SAMPLE = 2
NARRATION_MAX_SECONDS = 5 * 60
NARRATION_MAX_PCM_BYTES = NARRATION_SAMPLE_RATE * NARRATION_CHANNELS * NARRATION_BYTES_PER_SAMPLE * NARRATION_MAX_SECONDS
PAGE_MEDIA_LIMIT = 64 * 1024 * 1024
PAGE_MEDIA_COUNT = 64
MAX_WORKERS = 32
ACCOUNT_WORKERS = 4
REQUEST_SECONDS = 30
IMAGE_PIXELS = 32000000
# A decoded image of IMAGE_PIXELS holds about 128 MiB, so decoding is rationed
# for the whole process and, within that, for each account.
DECODE_WORKERS = 4
ACCOUNT_DECODES = 2
assert 1 <= ACCOUNT_DECODES <= DECODE_WORKERS <= MAX_WORKERS
MEDIA_CACHE_ENTRIES = 16384
Image.MAX_IMAGE_PIXELS = IMAGE_PIXELS


def read_release(path):
    """Return the deploy tag and commit that a release's RELEASE file names.

    Each is None when unknown: a source checkout has no such file, and a
    release built from an untagged commit names no tag.
    """
    try:
        lines = Path(path).read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError:
        lines = []
    fields = dict(line.split("=", 1) for line in lines if "=" in line)
    return MappingProxyType({key: fields.get(key) or None for key in ("tag", "commit")})


# Read once, so that it describes the running code even after the files of
# another release are put in place.
RELEASE = read_release(Path(__file__).resolve().parent.parent / "RELEASE")


def filter_decoder_warnings():
    """Decide what Pillow's warnings do in this process."""
    warnings.filterwarnings("error", category=Image.DecompressionBombWarning)
    # Pillow reports each recoverable oddity in a file's metadata as a
    # UserWarning whose text the file chooses. Python would print every
    # distinct text and keep it for the life of the process, so one upload
    # could write thousands of log lines. The file is accepted or refused by
    # what decoding it does.
    warnings.filterwarnings("ignore", category=UserWarning, module=r"PIL\.")


filter_decoder_warnings()
MEDIA_RE = re.compile(r"^/v1/media/([0-9a-f]{64}\.(?:png|jpg|jpeg|webp|gif|wav))$")
EVENT_TYPES = frozenset(("deck.upsert", "deck.delete", "card.upsert", "card.delete", "review.add", "review.correct", "variant.upsert", "history.apply", "conflict.reopen"))
EVENT_KEYS = frozenset(("id", "deviceId", "type", "createdAt", "payload"))
PAYLOAD_KEYS = MappingProxyType({
    "deck.upsert": frozenset(("deck", "restore", "restoreDependency", "resolvedEventId", "restoreContainerOnly")),
    "deck.delete": frozenset(("id",)),
    "card.upsert": frozenset(("card", "variants", "restore", "freshVariantIds")),
    "card.delete": frozenset(("id",)),
    "review.add": frozenset(("review", "variant", "historyOnly", "readingBudgetSeconds")),
    "review.correct": frozenset(("review", "variant", "previousReview", "previousVariant", "historyOnly", "readingBudgetSeconds")),
    "variant.upsert": frozenset(("variant", "reset")),
    "history.apply": frozenset(("changes",)),
    "conflict.reopen": frozenset(("entity", "id", "resolutionSeq", "batchId")),
})
assert frozenset(PAYLOAD_KEYS) == EVENT_TYPES
MEDIA_REFERENCE = re.compile(r'''media:([^\x09-\x0d\x20\)\]>"'`]+)''')


class ProtocolError(Exception):
    def __init__(self, code, message, status=400):
        super().__init__(message)
        self.code, self.message, self.status = code, message, status


class Conflict(ProtocolError):
    def __init__(self):
        super().__init__("EVENT_CONFLICT", "An event identifier already contains different data.", 409)


class Accounts:
    """Immutable account credentials and stores loaded before serving requests."""

    def __init__(self, path, data_dir, *, initialize=True, journal_mode="WAL", locks=None):
        try:
            with Path(path).open("rb") as source:
                document = decode_json(source.read())
        except (OSError, ValueError, UnicodeError, RecursionError) as failure:
            raise SystemExit(f"SYNC_ACCOUNTS: Cannot read a valid accounts file: {failure}") from failure
        if not isinstance(document, dict) or set(document) != {"accounts"} or not isinstance(document["accounts"], list):
            raise SystemExit("SYNC_ACCOUNTS: The accounts file must contain only an accounts array.")
        root = Path(data_dir).resolve()
        stores, digests = {}, {}
        pending = []
        seen_ids, seen_tokens = set(), set()
        for account in document["accounts"]:
            if not isinstance(account, dict) or set(account) != {"id", "tokenSha256"}:
                raise SystemExit("SYNC_ACCOUNTS: Each account must contain only id and tokenSha256.")
            account_id = account["id"]
            if not valid_uuid(account_id) or account_id in seen_ids:
                raise SystemExit("SYNC_ACCOUNTS: Account identifiers must be unique canonical UUIDs.")
            account_digests = account["tokenSha256"]
            if (not isinstance(account_digests, list)
                    or any(not isinstance(digest, str) or not re.fullmatch(r"[0-9a-f]{64}", digest)
                           for digest in account_digests)
                    or len(set(account_digests)) != len(account_digests)):
                raise SystemExit("SYNC_ACCOUNTS: Token digests must be unique lowercase SHA-256 values; an empty list disables access.")
            if seen_tokens.intersection(account_digests):
                raise SystemExit("SYNC_ACCOUNTS: Token digests must identify only one account.")
            seen_ids.add(account_id)
            seen_tokens.update(account_digests)
            pending.append((account_id, account_digests))
        for account_id, _ in pending:
            account_root = root / account_id
            database_path, media_path = account_root / "collection.sqlite3", account_root / "media"
            if database_path.exists() or media_path.exists() or not initialize:
                storage.require_existing(database_path, media_path)
        for account_id, account_digests in pending:
            account_root = root / account_id
            if locks is not None:
                if initialize:
                    account_root.mkdir(parents=True, exist_ok=True)
                locks.enter_context(storage.exclusive(account_root))
            store = Store(account_root / "collection.sqlite3", account_root / "media", initialize=initialize, journal_mode=journal_mode)
            stores[account_id] = store
            for digest in account_digests:
                digests[digest] = store
        self.stores = MappingProxyType(stores)
        self.digests = MappingProxyType(digests)

    def identify(self, authorization):
        """Return the store and registered token digest for a bearer header, or (None, None)."""
        if not isinstance(authorization, str) or not authorization.startswith("Bearer "):
            return None, None
        token = authorization[7:]
        if not token or "\n" in token or "\r" in token:
            return None, None
        supplied = hashlib.sha256(token.encode()).hexdigest()
        for digest, store in self.digests.items():
            if hmac.compare_digest(supplied, digest):
                return store, digest
        return None, None

    def authorize(self, authorization):
        return self.identify(authorization)[0]


def valid_uuid(value):
    if not isinstance(value, str) or len(value) != 36:
        return False
    try:
        return UUID(value).int != 0 and str(UUID(value)) == value
    except ValueError:
        return False


def instant(value):
    pattern = (r"[0-9]{4}-[0-9]{2}-[0-9]{2}T(?:[01][0-9]|2[0-3]):"
               r"[0-5][0-9]:[0-5][0-9](?:\.[0-9]{1,3})?"
               r"(?:Z|[+-](?:(?:0[0-9]|1[0-3]):[0-5][0-9]|14:00))")
    if not isinstance(value, str) or not re.fullmatch(pattern, value):
        raise ProtocolError("INVALID_EVENT", "Timestamp must use YYYY-MM-DDTHH:MM:SS, optional milliseconds, and a UTC offset within 14 hours.")
    try:
        return datetime.fromisoformat(value.replace("Z", "+00:00")).astimezone(timezone.utc)
    except (ValueError, OverflowError):
        raise ProtocolError("INVALID_EVENT", "Timestamp has an invalid calendar date or its UTC instant is outside years 0001 through 9999.") from None


def stored_instant(value):
    # Persisted log timestamps use Qt millisecond precision in projections and derived events.
    pattern = (r"(?P<date>[0-9]{4}-[0-9]{2}-[0-9]{2})[Tt ](?P<hour>[01][0-9]|2[0-4])"
               r"(?::(?P<minute>[0-5][0-9])(?::(?P<second>[0-5][0-9]))?)?"
               r"(?:[.,](?P<fraction>[0-9]+))?"
               r"(?P<offset>Z|[+-](?:(?:0[0-9]|1[0-5]):[0-5][0-9]|16:00))")
    try:
        match = re.fullmatch(pattern, value) if isinstance(value, str) and len(value) <= 40 else None
        if match is None:
            raise ValueError("timestamp format is not interoperable with Qt")
        hour = int(match.group("hour"))
        minute = int(match.group("minute") or "0")
        second = int(match.group("second") or "0")
        fraction = match.group("fraction") or ""
        if hour == 24 and (minute or second or any(digit != "0" for digit in fraction)):
            raise ValueError("24-hour time must be exactly midnight")
        offset_text = match.group("offset").replace("Z", "+00:00")
        result = datetime.fromisoformat(match.group("date") + "T00:00:00" + offset_text)
        offset = result.utcoffset()
        assert offset is not None
        unit_ms = 1000 if match.group("second") is not None else 60000 if match.group("minute") is not None else 3600000
        divisor = 10 ** len(fraction)
        fractional_ms = (int(fraction or "0") * unit_ms * 2 + divisor) // (2 * divisor)
        day_ms = 24 * 60 * 60 * 1000
        milliseconds = ((result.toordinal() - 1) * day_ms
                        + (hour * 3600 + minute * 60 + second) * 1000
                        + fractional_ms - int(offset.total_seconds()) * 1000)
        if not 0 <= milliseconds < datetime.max.toordinal() * day_ms:
            raise ValueError("UTC instant is outside years 0001 through 9999")
        return datetime(1, 1, 1, tzinfo=timezone.utc) + timedelta(milliseconds=milliseconds)
    except (ValueError, OverflowError) as error:
        detail = repr(value[:40]) if isinstance(value, str) else f"<{type(value).__name__}>"
        raise ProtocolError("STORAGE_ERROR", f"A stored timestamp {detail} cannot be converted for sync projection: {error}. Preserve the server database and restore or inspect the affected event.", 500) from error


def text(record, key, maximum, required=False):
    value = record.get(key)
    try:
        valid = isinstance(value, str) and len(value.encode("utf-16-le")) <= maximum * 2
    except UnicodeError:
        valid = False
    if not valid or "\0" in value or (required and not value.strip()):
        raise ProtocolError("INVALID_EVENT", "A text field is missing, invalid, or exceeds its limit.")
    return value


def number(record, key, low, high, integral=False):
    value = record.get(key)
    if type(value) not in (int, float) or not low <= value <= high or not math.isfinite(value) or (integral and int(value) != value):
        raise ProtocolError("INVALID_EVENT", "A numeric field is missing or outside its range.")
    return value


def identifiers(record, *keys):
    if not isinstance(record, dict) or any(not valid_uuid(record.get(key)) for key in keys):
        raise ProtocolError("INVALID_EVENT", "A record identifier is invalid.")


def validate_local_only(record):
    if "localOnly" in record and type(record["localOnly"]) is not bool:
        raise ProtocolError("INVALID_EVENT", "The localOnly mark must be true or false.")


def card_keys(card):
    identifiers(card, "id", "deckId")
    validate_local_only(card)
    kind = text(card, "kind", 16, True)
    front = text(card, "front", 1024 * 1024, True)
    back = text(card, "back", 1024 * 1024)
    text(card, "tags", 4096)
    number(card, "pointCount", 1, 1000, True)
    card_dates = {}
    for field in ("createdAt", "modifiedAt"):
        if field in card:
            value = text(card, field, 40)
            if value:
                card_dates[field] = instant(value)
    if len(card_dates) == 2 and card_dates["modifiedAt"] < card_dates["createdAt"]:
        raise ProtocolError("INVALID_EVENT", "Card last-modified time precedes its creation time. Check the sending device clock.")
    narrations = card.get("narrations", {})
    if not isinstance(narrations, dict):
        raise ProtocolError("INVALID_EVENT", "Card narrations must be an object.")
    fingerprints = card.get("narrationFingerprints", {})
    if not isinstance(fingerprints, dict):
        raise ProtocolError("INVALID_EVENT", "Card narration fingerprints must be an object.")
    for key, value in fingerprints.items():
        if key not in narrations or not isinstance(value, str) or not re.fullmatch(r"[0-9a-f]{64}", value):
            raise ProtocolError("INVALID_EVENT", "Card narration fingerprints must reference an attached narration and contain a SHA-256 digest.")
    def validate_narrations(keys):
        for key, value in narrations.items():
            parts = key.split("/")
            if (len(parts) != 2 or parts[0] not in keys or parts[1] not in ("front", "back")
                    or not isinstance(value, str) or not re.fullmatch(r"[0-9a-f]{64}\.wav", value)):
                raise ProtocolError("INVALID_EVENT", "Card narration references must target a valid variant side and WAV asset.")
    if kind in ("basic", "reverse") and back.strip():
        keys = ["forward"] if kind == "basic" else ["forward", "reverse"]
        validate_narrations(keys)
        return keys
    if kind != "cloze":
        raise ProtocolError("INVALID_EVENT", "Cards must have a supported kind and the required sides.")
    groups, offset = set(), 0

    def escaped(index):
        slash, cursor = 0, index - 1
        while cursor >= 0 and front[cursor] == "\\":
            slash += 1
            cursor -= 1
        return slash % 2 == 1

    def opening_at(index):
        return front.startswith("[cloze", index)

    while offset < len(front):
        opening = offset
        while opening < len(front):
            if opening_at(opening) and not escaped(opening):
                break
            opening += 1
        if opening >= len(front):
            break

        digits_start = opening + 6
        digits_end = digits_start
        while digits_end < len(front) and "0" <= front[digits_end] <= "9":
            digits_end += 1
        digit_count = digits_end - digits_start
        if (digit_count < 1 or digit_count > 3 or front[digits_start] == "0"
                or digits_end >= len(front) or front[digits_end] != ":"):
            raise ProtocolError("INVALID_EVENT", "Use [cloze1:answer] or [cloze1:answer|hint], with groups 1 through 999.")
        group, answer_start = int(front[digits_start:digits_end]), digits_end + 1
        closing = answer_start
        separator = -1
        while closing < len(front):
            if front[closing] == "]" and not escaped(closing):
                break
            if front[closing] == "[" and not escaped(closing):
                raise ProtocolError("INVALID_EVENT", "Escape literal opening brackets in a cloze answer as \\[.")
            if front[closing] == "|" and not escaped(closing) and separator < 0:
                separator = closing
            closing += 1
        if closing >= len(front):
            raise ProtocolError("INVALID_EVENT", "A numbered cloze marker has no unescaped closing bracket.")
        answer_end = closing if separator < 0 else separator
        answer = front[answer_start:answer_end]
        hint = "" if separator < 0 else front[separator + 1:closing]
        if not answer.strip() or (separator >= 0 and not hint.strip()):
            raise ProtocolError("INVALID_EVENT", "A cloze answer and its optional hint must be nonempty.")
        groups.add(group)
        offset = closing + 1
    if not groups:
        raise ProtocolError("INVALID_EVENT", "A cloze card needs at least one [cloze1:answer] marker.")
    keys = [f"c{group}" for group in sorted(groups)]
    validate_narrations(keys)
    return keys


def validate_variant(record):
    identifiers(record, "id", "cardId")
    key = text(record, "key", 16, True)
    if key not in ("forward", "reverse") and not re.fullmatch(r"c[1-9][0-9]{0,2}", key):
        raise ProtocolError("INVALID_EVENT", "A review variant key is invalid.")
    if record["id"] != str(uuid5(UUID(record["cardId"]), key)):
        raise ProtocolError("INVALID_EVENT", "A review variant identifier does not match its card and key.")
    instant(text(record, "due", 40, True))
    number(record, "reviewCount", 0, 1000000000, True)
    number(record, "stability", MIN_STABILITY_DAYS, MAX_STABILITY_DAYS)
    number(record, "difficulty", 0, 1)
    if "graduated" in record and type(record["graduated"]) is not bool:
        raise ProtocolError("INVALID_EVENT", "A review variant graduated flag must be a boolean.")
    graduated = record.get("graduated", record["reviewCount"] > 0)
    if ((graduated and record["reviewCount"] == 0)
            or (not graduated and record["reviewCount"] > 0 and record["stability"] >= 1.0)):
        raise ProtocolError("INVALID_EVENT", f"Variant {record['id']} has inconsistent graduation: graduated={graduated}, reviewCount={record['reviewCount']}, stability={record['stability']} days. A graduated direction needs a saved review; a reviewed learning direction must have stability below one day.")


def review_session(record, stored=False):
    fields = ("sessionId", "sessionDeckName", "sessionStartedAt")
    present = sum(key in record for key in fields)
    if present == 0:
        return None
    if present != len(fields):
        raise ProtocolError("INVALID_EVENT", "Review session metadata must be supplied as a complete set.")
    identifiers(record, "sessionId")
    return (record["sessionId"], text(record, "sessionDeckName", 256, True),
            (stored_instant if stored else instant)(text(record, "sessionStartedAt", 40, True)))


def validate_review(record):
    identifiers(record, "id", "cardId", "variantId")
    text(record, "deckName", 256, True)
    number(record, "grade", 0, 4, True)
    number(record, "recallFraction", 0, 1)
    number(record, "responseSeconds", 0, 86400)
    instant(text(record, "reviewedAt", 40, True))
    instant(text(record, "due", 40, True))
    review_session(record)


def validate_deck(record):
    identifiers(record, "id")
    validate_local_only(record)
    text(record, "name", 256, True)
    text(record, "description", 65536)
    instant(text(record, "createdAt", 40, True))
    parent_id = record.get("parentId", "")
    if not isinstance(parent_id, str) or (parent_id and not valid_uuid(parent_id)) or parent_id == record["id"]:
        raise ProtocolError("INVALID_EVENT", "A deck parent identifier is invalid.")
    if "tagVocabulary" in record:
        tags = record["tagVocabulary"]
        if not isinstance(tags, list) or len(tags) > 100:
            raise ProtocolError("INVALID_EVENT", "A deck tag vocabulary must be an array of at most 100 tags.")
        seen = set()
        for entry in tags:
            if not isinstance(entry, str):
                raise ProtocolError("INVALID_EVENT", "Every deck tag must be text.")
            tag = entry.strip()
            try:
                length = len(tag.encode("utf-16-le")) // 2
            except UnicodeError:
                raise ProtocolError("INVALID_EVENT", "A deck tag contains invalid Unicode.") from None
            if (not tag or length > 80 or "," in tag
                    or any(unicodedata.category(char) in ("Cc", "Zl", "Zp") for char in entry)):
                raise ProtocolError("INVALID_EVENT", "Deck tags need 1 to 80 characters and cannot contain commas, line breaks, or control characters.")
            key = tag.casefold()
            if key in ("check-correctness", "check-completeness"):
                raise ProtocolError("INVALID_EVENT", "Check follow-up tags are reserved for check results.")
            if key in seen:
                raise ProtocolError("INVALID_EVENT", "Deck tags cannot be repeated, even with different capitalization.")
            seen.add(key)


def validate_history_record(entity, identifier, record):
    if record is None:
        return
    if not isinstance(record, dict):
        raise ProtocolError("INVALID_EVENT", "History states must be objects or explicit null values.")
    if record.get("id") != identifier:
        raise ProtocolError("INVALID_EVENT", "History state identifiers must match their change identifier.")
    match entity:
        case "deck":
            validate_deck(record)
        case "card":
            card_keys(record)
            if len(card_media(record)) > PAGE_MEDIA_COUNT:
                raise ProtocolError("MEDIA_EVENT_LIMIT", "A card can reference at most 64 images and narration attachments.", 413)
        case "variant":
            validate_variant(record)
        case "review":
            validate_review(record)
        case "owner":
            if set(record) != {"id", "reviewId"}:
                raise ProtocolError("INVALID_EVENT", "History schedule ownership must contain its variant and review identifiers.")
            identifiers(record, "id", "reviewId")
        case _:
            raise ProtocolError("INVALID_EVENT", "History changes contain an unsupported entity.")


def validate_history(payload):
    changes = payload.get("changes")
    if not isinstance(changes, list) or not 1 <= len(changes) <= 100000:
        raise ProtocolError("INVALID_EVENT", "History events must contain between 1 and 100000 changes.")
    seen, context_variants, context_owners = set(), set(), set()
    for change in changes:
        if not isinstance(change, dict):
            raise ProtocolError("INVALID_EVENT", "Each history change must be an object.")
        entity, identifier = change.get("entity"), change.get("id")
        if (entity not in ("deck", "card", "variant", "review", "owner") or not valid_uuid(identifier)
                or "before" not in change or "after" not in change):
            raise ProtocolError("INVALID_EVENT", "History changes require an entity, UUID, and explicit before and after states.")
        identity = (entity, identifier)
        if identity in seen:
            raise ProtocolError("INVALID_EVENT", "History changes must identify each entity only once.")
        seen.add(identity)
        before, after = change["before"], change["after"]
        if "contextOnly" in change:
            if (type(change["contextOnly"]) is not bool or not change["contextOnly"]
                    or entity not in ("variant", "owner") or before is not None or after is None):
                raise ProtocolError("INVALID_EVENT", "History context must be an explicit creation context for a variant or its owner.")
            (context_variants if entity == "variant" else context_owners).add(identifier)
        if before == after:
            raise ProtocolError("INVALID_EVENT", "Each history change must change at least one existing state.")
        validate_history_record(entity, identifier, before)
        validate_history_record(entity, identifier, after)
    if not context_owners <= context_variants:
        raise ProtocolError("INVALID_EVENT", "History owner context requires matching variant context in the same event.")


def validate_payload(kind, payload):
    if "resolvedEventId" in payload and (kind != "deck.upsert" or not valid_uuid(payload["resolvedEventId"])):
        raise ProtocolError("INVALID_EVENT", "Hierarchy repairs must identify their source event.")
    if "restoreContainerOnly" in payload and (kind != "deck.upsert" or payload.get("restore") is not True
            or payload["restoreContainerOnly"] is not True or "resolvedEventId" not in payload):
        raise ProtocolError("INVALID_EVENT", "A hierarchy repair can explicitly restore only its deck container.")
    if "restore" in payload and (kind not in ("deck.upsert", "card.upsert") or type(payload["restore"]) is not bool):
        raise ProtocolError("INVALID_EVENT", "Restore intent must be a boolean on a deck or card upsert.")
    if "freshVariantIds" in payload and (kind != "card.upsert" or not isinstance(payload["freshVariantIds"], list)):
        raise ProtocolError("INVALID_EVENT", "Fresh variant identifiers belong only to a card upsert.")
    if "restoreDependency" in payload and (kind != "deck.upsert" or not payload.get("restore", False) or type(payload["restoreDependency"]) is not bool):
        raise ProtocolError("INVALID_EVENT", "A restore dependency must be a boolean on an explicit deck restore.")
    if "historyOnly" in payload and (kind not in ("review.add", "review.correct") or type(payload["historyOnly"]) is not bool):
        raise ProtocolError("INVALID_EVENT", "historyOnly must be a boolean on a review event.")
    if "reset" in payload and (kind != "variant.upsert" or type(payload["reset"]) is not bool):
        raise ProtocolError("INVALID_EVENT", "Reset intent must be a boolean on a variant upsert.")
    match kind:
        case "conflict.reopen":
            if (set(payload) != {"entity", "id", "resolutionSeq", "batchId"}
                    or payload["entity"] not in ("card", "deck")
                    or not valid_uuid(payload["id"]) or not valid_uuid(payload["batchId"])
                    or type(payload["resolutionSeq"]) is not int or not 0 < payload["resolutionSeq"] <= 9007199254740991):
                raise ProtocolError("INVALID_EVENT", "A reopening marker must identify its resolved record and batch.")
        case "deck.upsert":
            validate_deck(payload.get("deck"))
        case "deck.delete" | "card.delete":
            identifiers(payload, "id")
        case "card.upsert":
            card, variants = payload.get("card"), payload.get("variants")
            expected = card_keys(card)
            if not isinstance(variants, list) or len(variants) != len(expected):
                raise ProtocolError("INVALID_EVENT", "A card must include exactly its review variants.")
            keys = set()
            for variant in variants:
                validate_variant(variant)
                if variant["cardId"] != card["id"] or variant["key"] not in expected or variant["key"] in keys:
                    raise ProtocolError("INVALID_EVENT", "Card variant dependencies are invalid or duplicated.")
                keys.add(variant["key"])
            if payload.get("restore", False) or "freshVariantIds" in payload:
                fresh = payload.get("freshVariantIds")
                variant_ids = {variant["id"] for variant in variants}
                if (not isinstance(fresh, list) or len(fresh) > len(variants)
                        or any(not isinstance(value, str) or value not in variant_ids for value in fresh)
                        or len(set(fresh)) != len(fresh)):
                    raise ProtocolError("INVALID_EVENT", "Fresh variant identifiers must be unique identifiers from this card's variants.")
        case "review.add" | "review.correct":
            review = payload.get("review")
            validate_review(review)
            if "readingBudgetSeconds" in payload:
                number(payload, "readingBudgetSeconds", 1, 180)
            if kind == "review.correct" and payload.get("historyOnly", False):
                raise ProtocolError("INVALID_EVENT", "A review correction must include its schedule.")
            if not payload.get("historyOnly", False):
                variant = payload.get("variant")
                validate_variant(variant)
                if review["cardId"] != variant["cardId"] or review["variantId"] != variant["id"] or instant(review["due"]) != instant(variant["due"]):
                    raise ProtocolError("INVALID_EVENT", "Review and schedule dependencies do not match.")
                if kind == "review.correct":
                    previous_review, previous_variant = payload.get("previousReview"), payload.get("previousVariant")
                    validate_review(previous_review)
                    validate_variant(previous_variant)
                    if (any(review[key] != previous_review[key] for key in ("id", "cardId", "variantId", "deckName", "responseSeconds"))
                            or instant(review["reviewedAt"]) != instant(previous_review["reviewedAt"])
                            or review_session(review) != review_session(previous_review)
                            or any(variant[key] != previous_variant[key] for key in ("id", "cardId", "key", "reviewCount"))
                            or variant["reviewCount"] < 1
                            or instant(previous_review["due"]) != instant(previous_variant["due"])):
                        raise ProtocolError("INVALID_EVENT", "A correction must preserve the review identity, time, response duration, and review count.")
        case "variant.upsert":
            validate_variant(payload.get("variant"))
            variant = payload["variant"]
            if payload.get("reset", False) and (variant["reviewCount"] != 0 or variant.get("graduated", False)):
                raise ProtocolError("INVALID_EVENT", f"Reset intent for variant {variant['id']} requires reviewCount=0 and graduated=false; received reviewCount={variant['reviewCount']} and graduated={variant.get('graduated', False)}.")
        case "history.apply":
            validate_history(payload)


def validate_event(event, device):
    if not isinstance(event, dict) or not valid_uuid(event.get("id")):
        raise ProtocolError("INVALID_EVENT", "Events must have a UUID identifier.")
    if (event.get("deviceId") != device or not isinstance(event.get("type"), str)
            or event["type"] not in EVENT_TYPES):
        raise ProtocolError("INVALID_EVENT", "The event's device or operation is invalid.")
    if not isinstance(event.get("payload"), dict):
        raise ProtocolError("INVALID_EVENT", "The event payload must be an object.")
    if "deletionScopes" in event or "deletionScopes" in event["payload"]:
        raise ProtocolError("INVALID_EVENT", "Deletion scopes are server response metadata and cannot be submitted by clients.")
    instant(event.get("createdAt"))
    validate_payload(event["type"], event["payload"])
    if not set(event) <= EVENT_KEYS or not set(event["payload"]) <= PAYLOAD_KEYS[event["type"]]:
        raise ProtocolError("INVALID_EVENT", "The event or its payload contains a field this operation does not define.")
    try:
        canonical = json.dumps(event, separators=(",", ":"), sort_keys=True, ensure_ascii=False, allow_nan=False)
        size = len(canonical.encode())
    except (ValueError, TypeError, UnicodeError):
        raise ProtocolError("INVALID_EVENT", "Event values must be valid JSON.") from None
    if size > EVENT_BYTES:
        raise ProtocolError("INVALID_EVENT", "The event exceeds the request limit.")
    return canonical


def change_origins(body, submitted_ids):
    """Validate optional protocol 5 metadata separately from immutable change JSON."""
    origins = body.get("changeOrigins", {})
    if not isinstance(origins, dict) or not origins.keys() <= submitted_ids:
        raise ProtocolError("INVALID_REQUEST", "Ledger origins must refer to changes in this batch.")
    for identifier, origin in origins.items():
        if (not isinstance(origin, dict) or not origin.keys() <= {"cursor", "previousId"}
                or type(origin.get("cursor")) is not int or not 0 <= origin["cursor"] <= body["cursor"]
                or ("previousId" in origin and (not valid_uuid(origin["previousId"]) or origin["previousId"] == identifier))):
            raise ProtocolError("INVALID_REQUEST", "A change has an invalid original ledger position or predecessor.")
    return origins


def card_media(card):
    image_names = set(MEDIA_REFERENCE.findall(card["front"]) + MEDIA_REFERENCE.findall(card["back"]))
    if any(not re.fullmatch(r"[0-9a-f]{64}\.(?:png|jpg|jpeg|webp|gif)", name) for name in image_names):
        raise ProtocolError("MEDIA_REFERENCE", "Attach images using valid collection media filenames.")
    names = set(image_names)
    narrations = card.get("narrations", {})
    if isinstance(narrations, dict):
        names.update(value for value in narrations.values() if isinstance(value, str))
    if any(not re.fullmatch(r"[0-9a-f]{64}\.(?:png|jpg|jpeg|webp|gif|wav)", name) for name in names):
        raise ProtocolError("MEDIA_REFERENCE", "Attach images and narration using valid collection media filenames.")
    return names


def event_media(event):
    match event["type"]:
        case "card.upsert":
            return card_media(event["payload"]["card"])
        case "history.apply":
            names = set()
            for change in event["payload"]["changes"]:
                if change["entity"] == "card" and change["after"] is not None:
                    names.update(card_media(change["after"]))
            return names
        case _:
            return set()


def valid_media_bytes(name, data):
    if name.endswith(".wav"):
        if len(data) < 44 or len(data) > 44 + NARRATION_MAX_PCM_BYTES or data[:4] != b"RIFF" or data[8:12] != b"WAVE":
            return False
        u16 = lambda at: int.from_bytes(data[at:at + 2], "little")
        u32 = lambda at: int.from_bytes(data[at:at + 4], "little")
        return (u32(4) == len(data) - 8 and data[12:16] == b"fmt " and u32(16) == 16
                and u16(20) == 1 and u16(22) == NARRATION_CHANNELS and u32(24) == NARRATION_SAMPLE_RATE
                and u32(28) == NARRATION_SAMPLE_RATE * NARRATION_CHANNELS * NARRATION_BYTES_PER_SAMPLE
                and u16(32) == NARRATION_CHANNELS * NARRATION_BYTES_PER_SAMPLE and u16(34) == NARRATION_BYTES_PER_SAMPLE * 8
                and data[36:40] == b"data"
                and u32(40) == len(data) - 44 and u32(40) > 0 and u32(40) % 2 == 0)
    try:
        expected = {".png": "PNG", ".jpg": "JPEG", ".jpeg": "JPEG", ".gif": "GIF", ".webp": "WEBP"}.get(Path(name).suffix)
        if expected is None or not 0 < len(data) <= MEDIA_LIMIT:
            return False
        # Only the decoder the extension names ever parses the bytes. The JPEG
        # decoder reports a multi-picture file as another format.
        with Image.open(io.BytesIO(data), formats=(expected,)) as image:
            if image.format != expected or not 0 < image.width * image.height <= IMAGE_PIXELS:
                return False
            image.verify()
        # Decode the first displayed frame, matching the client's QImageReader use.
        # Never iterate an untrusted animation's remaining frames.
        with Image.open(io.BytesIO(data), formats=(expected,)) as image:
            image.load()
        return True
    except (OSError, ValueError, SyntaxError, EOFError, OverflowError, UnidentifiedImageError,
            Image.DecompressionBombError, Image.DecompressionBombWarning):
        return False


_decode_slots = threading.BoundedSemaphore(DECODE_WORKERS)


@contextmanager
def decode_slot(slots, deadline):
    """Hold one image decoding slot, waiting no longer than the request's deadline."""
    timeout = None if deadline is None else max(0.0, deadline - time.monotonic())
    if not slots.acquire(timeout=timeout):
        raise ProtocolError("SERVER_BUSY", "The server is busy checking attachments. Retry shortly.", 503)
    try:
        yield
    finally:
        slots.release()


class Store:
    def __init__(self, path, media, *, initialize=True, journal_mode="WAL"):
        existing = Path(path).exists()
        if existing or not initialize:
            storage.require_existing(path, media)
        elif Path(media).exists():
            raise SystemExit(f"SYNC_STORAGE: Partial storage at {path} or {media}. Preserve and restore both before initializing.")
        self.path = str(path)
        self.request_slots = threading.BoundedSemaphore(ACCOUNT_WORKERS)
        self._decode_slots = threading.BoundedSemaphore(ACCOUNT_DECODES)
        self._validated_media = OrderedDict()
        self._media_validation_lock = threading.Lock()
        Path(path).parent.mkdir(parents=True, exist_ok=True)
        self.media = Path(media).resolve()
        self.media.mkdir(parents=True, exist_ok=True)
        if initialize and not existing:
            with closing(sqlite3.connect(self.path)):
                pass
        with closing(self.connect()) as database:
            actual_journal = database.execute("PRAGMA journal_mode=" + journal_mode).fetchone()[0]
            if actual_journal.upper() != journal_mode:
                raise SystemExit(f"SYNC_STORAGE: Cannot set {journal_mode} journal mode for {path}; SQLite selected {actual_journal}. Stop other database users and retry.")
            database.execute("CREATE TABLE IF NOT EXISTS events("
                             "seq INTEGER PRIMARY KEY AUTOINCREMENT,"
                             "event_id TEXT UNIQUE NOT NULL,device_id TEXT NOT NULL,"
                             "event_json TEXT NOT NULL,created_at TEXT NOT NULL)")
            database.execute("CREATE TABLE IF NOT EXISTS content_heads("
                             "entity TEXT NOT NULL,entity_id TEXT NOT NULL,seq INTEGER NOT NULL,"
                             "event_id TEXT NOT NULL,device_id TEXT NOT NULL,content_json TEXT,"
                             "PRIMARY KEY(entity,entity_id))")
            database.execute("CREATE TABLE IF NOT EXISTS deck_parents("
                             "deck_id TEXT PRIMARY KEY,parent_id TEXT NOT NULL,deleted INTEGER NOT NULL)")
            database.execute("CREATE TABLE IF NOT EXISTS hierarchy_resolutions("
                             "original_event_id TEXT NOT NULL,resolution_seq INTEGER UNIQUE NOT NULL)")
            database.execute("CREATE TABLE IF NOT EXISTS content_conflicts("
                             "seq INTEGER NOT NULL,entity TEXT NOT NULL,entity_id TEXT NOT NULL,"
                             "previous_seq INTEGER NOT NULL,previous_event_id TEXT NOT NULL,event_id TEXT NOT NULL)")
            database.execute("CREATE INDEX IF NOT EXISTS content_conflicts_seq ON content_conflicts(seq)")
            database.execute("CREATE UNIQUE INDEX IF NOT EXISTS content_conflicts_entity_event "
                             "ON content_conflicts(seq,entity,entity_id)")
            database.execute("CREATE TABLE IF NOT EXISTS conflict_results("
                             "seq INTEGER NOT NULL,entity TEXT NOT NULL,entity_id TEXT NOT NULL,"
                             "change_id TEXT NOT NULL,request_hash TEXT NOT NULL,PRIMARY KEY(seq,entity,entity_id))")
            database.execute("CREATE TABLE IF NOT EXISTS conflict_decisions("
                             "seq INTEGER NOT NULL,entity TEXT NOT NULL,entity_id TEXT NOT NULL,"
                             "choice TEXT NOT NULL,device_id TEXT NOT NULL,decided_at TEXT NOT NULL,copy_id TEXT,"
                             "PRIMARY KEY(seq,entity,entity_id))")
            database.execute("BEGIN IMMEDIATE")
            database.execute("CREATE TABLE IF NOT EXISTS server_metadata(collection_id TEXT NOT NULL)")
            metadata_rows = database.execute("SELECT collection_id FROM server_metadata").fetchall()
            if len(metadata_rows) > 1:
                raise ProtocolError("STORAGE_ERROR", "The server collection metadata is not unique.", 500)
            if not metadata_rows and existing:
                raise ProtocolError("STORAGE_ERROR", "Collection identity disappeared. Stop sync and restore storage.", 500)
            if not metadata_rows:
                collection_id = str(uuid4())
                database.execute("INSERT INTO server_metadata(collection_id) VALUES(?)", (collection_id,))
            else:
                collection_id = metadata_rows[0][0]
                if not valid_uuid(collection_id):
                    raise ProtocolError("STORAGE_ERROR", "The server collection identifier is invalid.", 500)
            self.collection_id = collection_id
            try:
                projected = database.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='review_sessions'").fetchone()
                database.execute("CREATE TABLE IF NOT EXISTS review_sessions("
                                 "session_id TEXT PRIMARY KEY,deck_name TEXT NOT NULL,started_at TEXT NOT NULL)")
                database.execute("CREATE TABLE IF NOT EXISTS projection_versions(name TEXT PRIMARY KEY)")
                if not projected or not database.execute("SELECT 1 FROM projection_versions WHERE name='review-sessions-qt-milliseconds-v1'").fetchone():
                    database.execute("DELETE FROM review_sessions")
                    for row in database.execute("SELECT event_json FROM events ORDER BY seq"):
                        try:
                            self.record_review_session(database, json.loads(row["event_json"]), stored=True)
                        except ProtocolError as error:
                            if error.code != "SESSION_CONFLICT":
                                raise
                            raise ProtocolError("STORAGE_ERROR", "Stored review events contain conflicting session metadata after millisecond normalization. Preserve the server database and inspect the affected events.", 500) from error
                    database.execute("INSERT OR IGNORE INTO projection_versions(name) VALUES('review-sessions-qt-milliseconds-v1')")
                if database.execute("SELECT 1 FROM content_heads LIMIT 1").fetchone() is None:
                    for row in database.execute("SELECT seq,event_id,device_id,event_json FROM events ORDER BY seq"):
                        for entity, entity_id, content in self.content_targets(json.loads(row["event_json"])):
                            database.execute("INSERT OR REPLACE INTO content_heads(entity,entity_id,seq,event_id,device_id,content_json) VALUES(?,?,?,?,?,?)",
                                             (entity, entity_id, row["seq"], row["event_id"], row["device_id"], content))
                database.execute("CREATE TABLE IF NOT EXISTS deletion_scopes(seq INTEGER PRIMARY KEY,scope_json TEXT NOT NULL)")
                database.execute("CREATE TABLE IF NOT EXISTS card_locations(card_id TEXT PRIMARY KEY,deck_id TEXT NOT NULL,deleted INTEGER NOT NULL)")
                database.execute("CREATE INDEX IF NOT EXISTS card_locations_deck ON card_locations(deck_id,deleted)")
                database.execute("CREATE INDEX IF NOT EXISTS deck_parents_parent ON deck_parents(parent_id,deleted)")
                database.execute("CREATE TABLE IF NOT EXISTS card_resolutions(original_event_id TEXT PRIMARY KEY,resolution_seq INTEGER UNIQUE NOT NULL)")
                if (not database.execute("SELECT 1 FROM projection_versions WHERE name='authoritative-deletions-v1'").fetchone()
                        or not database.execute("SELECT 1 FROM projection_versions WHERE name='deleted-parent-cards-v1'").fetchone()):
                    database.execute("DELETE FROM deck_parents")
                    database.execute("DELETE FROM card_locations")
                    database.execute("DELETE FROM deletion_scopes")
                    pending_repairs = {}
                    pending_card_deletions = {}
                    for row in database.execute("SELECT seq,event_json FROM events ORDER BY seq").fetchall():
                        event = json.loads(row["event_json"])
                        rejected_cards = []
                        corrections = self.project_event(database, event, row["seq"], rejected_cards)
                        for card_id in rejected_cards:
                            pending_card_deletions[card_id] = event
                        for entity, entity_id, _ in self.content_targets(event):
                            if entity == "deck":
                                pending_repairs.pop(entity_id, None)
                        for corrected, container_restore in corrections or ():
                            pending_repairs[corrected["id"]] = (event, corrected, container_restore)
                    database.execute("INSERT OR IGNORE INTO projection_versions(name) VALUES('authoritative-deletions-v1')")
                    database.execute("INSERT OR IGNORE INTO projection_versions(name) VALUES('deleted-parent-cards-v1')")
                    for event, corrected, container_restore in pending_repairs.values():
                        final = database.execute("SELECT deleted FROM deck_parents WHERE deck_id=?", (corrected["id"],)).fetchone()
                        if final is not None and not final["deleted"]:
                            self.append_repairs(database, event, [(corrected, container_restore)])
                    for card_id, event in pending_card_deletions.items():
                        final = database.execute("SELECT deleted FROM card_locations WHERE card_id=?", (card_id,)).fetchone()
                        if final is not None and final["deleted"]:
                            self.append_card_deletion(database, event, card_id)
                if not database.execute("SELECT 1 FROM projection_versions WHERE name='deleted-parent-card-notices-v1'").fetchone():
                    self.record_card_deletion_notices(database)
                    database.execute("INSERT INTO projection_versions(name) VALUES('deleted-parent-card-notices-v1')")
                phase = GraduationProjection(database, self.collection_id, validate_event, stored_instant, ProtocolError, replay=True)
                phase.initialize()
                if not database.execute("SELECT 1 FROM projection_versions WHERE name='graduation-v2-reset-intent'").fetchone():
                    database.execute("DELETE FROM graduation_heads")
                    pending = {}
                    for row in database.execute("SELECT seq,event_json FROM events ORDER BY seq"):
                        event = json.loads(row["event_json"])
                        repair, barriers = phase.consume(event, row["seq"])
                        for identifier in barriers:
                            pending.pop(identifier, None)
                        if repair:
                            pending[repair["variant"]["id"]] = (event, repair)
                    for identifier, (source_event, repair) in pending.items():
                        head = phase.head(identifier)
                        if head is not None and phase.is_graduated(head["variant"]):
                            repair["variant"] = head["variant"]
                            phase.append_repair(source_event, repair)
                    database.execute("INSERT INTO projection_versions(name) VALUES('graduation-v2-reset-intent')")
                conflict_workspace.initialize(database, self.content_targets)
                history_selection.initialize(database)
                database.commit()
            except BaseException:
                database.rollback()
                raise
        self.budget = StorageBudget(self.media)

    def connect(self):
        database = sqlite3.connect(Path(self.path).resolve().as_uri() + "?mode=rw", uri=True, timeout=15, isolation_level=None)
        database.row_factory = sqlite3.Row
        database.execute("PRAGMA synchronous=FULL")
        return database

    @staticmethod
    def deck_would_cycle(database, deck_id, parent_id):
        seen = set()
        current = parent_id
        while current:
            if current == deck_id:
                return True
            if current in seen:
                return True
            seen.add(current)
            row = database.execute("SELECT parent_id,deleted FROM deck_parents WHERE deck_id=?", (current,)).fetchone()
            if row is None or row["deleted"]:
                return False
            current = row["parent_id"]
        return False

    @staticmethod
    def mark_deleted(database, deck_id, scopes):
        scope = {"decks": {}, "cards": {}}
        scopes[deck_id] = scope
        pending = [deck_id]
        while pending:
            current = pending.pop()
            if current in scope["decks"]:
                continue
            if len(scope["decks"]) >= 100000:
                raise ProtocolError("DELETION_SCOPE_LIMIT", "This deletion exceeds 100000 decks. Delete smaller subtrees and sync each deletion before continuing.", 413)
            row = database.execute("SELECT parent_id FROM deck_parents WHERE deck_id=?", (current,)).fetchone()
            scope["decks"][current] = row[0] if row else ""
            for card in database.execute("SELECT card_id FROM card_locations WHERE deck_id=? AND deleted=0 LIMIT 100001", (current,)):
                if len(scope["cards"]) >= 100000:
                    raise ProtocolError("DELETION_SCOPE_LIMIT", "This deletion exceeds 100000 cards. Delete smaller subtrees and sync each deletion before continuing.", 413)
                scope["cards"][card[0]] = current
            database.execute("UPDATE card_locations SET deleted=1 WHERE deck_id=?", (current,))
            children = database.execute("SELECT deck_id FROM deck_parents WHERE parent_id=? AND deleted=0 LIMIT 100001", (current,)).fetchall()
            database.execute("INSERT INTO deck_parents(deck_id,parent_id,deleted) VALUES(?,?,1) "
                             "ON CONFLICT(deck_id) DO UPDATE SET parent_id='',deleted=1", (current, ""))
            pending.extend(child[0] for child in children)

    @staticmethod
    def project_deck(database, event, scopes):
        kind = event["type"]
        if kind == "deck.delete":
            Store.mark_deleted(database, event["payload"]["id"], scopes)
            return []
        if kind == "history.apply":
            changes = {change["id"]: change for change in event["payload"]["changes"]
                       if change["entity"] == "deck" and not change.get("contextOnly")}
            previous = {deck_id: database.execute(
                "SELECT parent_id,deleted FROM deck_parents WHERE deck_id=?", (deck_id,)).fetchone()
                for deck_id in changes}
            # One history event supplies an atomic final hierarchy.
            for deck_id, change in changes.items():
                after = change["after"]
                if after is None:
                    continue
                parent = after.get("parentId", "")
                database.execute("INSERT INTO deck_parents(deck_id,parent_id,deleted) VALUES(?,?,?) "
                                 "ON CONFLICT(deck_id) DO UPDATE SET parent_id=excluded.parent_id,deleted=excluded.deleted",
                                 (deck_id, parent, int(after is None)))
            for deck_id, change in changes.items():
                if change["after"] is None:
                    Store.mark_deleted(database, deck_id, scopes)
            corrections = []
            for deck_id in sorted(changes, reverse=True):
                after = changes[deck_id]["after"]
                current = database.execute("SELECT parent_id,deleted FROM deck_parents WHERE deck_id=?", (deck_id,)).fetchone()
                if after is None or current["deleted"]:
                    continue
                target = database.execute("SELECT deleted FROM deck_parents WHERE deck_id=?", (current["parent_id"],)).fetchone()
                deleted_parent = target is not None and target["deleted"]
                if not deleted_parent and not Store.deck_would_cycle(database, deck_id, current["parent_id"]):
                    continue
                old = previous[deck_id]
                parent = old["parent_id"] if old is not None and not old["deleted"] else ""
                database.execute("UPDATE deck_parents SET parent_id='' WHERE deck_id=?", (deck_id,))
                candidate = database.execute("SELECT deleted FROM deck_parents WHERE deck_id=?", (parent,)).fetchone()
                if (candidate is not None and candidate["deleted"]) or Store.deck_would_cycle(database, deck_id, parent):
                    parent = ""
                database.execute("UPDATE deck_parents SET parent_id=? WHERE deck_id=?", (parent, deck_id))
                corrected = dict(after)
                corrected["parentId"] = parent
                corrections.append((corrected, True))
            return corrections
        if kind != "deck.upsert":
            return None
        deck = event["payload"]["deck"]
        existing = database.execute("SELECT parent_id,deleted FROM deck_parents WHERE deck_id=?", (deck["id"],)).fetchone()
        proposed = deck.get("parentId", "")
        if existing is not None and existing["deleted"] and not event["payload"].get("restore", False):
            return []
        if event["payload"].get("restoreDependency") and existing is not None and not existing["deleted"]:
            proposed = existing["parent_id"]
        parent = database.execute("SELECT deleted FROM deck_parents WHERE deck_id=?", (proposed,)).fetchone() if proposed else None
        if parent is not None and parent["deleted"] and not event["payload"].get("restore", False):
            corrected = dict(deck)
            corrected["parentId"] = existing["parent_id"] if existing is not None else ""
            return [(corrected, True)]
        if not Store.deck_would_cycle(database, deck["id"], proposed):
            database.execute("INSERT INTO deck_parents(deck_id,parent_id,deleted) VALUES(?,?,0) "
                             "ON CONFLICT(deck_id) DO UPDATE SET parent_id=excluded.parent_id,deleted=0",
                             (deck["id"], proposed))
            return []
        previous = existing["parent_id"] if existing is not None and not existing["deleted"] else ""
        corrected = dict(deck)
        corrected["parentId"] = previous
        database.execute("INSERT INTO deck_parents(deck_id,parent_id,deleted) VALUES(?,?,0) "
                         "ON CONFLICT(deck_id) DO UPDATE SET parent_id=excluded.parent_id,deleted=0",
                         (deck["id"], previous))
        return [(corrected, False)]

    @staticmethod
    def project_event(database, event, seq, rejected_cards=None):
        kind, payload = event["type"], event["payload"]
        cards = []
        if kind == "card.upsert":
            cards = [(payload["card"]["id"], payload["card"], payload.get("restore", False))]
        elif kind == "card.delete":
            cards = [(payload["id"], None, False)]
        elif kind == "history.apply":
            cards = [(change["id"], change["after"], True) for change in payload["changes"]
                     if change["entity"] == "card" and not change.get("contextOnly")]
        for card_id, after, restore in cards:
            existing = database.execute("SELECT deleted FROM card_locations WHERE card_id=?", (card_id,)).fetchone()
            if after is None:
                database.execute("INSERT INTO card_locations VALUES(?,'',1) ON CONFLICT(card_id) DO UPDATE SET deleted=1", (card_id,))
            elif not existing or not existing[0] or restore:
                parent = database.execute("SELECT deleted FROM deck_parents WHERE deck_id=?", (after["deckId"],)).fetchone()
                deleted = parent is not None and parent[0] and not restore
                if deleted and kind == "card.upsert" and rejected_cards is not None:
                    rejected_cards.append(card_id)
                database.execute("INSERT INTO card_locations VALUES(?,?,?) ON CONFLICT(card_id) DO UPDATE SET deck_id=excluded.deck_id,deleted=excluded.deleted",
                                 (card_id, after["deckId"], int(deleted)))
        scopes = {}
        corrections = Store.project_deck(database, event, scopes)
        if scopes:
            encoded = json.dumps(scopes, separators=(",", ":"), sort_keys=True)
            deck_count = sum(len(scope["decks"]) for scope in scopes.values())
            card_count = sum(len(scope["cards"]) for scope in scopes.values())
            if (len(encoded.encode()) > DELETION_SCOPE_BYTES or deck_count > 200000 or card_count > 100000
                    or any(len(scope["decks"]) > 100000 for scope in scopes.values())):
                raise ProtocolError("DELETION_SCOPE_LIMIT", "This deletion exceeds the supported collection scope. Delete smaller subtrees and sync each deletion before continuing.", 413)
            database.execute("INSERT OR REPLACE INTO deletion_scopes VALUES(?,?)", (seq, encoded))
        return corrections

    @staticmethod
    def record_card_deletion_notices(database, source_id=None):
        statement = ("INSERT INTO content_conflicts(seq,entity,entity_id,previous_seq,previous_event_id,event_id) "
                     "SELECT resolution.seq,'card',json_extract(resolution.event_json,'$.payload.id'),"
                     "source.seq,source.event_id,resolution.event_id FROM card_resolutions AS binding "
                     "JOIN events AS source ON source.event_id=binding.original_event_id "
                     "JOIN events AS resolution ON resolution.seq=binding.resolution_seq")
        assert source_id is None or valid_uuid(source_id)
        predicate = " WHERE 1" if source_id is None else " WHERE binding.original_event_id=?"
        parameters = () if source_id is None else (source_id,)
        database.execute(statement + predicate + " ON CONFLICT(seq,entity,entity_id) DO NOTHING", parameters)

    def append_card_deletion(self, database, source_event, card_id):
        generated = {"id": str(uuid5(UUID(source_event["id"]), "deleted-parent-card")),
                     "deviceId": self.collection_id, "type": "card.delete",
                     "createdAt": stored_instant(source_event["createdAt"]).isoformat(timespec="milliseconds").replace("+00:00", "Z"),
                     "payload": {"id": card_id}}
        canonical = validate_event(generated, self.collection_id)
        existing = database.execute("SELECT seq,event_json FROM events WHERE event_id=?", (generated["id"],)).fetchone()
        if existing is not None:
            previous = json.loads(existing["event_json"])
            previous["createdAt"] = stored_instant(previous["createdAt"]).isoformat(timespec="milliseconds").replace("+00:00", "Z")
            if previous != generated:
                raise ProtocolError("STORAGE_ERROR", "A generated card deletion conflicts with its source. Preserve the server database for inspection.", 500)
            self.record_card_deletion_notices(database, source_event["id"])
            return
        seq = storage.append_master_change(database, generated, canonical)
        database.execute("INSERT INTO card_resolutions(original_event_id,resolution_seq) VALUES(?,?)", (source_event["id"], seq))
        self.record_card_deletion_notices(database, source_event["id"])
        database.execute("INSERT OR REPLACE INTO content_heads(entity,entity_id,seq,event_id,device_id,content_json) VALUES('card',?,?,?,?,NULL)",
                         (card_id, seq, generated["id"], generated["deviceId"]))
        self.project_event(database, generated, seq)

    def append_repairs(self, database, source_event, corrections):
        for corrected, container_restore in corrections:
            corrected = dict(corrected)
            corrected["createdAt"] = stored_instant(corrected["createdAt"]).isoformat(timespec="milliseconds").replace("+00:00", "Z")
            generated = {"id": str(uuid4()), "deviceId": self.collection_id,
                         "type": "deck.upsert", "createdAt": datetime.now(timezone.utc).isoformat(timespec="milliseconds").replace("+00:00", "Z"),
                         "payload": {"deck": corrected, "resolvedEventId": source_event["id"]}}
            if source_event.get("payload", {}).get("restore") is True:
                generated["payload"]["restore"] = True
            if container_restore or source_event["payload"].get("restoreContainerOnly") is True:
                generated["payload"]["restore"] = True
                generated["payload"]["restoreContainerOnly"] = True
            generated_canonical = validate_event(generated, self.collection_id)
            generated_seq = storage.append_master_change(database, generated, generated_canonical)
            database.execute("INSERT INTO hierarchy_resolutions(original_event_id,resolution_seq) VALUES(?,?)",
                             (source_event["id"], generated_seq))
            database.execute("INSERT OR REPLACE INTO content_heads(entity,entity_id,seq,event_id,device_id,content_json) VALUES(?,?,?,?,?,?)",
                             ("deck", corrected["id"], generated_seq, generated["id"], generated["deviceId"],
                              json.dumps(corrected, separators=(",", ":"), sort_keys=True, ensure_ascii=False)))
            self.project_event(database, generated, generated_seq)

    @staticmethod
    def content_targets(event, *, establish_deck=False):
        kind, payload = event["type"], event["payload"]
        if kind == "deck.upsert" and (establish_deck or not payload.get("restoreDependency", False)):
            record = payload["deck"]
            return [("deck", record["id"], json.dumps(record, separators=(",", ":"), sort_keys=True, ensure_ascii=False))]
        if kind == "card.upsert":
            record = payload["card"]
            return [("card", record["id"], json.dumps(record, separators=(",", ":"), sort_keys=True, ensure_ascii=False))]
        if kind in ("deck.delete", "card.delete"):
            return [(kind.split(".")[0], payload["id"], None)]
        if kind == "history.apply":
            result = []
            for change in payload["changes"]:
                if change.get("contextOnly") or change["entity"] not in ("deck", "card"):
                    continue
                after = change["after"]
                content = None if after is None else json.dumps(after, separators=(",", ":"), sort_keys=True, ensure_ascii=False)
                result.append((change["entity"], change["id"], content))
            return result
        return []

    @staticmethod
    def record_review_session(database, event, stored=False):
        match event["type"]:
            case "review.add" | "review.correct":
                reviews = [event["payload"]["review"]]
            case "history.apply":
                reviews = [change[side] for change in event["payload"]["changes"]
                           if change["entity"] == "review" for side in ("before", "after")
                           if change[side] is not None]
            case _:
                return
        for review in reviews:
            session = review_session(review, stored=stored)
            if session is None:
                continue
            session_id, deck_name, started = session
            started_at = started.isoformat(timespec="milliseconds")
            existing = database.execute("SELECT deck_name,started_at FROM review_sessions WHERE session_id=?",
                                        (session_id,)).fetchone()
            if existing and (existing["deck_name"] != deck_name or existing["started_at"] != started_at):
                raise ProtocolError("SESSION_CONFLICT", "This session identifier already has a different deck or start time. Refresh the originating client before syncing again.", 409)
            if not existing:
                database.execute("INSERT INTO review_sessions(session_id,deck_name,started_at) VALUES(?,?,?)",
                                 (session_id, deck_name, started_at))

    def valid_media(self, name, data, deadline=None):
        """Check attachment bytes against their content-addressed name and format."""
        if hashlib.sha256(data).hexdigest() != name.split(".")[0]:
            return False
        if name.endswith(".wav"):
            return valid_media_bytes(name, data)
        with decode_slot(self._decode_slots, deadline), decode_slot(_decode_slots, deadline):
            return valid_media_bytes(name, data)

    def check_stored_media(self, name, signature, deadline):
        """Read one stored attachment back and remember that its current bytes are valid."""
        if deadline is not None and time.monotonic() >= deadline:
            raise ProtocolError("REQUEST_TIMEOUT", "Checking this request's attachments took too long. Retry: attachments already checked are remembered.", 503)
        try:
            descriptor = os.open(self.media / name, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
            with os.fdopen(descriptor, "rb") as source:
                current = os.fstat(source.fileno())
                if not stat.S_ISREG(current.st_mode) or not 0 < current.st_size <= MEDIA_LIMIT:
                    raise OSError("invalid media file")
                data = source.read(MEDIA_LIMIT + 1)
            if not self.valid_media(name, data, deadline):
                raise ProtocolError("MEDIA_INVALID", "A referenced attachment is invalid. Restore valid media or recover this collection from a trusted backup.", 422)
        except OSError as failure:
            diagnostics.record(40, "media_validation_failed", **diagnostics.cause(failure))
            raise ProtocolError("MEDIA_STORAGE", "Cannot validate server attachment storage. Check server logs.", 500) from failure
        with self._media_validation_lock:
            self._validated_media[name] = signature
            self._validated_media.move_to_end(name)
            while len(self._validated_media) > MEDIA_CACHE_ENTRIES:
                self._validated_media.popitem(last=False)

    def media_sizes(self, event, deadline=None):
        """Return the size of every attachment an event references, each one checked.

        The count and byte limits are applied to file metadata before any
        attachment is read, so an oversized event costs no decoding.
        """
        names = event_media(event)
        if len(names) > PAGE_MEDIA_COUNT:
            raise ProtocolError("MEDIA_EVENT_LIMIT", "A card can reference at most 64 images and 64 MiB of attached data.", 413)
        result, unchecked = {}, []
        for name in sorted(names):
            try:
                metadata = (self.media / name).lstat()
            except OSError as failure:
                if failure.errno == errno.ENOENT:
                    raise ProtocolError("MEDIA_MISSING", "Upload the referenced image before sending its card.", 422) from failure
                diagnostics.record(40, "media_stat_failed", **diagnostics.cause(failure))
                raise ProtocolError("MEDIA_STORAGE", "Cannot inspect server attachment storage. Check server logs.", 500) from failure
            if not stat.S_ISREG(metadata.st_mode) or not 0 < metadata.st_size <= MEDIA_LIMIT:
                raise ProtocolError("MEDIA_STORAGE", "A referenced image is missing or invalid. Restore the server media file.", 422)
            signature = (metadata.st_dev, metadata.st_ino, metadata.st_size, metadata.st_mtime_ns, metadata.st_ctime_ns)
            with self._media_validation_lock:
                validated = self._validated_media.get(name) == signature
                if validated:
                    self._validated_media.move_to_end(name)
            if not validated:
                unchecked.append((name, signature))
            result[name] = metadata.st_size
        if sum(result.values()) > PAGE_MEDIA_LIMIT:
            raise ProtocolError("MEDIA_EVENT_LIMIT", "A card can reference at most 64 images and 64 MiB of attached data.", 413)
        for name, signature in unchecked:
            self.check_stored_media(name, signature, deadline)
        return result

    def media_budget(self, target, size):
        return self.budget.upload(target, size, ProtocolError)

    @staticmethod
    def record_subtree_conflicts(database, change, seq, base, initial_latest):
        # The deletion scope also includes descendants absent from the deleting device.
        if change["type"] not in ("deck.delete", "history.apply") or base >= initial_latest:
            return
        database.execute(
            "INSERT INTO content_conflicts(seq,entity,entity_id,previous_seq,previous_event_id,event_id) "
            "SELECT ?,h.entity,h.entity_id,h.seq,h.event_id,? "
            "FROM deletion_scopes AS d CROSS JOIN json_each(d.scope_json) AS root "
            "CROSS JOIN json_each(root.value) AS members CROSS JOIN json_each(members.value) AS item "
            "JOIN content_heads AS h ON h.entity=CASE members.key WHEN 'cards' THEN 'card' ELSE 'deck' END "
            "AND h.entity_id=item.key "
            "WHERE d.seq=? AND h.seq>? AND h.seq<=? AND h.content_json IS NOT NULL "
            "ON CONFLICT(seq,entity,entity_id) DO NOTHING",
            (seq, change["id"], seq, base, initial_latest))

    @staticmethod
    def conflict_summary(database):
        # Schedule repairs are automatic. Content conflicts require a shared decision.
        unresolved, resolved, repaired = database.execute(
            "SELECT COUNT(*) FILTER (WHERE d.seq IS NULL), COUNT(*) FILTER (WHERE d.seq IS NOT NULL), "
            "(SELECT COUNT(*) FROM graduation_resolutions) "
            "FROM content_conflicts c LEFT JOIN conflict_decisions d USING(seq,entity,entity_id) "
            "WHERE NOT EXISTS (SELECT 1 FROM graduation_resolutions g WHERE g.resolution_seq=c.seq)"
        ).fetchone()
        return {"open": unresolved, "resolved": resolved, "scheduleRepairs": repaired}

    @staticmethod
    def active_conflicts(database):
        conflicts = []
        size = 2
        rows = database.execute(
            "SELECT DISTINCT c.entity,c.entity_id FROM content_conflicts c "
            "WHERE NOT EXISTS (SELECT 1 FROM conflict_decisions d WHERE d.seq=c.seq "
            "AND d.entity=c.entity AND d.entity_id=c.entity_id) "
            "AND NOT EXISTS (SELECT 1 FROM graduation_resolutions g WHERE g.resolution_seq=c.seq) "
            "ORDER BY c.entity,c.entity_id")
        for row in rows:
            entry = {"entity": row[0], "id": row[1]}
            size += len(json.dumps(entry, separators=(",", ":"), ensure_ascii=False).encode()) + bool(conflicts)
            if size > MAX_ACTIVE_CONFLICT_BYTES:
                raise ProtocolError("CONFLICT_INDEX_LIMIT", "The active conflict index exceeds the sync response limit. Contact the server administrator and retain the local collection.", 413)
            conflicts.append(entry)
        return conflicts

    @staticmethod
    def conflict_version(database, seq, entity, identifier):
        row = database.execute("SELECT event_json FROM events WHERE seq=?", (seq,)).fetchone()
        if not row:
            raise ProtocolError("STORAGE_ERROR", "A conflict version is missing. Restore the master ledger.", 500)
        change = json.loads(row[0])
        record = None
        for kind, target, encoded in Store.content_targets(change, establish_deck=True):
            if kind == entity and target == identifier and encoded is not None:
                record = json.loads(encoded)
                break
        # A subtree deletion has no direct write for the individual descendant.
        return {"seq": seq, "deviceId": change["deviceId"], "createdAt": change["createdAt"], "record": record}

    @staticmethod
    def conflict_page(database, review, summary, cursor):
        status = review["status"]
        offset = min(review["offset"], max(0, summary[status] - 1))
        if "target" in review:
            target = review["target"]
            match = database.execute(
                "SELECT position FROM (SELECT c.entity,c.entity_id,"
                "ROW_NUMBER() OVER (ORDER BY c.seq DESC,c.entity DESC,c.entity_id DESC)-1 AS position "
                "FROM content_conflicts c LEFT JOIN conflict_decisions d USING(seq,entity,entity_id) "
                "WHERE d.seq IS NULL AND NOT EXISTS "
                "(SELECT 1 FROM graduation_resolutions g WHERE g.resolution_seq=c.seq)) "
                "WHERE entity=? AND entity_id=? ORDER BY position LIMIT 1",
                (target["entity"], target["id"])).fetchone()
            if match is None:
                raise ProtocolError("CONFLICT_CHANGED", "This record no longer has an open conflict. Sync to refresh the collection.", 409)
            offset = match[0]
        page = {"status": status, "offset": offset, "cursor": cursor}
        if not summary[status]:
            return page
        row = database.execute(
            "SELECT c.*,d.choice,d.decided_at,d.copy_id FROM content_conflicts c "
            "LEFT JOIN conflict_decisions d USING(seq,entity,entity_id) "
            "WHERE (d.seq IS NOT NULL)=? AND NOT EXISTS "
            "(SELECT 1 FROM graduation_resolutions g WHERE g.resolution_seq=c.seq) "
            "ORDER BY c.seq DESC,c.entity DESC,c.entity_id DESC LIMIT 1 OFFSET ?",
            (status == "resolved", offset)).fetchone()
        if row is None:
            raise ProtocolError("STORAGE_ERROR", "The conflict index is inconsistent. Inspect the master ledger.", 500)
        entity, identifier = row["entity"], row["entity_id"]
        page.update(seq=row["seq"], entity=entity, id=identifier,
                    earlier=Store.conflict_version(database, row["previous_seq"], entity, identifier),
                    incoming=Store.conflict_version(database, row["seq"], entity, identifier))
        head = database.execute("SELECT seq FROM content_heads WHERE entity=? AND entity_id=?", (entity, identifier)).fetchone()
        page["newer"] = bool(head and head[0] > row["seq"])
        if row["choice"]:
            page.update(choice=row["choice"], decidedAt=row["decided_at"], copyId=row["copy_id"])
        return page

    @staticmethod
    def own_mark(database, entity, identifier):
        """The last ordered mark on a record, surviving its deletion, and its last saved content."""
        marked, record = False, None
        for row in database.execute("SELECT event_json FROM events WHERE instr(event_json,?) ORDER BY seq", (identifier,)):
            for kind, target, encoded in Store.content_targets(json.loads(row[0]), establish_deck=True):
                if kind == entity and target == identifier and encoded is not None:
                    record = json.loads(encoded)
                    marked = record.get("localOnly", marked)
        return marked, record

    @staticmethod
    def local_only(database, entity, identifier):
        """Whether the last ordered mark on a record, or on a deck above it, reserves it for local models."""
        visited = set()
        while identifier and (entity, identifier) not in visited:
            visited.add((entity, identifier))
            marked, record = Store.own_mark(database, entity, identifier)
            if marked:
                return True
            if record is None:
                return False
            identifier = record.get("parentId", "") if entity == "deck" else record["deckId"]
            entity = "deck"
        return False

    def recovery_changes(self, database, entity, record, timestamp):
        """Create independent copies with fresh identifiers and schedules."""
        changes = []

        def append(kind, payload):
            change = {"id": str(uuid4()), "deviceId": self.collection_id, "createdAt": timestamp,
                      "type": kind, "payload": payload}
            changes.append((change, validate_event(change, self.collection_id)))

        identifier = str(uuid4())
        # A copy leaves its deck hierarchy, so inherited protection becomes its own mark.
        if self.local_only(database, entity, record["id"]):
            record = dict(record, localOnly=True)
        if entity == "deck":
            deck = dict(record, id=identifier, createdAt=timestamp, parentId="")
            append("deck.upsert", {"deck": deck})
        else:
            card = dict(record, id=identifier, createdAt=timestamp, modifiedAt=timestamp)
            if not database.execute("SELECT 1 FROM deck_parents WHERE deck_id=? AND deleted=0", (card["deckId"],)).fetchone():
                card["deckId"] = str(uuid4())
                append("deck.upsert", {"deck": {"id": card["deckId"], "name": "Recovered cards",
                                                "description": "", "parentId": "", "createdAt": timestamp}})
            variants = [{"id": str(uuid5(UUID(identifier), key)), "cardId": identifier, "key": key,
                         "due": timestamp, "reviewCount": 0, "stability": MIN_STABILITY_DAYS,
                         "difficulty": 0.5, "graduated": False} for key in card_keys(card)]
            append("card.upsert", {"card": card, "variants": variants, "freshVariantIds": [v["id"] for v in variants]})
        return identifier, changes

    def resolve_record(self, database, entity, identifier, record, timestamp):
        """Publish a decision on the original ID, preserving compatible schedules."""
        def change(kind, payload):
            event = {"id": str(uuid4()), "deviceId": self.collection_id, "createdAt": timestamp,
                     "type": kind, "payload": payload}
            return event, validate_event(event, self.collection_id)

        if record is None:
            if entity == "deck" and (database.execute(
                    "SELECT 1 FROM deck_parents WHERE parent_id=? AND deleted=0", (identifier,)).fetchone()
                    or database.execute("SELECT 1 FROM card_locations WHERE deck_id=? AND deleted=0", (identifier,)).fetchone()):
                raise ProtocolError("CONFLICT_CHANGED", "Move the remaining cards and subdecks before selecting deletion.", 409)
            return [change(entity + ".delete", {"id": identifier})]
        parent = record.get("parentId", "") if entity == "deck" else record["deckId"]
        missing = parent and not database.execute(
            "SELECT 1 FROM deck_parents WHERE deck_id=? AND deleted=0", (parent,)).fetchone()
        # The chosen version decides the content, never the mark: an old version may
        # predate it, and devices that applied a deletion need the event to carry it.
        record = {key: value for key, value in record.items() if key != "localOnly"}
        if self.own_mark(database, entity, identifier)[0] or (missing and self.local_only(database, "deck", parent)):
            record = dict(record, localOnly=True)
        if entity == "deck":
            if missing:
                record = dict(record, parentId="")
            elif parent and self.deck_would_cycle(database, identifier, parent):
                raise ProtocolError("INVALID_DECISION", "This move would make a deck its own ancestor. Choose a different parent.")
            return [change("deck.upsert", {"deck": record, "restore": True})]
        changes = []
        if missing:
            record = dict(record, deckId=str(uuid4()))
            changes.append(change("deck.upsert", {"deck": {"id": record["deckId"], "name": "Recovered cards",
                                                           "description": "", "createdAt": timestamp}}))
        variants, fresh = [], []
        for key in card_keys(record):
            variant_id = str(uuid5(UUID(identifier), key))
            row = database.execute("SELECT variant_json FROM graduation_heads WHERE variant_id=?", (variant_id,)).fetchone()
            if row:
                variants.append(json.loads(row[0]))
            else:
                variants.append({"id": variant_id, "cardId": identifier, "key": key, "due": timestamp,
                                 "reviewCount": 0, "stability": MIN_STABILITY_DAYS, "difficulty": 0.5, "graduated": False})
                fresh.append(variant_id)
        changes.append(change("card.upsert", {"card": record, "variants": variants,
                                              "freshVariantIds": fresh, "restore": True}))
        return changes

    def decide_conflict(self, database, decision, device, cursor, latest):
        if (not isinstance(decision, dict) or set(decision) - {"edits"} != {"seq", "entity", "id", "choice", "cursor"}
                or type(decision["seq"]) is not int or not 0 < decision["seq"] <= 9007199254740991
                or type(decision["cursor"]) is not int or not 0 <= decision["cursor"] <= 9007199254740991
                or decision["entity"] not in ("card", "deck") or not valid_uuid(decision["id"])
                or decision["choice"] not in ("keep", "earlier", "incoming", "use-earlier", "use-incoming",
                                               "merge-earlier", "merge-incoming")
                or ("edits" in decision) != decision["choice"].startswith("merge-")):
            raise ProtocolError("INVALID_DECISION", "Choose a valid conflict and recovery action.")
        key = (decision["seq"], decision["entity"], decision["id"])
        choice = decision["choice"]
        digest = hashlib.sha256(json.dumps(decision, sort_keys=True).encode()).hexdigest()
        existing = database.execute("SELECT choice,device_id FROM conflict_decisions WHERE seq=? AND entity=? AND entity_id=?", key).fetchone()
        if existing is not None:
            result = database.execute("SELECT request_hash FROM conflict_results WHERE seq=? AND entity=? AND entity_id=?", key).fetchone()
            if tuple(existing) == (choice, device) and (not result or result[0] == digest):
                return []
            raise ProtocolError("CONFLICT_CHANGED", "Another device resolved this conflict. Refresh the list.", 409)
        row = database.execute("SELECT previous_seq FROM content_conflicts WHERE seq=? AND entity=? AND entity_id=? "
                               "AND NOT EXISTS (SELECT 1 FROM graduation_resolutions WHERE resolution_seq=content_conflicts.seq)", key).fetchone()
        if not row or cursor != latest or decision["cursor"] != latest:
            raise ProtocolError("CONFLICT_CHANGED", "Sync and reopen the conflict before deciding.", 409)
        timestamp = datetime.now(timezone.utc).isoformat(timespec="milliseconds").replace("+00:00", "Z")
        copy_id, changes = None, []
        if choice.startswith(("use-", "merge-")):
            head = database.execute("SELECT seq FROM content_heads WHERE entity=? AND entity_id=?", key[1:]).fetchone()
            if head and head[0] > key[0]:
                raise ProtocolError("NEWER_PROPOSAL", "This record has newer changes. Keep the latest changes or recover a separate copy.", 409)
            source = row[0] if choice.endswith("-earlier") else key[0]
            record = self.conflict_version(database, source, key[1], key[2])["record"]
            if "edits" in decision:
                edits = decision["edits"]
                allowed = {"front", "back", "tags", "pointCount"} if key[1] == "card" else {"name", "description"}
                if record is None or not isinstance(edits, dict) or not edits or not edits.keys() <= allowed:
                    raise ProtocolError("INVALID_DECISION", "Edit the text of a saved version and try again.")
                record = dict(record, **edits)
                if key[1] == "card":
                    record["modifiedAt"] = timestamp
            changes = self.resolve_record(database, key[1], key[2], record, timestamp)
            database.execute("INSERT INTO conflict_results VALUES(?,?,?,?,?)", (*key, changes[-1][0]["id"], digest))
        elif choice != "keep":
            version = self.conflict_version(database, row[0] if choice == "earlier" else key[0], key[1], key[2])
            if version["record"] is None:
                raise ProtocolError("INVALID_DECISION", "A deletion cannot be copied. Choose a saved version.")
            copy_id, changes = self.recovery_changes(database, key[1], version["record"], timestamp)
        database.execute("INSERT INTO conflict_decisions VALUES(?,?,?,?,?,?,?)", (*key, choice, device, timestamp, copy_id))
        return changes

    def sync(self, body, deadline=None):
        if not isinstance(body, dict) or not valid_uuid(body.get("deviceId")):
            raise ProtocolError("INVALID_REQUEST", "Send a device UUID, cursor, and event array.")
        cursor, events = body.get("cursor"), body.get("events")
        if type(cursor) is not int or not isinstance(events, list):
            raise ProtocolError("INVALID_REQUEST", "The cursor must be an integer and events an array.")
        collection_id = body.get("collectionId")
        if collection_id is not None and not valid_uuid(collection_id):
            raise ProtocolError("INVALID_REQUEST", "The collection identifier is invalid.")
        if collection_id is not None and collection_id != self.collection_id:
            raise ProtocolError("COLLECTION_MISMATCH", "This collection belongs to a different sync account.", 409)
        if body["deviceId"] == self.collection_id:
            raise ProtocolError("INVALID_REQUEST", "This device identifier is reserved for the server's own events.")
        if len(events) > EVENT_LIMIT:
            raise ProtocolError("EVENT_LIMIT", "Send at most 100 events per batch.")
        if "seedEmptyCollection" in body and (body["seedEmptyCollection"] is not True or cursor != 0
                or not events or not collection_id or "conflictWorkspace" in body or "conflictReview" in body):
            raise ProtocolError("INVALID_REQUEST", "A collection seed requires a first batch and a verified collection ID.")
        if "reviewTimeline" in body and type(body["reviewTimeline"]) is not bool:
            raise ProtocolError("INVALID_REQUEST", "Review timeline support must be a boolean.")
        clock_offset_ms = body.get("reviewClockOffsetMs", 0)
        if type(clock_offset_ms) is not int or abs(clock_offset_ms) > 86400000:
            raise ProtocolError("INVALID_REQUEST", "Review clock adjustment must be whole milliseconds within one day.")
        workspace_operation = None
        if "conflictWorkspace" in body:
            workspace = body["conflictWorkspace"]
            if (not collection_id or events or "conflictReview" in body or not isinstance(workspace, dict)
                    or not workspace.keys() <= {"status", "offset", "limit", "target", "preview", "operation", "detailOffset"}
                    or workspace.get("status") not in ("open", "resolved")
                    or type(workspace.get("offset")) is not int or not 0 <= workspace["offset"] <= 9007199254740991
                    or type(workspace.get("limit")) is not int or not 1 <= workspace["limit"] <= 100):
                raise ProtocolError("INVALID_WORKSPACE", "Choose a valid conflict list and sync before submitting changes.")
            target = workspace.get("target")
            if target is not None and (not isinstance(target, dict) or not {"entity", "id"} <= target.keys()
                    or not target.keys() <= {"entity", "id", "seq"} or target["entity"] not in ("card", "deck")
                    or not valid_uuid(target["id"]) or ("seq" in target and
                    (type(target["seq"]) is not int or not 0 < target["seq"] <= 9007199254740991))):
                raise ProtocolError("INVALID_WORKSPACE", "Choose a valid conflict record and refresh the list.")
            detail_offset = workspace.get("detailOffset", 0)
            if type(detail_offset) is not int or detail_offset < 0 or (detail_offset and (not target or workspace["offset"])):
                raise ProtocolError("INVALID_WORKSPACE", "Refresh the selected versions to restart pagination.")
            preview = workspace.get("preview")
            if preview is not None and (not target or target["entity"] != "card"
                    or not isinstance(preview, dict) or set(preview) != {"sourceSeq", "edits", "devices"}
                    or type(preview["sourceSeq"]) is not int or preview["sourceSeq"] <= 0
                    or not isinstance(preview["edits"], dict) or not isinstance(preview["devices"], list)):
                raise ProtocolError("INVALID_WORKSPACE", "Choose a valid card version and review history for the preview.")
            if "operation" in workspace:
                if (target is not None or preview is not None or not isinstance(workspace["operation"], dict)
                        or workspace["status"] != ("resolved" if workspace["operation"].get("kind") == "reopen" else "open")):
                    raise ProtocolError("INVALID_WORKSPACE", "Resolve a batch without a separate preview target.")
                workspace_operation = workspace["operation"]
                if not isinstance(workspace_operation, dict):
                    raise ProtocolError("INVALID_WORKSPACE", "The batch operation must be an object.")
            else:
                with closing(self.connect()) as database:
                    database.execute("BEGIN")
                    latest = database.execute("SELECT COALESCE(MAX(seq),0) FROM events").fetchone()[0]
                    if cursor < 0 or cursor > latest:
                        raise ProtocolError("INVALID_CURSOR", "The cursor is outside the master ledger.")
                    result = conflict_workspace.workspace(database, workspace, latest, ProtocolError)
                    if target and target["entity"] == "card":
                        detail = result["detail"]
                        source_seq = preview["sourceSeq"] if preview is not None else next(
                            (version["seq"] for version in detail["versions"] if version["record"] is not None), None)
                        source = next((version["record"] for version in detail["versions"]
                                       if version["seq"] == source_seq), None)
                        if preview is not None and source is None:
                            raise ProtocolError("CONFLICT_CHANGED", "The selected saved version is unavailable. Refresh the conflict.", 409)
                        if source is not None:
                            changes = preview["edits"] if preview is not None else {}
                            if not changes.keys() <= {"front", "back", "tags", "deckId", "pointCount"}:
                                raise ProtocolError("INVALID_WORKSPACE", "The preview contains an unsupported card field.")
                            record = dict(source, **changes)
                            try:
                                plan = history_selection.prepare_history(database, target["id"], record,
                                    preview["devices"] if preview is not None else [],
                                    datetime.now(timezone.utc).isoformat(timespec="milliseconds").replace("+00:00", "Z"), card_keys)
                            except history_selection.HistorySelectionError as failure:
                                if preview is not None:
                                    raise ProtocolError("INVALID_WORKSPACE", str(failure)) from failure
                                detail["historyError"] = str(failure)
                                plan = {"devices": []}
                            if plan.get("warnings") and not preview:
                                detail["historyError"] = " ".join(plan["warnings"])[:4096]
                            detail["history"] = [{"deviceId": item["deviceId"], "count": item["reviewCount"]}
                                                 for item in plan["devices"]]
                            if preview is not None:
                                result["preview"] = {key: plan[key] for key in ("variants", "reviewCount", "warnings", "intervals")}
                    conflict_workspace.limit_page(result, detail_offset, ProtocolError)
                    database.commit()
                    return {"acceptedIds": [], "events": [], "cursor": cursor, "hasMore": False,
                            "collectionId": self.collection_id, "conflictWorkspace": result}
        review = body.get("conflictReview", {})
        if "conflictReview" in body and (
                not collection_id or not isinstance(review, dict) or not review.keys() <= {"status", "offset", "decision", "target"}
                or ("target" in review and (review.get("status") != "open" or "decision" in review
                    or not isinstance(review["target"], dict) or set(review["target"]) != {"entity", "id"}
                    or review["target"]["entity"] not in ("card", "deck") or not valid_uuid(review["target"]["id"])))
                or review.get("status") not in ("open", "resolved") or type(review.get("offset")) is not int
                or not 0 <= review["offset"] <= 9007199254740991
                or ("decision" in review and (events or review["status"] != "open"))):
            raise ProtocolError("INVALID_REQUEST", "Sync the bound collection before reviewing a conflict.")
        validated_changes = [(event, validate_event(event, body["deviceId"])) for event in events]
        if any(event["type"] == "conflict.reopen" for event, _ in validated_changes):
            raise ProtocolError("INVALID_EVENT", "Conflict reopening markers are created by the sync server.")
        batch_event_ids = {change["id"] for change, _ in validated_changes}
        origins = change_origins(body, batch_event_ids)
        if any("resolvedEventId" in event["payload"] for event, _ in validated_changes):
            raise ProtocolError("INVALID_EVENT", "Hierarchy repairs are created only by the server.")
        # Attachments are decoded before the write lock is taken, so the
        # transaction finds them already checked. It reports every attachment
        # error itself, in event order with the other rejections.
        for event, _ in validated_changes:
            try:
                self.media_sizes(event, deadline)
            except ProtocolError as failure:
                if failure.status == 503:
                    raise
        with closing(self.connect()) as database:
            database.execute("BEGIN IMMEDIATE")
            try:
                phase = GraduationProjection(database, self.collection_id, validate_event, stored_instant, ProtocolError)
                latest = database.execute("SELECT COALESCE(MAX(seq),0) FROM events").fetchone()[0]
                if body.get("seedEmptyCollection") and latest:
                    # A lost first response may cause the same batch to be retried.
                    first = database.execute("SELECT event_id FROM events ORDER BY seq LIMIT 1").fetchone()
                    if first[0] != events[0]["id"]:
                        raise ProtocolError("DESTINATION_NOT_EMPTY", "Choose an empty account for the local collection.", 409)
                initial_latest = latest
                if cursor < 0 or cursor > latest:
                    raise ProtocolError("INVALID_CURSOR", "The cursor is outside the master ledger.")
                accepted = []
                workspace_plans = []
                workspace_markers = {}
                workspace_batch_id = None
                if workspace_operation is not None:
                    workspace_batch_id = workspace_operation.get("batchId")
                    if not valid_uuid(workspace_batch_id):
                        raise ProtocolError("INVALID_WORKSPACE", "The batch identifier is invalid.")
                    request_hash = hashlib.sha256(json.dumps(workspace_operation, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode()).hexdigest()
                    existing = database.execute("SELECT request_hash,device_id FROM workspace_batches WHERE batch_id=?", (workspace_batch_id,)).fetchone()
                    if existing is not None:
                        if existing["request_hash"] != request_hash or existing["device_id"] != body["deviceId"]:
                            raise ProtocolError("CONFLICT_CHANGED", "This batch identifier belongs to a different decision. Refresh the conflict list.", 409)
                    else:
                        if cursor != latest:
                            raise ProtocolError("CONFLICT_CHANGED", "Sync and refresh the batch before confirming.", 409)
                        timestamp = datetime.now(timezone.utc).isoformat(timespec="milliseconds").replace("+00:00", "Z")
                        if workspace_operation.get("kind") == "reopen":
                            validated_changes, workspace_markers = conflict_workspace.prepare_reopen(
                                database, workspace_operation, latest, self, timestamp, ProtocolError,
                                validate_event, valid_uuid)
                            decisions, relationships = [], []
                        else:
                            validated_changes, workspace_plans, decisions, relationships = conflict_workspace.prepare_resolution(
                                database, workspace_operation, latest, self, timestamp, ProtocolError,
                                history_selection, card_keys, validate_event, valid_uuid)
                        database.execute("INSERT INTO workspace_batches VALUES(?,?,?,?,?)", (workspace_batch_id, request_hash,
                            body["deviceId"], json.dumps(workspace_operation, separators=(",", ":")), timestamp))
                        database.executemany("INSERT INTO workspace_copies VALUES(?,?,?,?,?)", relationships)
                        for seq, entity, identifier in decisions:
                            database.execute("INSERT INTO conflict_decisions VALUES(?,?,?,?,?,?,?)",
                                             (seq, entity, identifier, "workspace", body["deviceId"], timestamp, None))
                            database.execute("INSERT INTO workspace_resolution_incidents VALUES(?,?,?,?)",
                                             (seq, entity, identifier, workspace_batch_id))
                if "decision" in review:
                    validated_changes = self.decide_conflict(database, review["decision"], body["deviceId"], cursor, latest)
                for event, canonical in validated_changes:
                    existing = database.execute("SELECT event_json FROM events WHERE event_id=?", (event["id"],)).fetchone()
                    if existing and existing[0] != canonical:
                        raise Conflict()
                    if not existing:
                        self.media_sizes(event, deadline)
                        self.record_review_session(database, event)
                        event_seq = storage.append_master_change(database, event, canonical)
                        if event["type"] == "conflict.reopen":
                            payload = event["payload"]
                            marker = workspace_markers[event["id"]]
                            database.execute("INSERT INTO content_conflicts(seq,entity,entity_id,previous_seq,previous_event_id,event_id) VALUES(?,?,?,?,?,?)",
                                (event_seq, payload["entity"], payload["id"], marker["previousSeq"], marker["previousEventId"], event["id"]))
                            database.execute("INSERT INTO workspace_reopens VALUES(?,?,?,?,?,?)",
                                (event_seq, payload["resolutionSeq"], payload["entity"], payload["id"], marker["originalBatchId"], payload["batchId"]))
                        origin = origins.get(event["id"], {})
                        base = origin.get("cursor", cursor)
                        establish_deck = False
                        if event["type"] == "deck.upsert" and event["payload"].get("restoreDependency"):
                            # Creating or restoring a folder establishes a head. Referencing a live parent does not.
                            establish_deck = database.execute(
                                "SELECT 1 FROM deck_parents WHERE deck_id=? AND deleted=0",
                                (event["payload"]["deck"]["id"],)).fetchone() is None
                        for entity, entity_id, content in self.content_targets(event, establish_deck=establish_deck):
                            head = database.execute("SELECT seq,event_id,device_id,content_json FROM content_heads WHERE entity=? AND entity_id=?",
                                                    (entity, entity_id)).fetchone()
                            if (head is not None and head["seq"] > base and head["event_id"] not in batch_event_ids
                                    and not (head["event_id"] == origin.get("previousId") and head["device_id"] == event["deviceId"])
                                    and head["content_json"] != content):
                                database.execute("INSERT INTO content_conflicts(seq,entity,entity_id,previous_seq,previous_event_id,event_id) VALUES(?,?,?,?,?,?)",
                                                 (event_seq, entity, entity_id, head["seq"], head["event_id"], event["id"]))
                            database.execute("INSERT OR REPLACE INTO content_heads(entity,entity_id,seq,event_id,device_id,content_json) VALUES(?,?,?,?,?,?)",
                                             (entity, entity_id, event_seq, event["id"], event["deviceId"], content))
                        rejected_cards = []
                        corrections = self.project_event(database, event, event_seq, rejected_cards)
                        scope_row = database.execute("SELECT scope_json FROM deletion_scopes WHERE seq=?", (event_seq,)).fetchone()
                        conflict_workspace.index_change(database, event_seq, event,
                            self.content_targets(event, establish_deck=True),
                            json.loads(scope_row[0]) if scope_row else None, origin)
                        self.record_subtree_conflicts(database, event, event_seq, base, initial_latest)
                        if corrections:
                            self.append_repairs(database, event, corrections)
                        for card_id in rejected_cards:
                            self.append_card_deletion(database, event, card_id)
                        if history_selection.exclude_offline_review(database, event, base, clock_offset_ms):
                            phase.publish_current_schedule(event)
                            graduation_repair = None
                        else:
                            graduation_repair = phase.apply_change(
                                event, event_seq, body.get("reviewTimeline") is True, clock_offset_ms)
                        if graduation_repair:
                            phase.append_repair(event, graduation_repair)
                    if event["id"] in batch_event_ids and event["id"] not in accepted:
                        accepted.append(event["id"])
                for plan in workspace_plans:
                    history_selection.install_history(database, plan, workspace_batch_id)
                for indexed in database.execute("SELECT e.seq,e.event_json,d.scope_json FROM events e "
                                                "LEFT JOIN deletion_scopes d ON d.seq=e.seq WHERE e.seq>? ORDER BY e.seq",
                                                (initial_latest,)):
                    change = json.loads(indexed["event_json"])
                    conflict_workspace.index_change(database, indexed["seq"], change,
                        self.content_targets(change, establish_deck=True),
                        json.loads(indexed["scope_json"]) if indexed["scope_json"] else None)
                outgoing, response_bytes, media_sizes = [], 0, {}
                with closing(database.execute("SELECT seq,event_json FROM events WHERE seq>? ORDER BY seq LIMIT ?",
                                              (cursor, RESPONSE_LIMIT))) as rows:
                    for row in rows:
                        size = len(row["event_json"].encode()) + 64
                        if outgoing and response_bytes + size > RESPONSE_BYTES:
                            break
                        event = json.loads(row["event_json"])
                        assets = {**media_sizes, **self.media_sizes(event, deadline)}
                        if outgoing and (len(assets) > PAGE_MEDIA_COUNT or sum(assets.values()) > PAGE_MEDIA_LIMIT):
                            break
                        wrapper = {"seq": row["seq"], "event": event}
                        scope = database.execute("SELECT scope_json FROM deletion_scopes WHERE seq=?", (row["seq"],)).fetchone()
                        if scope:
                            wrapper["deletionScopes"] = json.loads(scope[0])
                        size += len(json.dumps(wrapper.get("deletionScopes", {}), separators=(",", ":")).encode())
                        if size > MAX_RESPONSE_BYTES:
                            raise ProtocolError("STORAGE_ERROR", "A stored deletion exceeds the supported download limit. Preserve the server database and contact its administrator.", 500)
                        if outgoing and response_bytes + size > RESPONSE_BYTES:
                            break
                        media_sizes = assets
                        outgoing.append(wrapper)
                        response_bytes += size
                next_cursor = outgoing[-1]["seq"] if outgoing else cursor
                latest = database.execute("SELECT COALESCE(MAX(seq),0) FROM events").fetchone()[0]
                conflicts = []
                conflict_count = 0
                hierarchy_count = 0
                if outgoing:
                    conflict_count = database.execute(
                        "SELECT COUNT(*) FROM content_conflicts AS c WHERE c.seq>? AND c.seq<=? "
                        "AND NOT EXISTS (SELECT 1 FROM graduation_resolutions AS g WHERE g.resolution_seq=c.seq)",
                        (cursor, next_cursor)).fetchone()[0]
                    conflicts = [dict(row) for row in database.execute(
                        "SELECT c.seq,c.event_id AS eventId,c.entity,c.entity_id AS id,"
                        "c.previous_seq AS previousSeq,c.previous_event_id AS previousEventId "
                        "FROM content_conflicts AS c WHERE c.seq>? AND c.seq<=? "
                        "AND NOT EXISTS (SELECT 1 FROM graduation_resolutions AS g WHERE g.resolution_seq=c.seq) "
                        "ORDER BY c.seq LIMIT 1000",
                        (cursor, next_cursor)).fetchall()]
                    hierarchy_count = database.execute(
                        "SELECT COUNT(*) FROM hierarchy_resolutions WHERE resolution_seq>? AND resolution_seq<=?",
                        (cursor, next_cursor)).fetchone()[0]
                response = {"acceptedIds": accepted, "events": outgoing, "cursor": next_cursor,
                            "hasMore": next_cursor < latest,
                            "media": sorted(media_sizes), "collectionId": self.collection_id,
                            "contentConflicts": conflicts, "contentConflictCount": conflict_count,
                            "hierarchyResolutionCount": hierarchy_count}
                if workspace_batch_id is not None:
                    response["workspaceBatchId"] = workspace_batch_id
                summary = self.conflict_summary(database)
                response["conflictSummary"] = summary
                response["activeConflicts"] = self.active_conflicts(database)
                if review and next_cursor == latest:
                    if response_bytes > RESPONSE_BYTES:
                        # A single oversized deletion can fill the transport envelope.
                        # Fetch its two historical versions on a separate round trip.
                        assert outgoing
                        response["hasMore"] = True
                    else:
                        response["conflictReview"] = self.conflict_page(database, review, summary, latest)
                if len(json.dumps(response, separators=(",", ":"), ensure_ascii=False, allow_nan=False).encode()) > MAX_RESPONSE_BYTES:
                    raise ProtocolError("SYNC_RESPONSE_LIMIT", "The sync response exceeds the supported size. Contact the server administrator and retain the local collection.", 413)
                if latest > initial_latest or "decision" in review:
                    self.budget.check_database(database, ProtocolError)
                database.commit()
                return response
            except BaseException:
                database.rollback()
                raise


def decode_json(data):
    def invalid_constant(_):
        raise ValueError("nonfinite JSON number")
    def unique_keys(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise ValueError("duplicate JSON key")
            result[key] = value
        return result
    return json.loads(data, parse_constant=invalid_constant, object_pairs_hook=unique_keys)


class Handler(BaseHTTPRequestHandler):
    store = None
    accounts = None

    def setup(self):
        super().setup()
        self.connection.settimeout(20)
        self._request_store = None
        self._token = None
        self._request_id = uuid4().hex
        diagnostics.set_request_id(self._request_id)
        self._started_at = time.monotonic()
        # Work that outlives the connection stops here too (Store.sync).
        self._expires_at = self._started_at + REQUEST_SECONDS
        self._deadline = threading.Timer(REQUEST_SECONDS, self.expire_request)
        self._deadline.daemon = True
        self._deadline.start()
        diagnostics.record(10, "connection_opened")

    def expire_request(self):
        # Shutdown interrupts buffered header/body reads as well as blocked writes.
        try:
            self.connection.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass  # A peer may have closed the socket at the deadline.

    def handle(self):
        try:
            super().handle()
        except (ConnectionError, TimeoutError):
            diagnostics.record(20, "disconnected")
        except Exception as failure:
            diagnostics.record(40, "request_exception", **diagnostics.cause(failure))
            self.close_connection = True

    def finish(self):
        self._deadline.cancel()
        try:
            super().finish()
        finally:
            if self._request_store is not None:
                self._request_store.request_slots.release()
                self._request_store = None
            diagnostics.set_request_id(None)

    def origin(self):
        """Who a log record is attributed to: the client's address and, once known, its token.

        The address is the proxy's client when the peer is a local proxy, and
        is logged only after it parses as an address. The token is named by
        the digest prefix that the operator's device list shows.
        """
        peer = self.client_address[0]
        headers = getattr(self, "headers", None)
        forwarded = headers.get("X-Forwarded-For") if headers is not None else None
        client = peer
        try:
            if forwarded and ipaddress.ip_address(peer).is_loopback:
                client = str(ipaddress.ip_address(forwarded.rpartition(",")[2].strip()))
        except ValueError:
            pass
        return {"client": client} if self._token is None else {"client": client, "token": self._token}

    def log_request(self, code="-", size="-"):
        path = getattr(self, "path", "").partition("?")[0]
        route = path if path in ("/health", "/ready", "/v1/authorize", "/v1/info", "/v1/sync") else ("/v1/media/{id}" if MEDIA_RE.fullmatch(path) else "other")
        diagnostics.record(20, "request", request_id=self._request_id, route=route, status=code,
                           duration_ms=round((time.monotonic() - self._started_at) * 1000), **self.origin())

    def log_message(self, *_args):
        # Raw HTTP headers and user content never enter the server log.
        pass

    def send_json(self, status, value, *, body=True):
        data = json.dumps(value, separators=(",", ":"), ensure_ascii=False, allow_nan=False).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Request-ID", self._request_id)
        if status in (429, 503):
            self.send_header("Retry-After", "5")
        self.end_headers()
        if body:
            self.wfile.write(data)

    def send_error_value(self, failure, *, body=True):
        origin = self.origin()
        fields = {"request_id": self._request_id, "code": failure.code, "status": failure.status, **origin}
        if failure.status >= 500:
            diagnostics.record(40, "request_failed", **fields)
        else:
            # A client that repeats one rejection cannot push older records out of the log.
            diagnostics.record_limited(30, "request_failed", (origin["client"], failure.code), **fields)
        self.send_json(failure.status, {"error": {"code": failure.code, "message": failure.message, "requestId": self._request_id}}, body=body)

    def request_path(self, *, body=True):
        """Return the request's path, or answer 400 and return None for an unparsable target."""
        try:
            return urlsplit(self.path).path
        except ValueError:
            self.send_error_value(ProtocolError("INVALID_REQUEST", "The request target is not a valid path."), body=body)
            return None

    def authenticated(self, *, body=True):
        """Return the store the bearer token belongs to, or answer 401 or 503 and return None."""
        if self.accounts is not None:
            store, digest = self.accounts.identify(self.headers.get("Authorization"))
        elif TOKEN:
            supplied = self.headers.get("Authorization", "").encode()
            expected = ("Bearer " + TOKEN).encode()
            matches = hmac.compare_digest(supplied, expected)
            store, digest = (self.store, hashlib.sha256(TOKEN.encode()).hexdigest()) if matches else (None, None)
        else:
            self.send_error_value(ProtocolError("SERVER_NOT_CONFIGURED", "Configure a server access token.", 503), body=body)
            return None
        if store is None:
            self.send_error_value(ProtocolError("UNAUTHORIZED", "Use the server's configured access token.", 401), body=body)
            return None
        self._token = digest[:12]
        return store

    def authorized(self, *, body=True):
        """Authenticate and take one of the account's request slots for this request."""
        store = self.authenticated(body=body)
        if store is None:
            return None
        assert self._request_store is None
        if not store.request_slots.acquire(blocking=False):
            self.send_error_value(ProtocolError("ACCOUNT_BUSY", "This account has too many active requests. Retry shortly.", 429), body=body)
            return None
        self._request_store = store
        return store

    def collection_matches(self, store, *, required, body=True):
        supplied = self.headers.get("X-BetterFlash-Collection")
        if supplied is None and not required:
            return True
        if supplied != store.collection_id:
            self.send_error_value(ProtocolError("COLLECTION_MISMATCH", "This collection belongs to a different sync account.", 409), body=body)
            return False
        return True

    def read_body(self, limit):
        if self.headers.get("Transfer-Encoding"):
            raise ProtocolError("BODY_ENCODING", "Send an explicit Content-Length.")
        try:
            length = int(self.headers.get("Content-Length", "-1"))
        except ValueError:
            length = -1
        if length < 0:
            raise ProtocolError("BODY_LENGTH", "Send an explicit Content-Length.", 411)
        if length > limit:
            raise ProtocolError("BODY_LIMIT", "The request exceeds the size limit.", 413)
        try:
            data = self.rfile.read(length)
        except TimeoutError:
            raise ProtocolError("BODY_TIMEOUT", "The request body did not arrive in time.", 408) from None
        if len(data) != length:
            raise ProtocolError("BODY_INCOMPLETE", "The request body ended early.")
        return data

    def get_media(self, *, body):
        path = self.request_path(body=body)
        if path is None:
            return
        if path == "/health":
            self.send_json(200, {"ok": True, **RELEASE}, body=body)
            return
        if path == "/v1/authorize":
            # A reverse proxy asks this before it accepts a request body, so it
            # answers from the token alone and holds no account request slot.
            if self.authenticated(body=body) is not None:
                self.send_json(200, {"ok": True}, body=body)
            return
        if path == "/ready":
            store = self.authorized(body=body)
            if store is not None:
                try:
                    storage.readiness(store)
                except (OSError, sqlite3.Error, ValueError) as failure:
                    diagnostics.record(40, "readiness_failed", **diagnostics.cause(failure))
                    self.send_error_value(ProtocolError("STORAGE_UNAVAILABLE", "Account storage is unavailable. Inspect server storage and logs.", 503), body=body)
                else:
                    self.send_json(200, {"ok": True}, body=body)
            return
        if path == "/v1/info":
            store = self.authorized(body=body)
            if store is not None:
                try:
                    with closing(store.connect()) as database:
                        summary = store.conflict_summary(database)
                        first = database.execute("SELECT event_id FROM events ORDER BY seq LIMIT 1").fetchone()
                except (OSError, sqlite3.Error) as failure:
                    diagnostics.record(40, "info_storage_failed", request_id=self._request_id, **diagnostics.cause(failure))
                    self.send_error_value(ProtocolError("STORAGE_ERROR", "Cannot read sync account status. Check server storage and logs, then retry.", 500), body=body)
                else:
                    self.send_json(200, {"collectionId": store.collection_id, "protocolVersion": PROTOCOL_VERSION,
                                         "firstEventId": first[0] if first else "",
                                         "serverTimeMs": time.time_ns() // 1_000_000, "conflictSummary": summary,
                                         "capabilities": ["independent-schedules", "hierarchy-repair", "short-interval-schedules", "numbered-cloze-markers", "conflict-recovery", "review-timeline", "resolve-in-place", "active-conflicts", "conflict-workspace", "seed-empty-collection"]}, body=body)
            return
        match = MEDIA_RE.fullmatch(path)
        if not match:
            self.send_error_value(ProtocolError("NOT_FOUND", "The endpoint was not found.", 404), body=body)
            return
        store = self.authorized(body=body)
        if store is None:
            return
        if not self.collection_matches(store, required=False, body=body):
            return
        filename = match.group(1)
        file = store.media / filename
        try:
            descriptor = os.open(file, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
        except OSError as failure:
            if failure.errno in (errno.ENOENT, errno.ELOOP):
                self.send_error_value(ProtocolError("MEDIA_NOT_FOUND", "The attached image was not found. Restore it from a backup or upload it again.", 404), body=body)
            else:
                diagnostics.record(40, "media_open_failed", request_id=self._request_id, **diagnostics.cause(failure))
                self.send_error_value(ProtocolError("MEDIA_STORAGE", "Cannot read server attachment storage. Check server logs and storage.", 500), body=body)
            return
        with os.fdopen(descriptor, "rb") as source:
            metadata = os.fstat(source.fileno())
            length = metadata.st_size
            if not stat.S_ISREG(metadata.st_mode) or not 0 < length <= MEDIA_LIMIT:
                self.send_error_value(ProtocolError("MEDIA_SIZE", "Stored attachment is empty, oversized or not a regular file. Restore it from backup.", 413), body=body)
                return
            self.send_response(200)
            self.send_header("X-Request-ID", self._request_id)
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Type", self.media_type(filename))
            self.send_header("Content-Length", str(length))
            self.end_headers()
            if body:
                while chunk := source.read(64 * 1024):
                    self.wfile.write(chunk)

    def do_GET(self):
        self.get_media(body=True)

    def do_HEAD(self):
        self.get_media(body=False)

    def do_PUT(self):
        path = self.request_path()
        if path is None:
            return
        match = MEDIA_RE.fullmatch(path)
        if not match:
            self.send_error_value(ProtocolError("NOT_FOUND", "The endpoint was not found.", 404))
            return
        store = self.authorized()
        if store is None:
            return
        if not self.collection_matches(store, required=True):
            return
        temporary = None
        try:
            data = self.read_body(MEDIA_LIMIT)
            if not data or not store.valid_media(match.group(1), data, self._expires_at):
                raise ProtocolError("MEDIA_INVALID", "The media bytes do not match the filename or supported format.", 422)
            target = store.media / match.group(1)
            with store.media_budget(target, len(data)):
                if target.is_symlink():
                    raise ProtocolError("MEDIA_PATH", "The stored image path is invalid.", 409)
                with tempfile.NamedTemporaryFile(dir=store.media, delete=False) as output:
                    temporary = Path(output.name)
                    if output.write(data) != len(data):
                        raise OSError("Incomplete media write")
                    output.flush()
                    os.fsync(output.fileno())
                os.replace(temporary, target)
                temporary = None
                directory = os.open(store.media, os.O_RDONLY | os.O_DIRECTORY)
                try:
                    os.fsync(directory)
                finally:
                    os.close(directory)
        except ProtocolError as failure:
            self.send_error_value(failure)
        except OSError as failure:
            diagnostics.record(40, "media_write_failed", request_id=self._request_id, **diagnostics.cause(failure))
            if failure.errno in (errno.ENOSPC, errno.EDQUOT):
                self.send_error_value(ProtocolError("STORAGE_FULL", "Free server storage and retry the attachment upload.", 507))
            else:
                self.send_error_value(ProtocolError("MEDIA_STORAGE", "Cannot save the attachment. Check server storage and logs, then retry.", 500))
        else:
            self.send_json(201, {"filename": target.name})
        finally:
            if temporary is not None:
                temporary.unlink(missing_ok=True)

    def do_POST(self):
        path = self.request_path()
        if path is None:
            return
        if path != "/v1/sync":
            self.send_error_value(ProtocolError("NOT_FOUND", "The endpoint was not found.", 404))
            return
        store = self.authorized()
        if store is None:
            return
        try:
            body = decode_json(self.read_body(BODY_LIMIT))
            if self.headers.get("X-BetterFlash-Protocol") != str(PROTOCOL_VERSION):
                raise ProtocolError("CLIENT_UPGRADE_REQUIRED", "Upgrade every synced client to protocol 5 with short-interval schedules and numbered cloze markers before syncing this collection.", 426)
            result = store.sync(body, deadline=self._expires_at)
        except ProtocolError as failure:
            self.send_error_value(failure)
        except (ValueError, UnicodeError, RecursionError):
            self.send_error_value(ProtocolError("INVALID_JSON", "Send a valid JSON sync request."))
        except (sqlite3.Error, OSError) as failure:
            diagnostics.record(40, "sync_storage_failed", request_id=self._request_id, **diagnostics.cause(failure))
            full = getattr(failure, "sqlite_errorcode", None) == sqlite3.SQLITE_FULL or getattr(failure, "errno", None) in (errno.ENOSPC, errno.EDQUOT)
            code = "STORAGE_FULL" if full else "STORAGE_ERROR"
            message = ("Server storage is full. Free space and retry. Local changes remain saved." if full else
                       "Cannot complete synchronization. Check server storage and logs, then retry. Local changes remain saved.")
            self.send_error_value(ProtocolError(code, message, 507 if full else 500))
        else:
            self.send_json(200, result)

    @staticmethod
    def media_type(name):
        return {".png": "image/png", ".jpg": "image/jpeg", ".jpeg": "image/jpeg",
                ".webp": "image/webp", ".gif": "image/gif", ".wav": "audio/wav"}[Path(name).suffix]


class BoundedHTTPServer(ThreadingHTTPServer):
    """Limit request threads so large authenticated uploads cannot exhaust memory."""

    daemon_threads = True

    def __init__(self, *args, max_workers=MAX_WORKERS, **kwargs):
        super().__init__(*args, **kwargs)
        self.worker_slots = threading.BoundedSemaphore(max_workers)

    def handle_error(self, request, client_address):
        failure = sys.exception()
        diagnostics.record(40, "request_handler_exception", **diagnostics.cause(failure))

    def process_request(self, request, client_address):
        if not self.worker_slots.acquire(blocking=False):
            try:
                request.settimeout(1)
                request_id = uuid4().hex
                diagnostics.record_limited(30, "server_busy", ("server_busy",), request_id=request_id)
                data = json.dumps({"error": {"code": "SERVER_BUSY", "message": "Server is busy. Retry shortly.", "requestId": request_id}}).encode()
                request.sendall(b"HTTP/1.1 503 Service Unavailable\r\n"
                                b"Content-Type: application/json\r\n"
                                b"Content-Length: " + str(len(data)).encode() + b"\r\n"
                                b"X-Request-ID: " + request_id.encode() + b"\r\nRetry-After: 5\r\nConnection: close\r\n\r\n"
                                + data)
            except OSError:
                pass
            finally:
                request.close()
            return
        try:
            super().process_request(request, client_address)
        except BaseException:
            self.worker_slots.release()
            raise

    def process_request_thread(self, request, client_address):
        try:
            super().process_request_thread(request, client_address)
        finally:
            self.worker_slots.release()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--listen", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--database")
    parser.add_argument("--media")
    parser.add_argument("--accounts-file")
    parser.add_argument("--data-dir")
    parser.add_argument("--initialize-storage", action="store_true")
    parser.add_argument("--sqlite-wal-fix-verified", action="store_true")
    arguments = parser.parse_args()
    journal_mode = storage.require_sqlite(arguments.sqlite_wal_fix_verified)
    if journal_mode != "WAL":
        print(f"SYNC_SQLITE: SQLite {sqlite3.sqlite_version} uses DELETE journaling because its WAL fix is unverified.", file=sys.stderr, flush=True)
    os.umask(0o077)
    try:
        storage.require_temporary_directory()
    except (OSError, ValueError) as failure:
        raise SystemExit(f"SYNC_SQLITE_TMPDIR: {failure}") from None
    account_mode = arguments.accounts_file is not None or arguments.data_dir is not None
    explicit_legacy_storage = arguments.database is not None or arguments.media is not None
    if account_mode and (arguments.accounts_file is None or arguments.data_dir is None):
        raise SystemExit("SYNC_ACCOUNTS: --accounts-file and --data-dir must be supplied together.")
    if account_mode and (explicit_legacy_storage or TOKEN):
        raise SystemExit("SYNC_ACCOUNTS: Account mode cannot be combined with legacy token or storage options.")
    try:
        diagnostics.configure(arguments.data_dir or str(Path(arguments.database or "betterflash-sync.sqlite3").absolute().parent))
    except (OSError, RuntimeError, ValueError) as failure:
        raise SystemExit(f"SYNC_LOG: {failure}") from failure
    diagnostics.record(20, "startup", journal_mode=journal_mode, sqlite_version=sqlite3.sqlite_version,
                       pillow_version=Image.__version__)
    with ExitStack() as locks:
        try:
            serve(arguments, account_mode, journal_mode, locks)
        except (OSError, sqlite3.Error, ProtocolError) as failure:
            diagnostics.record(40, "startup_failed", **diagnostics.cause(failure))
            raise SystemExit(f"SYNC_STARTUP: {failure}. Check state paths, permissions, port and other running instances.") from None


def serve(arguments, account_mode, journal_mode, locks):
    if not account_mode:
        if len(TOKEN) < 24 or "\n" in TOKEN or "\r" in TOKEN:
            raise SystemExit("SYNC_TOKEN: Set BETTERFLASH_SYNC_TOKEN to at least 24 characters.")
        Handler.accounts = None
        root = Path(arguments.database or "betterflash-sync.sqlite3").absolute().parent
        if arguments.initialize_storage:
            root.mkdir(parents=True, exist_ok=True)
        locks.enter_context(storage.exclusive(root))
        Handler.store = Store(arguments.database or "betterflash-sync.sqlite3",
                              arguments.media or "betterflash-media", initialize=arguments.initialize_storage, journal_mode=journal_mode)
    else:
        Handler.store = None
        Handler.accounts = Accounts(arguments.accounts_file, arguments.data_dir, initialize=arguments.initialize_storage, journal_mode=journal_mode, locks=locks)
    if arguments.initialize_storage:
        print("Storage initialized. Start again without --initialize-storage to serve.", flush=True)
        return
    server = BoundedHTTPServer((arguments.listen, arguments.port), Handler)
    print(f"BetterFlash sync listening on http://{arguments.listen}:{server.server_port}", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
        diagnostics.record(20, "shutdown")


if __name__ == "__main__":
    main()
