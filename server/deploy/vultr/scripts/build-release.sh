#!/usr/bin/env bash
#
# Build a release tarball, on the workstation, or on the box when bfs-deploy
# runs it. It contains:
#   RELEASE        id, commit, its newest deploy tag if it has one, build time,
#                  what Caddy was built from, and which Pillow is inside
#   server/        the sync server's Python files, and beside them the Pillow
#                  they import (PIL/, pillow.libs/)
#   caddy/caddy    Caddy with the Porkbun DNS module (xcaddy, in podman)
#   deploy/        server/deploy/vultr: scripts, units, Caddyfile, templates
#
#   server/deploy/vultr/scripts/build-release.sh [REF]    (default: HEAD)
#
# Files come from the commit, not the working tree, so uncommitted edits by
# another session are never shipped. Output: $BFS_RELEASE_OUT (default
# /workspace/build/betterflash-releases, or ~/.cache/betterflash-releases).
#
# Every run is recorded (lib/workstation.sh), so the tarball's SHA-256 and the
# commands for the box can be read again after the terminal is gone. A build
# changes nothing outside its output directory: after any failure, fix what
# the message names and run it again.
#
# Two settings are for the box:
#   BFS_BUILD_LIMITED=1     compile Caddy within a 2 GB, one-processor machine's
#                           means, so that the compiler is stopped before the
#                           sync server is. CI builds this way too.
#   BFS_CADDY_FROM=<dir>    an unpacked release. Its Caddy is used again if it
#                           was built from exactly the pins below.
#
# Requires: git, podman, tar, python3 with pip.
set -Eeuo pipefail
# shellcheck source=lib/workstation.sh
. "$(dirname "${BASH_SOURCE[0]}")/lib/workstation.sh"

# What Caddy is built from. All of it is pinned, so the proxy changes only
# when this file does, and RELEASE records them. Go checks every module it
# downloads against the public checksum database. To update, set:
#   CADDY_VERSION   the new release tag (bfs-update-check reports a newer one)
#   CADDY_BUILDER   that release's builder image, by digest:
#                   skopeo inspect --format '{{.Digest}}' docker://docker.io/library/caddy:<version>-builder
#   CADDY_MODULE    the DNS module at its newest tag
readonly CADDY_VERSION=v2.11.9
readonly CADDY_BUILDER=docker.io/library/caddy@sha256:409a9e515de42fb07fda78ac23b0c37f75d6a039858c399cad3de5c1c97eeeeb
readonly CADDY_MODULE=github.com/caddy-dns/porkbun@v0.3.1
# Modules taken newer than Caddy's own release asks for, because the older ones
# have published vulnerabilities in code that handles a device's requests. Drop
# each one when a Caddy release has caught up; the nightly audit reports what is
# still open.
readonly CADDY_PATCHED=(golang.org/x/net@v0.64.0 github.com/klauspost/compress@v1.20.2)

# Pillow comes from the wheel that this file pins by version and SHA-256. The
# wheel must fit the box's Python: AlmaLinux 10 runs CPython 3.12 on glibc.
readonly PILLOW_PIN=server/deploy/vultr/requirements.txt
readonly BOX_PYTHON=3.12
readonly BOX_PLATFORM=manylinux_2_28_x86_64

die() { DIED=1; printf 'build-release: %s\n' "$*" >&2; exit 1; }
log() { printf 'build-release: %s\n' "$*"; }
# Name the command behind a failure that no message anticipated.
DIED=0
on_err() {
  (( DIED == 0 && BASH_SUBSHELL == 0 )) || return 0
  DIED=1
  printf 'build-release: stopped at line %s, where this command failed with status %s: %s. Its own message is above. No tarball was written; fix that and run the build again.\n' "$1" "$2" "$3" >&2
}
trap 'on_err "$LINENO" "$?" "$BASH_COMMAND"' ERR

(( $# <= 1 )) || die "usage: build-release.sh [REF]"
record_run build-release "$@"
command -v git >/dev/null || die "git is not on PATH; install it"
repo=$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --show-toplevel) || die "$(dirname "${BASH_SOURCE[0]}") is not inside a git repository; run the script from a clone, where it can read the commit to build"
cd "$repo"
command -v podman >/dev/null || die "podman is not on PATH; install it (it builds Caddy in a container)"
python3 -m pip --version >/dev/null 2>&1 || die "python3 -m pip does not run; install python3-pip"
commit=$(git rev-parse --verify --quiet "${1:-HEAD}^{commit}") || die "'${1:-HEAD}' is not a commit in $repo"
tag=$(git for-each-ref --points-at="$commit" --sort=-taggerdate --count=1 --format='%(refname:lstrip=2)' 'refs/tags/deploy-*')
[[ -z $(git status --porcelain -- server) ]] || log "warning: server/ has uncommitted changes; they are NOT in this release"

id="$(date -u +%Y%m%dT%H%MZ)-${commit:0:10}"
if [[ -n ${BFS_RELEASE_OUT:-} ]]; then out=$BFS_RELEASE_OUT
elif [[ -d /workspace/build ]]; then out=/workspace/build/betterflash-releases
else out=${XDG_CACHE_HOME:-$HOME/.cache}/betterflash-releases
fi
mkdir -p "$out" || die "cannot create the output directory $out; set BFS_RELEASE_OUT to a directory you can write to"
work=$(mktemp -d -p "$out" .work.XXXXXX)
trap 'rm -rf -- "$work"' EXIT
stage="$work/stage"
mkdir -p "$stage/caddy" "$stage/server" "$work/src" "$work/wheel"
log "building $id"

git archive "$commit" server | tar -x -C "$work/src"
cp "$work"/src/server/*.py "$stage/server/"
[[ -d $work/src/server/deploy/vultr ]] || die "commit $commit has no server/deploy/vultr"
cp -a "$work/src/server/deploy/vultr" "$stage/deploy"

# The server is started as a script, so Python looks in its directory first:
# the Pillow unpacked there is the one it imports, whatever the box has
# installed. pip only fetches; it refuses a file whose hash is not in the pin.
pin="$work/src/$PILLOW_PIN"
[[ -f $pin ]] || die "commit $commit has no $PILLOW_PIN"
log "fetching the pinned Pillow wheel"
python3 -m pip download --isolated --disable-pip-version-check --no-cache-dir --quiet \
  --index-url https://pypi.org/simple --no-deps --require-hashes --only-binary=:all: \
  --implementation cp --python-version "$BOX_PYTHON" --abi "cp${BOX_PYTHON/./}" --platform "$BOX_PLATFORM" \
  --dest "$work/wheel" --requirement "$pin" \
  || die "pip could not fetch the wheel that $PILLOW_PIN pins for CPython $BOX_PYTHON on $BOX_PLATFORM (message above). A hash mismatch means the pin's version and --hash disagree: set both as the file's comment describes. Anything else is usually the network: curl -sI https://pypi.org/simple/pillow/"
wheels=("$work"/wheel/*)
[[ ${#wheels[@]} -eq 1 && ${wheels[0]##*/} == pillow-*.whl ]] \
  || die "$PILLOW_PIN must pin exactly one Pillow wheel; pip fetched: ${wheels[*]##*/}"
pillow_wheel=${wheels[0]##*/}
pillow_version=$(cut -d- -f2 <<<"$pillow_wheel")
pillow_sha256=$(sha256sum "${wheels[0]}" | cut -d' ' -f1)
grep -F -- "--hash=sha256:$pillow_sha256" "$pin" >/dev/null \
  || die "$pillow_wheel has sha256 $pillow_sha256, which $PILLOW_PIN does not list"
log "pillow $pillow_version"
python3 -I -m zipfile -e "${wheels[0]}" "$work/pillow" >/dev/null
# Nothing else may land beside the server's modules: a stray top-level name
# there would be imported ahead of the standard library.
unpacked=$(find "$work/pillow" -mindepth 1 -maxdepth 1 -printf '%f\n' | LC_ALL=C sort | tr '\n' ' ')
[[ $unpacked == "PIL pillow-$pillow_version.dist-info pillow.libs " ]] \
  || die "$pillow_wheel unpacks to '$unpacked', not PIL, pillow.libs and its dist-info; look at the wheel before changing this check"
cp -a "$work/pillow/PIL" "$work/pillow/pillow.libs" "$work/pillow/pillow-$pillow_version.dist-info" "$stage/server/"

# Succeeds when the release unpacked in <dir> carries the Caddy pinned above.
carries_this_caddy() {
  [[ -f $1/RELEASE && -f $1/caddy/caddy ]] || return 1
  local line
  for line in "caddy=$CADDY_VERSION" "caddy_module=$CADDY_MODULE" "caddy_builder=$CADDY_BUILDER" \
    "caddy_patched=${CADDY_PATCHED[*]}" "caddy_sha256=$(sha256sum "$1/caddy/caddy" | cut -d' ' -f1)"; do
    grep -Fx -- "$line" "$1/RELEASE" >/dev/null || return 1
  done
}

caddy_failed() {
  printf 'build-release: the end of %s:\n' "$caddy_log" >&2
  tail -n 15 "$caddy_log" | sed 's/^/    /' >&2
  die "$1 (the lines above; all of it in $caddy_log). Usual causes: the registry or a Go module could not be reached (podman pull $CADDY_BUILDER), podman is not set up for this user (podman info), or CADDY_VERSION, CADDY_BUILDER, CADDY_MODULE and CADDY_PATCHED at the top of this script no longer fit each other."
}

compile_caddy() {
  local limits=() patched=() built module
  for module in "${CADDY_PATCHED[@]}"; do patched+=(--replace "${module%@*}=$module"); done
  # One log for each build, beside its tarball. Its end is shown on a failure.
  caddy_log="$out/caddy-build-$id.log"
  [[ ${BFS_BUILD_LIMITED:-0} != 1 ]] \
    || limits=(--memory=1400m --memory-swap=1400m --env=GOFLAGS=-p=1 --env=GOMEMLIMIT=1000MiB)
  log "building caddy $CADDY_VERSION with ${CADDY_MODULE##*/}: a few minutes, longer on a slow link. Follow it with: tail -f $caddy_log"
  # The host's network: a bridge would add rules of its own to the box's firewall.
  podman run --rm --network=host "${limits[@]}" -v "$stage/caddy:/out:Z" "$CADDY_BUILDER" \
    xcaddy build "$CADDY_VERSION" --with "$CADDY_MODULE" "${patched[@]}" --output /out/caddy \
    >"$caddy_log" 2>&1 || caddy_failed "xcaddy could not build Caddy"
  # The new binary is asked what it is inside the container, without a network,
  # and never runs on the machine that built it.
  built=$(podman run --rm --network=none -v "$stage/caddy:/out:ro,Z" "$CADDY_BUILDER" \
    sh -c '/out/caddy version && /out/caddy list-modules --versions' 2>>"$caddy_log") \
    || caddy_failed "the built Caddy does not run in its builder image"
  [[ $(head -n 1 <<<"$built" | cut -d' ' -f1) == "$CADDY_VERSION" ]] \
    || die "the built Caddy reports '$(head -n 1 <<<"$built")', not $CADDY_VERSION"
  grep -x "dns.providers.porkbun ${CADDY_MODULE##*@}" <<<"$built" >/dev/null \
    || die "the built Caddy lacks dns.providers.porkbun ${CADDY_MODULE##*@}"
}

if [[ -n ${BFS_CADDY_FROM:-} ]] && carries_this_caddy "$BFS_CADDY_FROM"; then
  log "caddy $CADDY_VERSION is unchanged; taking it from $BFS_CADDY_FROM"
  install -m 755 "$BFS_CADDY_FROM/caddy/caddy" "$stage/caddy/caddy"
else
  compile_caddy
fi

cat >"$stage/RELEASE" <<EOF
id=$id
commit=$commit
tag=$tag
built=$(date -u +%Y-%m-%dT%H:%M:%SZ)
caddy=$CADDY_VERSION
caddy_module=$CADDY_MODULE
caddy_builder=$CADDY_BUILDER
caddy_patched=${CADDY_PATCHED[*]}
caddy_sha256=$(sha256sum "$stage/caddy/caddy" | cut -d' ' -f1)
pillow=$pillow_version
pillow_wheel=$pillow_wheel
pillow_wheel_sha256=$pillow_sha256
EOF
chmod -R u=rwX,go=rX "$stage"
tarball="$out/bfs-release-$id.tar.gz"
tar -czf "$tarball" --owner=0 --group=0 -C "$stage" .
digest=$(sha256sum "$tarball" | cut -d' ' -f1)
log "wrote $tarball ($(du -h "$tarball" | cut -f1))"
log "sha256 $digest"
log "next: scp $tarball root@bfs-host.netbird.cloud:/root/"
log "then, on the box, for a new version (runbook section 6). The first line must answer OK:"
log "  echo '$digest  /root/${tarball##*/}' | sha256sum -c -"
log "  mkdir -p /root/rel/$id && tar -xzf /root/${tarball##*/} -C /root/rel/$id"
log "  /root/rel/$id/deploy/scripts/bootstrap.sh host"
log "  bfs-release install /root/${tarball##*/} $digest"
log "a new box takes the same values through runbook steps 8 to 12 instead"
