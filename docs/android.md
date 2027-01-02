# Android development

This document describes the Qt 6.12/API 36 implementation, its build and its
device commands. To prepare a machine, follow
[Android environment setup](android-setup.md). For the target device and phased
work, see the [Android implementation plan](android-plan.md). Android 17/API 37
runtime compatibility and physical-device behavior still require verification.

The Android target shares the desktop C++ data, scheduling, Markdown, network, and voice modules with the QML interface. Its minimum Android version is API 28 and target version is API 36. The custom manifest retains the Qt Application, Activity, native library placeholders, configuration handling, and FileProvider needed for a Qt package. It declares network and microphone access, treats a microphone as optional, and includes the visibility query for system speech engines.

Microphone permission is requested through `QCoreApplication::requestPermission(QMicrophonePermission{}, ...)` only when voice is enabled. Declaring the permission never starts recording. Voice is disabled when the Android application leaves the foreground. Foreground review is the initial scope; locked-screen or background review still needs a microphone foreground service, notification controls, audio focus handling, Bluetooth route testing, and lifecycle recovery. Sync and provider credentials are encrypted using an Android Keystore key and stored in app-private preferences. Android backup is disabled. If secure storage fails, the app reports the failure and retains a newly entered key only for the current session. Physical-device verification is still required.

## Build

Set up the toolchain and environment variables using
[Android environment setup](android-setup.md), then run:

```sh
./scripts/build-desktop.sh
./scripts/build-android.sh --check
./scripts/build-android.sh --debug
```

`--check` reports missing prerequisites without compiling anything.

The script derives its persistent build directory under `/workspace/betterflash-build` from the complete worktree path and a SHA-256 path prefix, sets native API 28, and requests Qt's `apk` target with parallel compilation. `BETTERFLASH_ANDROID_BUILD_DIR` overrides the build location; an existing CMake cache must point at this worktree. `--release` prepares a release build in a separate directory with a `-release` suffix; device deployment and signing are separate actions. With Fedora's system host Qt, `QT_HOST_ROOT=/usr` is accepted when its version matches the Android kit.

Code highlighting shares the native lexer and themes with desktop; external
language servers are disabled on Android. Its build needs the desktop build's
`bin/katehighlightingindexer` to generate bundled language data. The script finds
this tool in the same worktree's desktop build, honoring `BETTERFLASH_BUILD_DIR`.
Set `KATEHIGHLIGHTINGINDEXER_EXECUTABLE` to an absolute path to override it.

The build explicitly compiles and targets API 36, even when a newer SDK platform
is installed. Physical-device startup, permissions, audio, lifecycle and
two-device sync remain acceptance gates.

On 2026-11-10, the arm64 debug APK built successfully with Qt 6.12.0, JDK 25 and
NDK r27c. Its
103 packaged native libraries passed ELF 16 KiB alignment and native dependency
inspection against the API 28 system stubs; APK ZIP alignment also passed.
The desktop target compiled and isolated 412 x 915 previews rendered the review
overview and deck library without QML warnings. No automated tests or physical
device checks were run. These results do not establish Android 17 runtime support.

Image insertion and JSON collection transfer accept Android document-provider
URIs. Imported images have a 20 MiB limit and collection backups a 128 MiB limit.
Export to a new document and keep the previous backup until verified. Providers
may leave partial files after a failed write. Local path exports use atomic
replacement. Custom model directories and WAV fixture selection still require
local paths.

## Cloud models on Android

For a generated sync token, see [Send a phone token over USB](sync.md#send-a-phone-token-over-usb).
To copy saved Linux credentials, see [Transfer saved keys over USB](api-keys.md#transfer-saved-keys-from-linux-to-android).

In Settings, choose **Language model** to configure Groq, Google Gemini,
OpenAI, Anthropic Messages or a compatible custom service. New Android
profiles start on Groq. Choose **Enter key**, save it and check storage
status before running **Test model**. Provider calls may incur charges.
The same model powers card generation and refinement, chat, summaries,
checks, splitting cards, tag suggestions and study guidance. Web search
and remote speech have separate settings. Use **Reuse key** to share a
Groq credential with speech recognition and speech output on the same origin.

**Library search** starts with text matching. Google Gemini Embedding 2
is preselected for remote semantic search. Configure the Google key or
choose OpenAI or a custom endpoint, save the connection and configure its
key. Test with the built-in example before enabling semantic matches.
See [search privacy and provider details](search.md#remote-embedding-providers).

Collection exports contain no API keys or sync configuration. Import a
portable JSON file with **Collection data > Import collection** for a
one-time transfer. Imports queue changes for sync. For ongoing sync, configure
**Device sync** on both devices with the same server and collection.
When starting from a PC collection, sync the PC first.

## Local model profiles

Automatic model selection uses BGE small English v1.5 on Android, with a
roughly 34 MB quantized model download, rather than the desktop's roughly
110 MB BGE base model. Both choices remain available in Search settings.
The CMake configuration fetches the pinned ONNX Runtime Android 1.20.0 AAR,
extracts its native headers and matching ABI library, and appends that library
to the package alongside OpenSSL. CPU inference uses two threads for the
compact profile. No Python service is required on the phone.

Model download, lifecycle cancellation, memory use and retrieval latency need
physical-device verification. Desktop builds and runtime
launches do not establish Android readiness.

The automatic Android local language-model profile uses compact LFM 2.5 350M. The
larger Gemma profile is reserved for desktop hardware. Android bundles the ARM64 library from Vosk Android 0.3.75.
Select compact or balanced English under Voice Control and download the model
before offline recognition. Output uses the Android system speech engine.
Its installed voice determines offline availability. Foreground recognition,
permissions, audio routes and output still need device verification.

## Phone navigation and packaging

At widths up to 600 logical pixels, pinned bottom tabs replace the desktop
navigation rail. Library shows either decks or cards at full width, with a Cards button and a Decks
return action. Phone pane changes retain the desktop split-pane preferences.
Review opens on the deck tree. Tap a deck for its details, hold it for actions,
or tap its plus or minus to change the visible branches. The R marks decks
with due cards, including subdecks. The arrows jump to the top or bottom.
Use Back to return from deck details to the tree. Manage root decks in Library.
Tap a three-dot button again to close its menu without choosing an action.

Tap Defer to move the current card to the end of the queue without grading it.
Tap Postpone to choose a later date. Hold either control for half a second to
see its hint without taking the action. Phone hints omit keyboard shortcuts.

Decks and cards both scroll continuously. Tap a card to open its details.
Hold the pencil or microphone for a hint. The three-dot menu also offers
Edit and Record narration, alongside Ask and other card actions.
The Library preview pane is reserved for wider desktop windows. Hold a row to
open its actions. Tap a menu item to choose it. Dragging or holding an item
leaves the menu action inactive. Swipe over either side of a card to scroll its details. In the
card editor, swipe to scroll or hold a word to select it without opening the keyboard.
Tap the text to type, or use the keyboard button in the floating selection menu.
Tap the closed eye to turn selected front text into a cloze.
The editor follows the caret as the keyboard opens. Dismissing an inline error
hides the notice and leaves the draft intact.

Android Back dismisses the keyboard, returns Cards to Decks and other pages to
Review, and pauses active review before allowing exit. Card/deck editor drafts
require their explicit Save/Cancel controls. Toolbars include safe-area padding;
actual Samsung system bars, rotation and the soft keyboard still need checking.

The build uses the CPU language-model backend as its initial Android baseline.
Vulkan acceleration is not enabled by the Android build script. Libarchive 3.8.1
is compiled statically for Android with NDK zlib for ZIP/gzip/tar model assets;
bzip2 model archives are not supported on Android. Native code is linked with
NDK flexible page-size support. After packaging, the build runs
`scripts/inspect-android-apk.py` over every packaged native library and checks APK
alignment using `zipalign -c -P 16 4`. These checks establish packaging properties,
not successful runtime operation or model quality.

`android/build.gradle` pins Android Gradle Plugin 9.2.1, matching Qt 6.12.0,
and applies the installed kit's template for its source sets and defaults. It
preserves the packaged `libavformat.so` because NDK r27's `llvm-strip` moves a
NOTE segment in this prebuilt without preserving its LOAD offset congruence.
The package inspector checks that congruence as well as segment alignment. The
NDK arm64 OpenMP runtime is explicitly bundled for the CPU model backend.

Debug builds install as BetterFlash Preview (`org.betterflash.app.preview`),
with separate storage, credentials and identity. Use disposable server accounts
and data there. The daily-use package is `org.betterflash.app`. Both builds
disable development reset actions. For each new release, increase
`BETTERFLASH_ANDROID_VERSION_CODE` (default 9) and build with `--release`.

### Release signing

BetterFlash has one release signing identity, shared by every machine that signs
releases. [Development machines](development-machines.md) records where it is.
Run `scripts/sign-android-release.sh --initialize` only when creating a new
signing identity, never to set up an additional machine. Back up the private
`~/.local/share/betterflash/signing/release.p12` and its matching BetterFlash
Android release signing password from the desktop keyring securely. Both are
needed for future updates. Set ANDROID_SDK_ROOT and run
`scripts/sign-android-release.sh /path/to/release/android-build-release-unsigned.apk`.
The script verifies the signed APK and places it one level above release/.

## Install and inspect on a device

Once USB debugging is authorized, select the phone explicitly (especially if
an emulator is running):

```sh
ADB="$ANDROID_SDK_ROOT/platform-tools/adb"
"$ADB" devices -l
# Replace SERIAL and /path/to/betterflash.apk with the selected device and build.
"$ADB" -s SERIAL shell getprop ro.build.version.sdk
"$ADB" -s SERIAL shell getprop ro.product.cpu.abilist
"$ADB" -s SERIAL shell getconf PAGE_SIZE
"$ADB" -s SERIAL install -r /path/to/betterflash.apk
"$ADB" -s SERIAL shell am start -W -n org.betterflash.app.preview/org.qtproject.qt.android.bindings.QtActivity
"$ADB" -s SERIAL shell pidof org.betterflash.app.preview
# Use the returned PID for app-only runtime logs.
"$ADB" -s SERIAL logcat --pid=PID -d
```

A debug APK uses the building machine's development signing key. Keep it for
in-place updates, including [from another machine](android-setup.md#working-from-more-than-one-machine);
changing the signing key requires an explicit migration or uninstall, which
removes app-private data. Never uninstall automatically to bypass an install
error. `--release` does not configure a distribution signing key.
