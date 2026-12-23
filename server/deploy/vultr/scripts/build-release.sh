#!/usr/bin/env bash
#
# Build a release tarball ON THE WORKSTATION (not the VPS). It contains:
#   RELEASE        id, commit, build time, what Caddy was built from, and
#                  which Pillow is inside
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
# Requires: git, podman, tar, python3 with pip.
set -Eeuo pipefail

# What Caddy is built from. All three are pinned, so the proxy changes only
# when this file does, and RELEASE records them. Go checks every module it
# downloads against the public checksum database. To update, set:
#   CADDY_VERSION   the new release tag (bfs-update-check reports a newer one)
#   CADDY_BUILDER   that release's builder image, by digest:
#                   skopeo inspect --format '{{.Digest}}' docker://docker.io/library/caddy:<version>-builder
#   CADDY_MODULE    the DNS module at its newest tag
readonly CADDY_VERSION=v2.11.9
readonly CADDY_BUILDER=docker.io/library/caddy@sha256:409a9e515de42fb07fda78ac23b0c37f75d6a039858c399cad3de5c1c97eeeeb
readonly CADDY_MODULE=github.com/caddy-dns/porkbun@v0.3.1

# Pillow comes from the wheel that this file pins by version and SHA-256. The
# wheel must fit the box's Python: AlmaLinux 10 runs CPython 3.12 on glibc.
readonly PILLOW_PIN=server/deploy/vultr/requirements.txt
readonly BOX_PYTHON=3.12
readonly BOX_PLATFORM=manylinux_2_28_x86_64

die() { printf 'build-release: %s\n' "$*" >&2; exit 1; }
log() { printf 'build-release: %s\n' "$*"; }

(( $# <= 1 )) || die "usage: build-release.sh [REF]"
repo=$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --show-toplevel) || die "not inside the git repository"
cd "$repo"
command -v podman >/dev/null || die "podman is not on PATH; install it"
python3 -m pip --version >/dev/null 2>&1 || die "python3 -m pip does not run; install python3-pip"
commit=$(git rev-parse --verify --quiet "${1:-HEAD}^{commit}") || die "'${1:-HEAD}' is not a commit in $repo"
[[ -z $(git status --porcelain -- server) ]] || log "warning: server/ has uncommitted changes; they are NOT in this release"

id="$(date -u +%Y%m%dT%H%MZ)-${commit:0:10}"
if [[ -n ${BFS_RELEASE_OUT:-} ]]; then out=$BFS_RELEASE_OUT
elif [[ -d /workspace/build ]]; then out=/workspace/build/betterflash-releases
else out=${XDG_CACHE_HOME:-$HOME/.cache}/betterflash-releases
fi
mkdir -p "$out"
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
python3 -m pip download --isolated --disable-pip-version-check --no-cache-dir --quiet \
  --index-url https://pypi.org/simple --no-deps --require-hashes --only-binary=:all: \
  --implementation cp --python-version "$BOX_PYTHON" --abi "cp${BOX_PYTHON/./}" --platform "$BOX_PLATFORM" \
  --dest "$work/wheel" --requirement "$pin" \
  || die "pip could not fetch the wheel that $PILLOW_PIN pins for CPython $BOX_PYTHON on $BOX_PLATFORM (message above)"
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

log "caddy $CADDY_VERSION with ${CADDY_MODULE##*/}"
caddy_log="$out/caddy-build.log"
podman run --rm -v "$stage/caddy:/out:Z" "$CADDY_BUILDER" \
  xcaddy build "$CADDY_VERSION" --with "$CADDY_MODULE" --output /out/caddy \
  >"$caddy_log" 2>&1 || die "xcaddy build failed; see $caddy_log"
# The new binary is asked what it is inside the container, without a network,
# and never runs on the workstation.
built=$(podman run --rm --network=none -v "$stage/caddy:/out:ro,Z" "$CADDY_BUILDER" \
  sh -c '/out/caddy version && /out/caddy list-modules --versions') \
  || die "the built Caddy does not run; see $caddy_log"
[[ $(head -n 1 <<<"$built" | cut -d' ' -f1) == "$CADDY_VERSION" ]] \
  || die "the built Caddy reports '$(head -n 1 <<<"$built")', not $CADDY_VERSION"
grep -x "dns.providers.porkbun ${CADDY_MODULE##*@}" <<<"$built" >/dev/null \
  || die "the built Caddy lacks dns.providers.porkbun ${CADDY_MODULE##*@}"

cat >"$stage/RELEASE" <<EOF
id=$id
commit=$commit
built=$(date -u +%Y-%m-%dT%H:%M:%SZ)
caddy=$CADDY_VERSION
caddy_module=$CADDY_MODULE
caddy_builder=$CADDY_BUILDER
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
log "then, on the box, check the copy before unpacking it (runbook section 6):"
log "  echo '$digest  /root/${tarball##*/}' | sha256sum -c -"
