#!/usr/bin/env bash
#
# Build a release tarball ON THE WORKSTATION (not the VPS). It contains:
#   RELEASE        id, commit, build time, Caddy version
#   server/        the sync server's Python files
#   caddy/caddy    Caddy with the Cloudflare DNS module (xcaddy, in podman)
#   deploy/        server/deploy/vultr: scripts, units, Caddyfile, templates
#
#   server/deploy/vultr/scripts/build-release.sh [REF]    (default: HEAD)
#
# Files come from the commit, not the working tree, so uncommitted edits by
# another session are never shipped. Output: $BFS_RELEASE_OUT (default
# /workspace/build/betterflash-releases, or ~/.cache/betterflash-releases).
#
# Requires: git, podman, tar. CADDY_VERSION pins the Caddy release (default:
# the version in the caddy:2-builder image).
set -Eeuo pipefail

die() { printf 'build-release: %s\n' "$*" >&2; exit 1; }
log() { printf 'build-release: %s\n' "$*"; }

(( $# <= 1 )) || die "usage: build-release.sh [REF]"
repo=$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --show-toplevel) || die "not inside the git repository"
cd "$repo"
command -v podman >/dev/null || die "podman is not on PATH; install it"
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
mkdir -p "$stage/caddy" "$stage/server" "$work/src"
log "building $id"

git archive "$commit" server | tar -x -C "$work/src"
cp "$work"/src/server/*.py "$stage/server/"
[[ -d $work/src/server/deploy/vultr ]] || die "commit $commit has no server/deploy/vultr"
cp -a "$work/src/server/deploy/vultr" "$stage/deploy"

log "caddy with the Cloudflare DNS module"
caddy_log="$out/caddy-build.log"
podman run --rm -v "$stage/caddy:/out:Z" docker.io/library/caddy:2-builder \
  xcaddy build ${CADDY_VERSION:+"$CADDY_VERSION"} --with github.com/caddy-dns/cloudflare --output /out/caddy \
  >"$caddy_log" 2>&1 || die "xcaddy build failed; see $caddy_log"
"$stage/caddy/caddy" list-modules | grep '^dns.providers.cloudflare' >/dev/null || die "the built Caddy lacks dns.providers.cloudflare"

cat >"$stage/RELEASE" <<EOF
id=$id
commit=$commit
built=$(date -u +%Y-%m-%dT%H:%M:%SZ)
caddy=$("$stage/caddy/caddy" version | cut -d' ' -f1)
EOF
chmod -R u=rwX,go=rX "$stage"
tarball="$out/bfs-release-$id.tar.gz"
tar -czf "$tarball" --owner=0 --group=0 -C "$stage" .
log "wrote $tarball ($(du -h "$tarball" | cut -f1))"
log "sha256 $(sha256sum "$tarball" | cut -d' ' -f1)"
log "next: scp $tarball root@bfs-host.netbird.cloud:/root/"
