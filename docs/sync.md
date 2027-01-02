# Sync server

BetterFlash sync shares one collection per account between devices. The server
maintains the **master ledger**, an append-only change ledger for that account,
and stores content-addressed attachments separately. Clients
remain usable offline and exchange saved changes when Sync is requested.

Each desktop and Android device keeps a local append-only change ledger of
its own saved changes. Each **change object** has an immutable ID, device ID,
type, payload and creation time. The server assigns a sequence number when
it first accepts a change. Repairs, corrections and undo append new changes.
The current decks, cards and schedules are mutable views of those changes.
A device keeps its download position and pending uploads separately. It does
not need a full local copy of the master ledger.

Protocol 5 calls change objects `events`. SQLite uses `events` for the master
ledger and `local_events` for the local ledger. The local `echoed` flag tracks
delivery independently of the immutable change JSON. Operational logs contain
diagnostics and are separate from both ledgers.

In Settings > Sync, save the server address, then save a device token.
Start with **Synchronize now**. A successful manual sync with no open
conflicts enables automatic sync for this collection and server unless
**Always sync manually** is selected. Automatic sync runs three seconds
after returning to the foreground and every five minutes while active.
Transient failures retry with increasing delays up to fifteen minutes. An
outage reminder appears after thirty minutes of active use. Authentication
and other failures requiring intervention pause automatic sync. Check the
details in Settings, correct the problem and sync manually.

An open content conflict pauses automatic sync across restarts. While
paused, even in always-manual mode, the active app checks account status
every five minutes. This authenticated check sends no changes and leaves
the download cursor and local content alone. If another device resolves the
conflicts, choose **Sync now** to receive the decisions. A conflict-free
manual sync is required to resume automatic sync after the last decision.
Marking notices read does not lift the pause.

### Send a phone token over USB

Use the token generated for this phone and account. Keep the PC, laptop,
rehearsal phone and main phone tokens separate. The utility checks the token
format. Only the sync server can verify which account it belongs to.

1. Connect one phone to a trusted Linux computer, enable USB debugging and
   authorize the computer. Run `adb devices` and check that the phone is
   listed as `device`. The utility uses the local ADB server on port 5037.
2. In BetterFlash Preview for rehearsal or BetterFlash for daily use, open
   Settings > Sync, enter the server address and tap **Save connection**.
   Leave the token field empty and tap **Receive token**. To replace a
   saved token, first use **Clear token** deliberately.
3. From the project root after a desktop build, run
   `scripts/send-sync-token.sh`. Paste the generated 43-character phone
   token at the hidden prompt and press Enter. Keep the token out of command
   arguments and shell history. Clear any clipboard copy after use.
4. Check the app name, server and all four code groups on both screens.
   Cancel if anything differs. Otherwise type `SEND` and press Enter on the
   computer, then tap **Codes match, save token** on Android.
5. Wait for the phone to confirm secure storage. If USB disconnects, check
   the phone's token status before retrying. Saving does not start a sync.
   Choose **Synchronize now** when ready.

The receiver closes after two minutes or when the app leaves the foreground.
Transfer uses a dedicated encrypted USB channel. Disable USB debugging again
when finished if you do not otherwise need it.

### First sync with independent collections

Select **Always sync manually** on both devices. Before connecting them,
export a separate portable backup
on each one and keep both originals. A fresh server starts with an empty
master ledger. Sync one device to completion, then sync the other, then
sync the first again. Leave automatic sync off until you have checked both.
Devices upload their pending changes. A sync does not scan an arbitrary
database and reconstruct missing local change history.

Records with different IDs remain separate even when their text or deck
names match. Competing edits with the same ID use the conflict rules below.
If a device has a pending-change error, preserve its database and backup
before trying to repair it. Never clear a device to make the other one win.

### Reset the sync connection

Use **Settings > Sync > Reset sync connection** when moving the local
collection to a different server database or account. Updating an address
or rotating a token for the same account does not require a reset. If a
server restore unexpectedly changed its identity, restore the original
server database first.

1. Export a backup. Finish active reviews, downloads and conflict decisions.
   Choose a device with the complete collection. Changes still on other
   devices or only on the old server will not be copied by this step.
2. Confirm **Reset connection**. BetterFlash saves a private SQLite recovery
   copy in the collection's `recovery` directory, disconnects this device,
   clears the saved address and requests removal of its saved token.
   Environment credentials must be removed separately. The server and
   other devices stay unchanged. Session undo and redo are cleared.
3. Save the new server address and device token. Choose **Synchronize now**.
   A nonempty collection requires an empty destination account on a server
   supporting `seed-empty-collection`. Use a separate empty local collection
   to join a populated account. Check the uploaded cards and reviews before
   connecting additional devices.

The first upload includes the current deck hierarchy, cards, referenced
media, schedules and review history, including downloaded records and
unsent edits. Old deletion requests and the original server's conflict
history are excluded. Local checkpoints remain on the device. A recovery
copy of SQLite alone does not include the separate media files.

BetterFlash blocks the reset if it cannot preserve a recovery copy, read
the records, or finish outstanding remote work safely. If the old server
is unavailable with pending changes or conflicts, keep the original
collection and its media. Export and verify a portable backup in a separate
collection before migrating the available records. Unreceived changes
require recovering the old server.

### Reviewing conflicts

Open **View conflicts** from the banner or **Settings > Sync**. The list
groups records by deck. Collapse a group to set it aside. Opening a conflict
or its history requires a connection. Browsing leaves pending uploads and
the local download position untouched.

Compare versions by device, or show them all. Swipe between versions on a
phone. The common ancestor appears when both change origins are known.
For older changes the server may lack that information. Deleted versions
show their last known content struck through when available. Switch to raw
Markdown to inspect source changes.

Choose **Resolve** to prepare a result. No version is selected initially.

- Use one version, or merge manually. For a manual merge choose the source
  of the record settings, then type or copy individual fields into an empty
  result. Check the destination deck and rendered preview.
- To keep several versions, select them and identify which keeps the
  original ID. Each other result becomes an independent copy. A copied
  deck contains its own metadata only.
- Each retained card starts fresh by default. Select one or more devices
  to inherit their reviews, including for a manual merge. Preview the
  resulting schedule for each direction or cloze. The server deduplicates
  reviews and replays them in chronological order. Missing historical
  clock adjustments use the recorded timestamps.
- Select a group or use Ctrl-click, Shift-click, Ctrl+A or touch long-press
  to work in bulk. Prefer a device or keep all versions, then inspect the
  grouped outcomes and override individual records. Bulk deletions require
  explicit consent. Only ready records are submitted, up to 100 together.

Drafts stay on this device between sessions without expiring. Undo and redo
in the workspace affect unconfirmed drafts. Reset discards one draft and
restart discards the entire collection's drafts on this device. Review any
changed proposals again before confirming. If there are pending local edits
or the server has moved ahead, synchronize and refresh first.

After confirmation, synchronize the other devices. If the connection breaks,
check **Resolution history** before trying again. Reopen an individual
decision or select its batch. Reopening preserves subsequent edits and
reviews and pauses automatic sync. Inspect the current version alongside
the proposals and explicitly retain or delete linked copies when deciding
again. The ledger retains prior decisions indefinitely.

## Shared data and device preferences

| Shared within an account | Kept on each device |
| --- | --- |
| Deck hierarchy and descriptions; card text, tags, kinds, and point counts | Appearance, fonts, rendering, window and navigation state |
| Independent forward, reverse, and numbered-cloze schedules | Model/provider selections, acceleration, downloaded models |
| Review history, session metadata, rating corrections, postponements | Voice, microphone, narration playback, search and shortcut settings |
| Referenced imported images and saved narration recordings | Provider credentials, sync token, endpoint and last-sync display |
| Content deletions and explicit restoration operations | Checkpoint history and session undo/redo stacks |

Restoring a local checkpoint or undoing a collection mutation emits shared
content operations. Generated text saved into a card is card content; selecting
a model or opening a page never invokes inference or sends model preferences.

## Local service

Run the service with a bearer token of at least 24 characters:

```sh
export BETTERFLASH_SYNC_TOKEN="$(python3 -c 'import secrets; print(secrets.token_urlsafe(32))')"
python3 server/main.py --initialize-storage --port 8765 \
  --database /workspace/betterflash-sync/collection.sqlite \
  --media /workspace/betterflash-sync/media
```

The initialization command exits without listening. Run the same Python command
without `--initialize-storage` to serve. On subsequent starts only use serve mode.

Configure `http://127.0.0.1:8765` in desktop Sync settings and enter the same token.
For an environment token, also export `BETTERFLASH_SYNC_ENDPOINT` as the exact
server endpoint (the origin or full `/v1/sync` URL). The app only uses
`BETTERFLASH_SYNC_TOKEN` for that normalized endpoint, including its path and
port. It never supplies that environment token when another endpoint is selected.
Environment credentials are explicitly read-only: token editing and removal
report that the variable must be changed or unset followed by an app restart.
To use editable keyring credentials, unset the environment token before starting
the app. Pending keyring writes/removals are drained for up to ten seconds at
endpoint replacement and shutdown; a stalled operation blocks endpoint changes
and reports `KEYRING_PENDING`. An operation still blocked at shutdown is reported
to the application log. Unlock the keyring and verify the credential before
restarting if that happens.

The server and provisioning tool require Python 3.11 or newer; the server also requires Pillow with PNG, JPEG, GIF, and WebP support.
Install the distribution's `python3-pillow` (Fedora) or `python3-pil` (Debian)
if the distribution keeps that package patched, and otherwise a current Pillow
from PyPI for the Python that runs the server. No graphical display is needed.
The server decodes every attachment a device uploads, so an outdated Pillow
lets a device that holds a token exhaust the host's memory or processor with
one small file. The Vultr deployment carries its own pinned Pillow in every
release for that reason (`server/deploy/vultr/requirements.txt`). A missing
Pillow installation fails startup before listening. At log level `INFO` the
`startup` record in the server log names the Pillow version in use.

For multiple user accounts, omit `BETTERFLASH_SYNC_TOKEN` and start with an
immutable credential registry and data root. First provision the registry as shown below.
For a new account only, run the following command once with an extra
`--initialize-storage` argument, then run it as written:

```sh
python3 server/main.py --port 8765 \
  --accounts-file /etc/betterflash/accounts.json \
  --data-dir /workspace/betterflash-sync/accounts
```

Initialize a registry and a separate private token file with:

```sh
python3 server/provision.py --accounts-file /private/path/accounts.json \
  --token-file /private/path/device-token
```

The parent directories must exist. Both files are staged and synced with mode
`0600` before exclusive publication; existing paths are never overwritten.
Caught write, publication, and fsync failures roll back only files published by
that invocation, so a clean retry is possible. Concurrent invocations can publish
only one registry/token pair. The two destinations are not a single filesystem
transaction: after power loss or forcible termination during publication,
check both outputs and remove an incomplete new pair before retrying. Never run
provisioning against a registry used by a running service. The command prints no credentials. Copy
the registry to the server and enter the token from the private file in each
device's existing Sync settings. Generate high-entropy tokens; hashes cannot
make a human-chosen password safe. Distinct random tokens for individual devices
may be added as hashes under the same account to permit separate revocation.

The registry contains SHA-256 digests rather than bearer tokens. Each account
gets an independent SQLite database and media directory beneath its canonical
UUID, and token rotation is supported by listing multiple digests:

```json
{"accounts":[{"id":"11111111-1111-4111-8111-111111111111",
  "tokenSha256":["0000000000000000000000000000000000000000000000000000000000000000"]}]}
```

The registry is loaded at startup; restart the service after changing it. To
revoke the last device, retain the account ID and set `"tokenSha256": []`.
This disables that account's authentication without deleting its collection or
preventing other accounts from starting. Restore a valid digest and restart to
reenable access. Revocation is effective after restart, including in-flight
requests that were accepted by the old process.

An authenticated `GET /v1/info` returns the account's stable `collectionId`,
protocol version, and capabilities. Protocol 5 clients check this identity
before uploading attachments or events and bind it locally in the transaction
that applies the first successful response. Subsequent sync attempts to a
different account or replacement server database fail before uploading. Keep
the server identity when restoring its database. To move local data, use
[Reset the sync connection](#reset-the-sync-connection). Changing the
address or token alone preserves the binding. An unbound collection's first sync trusts the account
selected by its endpoint and token, so verify them before the initial sync.

For a nonempty reset, the client checks the `seed-empty-collection`
capability and `firstEventId` from the authenticated info response before
uploading media. The first sync POST carries `seedEmptyCollection: true`.
The server checks for an empty ledger under the write lock, allowing a
retry with the same first event ID after a lost response. Older servers
continue to support ordinary sync and joining from an empty collection.

An authenticated `GET /v1/authorize` answers `200` from the token alone and
`401` otherwise. It reads no body and takes none of the account's request
slots. It exists for a reverse proxy that buffers request bodies: the proxy
asks it first (Caddy's `forward_auth`), so a caller without a valid token
cannot make the proxy hold a body in memory.

## Hosted deployment

The [Vultr runbook](sync-deploy-vultr.md) covers a complete private server step
by step. The rest of this section describes the generic requirements.

Use a server reachable from both devices, with a public DNS name and HTTPS.
The native client permits plaintext HTTP only on localhost. Example
[systemd](../server/deploy/betterflash-sync.service) and
[Caddy](../server/deploy/Caddyfile) configurations are provided. Install the
server code under `/opt/betterflash/server/`, put the root-readable registry at
`/etc/betterflash-sync/accounts.json`, install both service units, replace the Caddy
hostname, and follow the [first deployment runbook](sync-operations.md). systemd passes the registry through its
credential directory and grants write access only to the service state
directory. Never expose the backend port directly; keep its loopback binding.
The examples require systemd credential support and Caddy with the
`request_body` directive. Validate the proxy configuration on the host before
enabling it. Restrict access and storage usage at the host/proxy as appropriate.
A proxy that buffers request bodies should authorize each request with
`/v1/authorize` first, as the [Vultr Caddyfile](../server/deploy/vultr/caddy/Caddyfile)
does. Set `SQLITE_TMPDIR` to a private directory on the same protected storage
as the state when the system's `/var/tmp` is not: the server creates that
directory and refuses to start if it cannot use it.

Enter the same HTTPS origin and account token on Linux and the phone. Sync the
PC after authoring, sync the phone before reviewing, then sync it afterward.
Sync the PC again to see the phone's review history and due dates. Airplane-mode
reviews remain local until that device successfully syncs. Sync is currently
explicit; this change does not add background mobile synchronization or verify
the Android client on a physical device.

Back up each account database and its complete media directory together while
the service is stopped. Alternatively use SQLite's online backup API and a
consistent media snapshot. A plain copy of a live WAL database file can omit
committed events. Preserve the credential registry separately, and keep raw
device tokens out of collection backups. Restore the complete database,
including `server_metadata`, to keep existing devices bound. Master ledgers and
attachment history are retained without automatic pruning so an offline device
can catch up. The server bounds logical database size, media bytes and file count per
account. Monitor actual disk space and inodes separately, including journals,
temporary files and diagnostics. Reserve space for recovery on the host.
See [storage limits and recovery](sync-operations.md). Do not delete historical attachments merely because current cards no longer
reference them; an offline device may still need them during replay.

The backend bounds a connection's network lifetime to 30 seconds, including
headers, body reads, and response writes, with a separate 20-second socket
inactivity timeout. Socket shutdown does not cancel an image decode or a
database statement that is already running, but the server starts no further
attachment check once the deadline has passed and abandons the request. A
commit whose response was lost is reconciled by an idempotent retry. A slow
trickle cannot extend that deadline. There are at
most 32 worker threads and four authenticated requests per account (including
all its device tokens). Excess account requests receive `429 ACCOUNT_BUSY`;
excess global requests receive `503 SERVER_BUSY`. Retry after existing requests
finish. Unauthenticated partial headers still consume global slots until their
deadline. Keep the backend loopback-only and protect the VPN/proxy boundary;
these bounds are not a substitute for public-edge connection/rate controls.

Checking an attachment decodes it, which is the server's most expensive
operation: one 32-megapixel image holds about 128 MiB while decoded. Only the
decoder named by the file's extension ever parses its bytes. At most four
images are decoded at once in the whole process and two per account; a request
that cannot get a decoder before its deadline receives `503 SERVER_BUSY`. An
event's attachment count and total size are checked from file metadata before
any attachment is read. A sync request decodes the attachments of the events it
uploads before it takes the account's write lock. Each account remembers its
16384 most recently checked attachments, so a request cut off at the deadline
(`503 REQUEST_TIMEOUT`) resumes on retry rather than starting again.

## Protocol and compatibility

Upgrade the server and every synced device together to protocol 5. Clients send
`X-BetterFlash-Protocol: 5`; the server rejects older clients with HTTP 426.
New clients require `/v1/info` to advertise `review-timeline`, `independent-schedules`,
`hierarchy-repair`, `short-interval-schedules`, and `numbered-cloze-markers`. Mixing old
clients could overwrite review schedules with stale card snapshots.
Media uploads require `X-BetterFlash-Collection` to match the identity obtained
from `/v1/info`; the server checks it before accepting attachment bytes. Clients
also send this binding when downloading media.
Existing prototype ledgers remain readable, but legacy resets encoded only as card
snapshots cannot be distinguished from content edits during fresh replay. If
such resets matter, back up the current collection and explicitly reset or
postpone the affected schedules again using upgraded clients before adding a
new device. Never discard pending local changes to resolve a version error.

The service binds to `127.0.0.1`, uses SQLite write-ahead logging with synchronous FULL commits, and accepts atomic batches of at most 100 events and 4 MiB. Each event is limited to 3 MiB. Clients send a device UUID and integer cursor to `POST /v1/sync`; the response includes accepted event IDs, events after that cursor (up to 1000 and approximately 6 MiB), the new cursor, and media references. Event IDs are idempotent. A successful retry acknowledges the same IDs even if they were already stored. Reusing an ID with different canonical JSON returns a conflict and rolls back the entire batch.

The request envelope is:

```json
{"deviceId":"11111111-1111-4111-8111-111111111111","cursor":0,"events":[]}
```

An optional `changeOrigins` map associates submitted change IDs with the
master-ledger `cursor` known when each change was saved. A `previousId` can
identify a pending local predecessor for the same record. Desktop and Android
persist these values alongside the local change in one transaction. Retries
and uploads split by size, attachment limits or count keep the original base.
The request cursor still determines which changes to download. On upgrade,
pending changes without an origin use the position known at upgrade. An
earlier position that was never saved cannot be reconstructed.

Upgrade the server first. Protocol 5 servers without this extension ignore
the map, and clients that omit it receive request-cursor conflict detection.
Neither side rewrites the original change JSON.

Servers advertising `conflict-recovery` return `conflictSummary` with account
counts for `open`, `resolved` and `scheduleRepairs`. The updated server also provides
these totals on authenticated `GET /v1/info`. Each sync page carries
`activeConflicts`, a distinct list of open card and deck IDs across the
account. Several incidents may concern a single record. The server rejects
an index over 4 MiB before committing uploads. Upgrade the server first.
The client checks for the `active-conflicts` capability before uploading.
An account already over the index limit needs administrator assistance.
The same response limit applies to decisions.

Upgrade the server and all clients together before reopening decisions.
The `conflict-workspace` capability adds `conflictWorkspace` to authenticated
`POST /v1/sync`. Read requests page through open records or resolved
incidents and optionally request a target and schedule preview. A mutation
identifies the ledger cursor, batch UUID, record revisions and selected
results. The server validates the full batch before committing changes and
returns `workspaceBatchId`. Reopening appends a server-authored
`conflict.reopen` marker. Clients advance their cursor without changing
card content for the marker. Older clients cannot process this event.
Keep the complete server database, including history provenance and copy
relationships, in backups. Local resolution drafts are separate from
collection exports and from the sync ledger.

For compatibility, an authenticated `POST /v1/sync` with the bound `collectionId` can include `conflictReview`
with `status` (`open` or `resolved`) and a zero-based `offset`. A direct link
to an open conflict also sends a `target` containing `entity` and `id`. The
server finds its current position or rejects the stale link. Only the final
download page includes a preview of one conflict. The preview identifies
the record, the two source changes, their authors and the ledger position.
A deletion has a null record. Media references remain ordinary content,
and previews display plain text without fetching arbitrary URLs.

An open review can submit a `decision` containing its preview's `seq`,
`entity`, `id`, `cursor` and a `choice`. Servers advertising `resolve-in-place`
accept `use-earlier` or `use-incoming` to apply a version, and `merge-earlier`
or `merge-incoming` with an `edits` object for manual changes to the selected
base. Plain `earlier` and `incoming` copy that version. The `keep` choice
retains the server result. Devices replay held changes on their next sync. The request must have an empty
upload batch. The server checks the preview position and accepts one
decision per conflict. It appends a row to `conflict_decisions` and any
required content changes to the master ledger in the same transaction. Keep
decisions have no content changes. Other devices receive the updated totals
even when their download cursor is already current. Include the complete
account database in backups so the decisions and ledger stay together.

Each event contains exactly `id`, `deviceId`, `type`, `payload`, and an ISO
`createdAt` timestamp with a UTC offset. The server rejects an event with any
other field, and a payload with a field its event type does not define. The
account's `collectionId` is the device identifier of the events the server
writes itself (hierarchy repairs, generated card deletions and graduation
repairs); a request that uses it as its `deviceId` is rejected, as is a client
event that carries the repair marker `resolvedEventId`.
New event and payload timestamps must use the form
`YYYY-MM-DDTHH:MM:SS[.sss](Z|+HH:MM|-HH:MM)`, with one to three optional
fractional digits and an offset no greater than 14:00 in either direction.
Calendar dates and times must be valid, and both the local date and the UTC
instant must fall in years 0001 through 9999. Compact forms, leap seconds, and
24:00 are not accepted. Native clients produce millisecond precision. External
producers must follow this format. Clients continue to read legacy timestamps
that Qt accepts and whose UTC instant is in range; other older ledger entries may
need recovery before a client can replay them. The response contains `acceptedIds`,
`events: [{"seq": 1, "event": {...}}]`, `cursor`, `hasMore`, and `media`.
Clients apply a received page, acknowledge their outbox, and advance the cursor in
one local transaction. Interrupted requests can safely be retried. The optional
request field `hasMoreLocal` is client bookkeeping for batches limited by size.

| Event | Payload |
| --- | --- |
| `deck.upsert` | `deck` with name, description, identifier, creation time, and optional `parentId` (empty or absent means a top-level deck) |
| `deck.delete` | `id` |
| `card.upsert` | source `card` and exactly its `variants`, used to initialize missing schedules; `freshVariantIds` explicitly identifies newly created or recreated schedules |
| `card.delete` | source `id` |
| `review.add` | initial `review` and its updated `variant` |
| `review.correct` | corrected `review` and recalculated `variant`, with `previousReview` and `previousVariant` snapshots; review identity, timestamp, response duration, and review count are preserved |
| `variant.upsert` | `variant`, including a postponed due date; `reset: true` explicitly resets an ungraduated zero-review schedule, while postponements use `reset: false` |
| `history.apply` | Flat `changes` list of `{entity, id, before, after}` compensations for decks, cards, variants, reviews, and review owners |

Undo and redo enqueue `history.apply` after a strict local expected-state check.
Remote changes follow server event order, with independent review history and
schedule ownership. Compensating card writes can restore deleted cards; deck
metadata writes restore only their folder. A change with `contextOnly: true`
supplies a missing variant or its owner without replacing an existing schedule.
Only target card states contribute media references. Large operations split at
dependency-complete card boundaries, with parent decks before child content and
deck deletions after it. Checkpoints themselves remain local. All clients and
the server must support this event before using synchronized undo. It is part
of the protocol 5 contract. See [undo and redo](undo.md) for the full policy.

Imported historical reviews can use `historyOnly: true` without changing a
schedule. Variant identifiers are UUID version 5 values derived from the source
card identifier and direction or cloze key. Nested payloads are validated before
events enter the master ledger.

Corrections cannot use `historyOnly`. A local correction requires the stored
review and variant to match the session's last saved result. Remote corrections
wait for pending writes and dependencies. Corrections to the same review follow
server event order while keeping its identity, timestamp, and response duration.
The server replays later ratings in the same schedule generation after a
correction. A device can report a local schedule ownership change while
applying a correction. The authoritative schedule follows in the ledger.

Install a client and server version supporting `review.correct` on every synced
device before using corrections; older clients reject the new event type.
For upgraded collections and imported backups without review ownership metadata,
an exact match to the correction's previous schedule establishes ownership.

Reviews may carry the optional, complete set `sessionId`, `sessionDeckName`, and
`sessionStartedAt`. These fields identify the selected deck's review run and are
immutable during a rating correction. All records with the same session ID must
agree on its deck name and start time; clients reject inconsistent records within
the import or sync transaction. Reviews without session metadata remain valid.

Upgrade every synced client to the session-history build (local schema 4) before
using tracked review sessions. Older clients accept review events but discard
session metadata, leaving their copies as estimated groups after an upgrade.
Protocol 5 requires session metadata support on every device. Upgrade the server
too, so it validates session fields and their preservation during corrections.

Media is uploaded to `PUT /v1/media/<sha256>.<png|jpg|jpeg|webp|gif|wav>` with a 20 MiB limit and authenticated, streamed back through `GET` or `HEAD`. The server validates the content hash and writes atomically. Images must fully
decode as their PNG, JPEG, WebP, or GIF filename extension and contain at most
32 million pixels, matching the native client's supported formats and pixel
limit. Only the first displayed animation frame is decoded; arbitrary animation
length cannot multiply validation work. Referenced files are also validated
before event admission and replay, with a bounded 256-entry metadata cache. Narration WAV files must contain nonempty, canonical 16 kHz mono signed 16-bit PCM audio of at most 5 minutes.
Upgrade all clients and the server to the five-minute narration build before
syncing recordings longer than 60 seconds; older builds reject those attachments.
Upload referenced assets before sending a card event. A card and a received page
can reference at most 64 unique media assets and 64 MiB of attached data. The server
splits event pages at those bounds, and the client validates a page before fetching
its assets. Damaged local copies are preserved under a `.damaged-UUID` suffix
when sync downloads a verified replacement.

If an older server already accepted invalid image bytes, appending a correction
cannot remove that earlier poisoned event. Stop syncing all devices and preserve
the complete server state. On a device with the complete collection, export a
portable backup and repair/remove invalid attachments until that backup imports
successfully into a separate local collection. Provision a new account and sync
that separate collection to its fresh server history. Import/join from separate
collections on the other devices only after validating the recovered data. Keep
the old account disabled and archived until every device is recovered. Do not
edit event hashes, delete individual ledger rows, or rewind existing client cursors.
A readable trusted backup plus a fresh collection/account is the administrative
recovery route; the server does not silently discard poisoned history.

Cards can contain a `narrations` object mapping a review variant and side, such
as `forward/front`, `reverse/back`, or `c1/front`, to a SHA-256 WAV filename.
Markdown `media:` references remain image-only. A media reference ends at ASCII
whitespace (space, tab, newline, vertical tab, form feed, or carriage return),
`)`, `]`, `>`, a quote, or a backtick. Non-ASCII whitespace is part of the
reference and therefore makes the filename invalid. Both saved states of a card
in a history event must contain valid references; a historical before state does
not require its old attachments to be uploaded. A narration change emits an
ordinary `card.upsert` without changing the review schedule. An incoming legacy
card event without `narrations` preserves compatible saved recordings; an explicit
empty object clears them. Upgrade the server and clients before using audio
narration, since older versions cannot transfer or play WAV attachments.

Cards can also contain `narrationFingerprints`, keyed by the same variant and
side. Each SHA-256 digest binds a recording asset to its effective question or
answer text. Recording and confirmation mutations preserve these baselines in
the same transaction as their outgoing card event. An incoming legacy event
without this field preserves a stored baseline only for the same attached
audio asset; it never marks changed text as confirmed. An explicit empty
object clears the baselines, leaving attached recordings unverified.

New collection backups use version 8 for [local only marks](local-only.md),
short-interval schedules, and deck checkpoints, including historical image and narration assets. Narration text
baselines remain included. The application still imports versions 2 through 7. Provider credentials
remain excluded from every backup version.

Checkpoint history is local to a collection and travels in portable backups;
it is not uploaded as sync history. Restoring a checkpoint emits deck/card
content mutations in the same transaction as the restoration and its recovery
checkpoint. An explicit `restore: true` flag on an upsert authorizes bringing
back a deleted deck or card. Ordinary upserts retain deletion protection. All
clients should be upgraded before syncing checkpoint restores; older clients
ignore the flag and keep deleted records deleted. Checkpoint restoration does
not rewind review history or retained variant schedules. Newly created variant
identifiers are explicit in `freshVariantIds` on both ordinary edits and
restores. A recreated direction or cloze key starts a new schedule generation;
its server sequence blocks older deferred reviews while retaining their history. Restore dependency events recreate missing ancestor folders without
overwriting live ancestor metadata. See [deck checkpoints](checkpoints.md).

## Conflict behavior and scope

Content and review schedules have separate ownership. A PC card edit or move
does not replace any existing forward, reverse, or cloze schedule, including a
schedule advanced by offline phone reviews. New variant keys get initial
schedules; removing a key removes its active schedule and retains past history.
Explicit resets and postponements emit `variant.upsert` schedule mutations.
A postponement with `reset: false` changes only the due date within the same
learning phase. If a competing change moved the direction into a different
phase, the current master-ledger schedule wins in full. When the submitted
snapshot would overwrite progress, the server appends an authoritative
schedule repair and a conflict notice in the same transaction. This applies
to new uploads. Historical changes are preserved as recorded.

### Reviews made on multiple devices

Each card direction or numbered cloze has one timeline across devices.
The server sorts ratings by [clock-adjusted review time](#sync-time-clock-check)
at millisecond precision and then by review ID for ties. The adjusted time
anchors the due date. One rating correction replaces the original grade
at its original position. It does not count as another review.

The server saves the schedule at the start of the timeline and the result
after each rating. Late arrivals and corrections replay the affected suffix
with the [shared scheduler](scheduling.md). The original change objects stay
in the master ledger. If the submitted schedule differs, a server-authored
`variant.upsert` publishes the result for all clients, including fresh replay.
Ordinary rating reconciliation does not create a content conflict. Explicit
resets, removed directions and schedule replacements from undo or restore
start a new timeline. Imported history-only reviews never advance it.

New reviews carry `readingBudgetSeconds`. Clients send `reviewTimeline: true`
on sync so pending ratings saved before this field existed use the scheduler's
12-second default. Existing server schedules serve as the initial baseline.
Older clients without timeline support may use legacy graduation guards.
Upgrade all devices before the first sync.

#### Sync-time clock check

Desktop and Android use the first authenticated `GET /v1/info` of each sync.
The server returns UTC Unix milliseconds in `serverTimeMs`. The client estimates
server time minus device time at the midpoint of the request using a monotonic
round-trip timer. It sends the same signed `reviewClockOffsetMs` on every
upload batch during that sync. No extra network request is needed.

The estimate is ignored if the round trip exceeds five seconds, the device
clock jumps by more than 250 ms during the request, or the estimated difference
exceeds one day. Differences within one second or half the round-trip time,
whichever is greater, are treated as noise. Missing samples and older servers
use zero adjustment. The server rejects non-integer offsets and offsets
outside the one-day bound.

The first accepted rating fixes its offset. Retries and corrections keep that
estimate, even after a restart. The master ledger and displayed review history
retain the original timestamp. Adjustments only affect scheduling and rating
order. They never set a device clock or decide content conflicts.

**Planned improvement.** A single sample assumes the device had the same
clock error throughout its offline period. It cannot reconstruct clock changes
while offline, compensate for asymmetric network delays, or correct an
inaccurate server clock. Future work should compare multiple samples over
time, detect clock changes and estimate uncertainty for older offline ratings.

#### Reset compatibility

Reset intent is never inferred solely from a zero review count: postponing a
never-reviewed direction has that count too. Historical protocol-3 ledger entries
without reset or graduation fields retain their original full-schedule reset
meaning during projection rebuild. An ambiguous legacy write newly arriving
after upgrade cannot reverse graduation; it produces a retained conflict notice.
If that pending operation was an intended reset, repeat the reset from an
upgraded client. The original event remains immutable in the master ledger.

Canceling sync stops network work immediately until a received page has been
submitted for local application. Once application begins, that page must finish
saving before sync stops; its changes and collection binding are retained, and
no further page is requested. Endpoint and credential changes are unavailable
until the local application finishes. Sync again to continue any remaining work.

The server orders concurrent edits by arrival and stores whole records.
For open conflicts the client retains a saved local record or deletion
and defers competing writes until resolution. This includes a deck deletion
whose recorded scope contains a conflicting card and an undo that touches
a conflicting record. A fresh device without a saved version follows server
order.

Conflicted cards leave the review queue and Review Pit Stop until resolution
arrives. A deck-only conflict does not exclude its cards.

The server retains both change objects,
checks for conflicts against the original ledger position and returns the
conflict details with the affected page. The client reports a completed sync with content conflicts
and up to ten affected record IDs so the user can inspect the result. The total
count covers content incidents, including multiple edits to one record. Automatic
schedule repairs appear separately in `conflictSummary.scheduleRepairs`. The
content count stays complete when the metadata list is truncated to 1,000
records per page. Notice counts and up to ten record IDs are committed with the
download cursor and retained in local collection metadata across canceled or
failed later pages, app restarts, and clean subsequent syncs. Settings loads
retained notices at startup, even offline. They remain visible until marked
read. Acknowledgment compares the displayed notice revision
inside the database transaction, so a new notice cannot be erased by an older
acknowledgment. Marking notices read changes only local metadata and emits no
sync event. A matching predecessor ID and device ID distinguish consecutive
local edits across batches. A device ID alone cannot suppress a conflict.
Before the first upload with this client, BetterFlash checks pending edits
in outbox order. It restores missing links between consecutive changes to
the same record when their device and starting cursor agree. A parent deck
reference does not replace the live deck version. Ambiguous histories can
still produce a conservative notice. This check leaves accepted events and
existing decisions alone. After decisions on another device, sync manually
to refresh the open count. Saved local notices can then be marked read.
Content edits and reviews of the same card are independent. For direct
card and deck writes and subtree deletions, `content_conflicts` identifies
the competing master-ledger sequences. The review interface reads only the
affected record from each change. Compensating undo operations also retain
their own client checks against the expected saved values.

The server projects deck parent relationships in arrival order. If two offline
moves would create a cycle, it retains the earlier accepted relationship and
appends a corrective `deck.upsert` that restores the losing deck's previous
parent while preserving its other metadata. The original event remains intact.
An ordinary move or history compensation into an already deleted parent is
repaired to the previous valid location, or the root if that location is unavailable. A repair can carry `restore: true` and
`restoreContainerOnly: true` to restore the affected folder without restoring a
whole subtree. Each deletion response wrapper carries authoritative
`deletionScopes`, keyed by deleted root ID, with `decks` mapping deck IDs to
parents and `cards` mapping card IDs to their decks. The server captures this
scope at the deletion's sequence and persists it in the event transaction;
client submissions cannot supply it. The server checks each affected card
and deck for changes after the deletion's original ledger position, including
new or moved descendants the deleting device never saw. Deletion still wins.
The notice identifies the affected records and the master ledger retains
the competing versions for recovery. Clients store scopes with pending events
and apply them to local echoes as well as remote replay. Moving a deleted
member out afterward cannot evade its tombstone, and downloading the same ledger
in one page or many pages produces the same membership. Canonical event bytes
and identifiers remain immutable. Projection migration rebuilds scope records
from the master ledger without rewriting events.
Clients apply this correction even on the device that authored the losing move
and report `SYNC_HIERARCHY_RESOLVED`. The repair and its source event are committed
in the same server transaction; retries cannot duplicate repairs. A cyclic move
received before its repair is held durably while the download cursor advances,
so a page boundary cannot strand an offline device. Prototype ledgers receive
needed final-state hierarchy repairs when the projection is first initialized.

Child decks received before their parent are retained and retried when the parent
arrives. Direct local edits still reject hierarchy cycles. Deleting a
deck removes descendant cards, retains their review history, and emits explicit
delete events for every descendant card and deck. Remote clients may observe the
subtree disappearing across multiple pages until all events are applied.
Deletion tombstones prevent stale clients from resurrecting removed notes.
An ordinary card write that first places a live or new card into a deleted
deck is normalized into an immediate server-authored `card.delete` in the
same transaction. The original write is
preserved and the deletion precedes subsequent client events, so its tombstone
is identical for author echoes and any download page size. Retrying the source
write cannot duplicate this deletion. Projection migration adds missing
barriers only for rejected cards that remain deleted after the complete legacy
ledger. A later explicit restore is preserved.
Each generated deletion also records a content conflict with the affected card
ID at the deletion's sequence. It appears in that download page's conflict
notice, including on the authoring device, and remains in the client's retained
notices until acknowledged. The submitted card content and deletion remain in
the master ledger for recovery. Startup backfills missing conflict records for
existing generated deletions without rewriting events or duplicating notices
on replay or retries. A client whose cursor already passed such a deletion
does not receive a retroactive notice; inspect the retained master ledger when
recovering a collection synced with an earlier server build.
Unsynced local mutations stay protected until their echoes establish server
order. Dependency events that arrive before their notes are retained and retried.
A terminal page with unresolved dependencies reports `SYNC_DEPENDENCY` instead
of reporting a completed sync. The cursor and pending events remain durable;
update every client and the server, then retry. Preserve the database for
inspection if the dependency remains unavailable.

Deletion scope metadata participates in server page byte budgets. Normal pages
remain approximately 6 MiB; one large deletion may occupy its own larger page.
Clients accept at most 32 MiB per response. Scope metadata is limited to 24 MiB,
100,000 decks per scope, 200,000 total deck memberships, and 100,000 total card
memberships. Oversized scopes fail before the server commits the mutation with
`DELETION_SCOPE_LIMIT`; delete smaller subtrees and sync each before continuing.

Explicit undo/redo schedule changes, resets, postponements, and direction
creation establish schedule sequence barriers. A review ordered before such a
barrier can enter history but cannot replace that schedule. Content-only edits
retain existing schedules, including independent offline reviews.

Log compaction and replaying concurrent reviews into a combined schedule remain
future work. HTTPS terminates at the deployment proxy. The desktop stores its token
through Secret Service when available. Tokens and provider keys are excluded
from collection backups and sync events.

## Numbered cloze format

Protocol 5 requires `[cloze1:answer]` markers. Upgrade the server and every synced
client together. Clients check the protocol and `numbered-cloze-markers`
capability before transferring events or media; unsupported servers produce an
actionable upgrade error. Portable exports use version 8. Older backup containers
can still be imported when their card contents use supported syntax. Older cloze
markers are not supported. See [cloze markers](cloze-markers.md) for syntax and
escaping.
