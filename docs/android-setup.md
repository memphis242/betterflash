# Android development environment setup

These steps prepare any Linux x86-64 machine to build BetterFlash for Android.
Paths are placeholders you choose. The state and locations of particular
machines are in [development machines](development-machines.md); app behavior,
building and device commands are in [Android development](android.md).

Package names and install commands were checked against the upstream
repositories on 2026-12-26.

## Required components

| Component | Version | Notes |
| --- | --- | --- |
| Desktop build | This checkout | Provides the host `katehighlightingindexer` |
| Qt | 6.12.0, host `gcc_64` and Android `arm64-v8a` | Both kits must have exactly the same version |
| JDK | Full JDK 21 or later | Needs `javac`; a runtime alone is insufficient |
| SDK platform | API 36 | Compile and target SDK |
| Build Tools | 36.0.0 | |
| Platform Tools | Current | Provides `adb` |
| NDK | r27c, `27.2.12479018` | The preflight accepts only this version |
| OpenSSL 3 | arm64 `libcrypto_3.so`, `libssl_3.so` and matching `include/openssl` headers | Needed for HTTPS and USB key transfer; not bundled with Qt |

Android Studio, Qt Creator, an emulator and SDK platform 37 are optional.

Qt's current 6.12 page lists NDK r30 and recommends using the NDK that Qt was
built with. BetterFlash pins r27c, which has produced a working package build.
Changing it means updating the preflight, the CMake checks and the
`libavformat.so` handling together, then inspecting a new APK.

## 1. Choose locations

Check free space first. Allow roughly 30 GB for toolchains and build trees; this
is a planning allowance, not a measurement. Use a persistent disk rather than
`/tmp`, which is often held in memory.

```sh
export QT_ROOT=/path/to/Qt
export ANDROID_SDK_ROOT=/path/to/Android/Sdk
mkdir -p "$QT_ROOT" "$ANDROID_SDK_ROOT"
df -h "$QT_ROOT" "$ANDROID_SDK_ROOT"
```

Reuse an existing installation if the machine already has one.

## 2. Install the JDK

On Fedora:

```sh
sudo dnf install java-25-openjdk-devel
```

On other distributions, install a full JDK 21 or later. Confirm that
`"$JAVA_HOME/bin/javac" -version` works once `JAVA_HOME` is set in step 6.

## 3. Install the Qt kits

Install Qt 6.12.0 for desktop `gcc_64` and Android `arm64-v8a`, each with
Multimedia, Shader Tools and Speech. Other required modules are in the base
kits. This is separate from the distribution's Qt, which desktop builds use.

Either use the [Qt online installer](https://www.qt.io/download-qt-installer)
or the unofficial `aqtinstall`, which needs no Qt account:

```sh
pipx install aqtinstall
aqt install-qt linux desktop 6.12.0 linux_gcc_64 \
  -m qtmultimedia qtshadertools qtspeech -O "$QT_ROOT"
aqt install-qt all_os android 6.12.0 android_arm64_v8a \
  -m qtmultimedia qtshadertools qtspeech -O "$QT_ROOT"
```

The Android kit is listed under `all_os`, not `linux`. A distribution Qt can be
the host with `QT_HOST_ROOT=/usr` only when its version matches the Android kit.

## 4. Install the Android SDK and NDK

Download the Linux command-line tools from the
[Android Studio page](https://developer.android.com/studio#command-line-tools-only)
and check the archive against the checksum shown there. Unpack it so that
`sdkmanager` is at `cmdline-tools/latest/bin` in the SDK:

```sh
mkdir -p "$ANDROID_SDK_ROOT/cmdline-tools"
unzip /path/to/commandlinetools-linux-VERSION_latest.zip \
  -d "$ANDROID_SDK_ROOT/cmdline-tools"
mv "$ANDROID_SDK_ROOT/cmdline-tools/cmdline-tools" \
  "$ANDROID_SDK_ROOT/cmdline-tools/latest"
```

With `JAVA_HOME` set, install the packages. Read the licenses and accept them
yourself when prompted; an agent must not accept them for you.

```sh
"$ANDROID_SDK_ROOT/cmdline-tools/latest/bin/sdkmanager" \
  --sdk_root="$ANDROID_SDK_ROOT" \
  "platform-tools" "platforms;android-36" "build-tools;36.0.0" \
  "ndk;27.2.12479018"
```

API 37 work also needs `platforms;android-37.0`. The current build does not.

## 5. Get the OpenSSL libraries

Qt points to KDAB's prebuilt libraries. Qt Creator's Android settings can fetch
them, or clone them into the SDK directory:

```sh
git clone --depth 1 https://github.com/KDAB/android_openssl \
  "$ANDROID_SDK_ROOT/android_openssl"
```

The arm64 libraries are in `android_openssl/ssl_3/arm64-v8a`. See
[Qt Android OpenSSL support](https://doc.qt.io/qt-6.12/android-openssl-support.html)
to build them instead.

## 6. Record the environment

Save the paths outside the repository, for example in
`~/.config/betterflash/android-env.sh`:

```sh
export JAVA_HOME=/path/to/full/jdk
export QT_ROOT=/path/to/Qt
export QT_HOST_ROOT="$QT_ROOT/6.12.0/gcc_64"
export QT_ANDROID_ROOT="$QT_ROOT/6.12.0/android_arm64_v8a"
export ANDROID_SDK_ROOT=/path/to/Android/Sdk
export ANDROID_HOME="$ANDROID_SDK_ROOT"
export ANDROID_NDK_ROOT="$ANDROID_SDK_ROOT/ndk/27.2.12479018"
export ANDROID_OPENSSL_LIB_DIR="$ANDROID_SDK_ROOT/android_openssl/ssl_3/arm64-v8a"
export PATH="$ANDROID_SDK_ROOT/platform-tools:$PATH"
```

Source this file in each shell used for Android work. Keep passwords and signing
material out of it.

## 7. Check the environment

From the checkout, build the desktop target, then run the preflight:

```sh
. ~/.config/betterflash/android-env.sh
./scripts/build-desktop.sh
./scripts/build-android.sh --check
```

The preflight names each missing prerequisite and starts no build. When it
passes, continue with [building](android.md#build). The Android build runs one
job per CPU, so check available memory first on a small machine.

## 8. Prepare a phone

1. In Settings, open the software information page and tap Build number seven
   times. On Samsung phones it is under About phone > Software information.
2. Enable USB debugging in Developer options.
3. Connect a data-capable USB cable and accept the computer's authorization
   prompt. Each development machine needs its own authorization.
4. If a Samsung phone blocks USB commands, inspect its Auto Blocker setting.
   Change only what development needs.
5. Confirm the actual device properties:

   ```sh
   adb devices -l
   adb shell getprop ro.build.version.release
   adb shell getprop ro.build.version.sdk
   adb shell getprop ro.product.cpu.abilist
   adb shell getconf PAGE_SIZE
   ```

Use one ADB installation consistently if both the distribution and the SDK
provide it. Fix USB device permissions rather than running ADB as root.

## Working from more than one machine

Android accepts an in-place update only if it is signed with the same key.

- **Debug builds:** each machine normally generates its own
  `~/.android/debug.keystore`. To update a BetterFlash Preview installed from
  another machine, copy that machine's debug keystore first. Otherwise the
  install fails, and uninstalling Preview to get past it deletes its data.
- **Release builds:** there is one signing identity. Restore its backup on a new
  machine; do not run `sign-android-release.sh --initialize` there. See
  [release signing](android.md#release-signing).

## References

- [Qt 6.12 Android configurations](https://doc.qt.io/qt-6.12/android.html)
- [Qt 6.12 Android prerequisites](https://doc.qt.io/qt-6.12/android-configure-dev-environment.html)
- [Android hardware-device setup](https://developer.android.com/studio/run/device)
- [Android 17 SDK setup](https://developer.android.com/about/versions/17/setup-sdk)
- [Samsung Developer options](https://developer.samsung.com/health/data/guide/phone-developer-options.html)
- [Samsung Auto Blocker](https://www.samsung.com/us/support/answer/ANS10003636/)
