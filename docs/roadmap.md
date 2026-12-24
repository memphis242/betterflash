# Roadmap

## Agreed sequence

Recorded 2026-10-17:

1. Address the deferred desktop work below and refine the application.
2. Spend a week using the desktop application and make any needed refinements.
3. When requested, add thorough behavioral tests to preserve the accepted
   baseline and conduct focused bug hunts. Testing remains paused until then.
4. Complete Android, then Windows, then iOS support.

The desktop list is an inventory, not an instruction to implement every item
at once. Feature details and priorities remain to be agreed as work resumes.

## Completed desktop follow-ups

- **Review Pit Stop:** a dismissible startup popup opens directly on one
  randomly selected due variant, preferring short historical review times. It
  shares the normal review controls, keeps the result visible with a colored rim,
  and can be disabled in Settings > Review. See [Review Pit Stop](scheduling.md#review-pit-stop).

- **Collection recovery:** unreadable cards remain visible with a repair action;
  healthy cards remain available for review. Derived-view failures produce
  warnings, repairs preserve recovery copies, and unsafe portable exports stop
  with a record-specific error. See [collection recovery](collection-recovery.md).
- **Cloze markers and preview:** numbered `[clozeN:answer]` markers with optional
  hints and escaped content. Previews distinguish hidden spans with tint and
  italic text; formulas and code retain their layout. Older marker forms are
  unsupported. See [cloze markers](cloze-markers.md).
- **Library scope:** choose the selected deck only, the deck and its subdecks,
  or the entire collection. The scope also limits search candidates.
- **Library card creation:** saved-card previews offer **Add another card** in
  the same deck. Generated drafts use the same preview after acceptance.
- **Light-mode accent:** pastel teal action backgrounds with contrasting teal
  text and outlines; dark mode retains its apricot accent.
- **Library creation buttons:** root decks, subdecks and cards have distinct
  creation icons and consistent primary action backgrounds.
- **Deck pickers:** new-card destinations and deck parent choices use `::`
  hierarchy paths. Card destinations retain their record ID when choices reorder.
- **Preview editing:** saved-card previews offer **Edit card**, returning to the
  editor with the saved content and deck. Saving updates the same card and returns
  to its preview; canceling leaves the saved card intact.
- **Selectable card preview:** highlight and copy rendered front and back text
  in saved-card previews, including cloze answers.
- **Review deck key:** the deck diagram includes a visible key for its encircled
  R badge: review items are due in the deck or its subdecks, including new cards.
  Each badge also provides the due-item count in a tooltip.
- **Review deck names:** circle labels show at most 20 characters followed by
  an ellipsis for longer names; hovering shows the full name.
- **Card detail layout:** a larger modal uses Front and Back tabs, with separate
  scrolling for each side. Review statistics stay visible above a collapsible,
  initially expanded recall trace with room for its full graph and readout.
  See [card details](card-timeline-studies.md).
- **Logo:** the walnut is a flat two-tone drawing of the kernel and its folds.
  It is redrawn by script from the outlines of the earlier illustration, which
  looked too AI-generated. See [the restyle study](design/walnut-restyle/README.md).

## Deferred desktop work

- **Delayed startup feedback:** when startup takes more than one second, show
  a "Starting up..." dialog so the user knows the launch is in progress.
  Fast normal launches should not show it. Address repeated launch attempts
  spawning duplicate processes while startup is still underway.
- **Card line spacing:** support line-spacing formatting in cards, or at least
  increase the default spacing between lines and newlines for readability.
- **Checkpoint follow-ups:** checkpoint creation and content restoration are
  implemented, including child decks, deterministic changes, optional model
  annotations, recovery checkpoints, and portable backups. Checkpoint history
  is local to the collection; synchronizing that history remains deferred.
  Restored content uses sync events. A browser for checkpoints of entirely
  deleted root decks and larger portable-backup formats are also follow-ups.
  See [deck checkpoints](checkpoints.md).
- **Undo and returning to context:** a five-action linear undo/redo history now
  covers saved library changes, review actions, checkpoints, narration, and
  ordinary settings. Refine individual actions during manual use, then add
  behavioral coverage when testing resumes. History currently lasts for the
  application session; checkpoints provide persistent content recovery. See
  [undo and redo](undo.md). Continue refining selection, scroll, zoom, filters,
  and pane context across navigation.
- **Weak-area study guidance:** initial deterministic direction/card ranking,
  Library and Review tiers, weakest-first due reviews and explicit optional
  model guidance are implemented. Refine weights and thresholds during use;
  deck topic grouping and completed-run rankings remain follow-ups. See
  [study guidance](study-guidance.md) and [study support ideas](study-support-ideas.md).
- **Generate similar card:** one-card generation supports cloze notes and
  optional user instructions. Drafts open in the regular card editor for changes
  and preview before saving. Refine edited drafts repeatedly with optional
  instructions, then accept the current draft into the deck. Saved cards open
  a preview and are selected and revealed in the Library.
  Easier/similar/harder controls and an optional independent answer check are
  available for generated drafts. Review model quality and the two-request
  answer check during use, then add behavioral coverage when testing resumes.
  Quantity controls remain a follow-up. See [study support notes](study-support-ideas.md).
- **Learning statistics:** refine the provisional library/deck learning score,
  coverage, and consistency measures; account for unreviewed material rather
  than scoring only the cards already reviewed. See
  [the provisional learning overview](learning-overview.md).
- **Typography:** compare proportional and monospace text across the interface.
  Inline code already has a distinct background. See
  [GUI follow-ups](gui-follow-ups.md).
- **Voice and model refinement:** finish the hands-free behavior, model/hardware
  refinements, and usage-help ideas described below. Summaries, atomicization,
  transcript correction, and custom narration already exist; refine their real
  use rather than treating them as unimplemented features.

## Android completion

As of 2026-10-19, the desktop baseline is **v0.1.0-beta**. The user accepted
the initial study-guidance and Generate similar card features and paused the
desktop TODO sweep to plan Android. Android implementation is not yet
authorized by that planning request. Start with the
[Android handoff plan](android-plan.md), targeting a Samsung Galaxy S26 Ultra
running One UI 9.0 / Android 17. Automated testing remains paused.

- Build with a real Qt Android kit, SDK, NDK, JDK, and arm64 OpenSSL package.
- Verify startup, layout, image import, microphone permission handling, speech
  lifecycle behavior, memory use, model cancellation, and synchronization on a
  physical device.
- Package compatible Android-native speech and language assets before claiming
  offline voice or local language inference is complete.

## Windows support - low priority

Windows work follows the Android build. The intended first toolchain is Qt's
MinGW-w64 kit with CMake; Visual Studio is not required for that route. The
port still needs a Windows Qt build, Windows packaging, ONNX Runtime Windows
assets, native credential storage, portable media backup code, and replacements
for Linux-only integrations such as Secret Service, `/proc` memory detection,
and the current local speech packages. The Windows build should be treated as a
separate compatibility milestone after Android device verification.

## iOS support

iOS follows Windows. It is a future port, with no completed build or device
verification. Plan the Apple development toolchain, signing and packaging,
credential storage, model/runtime compatibility, microphone permissions, and
audio lifecycle behavior when that milestone begins.

## Later local-model work

- Add more hardware profiles and memory telemetry after testing on target
  devices.
- Evaluate additional speech runtimes and Android-compatible packages.
- Revisit GPU backends and model quantization after measuring startup, memory,
  and review latency.

## Updatable local model runtimes

Recorded 2026-12-23. Agreed direction, not started. Implementation waits until
work resumes on the desktop PC, which has the memory and CPU to test local
models. The laptop uses remote language and speech models, with only the
embedding model running locally.

**Goal:** let a user run newly released models without waiting for a BetterFlash
release. New model architectures often need a newer llama.cpp, and the
application links one pinned revision statically. For example, the revision
pinned on the recorded date lacks the tokenizer support Qwen4-35B-A3B needs.

**Approach:** run llama.cpp as a child process owned by the application, not as
a replaceable in-process library. The public `llama.h` structures change between
revisions, and chat templates and sampling use llama.cpp's internal C++ `common`
library, so replacing a shared library under a compiled application is unsafe.
The user has no server, port, or key to configure.

First stage, on Linux:

- Bundle a tested `llama-server`, start it on demand over a private Unix socket,
  and stop it after use so model memory is released. Replace the in-process code
  behind `LocalLanguageModel::generate()`, preserving cancellation, resource
  limits, and clear error reporting.
- Add an explicit **Update runtime** action that downloads an official upstream
  build and verifies its published SHA-256. Install versions side by side,
  activate one only after the known-input test passes, and keep the previous
  and bundled versions available for rollback.
- Add custom models from a Hugging Face GGUF or a local file, beyond the
  built-in Gemma and LFM profiles. Report an unsupported architecture clearly
  and suggest a runtime update.

Later stages and constraints:

- Extend the same runtime management to Whisper, which already runs in a
  bundled helper process.
- Evaluate ONNX Runtime updates separately. Its C API is versioned, but new
  speech or embedding models may also need model-specific processing code.
- Keep the bundled runtime on Android, which restricts running downloaded
  executables. Its llama.cpp compatibility patch remains necessary while the
  pinned source needs it.

Settle before implementation: the trust policy for downloaded builds, since a
checksum from the same release page does not independently authenticate them;
which upstream versions to offer; and how CPU and Vulkan builds are selected.

See [local model support](local-models.md) for current behavior.

## Future hands-free voice review

- Refine the existing always-on review mode and wake-word handling into a
  complete hands-free experience, with clear controls for false activations,
  background noise, microphone device changes, and lifecycle state.
- Define how hands-free voice review behaves across application navigation and
  other screens before enabling it outside review.

## In-app usage and configuration help

- Explore an optional language-model help feature using the selected local or
  remote model. Help should explain the application's current controls and
  settings in plain language, including starting a particular deck's review,
  resetting a deck's review state, and configuring model connections.
- Ground answers in versioned application documentation and the current screen
  so instructions match the installed application. Keep credentials out of
  help prompts. Guidance and any future user-requested actions need separate
  interaction design; this feature is a to-do, not an implemented help panel.

## Baseline verification when testing resumes

- After the week of use and any refinements, add behavioral coverage and conduct
  bug hunts across the accepted desktop baseline, including persistence,
  scheduling, search, synchronization, model integration, and voice lifecycle.
  Prefer behavior over incidental text or layout assertions.
- Cover edits during recording and saving, confirmation rejection after text
  or audio changes, and confirmation followed by another edit.
- Cover legacy sync fields versus explicit clears, schema 5 to 6 migration,
  and version 5 backup round trips with per-side baselines and checkpoints.
- Cover five-minute narration capture, playback and transfer, and request-scoped
  editor saves returning to the correct card only after persistence succeeds.

## Separate server work

VPS deployment details remain deferred. HTTPS hosting, separate accounts, log
compaction, client capability negotiation, and replaying concurrent reviews into
a combined schedule are distinct infrastructure decisions. See
[the sync protocol](sync.md).
