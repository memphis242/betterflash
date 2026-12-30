from pathlib import Path
import sys
import unittest
from uuid import uuid4, uuid5, UUID

sys.path.insert(0, str(Path(__file__).parents[1]))
import main


class ValidationEdgeTests(unittest.TestCase):
    def reject(self, operation, code='INVALID_EVENT'):
        with self.assertRaises(main.ProtocolError) as caught:
            operation()
        self.assertEqual(caught.exception.code, code)

    def test_dates_and_text_boundaries(self):
        for value in (None, '', '2026-02-30T00:00:00Z', '0001-01-01T00:00:00+14:00', '2026-01-01T00:00:00.1234Z'):
            with self.subTest(value=value): self.reject(lambda: main.instant(value))
        for value in ('bad', '2026-01-01T24:01Z', '0001-01-01T00:00+16:00', 'x' * 41, None):
            with self.subTest(value=value): self.reject(lambda: main.stored_instant(value), 'STORAGE_ERROR')
        for value in (None, '', '\0', '\ud800', 'abcd'):
            with self.subTest(value=value): self.reject(lambda: main.text({'x': value}, 'x', 3, True))
        for value in (True, float('nan'), float('inf'), -1, 1.5):
            with self.subTest(value=value): self.reject(lambda: main.number({'x': value}, 'x', 0, 1, True))

    def test_deck_vocabulary_rejections(self):
        deck = {'id': str(uuid4()), 'name': 'deck', 'description': '', 'createdAt': '2026-01-01T00:00:00Z'}
        for tags in ('string', [1], [''], ['a,b'], ['\ud800'], ['check-correctness'], ['TAG', 'tag'], ['a\n']):
            with self.subTest(tags=tags): self.reject(lambda: main.validate_deck(dict(deck, tagVocabulary=tags)))
        self.reject(lambda: main.validate_deck(dict(deck, parentId=deck['id'])))

    def test_local_only_mark_must_be_a_boolean(self):
        deck = {'id': str(uuid4()), 'name': 'deck', 'description': '', 'createdAt': '2026-01-01T00:00:00Z'}
        card = {'id': str(uuid4()), 'deckId': deck['id'], 'kind': 'basic', 'front': 'question', 'back': 'answer',
                'tags': '', 'pointCount': 1}
        for mark in (True, False):
            main.validate_deck(dict(deck, localOnly=mark))
            main.card_keys(dict(card, localOnly=mark))
        for mark in (None, 0, 1, '', 'true', [], {}):
            with self.subTest(mark=mark):
                self.reject(lambda: main.validate_deck(dict(deck, localOnly=mark)))
                self.reject(lambda: main.card_keys(dict(card, localOnly=mark)))
                for entity, record in (('deck', deck), ('card', card)):
                    self.reject(lambda: main.validate_history({'changes': [
                        {'entity': entity, 'id': record['id'], 'before': None, 'after': dict(record, localOnly=mark)}]}))

    def test_variant_and_session_validation(self):
        card = str(uuid4())
        variant = {'id': str(uuid5(UUID(card), 'forward')), 'cardId': card, 'key': 'forward', 'due': '2026-01-01T00:00:00Z', 'reviewCount': 1, 'stability': 1, 'difficulty': .5, 'graduated': True}
        main.validate_variant(variant)
        for change in ({'key': 'c0'}, {'id': str(uuid4())}, {'graduated': 1}, {'reviewCount': 0}, {'graduated': False}):
            with self.subTest(change=change): self.reject(lambda: main.validate_variant(dict(variant, **change)))
        self.assertIsNone(main.review_session({}))
        self.reject(lambda: main.review_session({'sessionId': str(uuid4())}))

    def test_history_and_media_validation(self):
        uid = str(uuid4())
        for payload in ({}, {'changes': []}, {'changes': [None]}, {'changes': [{'entity': 'owner', 'id': uid, 'before': None, 'after': None}]}, {'changes': [{'entity': 'invalid', 'id': uid, 'before': None, 'after': {}}]}):
            with self.subTest(payload=payload): self.reject(lambda: main.validate_history(payload))
        self.reject(lambda: main.card_media({'front': 'media:not-a-hash', 'back': ''}), 'MEDIA_REFERENCE')
        self.reject(lambda: main.card_media({'front': '', 'back': '', 'narrations': {'forward': 'bad'}}), 'MEDIA_REFERENCE')
        self.assertFalse(main.valid_media_bytes('x.wav', b'RIFF'))
        self.assertFalse(main.valid_media_bytes('x.unknown', b'abc'))
        self.assertFalse(main.valid_media_bytes('x.png', b'bad'))

    def test_card_rejects_bad_dates_narration_and_clozes(self):
        card = {'id': str(uuid4()), 'deckId': str(uuid4()), 'kind': 'basic', 'front': 'question', 'back': 'answer', 'tags': '', 'pointCount': 1}
        for change in ({'createdAt': '2026-01-02T00:00:00Z', 'modifiedAt': '2026-01-01T00:00:00Z'}, {'narrations': []}, {'narrationFingerprints': []}, {'narrationFingerprints': {'forward/front': 'bad'}}, {'narrations': {'forward/front': 'bad'}}, {'kind': 'unknown'}, {'back': ''}):
            with self.subTest(change=change): self.reject(lambda: main.card_keys(dict(card, **change)))
        for front in ('plain text', '[cloze0:answer]', '[cloze1:]', '[cloze1:answer|]', '[cloze1:answer', '[cloze1:[nested]]', '[cloze1234:answer]'):
            with self.subTest(front=front): self.reject(lambda: main.card_keys(dict(card, kind='cloze', front=front)))
        self.assertEqual(main.card_keys(dict(card, kind='cloze', front='[cloze1:answer|hint]')), ['c1'])

    def test_invalid_payload_flags(self):
        for flag, value in (('resolvedEventId', 'bad'), ('restoreContainerOnly', True), ('restore', 1), ('freshVariantIds', 'bad'), ('restoreDependency', True), ('historyOnly', True), ('reset', True)):
            with self.subTest(flag=flag): self.reject(lambda: main.validate_payload('card.delete', {'id': str(uuid4()), flag: value}))

    def test_event_envelope_rejects_untrusted_metadata(self):
        device = str(uuid4())
        event = {'id': str(uuid4()), 'deviceId': device, 'type': 'card.delete', 'createdAt': '2026-01-01T00:00:00Z', 'payload': {'id': str(uuid4())}}
        main.validate_event(event, device)
        for change in ({'id': 'bad'}, {'deviceId': str(uuid4())}, {'type': 'unknown'}, {'payload': []}, {'deletionScopes': []}, {'createdAt': 'bad'}):
            with self.subTest(change=change): self.reject(lambda: main.validate_event(dict(event, **change), device))
        self.reject(lambda: main.validate_event(dict(event, payload={'id': str(uuid4()), 'deletionScopes': []}), device))

    def test_history_context_and_state_boundaries(self):
        uid = str(uuid4())
        owner = {'id': uid, 'reviewId': str(uuid4())}
        main.validate_history_record('owner', uid, owner)
        for entity, record in (('owner', []), ('owner', {'id': str(uuid4())}), ('owner', {'id': uid}), ('other', {'id': uid})):
            self.reject(lambda: main.validate_history_record(entity, uid, record))
        change = {'entity': 'owner', 'id': uid, 'before': None, 'after': owner}
        self.reject(lambda: main.validate_history({'changes': [change, change]}))
        self.reject(lambda: main.validate_history({'changes': [dict(change, contextOnly=False)]}))
        self.reject(lambda: main.validate_history({'changes': [dict(change, contextOnly=True)]}))

    def test_schedule_dependency_and_event_size(self):
        card = str(uuid4())
        key = 'forward'
        variant = {'id': str(uuid5(UUID(card), key)), 'cardId': card, 'key': key, 'due': '2026-01-01T00:00:00Z', 'reviewCount': 1, 'stability': 1, 'difficulty': .5}
        review = {'id': str(uuid4()), 'cardId': card, 'variantId': variant['id'], 'deckName': 'deck', 'grade': 3, 'recallFraction': 1, 'responseSeconds': 1, 'reviewedAt': variant['due'], 'due': variant['due']}
        main.validate_history_record('review', review['id'], review)
        self.reject(lambda: main.validate_payload('review.correct', {'review': review, 'historyOnly': True}))
        self.reject(lambda: main.validate_payload('review.add', {'review': dict(review, due='2026-01-02T00:00:00Z'), 'variant': variant}))
        self.reject(lambda: main.validate_payload('review.correct', {'review': review, 'variant': variant, 'previousReview': dict(review, deckName='other'), 'previousVariant': variant}))
        card_record = {'id': card, 'deckId': str(uuid4()), 'kind': 'basic', 'front': 'q', 'back': 'a', 'tags': '', 'pointCount': 1}
        self.reject(lambda: main.validate_payload('card.upsert', {'card': card_record, 'variants': []}))
        self.reject(lambda: main.validate_payload('card.upsert', {'card': card_record, 'variants': [variant], 'freshVariantIds': [str(uuid4())]}))
        other = dict(variant, cardId=str(uuid4()))
        other['id'] = str(uuid5(UUID(other['cardId']), key))
        self.reject(lambda: main.validate_payload('card.upsert', {'card': card_record, 'variants': [other]}))
        device = str(uuid4())
        event = {'id': str(uuid4()), 'deviceId': device, 'type': 'card.delete', 'createdAt': variant['due'], 'payload': {'id': card}}
        self.reject(lambda: main.validate_event(dict(event, extra='x' * (main.EVENT_BYTES + 1)), device))
        self.reject(lambda: main.validate_event(dict(event, extra=float('nan')), device))
        self.assertEqual(main.event_media({'type': 'history.apply', 'payload': {'changes': [{'entity': 'card', 'after': card_record}]}}), set())

    def test_wav_header_checks(self):
        import io
        import wave
        buffer = io.BytesIO()
        with wave.open(buffer, 'wb') as writer:
            writer.setnchannels(1)
            writer.setsampwidth(2)
            writer.setframerate(16000)
            writer.writeframes(b'\0\0')
        data = buffer.getvalue()
        self.assertTrue(main.valid_media_bytes('audio.wav', data))
        self.assertFalse(main.valid_media_bytes('audio.wav', data[:-1]))

    def test_uuid_and_optional_media(self):
        self.assertFalse(main.valid_uuid('x' * 36))
        self.assertFalse(main.valid_uuid('00000000-0000-0000-0000-000000000000'))
        self.assertEqual(main.card_media({'front': '', 'back': '', 'narrations': None}), set())
