# Android implementation plan and session handoff

Status: implementation in progress, authorized **2026-11-10**. Initial research recorded **2026-10-19**.

- [Android environment setup](android-setup.md): prepare a machine and phone.
- [Development machines](development-machines.md): what each machine has installed.
- [Android development](android.md): build commands, phone layout behavior and
  remaining device-validation work.

## Start here

- The accepted desktop baseline is **v0.1.0-beta**, targeting Fedora Linux.
- The first Android device is the user's **Samsung Galaxy S26 Ultra**, running
  **One UI 9.0 / Android 17**. Confirm its actual build, API, ABI and page size
  through ADB once connected; do not infer RAM or available memory from its name.
- The user authorized Android implementation on 2026-11-10.
- Pair automated checks with package inspection and manual device validation.
- The user authorized consolidating completed branches into `main` and removing
  redundant branches/worktrees. Start future work from the primary checkout,
  inspect Git state, and read `AGENTS.md`.
  Do not rely on former feature-worktree paths or old launch commands.
- Follow the current `AGENTS.md` authorization to work on primary `main`.
  Keep the Android build directory separate from the desktop CMake cache.
- Recheck online toolchain requirements at implementation time. The versions
  the build script accepts are in [the setup guide](android-setup.md).

## Product and architecture decisions

Retain C++23, Qt Quick and QML. Share the scheduling, SQLite data model,
Markdown/LaTeX renderer, bundled syntax highlighting, search, sync, checkpoints,
undo, study guidance and LLM services. Add a small Android-specific integration
layer for credentials, file access, permissions, audio and lifecycle handling.
No Electron, embedded browser, Python model sidecar or wholesale UI rewrite.

Adapt QML to phone use rather than shrinking the desktop layout. Retain the
warm dark theme, separate light palette, walnut identity and consistent rating
colors. Apply the `gui-principles` skill and project interaction preferences.

The first target is one arm64 phone. Emulator coverage, other Android hardware,
Windows and iOS follow useful physical-device milestones. Windows remains after
Android, with iOS after Windows. VPS deployment details remain deferred.

## Toolchain direction

The required versions and installation steps are in
[Android environment setup](android-setup.md).

Keep compile SDK, target SDK and minimum supported runtime distinct. The app
uses minimum API 28 and target API 36. An API 36-targeted application can be
attempted on an Android 17 device; that does not establish compatibility with
all API 37-targeted behavior. Move to target API 37 after reviewing those changes.
There is no current requirement to drop older runtime compatibility merely
because the first device uses Android 17.

Qt's 6.12 support table, as read on 2026-12-26, covers Android 9 to 17 (API 28
to 37). Running BetterFlash on Android 17 is still an early compatibility
milestone until the phone confirms it.

The agent can handle project configuration and OpenSSL integration once a
machine is set up. Do not ask the user to manually resolve source-level porting
work.

## Existing implementation and concrete gaps

Read [Android development](android.md) for the draft and the following source boundaries:

| Area | Existing work | Gap / first investigation |
| --- | --- | --- |
| Packaging | Qt 6.12 arm64 debug APK builds; all 103 libraries pass 16 KiB ELF/native dependency inspection and ZIP alignment | Physical Android 17 launch pending; API 36 target retained |
| Shared core | C++23/libc++ core cross-compiles, including `std::expected`, SQLite worker, transactions and outbox | Verify storage and offline review on the phone |
| Rendering | `src/render/`, native TeX and bundled syntax data | Host `katehighlightingindexer` required; external language servers disabled on Android |
| Credentials | `src/integrations/SecretStore.cpp` | Desktop Secret Service relies on `secret-tool`; Android sync and provider keys use Keystore encryption |
| Images | `src/integrations/MediaStore.cpp` | Reads bounded document-provider streams for selected images |
| Models | `src/models/`, llama.cpp; Android ONNX AAR path | Native build, memory and model quality unverified; pinned Android ONNX version needs compatibility review |
| Speech | `src/voice/`, runtime microphone permission | Managed speech assets/Whisper executable are desktop-specific; native Android inference needed |
| Lifecycle | `src/main.cpp` disables voice outside foreground | Process recreation, draft/session recovery, background voice incomplete |
| Sync | Shared controller, protocol and media transfer | Actual two-device behavior and Android TLS still unverified |

Do not weaken secure media validation to make file pickers work. Read authorized
`content:` streams and import into the existing content-addressed store.

## Phased implementation

### Phase 1: Installable native shell

Deliver an arm64 debug APK that launches on the S26 Ultra.

Build/packaging portion completed 2026-11-10. Physical-device launch remains
pending; the build alone does not meet this phase's exit condition.

- Update build/preflight configuration for the selected Qt kit, without
  reconfiguring unrelated desktop build trees.
- Verify C++23/libc++ and native dependency compatibility. Do not assume a
  `std::expected` failure in advance; inventory actual compiler errors.
- Compile and package Qt plugins, SQLite, fonts, Markdown, LaTeX and syntax data.
- Verify HTTPS loads the packaged OpenSSL libraries and handles certificate errors.
- Inspect every native shared library for 16 KB page-size compatibility, including
  ONNX, OpenSSL, Qt and model libraries. NDK r27 requires explicit alignment care.
- Establish repeatable build/install/launch/log capture commands.
- Pin dependency versions and checksums; do not silently fetch unpinned upgrades.

Exit condition: app launches and opens an isolated sample collection on the
actual phone. Desktop compilation is not evidence of this milestone.

### Phase 2: Phone review and library layouts

Deliver useful offline deck browsing, editing and review.

- Compact navigation drawer on narrow displays; preserve desktop layouts at
  wider sizes and support physical-keyboard bindings.
- One primary pane at a time for decks, cards and details. Explicit action menus
  replace reliance on right-click; touch alternatives are required.
- Comfortable rating/microphone targets and an optionally collapsed queue.
- Full-screen detail/editor treatments where desktop dialogs become cramped.
- Handle Android Back, display cutouts/insets, keyboard visibility, rotation,
  larger fonts and touch scrolling. Keep drafts and context during navigation.

Exit condition: import sample data, complete an offline review, edit/save a card,
and navigate without clipped or unreachable controls.

### Phase 3: Android storage, credentials and lifecycle

- Encrypt persisted API-key strings with a key protected by Android Keystore.
  Never place API keys in collection SQLite, sync, logs or backups.
- Add authorized document-provider reads for images, recordings and backup
  import/export as applicable. Copy imports into app-private managed storage.
- Handle denial/revocation of microphone and document access with actionable UI.
- Preserve saved changes, drafts and necessary review context across activity
  recreation and process death. Do not depend on destructor execution to save.
- Distinguish session-only undo from durable recovery. Persisting the five-action
  undo history across process death is a separate extension, not current behavior.

Exit condition: attach an image, record/play narration, restart the app, and
recover intended saved state and credentials without leaking secrets.

### Phase 4: Desktop/phone synchronization

- Use the shared event protocol/outbox, never direct concurrent SQLite-file sync.
- Verify deck/card edits and moves, grades, independent reverse/cloze schedules,
  managed images and narration in both directions.
- Handle intermittent connectivity, interrupted media transfer and conflicting
  edits without silently overwriting newer content.
- Surface pending operations and sync failures. Preserve local offline use.
- Keep checkpoint-history synchronization explicitly deferred unless separately
  requested; current checkpoint history is local, restored content queues sync.
- Coordinate server/client protocol versions. Deployment specifics remain deferred.

Exit condition: work offline on the phone, reconnect, and observe consistent
content/history on desktop without duplicate review mutations.

### Phase 5: Model features and resource policy

| Feature | Initial direction |
| --- | --- |
| Embeddings | Existing compact BGE profile using native ONNX Runtime |
| LLM | Existing compact LFM 2.5 350M llama.cpp profile; measure usefulness |
| STT | Android-native Whisper integration; compare candidates on actual recordings |
| TTS | Evaluate installed Android TTS voices, including offline availability |
| Custom narration | Preserve precedence over generated speech |
| Remote providers | Retain explicit BYOK options for all supported categories |
| LLM actions | Reuse summaries, atomicization, study help, correction and Generate similar card |

Local remains the intended sensible default; remote options also provide a useful
reference while local quality is evaluated. Do not automatically send content to
a cloud provider when a local model fails. Run inference only on explicit user
request or an enabled interaction, and retain model tests/download controls.

- Load models on demand and bound concurrency, context, memory and thread counts.
  Do not keep all four model types resident merely because the phone is high-end.
- Establish CPU baselines. ONNX recommends CPU first for quantized models and
  XNNPACK for suitable floating-point models; measure before adding accelerators.
  GPU/NPU benefits depend on runtime, operators and device drivers.
- Port Whisper to an Android library/JNI boundary instead of launching the
  desktop executable. Use `tests/sbng.wav` if present and the user's custom
  recordings to evaluate abbreviation quality. Do not choose solely by model size.
- Measure end-to-end latency, peak memory, thermal behavior and battery use with
  optimized native builds. Keep resource/quality fallback choices understandable.
- Android 17 documents app memory limits; respond to memory pressure rather than
  disabling system protections or assuming all device RAM is available to us.

Exit condition: on-device search and at least one useful local model path,
configurable remote models, explicit failures/cancellation, no UI blocking.

### Phase 6: Foreground Voice Control, then locked-screen sessions

First deliver foreground interaction with touch-triggered microphone control,
clear listening/processing/speaking/error states and the existing utterance
submission policy. Preserve recognition vocabulary, optional LLM correction,
code-skipping TTS and per-side custom narration.

Handle permission denial/retry, Bluetooth routing, audio focus, interruptions,
headset changes and TTS feedback into the microphone. Never interpret model
prose as arbitrary application actions.

Treat always-on/locked-screen review as a separate later milestone:

- A deliberately started Android microphone/playback foreground service.
- Appropriate permissions/service types, visible notification and stop controls.
- A defined lifetime independent of the activity and recovery after interruption.
- Audio focus and Samsung lifecycle/battery behavior verification.
- Android 17 background-audio rules, including stronger target-37 restrictions.

Do not claim screen-off or background voice works because foreground recording
works. Current Android code intentionally disables voice on backgrounding.

### Phase 7: Personal beta distribution

Once the app is useful on the phone, establish repeatable signed APK updates,
stable application identity and safe migrations. Keep signing material private
and backed up, and avoid uninstalling the user's application merely to resolve
an update/signing mismatch. Preserve explicit export/backup paths.

Google Play distribution, App Bundles and wider device support are optional
later scope. Initial personal testing can use direct APK installation.

## First useful milestone

Install on the S26 Ultra, import an example collection, complete a review
offline, edit a card, attach an image and reopen without losing saved work.
Then expand sync, models and Voice Control in the phases above.

These are future manual acceptance checks, not authorization to run or add an
automated test suite. The user will request the broader test/bug-hunt phase.

## Official research sources

Consulted 2026-10-19. Revalidate before changing versions. Setup references are
in [the setup guide](android-setup.md#references).

- [Qt 6.12 release](https://www.qt.io/blog/qt-6.12-released)
- [Qt 6.12 Android supported configurations](https://doc.qt.io/qt-6.12/android.html)
- [Android 17 changes affecting all apps](https://developer.android.com/about/versions/17/behavior-changes-all)
- [Android 17 target-specific changes](https://developer.android.com/about/versions/17/behavior-changes-17)
- [16 KB page-size compatibility](https://developer.android.com/guide/practices/page-sizes)
- [Android Keystore](https://developer.android.com/privacy-and-security/keystore)
- [Android document access](https://developer.android.com/guide/topics/providers/document-provider)
- [Foreground-service types](https://developer.android.com/develop/background-work/services/fgs/service-types)
- [Android 17 background audio](https://developer.android.com/about/versions/17/changes/bg-audio)
- [ONNX Runtime mobile guidance](https://onnxruntime.ai/docs/tutorials/mobile/)
- [Whisper.cpp Android example](https://github.com/ggml-org/whisper.cpp/blob/master/examples/whisper.android/README.md)
