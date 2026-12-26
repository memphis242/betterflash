#!/usr/bin/env bash
#
# Prove a release tarball on the box's operating system: AlmaLinux 10, its
# Python and its SQLite, in a container.
#
#   server/ci/accept-release.sh <bfs-release-*.tar.gz>
#
# The server starts from the unpacked release as the box starts it, with two
# accounts' registry, behind the release's own Caddy and Caddyfile. A device
# then syncs over HTTPS. Only the certificate differs from the box: Caddy
# signs one itself, because a public one needs a domain.
set -Eeuo pipefail
die() { printf 'accept-release: %s\n' "$*" >&2; exit 1; }
[[ $# == 1 && -f $1 ]] || die "usage: accept-release.sh <bfs-release-*.tar.gz>"
command -v podman >/dev/null || die "podman is not installed"
tarball=$(realpath "$1")
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
podman run --rm --security-opt label=disable --tmpfs /work:exec \
  -v "$tarball:/release.tar.gz:ro" -v "$here/accept-inside.sh:/accept-inside.sh:ro" \
  docker.io/library/almalinux:10 bash /accept-inside.sh \
  || die "the release did not pass (the reason is above)"
