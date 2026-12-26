#!/usr/bin/env bash
#
# Print which checks a change needs, one name=true|false line for each, in the
# form GitHub Actions reads as job outputs.
#
#   server/ci/changed.sh BASE HEAD    the files that differ between two commits
#   server/ci/changed.sh all          everything
#
# A file that decides how the checks themselves work calls for all of them.
set -Eeuo pipefail

static=false tests=false audit=false release=false
if [[ ${1:-} == all && $# == 1 ]]; then
  static=true tests=true audit=true release=true
elif (( $# == 2 )); then
  # Assigned on its own, so that a commit git does not know ends the script.
  files=$(git diff --name-only --no-renames "$1" "$2" --)
  while IFS= read -r file; do
    case $file in
      server/ci/* | .github/workflows/sync-server*) static=true tests=true audit=true release=true ;;
      # What a release is made of.
      server/deploy/vultr/requirements.txt) tests=true audit=true release=true ;;
      server/deploy/vultr/*.md) ;;
      server/deploy/vultr/*) static=true audit=true release=true ;;
      server/tests/*) static=true tests=true ;;
      server/*) static=true tests=true audit=true release=true ;;
      # Vectors that the desktop app's tests and the server's share.
      tests/fixtures/*) tests=true ;;
    esac
  done <<<"$files"
else
  printf 'usage: server/ci/changed.sh BASE HEAD | all\n' >&2
  exit 2
fi
printf '%s\n' "static=$static" "tests=$tests" "audit=$audit" "release=$release"
