#!/usr/bin/env bash
#
# Idempotent host setup for BetterFlash sync on AlmaLinux 10. Run as root from an
# unpacked release tarball (build-release.sh), which carries this deploy/
# directory and the Caddy binary:
#
#   deploy/scripts/bootstrap.sh host     packages, firewall, sshd, users,
#                                         directories, scripts, units, Caddy,
#                                         SELinux labels, updates, core dumps.
#                                         Restarts bfs-sync once if the service
#                                         account's home has to change.
#   deploy/scripts/bootstrap.sh volume   directories, labels and swap on the
#                                         unlocked LUKS volume (after bfs-unlock
#                                         --no-start, or the first luksFormat)
#
# Safe to rerun at any time; every deploy reruns `host` so the box's scripts
# and units always match the release. It never formats a disk, never touches
# secrets, and never overwrites host.env,
# healthchecks.env or limits.conf once they exist.
#
# Each stage is announced before it starts, so a run that stops says where,
# and the remedy is always the same: fix what the message names and run the
# same command again.
set -Eeuo pipefail
BFS_JOB=bootstrap
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
readonly DEPLOY_DIR=${here%/scripts}
readonly BUNDLE_DIR=${DEPLOY_DIR%/deploy}
# shellcheck source=lib/common.sh
. "$here/lib/common.sh"
bfs_record_session "$@"

readonly HOSTNAME_WANTED=bfs-host
readonly SWAP_MB=2048
readonly TIMERS=(bfs-health.timer bfs-backup.timer bfs-backup-verify.timer bfs-restore-drill.timer bfs-cert-check.timer bfs-update-check.timer bfs-deploy.timer)
readonly SSHD_DROPIN=/etc/ssh/sshd_config.d/00-bfs.conf
# Exists from the moment a file Caddy runs on is about to be replaced until
# Caddy has been restarted on it, so a run that stops in between still
# restarts Caddy when it is rerun. A reboot clears it and starts Caddy afresh.
readonly CADDY_RESTART=/run/bfs-caddy-restart

# Sync is stopped for a moment when the service account's home changes; it is
# started again however this script ends.
trap bfs_resume_sync EXIT

# Announce a stage and remember it for the message of an unexpected failure.
stage() {
  bfs_log "$1"
  bfs_fail_hint="It stopped while it was at: $1. Every stage is safe to repeat: fix what that message names and run $0 ${command_name} again."
}

check_os() {
  # shellcheck source=/dev/null
  . /etc/os-release
  [[ ${ID:-} == almalinux && ${VERSION_ID:-} == 10* ]] \
    || bfs_die "this script targets AlmaLinux 10; found ${PRETTY_NAME:-unknown}. Adjust it before using another OS."
  local selinux
  selinux=$(getenforce 2>/dev/null) || selinux="not installed (no getenforce)"
  [[ $selinux == Enforcing ]] \
    || bfs_warn "SELinux is $selinux, not Enforcing. Set SELINUX=enforcing in /etc/selinux/config, touch /.autorelabel and reboot before going on."
}

install_packages() {
  local why="dnf could not install packages (its message is above). Usual causes: no route out of the box (curl -sI https://repo.almalinux.org), a mirror that is briefly out of step (dnf clean metadata, then retry), or another dnf at work (dnf-automatic runs each morning; wait for it). Then run this again."
  dnf -y -q install epel-release || bfs_die "$why"
  # The server runs on the system Python. Its Pillow comes inside the release,
  # not from a repository: EPEL, which is here for restic, does not update its
  # Pillow package.
  # git, podman and pip are what bfs-deploy builds a release with.
  # curl is deliberately absent: the image ships curl-minimal, which conflicts.
  dnf -y -q install firewalld cryptsetup sqlite restic python3 openssl tar \
    policycoreutils-python-utils dnf-automatic dnf-plugins-core util-linux \
    git-core podman python3-pip || bfs_die "$why"
}

setup_hostname() {
  if [[ $(hostnamectl --static) != "$HOSTNAME_WANTED" ]]; then
    hostnamectl set-hostname "$HOSTNAME_WANTED"
    bfs_warn "hostname set to $HOSTNAME_WANTED. It names the NetBird peer and the restic snapshot group; keep it on any replacement box."
  fi
}

setup_firewall() {
  systemctl enable --now firewalld
  # The NetBird client puts its interface in the trusted zone each time it
  # starts, so wt0 is bound there permanently as well and has one zone whatever
  # ran last. A policy ahead of that zone then admits SSH and HTTPS from the
  # VPN and rejects the rest, so another peer reaches no other port of the box.
  firewall-cmd -q --permanent --zone=trusted --query-interface=wt0 \
    || firewall-cmd -q --permanent --zone=trusted --change-interface=wt0
  # Built from nothing on every run, so it holds exactly what is written here.
  # Nothing takes effect before the reload below. The target comes last: a run
  # that stops partway leaves a policy that rejects nothing, which the check
  # below and bfs-health report, and never one that rejects SSH.
  firewall-cmd -q --permanent --delete-policy="$BFS_VPN_POLICY" 2>/dev/null || true
  firewall-cmd -q --permanent --new-policy="$BFS_VPN_POLICY"
  local option
  for option in --add-ingress-zone=trusted --add-egress-zone=HOST --set-priority=-100 \
    --add-service=ssh --add-service=https --set-target=REJECT; do
    firewall-cmd -q --permanent --policy="$BFS_VPN_POLICY" "$option"
  done
  [[ $(firewall-cmd --get-default-zone) == drop ]] || firewall-cmd -q --set-default-zone=drop
  # An interface bound explicitly to another zone (e.g. public by the image's
  # NetworkManager profile) would bypass the default zone; move it.
  local zone ifaces iface
  while read -r zone; do
    [[ -z $zone || $zone == drop || $zone == trusted ]] && continue
    ifaces=$(firewall-cmd --permanent --zone="$zone" --list-interfaces)
    for iface in $ifaces; do
      firewall-cmd -q --permanent --zone=drop --change-interface="$iface"
      bfs_log "moved $iface from zone $zone to drop"
    done
  done < <(firewall-cmd --permanent --get-zones | tr ' ' '\n')
  firewall-cmd -q --reload
  local problems active
  problems=$(bfs_firewall_problems)
  [[ -z $problems ]] || bfs_die "the firewall is not as intended after setup: ${problems//$'\n'/; }. Undo any firewalld change made by hand (firewall-cmd --list-all-zones; firewall-cmd --list-all-policies), then run this again: it rebuilds the policy from nothing."
  active=$(firewall-cmd --get-active-zones)
  grep '^trusted' <<<"$active" >/dev/null || bfs_warn "wt0 is not active in zone trusted yet (is NetBird up? netbird status)"
  bfs_log "firewalld active zones: $(tr '\n' ' ' <<<"$active")"
}

setup_sshd() {
  # sshd keeps the first value it reads for a keyword, and reads the drop-in
  # directory in name order, so this file sorts ahead of the image's and
  # cloud-init's own.
  install -m 600 /dev/stdin "$SSHD_DROPIN" <<'EOF'
# Keys only. The box has no public inbound port; SSH arrives over NetBird.
PasswordAuthentication no
KbdInteractiveAuthentication no
PermitRootLogin prohibit-password
EOF
  rm -f /etc/ssh/sshd_config.d/10-bfs.conf
  sshd -t || bfs_die "sshd -t rejects the configuration; fix /etc/ssh/sshd_config.d/ before reloading"
  # Parsing is not proof that these values won; ask sshd which ones it would
  # apply to a root login.
  local effective setting
  effective=$(sshd -T -C user=root,host=localhost,addr=127.0.0.1) \
    || bfs_die "sshd -T cannot print the effective configuration; fix /etc/ssh/sshd_config.d/ before reloading"
  for setting in 'passwordauthentication no' 'kbdinteractiveauthentication no' 'permitrootlogin without-password'; do
    grep -x "$setting" <<<"$effective" >/dev/null \
      || bfs_die "sshd would not apply '$setting': another file in /etc/ssh/sshd_config or /etc/ssh/sshd_config.d overrides $SSHD_DROPIN. Find it with: grep -ri '${setting%% *}' /etc/ssh/sshd_config /etc/ssh/sshd_config.d"
  done
  systemctl reload sshd
}

harden_host() {
  install -d /etc/systemd/coredump.conf.d
  printf '[Coredump]\nStorage=none\nProcessSizeMax=0\n' >/etc/systemd/coredump.conf.d/bfs.conf
  install -d /etc/sysctl.d
  # legacy_tiocsti=0: a process that shares root's terminal (a release script
  # run as the service account) cannot type into root's shell.
  printf 'fs.suid_dumpable = 0\nvm.swappiness = 10\ndev.tty.legacy_tiocsti = 0\n' >/etc/sysctl.d/90-bfs.conf
  sysctl -q -p /etc/sysctl.d/90-bfs.conf
  if rpm -q abrt >/dev/null 2>&1; then
    systemctl disable --now abrtd abrt-journal-core 2>/dev/null || true
    bfs_warn "abrt was installed; its services are now disabled"
  fi
  install -d /etc/systemd/journald.conf.d
  # persistent: the default keeps the journal in memory, and loses it at a
  # reboot, unless /var/log/journal exists. The flush moves what is in memory.
  printf '[Journal]\nStorage=persistent\nSystemMaxUse=500M\n' >/etc/systemd/journald.conf.d/bfs.conf
  systemctl restart systemd-journald
  journalctl --flush

  # Security updates daily, never an automatic reboot: a reboot locks the
  # volume and takes sync down until someone unlocks it. Only updates that
  # carry a security advisory are installed; bfs-update-check reports the
  # rest, and the restarts and reboots that updates wait for.
  local conf=/etc/dnf/automatic.conf
  sed -i -E 's/^upgrade_type *=.*/upgrade_type = security/; s/^apply_updates *=.*/apply_updates = yes/; s/^reboot *=.*/reboot = never/' "$conf"
  if ! grep -q '^upgrade_type = security' "$conf" || ! grep -q '^apply_updates = yes' "$conf"; then
    bfs_die "could not set upgrade_type/apply_updates in $conf; edit it by hand"
  fi
  grep -q '^reboot = never' "$conf" || bfs_warn "$conf has no 'reboot =' line; dnf-automatic's default is never, but check"
  systemctl enable --now dnf-automatic.timer
}

# The service account's home is a path that never exists. Python and other
# tools read startup files from the home directory, and the server can write
# to its state directory, so a home there would let a compromised server plant
# code that later runs outside its sandbox.
setup_service_home() {
  local home
  home=$(getent passwd "$BFS_USER" | cut -d: -f6)
  [[ $home != "$BFS_HOME" ]] || return 0
  # usermod refuses to change an account that has running processes, so sync
  # stops for a moment, and no backup, deploy or account change may run as
  # that account meanwhile. The lock is on the volume.
  if bfs_is_unlocked; then
    bfs_lock_maintenance
  fi
  bfs_pause_sync
  usermod --home "$BFS_HOME" "$BFS_USER" \
    || bfs_die "could not change the home of $BFS_USER from $home to $BFS_HOME (message above). See what still runs as it: pgrep -u $BFS_USER -a"
  bfs_log "home of $BFS_USER changed from $home to $BFS_HOME"
  bfs_resume_sync || bfs_die "bfs-sync did not come back after its account's home changed: journalctl -u bfs-sync -n 50"
}

setup_users_and_dirs() {
  if getent passwd "$BFS_USER" >/dev/null; then
    setup_service_home
  else
    useradd --system --home-dir "$BFS_HOME" --no-create-home --shell /usr/sbin/nologin "$BFS_USER"
  fi
  [[ ! -e $BFS_HOME ]] || bfs_die "$BFS_HOME exists; it is the service account's home and must not. Remove it and rerun."
  getent passwd caddy >/dev/null \
    || useradd --system --home-dir /var/lib/caddy --no-create-home --shell /usr/sbin/nologin caddy
  install -d -m 750 -o root -g "$BFS_USER" /etc/bfs
  install -d -m 755 /opt/bfs "$BFS_RELEASES" /etc/caddy
  # Root-owned while the volume is locked: anything that tries to write under
  # /srv/bfs then fails instead of creating an unencrypted copy on the boot disk.
  install -d -m 755 -o root -g root "$BFS_MOUNT"
}

install_files() {
  install -d -m 755 /usr/local/lib/bfs
  install -m 644 "$DEPLOY_DIR/scripts/lib/common.sh" /usr/local/lib/bfs/common.sh
  local f
  for f in "$DEPLOY_DIR"/scripts/bfs-*; do
    install -m 755 "$f" "/usr/local/sbin/$(basename "$f")"
  done
  # A running Caddy keeps its old binary and configuration until it is
  # restarted, so the need for one is written down before anything changes.
  local caddy_src="$BUNDLE_DIR/caddy/caddy"
  if ! cmp -s "$DEPLOY_DIR/caddy/Caddyfile" /etc/caddy/Caddyfile \
    || ! cmp -s "$DEPLOY_DIR/systemd/caddy.service" /etc/systemd/system/caddy.service \
    || { [[ -x $caddy_src ]] && ! cmp -s "$caddy_src" /usr/local/bin/caddy; }; then
    : >"$CADDY_RESTART"
  fi
  for f in "$DEPLOY_DIR"/systemd/*; do
    install -m 644 "$f" "/etc/systemd/system/$(basename "$f")"
  done
  install -m 644 "$DEPLOY_DIR/caddy/Caddyfile" /etc/caddy/Caddyfile
  if [[ ! -f /etc/bfs/limits.conf ]]; then
    install -m 644 "$DEPLOY_DIR/env/limits.conf" /etc/bfs/limits.conf
  elif ! cmp -s "$DEPLOY_DIR/env/limits.conf" /etc/bfs/limits.conf; then
    bfs_warn "/etc/bfs/limits.conf differs from this release's; review: diff $DEPLOY_DIR/env/limits.conf /etc/bfs/limits.conf"
  fi
  if [[ ! -f $BFS_HOST_ENV ]]; then
    install -m 644 "$DEPLOY_DIR/env/host.env.example" "$BFS_HOST_ENV"
    bfs_warn "created $BFS_HOST_ENV from the example; edit BFS_HOSTNAME, BFS_BIND_IP and BFS_LUKS_DEVICE (runbook step 9)"
  else
    # Read in a subshell: nothing here needs the values.
    local gaps
    gaps=$(bfs_source_env "$BFS_HOST_ENV" && bfs_host_env_gaps) || true
    [[ -z $gaps ]] || bfs_warn "$BFS_HOST_ENV leaves $(tr '\n' ' ' <<<"$gaps")unset or at its example value, so the volume cannot be unlocked or the proxy started; set it (runbook step 9)"
  fi
  if [[ ! -f $BFS_HC_ENV ]]; then
    install -m 600 "$DEPLOY_DIR/env/healthchecks.env.example" "$BFS_HC_ENV"
    bfs_warn "created $BFS_HC_ENV from the example; paste the seven Healthchecks.io ping URLs (runbook step 11)"
  else
    # A URL left as the example reports nowhere, like a missing one.
    local examples
    examples=$(sed -n 's/^\(HC_[A-Z_]*\)=.*replace-me.*/\1/p' "$BFS_HC_ENV" | tr '\n' ' ')
    [[ -z $examples ]] || bfs_warn "$BFS_HC_ENV still holds the example URL for ${examples}so those jobs report to no dead-man switch. Paste each check's ping URL (runbook step 11)."
    # A job whose ping URL is missing still runs, but alerts nobody.
    local key
    while IFS='=' read -r key _; do
      grep "^$key=" "$BFS_HC_ENV" >/dev/null \
        || bfs_warn "$BFS_HC_ENV has no $key, so its job reports to no dead-man switch. Create the check (runbook section 3) and add the line."
    done < <(grep '^HC_[A-Z_]*=' "$DEPLOY_DIR/env/healthchecks.env.example")
  fi

  if [[ -x $caddy_src ]]; then
    if ! cmp -s "$caddy_src" /usr/local/bin/caddy; then
      install -m 755 "$caddy_src" /usr/local/bin/caddy
      bfs_log "installed $(/usr/local/bin/caddy version | cut -d' ' -f1) to /usr/local/bin/caddy"
    fi
  else
    [[ -x /usr/local/bin/caddy ]] || bfs_die "no Caddy binary at $caddy_src and none installed; build the release with server/deploy/vultr/scripts/build-release.sh"
  fi
  /usr/local/bin/caddy list-modules | grep '^dns.providers.porkbun' >/dev/null \
    || bfs_die "/usr/local/bin/caddy has no dns.providers.porkbun module; rebuild it with build-release.sh"
}

setup_selinux() {
  # The swapfile needs swapfile_t or swapon fails with a bare "permission
  # denied". systemd itself reads the account registry and caddy.env for the
  # services, and the policy does not let it read files under /srv (var_t), so
  # the secrets carry the label of /etc; owner and mode keep them root-only.
  # Everything else runs under the default labels (/opt/bfs is bin_t and usr_t;
  # services run as unconfined_service_t inside their systemd sandboxes).
  semanage fcontext -l | grep '^/srv/bfs/swapfile ' >/dev/null \
    || semanage fcontext -a -t swapfile_t /srv/bfs/swapfile
  semanage fcontext -l | grep -F '/srv/bfs/secrets(/.*)? ' >/dev/null \
    || semanage fcontext -a -t etc_t '/srv/bfs/secrets(/.*)?'
  # On a new box the volume does not exist yet; bootstrap.sh volume labels it.
  if bfs_is_unlocked && [[ -d $BFS_SECRETS_DIR ]]; then restorecon -RF "$BFS_SECRETS_DIR"; fi
  restorecon -F /usr/local/bin/caddy
  restorecon -RF /etc/caddy /opt/bfs
}

enable_units() {
  systemctl daemon-reload
  local t
  for t in "${TIMERS[@]}"; do systemctl enable --now "$t" >/dev/null; done
  # Started only by bfs-unlock (bfs.target), never at boot.
  systemctl disable caddy.service bfs-sync.service >/dev/null 2>&1 || true
  if [[ -e $CADDY_RESTART ]]; then
    if systemctl is-active --quiet caddy; then
      # Caddy's verdict is kept, and shown only when it is a refusal: it
      # names the line at fault, and holds no credential.
      local verdict
      verdict=$(
        bfs_source_env "$BFS_HOST_ENV"
        bfs_source_env "$BFS_SECRETS_DIR/caddy.env"
        /usr/local/bin/caddy validate --config /etc/caddy/Caddyfile --adapter caddyfile 2>&1
      ) || {
        tail -n 15 <<<"$verdict" >&2
        bfs_die "the new Caddy configuration does not validate (Caddy's reason is above), so the running Caddy was left alone and keeps serving. It would fail at the next restart. If the reason names a value from $BFS_HOST_ENV or caddy.env, correct that file; then run this again."
      }
      systemctl restart caddy \
        || bfs_die "Caddy did not restart on the new binary or configuration, so sync is unreachable: journalctl -u caddy -n 50. When it is fixed, run this again."
      bfs_log "restarted caddy on the new binary or configuration"
    fi
    # A Caddy that is not running starts on the new files.
    rm -f "$CADDY_RESTART"
  fi
}

cmd_host() {
  bfs_require_root
  stage "checking the operating system"
  check_os
  stage "installing packages (a few silent minutes on a new box)"
  install_packages
  setup_hostname
  stage "building the firewall"
  setup_firewall
  stage "restricting SSH to keys"
  setup_sshd
  stage "hardening the host and scheduling security updates"
  harden_host
  stage "creating the service accounts and directories"
  setup_users_and_dirs
  stage "installing the commands, units and Caddy from this release"
  install_files
  stage "setting SELinux labels"
  setup_selinux
  stage "enabling the timers and restarting Caddy if its files changed"
  enable_units
  rpm -q netbird >/dev/null 2>&1 || bfs_warn "netbird is not installed; cloud-init should have installed it (runbook step 6)"
  bfs_log "host ready. Sessions of every bfs command are kept in the journal: bfs-log"
}

cmd_volume() {
  bfs_require_root
  bfs_require_unlocked
  stage "preparing the directories on the volume"
  install -d -m 755 -o root -g root "$BFS_MOUNT"
  install -d -m 700 -o "$BFS_USER" -g "$BFS_USER" "$BFS_STATE"
  install -d -m 700 -o root -g root "$BFS_SECRETS_DIR" "$RESTIC_CACHE_DIR"
  install -d -m 700 -o caddy -g caddy /srv/bfs/caddy
  install -d -m 710 -o root -g "$BFS_USER" "$BFS_BACKUP_DIR"
  install -d -m 711 -o root -g root "$BFS_RESTORE_DIR"

  if [[ ! -f $BFS_SWAPFILE ]]; then
    stage "writing the $SWAP_MB MiB swap file (about a minute)"
    # dd, not fallocate: swapon rejects a file with unwritten extents. On the
    # encrypted volume because swapped pages are process memory verbatim.
    dd if=/dev/zero of="$BFS_SWAPFILE.partial" bs=1M count="$SWAP_MB" status=none
    chmod 600 "$BFS_SWAPFILE.partial"
    mv "$BFS_SWAPFILE.partial" "$BFS_SWAPFILE"
    restorecon "$BFS_SWAPFILE"
    mkswap -q "$BFS_SWAPFILE"
  fi
  # An empty registry lets the server start before the first account exists.
  # With account data present, a missing registry is a loss to restore.
  if [[ ! -f $BFS_REGISTRY ]]; then
    if [[ -n $(find "$BFS_STATE" -mindepth 1 -maxdepth 1 -type d ! -name logs ! -name tmp -print -quit) ]]; then
      bfs_warn "$BFS_REGISTRY is missing but $BFS_STATE holds accounts; restore the registry from the latest backup before starting sync"
    else
      install -m 600 /dev/stdin "$BFS_REGISTRY" <<<'{"accounts": []}'
    fi
  fi
  stage "setting SELinux labels and turning swap on"
  restorecon -RF "$BFS_MOUNT"
  swapon --show=NAME --noheadings | grep -x "$BFS_SWAPFILE" >/dev/null || swapon "$BFS_SWAPFILE" \
    || bfs_die "swapon $BFS_SWAPFILE failed (its message is above). \"Permission denied\" is SELinux: see the denial with ausearch -m AVC -ts recent, and the label with ls -Z $BFS_SWAPFILE (it must be swapfile_t). A damaged file is rebuilt by removing it and running this again."

  local f missing=()
  for f in caddy.env backup.env restic-password; do
    [[ -f $BFS_SECRETS_DIR/$f ]] || missing+=("$f")
  done
  (( ${#missing[@]} == 0 )) || bfs_warn "secrets still to write in $BFS_SECRETS_DIR: ${missing[*]} (runbook step 11)"
  bfs_log "volume ready: $(df -h --output=size,avail "$BFS_MOUNT" | tail -1 | tr -s ' ')"
}

readonly command_name=${1:-}
case $command_name in
  host) cmd_host ;;
  volume) cmd_volume ;;
  *) bfs_die "usage: bootstrap.sh host|volume" ;;
esac
