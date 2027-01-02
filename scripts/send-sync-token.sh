#!/usr/bin/env bash
set -euo pipefail
set +x
if (( $# )); then
    printf "Run scripts/send-sync-token.sh without arguments. Paste the device token at the hidden prompt.\n" >&2
    exit 2
fi
unset token

project_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
task_id="$(printf '%s' "$project_root" | sha256sum | cut -c1-12)"
build_dir="${BETTERFLASH_BUILD_DIR:-/workspace/betterflash-build/$task_id}"
binary="$build_dir/betterflash-send-sync-token"

if [[ ! -x "$binary" && -x "$build_dir-release/betterflash-send-sync-token" ]]; then
    binary="$build_dir-release/betterflash-send-sync-token"
fi
if [[ ! -x "$binary" ]]; then
    printf 'Cannot find betterflash-send-sync-token in %s or %s-release. Build the desktop targets first.\n' \
        "$build_dir" "$build_dir" >&2
    exit 1
fi
if [[ ! -t 0 && ! -r /dev/tty ]]; then
    printf 'A readable terminal is required to enter the token safely.\n' >&2
    exit 1
fi
if [[ ! -r /dev/tty || ! -w /dev/tty ]]; then
    printf 'Cannot use /dev/tty for masked token entry and transfer confirmation.\n' >&2
    exit 1
fi

token=''
clear_token() {
    unset token
}
trap clear_token EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM
IFS= read -r -s -p 'Paste the 43-character sync token: ' token </dev/tty || {
    printf '\nToken input was interrupted.\n' >/dev/tty
    exit 1
}
printf '\n' >/dev/tty

if [[ ! "$token" =~ ^[A-Za-z0-9_-]{43}$ ]]; then
    printf 'Invalid token. Expected exactly 43 base64url characters.\n' >/dev/tty
    exit 2
fi

printf '%s\n' "$token" | "$binary"
clear_token
trap - EXIT HUP INT TERM
