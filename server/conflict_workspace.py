"""Read indexed conflict proposals without mutating collection state."""
import hashlib
import json

MAX_WORKSPACE_BYTES = 24 * 1024 * 1024


def index_change(database, seq, change, targets, scopes=None, origin=None):
    """Index content writes, including members of authoritative deletions."""
    indexed = {(kind, identifier): value for kind, identifier, value in targets}
    for scope in (scopes or {}).values():
        for kind, key in (("card", "cards"), ("deck", "decks")):
            for identifier in scope.get(key, {}):
                indexed.setdefault((kind, identifier), None)
    for (kind, identifier), value in indexed.items():
        database.execute(
            "INSERT OR IGNORE INTO conflict_content_versions"
            "(seq,entity,entity_id,device_id,created_at,record_json,base_cursor) VALUES(?,?,?,?,?,?,?)",
            (seq, kind, identifier, change["deviceId"], change["createdAt"], value,
             None if origin is None else origin.get("cursor")))


def initialize(database, content_targets):
    database.execute("CREATE TABLE IF NOT EXISTS conflict_content_versions("
                     "seq INTEGER NOT NULL,entity TEXT NOT NULL,entity_id TEXT NOT NULL,"
                     "device_id TEXT NOT NULL,created_at TEXT NOT NULL,record_json TEXT,base_cursor INTEGER,"
                     "PRIMARY KEY(seq,entity,entity_id))")
    database.execute("CREATE INDEX IF NOT EXISTS conflict_versions_record "
                     "ON conflict_content_versions(entity,entity_id,seq)")
    database.execute("CREATE TABLE IF NOT EXISTS workspace_batches(batch_id TEXT PRIMARY KEY,request_hash TEXT NOT NULL,"
                     "device_id TEXT NOT NULL,operation_json TEXT NOT NULL,created_at TEXT NOT NULL)")
    database.execute("CREATE TABLE IF NOT EXISTS workspace_copies(batch_id TEXT NOT NULL,entity TEXT NOT NULL,"
                     "original_id TEXT NOT NULL,copy_id TEXT NOT NULL,source_seq INTEGER NOT NULL,"
                     "PRIMARY KEY(batch_id,copy_id))")
    database.execute("CREATE TABLE IF NOT EXISTS workspace_reopens(marker_seq INTEGER PRIMARY KEY,"
                     "resolution_seq INTEGER NOT NULL,entity TEXT NOT NULL,entity_id TEXT NOT NULL,"
                     "original_batch TEXT,open_batch TEXT NOT NULL)")
    database.execute("CREATE TABLE IF NOT EXISTS workspace_resolution_incidents("
                     "seq INTEGER NOT NULL,entity TEXT NOT NULL,entity_id TEXT NOT NULL,batch_id TEXT NOT NULL,"
                     "PRIMARY KEY(seq,entity,entity_id))")
    if database.execute("SELECT 1 FROM projection_versions WHERE name='conflict-versions-v1'").fetchone():
        return
    for row in database.execute("SELECT e.seq,e.event_json,d.scope_json FROM events e "
                                "LEFT JOIN deletion_scopes d ON d.seq=e.seq ORDER BY e.seq"):
        change = json.loads(row["event_json"])
        scopes = json.loads(row["scope_json"]) if row["scope_json"] else None
        index_change(database, row["seq"], change, content_targets(change, establish_deck=True), scopes)
    database.execute("INSERT INTO projection_versions(name) VALUES('conflict-versions-v1')")


def _version(row):
    return {"seq": row["seq"], "deviceId": row["device_id"], "createdAt": row["created_at"],
            "record": json.loads(row["record_json"]) if row["record_json"] is not None else None}


def _versions(database, entity, identifier, start, stop):
    # Each device contributes its most recent proposal, while untouched prior
    # content remains available as an ancestor only when its origin is known.
    return database.execute(
        "SELECT * FROM (SELECT seq,device_id,created_at,base_cursor,record_json IS NULL AS deleted, ROW_NUMBER() OVER "
        "(PARTITION BY device_id ORDER BY seq DESC) AS rank "
        "FROM conflict_content_versions v WHERE entity=? AND entity_id=? AND seq>=? AND seq<=?) "
        "WHERE rank=1 ORDER BY seq,device_id", (entity, identifier, start, stop)).fetchall()


# Queries below are assembled only from constant SQL fragments such as this one;
# every value is bound as a parameter. That is what their "nosec B608" relies on.
def _open_condition():
    return ("d.seq IS NULL AND NOT EXISTS (SELECT 1 FROM graduation_resolutions g "
            "WHERE g.resolution_seq=c.seq)")


def workspace(database, request, head, fail):
    status, offset, limit = request["status"], request["offset"], request["limit"]
    condition = _open_condition() if status == "open" else "d.seq IS NOT NULL"
    grouped = (" FROM content_conflicts c LEFT JOIN conflict_decisions d USING(seq,entity,entity_id) "
               "LEFT JOIN workspace_resolution_incidents wi USING(seq,entity,entity_id) WHERE " + condition +
               " GROUP BY c.entity,c.entity_id" +
               (",COALESCE(wi.batch_id,'legacy:'||c.seq)" if status == "resolved" else ""))
    total = database.execute("SELECT COUNT(*) FROM (SELECT 1" + grouped + ")").fetchone()[0]  # nosec B608
    groups = database.execute("SELECT c.entity,c.entity_id,MAX(c.seq) AS seq,MIN(c.previous_seq) AS first_seq" + grouped +  # nosec B608
                              " ORDER BY MAX(c.seq) DESC,c.entity,c.entity_id LIMIT ? OFFSET ?", (limit, offset)).fetchall()

    def describe(group, detailed=False):
        entity, identifier, seq, first = group["entity"], group["entity_id"], group["seq"], group["first_seq"]
        batch = database.execute("SELECT b.batch_id,b.created_at,b.operation_json FROM workspace_batches b JOIN workspace_resolution_incidents i "
            "ON i.batch_id=b.batch_id WHERE i.entity=? AND i.entity_id=? AND i.seq=?", (entity, identifier, seq)).fetchone()
        version_head = json.loads(batch["operation_json"])["cursor"] if status == "resolved" and batch else head
        versions = _versions(database, entity, identifier, first, version_head)
        cutoff = None
        if status == "open":
            reopen = database.execute("SELECT r.* FROM workspace_reopens r JOIN content_conflicts c "
                "ON c.seq=r.marker_seq AND c.entity=r.entity AND c.entity_id=r.entity_id "
                "LEFT JOIN conflict_decisions d USING(seq,entity,entity_id) "
                "WHERE r.entity=? AND r.entity_id=? AND d.seq IS NULL ORDER BY r.marker_seq DESC LIMIT 1",
                (entity, identifier)).fetchone()
        else:
            reopen = database.execute("SELECT * FROM workspace_reopens WHERE marker_seq=? AND entity=? AND entity_id=?",
                                      (seq, entity, identifier)).fetchone()
        if reopen:
            original_batch = database.execute("SELECT operation_json FROM workspace_batches WHERE batch_id=?",
                                              (reopen["original_batch"],)).fetchone()
            if original_batch:
                cutoff = json.loads(original_batch[0])["cursor"]
                versions = list(_versions(database, entity, identifier, first, cutoff))
                newer = _versions(database, entity, identifier, cutoff + 1, version_head)
                server_id = database.execute("SELECT collection_id FROM server_metadata").fetchone()[0]
                newest = max((entry["seq"] for entry in newer), default=0)
                versions.extend(entry for entry in newer if entry["device_id"] != server_id or entry["seq"] == newest)
        if not versions:
            raise fail("STORAGE_ERROR", "A conflict has no indexed source versions. Preserve the server database and inspect its ledger.", 500)
        current = database.execute("SELECT record_json FROM conflict_content_versions WHERE entity=? AND entity_id=? "
                                   "AND record_json IS NOT NULL AND seq<=? ORDER BY seq DESC LIMIT 1", (entity, identifier, version_head)).fetchone()
        record = json.loads(current[0]) if current else {}
        incidents = database.execute("SELECT c.seq,c.previous_seq,c.event_id FROM content_conflicts c "  # nosec B608
            "LEFT JOIN conflict_decisions d USING(seq,entity,entity_id) "
            "LEFT JOIN workspace_resolution_incidents wi USING(seq,entity,entity_id) WHERE c.entity=? AND c.entity_id=? AND " +
            condition + (" AND wi.batch_id=?" if status == "resolved" and batch else " AND c.seq=?" if status == "resolved" else "") + " ORDER BY c.seq",
            (entity, identifier, batch["batch_id"] if batch else seq) if status == "resolved" else (entity, identifier)).fetchall()
        copy_heads = []
        if reopen:
            copy_heads = [{"id": copy["copy_id"], "headSeq": copy["seq"]} for copy in database.execute(
                "SELECT c.copy_id,h.seq FROM workspace_copies c JOIN content_heads h "
                "ON h.entity=c.entity AND h.entity_id=c.copy_id WHERE c.batch_id=? AND c.entity=? AND c.original_id=? "
                "AND h.content_json IS NOT NULL ORDER BY c.copy_id", (reopen["original_batch"], entity, identifier))]
        revision_data = ([[v["seq"], v["device_id"]] for v in versions]
                         + [[x["seq"], x["previous_seq"]] for x in incidents]
                         + [[copy["id"], copy["headSeq"]] for copy in copy_heads])
        revision = hashlib.sha256(json.dumps(revision_data, separators=(",", ":")).encode()).hexdigest()
        row = {"entity": entity, "id": identifier, "seq": seq,
               "title": (record.get("front", "") if entity == "card" else record.get("name", ""))[:512],
               "deckId": record.get("deckId", "") if entity == "card" else identifier,
               "deviceIds": [v["device_id"] for v in versions], "createdAt": versions[-1]["created_at"],
               "deleted": bool(versions[-1]["deleted"]), "revision": revision,
               "versions": [{"seq": v["seq"], "deviceId": v["device_id"],
                             "deleted": bool(v["deleted"])} for v in versions]}
        if batch:
            row["batchId"] = batch["batch_id"]
            row["decidedAt"] = batch["created_at"]
        if reopen:
            row["reopened"] = True
            row["originalBatchId"] = reopen["original_batch"]
            row["copyHeads"] = copy_heads
        if not detailed and entity == "card" and record:
            try:
                if __package__:
                    from . import history_selection
                else:
                    import history_selection
                history = history_selection.review_devices(database, identifier)
            except history_selection.HistorySelectionError as error:
                history = []
                row["historyError"] = str(error)[:4096]
            row["historyDeviceIds"] = [item["deviceId"] for item in history]
        if not detailed:
            return row
        detail = {"seq": seq, "entity": entity, "id": identifier, "revision": revision,
                  "versions": [], "ancestor": None, "history": [], "copies": []}
        copy_batch = reopen["original_batch"] if reopen else batch["batch_id"] if batch else None
        if status == "resolved" and batch:
            decision = next(item for item in json.loads(batch["operation_json"])["items"]
                            if item["entity"] == entity and item["id"] == identifier)
            detail["decision"] = {"decidedAt": batch["created_at"], "results": decision["results"]}
        if copy_batch:
            detail["batchId"] = copy_batch
            for copy in database.execute("SELECT copy_id,source_seq FROM workspace_copies WHERE batch_id=? "
                                         "AND entity=? AND original_id=? ORDER BY copy_id",
                                         (copy_batch, entity, identifier)):
                current = database.execute("SELECT seq,content_json FROM content_heads WHERE entity=? AND entity_id=?",
                                           (entity, copy["copy_id"])).fetchone()
                detail["copies"].append({"id": copy["copy_id"], "sourceSeq": copy["source_seq"],
                    "seq": current["seq"] if current else 0,
                    "record": json.loads(current["content_json"]) if current and current["content_json"] is not None else None})
        for metadata in versions:
            version = database.execute("SELECT * FROM conflict_content_versions WHERE entity=? AND entity_id=? AND seq=?",
                                       (entity, identifier, metadata["seq"])).fetchone()
            entry = _version(version)
            if reopen and cutoff is not None and version["seq"] == versions[-1]["seq"] and version["seq"] > cutoff:
                entry["current"] = True
            if entry["record"] is None:
                last = database.execute("SELECT * FROM conflict_content_versions WHERE entity=? AND entity_id=? "
                    "AND device_id=? AND seq<? AND record_json IS NOT NULL ORDER BY seq DESC LIMIT 1",
                    (entity, identifier, version["device_id"], version["seq"])).fetchone()
                if last is None and version["base_cursor"] is not None:
                    last = database.execute("SELECT * FROM conflict_content_versions WHERE entity=? AND entity_id=? "
                        "AND seq<=? AND record_json IS NOT NULL ORDER BY seq DESC LIMIT 1",
                        (entity, identifier, version["base_cursor"])).fetchone()
                entry["lastRecord"] = json.loads(last["record_json"]) if last else None
            detail["versions"].append(entry)
        origin_a = database.execute("SELECT base_cursor FROM conflict_content_versions WHERE entity=? AND entity_id=? AND seq=?", (entity, identifier, first)).fetchone()
        initial_incident = incidents[0] if incidents else None
        origin_b = (database.execute("SELECT base_cursor FROM conflict_content_versions WHERE entity=? AND entity_id=? AND seq=?", (entity, identifier, initial_incident["seq"])).fetchone() if initial_incident else None)
        if origin_a and origin_b and origin_a[0] is not None and origin_b[0] is not None:
            ancestor = database.execute("SELECT * FROM conflict_content_versions WHERE entity=? AND entity_id=? "
                "AND seq<=? ORDER BY seq DESC LIMIT 1", (entity, identifier, min(origin_a[0], origin_b[0]))).fetchone()
            if ancestor:
                detail["ancestor"] = _version(ancestor)
        return detail

    rows = [describe(group) for group in groups]
    result = {"status": status, "offset": offset, "limit": limit, "cursor": head,
              "total": total, "hasMore": offset + len(rows) < total, "rows": rows}
    target = request.get("target")
    if target:
        selected_group = grouped.replace(" GROUP BY", " AND c.entity=? AND c.entity_id=? GROUP BY")
        args = (target["entity"], target["id"], target["seq"]) if status == "resolved" and "seq" in target else (target["entity"], target["id"])
        if status == "resolved" and "seq" in target:
            selected_group += " HAVING MAX(c.seq)=?"
        selected = database.execute("SELECT c.entity,c.entity_id,MAX(c.seq) AS seq,MIN(c.previous_seq) AS first_seq" +
            selected_group + " ORDER BY MAX(c.seq) DESC LIMIT 1", args).fetchone()
        if selected is None:
            raise fail("CONFLICT_CHANGED", "This conflict is no longer available. Refresh the conflict list.", 409)
        if "seq" in target and not database.execute("SELECT 1 FROM content_conflicts WHERE seq=? AND entity=? AND entity_id=?",
                (target["seq"], target["entity"], target["id"])).fetchone():
            raise fail("CONFLICT_CHANGED", "The selected conflict changed. Refresh the conflict list.", 409)
        result["detail"] = describe(selected, detailed=True)
    return result


def limit_page(result, offset, fail):
    """Bound wire pages without limiting the proposals available to a decision."""
    def size(value):
        return len(json.dumps(value, ensure_ascii=False, separators=(",", ":")).encode())

    detail = result.get("detail", {})
    entries = [(key, record) for key in ("versions", "copies") for record in detail.pop(key, [])]
    if offset and offset >= len(entries):
        raise fail("CONFLICT_CHANGED", "The version list changed. Refresh the selected conflict.", 409)
    if detail:
        detail.update(versions=[], copies=[])
    used = size(result) + 64
    if used > MAX_WORKSPACE_BYTES:
        raise fail("CONFLICT_WORKSPACE_LIMIT", "The conflict index exceeds the response limit. Contact the server administrator.", 413)
    for index in range(offset, len(entries)):
        key, record = entries[index]
        used += size(record) + 1
        if used > MAX_WORKSPACE_BYTES:
            if index == offset:
                raise fail("CONFLICT_WORKSPACE_LIMIT", "A single proposal exceeds the response limit. Contact the server administrator.", 413)
            result["nextDetailOffset"] = index
            break
        detail[key].append(record)


def prepare_resolution(database, operation, current, store, now, fail, history_selection, card_keys, validate_event, valid_uuid):
    """Validate all outcomes and prepare immutable changes in the caller's transaction."""
    from uuid import uuid4
    items = operation.get("items")
    if (operation.get("kind") != "resolve" or set(operation) != {"kind", "batchId", "cursor", "items"}
            or type(operation["cursor"]) is not int or operation["cursor"] != current
            or not isinstance(items, list) or not 1 <= len(items) <= 100):
        raise fail("INVALID_WORKSPACE", "Choose one to 100 current conflicts and refresh the batch.")
    if not valid_uuid(operation["batchId"]):
        raise fail("INVALID_WORKSPACE", "The batch identifier is invalid. Refresh and retry.")
    events, plans, decisions, relationships = [], [], [], []
    selected_records, new_ids = set(), set()
    for item in items:
        if (not isinstance(item, dict) or not {"seq", "entity", "id", "revision", "results"} <= item.keys()
                or not item.keys() <= {"seq", "entity", "id", "revision", "results", "copyActions"}
                or item["entity"] not in ("card", "deck") or not valid_uuid(item["id"])
                or type(item["seq"]) is not int or item["seq"] <= 0
                or not isinstance(item["revision"], str) or len(item["revision"]) != 64
                or not isinstance(item["results"], list) or len(item["results"]) > 5000):
            raise fail("INVALID_WORKSPACE", "A batch result is malformed. Review its outcomes and retry.")
        key = (item["entity"], item["id"])
        if key in selected_records:
            raise fail("INVALID_WORKSPACE", "A batch cannot resolve the same record twice.")
        selected_records.add(key)
        state = workspace(database, {"status": "open", "offset": 0, "limit": 1,
                            "target": {"entity": item["entity"], "id": item["id"], "seq": item["seq"]}}, current, fail)
        detail = state["detail"]
        if detail["revision"] != item["revision"]:
            raise fail("CONFLICT_CHANGED", "A proposal changed while preparing this batch. Refresh it before confirming.", 409)
        live_copies = {copy["id"]: copy for copy in detail["copies"] if copy["record"] is not None}
        copy_actions = item.get("copyActions", [])
        if not isinstance(copy_actions, list):
            raise fail("INVALID_WORKSPACE", "Choose what to do with every linked copy.")
        seen_copies = set()
        for action in copy_actions:
            if (not isinstance(action, dict) or set(action) != {"id", "headSeq", "action"}
                    or not valid_uuid(action["id"])
                    or action["id"] not in live_copies or action["id"] in seen_copies
                    or type(action["headSeq"]) is not int or action["headSeq"] != live_copies[action["id"]]["seq"]
                    or action["action"] not in ("retain", "delete")):
                raise fail("CONFLICT_CHANGED", "A linked copy changed or its action is invalid. Refresh before confirming.", 409)
            seen_copies.add(action["id"])
        if live_copies.keys() != seen_copies:
            raise fail("INVALID_WORKSPACE", "Choose whether to retain or delete each linked copy.")
        versions = {version["seq"]: version["record"] for version in detail["versions"]}
        pending = database.execute("SELECT c.seq FROM content_conflicts c LEFT JOIN conflict_decisions d USING(seq,entity,entity_id) "  # nosec B608
            "WHERE c.entity=? AND c.entity_id=? AND " + _open_condition(), key).fetchall()
        decisions.extend((row[0], *key) for row in pending)
        outputs = item["results"]
        if not outputs:
            if all(record is not None for record in versions.values()):
                raise fail("INVALID_WORKSPACE", "Deletion is unavailable because no device proposed deleting this record.")
            events.extend(store.resolve_record(database, *key, None, now))
            for action in copy_actions:
                if action["action"] == "delete":
                    events.extend(store.resolve_record(database, item["entity"], action["id"], None, now))
            continue
        for index, result in enumerate(outputs):
            if (not isinstance(result, dict) or set(result) - {"sourceSeq", "edits", "devices", "copyId"}
                    or not {"sourceSeq", "edits", "devices"} <= result.keys()
                    or type(result["sourceSeq"]) is not int or result["sourceSeq"] not in versions
                    or versions[result["sourceSeq"]] is None or not isinstance(result["edits"], dict)
                    or not isinstance(result["devices"], list)):
                raise fail("INVALID_WORKSPACE", "Choose a saved version and valid history for each result.")
            if index == 0 and "copyId" in result:
                raise fail("INVALID_WORKSPACE", "The first result retains the original record identifier.")
            if index:
                identifier = result.get("copyId")
                if (not valid_uuid(identifier) or identifier in new_ids
                        or database.execute("SELECT 1 FROM content_heads WHERE entity_id=?", (identifier,)).fetchone()):
                    raise fail("INVALID_WORKSPACE", "Each copy needs a new, unused identifier.")
                new_ids.add(identifier)
                relationships.append((operation["batchId"], item["entity"], item["id"], identifier, result["sourceSeq"]))
            else:
                identifier = item["id"]
            allowed = {"front", "back", "tags", "deckId", "pointCount"} if item["entity"] == "card" else {"name", "description", "parentId"}
            if not result["edits"].keys() <= allowed:
                raise fail("INVALID_WORKSPACE", "A result contains an unsupported field.")
            if item["entity"] == "deck" and result["devices"]:
                raise fail("INVALID_WORKSPACE", "Deck results cannot select card review history.")
            source_record = versions[result["sourceSeq"]]
            source_parent = source_record.get("deckId", "") if item["entity"] == "card" else source_record.get("parentId", "")
            source_private = bool(source_record.get("localOnly", False)) or (
                bool(source_parent) and store.local_only(database, "deck", source_parent))
            record = dict(source_record, **result["edits"], id=identifier)
            # Preserve local-model restrictions when a version predates its mark
            # or a result moves outside the marked hierarchy.
            record.pop("localOnly", None)
            if source_private or store.local_only(database, item["entity"], item["id"]):
                record["localOnly"] = True
            if index:
                record["createdAt"] = now
            if item["entity"] == "card":
                record["modifiedAt"] = now
                try:
                    plan = history_selection.prepare_history(database, item["id"], record, result["devices"], now, card_keys)
                except history_selection.HistorySelectionError as error:
                    raise fail("INVALID_WORKSPACE", str(error)) from error
                payload = {"card": record, "variants": plan["variants"], "restore": True,
                           "freshVariantIds": [v["id"] for v in plan["variants"]] if index else []}
                drafts = [("card.upsert", payload)]
                drafts.extend(("review.add", {"review": rating["review"], "historyOnly": True})
                              for rating in plan["ratings"] if rating["createHistory"])
                drafts.extend(("variant.upsert", {"variant": variant}) for variant in plan["variants"])
                plans.append(plan)
            else:
                drafts = [("deck.upsert", {"deck": record, "restore": True})]
            for kind, payload in drafts:
                event = {"id": str(uuid4()), "deviceId": store.collection_id, "createdAt": now,
                         "type": kind, "payload": payload}
                events.append((event, validate_event(event, store.collection_id)))
            if len(events) > 5000:
                raise fail("INVALID_WORKSPACE", "This batch exceeds 5000 generated changes. Resolve fewer conflicts at once.", 413)
        for action in copy_actions:
            if action["action"] == "delete":
                events.extend(store.resolve_record(database, item["entity"], action["id"], None, now))
    parents = {row["deck_id"]: row["parent_id"] for row in database.execute(
        "SELECT deck_id,parent_id FROM deck_parents WHERE deleted=0")}
    deleted_decks = {event["payload"]["id"] for event, _ in events if event["type"] == "deck.delete"}
    for event, _ in events:
        kind, payload = event["type"], event["payload"]
        if kind == "deck.upsert":
            record = payload["deck"]
            identifier, parent = record["id"], record.get("parentId", "")
            if parent and (parent not in parents or parent in deleted_decks):
                raise fail("INVALID_WORKSPACE", "A resulting deck's parent is unavailable or selected for deletion. Choose another parent.")
            parents[identifier] = parent
            seen = set()
            current = identifier
            while current:
                if current in seen:
                    raise fail("INVALID_WORKSPACE", "The selected deck moves create a cycle. Choose another parent.")
                seen.add(current)
                current = parents.get(current, "")
        elif kind == "card.upsert":
            destination = payload["card"]["deckId"]
            if destination not in parents or destination in deleted_decks:
                raise fail("INVALID_WORKSPACE", "A resulting card's deck is unavailable or selected for deletion. Choose another deck.")
        elif kind == "deck.delete":
            parents.pop(payload["id"], None)
    return events, plans, decisions, relationships


def prepare_reopen(database, operation, current, store, now, fail, validate_event, valid_uuid):
    """Prepare append-only reopening markers after validating every selected decision."""
    from uuid import uuid4
    items = operation.get("items")
    if (set(operation) != {"kind", "batchId", "cursor", "items"} or operation.get("kind") != "reopen"
            or not valid_uuid(operation.get("batchId")) or type(operation.get("cursor")) is not int
            or operation["cursor"] != current or not isinstance(items, list) or not 1 <= len(items) <= 100):
        raise fail("INVALID_WORKSPACE", "Choose one to 100 current resolutions and refresh the history.")
    seen, events, markers = set(), [], {}
    for item in items:
        if (not isinstance(item, dict) or set(item) != {"seq", "entity", "id", "revision"}
                or item["entity"] not in ("card", "deck") or not valid_uuid(item["id"])
                or type(item["seq"]) is not int or item["seq"] <= 0
                or not isinstance(item["revision"], str) or len(item["revision"]) != 64):
            raise fail("INVALID_WORKSPACE", "A selected resolution is invalid. Refresh the history.")
        key = (item["entity"], item["id"])
        if key in seen:
            raise fail("INVALID_WORKSPACE", "A batch cannot reopen the same record twice.")
        seen.add(key)
        if database.execute("SELECT 1 FROM content_conflicts c LEFT JOIN conflict_decisions d USING(seq,entity,entity_id) "  # nosec B608
                            "WHERE c.entity=? AND c.entity_id=? AND " + _open_condition(), key).fetchone():
            raise fail("CONFLICT_CHANGED", "This record already has an open conflict. Refresh the conflict list.", 409)
        state = workspace(database, {"status": "resolved", "offset": 0, "limit": 1,
                          "target": {"entity": item["entity"], "id": item["id"], "seq": item["seq"]}}, current, fail)
        detail = state["detail"]
        if detail["seq"] != item["seq"] or detail["revision"] != item["revision"]:
            raise fail("CONFLICT_CHANGED", "This resolution changed. Refresh the history before reopening it.", 409)
        original = database.execute("SELECT previous_seq,previous_event_id FROM content_conflicts c "
                                    "LEFT JOIN workspace_resolution_incidents wi USING(seq,entity,entity_id) "
                                    "WHERE c.entity=? AND c.entity_id=? AND (c.seq=? OR wi.batch_id=?) "
                                    "ORDER BY previous_seq LIMIT 1", (*key, item["seq"], detail.get("batchId"))).fetchone()
        if original is None:
            raise fail("CONFLICT_CHANGED", "The original conflict is unavailable. Refresh the history.", 409)
        event = {"id": str(uuid4()), "deviceId": store.collection_id, "createdAt": now,
                 "type": "conflict.reopen", "payload": {"entity": item["entity"], "id": item["id"],
                              "resolutionSeq": item["seq"], "batchId": operation["batchId"]}}
        events.append((event, validate_event(event, store.collection_id)))
        markers[event["id"]] = {"previousSeq": original["previous_seq"],
                                "previousEventId": original["previous_event_id"],
                                "originalBatchId": detail.get("batchId")}
    return events, markers
