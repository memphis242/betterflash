# Sync handoff for Stage 3A

**Resume at 3A.3, sync controls and lifecycle.** Stage 2 is implemented on
`main`. Stage 3 is a design discussion so far. The user wants an interactive
process with decisions and small iterations reviewed together. Start with
the four open questions below. Keep the agreed decisions intact and wait
for feedback before implementing the next slice.

## Open questions for the next conversation

The suggestions in this table are proposals awaiting the user's answer.

| Decision | Last proposal |
| --- | --- |
| Manual conflict discovery | Also show the persistent global yellow banner after a manual sync finds conflicts. The banner is already agreed for automatic discovery. |
| Resolution on another device | While automatic sync is paused for conflicts, periodically check account status without uploading or applying changes. If another device resolves everything, offer **Sync now** and retain local content until manual sync. Clarify whether always-manual mode permits any polling. |
| Success feedback | Return the green check and halo to idle after three seconds. Keep errors and conflicts visible until addressed. |
| Automatic failures | Retry transient connectivity failures quietly with backoff. Pause on authentication failures and show a global red banner for failures requiring intervention. Decide when a prolonged outage warrants a reminder. |

For the status check, distinguish an account with no open conflicts from a
device that has actually downloaded the resolutions. A status check must
not move the download cursor. The existing conflict browser performs a sync,
so it cannot serve as a read-only status check unchanged.

## Agreed Stage 3 behavior

### 3A.1 - Preserve each device's version

- Until resolution, each device continues to display its own saved version.
  Unrelated changes can synchronize. A device that hasn't reconnected cannot
  know about a conflict discovered elsewhere.
- Viewing, editing, moving and deleting a conflicted card remain allowed.
  Each action appends a change object and updates that device's proposal
  within the same conflict. Deletion is a proposal that can be accepted or
  rejected. Preserve the entire history.
- Exclude conflicted cards from grading, regular review queues and Review Pit
  Stop. If a conflict arrives while a card is on screen, prevent grading and
  allow advancing. A deck name or description conflict alone leaves otherwise
  unaffected cards eligible.
- Retain prior reviews. At resolution, let the user decide whether ratings
  associated with the competing content should contribute to the resulting
  schedule. Editorial edits may preserve the meaning of a rating. Substantive
  changes may invalidate it. Work out version attribution and choice
  granularity in 3C.
- A confirmed resolution becomes the shared result on the original record
  ID, except when the user explicitly keeps both. Syncing a known proposal
  again must not reopen the same conflict. Automatic content merging is
  deferred.

### 3A.2 - Presenting sync results

Use reusable components and consistent icons, colors, summaries and actions
throughout desktop and Android. In Settings > Sync, show the same result as
the manual sync control. Manual sync reports inline. The user opens the
conflict modal explicitly.

| Manual sync state | Presentation |
| --- | --- |
| Working | Circular loading animation beside the button |
| Success without conflicts | Green check replacing the loader and green halo around the button |
| Failure | Red exclamation and halo, brief red summary beside the button, expandable details underneath collapsed by default |
| Conflicts | Amber indicator and halo, summary such as “5 cards across 3 decks in conflict”, and **View conflicts** |

Use a non-dismissible yellow banner at the top of the window when automatic
sync discovers conflicts. Clicking it opens the same modal. Keep indicators
in main navigation with a count, on affected cards and decks with direct
access to the relevant conflict, in Settings > Sync, and where conflicts
exclude cards from a review queue. Cover deck-only and mixed conflicts.
The precise amber icon and mixed-count wording are still open.

### 3A.3 - Agreed sync policy

Start with manual sync. A successful conflict-free manual sync enables
automatic sync unless the user has chosen always-manual mode. Detecting a
content conflict pauses automatic sync. Keep it paused through partial
resolution and after the last decision until another successful manual sync.
Users can continue working offline and sync manually while paused. Preserve
the preference separately from a temporary pause across restarts.

## Later collaborative stages

- **3B - Conflict browser.** Open a large modal on the View tab with a
  full-width list. Selecting or focusing a conflict narrows the list into
  the left pane and gives the larger right pane to its diff. A per-conflict
  **Resolve** action opens a Resolution tab. Preserve context when switching
  tabs. Discuss a narrow-screen Android layout with the user.
- **3C - Resolution.** Identify versions by device, with **This device**
  where applicable. The same person edits on multiple devices. Offer either
  device version, manual combination, or **Keep both**. Address prior ratings
  and how to display deletions, revised proposals and third-device cases.
- **3D - Recovery.** Distinguish resetting the current draft, restarting an
  uncommitted resolution session and undoing an accepted resolution. Preserve
  decisions in the append-only change ledger. Discuss compensating changes,
  intervening edits and how long undo remains available.
- **3E - Refinement.** Review desktop and Android behavior with the user in
  small iterations. Load the GUI principles skill before GUI work.

## Implementation baseline and gaps

Read [Sync](sync.md) and [Scheduling](scheduling.md) for shipped behavior.
The intended Stage 3 behavior above differs from what the app does today.

- Stage 0 (`f3e8ac6`) established the **append-only change ledger**, **change
  objects** and server **master ledger**. Protocol 5 still calls changes
  `events`. Stage 1 (`fd59893`) persisted offline origins and retained notices.
- Stage 2 (`d981b1d`, `42f04e9`, `f5465e5`) added authenticated conflict
  previews, decisions, shared in-place resolutions, manual text merging and
  explicit copies. Today server arrival order determines the live whole
  record before a decision. Previews expose two historical changes. Devices
  do not yet retain separate live proposals. Marking a notice read is local.
- Review scheduling replays ratings across devices per direction or numbered
  cloze. The server uses `server/scheduler.py` and native builds generate C++
  from it. The sync-time clock check (`2be0a8b`) fixes an offset on first
  admission and preserves original timestamps. Multi-sample drift estimation
  is [planned](sync.md#sync-time-clock-check).
- Inspect `server/main.py` for conflict detection, summaries, version reads and
  decisions, and `server/graduation.py` for rating replay. The existing counts
  and limited notices do not supply a complete active conflict list grouped
  by card and deck. Plan how to identify active conflicts locally, update
  proposals, and link ratings to reviewed content before building the UI.
- Inspect `src/core/databaseworker.cpp` for transactions, pending changes,
  replay and review eligibility, `src/core/syncprotocol.cpp` for validation
  and `src/integrations/SyncController.cpp` for foreground sync, retries and
  account checks. The current automatic sync setting is opt-in.
  `qml/SettingsPage.qml` and `qml/SyncConflictDialog.qml` contain the existing
  controls and single-conflict viewer.
- Test both upload orders, restart, retries, paged replay, a fresh third device,
  repeated edits and deletions, active-session grading, and remote resolution
  while paused. Existing coverage lives in `tests/integration_test.cpp`,
  `server/tests/test_conflicts.py` and `server/tests/test_graduation.py`.
  Automated tests are unpaused. The last clock-check run passed 190 server
  tests and 16 focused native checks. Physical Android verification is pending.

## Data and environment

The user last reported no deployed sync server. Their real data was on a
separate PC and phone, not this laptop. Confirm the current situation before
any live operation. Use disposable loopback accounts and isolated sample
collections for development. Follow the [independent first-sync procedure](sync.md#first-sync-with-independent-collections)
before connecting populated devices. Preserve separate backups. Equal names
with different IDs remain separate and sync uploads pending change objects.
The earlier demo used temporary files under `/tmp` and may no longer exist.
