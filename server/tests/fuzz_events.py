#!/usr/bin/env python3
"""Feed damaged requests to the server's request validation.

Whatever a device sends, decoding and validating it must either accept it or
refuse it in one of the ways the request handler turns into a 4xx answer. Any
other exception would reach the device as an internal error, so it fails here.

  fuzz_events.py [--seconds N] [--seed N]

A failure prints the seed and the input. The same seed replays the same inputs.
"""
import argparse
import copy
import json
from pathlib import Path
import random
import sys
import time
from uuid import UUID, uuid5

sys.path.insert(0, str(Path(__file__).parents[1]))
import main

DEVICE = "00000000-0000-4000-8000-000000000001"
DECK, CARD, REVIEW, EVENT = (str(UUID(int=n, version=4)) for n in range(2, 6))
VARIANT = str(uuid5(UUID(CARD), "c1"))
WHEN = "2026-01-02T03:04:05.000Z"
LATER = "2026-01-03T03:04:05.000Z"

# What the request handler answers with a 4xx (Handler.do_POST).
REFUSALS = (main.ProtocolError, ValueError, UnicodeError, RecursionError)

HOSTILE = (
    None, True, False, 0, -1, 1, 1.5, 1e308, 2**63, 10**400, "", " ", "\0", "\ud800", "é" * 50, "x" * 5000,
    [], {}, [[]], {"id": None}, WHEN, "0001-01-01T00:00:00+23:59", "9999-12-31T23:59:59-23:59",
    "[cloze1:a|b]", "[cloze1:" * 40, "media:" + "0" * 64 + ".png", DECK, CARD, VARIANT, "c1", "forward",
)


def seeds():
    """One plausible event of each kind, as starting points for damage."""
    deck = {"id": DECK, "name": "Deck", "parentId": "", "description": "", "createdAt": WHEN, "tagVocabulary": ["one"]}
    card = {"id": CARD, "deckId": DECK, "kind": "cloze", "front": "[cloze1:a|b] ![x](media:" + "0" * 64 + ".png)",
            "back": "", "tags": "one two", "pointCount": 1, "createdAt": WHEN, "modifiedAt": LATER,
            "narrations": {"c1/front": "0" * 64 + ".wav"}, "narrationFingerprints": {"c1/front": "0" * 64}}
    variant = {"id": VARIANT, "cardId": CARD, "key": "c1", "due": LATER, "reviewCount": 1,
               "stability": 2.5, "difficulty": 0.5, "graduated": True}
    review = {"id": REVIEW, "cardId": CARD, "variantId": VARIANT, "deckName": "Deck", "grade": 3,
              "recallFraction": 1, "responseSeconds": 1, "reviewedAt": WHEN, "due": LATER,
              "sessionId": EVENT, "sessionDeckName": "Deck", "sessionStartedAt": WHEN}
    payloads = {
        "deck.upsert": {"deck": deck, "restore": True},
        "deck.delete": {"id": DECK},
        "card.upsert": {"card": card, "variants": [variant], "restore": True, "freshVariantIds": [VARIANT]},
        "card.delete": {"id": CARD},
        "review.add": {"review": review, "variant": variant},
        "review.correct": {"review": review, "variant": variant, "previousReview": review, "previousVariant": variant},
        "variant.upsert": {"variant": variant, "reset": False},
        "history.apply": {"changes": [
            {"entity": "deck", "id": DECK, "before": None, "after": deck},
            {"entity": "card", "id": CARD, "before": card, "after": None},
            {"entity": "variant", "id": VARIANT, "before": None, "after": variant, "contextOnly": True},
            {"entity": "owner", "id": VARIANT, "before": None, "after": {"id": VARIANT, "reviewId": REVIEW}, "contextOnly": True},
            {"entity": "review", "id": REVIEW, "before": None, "after": review},
        ]},
        "conflict.reopen": {"entity": "card", "id": CARD, "resolutionSeq": 1, "batchId": EVENT},
    }
    assert payloads.keys() == main.EVENT_TYPES
    return [{"id": EVENT, "deviceId": DEVICE, "type": kind, "createdAt": WHEN, "payload": payload}
            for kind, payload in payloads.items()]


def places(value):
    """Every (container, key) in a JSON value."""
    found, pending = [], [value]
    while pending:
        container = pending.pop()
        keys = container.keys() if isinstance(container, dict) else range(len(container))
        for key in keys:
            found.append((container, key))
            if isinstance(container[key], (dict, list)):
                pending.append(container[key])
    return found


def damage(rng, event):
    """Change one to three places of an event."""
    for _ in range(rng.randint(1, 3)):
        container, key = rng.choice(places(event))
        match rng.randrange(5):
            case 0:
                del container[key]
                if not event:
                    return
            case 1:
                other, source = rng.choice(places(event))
                container[key] = copy.deepcopy(other[source])
            case 2 if isinstance(container[key], str) and container[key]:
                text = container[key]
                at = rng.randrange(len(text))
                container[key] = text[:at] + rng.choice("\0[]|\\:/é9-") + text[at + rng.randrange(2):]
            case 3 if isinstance(container, dict):
                container[rng.choice(("id", "restore", "extra", "narrations", "due", "deletionScopes"))] = copy.deepcopy(rng.choice(HOSTILE))
            case _:
                container[key] = copy.deepcopy(rng.choice(HOSTILE))


def encoded(rng, event):
    data = bytearray(json.dumps(event).encode())
    # Now and then the damage is in the bytes, below what JSON can express.
    if rng.random() < 0.1:
        for _ in range(rng.randint(1, 4)):
            data[rng.randrange(len(data))] = rng.randrange(256)
    return bytes(data)


def check(data):
    """Return whether the event was accepted; raise on anything but a refusal."""
    try:
        event = main.decode_json(data)
        main.validate_event(event, DEVICE)
        main.event_media(event)
    except REFUSALS:
        return False
    return True


def run(seconds, seed):
    rng = random.Random(seed)
    originals = seeds()
    for event in originals:
        main.validate_event(event, DEVICE)
    deadline = time.monotonic() + seconds
    tried = accepted = 0
    while time.monotonic() < deadline:
        event = copy.deepcopy(rng.choice(originals))
        damage(rng, event)
        data = encoded(rng, event)
        tried += 1
        try:
            accepted += check(data)
        except Exception:
            print(f"fuzz: input {tried} of seed {seed} was neither accepted nor refused:\n{data!r}", file=sys.stderr)
            raise
    print(f"fuzz: seed {seed}, {tried} damaged events, {accepted} still valid, {tried - accepted} refused, no other outcome")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--seconds", type=float, default=20)
    parser.add_argument("--seed", type=int, default=random.SystemRandom().randrange(2**32))
    arguments = parser.parse_args()
    run(arguments.seconds, arguments.seed)
