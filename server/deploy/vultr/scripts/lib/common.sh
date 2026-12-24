# shellcheck shell=bash
#
# Shared helpers for the bfs host scripts. bootstrap.sh installs this file as
# /usr/local/lib/bfs/common.sh and every bfs-* script sources it. It defines
# the host layout in one place, so a path changed here changes everywhere.
#
# Callers set BFS_JOB (the name used in messages and in the journal) before
# sourcing this file, and run under `set -Eeuo pipefail`.

# ---- Layout (docs/sync-deploy-vultr.md, section 2) -----------------------
# Constants used by the scripts that source this file, not by it.
# shellcheck disable=SC2034
readonly BFS_MOUNT=/srv/bfs                  # LUKS volume mount point
readonly BFS_STATE=/srv/bfs/state            # one directory per account UUID, logs/ and tmp/
readonly BFS_SQLITE_TMP=/srv/bfs/state/tmp   # SQLite temporary files (SQLITE_TMPDIR)
readonly BFS_SECRETS_DIR=/srv/bfs/secrets    # root-only registry and env files
readonly BFS_REGISTRY=/srv/bfs/secrets/accounts.json
readonly BFS_BACKUP_DIR=/srv/bfs/backup      # local snapshots (nightly, pre-deploy)
readonly BFS_RESTORE_DIR=/srv/bfs/restore    # restore drill and manual restores
readonly BFS_SWAPFILE=/srv/bfs/swapfile
readonly BFS_HOST_ENV=/etc/bfs/host.env      # BFS_HOSTNAME, BFS_BIND_IP, BFS_LUKS_DEVICE
readonly BFS_HC_ENV=/etc/bfs/healthchecks.env
readonly BFS_RELEASES=/opt/bfs/releases
readonly BFS_CURRENT=/opt/bfs/current        # symlink to the live release
readonly BFS_USER=bfs
readonly BFS_HOME=/nonexistent               # the service account's home: never created
readonly BFS_VPN_POLICY=bfs-vpn              # firewalld policy for what the VPN may reach
readonly BFS_MAPPER=bfs-data                 # /dev/mapper/bfs-data
readonly BFS_SYNC_URL=http://127.0.0.1:8765
readonly BFS_PYTHON=/usr/bin/python3

# restic keeps its cache on the encrypted volume: it holds repository
# metadata, and the boot disk is not encrypted.
export RESTIC_CACHE_DIR=/srv/bfs/restic-cache

: "${BFS_JOB:?set BFS_JOB before sourcing common.sh}"
bfs_fail_reason=""
bfs_ok_summary=""
# What to do after a failure that no message anticipated. A script sets it as
# it goes, to say what state it would leave behind if it stopped right there.
bfs_fail_hint=""
_bfs_hc_url=""

bfs_log() { printf '%s: %s\n' "$BFS_JOB" "$*"; }
bfs_warn() { printf '%s: warning: %s\n' "$BFS_JOB" "$*" >&2; }

# Record the reason, print it, and exit non-zero. The reason is also what the
# Healthchecks.io failure ping carries, so write it as what failed, why, and
# what to do next.
bfs_die() {
  bfs_fail_reason="$*"
  printf '%s: %s\n' "$BFS_JOB" "$*" >&2
  exit 1
}

# Name the command that failed when `set -e` ends the script, instead of
# leaving only a bare exit status behind, and say what to do about it. Only
# the script's own shell speaks: a failure inside $(...) or ( ... ) either
# ends the script through the command that holds it, which is then the one
# named, or was allowed for and ends nothing.
_bfs_on_err() {
  local status=$? line=$1 cmd=$2
  (( BASH_SUBSHELL == 0 )) || return 0
  if [[ -z $bfs_fail_reason ]]; then
    bfs_fail_reason="stopped at line $line, where this command failed with status $status: $cmd. That command's own message is the line before this one.${bfs_fail_hint:+ $bfs_fail_hint}"
    printf '%s: %s\n' "$BFS_JOB" "$bfs_fail_reason" >&2
  fi
}
trap '_bfs_on_err "$LINENO" "$BASH_COMMAND"' ERR

# Keep what a run at a terminal prints in the journal as well, under the job's
# name, so the session can be read again later: bfs-log. Call it right after
# sourcing this file, with the script's arguments.
#
# The script runs once more as a child whose two output streams pass, merged
# and in order, through tee: one copy to this terminal, one to the journal.
# Input still comes from the terminal, so prompts work. A passphrase is never
# typed into the recorded stream, and no recorded script prints a secret.
#
# Nothing is done for a run that systemd started, which is in the journal
# already, or for a bfs command started by another, which is part of that
# one's record.
bfs_record_session() {
  [[ -z ${BFS_RECORDED:-} && -z ${JOURNAL_STREAM:-} ]] || return 0
  if [[ ! -S /run/systemd/journal/stdout ]] || ! command -v systemd-cat >/dev/null; then
    bfs_warn "the journal is not available, so this run is not recorded"
    return 0
  fi
  local since status who
  since=$(date '+%F %T')
  who="${SUDO_USER:-$(id -un)}${SSH_CONNECTION:+ from ${SSH_CONNECTION%% *}}"
  # The script decides its own exit status; the trap and errexit of this
  # outer shell must not turn it into a second message. On Ctrl-C, or when
  # the terminal goes away, this shell waits for the script to end and then
  # closes the record.
  trap - ERR
  trap : INT HUP
  set +e
  printf 'started by %s: %s\n' "$who" "$0${*:+ $*}" | systemd-cat -t "$BFS_JOB"
  # Through bash by name: a script started as `bash bootstrap.sh` has no
  # slash in $0, and would otherwise be looked for on PATH.
  BFS_RECORDED=$BFS_JOB "$BASH" -- "$0" "$@" 2>&1 | {
    # Ctrl-C and a dropped connection end the script, not its record.
    trap '' INT HUP QUIT TERM
    # tee writes to the terminal through the descriptor it inherits, and to
    # the journal through a pipe. -p: a journal that stops reading never
    # stops what the terminal shows.
    tee -p /dev/fd/4 4>&1 >&3 | systemd-cat -t "$BFS_JOB"
  } 3>&1
  status=${PIPESTATUS[0]}
  printf 'finished with status %s\n' "$status" | systemd-cat -t "$BFS_JOB"
  if (( status != 0 )); then
    printf '%s: this run is recorded. Read it again with: bfs-log %s --since "%s"\n' \
      "$BFS_JOB" "${BFS_JOB#bfs-}" "$since" >&2
  fi
  exit "$status"
}

bfs_require_root() {
  [[ $EUID -eq 0 ]] || bfs_die "must run as root; reconnect as root over NetBird and rerun $0"
}

# The volume counts as unlocked only when /srv/bfs is mounted from the LUKS
# mapping. `mountpoint -q` is not enough: inside a sandboxed unit,
# ReadWritePaths=/srv/bfs bind-mounts the bare directory onto itself, which
# makes it a mount point even while the volume is locked.
bfs_is_unlocked() {
  [[ $(findmnt -n -o SOURCE --target "$BFS_MOUNT" 2>/dev/null) == "/dev/mapper/$BFS_MAPPER" ]] \
    && mountpoint -q "$BFS_MOUNT"
}

bfs_require_unlocked() {
  bfs_is_unlocked || bfs_die "$BFS_MOUNT is not mounted, so the encrypted volume is locked and there is no data or secrets to work with. Unlock it with bfs-unlock (runbook section 5), then rerun."
}

# Print the number of the first line of an environment file that is not a
# comment, blank, or NAME=value. The value is either bare and free of spaces,
# quotes and the characters the shell acts on, or wholly inside one pair of
# quotes with no quote, dollar, backquote or backslash in it. Nothing is
# printed for a file that is sound.
#
# These files hold secrets, are read by the shell here and by systemd in the
# units, and the two disagree about anything but the plain form. A line of
# another form would also be run as a command when the file is sourced, and
# its text, secret included, would end up in an error message and so in the
# journal. So the line is never shown, only counted.
_bfs_env_bad_line() {
  local file=$1 line n=0
  local -r name='[A-Za-z_][A-Za-z0-9_]*'
  local -r bare='[^][:space:]"'"'"'`$;&|()<>\\[*?{}~!#]*'
  local -r quoted='"[^"'"'"'`$\\]*"|'"'"'[^"'"'"'`$\\]*'"'"
  while IFS= read -r line || [[ -n $line ]]; do
    n=$((n + 1))
    [[ $line =~ ^[[:space:]]*(#.*)?$ ]] && continue
    [[ $line =~ ^$name=($bare|$quoted)$ ]] && continue
    printf '%s\n' "$n"
    return 0
  done <"$file"
}

# Source KEY=value lines and export every key. A missing or unreadable file
# is an error that names the file, and one with a line of another form is an
# error that names the line by its number, never by its text.
bfs_source_env() {
  local file=$1 remedy bad
  case $file in
    "$BFS_HOST_ENV") remedy="bootstrap.sh host creates it from an example; set its three values as in runbook step 9" ;;
    "$BFS_SECRETS_DIR/caddy.env") remedy="Write it as in runbook step 11 (owner root, mode 600). After the volume was lost, bfs-restore brings it back (runbook section 7, Restore C)" ;;
    "$BFS_SECRETS_DIR"/*) remedy="Write it as in runbook step 11 (owner root, mode 600)" ;;
    *) remedy="bootstrap.sh host installs it; run that again" ;;
  esac
  [[ -r $file ]] || bfs_die "cannot read $file (missing, or wrong permissions). $remedy."
  bad=$(_bfs_env_bad_line "$file")
  [[ -z $bad ]] || bfs_die "line $bad of $file is not a plain NAME=value: no spaces around the =, and no \$, backquote or backslash in the value. The line is not shown here because it may hold a secret; correct it with an editor."
  set -a
  # shellcheck source=/dev/null
  . "$file"
  set +a
}

# Run a command as the unprivileged service account, with a clean environment.
# setpriv is used rather than su/runuser: it needs no PAM session and works
# inside a sandboxed systemd unit.
bfs_as_service_user() {
  setpriv --reuid="$BFS_USER" --regid="$BFS_USER" --init-groups --reset-env -- "$@"
}

# Load restic's configuration and fail early, naming the missing key, rather
# than letting restic fail later with a generic message.
bfs_load_restic_env() {
  bfs_source_env "$BFS_SECRETS_DIR/backup.env"
  local key
  for key in RESTIC_REPOSITORY RESTIC_PASSWORD_FILE AWS_ACCESS_KEY_ID AWS_SECRET_ACCESS_KEY; do
    [[ -n ${!key:-} ]] || bfs_die "$BFS_SECRETS_DIR/backup.env does not set $key; add it (see server/deploy/vultr/env/backup.env.example)"
    # What env/backup.env.example holds until it is edited.
    [[ ${!key} != *replace-me* && ${!key} != *example-betterflash-backup* ]] \
      || bfs_die "$BFS_SECRETS_DIR/backup.env still holds the example value for $key; put in the bucket's address and the B2 key (runbook step 11)"
  done
  [[ -r $RESTIC_PASSWORD_FILE ]] || bfs_die "RESTIC_PASSWORD_FILE $RESTIC_PASSWORD_FILE is not readable; restore it from the password manager"
  [[ -s $RESTIC_PASSWORD_FILE ]] || bfs_die "RESTIC_PASSWORD_FILE $RESTIC_PASSWORD_FILE is empty; write the restic password from the password manager into it (runbook step 11)"
  install -d -m 700 "$RESTIC_CACHE_DIR"
}

# What usually stops restic, for the message of a job whose restic call failed.
readonly BFS_RESTIC_CAUSES="Usual causes: no route to the storage (curl -sI https://api.backblazeb2.com), a storage key that was deleted or replaced (backup.env), a wrong restic password, or a lock left by an interrupted run. For a lock, once systemctl list-units 'bfs-*' shows no other job running: ( set -a; . $BFS_SECRETS_DIR/backup.env; restic unlock )"

# Print the name of each host.env setting that is unset or still holds the
# value of env/host.env.example, one per line. The example BFS_BIND_IP is a
# valid NetBird address, so it is not judged here: bfs-health compares it with
# the interface.
bfs_host_env_gaps() {
  local key
  for key in BFS_HOSTNAME BFS_BIND_IP BFS_LUKS_DEVICE; do
    [[ -n ${!key:-} ]] || printf '%s\n' "$key"
  done
  [[ ${BFS_HOSTNAME:-} != flashcards.example.com ]] || printf 'BFS_HOSTNAME\n'
  [[ ${BFS_LUKS_DEVICE:-} != */00000000-0000-0000-0000-000000000000 ]] || printf 'BFS_LUKS_DEVICE\n'
}

# Print one line for each reason Caddy cannot find its DNS credentials: the
# variables its Caddyfile reads from the environment must each have a value in
# caddy.env. The file is read in a subshell, so the credentials never enter
# this script's environment.
bfs_caddy_env_problems() {
  local file="$BFS_SECRETS_DIR/caddy.env" name names
  if [[ ! -r $file ]]; then
    printf '%s is missing\n' "$file"
    return 0
  fi
  names=$(_bfs_env_bad_line "$file")
  if [[ -n $names ]]; then
    printf 'line %s of %s is not NAME=value\n' "$names" "$file"
    return 0
  fi
  names=$(grep -o '{env\.[A-Za-z0-9_]*}' /etc/caddy/Caddyfile 2>/dev/null | tr -d '{}' | cut -d. -f2 | sort -u) || true
  for name in $names; do
    (
      set +a
      # shellcheck source=/dev/null
      . "$file" 2>/dev/null
      [[ -n ${!name:-} && ${!name} != replace-me ]]
    ) || printf '%s gives %s no value\n' "$file" "$name"
  done
}

# Report this run to a Healthchecks.io check: /start now, then /<exit status>
# on exit with a one-line reason as the body. The ping URLs live on the boot
# disk (/etc/bfs/healthchecks.env) on purpose, so that a run refused because
# the volume is locked still reports why rather than going silent.
bfs_ping_on_exit() {
  local var=$1 bad
  if [[ -r $BFS_HC_ENV ]]; then
    # A ping URL lets anyone who has it silence or trip the check, so a line
    # that cannot be read is counted, not shown.
    bad=$(_bfs_env_bad_line "$BFS_HC_ENV")
    if [[ -n $bad ]]; then
      bfs_warn "line $bad of $BFS_HC_ENV is not NAME=https://..., so the file was not read and this run reports to no dead-man switch. Correct it with an editor."
    else
      set -a
      # shellcheck source=/dev/null
      . "$BFS_HC_ENV"
      set +a
    fi
  fi
  _bfs_hc_url=${!var:-}
  # BFS_NO_PING=1 runs a job without reporting, for retries whose
  # intermediate failures should not page anyone.
  [[ ${BFS_NO_PING:-0} == 1 ]] && _bfs_hc_url=""
  if [[ $_bfs_hc_url == *replace-me* ]]; then
    # What env/healthchecks.env.example holds until it is edited.
    bfs_warn "$var in $BFS_HC_ENV is still the example URL, so this run reports to no dead-man switch. Paste the check's ping URL (runbook step 11)."
    _bfs_hc_url=""
  elif [[ -z $_bfs_hc_url ]]; then
    [[ ${BFS_NO_PING:-0} == 1 ]] \
      || bfs_warn "$var is not set in $BFS_HC_ENV, so this run reports to no dead-man switch"
  else
    curl -fsS -m 10 --retry 2 -o /dev/null "$_bfs_hc_url/start" \
      || bfs_warn "could not reach the Healthchecks.io check $var (/start); continuing"
  fi
  trap _bfs_ping_exit EXIT
}

# Scripts that need cleanup on exit set BFS_CLEANUP to a function name instead
# of installing their own EXIT trap: a trap that runs cleanup first would
# replace the exit status with cleanup's, turning a failure into a success.
_bfs_ping_exit() {
  local status=$? body
  if [[ -n ${BFS_CLEANUP:-} ]]; then
    "$BFS_CLEANUP" || bfs_warn "cleanup ($BFS_CLEANUP) failed"
  fi
  if [[ -n $_bfs_hc_url ]]; then
    if (( status == 0 )); then
      body=${bfs_ok_summary:-ok}
    else
      body="${bfs_fail_reason:-exited with status $status}. Full log, on the box: bfs-log ${BFS_JOB#bfs-} -n 200"
    fi
    printf '%s\n' "$body" | curl -fsS -m 10 --retry 2 -o /dev/null --data-binary @- \
      "$_bfs_hc_url/$status" \
      || bfs_warn "could not report exit status $status to Healthchecks.io"
  fi
  exit "$status"
}

# Take the maintenance lock, so a backup, a deploy and an account change never
# stop and start the service under each other. Held until the script exits.
# Whoever can open the file can hold the lock, so only root may open it.
bfs_lock_maintenance() {
  local lock="$BFS_BACKUP_DIR/.maintenance.lock"
  [[ -d $BFS_BACKUP_DIR ]] \
    || bfs_die "$BFS_BACKUP_DIR does not exist, so the volume was never prepared. Run the release's deploy/scripts/bootstrap.sh volume (runbook step 9), then rerun."
  exec {_bfs_lock_fd}>>"$lock"
  chown root:root "$lock"
  chmod 600 "$lock"
  flock -n "$_bfs_lock_fd" && return 0
  bfs_log "another bfs job (backup, deploy or account change) is running; waiting up to 10 minutes for it. See which: systemctl list-units 'bfs-*'"
  flock -w 600 "$_bfs_lock_fd" \
    || bfs_die "another bfs job (backup, deploy or account change) has held $BFS_BACKUP_DIR/.maintenance.lock for 10 minutes. See what is running: systemctl list-units 'bfs-*'; then rerun."
}

bfs_wait_sync() {
  local _
  for _ in $(seq 1 60); do
    curl -fsS -m 2 -o /dev/null "$BFS_SYNC_URL/health" 2>/dev/null && return 0
    sleep 1
  done
  return 1
}

# Run every health check once the services have had time to settle, and print
# its report. A proxy that has just started may still be fetching its
# certificate, so the checks are first repeated quietly, without reporting to
# the dead-man switch, for up to about two minutes.
bfs_settled_health() {
  local _
  for _ in $(seq 1 12); do
    BFS_NO_PING=1 bfs-health >/dev/null 2>&1 && break
    sleep 5
  done
  bfs-health
}

# Read one `firewall-cmd --info-zone` or `--info-policy` listing on stdin and
# print a line for each setting that differs from <wants>, a ;-separated list
# of key=value. Rich rules are listed one per line, tab-indented, under their
# heading; any is a difference.
_bfs_firewall_diff() {
  local what=$1 wants=$2
  awk -v what="$what" -v wants="$wants" '
    BEGIN {
      count = split(wants, list, ";")
      for (i = 1; i <= count; i++) {
        eq = index(list[i], "=")
        order[i] = substr(list[i], 1, eq - 1)
        want[order[i]] = substr(list[i], eq + 1)
      }
    }
    NR == 1 { next }
    /^\t/ { rules = rules " [" substr($0, 2) "]"; next }
    {
      colon = index($0, ":")
      key = substr($0, 1, colon - 1)
      value = substr($0, colon + 1)
      gsub(/^ +| +$/, "", key)
      gsub(/^ +| +$/, "", value)
      have[key] = value
    }
    END {
      for (i = 1; i <= count; i++) {
        key = order[i]
        if (!(key in have)) printf "%s reports no %s setting\n", what, key
        else if (have[key] != want[key]) printf "%s has %s \"%s\" instead of \"%s\"\n", what, key, have[key], want[key]
      }
      if (rules != "") printf "%s has rich rules:%s\n", what, rules
    }'
}

# Print one line for each way the host firewall differs from what bootstrap.sh
# sets up, and nothing when it is as intended: firewalld running, every
# interface but the NetBird one in the drop zone, that zone admitting nothing,
# the NetBird interface in the trusted zone whenever it exists, and the VPN
# policy, the only one beside firewalld's own, admitting SSH and HTTPS only.
bfs_firewall_problems() {
  local out zone="" key value
  if ! out=$(firewall-cmd --state 2>&1); then
    printf 'firewalld is not running (%s), so nothing filters what reaches this box: systemctl status firewalld\n' "${out##*$'\n'}"
    return 0
  fi
  if ! out=$(firewall-cmd --get-default-zone 2>&1) || [[ $out != drop ]]; then
    printf 'the default firewalld zone is "%s" instead of drop\n' "$out"
  fi
  if out=$(firewall-cmd --get-active-zones 2>&1); then
    # A zone name on a line of its own, then its "interfaces:" and "sources:".
    while read -r key value; do
      case $key in
        interfaces: | sources:)
          [[ "$zone $key" == 'drop interfaces:' || "$zone $key $value" == 'trusted interfaces: wt0' ]] \
            || printf 'firewalld zone %s has %s %s\n' "$zone" "${key%:}" "$value"
          ;;
        *) zone=$key ;;
      esac
    done <<<"$out"
  else
    printf 'firewalld cannot list its active zones: %s\n' "$out"
  fi
  # In any other zone the VPN policy does not apply to the tunnel: in drop,
  # nothing on the VPN reaches this box, SSH included.
  if [[ -e /sys/class/net/wt0 ]]; then
    out=$(firewall-cmd --get-zone-of-interface=wt0 2>&1) || true
    [[ $out == trusted ]] \
      || printf 'the NetBird interface wt0 is not in firewalld zone trusted (firewalld says: %s), so the VPN reaches the wrong ports of this box or none; systemctl restart netbird puts it back\n' "$out"
  fi
  if out=$(firewall-cmd --info-zone=drop 2>&1); then
    _bfs_firewall_diff 'firewalld zone drop' \
      'target=DROP;services=;ports=;protocols=;forward-ports=;source-ports=' <<<"$out"
  else
    printf 'firewalld cannot describe zone drop: %s\n' "$out"
  fi
  if out=$(firewall-cmd --info-policy="$BFS_VPN_POLICY" 2>&1); then
    _bfs_firewall_diff "firewalld policy $BFS_VPN_POLICY" \
      'disable=no;priority=-100;target=REJECT;ingress-zones=trusted;egress-zones=HOST;services=https ssh;ports=;protocols=;forward-ports=;source-ports=' <<<"$out"
  else
    printf 'firewalld has no policy %s (%s), so every port of this box is open to the VPN\n' "$BFS_VPN_POLICY" "$out"
  fi
  if out=$(firewall-cmd --get-active-policies 2>&1); then
    # A policy name on a line of its own, then its indented "key: value" lines.
    # allow-host-ipv6 is firewalld's own, for IPv6 neighbour discovery.
    while read -r key value; do
      [[ -n $key && -z $value && $key != *: ]] || continue
      case $key in
        allow-host-ipv6 | "$BFS_VPN_POLICY") ;;
        *) printf 'firewalld has another active policy, %s, which may admit what %s rejects\n' "$key" "$BFS_VPN_POLICY" ;;
      esac
    done <<<"$out"
  else
    printf 'firewalld cannot list its active policies: %s\n' "$out"
  fi
  return 0
}

# Account snapshots need the service stopped. bfs_resume_sync restarts it only
# if bfs_pause_sync stopped it, so it is safe as a cleanup step on every path.
_bfs_paused=0
bfs_pause_sync() {
  if systemctl is-active --quiet bfs-sync.service; then
    _bfs_paused=1
    systemctl stop bfs-sync.service
  fi
}
bfs_resume_sync() {
  (( _bfs_paused )) || return 0
  _bfs_paused=0
  systemctl start bfs-sync.service && bfs_wait_sync && return 0
  bfs_warn "bfs-sync did not come back after maintenance: journalctl -u bfs-sync -n 50"
  return 1
}

# Print the account UUIDs in a registry, one per line. An unreadable registry
# is an error, never an empty list.
bfs_account_ids() {
  local file=${1:-$BFS_REGISTRY}
  "$BFS_PYTHON" -I -c 'import json,sys,uuid
try: ids=[uuid.UUID(a["id"]) for a in json.load(open(sys.argv[1]))["accounts"]]
except (OSError,ValueError,KeyError,TypeError,AttributeError) as e: sys.exit(f"{type(e).__name__}: {e}")
for i in ids: print(i)' "$file" \
    || bfs_die "cannot read account ids from $file; if this is the live registry, restore it alone with: bfs-restore --registry-only"
}

# Run a script of the live release (or BFS_CODE_DIR) as the service account.
# -s keeps the account's user site directory off the import path, so nothing
# the server process could write runs here, outside the server's sandbox.
# SQLite's temporary files stay on the encrypted volume.
bfs_python() {
  local script=$1
  shift
  bfs_as_service_user env PYTHONDONTWRITEBYTECODE=1 SQLITE_TMPDIR="$BFS_SQLITE_TMP" \
    "$BFS_PYTHON" -s "${BFS_CODE_DIR:-$BFS_CURRENT}/server/$script" "$@"
}

# Copy every account into the new directory <dest> with the release's
# backup.py, which locks the account, copies SQLite through its backup API and
# checks integrity, event references and every attachment's SHA-256. The
# service must be stopped. Sets bfs_snapshot_summary.
bfs_snapshot_summary=""
bfs_snapshot_accounts() {
  local dest=$1 id ids count=0
  [[ ! -e $dest ]] || bfs_die "snapshot destination $dest already exists; remove it and rerun"
  ids=$(bfs_account_ids)
  [[ -n $ids ]] || bfs_die "$BFS_REGISTRY lists no accounts, so there is nothing to back up. Create one with: bfs-account create main"
  install -d -m 700 -o "$BFS_USER" -g "$BFS_USER" "$dest"
  while IFS= read -r id; do
    bfs_python backup.py create "$BFS_STATE/$id" "$dest/$id" \
      || bfs_die "snapshot of account $id failed (message above). Older backups are untouched. See docs/sync-deploy-vultr.md section 7."
    count=$((count + 1))
  done <<<"$ids"
  bfs_snapshot_summary="$count account(s), $(du -sh "$dest" | cut -f1)"
}
