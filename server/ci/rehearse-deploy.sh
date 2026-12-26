#!/usr/bin/env bash
#
# Rehearse bfs-deploy from an empty box to an upgrade and a rollback, in an
# AlmaLinux 10 container that runs systemd.
#
#   server/ci/rehearse-deploy.sh     as root: it needs loop devices and LUKS
#
# Meant for a disposable machine such as a GitHub runner. The container is
# privileged, so do not run it on a workstation you care about.
#
# Real here: the build of the release, bootstrap.sh, firewalld, the LUKS
# volume, the systemd units, tag signatures. Stand-ins: the repository is a
# local copy, the NetBird interface is a dummy one, the server reads its
# registry from a file, SELinux is absent, and no public certificate can be had, so the closing health checks report the proxy.
set -Eeuo pipefail
die() { printf 'rehearse-deploy: %s\n' "$*" >&2; exit 1; }
[[ $EUID == 0 ]] || die "run as root on a disposable machine"
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
work=$(mktemp -d)
cleanup() {
  podman rm --force --volumes bfs-rehearsal >/dev/null 2>&1 || true
  rm -rf -- "$work"
}
trap cleanup EXIT
# A repository with one commit, which holds what HEAD holds: the checkout in CI
# has no history, and git does not push between such repositories freely.
mkdir "$work/seed"
git -c safe.directory="$PWD" archive HEAD | tar -x -C "$work/seed"
git -C "$work/seed" init --quiet --initial-branch=main
git -C "$work/seed" add --all --force
git -C "$work/seed" -c user.name=rehearsal -c user.email=rehearsal@example.invalid commit --quiet -m "Rehearsal"
git clone --quiet --bare --no-local "$work/seed" "$work/origin.git"
podman build --quiet --tag bfs-rehearsal - >/dev/null <<'IMAGE'
FROM docker.io/library/almalinux:10
RUN dnf -y -q install systemd openssh-server openssh-clients iproute hostname procps-ng cryptsetup e2fsprogs firewalld dnf-plugins-core \
 && ssh-keygen -A && systemctl enable sshd firewalld && systemctl mask systemd-udevd.service
RUN echo bfs-host >/etc/hostname
CMD ["/sbin/init"]
IMAGE
podman run --detach --name bfs-rehearsal --hostname bfs-host --privileged --systemd=always \
  --volume /dev:/dev --volume /var/lib/containers --volume /opt \
  --volume "$work/origin.git:/origin.git" --volume "$PWD/server:/checkout:ro" bfs-rehearsal >/dev/null
for _ in $(seq 1 60); do
  state=$(podman exec bfs-rehearsal systemctl is-system-running 2>/dev/null) || true
  [[ $state == running || $state == degraded ]] && break
  sleep 1
done
podman exec bfs-rehearsal bash /checkout/ci/rehearse-inside.sh
