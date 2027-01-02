#!/usr/bin/env bash
#
# The part of rehearse-deploy.sh that runs inside the container.
set -Eeuo pipefail
export BFS_DEPLOY_ORIGIN=file:///origin.git BFS_RECORDED=rehearsal
export PATH=/stand-ins:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin
readonly LOG=/root/rehearsal.log
cleanup() {
  systemctl stop bfs.target bfs-sync caddy 2>/dev/null || true
  swapoff /srv/bfs/swapfile 2>/dev/null || true
  umount -l /srv/bfs 2>/dev/null || true
  cryptsetup close bfs-data 2>/dev/null || true
  [[ -z ${loop:-} ]] || losetup -d "$loop" || true
}
trap cleanup EXIT
trap 'printf "rehearsal: FAILED at line %s: %s\n" "$LINENO" "$BASH_COMMAND"; tail -n 60 "$LOG"; journalctl -u bfs-sync -n 20 --no-pager' ERR

step() { printf 'rehearsal: %s\n' "$*"; }
# deploy <expected exit status> <text the output must hold> <arguments...>
deploy() {
  local wanted=$1 text=$2 status=0
  shift 2
  "${bfs_deploy[@]}" "$@" >"$LOG" 2>&1 || status=$?
  [[ $status == "$wanted" ]] || { printf 'bfs-deploy %s: status %s, expected %s\n' "$*" "$status" "$wanted"; return 1; }
  grep -F -- "$text" "$LOG" >/dev/null || { printf 'bfs-deploy %s: output lacks: %s\n' "$*" "$text"; return 1; }
  printf '  as expected: %s\n' "$(grep -F -- "$text" "$LOG" | tail -n 1 | cut -c1-200)"
}
live_commit() { sed -n 's/^commit=//p' /opt/bfs/current/RELEASE; }
# reports <tag> <commit>: /health names them as what is running
reports() { [[ $(curl -fsS -m 5 http://127.0.0.1:8765/health) == *"\"$1\""*"\"$2\""* ]]; }
serves() { curl -fsS -m 5 http://127.0.0.1:8765/health >/dev/null; }
# sign <tag> <commit> <key> [seconds since the epoch]
sign() {
  GIT_COMMITTER_DATE="@${4:-$(date +%s)} +0000" git -C /root/repo -c gpg.format=ssh -c user.signingkey="$3" \
    tag --sign --message rehearsal "$1" "$2"
  git -C /root/repo push --quiet --force origin "refs/tags/$1"
}
withdraw() { git -C /root/repo push --quiet origin ":refs/tags/$1"; }

step "stand-ins for SELinux, credentials and the NetBird interface"
mkdir /stand-ins
for tool in semanage restorecon; do printf '#!/bin/sh\nexit 0\n' >"/stand-ins/$tool"; chmod 755 "/stand-ins/$tool"; done
# systemd cannot pass credentials to a unit inside a container, so the server
# gets a copy of the registry instead, renewed at every start.
install -d /etc/systemd/system/bfs-sync.service.d
cat >/etc/systemd/system/bfs-sync.service.d/rehearsal.conf <<'UNIT'
[Service]
LoadCredential=
ExecStartPre=+/usr/bin/install -D -m 400 -o bfs -g bfs /srv/bfs/secrets/accounts.json /run/rehearsal/accounts.json
ExecStart=
ExecStart=/usr/bin/python3 -s /opt/bfs/current/server/main.py --listen 127.0.0.1 --port 8765 --accounts-file /run/rehearsal/accounts.json --data-dir /srv/bfs/state
UNIT
ip link add wt0 type dummy
ip address add 100.64.0.1/32 dev wt0
ip link set wt0 up

step "a new box gets the scripts and the operator's key, as in runbook step 8"
cp -R /checkout/deploy/vultr/scripts /root/bfs-setup
ssh-keygen -q -t ed25519 -N '' -f /root/operator
ssh-keygen -q -t ed25519 -N '' -f /root/stranger
install -d /etc/bfs
printf 'deploy namespaces="git" %s\n' "$(cut -d' ' -f1,2 /root/operator.pub)" >/etc/bfs/deploy-signers
bfs_deploy=(/root/bfs-setup/bfs-deploy)
dnf -y -q install git-core >"$LOG" 2>&1
git config --global user.name rehearsal
git config --global user.email rehearsal@example.invalid
git config --global --add safe.directory '*'
git clone --quiet file:///origin.git /root/repo
first=$(git -C /root/repo rev-parse HEAD)

deploy 1 "has no deploy tag"
step "tags that must not be trusted"
git -C /root/repo tag deploy-unsigned "$first"
git -C /root/repo push --quiet origin refs/tags/deploy-unsigned
deploy 1 "is not a signed tag"
withdraw deploy-unsigned
sign deploy-stranger "$first" /root/stranger.pub
deploy 1 "has no valid signature"
withdraw deploy-stranger
sign deploy-1 "$first" /root/operator.pub
git -C /root/repo push --quiet origin deploy-1:refs/tags/deploy-renamed
deploy 1 "carries a signature for the name deploy-1"
withdraw deploy-renamed

step "a commit without a successful CI run"
git -C /root/repo commit --quiet --allow-empty -m "Never seen by CI"
sign deploy-no-ci HEAD /root/operator.pub "$(( $(date +%s) + 5 ))"
deploy 1 "has no successful CI run"
withdraw deploy-no-ci

step "first run: builds the release and sets up the host"
deploy 0 "a run would build this commit" --without-ci --check
deploy 0 "Next: runbook step 9" --without-ci
bfs_deploy=(bfs-deploy)
systemctl is-enabled bfs-deploy.timer >/dev/null
# The timer never makes the first installation.
deploy 0 "no release is installed yet" --scheduled

step "the encrypted volume and the secrets, as in runbook steps 9 and 11"
truncate -s 5G /opt/volume.img
loop=$(losetup --find --show /opt/volume.img)
printf 'rehearsal' | cryptsetup luksFormat --batch-mode --type luks2 --pbkdf pbkdf2 "$loop" -
printf 'rehearsal' | cryptsetup open "$loop" bfs-data -
mkfs.ext4 -q /dev/mapper/bfs-data
printf 'BFS_HOSTNAME=sync.rehearsal.invalid\nBFS_BIND_IP=100.64.0.1\nBFS_LUKS_DEVICE=%s\n' "$loop" >/etc/bfs/host.env
bfs-unlock --no-start >"$LOG" 2>&1
/opt/bfs/builds/unpacked/deploy/scripts/bootstrap.sh volume >"$LOG" 2>&1
deploy 1 "caddy.env is not written yet" --without-ci
(umask 077; printf 'PORKBUN_API_KEY=pk1_x\nPORKBUN_API_SECRET_KEY=sk1_x\n' >/srv/bfs/secrets/caddy.env)

step "second run: installs what the first one built"
# Without a public certificate the closing health checks cannot pass.
deploy 1 "deploy-1 is live and answers on this box" --without-ci
grep "using the release built from this commit" "$LOG" >/dev/null
[[ $(live_commit) == "$first" ]]
serves
reports deploy-1 "$first"
bfs-account create main >/dev/null
bfs-account add-device main pc >/dev/null
deploy 0 "nothing new" --without-ci
deploy 0 "nothing new" --scheduled

step "an upgrade takes the unchanged Caddy from the live release"
git -C /root/repo commit --quiet --allow-empty -m "Second release"
second=$(git -C /root/repo rev-parse HEAD)
sign deploy-2 "$second" /root/operator.pub
deploy 1 "deploy-2 is live and answers on this box" --without-ci
grep "is unchanged; taking it from" "$LOG" >/dev/null
[[ $(live_commit) == "$second" ]]
serves
reports deploy-2 "$second"

sign deploy-2-again "$second" /root/operator.pub "$(( $(date +%s) + 2 ))"
deploy 0 "is already live"

step "a release that starts but does not serve is rolled back"
sed -i 's/^def serve(.*/&\n    raise OSError("broken on purpose")/' /root/repo/server/main.py
git -C /root/repo commit --quiet -am "Broken release"
sign deploy-3 HEAD /root/operator.pub "$(( $(date +%s) + 5 ))"
deploy 1 "is live again and answers on this box" --without-ci
[[ $(live_commit) == "$second" ]]
serves
deploy 0 "nothing new" --without-ci

step "an older tag, offered again under a new name, is not a way back"
withdraw deploy-3
withdraw deploy-2
withdraw deploy-2-again
sign deploy-old "$first" /root/operator.pub "$(( $(date +%s) - 86400 ))"
deploy 0 "nothing new" --without-ci
[[ $(live_commit) == "$second" ]]

step "a locked box is left alone"
sign deploy-4 "$first" /root/operator.pub "$(( $(date +%s) + 10 ))"
bfs-lock >"$LOG" 2>&1
deploy 1 "the encrypted volume is locked" --without-ci
step "passed"
