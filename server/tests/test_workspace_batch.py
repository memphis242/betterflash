from contextlib import closing
from pathlib import Path
import json
import sys
import tempfile
import unittest
from unittest.mock import patch
from uuid import UUID, uuid4, uuid5

sys.path.insert(0, str(Path(__file__).parents[1]))
import main
import conflict_workspace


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

    def test_two_records_commit_and_reopen_together_or_not_at_all(self):
        base = self.read()['cursor']
        for device, name in ((self.pc, 'Desktop deck'), (self.phone, 'Phone deck')):
            self.sync(device, base, [self.event(device, 'deck.upsert', {'deck': dict(self.deck, name=name)})])
        page = self.read()
        items = [{key: row[key] for key in ('seq', 'entity', 'id', 'revision')} for row in page['rows']]
        self.assertEqual({item['entity'] for item in items}, {'deck', 'card'})
        for item, row in zip(items, page['rows'], strict=True):
            item['results'] = [{'sourceSeq': row['versions'][0]['seq'], 'edits': {}, 'devices': []}]
        operation = {'kind': 'resolve', 'batchId': str(uuid4()), 'cursor': page['cursor'], 'items': items}
        request = {'status': 'open', 'offset': 0, 'limit': 20, 'operation': operation}
        valid = items[-1]['revision']
        items[-1]['revision'] = '0' * 64
        with self.assertRaises(main.ProtocolError):
            self.sync(self.pc, page['cursor'], [], conflictWorkspace=request)
        self.assertEqual(self.read()['cursor'], page['cursor'])
        self.assertEqual(self.read()['total'], 2)
        items[-1]['revision'] = valid
        result = self.sync(self.pc, page['cursor'], [], conflictWorkspace=request)
        self.assertEqual(result['conflictSummary']['open'], 0)
        history = self.sync(self.pc, result['cursor'], [], conflictWorkspace={
            'status': 'resolved', 'offset': 0, 'limit': 20})['conflictWorkspace']
        self.assertEqual({row['batchId'] for row in history['rows']}, {operation['batchId']})
        reopen = {'kind': 'reopen', 'batchId': str(uuid4()), 'cursor': history['cursor'],
                  'items': [{key: row[key] for key in ('seq', 'entity', 'id', 'revision')} for row in history['rows']]}
        result = self.sync(self.pc, history['cursor'], [], conflictWorkspace={
            'status': 'resolved', 'offset': 0, 'limit': 20, 'operation': reopen})
        self.assertEqual(result['conflictSummary']['open'], 2)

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

    def test_resolution_preserves_current_local_only_protection(self):
        current = self.read()
        marked = dict(self.card, front='Protected', localOnly=True)
        self.sync(self.pc, current['cursor'], [self.event(self.pc, 'card.upsert',
                  {'card': marked, 'variants': [self.variant]})])
        current = self.read()
        row = current['rows'][0]
        copy_id = str(uuid4())
        current['outcomes'] = [{'sourceSeq': version['seq'], 'edits': {}, 'devices': [],
                                **({'copyId': copy_id} if index else {})}
                               for index, version in enumerate(row['versions'])]
        self.decide(current, row)
        with closing(self.store.connect()) as db:
            for identifier in (self.card['id'], copy_id):
                record = json.loads(db.execute('SELECT content_json FROM content_heads WHERE entity=? AND entity_id=?',
                                               ('card', identifier)).fetchone()[0])
                self.assertIs(record['localOnly'], True)

    def test_multiple_incidents_in_one_decision_have_one_history_entry(self):
        tablet = str(uuid4())
        self.sync(tablet, 2, [self.event(tablet, 'card.upsert',
                  {'card': dict(self.card, front='Tablet'), 'variants': [self.variant]})])
        current = self.read()
        self.assertEqual(len(current['rows'][0]['versions']), 3)
        current['outcomes'] = [{'sourceSeq': current['rows'][0]['versions'][0]['seq'],
                                'edits': {}, 'devices': []}]
        done = self.decide(current, current['rows'][0])
        history = self.sync(self.pc, done['cursor'], [], conflictWorkspace={
            'status': 'resolved', 'offset': 0, 'limit': 20, 'target': {'entity': 'card', 'id': self.card['id']}})['conflictWorkspace']
        self.assertEqual(history['total'], 1)
        self.assertEqual(len(history['rows']), 1)
        entry = history['rows'][0]
        reopen = {'kind': 'reopen', 'batchId': str(uuid4()), 'cursor': history['cursor'],
                  'items': [{key: entry[key] for key in ('seq', 'entity', 'id', 'revision')}]}
        result = self.sync(self.pc, history['cursor'], [], conflictWorkspace={
            'status': 'resolved', 'offset': 0, 'limit': 20, 'operation': reopen})
        self.assertEqual(result['conflictSummary']['open'], 1)

    def test_historical_private_proposal_and_private_parent_stay_private(self):
        private_deck = dict(self.deck, id=str(uuid4()), name='Private', localOnly=True)
        self.sync(self.phone, self.read()['cursor'], [self.event(self.phone, 'deck.upsert', {'deck': private_deck})])
        for index, marked in enumerate((dict(self.card, localOnly=True), dict(self.card, deckId=private_deck['id']))):
            marked['front'] = f'Private {index}'
            self.sync(self.phone, self.read()['cursor'], [self.event(self.phone, 'card.upsert',
                      {'card': marked, 'variants': [self.variant]})])
            self.sync(self.pc, self.read()['cursor'], [self.event(self.pc, 'card.upsert',
                      {'card': dict(self.card, front='Public'), 'variants': [self.variant]})])
            current = self.read()
            row = current['rows'][0]
            selected = next(v for v in current['detail']['versions'] if v['record'] and v['record']['front'] == f'Private {index}')
            copy_id = str(uuid4())
            current['outcomes'] = [{'sourceSeq': selected['seq'], 'edits': {'deckId': self.deck['id']}, 'devices': []},
                                   {'sourceSeq': selected['seq'], 'edits': {'deckId': self.deck['id']}, 'devices': [], 'copyId': copy_id}]
            self.decide(current, row)
            with closing(self.store.connect()) as db:
                for identifier in (self.card['id'], copy_id):
                    record = json.loads(db.execute('SELECT content_json FROM content_heads WHERE entity=? AND entity_id=?',
                                                   ('card', identifier)).fetchone()[0])
                    self.assertIs(record['localOnly'], True)
            if index == 0:
                self.sync(self.phone, self.read_head(), [self.event(self.phone, 'card.upsert',
                          {'card': dict(self.card, front='Restart'), 'variants': [self.variant]})])
                self.sync(self.pc, 2, [self.event(self.pc, 'card.upsert',
                          {'card': dict(self.card, front='Concurrent'), 'variants': [self.variant]})])

    def read_head(self):
        return self.sync(self.pc, 0, [])['cursor']

    def test_reopen_keeps_copy_independent_and_requires_copy_consent(self):
        current = self.read()
        row = current['rows'][0]
        copy_id = str(uuid4())
        current['outcomes'] = [{'sourceSeq': version['seq'], 'edits': {}, 'devices': [],
                                **({'copyId': copy_id} if index else {})}
                               for index, version in enumerate(row['versions'])]
        resolved = self.decide(current, row)
        history = self.sync(self.pc, resolved['cursor'], [], conflictWorkspace={
            'status': 'resolved', 'offset': 0, 'limit': 20, 'target': {'entity': 'card', 'id': self.card['id']}})['conflictWorkspace']
        entry = history['rows'][0]
        reopen = {'kind': 'reopen', 'batchId': str(uuid4()), 'cursor': history['cursor'],
                  'items': [{key: entry[key] for key in ('seq', 'entity', 'id', 'revision')}]}
        reopened = self.sync(self.pc, history['cursor'], [], conflictWorkspace={
            'status': 'resolved', 'offset': 0, 'limit': 20, 'operation': reopen})
        self.assertEqual(reopened['conflictSummary']['open'], 1)
        self.assertEqual(reopened['events'][-1]['event']['type'], 'conflict.reopen')
        base = reopened['cursor']
        for device, name in ((self.pc, 'After PC'), (self.phone, 'After phone')):
            self.sync(device, base, [self.event(device, 'card.upsert',
                      {'card': dict(self.card, front=name), 'variants': [self.variant]})])
        current = self.read()
        self.assertTrue({'After PC', 'After phone'} <= {version['record']['front'] for version in current['detail']['versions'] if version['record']})
        self.assertEqual(current['detail']['copies'][0]['id'], copy_id)
        self.assertTrue(any(version.get('current') for version in current['detail']['versions']))
        row = current['rows'][0]
        self.assertEqual(row['copyHeads'][0]['id'], copy_id)
        current['outcomes'] = [{'sourceSeq': row['versions'][0]['seq'], 'edits': {}, 'devices': []}]
        with self.assertRaises(main.ProtocolError) as failure:
            self.decide(current, row)
        self.assertEqual(failure.exception.code, 'INVALID_WORKSPACE')
        operation = {'kind': 'resolve', 'batchId': str(uuid4()), 'cursor': current['cursor'],
                     'items': [{'seq': row['seq'], 'entity': 'card', 'id': self.card['id'],
                                'revision': row['revision'], 'results': current['outcomes'],
                                'copyActions': [{'id': copy_id, 'headSeq': row['copyHeads'][0]['headSeq'],
                                                 'action': 'retain'}]}]}
        result = self.sync(self.pc, current['cursor'], [], conflictWorkspace={
            'status': 'open', 'offset': 0, 'limit': 20, 'operation': operation})
        self.assertEqual(result['conflictSummary']['open'], 0)
        with closing(self.store.connect()) as db:
            self.assertIsNotNone(db.execute('SELECT content_json FROM content_heads WHERE entity=? AND entity_id=?',
                                           ('card', copy_id)).fetchone()[0])

    def test_list_isolates_malformed_history(self):
        corrupt = self.event(self.pc, 'review.add', {'review': {'cardId': self.card['id']}})
        with closing(self.store.connect()) as db:
            db.execute('INSERT INTO events(event_id,device_id,event_json,created_at) VALUES(?,?,?,?)',
                       (corrupt['id'], self.pc, json.dumps(corrupt), self.now))
        result = self.sync(self.pc, 0, [], conflictWorkspace={'status': 'open', 'offset': 0, 'limit': 20})['conflictWorkspace']
        self.assertEqual(result['total'], 1)
        self.assertEqual(result['rows'][0]['historyDeviceIds'], [])
        self.assertTrue(result['rows'][0]['historyError'])
        page = self.read()
        self.assertTrue(page['detail']['historyError'])
        row = page['rows'][0]
        page['outcomes'] = [{'sourceSeq': row['versions'][0]['seq'], 'edits': {}, 'devices': []}]
        self.assertEqual(self.decide(page, row)['conflictSummary']['open'], 0)

    def test_resolved_proposals_remain_at_decision_version(self):
        current = self.read()
        row = current['rows'][0]
        names = {version['record']['front'] for version in current['detail']['versions'] if version['record']}
        current['outcomes'] = [{'sourceSeq': row['versions'][0]['seq'], 'edits': {}, 'devices': []}]
        done = self.decide(current, row)
        self.sync(self.pc, done['cursor'], [self.event(self.pc, 'card.upsert',
                  {'card': dict(self.card, front='Subsequent'), 'variants': [self.variant]})])
        history = self.sync(self.pc, 0, [], conflictWorkspace={'status': 'resolved', 'offset': 0, 'limit': 20,
            'target': {'entity': 'card', 'id': self.card['id']}})['conflictWorkspace']
        self.assertEqual({v['record']['front'] for v in history['detail']['versions'] if v['record']}, names)

    def test_many_proposals_page_and_keep_every_version(self):
        for index in range(19):
            device = str(uuid4())
            changed = dict(self.card, front=f'Version {index} ' + 'x' * 1200)
            self.sync(device, 2, [self.event(device, 'card.upsert',
                      {'card': changed, 'variants': [self.variant]})])
        request = {'status': 'open', 'offset': 0, 'limit': 1,
                   'target': {'entity': 'card', 'id': self.card['id']}}
        versions, offsets = [], []
        with patch.object(conflict_workspace, 'MAX_WORKSPACE_BYTES', 7500):
            while True:
                page = self.sync(self.pc, 0, [], conflictWorkspace=request)['conflictWorkspace']
                versions.extend(page['detail']['versions'])
                if 'nextDetailOffset' not in page:
                    break
                offset = page['nextDetailOffset']
                self.assertGreater(offset, offsets[-1] if offsets else 0)
                offsets.append(offset)
                request['detailOffset'] = offset
        self.assertTrue(offsets)
        self.assertEqual(len(versions), 21)
        current = self.read()
        row = current['rows'][0]
        self.assertEqual(len(row['versions']), 21)
        current['outcomes'] = [{'sourceSeq': version['seq'], 'edits': {}, 'devices': [],
                                **({'copyId': str(uuid4())} if index else {})}
                               for index, version in enumerate(row['versions'])]
        response = self.decide(current, row)
        self.assertEqual(response['conflictSummary']['open'], 0)
        with closing(self.store.connect()) as db:
            self.assertEqual(db.execute('SELECT COUNT(*) FROM workspace_copies').fetchone()[0], 20)

    def test_schedule_preview_is_read_only_and_validates_source(self):
        current = self.read()
        version = current['detail']['versions'][0]
        request = {'status': 'open', 'offset': 0, 'limit': 20,
                   'target': {'entity': 'card', 'id': self.card['id']},
                   'preview': {'sourceSeq': version['seq'], 'edits': {'front': 'Combined'}, 'devices': []}}
        result = self.sync(self.pc, 0, [], conflictWorkspace=request)
        self.assertEqual(result['cursor'], 0)
        self.assertEqual(result['events'], [])
        preview = result['conflictWorkspace']['preview']
        self.assertEqual(preview['reviewCount'], 0)
        self.assertEqual(preview['variants'][0]['reviewCount'], 0)
        self.assertNotIn('ratings', preview)
        request['preview']['sourceSeq'] = 999999
        with self.assertRaises(main.ProtocolError) as failure:
            self.sync(self.pc, 0, [], conflictWorkspace=request)
        self.assertEqual(failure.exception.code, 'CONFLICT_CHANGED')
        self.assertEqual(self.read()['total'], 1)

    def request(self, operation=None, status='open', **extra):
        workspace = {'status': status, 'offset': 0, 'limit': 20, **extra}
        if operation is not None:
            workspace['operation'] = operation
        return self.sync(self.pc, 0 if operation is None else operation.get('cursor', 0), [], conflictWorkspace=workspace)

    def refuse(self, code, operation=None, status='open', **extra):
        """The request is refused with this code and leaves the ledger alone."""
        def state():
            with closing(self.store.connect()) as db:
                return [db.execute(f'SELECT COUNT(*) FROM {table}').fetchone()[0]
                        for table in ('events', 'workspace_batches', 'workspace_copies', 'conflict_decisions')]
        before = state()
        with self.assertRaises(main.ProtocolError) as failure:
            self.request(operation, status, **extra)
        self.assertEqual(failure.exception.code, code)
        self.assertEqual(state(), before)

    def resolution(self, page, **item):
        row = page['rows'][0]
        return {'kind': 'resolve', 'batchId': str(uuid4()), 'cursor': page['cursor'],
                'items': [{**{key: row[key] for key in ('seq', 'entity', 'id', 'revision')},
                           'results': [{'sourceSeq': row['versions'][0]['seq'], 'edits': {}, 'devices': []}], **item}]}

    def test_malformed_resolutions_are_refused_without_writes(self):
        page = self.read()
        valid = self.resolution(page)
        item = valid['items'][0]
        result = item['results'][0]
        operations = [dict(valid, items=[]), dict(valid, extra=1), dict(valid, batchId='no'),
                      dict(valid, items=[item, item]), dict(valid, items=[dict(item, seq=0)])]
        copy = str(uuid4())
        for results in ([dict(result, sourceSeq=999999)], [dict(result, copyId=copy)], [result, result],
                        [result, dict(result, copyId=copy), dict(result, copyId=copy)],
                        [dict(result, edits={'kind': 'cloze'})], [dict(result, devices=[str(uuid4())])]):
            operations.append(dict(valid, items=[dict(item, results=results)]))
        operations.append(dict(valid, items=[dict(item, copyActions={})]))
        for operation in operations:
            with self.subTest(operation=operation):
                self.refuse('INVALID_WORKSPACE', operation)
        unlinked = {'id': str(uuid4()), 'headSeq': 1, 'action': 'retain'}
        self.refuse('CONFLICT_CHANGED', dict(valid, items=[dict(item, copyActions=[unlinked])]))
        self.assertEqual(self.request(valid)['conflictSummary']['open'], 0)

    def test_malformed_workspace_requests_are_refused(self):
        page = self.read()
        target = {'entity': 'card', 'id': self.card['id']}
        preview = {'sourceSeq': page['detail']['versions'][0]['seq'], 'edits': {}, 'devices': []}
        for extra in ({'limit': 0}, {'target': dict(target, id='no')}, {'detailOffset': -1}, {'detailOffset': 1},
                      {'preview': preview}, {'target': target, 'operation': self.resolution(page)},
                      {'target': target, 'preview': dict(preview, edits={'kind': 'cloze'})},
                      {'target': target, 'preview': dict(preview, devices=[str(uuid4())])}):
            with self.subTest(extra=extra):
                self.refuse('INVALID_WORKSPACE', **extra)
        for extra in ({'target': dict(target, id=str(uuid4()))}, {'target': dict(target, seq=1)},
                      {'target': target, 'detailOffset': 1000}):
            with self.subTest(extra=extra):
                self.refuse('CONFLICT_CHANGED', **extra)
        with self.assertRaises(main.ProtocolError) as failure:
            self.sync(self.pc, 999999, [], conflictWorkspace={'status': 'open', 'offset': 0, 'limit': 1})
        self.assertEqual(failure.exception.code, 'INVALID_CURSOR')

    def test_responses_over_the_limit_are_refused(self):
        target = {'entity': 'card', 'id': self.card['id']}
        with patch.object(conflict_workspace, 'MAX_WORKSPACE_BYTES', 1):
            self.refuse('CONFLICT_WORKSPACE_LIMIT', target=target)
        page = {'rows': [], 'detail': {'versions': [{'record': 'x' * 500}], 'copies': []}}
        with patch.object(conflict_workspace, 'MAX_WORKSPACE_BYTES', 300), self.assertRaises(main.ProtocolError) as failure:
            conflict_workspace.limit_page(page, 0, main.ProtocolError)
        self.assertEqual(failure.exception.code, 'CONFLICT_WORKSPACE_LIMIT')

    def test_deck_results_reject_histories_missing_parents_and_cycles(self):
        base = self.read()['cursor']
        child = {'id': str(uuid4()), 'name': 'Child', 'description': '', 'createdAt': self.now, 'parentId': self.deck['id']}
        base = self.sync(self.pc, base, [self.event(self.pc, 'deck.upsert', {'deck': child})])['cursor']
        for device, name in ((self.pc, 'Desktop deck'), (self.phone, 'Phone deck')):
            self.sync(device, base, [self.event(device, 'deck.upsert', {'deck': dict(self.deck, name=name)})])
        page = self.request(target={'entity': 'deck', 'id': self.deck['id']})['conflictWorkspace']
        page['rows'] = [row for row in page['rows'] if row['entity'] == 'deck']
        source = page['rows'][0]['versions'][0]['seq']
        for changed in ({'devices': [self.pc]}, {'edits': {'parentId': str(uuid4())}}, {'edits': {'parentId': child['id']}}):
            with self.subTest(changed=changed):
                self.refuse('INVALID_WORKSPACE', self.resolution(
                    page, results=[{'sourceSeq': source, 'edits': {}, 'devices': [], **changed}]))

    def history(self):
        return self.request(status='resolved', target={'entity': 'card', 'id': self.card['id']})['conflictWorkspace']

    def test_malformed_and_stale_reopenings_are_refused_without_writes(self):
        self.request(self.resolution(self.read()))
        page = self.history()
        row = page['rows'][0]
        item = {key: row[key] for key in ('seq', 'entity', 'id', 'revision')}
        valid = {'kind': 'reopen', 'batchId': str(uuid4()), 'cursor': page['cursor'], 'items': [item]}
        for operation in (dict(valid, items=[]), dict(valid, items=[dict(item, seq=0)]), dict(valid, items=[item, item])):
            with self.subTest(operation=operation):
                self.refuse('INVALID_WORKSPACE', operation, 'resolved')
        self.refuse('CONFLICT_CHANGED', dict(valid, items=[dict(item, revision='0' * 64)]), 'resolved')
        reopened = self.request(valid, 'resolved')
        again = dict(valid, batchId=str(uuid4()), cursor=reopened['cursor'])
        self.refuse('CONFLICT_CHANGED', again, 'resolved')

    def test_linked_copies_can_be_deleted_with_or_without_the_original(self):
        for keep in (True, False):
            with self.subTest(keep=keep):
                self.tearDown()
                self.setUp()
                page = self.read()
                versions = page['rows'][0]['versions']
                copy = str(uuid4())
                self.request(self.resolution(page, results=[
                    {'sourceSeq': versions[0]['seq'], 'edits': {}, 'devices': []},
                    {'sourceSeq': versions[1]['seq'], 'edits': {}, 'devices': [], 'copyId': copy}]))
                page = self.history()
                row = page['rows'][0]
                cursor = self.request({'kind': 'reopen', 'batchId': str(uuid4()), 'cursor': page['cursor'],
                    'items': [{key: row[key] for key in ('seq', 'entity', 'id', 'revision')}]}, 'resolved')['cursor']
                if not keep:
                    self.sync(self.phone, cursor, [self.event(self.phone, 'card.delete', {'id': self.card['id']})])
                page = self.read()
                actions = [{'id': copy, 'headSeq': page['rows'][0]['copyHeads'][0]['headSeq'], 'action': 'delete'}]
                changed = {'copyActions': actions} if keep else {'copyActions': actions, 'results': []}
                self.assertEqual(self.request(self.resolution(page, **changed))['conflictSummary']['open'], 0)
                with closing(self.store.connect()) as db:
                    alive = {row[0] for row in db.execute(
                        "SELECT entity_id FROM content_heads WHERE entity='card' AND content_json IS NOT NULL")}
                self.assertEqual(alive, {self.card['id']} if keep else set())
