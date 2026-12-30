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
        "SELECT * FROM (SELECT v.*, ROW_NUMBER() OVER "
        "(PARTITION BY device_id ORDER BY seq DESC) AS rank "
        "FROM conflict_content_versions v WHERE entity=? AND entity_id=? AND seq>=? AND seq<=?) "
        "WHERE rank=1 ORDER BY seq,device_id", (entity, identifier, start, stop)).fetchall()


def _open_condition():
    return ("d.seq IS NULL AND NOT EXISTS (SELECT 1 FROM graduation_resolutions g "
            "WHERE g.resolution_seq=c.seq)")


def workspace(database, request, head, fail):
    status, offset, limit = request["status"], request["offset"], request["limit"]
    condition = _open_condition() if status == "open" else "d.seq IS NOT NULL"
    grouped = (" FROM content_conflicts c LEFT JOIN conflict_decisions d USING(seq,entity,entity_id) "
               "WHERE " + condition + " GROUP BY c.entity,c.entity_id")
    total = database.execute("SELECT COUNT(*) FROM (SELECT 1" + grouped + ")").fetchone()[0]
    groups = database.execute("SELECT c.entity,c.entity_id,MAX(c.seq) AS seq,MIN(c.previous_seq) AS first_seq" + grouped +
                              " ORDER BY MAX(c.seq) DESC,c.entity,c.entity_id LIMIT ? OFFSET ?", (limit, offset)).fetchall()

    def describe(group, detailed=False):
        entity, identifier, seq, first = group["entity"], group["entity_id"], group["seq"], group["first_seq"]
        versions = _versions(database, entity, identifier, first, head)
        if not versions:
            raise fail("STORAGE_ERROR", "A conflict has no indexed source versions. Preserve the server database and inspect its ledger.", 500)
        current = database.execute("SELECT record_json FROM conflict_content_versions WHERE entity=? AND entity_id=? "
                                   "AND record_json IS NOT NULL AND seq<=? ORDER BY seq DESC LIMIT 1", (entity, identifier, head)).fetchone()
        record = json.loads(current[0]) if current else {}
        incidents = database.execute("SELECT c.seq,c.previous_seq,c.event_id FROM content_conflicts c "
            "LEFT JOIN conflict_decisions d USING(seq,entity,entity_id) WHERE c.entity=? AND c.entity_id=? AND " +
            condition + " ORDER BY c.seq", (entity, identifier)).fetchall()
        revision_data = [[v["seq"], v["device_id"]] for v in versions] + [[x["seq"], x["previous_seq"]] for x in incidents]
        revision = hashlib.sha256(json.dumps(revision_data, separators=(",", ":")).encode()).hexdigest()
        row = {"entity": entity, "id": identifier, "seq": seq,
               "title": record.get("front", "") if entity == "card" else record.get("name", ""),
               "deckId": record.get("deckId", "") if entity == "card" else identifier,
               "deviceIds": [v["device_id"] for v in versions], "createdAt": versions[-1]["created_at"],
               "deleted": versions[-1]["record_json"] is None, "revision": revision,
               "versions": [{"seq": v["seq"], "deviceId": v["device_id"],
                             "deleted": v["record_json"] is None} for v in versions]}
        batch = database.execute("SELECT b.batch_id,b.created_at FROM workspace_batches b, "
            "json_each(b.operation_json,'$.items') i WHERE json_extract(i.value,'$.entity')=? "
            "AND json_extract(i.value,'$.id')=? AND json_extract(i.value,'$.seq')=? "
            "ORDER BY b.created_at DESC,b.batch_id DESC LIMIT 1", (entity, identifier, seq)).fetchone()
        if batch:
            row["batchId"] = batch["batch_id"]
            row["decidedAt"] = batch["created_at"]
        if not detailed:
            return row
        detail = {"seq": seq, "entity": entity, "id": identifier, "revision": revision,
                  "versions": [], "ancestor": None, "history": [], "copies": []}
        if batch:
            detail["batchId"] = batch["batch_id"]
            for copy in database.execute("SELECT copy_id,source_seq FROM workspace_copies WHERE batch_id=? "
                                         "AND entity=? AND original_id=? ORDER BY copy_id",
                                         (batch["batch_id"], entity, identifier)):
                current = database.execute("SELECT seq,content_json FROM content_heads WHERE entity=? AND entity_id=?",
                                           (entity, copy["copy_id"])).fetchone()
                detail["copies"].append({"id": copy["copy_id"], "sourceSeq": copy["source_seq"],
                    "seq": current["seq"] if current else 0,
                    "record": json.loads(current["content_json"]) if current and current["content_json"] is not None else None})
        for version in versions:
            entry = _version(version)
            if entry["record"] is None:
                last = database.execute("SELECT * FROM conflict_content_versions WHERE entity=? AND entity_id=? "
                    "AND device_id=? AND seq<? AND record_json IS NOT NULL ORDER BY seq DESC LIMIT 1",
                    (entity, identifier, version["device_id"], version["seq"])).fetchone()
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
        selected = database.execute("SELECT c.entity,c.entity_id,MAX(c.seq) AS seq,MIN(c.previous_seq) AS first_seq" +
            grouped.replace(" GROUP BY", " AND c.entity=? AND c.entity_id=? GROUP BY"), (target["entity"], target["id"])).fetchone()
        if selected is None:
            raise fail("CONFLICT_CHANGED", "This conflict is no longer available. Refresh the conflict list.", 409)
        if "seq" in target and not database.execute("SELECT 1 FROM content_conflicts WHERE seq=? AND entity=? AND entity_id=?",
                (target["seq"], target["entity"], target["id"])).fetchone():
            raise fail("CONFLICT_CHANGED", "The selected conflict changed. Refresh the conflict list.", 409)
        result["detail"] = describe(selected, detailed=True)
    if len(json.dumps(result, ensure_ascii=False, separators=(",", ":")).encode()) > MAX_WORKSPACE_BYTES:
        raise fail("CONFLICT_WORKSPACE_LIMIT", "Conflict details exceed the response limit. Reduce content size or contact the server administrator.", 413)
    return result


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
        if (not isinstance(item, dict) or set(item) != {"seq", "entity", "id", "revision", "results"}
                or item["entity"] not in ("card", "deck") or not valid_uuid(item["id"])
                or type(item["seq"]) is not int or item["seq"] <= 0
                or not isinstance(item["revision"], str) or len(item["revision"]) != 64
                or not isinstance(item["results"], list) or len(item["results"]) > 20):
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
        versions = {version["seq"]: version["record"] for version in detail["versions"]}
        pending = database.execute("SELECT c.seq FROM content_conflicts c LEFT JOIN conflict_decisions d USING(seq,entity,entity_id) "
            "WHERE c.entity=? AND c.entity_id=? AND " + _open_condition(), key).fetchall()
        decisions.extend((row[0], *key) for row in pending)
        outputs = item["results"]
        if not outputs:
            if all(record is not None for record in versions.values()):
                raise fail("INVALID_WORKSPACE", "Deletion is unavailable because no device proposed deleting this record.")
            events.extend(store.resolve_record(database, *key, None, now))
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
            record = dict(versions[result["sourceSeq"]], **result["edits"], id=identifier)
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
