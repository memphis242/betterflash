from contextlib import closing
import json
from pathlib import Path
import sys
import tempfile
import unittest
from uuid import UUID, uuid4, uuid5

sys.path.insert(0, str(Path(__file__).parents[1]))
import history_selection as hs
import main
from graduation import GraduationProjection
from storage import append_master_change


class HistorySelectionTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        root = Path(self.temporary.name)
        self.store = main.Store(root / 'server.sqlite', root / 'media')
        self.card = {'id': str(uuid4()), 'deckId': str(uuid4()), 'kind': 'reverse',
                     'front': 'Question', 'back': 'Answer', 'tags': '', 'pointCount': 1}
        self.pc, self.phone = str(uuid4()), str(uuid4())
        self.now = '2026-12-30T12:00:00Z'

    def tearDown(self):
        self.temporary.cleanup()

    def append(self, database, device, review, kind='review.add', **extra):
        change = {'id': str(uuid4()), 'deviceId': device, 'type': kind,
                  'createdAt': self.now, 'payload': {'review': review, **extra}}
        database.execute('INSERT INTO events(event_id,device_id,event_json,created_at) VALUES(?,?,?,?)',
                         (change['id'], device, json.dumps(change), self.now))

    def review(self, key, timestamp, grade=3):
        return {'id': str(uuid4()), 'cardId': self.card['id'],
                'variantId': str(uuid5(UUID(self.card['id']), key)), 'deckName': 'Study',
                'grade': grade, 'recallFraction': 1, 'responseSeconds': 2,
                'reviewedAt': timestamp, 'due': timestamp}

    def plan(self, db, devices, card=None):
        return hs.prepare_history(db, self.card['id'], card or self.card, devices, self.now, main.card_keys)

    def test_select_devices_replays_each_direction_and_default_is_fresh(self):
        first = self.review('forward', '2026-12-28T12:00:00Z')
        second = self.review('forward', '2026-12-29T12:00:00Z')
        reverse = self.review('reverse', '2026-12-29T12:01:00Z', grade=0)
        with closing(self.store.connect()) as db:
            with db:
                self.append(db, self.pc, first, readingBudgetSeconds=6)
                self.append(db, self.phone, second, readingBudgetSeconds=6)
                self.append(db, self.phone, reverse)
            fresh = self.plan(db, [])
            self.assertEqual(fresh['reviewCount'], 0)
            self.assertTrue(all(v['reviewCount'] == 0 and v['due'] == '2026-12-30T12:00:00.000Z' for v in fresh['variants']))
            self.assertEqual({x['deviceId']: x['reviewCount'] for x in fresh['devices']}, {self.pc: 1, self.phone: 2})
            phone = self.plan(db, [self.phone])
            combined = self.plan(db, [self.phone, self.pc])
            self.assertEqual(phone['reviewCount'], 2)
            self.assertEqual(combined['reviewCount'], 3)
            by_key = {v['key']: v for v in combined['variants']}
            self.assertEqual(by_key['forward']['reviewCount'], 2)
            self.assertEqual(by_key['forward']['due'], '2026-12-29T13:00:00.000Z')
            self.assertEqual(by_key['reverse']['reviewCount'], 1)
            self.assertTrue(combined['warnings'])
            with self.assertRaises(hs.HistorySelectionError):
                self.plan(db, [str(uuid4())])

    def test_fresh_resolution_retains_saved_timing_for_future_reselection(self):
        review = self.review('forward', '2026-12-29T12:00:00Z')
        with closing(self.store.connect()) as db:
            self.append(db, self.pc, review, readingBudgetSeconds=7)
            db.execute('INSERT INTO ratings(variant_id,reviewed_at,review_id,grade,recall,latency,allowance,offset_ms) '
                       'VALUES(?,?,?,?,?,?,?,?)', (review['variantId'], '2026-12-29T12:01:00.000+00:00',
                       review['id'], 3, 1, 2, 7, 60000))
            db.execute('BEGIN')
            plan = self.plan(db, [])
            hs.install_history(db, plan, str(uuid4()))
            db.commit()
            self.assertEqual(db.execute('SELECT COUNT(*) FROM ratings').fetchone()[0], 0)
            restored = self.plan(db, [self.pc])
            self.assertEqual(restored['ratings'][0]['offsetMs'], 60000)
            self.assertEqual(restored['ratings'][0]['allowance'], 7)
            self.assertEqual(restored['variants'][0]['due'], '2026-12-29T12:11:00.000Z')
            self.assertFalse(restored['warnings'])

    def test_invalid_selected_rating_is_rejected_without_blocking_start_fresh(self):
        review = self.review('forward', '2026-12-29T12:00:00Z', grade=17)
        with closing(self.store.connect()) as db:
            self.append(db, self.pc, review)
            self.assertEqual(self.plan(db, [])['reviewCount'], 0)
            with self.assertRaisesRegex(hs.HistorySelectionError, 'invalid grade'):
                self.plan(db, [self.pc])

    def test_correction_keeps_original_device_and_replays_latest_grade(self):
        review = self.review('forward', '2026-12-29T12:00:00Z')
        with closing(self.store.connect()) as db:
            with db:
                self.append(db, self.pc, review)
                self.append(db, self.phone, dict(review, grade=0), kind='review.correct')
            result = self.plan(db, [self.pc])
            self.assertEqual(result['devices'], [{'deviceId': self.pc, 'reviewCount': 1}])
            self.assertEqual(result['ratings'][0]['review']['grade'], 0)
            self.assertEqual(result['variants'][0]['due'], '2026-12-29T12:10:00.000Z')

    def test_copy_history_has_independent_ids_and_installs_replay_base(self):
        review = self.review('forward', '2026-12-29T12:00:00Z')
        copy = dict(self.card, id=str(uuid4()))
        with closing(self.store.connect()) as db:
            with db:
                self.append(db, self.pc, review)
                plan = self.plan(db, [self.pc], copy)
                rating = plan['ratings'][0]
                self.assertTrue(rating['createHistory'])
                self.assertNotEqual(rating['review']['id'], review['id'])
                db.execute("BEGIN")
                hs.install_history(db, plan, str(uuid4()))
                db.commit()
                self.assertEqual(db.execute('SELECT COUNT(*) FROM rating_base').fetchone()[0], 1)
                row = db.execute('SELECT * FROM resolution_review_sources WHERE review_id=?', (rating['review']['id'],)).fetchone()
                self.assertEqual(row['original_review_id'], review['id'])
                self.assertEqual(row['device_id'], self.pc)
                self.assertEqual(db.execute('SELECT COUNT(*) FROM ratings').fetchone()[0], 1)
                db.execute("BEGIN")
                self.append(db, self.store.collection_id, rating['review'], historyOnly=True)
                db.commit()
                inherited = hs.prepare_history(db, copy['id'], copy, [self.pc], self.now, main.card_keys)
                self.assertEqual(inherited['devices'], [{'deviceId': self.pc, 'reviewCount': 1}])
                self.assertEqual(inherited['ratings'][0]['originalId'], review['id'])
                self.assertEqual(inherited['reviewCount'], 1)
                self.assertTrue(inherited['warnings'])

    def test_selected_history_remains_replayable_after_late_rating(self):
        deck = {'id': self.card['deckId'], 'name': 'Study', 'description': '', 'createdAt': self.now}
        forward = {'id': str(uuid5(UUID(self.card['id']), 'forward')), 'cardId': self.card['id'],
                   'key': 'forward', 'due': self.now, 'reviewCount': 0,
                   'stability': 1.0 / 144, 'difficulty': .5, 'graduated': False}
        reverse = dict(forward, id=str(uuid5(UUID(self.card['id']), 'reverse')), key='reverse')
        def event(device, kind, payload):
            return {'id': str(uuid4()), 'deviceId': device, 'type': kind, 'createdAt': self.now, 'payload': payload}
        def sync(device, changes, cursor, **extra):
            return self.store.sync({'deviceId': device, 'cursor': cursor, 'events': changes, 'reviewTimeline': True, **extra})
        seed = sync(self.pc, [event(self.pc, 'deck.upsert', {'deck': deck}),
                              event(self.pc, 'card.upsert', {'card': self.card, 'variants': [forward, reverse]})], 0)
        review = self.review('forward', '2026-12-29T12:00:00Z')
        emitted = dict(forward, due='2026-12-29T12:10:00Z', reviewCount=1)
        review['due'] = emitted['due']
        page = sync(self.pc, [event(self.pc, 'review.add', {'review': review, 'variant': emitted, 'readingBudgetSeconds': 6})], seed['cursor'], reviewClockOffsetMs=60000)
        with closing(self.store.connect()) as db:
            db.execute('BEGIN IMMEDIATE')
            plan = self.plan(db, [self.pc])
            self.assertFalse(plan['warnings'])
            self.assertEqual(plan['variants'][0]['due'], '2026-12-29T12:11:00.000Z')
            phase = GraduationProjection(db, self.store.collection_id, main.validate_event, main.stored_instant, main.ProtocolError)
            for variant in plan['variants']:
                change = event(self.store.collection_id, 'variant.upsert', {'variant': variant})
                seq = append_master_change(db, change, main.validate_event(change, self.store.collection_id))
                phase.apply_change(change, seq, True)
            hs.install_history(db, plan, str(uuid4()))
            db.commit()
        later = self.review('forward', '2026-12-30T10:00:00Z')
        next_variant = dict(forward, due='2026-12-30T11:00:00Z', reviewCount=2,
                            stability=1.0/24, difficulty=.36)
        later['due'] = next_variant['due']
        response = sync(self.pc, [event(self.pc, 'review.add', {'review': later, 'variant': next_variant, 'readingBudgetSeconds': 6})], page['cursor'])
        with closing(self.store.connect()) as db:
            state = json.loads(db.execute('SELECT variant_json FROM graduation_heads WHERE variant_id=?', (forward['id'],)).fetchone()[0])
            self.assertEqual(state['reviewCount'], 2)
            self.assertEqual(state['due'], '2026-12-30T11:00:00.000Z')
            self.assertEqual(db.execute('SELECT COUNT(*) FROM ratings WHERE variant_id=?', (forward['id'],)).fetchone()[0], 2)
        self.assertTrue(response['acceptedIds'])

    def test_offline_review_predating_fresh_decision_stays_in_history(self):
        deck = {'id': self.card['deckId'], 'name': 'Study', 'description': '', 'createdAt': self.now}
        card = dict(self.card, kind='basic')
        variant = {'id': str(uuid5(UUID(card['id']), 'forward')), 'cardId': card['id'],
                   'key': 'forward', 'due': self.now, 'reviewCount': 0,
                   'stability': 1 / 144, 'difficulty': .5, 'graduated': False}

        def send(device, cursor, kind, payload):
            event = {'id': str(uuid4()), 'deviceId': device, 'type': kind, 'createdAt': self.now, 'payload': payload}
            return self.store.sync({'deviceId': device, 'cursor': cursor, 'events': [event], 'reviewTimeline': True})

        created = send(self.pc, 0, 'deck.upsert', {'deck': deck})
        base = send(self.pc, created['cursor'], 'card.upsert', {'card': card, 'variants': [variant]})['cursor']
        send(self.pc, base, 'card.upsert', {'card': dict(card, front='Left'), 'variants': [variant]})
        conflict = send(self.phone, base, 'card.upsert', {'card': dict(card, front='Right'), 'variants': [variant]})
        request = {'deviceId': self.pc, 'collectionId': self.store.collection_id, 'cursor': conflict['cursor'],
                   'events': [], 'conflictWorkspace': {'status': 'open', 'offset': 0, 'limit': 1}}
        row = self.store.sync(request)['conflictWorkspace']['rows'][0]
        item = {key: row[key] for key in ('seq', 'entity', 'id', 'revision')}
        item['results'] = [{'sourceSeq': row['versions'][0]['seq'], 'edits': {}, 'devices': []}]
        request['conflictWorkspace']['operation'] = {'kind': 'resolve', 'batchId': str(uuid4()),
                                                      'cursor': conflict['cursor'], 'items': [item]}
        self.store.sync(request)
        review = self.review('forward', '2026-12-29T12:00:00Z')
        payload = {'review': review, 'variant': dict(variant, reviewCount=1, due=review['due']), 'readingBudgetSeconds': 6}
        late = send(self.phone, base, 'review.add', payload)
        self.assertEqual(late['events'][-1]['event']['payload']['variant']['reviewCount'], 0)
        with closing(self.store.connect()) as db:
            self.assertEqual(hs.review_devices(db, card['id']), [{'deviceId': self.phone, 'reviewCount': 1}])
        payload['review'] = self.review('forward', self.now)
        payload['variant']['due'] = self.now
        send(self.phone, late['cursor'], 'review.add', payload)
        with closing(self.store.connect()) as db:
            self.assertEqual(db.execute('SELECT COUNT(*) FROM ratings').fetchone()[0], 1)

    def test_equal_time_reviews_follow_result_review_identifiers(self):
        first = self.review('forward', '2026-12-29T12:00:00Z', grade=0)
        second = self.review('forward', '2026-12-29T12:00:00Z', grade=4)
        for _ in range(100):
            copy = dict(self.card, id=str(uuid4()))
            if sorted((first['id'], second['id'])) != sorted((first['id'], second['id']),
                    key=lambda value: str(uuid5(UUID(copy['id']), value))):
                break
        else:
            self.fail('Could not choose a copy with reversed review identifier order')
        with closing(self.store.connect()) as db:
            self.append(db, self.pc, first)
            self.append(db, self.phone, second)
            plan = self.plan(db, [self.pc, self.phone], copy)
            ids = [row['review']['id'] for row in plan['ratings']]
            self.assertEqual(ids, sorted(ids))

    def test_undo_and_redo_review_history_retain_author(self):
        review = self.review('forward', '2026-12-29T12:00:00Z')
        with closing(self.store.connect()) as db:
            with db:
                self.append(db, self.pc, review)
                def history(before, after):
                    event = {'id': str(uuid4()), 'deviceId': self.phone, 'type': 'history.apply',
                             'createdAt': self.now, 'payload': {'changes': [{'entity': 'review', 'id': review['id'], 'before': before, 'after': after}]}}
                    db.execute('INSERT INTO events(event_id,device_id,event_json,created_at) VALUES(?,?,?,?)',
                               (event['id'], event['deviceId'], json.dumps(event), self.now))
                history(review, None)
                self.assertEqual(self.plan(db, [])['devices'], [])
                history(None, review)
                self.assertEqual(self.plan(db, [self.pc])['reviewCount'], 1)

    def test_unusable_selections_and_cards_are_refused(self):
        with closing(self.store.connect()) as db:
            for devices in (['no'], [self.pc, self.pc], self.pc):
                with self.subTest(devices=devices), self.assertRaises(hs.HistorySelectionError):
                    self.plan(db, devices)
            with self.assertRaises(hs.HistorySelectionError):
                self.plan(db, [], {'front': 'no identifier'})
            for keys in ((), ('forward', 'forward')):
                with self.subTest(keys=keys), self.assertRaises(hs.HistorySelectionError):
                    hs.prepare_history(db, self.card['id'], self.card, [], self.now, lambda _, keys=keys: keys)

    def test_unusable_review_dates_and_orphan_corrections_are_refused(self):
        for date, kind in ((None, 'review.add'), ('2026-12-29T12:00:00', 'review.add'),
                           ('9999-12-31T23:59:59Z', 'review.add'), ('2026-12-29T12:00:00Z', 'review.correct')):
            with self.subTest(date=date, kind=kind), closing(self.store.connect()) as db:
                db.execute('DELETE FROM events')
                self.append(db, self.pc, self.review('forward', date), kind=kind)
                with self.assertRaises(hs.HistorySelectionError):
                    self.plan(db, [self.pc])

    def test_imported_and_absent_direction_reviews_are_disclosed(self):
        with closing(self.store.connect()) as db:
            self.append(db, self.pc, self.review('forward', '2026-12-28T12:00:00Z'), historyOnly=True)
            self.append(db, self.pc, self.review('c9', '2026-12-29T12:00:00Z'))
            plan = self.plan(db, [self.pc])
            self.assertEqual(plan['reviewCount'], 1)
            self.assertEqual(len(plan['warnings']), 3)

if __name__ == '__main__':
    unittest.main()
