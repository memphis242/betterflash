#!/usr/bin/env bash
set -euo pipefail

project_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
task_id="$(printf '%s' "$project_dir" | sha256sum | cut -c1-12)"
build_dir="${BETTERFLASH_BUILD_DIR:-/workspace/betterflash-build/${task_id}}"
if [[ -z "${BETTERFLASH_MODEL_DIR:-}" && -d /workspace && -w /workspace ]]; then
    export BETTERFLASH_MODEL_DIR=/workspace/betterflash-models
fi
if [[ -f "${build_dir}/CMakeCache.txt" ]]; then
    configured_source="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "${build_dir}/CMakeCache.txt")"
    if [[ "$configured_source" != "$project_dir" ]]; then
        printf 'BUILD_SOURCE_MISMATCH: Rebuild from this worktree with a separate build directory.\n' >&2
        exit 1
    fi
    export CMAKE_BUILD_PARALLEL_LEVEL="${BETTERFLASH_JOBS:-$(nproc)}"
    # The lock covers only the build, not the running application.
    exec 9>"${build_dir}/.betterflash-build.lock"
    if ! flock -n 9; then
        printf 'BUILD_IN_PROGRESS: Another build is using %s. Wait for it to finish, then retry.\n' "$build_dir" >&2
        exit 1
    fi
    cmake --build "$build_dir"
    exec 9>&-
else
    BETTERFLASH_BUILD_DIR="$build_dir" "${project_dir}/scripts/build-desktop.sh"
fi
exec "${build_dir}/betterflash" "$@"
