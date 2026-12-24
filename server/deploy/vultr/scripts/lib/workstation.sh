# shellcheck shell=bash
#
# Shared by the two scripts that run on the workstation, build-release.sh and
# vultr-provision.sh. (The scripts that run on the box share common.sh.)

# record_run <name> <the script's arguments...>
#
# Keep what this run prints in a file of its own, each line with its UTC time,
# so the run can be read again later. Call it once, before any work starts.
#
# The script runs once more as a child whose two output streams pass, merged
# and in order, through tee: one copy to this terminal, one to the file. Input
# still comes from the terminal, so prompts work, and what is typed at a
# hidden prompt is in neither copy.
#
# The file is private to its owner and outside the repository, which is
# public: a provisioning run names the instance and its public address.
#   $BFS_DEPLOY_LOG_DIR, default ${XDG_STATE_HOME:-~/.local/state}/bfs-deploy
#
# In the child, BFS_RUN_LOG is the file. A prompt must go to /dev/tty, not to
# either stream: both lead into the pipe, and from there to wherever the
# caller sent this script's output.
record_run() {
  local name=$1 dir log status
  shift
  [[ -z ${BFS_RUN_LOG:-} ]] || return 0
  dir=${BFS_DEPLOY_LOG_DIR:-${XDG_STATE_HOME:-$HOME/.local/state}/bfs-deploy}
  log="$dir/$name-$(date -u +%Y%m%dT%H%M%SZ)-$$.log"
  if ! (umask 077 && mkdir -p -- "$dir" && : >"$log") 2>/dev/null; then
    printf '%s: warning: cannot write a log under %s, so this run is not recorded. Set BFS_DEPLOY_LOG_DIR to a directory of yours.\n' "$name" "$dir" >&2
    return 0
  fi
  # The script decides its own exit status; nothing here may add to it. On
  # Ctrl-C, or when the terminal goes away, this shell waits for the script
  # to end and then closes the record.
  trap - ERR
  trap : INT HUP
  set +e
  printf '%s started in %s: %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$PWD" "$0${*:+ $*}" >>"$log"
  # Through bash by name: a script started as `bash build-release.sh` has no
  # slash in $0, and would otherwise be looked for on PATH.
  BFS_RUN_LOG=$log "$BASH" -- "$0" "$@" 2>&1 | {
    # Ctrl-C and a closed terminal end the script, not its record.
    trap '' INT HUP QUIT TERM
    # tee writes to the terminal through the descriptor it inherits, and to
    # the file through a pipe. -p: a full disk never stops what the terminal
    # shows.
    tee -p /dev/fd/4 4>&1 >&3 | TZ=UTC _record_stamp >>"$log"
  } 3>&1
  status=${PIPESTATUS[0]}
  printf '%s finished with status %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$status" >>"$log"
  printf '%s: this run is recorded in %s\n' "$name" "$log" >&2
  exit "$status"
}

# Copy stdin to stdout with the time in front of each line.
_record_stamp() {
  local line
  while IFS= read -r line || [[ -n $line ]]; do
    printf '%(%Y-%m-%dT%H:%M:%SZ)T %s\n' -1 "$line"
  done
}
