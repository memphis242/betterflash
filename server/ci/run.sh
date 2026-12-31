#!/usr/bin/env bash
#
# The sync server's checks, one command for each, the same on a workstation
# and in GitHub Actions (.github/workflows/sync-server*.yml).
#
#   server/ci/run.sh static          ruff, mypy, shellcheck, actionlint, systemd units
#   server/ci/run.sh unit            tests of the code in one process
#   server/ci/run.sh integration     tests that talk to a running server over HTTP
#   server/ci/run.sh coverage        what the last unit and integration runs
#                                    covered; fails under the floor below
#   server/ci/run.sh fuzz [SECONDS]  damaged requests against the validation
#   server/ci/run.sh security        newest bandit on the server and its tools
#   server/ci/run.sh dependencies    newest pip-audit on the pinned Pillow
#   server/ci/run.sh release         build a release from HEAD and prove it on
#                                    the box's operating system (podman)
#   server/ci/run.sh proxy-audit     newest govulncheck on the Caddy that the
#                                    last `release` built (podman)
#   server/ci/run.sh all             everything above, in this order
#   server/ci/run.sh rehearsal       bfs-deploy from an empty box to a rollback;
#                                    privileged, for disposable machines only
#
# Tools and results go to $BFS_CI_DIR (default: $RUNNER_TEMP/bfs-ci in Actions,
# ~/.cache/bfs-ci elsewhere), never into the source tree.
set -Eeuo pipefail

readonly COVERAGE_FLOOR=97

# Every server/tests/test_*.py belongs to exactly one suite; a new file that
# is in neither fails the run instead of being left out.
readonly UNIT=(cloze_markers conflicts convergence diagnostics graduation
  history_selection operations provision provision_edges storage validation_edges workspace_batch)
readonly INTEGRATION=(accounts hierarchy http_edges request_bounds security sync)

die() { printf 'ci: %s\n' "$*" >&2; exit 1; }
log() { printf 'ci: %s\n' "$*"; }

cd "$(dirname "${BASH_SOURCE[0]}")/../.."
[[ -f server/main.py ]] || die "$PWD is not the repository root"
if [[ -n ${BFS_CI_DIR:-} ]]; then dir=$BFS_CI_DIR
elif [[ -n ${RUNNER_TEMP:-} ]]; then dir=$RUNNER_TEMP/bfs-ci
else dir=${XDG_CACHE_HOME:-$HOME/.cache}/bfs-ci
fi
mkdir -p "$dir"
dir=$(cd "$dir" && pwd)
readonly dir
export PYTHONDONTWRITEBYTECODE=1

# tools <name> <pip arguments...>: install into a virtual environment of that
# name and print its bin directory.
tools() {
  local venv="$dir/$1"
  shift
  [[ -x $venv/bin/python ]] || python3 -m venv "$venv" >&2
  "$venv/bin/python" -m pip install --quiet --disable-pip-version-check "$@" >&2 \
    || die "pip could not install: $* (message above)"
  printf '%s\n' "$venv/bin"
}

# The deployment's tools have no extension; their first line says what they are.
scripts_in() { # <language>
  local file
  while IFS= read -r file; do
    if head -n 1 "$file" | grep -E "^#!.*$1|^# shellcheck shell=$1" >/dev/null; then printf '%s\n' "$file"; fi
  done < <(git ls-files --cached --others --exclude-standard -- server)
}

check_static() {
  local bin python shell
  bin=$(tools analyzers --requirement server/ci/requirements.txt)
  mapfile -t python < <(scripts_in python | grep -v '\.py$')
  mapfile -t shell < <(scripts_in bash)
  (( ${#python[@]} > 0 && ${#shell[@]} > 0 )) || die "found no Python or no shell tools under server/, though both exist; fix scripts_in before trusting this check"
  log "ruff"
  "$bin/ruff" check --no-cache --config server/ci/ruff.toml server
  "$bin/ruff" check --no-cache --config server/ci/ruff.toml "${python[@]}"
  log "mypy"
  "$bin/mypy" --config-file server/ci/mypy.ini --cache-dir "$dir/mypy" server/*.py
  log "shellcheck, ${#shell[@]} scripts"
  "$bin/shellcheck" --external-sources --source-path=SCRIPTDIR "${shell[@]}"
  log "actionlint"
  "$bin/actionlint" -shellcheck "$bin/shellcheck" .github/workflows/sync-server*.yml
  check_units
}

# systemd's own verdict on every unit and timer. The commands they start exist
# only on the box, so stand-ins are put where the units look for them.
check_units() {
  log "systemd units"
  command -v systemd-analyze >/dev/null || die "systemd-analyze is not installed"
  local root="$dir/units" said line path
  rm -rf -- "$root"
  mkdir -p "$root/etc/systemd/system" "$root/usr/lib/systemd/system"
  cp server/deploy/vultr/systemd/* "$root/etc/systemd/system/"
  # systemd's own targets, which the units refer to.
  cp -R /usr/lib/systemd/system/*.target "$root/usr/lib/systemd/system/"
  while IFS= read -r path; do
    install -D -m 755 /dev/null "$root$path"
  done < <(sed -nE 's/^Exec[A-Za-z]*=[-+!@:]*([^ ]+).*/\1/p' server/deploy/vultr/systemd/*.service | sort -u)
  said=$(systemd-analyze verify --root="$root" --man=no --recursive-errors=no \
    "$root"/etc/systemd/system/* 2>&1) || { printf '%s\n' "$said" >&2; die "systemd rejects a unit (above)"; }
  # An unknown or misspelled setting is only a warning to systemd.
  line=$(grep -E '/etc/systemd/system/|^bfs|^caddy' <<<"$said") || return 0
  printf '%s\n' "$line" >&2
  die "systemd warns about a unit (above)"
}

# The Pillow that a release carries, where this Python can load it. Elsewhere
# the tests run on whatever Pillow is installed.
use_release_pillow() {
  local version
  version=$(python3 -c 'import sys; print("%d.%d" % sys.version_info[:2])')
  if [[ $version == 3.12 && $(uname -m) == x86_64 ]]; then
    rm -rf -- "$dir/pillow"
    python3 -m pip install --isolated --quiet --disable-pip-version-check --no-deps --require-hashes \
      --only-binary=:all: --target "$dir/pillow" --requirement server/deploy/vultr/requirements.txt \
      || die "pip could not install the pinned Pillow (message above)"
    export PYTHONPATH="$dir/pillow"
  else
    log "Python $version is not the box's 3.12, so the tests use the installed Pillow, not the release's"
  fi
  python3 -c 'import PIL; print("ci: Pillow", PIL.__version__, "from", PIL.__file__)' \
    || die "Pillow is not installed for $(command -v python3)"
}

require_suites_complete() {
  local file name
  for file in server/tests/test_*.py; do
    name=${file##*/test_}
    name=${name%.py}
    [[ $(printf '%s\n' "${UNIT[@]}" "${INTEGRATION[@]}" | grep -cx "$name") == 1 ]] \
      || die "$file must be in exactly one of UNIT and INTEGRATION in server/ci/run.sh"
  done
}

run_suite() { # <suite> <test modules...>
  local suite=$1 bin name failed=() jobs
  shift
  require_suites_complete
  use_release_pillow
  bin=$(tools coverage "$(grep '^coverage==' server/ci/requirements.txt)")
  # The coverage package is borrowed by the system's Python, so the tests run
  # on the interpreter and SQLite that the box would use.
  local packages
  packages=$("$bin/python" -c 'import sysconfig; print(sysconfig.get_path("platlib"))')
  mkdir -p "$dir/coverage" "$dir/logs"
  rm -f -- "$dir/coverage/.$suite".*
  # One process for each module: most of their time is spent waiting.
  jobs=$(nproc)
  log "$suite: $# modules, $jobs at a time"
  for name in "$@"; do
    while (( $(jobs -rp | wc -l) >= jobs )); do wait -n || true; done
    (
      status=0
      PYTHONPATH="${PYTHONPATH:+$PYTHONPATH:}$packages" COVERAGE_FILE="$dir/coverage/.$suite.$name" \
        python3 -W error::ResourceWarning -m coverage run --branch --source=server --omit='*/tests/*' \
        -m unittest discover -s server/tests -p "test_$name.py" -v >"$dir/logs/$name.log" 2>&1 || status=$?
      printf '%s\n' "$status" >"$dir/logs/$name.status"
    ) &
  done
  wait
  for name in "$@"; do
    # A module in which no test was found must not pass.
    if [[ $(<"$dir/logs/$name.status") == 0 ]] && grep -E '^Ran [1-9]' "$dir/logs/$name.log" >/dev/null; then
      printf '  passed  %-18s %s\n' "$name" "$(grep '^Ran ' "$dir/logs/$name.log")"
    else
      failed+=("$name")
      printf '  FAILED  %s\n' "$name"
      sed 's/^/    /' "$dir/logs/$name.log"
    fi
  done
  (( ${#failed[@]} == 0 )) || die "$suite: failed: ${failed[*]}"
}

check_coverage() {
  local bin files
  bin=$(tools coverage "$(grep '^coverage==' server/ci/requirements.txt)")
  shopt -s nullglob
  files=("$dir"/coverage/.unit.* "$dir"/coverage/.integration.*)
  (( ${#files[@]} == ${#UNIT[@]} + ${#INTEGRATION[@]} )) \
    || die "coverage needs the results of both suites; run: server/ci/run.sh unit, then integration"
  export COVERAGE_FILE="$dir/coverage/.combined"
  "$bin/coverage" combine --quiet --keep "${files[@]}"
  "$bin/coverage" report --show-missing --fail-under="$COVERAGE_FLOOR"
}

check_fuzz() {
  use_release_pillow
  python3 server/tests/fuzz_events.py --seconds "${1:-30}"
}

check_security() {
  local bin python
  bin=$(tools bandit --upgrade bandit)
  mapfile -t python < <(scripts_in python | grep -v '\.py$')
  (( ${#python[@]} > 0 )) || die "found no Python tool without an extension under server/, though bfs-account is one; fix scripts_in before trusting this check"
  "$bin/bandit" --version | head -n 1
  "$bin/bandit" --configfile server/bandit.yaml --recursive server "${python[@]}"
}

# The server's only dependency outside Python's standard library is Pillow,
# and requirements.txt names the exact wheel a release carries.
check_dependencies() {
  local bin
  # CVE-2026-137940 crashes ImageMath's integer divide and modulo. It is
  # accepted only while the server has nothing to do with ImageMath.
  if grep -rn --include='*.py' ImageMath server; then
    die "the server mentions ImageMath, so CVE-2026-137940 may be reachable. Remove that use, or the line in server/ci/accepted-vulnerabilities.txt."
  fi
  bin=$(tools pip-audit --upgrade pip-audit)
  "$bin/pip-audit" --version
  rm -f -- "$dir/pip-findings.json"
  # It fails when it finds anything; what is new is judged below.
  "$bin/pip-audit" --require-hashes --disable-pip --progress-spinner off --format json \
    --requirement server/deploy/vultr/requirements.txt >"$dir/pip-findings.json" || true
  python3 -I server/ci/vulnerabilities.py judge pip-audit "$dir/pip-findings.json" "$dir/open-pip-audit.json"
}

check_release() {
  local tarballs
  rm -rf -- "$dir/release"
  mkdir -p "$dir/release"
  # Within the box's limits, because the box builds its own releases.
  BFS_RELEASE_OUT="$dir/release" BFS_RUN_LOG=/dev/null BFS_BUILD_LIMITED=1 server/deploy/vultr/scripts/build-release.sh HEAD
  tarballs=("$dir"/release/bfs-release-*.tar.gz)
  [[ ${#tarballs[@]} == 1 && -f ${tarballs[0]} ]] || die "the build left no single tarball in $dir/release"
  server/ci/accept-release.sh "${tarballs[0]}"
}

# Caddy is most of the code that faces the network, and Go records in the
# binary which modules it was built from.
check_proxy_audit() {
  local tarballs builder
  tarballs=("$dir"/release/bfs-release-*.tar.gz)
  [[ -f ${tarballs[0]} ]] || die "there is no release to audit; run: server/ci/run.sh release"
  rm -rf -- "$dir/proxy"
  mkdir -p "$dir/proxy"
  tar -xzf "${tarballs[0]}" -C "$dir/proxy" ./RELEASE ./caddy/caddy
  builder=$(sed -n 's/^caddy_builder=//p' "$dir/proxy/RELEASE")
  podman run --rm --network=host -v "$dir/proxy/caddy:/audit:ro,Z" "$builder" \
    sh -c 'GOTOOLCHAIN=auto go run golang.org/x/vuln/cmd/govulncheck@latest -mode=binary -format=json /audit/caddy' \
    >"$dir/proxy/findings.json" || die "govulncheck did not run (message above)"
  python3 -I server/ci/vulnerabilities.py judge govulncheck "$dir/proxy/findings.json" "$dir/open-govulncheck.json"
}

main() {
  local command=${1:-}
  (( $# == 0 )) || shift
  case $command in
    static) check_static ;;
    unit) run_suite unit "${UNIT[@]}" ;;
    integration) run_suite integration "${INTEGRATION[@]}" ;;
    coverage) check_coverage ;;
    fuzz) check_fuzz "$@" ;;
    security) check_security ;;
    dependencies) check_dependencies ;;
    release) check_release ;;
    proxy-audit) check_proxy_audit ;;
    rehearsal) sudo server/ci/rehearse-deploy.sh ;;
    all)
      local each
      for each in static unit integration coverage fuzz security dependencies release proxy-audit; do
        log "== $each"
        "$BASH" server/ci/run.sh "$each"
      done
      ;;
    *) die "usage: server/ci/run.sh static|unit|integration|coverage|fuzz [SECONDS]|security|dependencies|release|proxy-audit|all|rehearsal" ;;
  esac
}
main "$@"
