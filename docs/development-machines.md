# Development machines

This is the only document that records the state of particular development
machines. Keep general instructions in the relevant guide, such as
[Android environment setup](android-setup.md). Entries are dated observations:
recheck them before relying on them, and never record credentials here.

## Desktop PC

Fedora x86-64. The Android toolchain is installed. Last recorded 2026-11-10,
except where noted.

| Setting | Value |
| --- | --- |
| Qt | 6.12.0 in `/workspace/Qt` |
| `JAVA_HOME` | `/usr/lib/jvm/java-25-openjdk` (JDK 25) |
| `ANDROID_SDK_ROOT` | `/workspace/Android/Sdk` |
| `ANDROID_NDK_ROOT` | `ndk/27.2.12479018` under the SDK |
| `ANDROID_OPENSSL_LIB_DIR` | `android_openssl/ssl_3/arm64-v8a` under the SDK |
| SDK platforms | 36 and 37; the build uses 36 |
| ADB | `/workspace/Android/Sdk/platform-tools/adb` |

- The Android preflight passes, and this machine built the first debug APK.
- It holds the release signing identity (recorded 2026-12-22).

## Laptop

Fedora 44 x86-64, Intel Core i5-7200U (4 threads), 7.5 GiB RAM. The Android
toolchain is not installed. Observed 2026-12-26.

| Component | State |
| --- | --- |
| CMake, Ninja, Python 3, pipx, Git | Installed |
| Desktop build and syntax indexer | Present |
| Distribution Qt | 6.11.3; does not match the 6.12.0 Android kit, so `QT_HOST_ROOT=/usr` cannot be used |
| Java | OpenJDK 25 runtime only; `java-25-openjdk-devel` is needed |
| Qt 6.12.0 kits, SDK, NDK, arm64 OpenSSL | Not installed |
| Release signing identity | Absent; restore it from backup if releases are signed here |

- The Android preflight reports six missing prerequisites: Android Qt kit,
  matching host Qt, full JDK, SDK, NDK and OpenSSL.
- `/workspace` shares the system disk, which had 34 GB free. The 30 GB planning
  allowance would nearly fill it, so check space before installing and skip the
  optional components.
- With this much memory, close other heavy programs before an Android build.
