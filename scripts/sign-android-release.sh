#!/usr/bin/env bash
set -euo pipefail
umask 077
# Retain one private signing identity across worktrees and application updates.
directory="${XDG_DATA_HOME:-$HOME/.local/share}/betterflash/signing"
keystore="$directory/release.p12"
attributes=(application betterflash-android-signing identity release)
if [[ "${1:-}" == --initialize ]]; then
    mkdir -p -m 700 "$directory"
    exec 9>"$directory/init.lock"
    flock -n 9 || { echo "Signing key setup is running in $directory." >&2; exit 1; }
    if [[ -e "$keystore" ]] || secret-tool lookup "${attributes[@]}" >/dev/null; then
        echo "Signing identity already exists. Preserve $keystore and its keyring entry. Use the unsigned APK path to sign." >&2
        exit 1
    fi
    password="$(openssl rand -hex 32)"
    printf '%s' "$password" | secret-tool store --label='BetterFlash Android release signing' "${attributes[@]}"
    [[ "$(secret-tool lookup "${attributes[@]}")" == "$password" ]] || { echo 'Cannot read back signing password. Unlock the desktop keyring.' >&2; exit 1; }
    BF_SIGN_PASS="$password" keytool -genkeypair -alias betterflash -keystore "$keystore" \
        -storetype PKCS12 -storepass:env BF_SIGN_PASS -keyalg RSA -keysize 3072 \
        -validity 10950 -dname 'CN=BetterFlash Android'
    exit 0
fi
apk="${1:?Provide an unsigned release APK or --initialize for first setup}"
tools="${ANDROID_SDK_ROOT:?Set ANDROID_SDK_ROOT}/build-tools/36.0.0"
[[ -f "$keystore" ]] || { echo "Missing $keystore. Restore it for updates or use --initialize for a new identity." >&2; exit 1; }
metadata="$("$tools/aapt" dump badging "$apk")"
if [[ "$metadata" != "package: name='org.betterflash.app' "* || "$metadata" == *application-debuggable* ]]; then
    echo "Refusing to sign $apk. Build a non-debuggable BetterFlash release." >&2
    exit 1
fi
password="$(secret-tool lookup "${attributes[@]}")" || { echo "Unlock or restore the desktop signing credential for $keystore." >&2; exit 1; }
output="$(dirname "$apk")/../betterflash-release.apk"
BF_SIGN_PASS="$password" "$tools/apksigner" sign --ks "$keystore" --ks-key-alias betterflash \
    --ks-pass env:BF_SIGN_PASS --out "$output" "$apk"
"$tools/apksigner" verify --print-certs "$output"
"$tools/zipalign" -c -P 16 4 "$output"
printf 'Signed %s\n' "$output"
