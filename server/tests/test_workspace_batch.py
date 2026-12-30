from contextlib import closing
from pathlib import Path
import json
import sys
import tempfile
import unittest
from uuid import UUID, uuid4, uuid5

sys.path.insert(0, str(Path(__file__).parents[1]))
import main


class WorkspaceBatchTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        root = Path(self.temp.name)
        self.store = main.Store(root / 'server.sqlite', root / 'media')
        self.pc, self.phone = str(uuid4()), str(uuid4())
        self.now = '2026-12-30T12:00:00Z'
        self.deck = {'id': str(uuid4()), 'name': 'Study', 'description': '', 'createdAt': self.now}
        self.card = {'id': str(uuid4()), 'deckId': self.deck['id'], 'kind': 'basic', 'front': 'Question',
                     'back': 'Answer', 'tags': '', 'pointCount': 1}
        self.variant = {'id': str(uuid5(UUID(self.card['id']), 'forward')), 'cardId': self.card['id'],
                        'key': 'forward', 'due': self.now, 'reviewCount': 0, 'stability': 1 / 144,
                        'difficulty': .5, 'graduated': False}
        base = self.sync(self.pc, 0, [self.event(self.pc, 'deck.upsert', {'deck': self.deck}),
                         self.event(self.pc, 'card.upsert', {'card': self.card, 'variants': [self.variant]})])['cursor']
        self.sync(self.pc, base, [self.event(self.pc, 'card.upsert', {'card': dict(self.card, front='Local'),
                                                                      'variants': [self.variant]})])
        self.sync(self.phone, base, [self.event(self.phone, 'card.upsert', {'card': dict(self.card, front='Phone'),
                                                                            'variants': [self.variant]})])

    def tearDown(self):
        self.temp.cleanup()

    def event(self, device, kind, payload):
        return {'id': str(uuid4()), 'deviceId': device, 'type': kind, 'createdAt': self.now, 'payload': payload}

    def sync(self, device, cursor, events, **extra):
        return self.store.sync({'deviceId': device, 'collectionId': self.store.collection_id,
                                'cursor': cursor, 'events': events, **extra})

    def read(self):
        return self.sync(self.pc, 0, [], conflictWorkspace={'status': 'open', 'offset': 0, 'limit': 20,
            'target': {'entity': 'card', 'id': self.card['id']}})['conflictWorkspace']

    def decide(self, result, row, batch=None):
        operation = {'kind': 'resolve', 'batchId': batch or str(uuid4()), 'cursor': result['cursor'],
                     'items': [{'seq': row['seq'], 'entity': 'card', 'id': self.card['id'],
                                'revision': row['revision'], 'results': result['outcomes']}]}
        return self.sync(self.pc, result['cursor'], [], conflictWorkspace={'status': 'open', 'offset': 0,
                                                    'limit': 20, 'operation': operation})

    def test_copies_start_fresh_and_have_durable_lineage(self):
        result = self.read()
        row = result['rows'][0]
        copy_id = str(uuid4())
        result['outcomes'] = [{'sourceSeq': v['seq'], 'edits': {}, 'devices': [],
                               **({'copyId': copy_id} if index else {})}
                              for index, v in enumerate(row['versions'])]
        response = self.decide(result, row)
        self.assertEqual(response['conflictSummary']['open'], 0)
        with closing(self.store.connect()) as db:
            self.assertEqual(db.execute('SELECT original_id,copy_id FROM workspace_copies').fetchone()[:],
                             (self.card['id'], copy_id))
            for identifier in (self.card['id'], copy_id):
                row = db.execute('SELECT variant_json FROM graduation_heads WHERE variant_id=?',
                                 (str(uuid5(UUID(identifier), 'forward')),)).fetchone()
                self.assertEqual(json.loads(row[0])['reviewCount'], 0)
        restarted = main.Store(self.store.path, self.store.media)
        self.assertEqual(restarted.sync({'deviceId': self.pc, 'cursor': response['cursor'], 'events': []})
                         ['conflictSummary']['open'], 0)

    def test_stale_revision_and_existing_copy_id_reject_without_writes(self):
        result = self.read()
        row = result['rows'][0]
        result['outcomes'] = [{'sourceSeq': row['versions'][0]['seq'], 'edits': {}, 'devices': []},
                              {'sourceSeq': row['versions'][1]['seq'], 'edits': {}, 'devices': [],
                               'copyId': self.deck['id']}]
        with self.assertRaises(main.ProtocolError):
            self.decide(result, row)
        self.assertEqual(self.read()['total'], 1)
        result['outcomes'][1]['copyId'] = str(uuid4())
        row['revision'] = '0' * 64
        with self.assertRaises(main.ProtocolError) as failure:
            self.decide(result, row)
        self.assertEqual(failure.exception.code, 'CONFLICT_CHANGED')
        self.assertEqual(self.read()['total'], 1)

    def test_selected_device_histories_are_copied_independently(self):
        source_reviews = []
        for index, device in enumerate((self.pc, self.phone)):
            reviewed_at = f'2026-12-2{8 + index}T12:00:00Z'
            review = {'id': str(uuid4()), 'cardId': self.card['id'], 'variantId': self.variant['id'],
                      'deckName': self.deck['name'], 'grade': 3, 'recallFraction': 1.0,
                      'responseSeconds': 2.0, 'reviewedAt': reviewed_at, 'due': reviewed_at}
            source_reviews.append(review['id'])
            self.sync(device, self.read()['cursor'], [self.event(device, 'review.add',
                      {'review': review, 'historyOnly': True})])
        result = self.read()
        row = result['rows'][0]
        copy_id = str(uuid4())
        result['outcomes'] = [
            {'sourceSeq': row['versions'][0]['seq'], 'edits': {}, 'devices': [self.pc, self.phone]},
            {'sourceSeq': row['versions'][1]['seq'], 'edits': {}, 'devices': [self.phone], 'copyId': copy_id},
        ]
        response = self.decide(result, row)
        self.assertEqual(response['conflictSummary']['open'], 0)
        with closing(self.store.connect()) as db:
            for card_id, expected in ((self.card['id'], 2), (copy_id, 1)):
                variant_id = str(uuid5(UUID(card_id), 'forward'))
                state = json.loads(db.execute('SELECT variant_json FROM graduation_heads WHERE variant_id=?',
                                             (variant_id,)).fetchone()[0])
                self.assertEqual(state['reviewCount'], expected)
                self.assertEqual(db.execute('SELECT COUNT(*) FROM ratings WHERE variant_id=?', (variant_id,)).fetchone()[0], expected)
            provenance = db.execute('SELECT original_review_id,device_id FROM resolution_review_sources WHERE card_id=?',
                                    (copy_id,)).fetchall()
            self.assertEqual([tuple(row) for row in provenance], [(source_reviews[1], self.phone)])

    def test_deletion_proposal_preserves_the_devices_last_content(self):
        cursor = self.read()['cursor']
        self.sync(self.phone, cursor, [self.event(self.phone, 'card.delete', {'id': self.card['id']})])
        current = self.read()
        deletion = next(v for v in current['detail']['versions'] if v['deviceId'] == self.phone)
        self.assertIsNone(deletion['record'])
        self.assertEqual(deletion['lastRecord']['front'], 'Phone')
        row = current['rows'][0]
        current['outcomes'] = []
        response = self.decide(current, row)
        self.assertEqual(response['conflictSummary']['open'], 0)
        with closing(self.store.connect()) as db:
            self.assertIsNone(db.execute('SELECT content_json FROM content_heads WHERE entity=? AND entity_id=?',
                                         ('card', self.card['id'])).fetchone()[0])

    def test_cannot_delete_without_a_deletion_proposal(self):
        current = self.read()
        current['outcomes'] = []
        with self.assertRaises(main.ProtocolError) as failure:
            self.decide(current, current['rows'][0])
        self.assertEqual(failure.exception.code, 'INVALID_WORKSPACE')
        self.assertEqual(self.read()['total'], 1)

    def test_missing_card_destination_rejects_entire_batch(self):
        current = self.read()
        row = current['rows'][0]
        current['outcomes'] = [{'sourceSeq': row['versions'][0]['seq'],
                                'edits': {'deckId': str(uuid4())}, 'devices': []}]
        with self.assertRaises(main.ProtocolError) as failure:
            self.decide(current, row)
        self.assertEqual(failure.exception.code, 'INVALID_WORKSPACE')
        self.assertEqual(self.read()['total'], 1)
        with closing(self.store.connect()) as db:
            self.assertEqual(db.execute('SELECT COUNT(*) FROM workspace_batches').fetchone()[0], 0)
