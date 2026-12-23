#!/usr/bin/env bash
set -euo pipefail

usage() {
    cat <<'HELP'
Usage: scripts/build-desktop.sh [--dev|--release] [CMAKE_ARGUMENT...]

--dev      RelWithDebInfo with development controls (default).
--release  Release, optimized for speed, without development controls. It uses
           its own build directory, with a "-release" suffix.

Other arguments are passed to CMake's configure step. BETTERFLASH_BUILD_DIR
selects an exact build directory; use a different one for each build type.
BETTERFLASH_JOBS limits parallel jobs (default: available hardware threads).
HELP
}

build_type=RelWithDebInfo
development_tools=ON
build_suffix=""
cmake_arguments=()
for argument in "$@"; do
    case "$argument" in
        --dev) build_type=RelWithDebInfo; development_tools=ON; build_suffix="" ;;
        --release) build_type=Release; development_tools=OFF; build_suffix="-release" ;;
        --help|-h) usage; exit 0 ;;
        *) cmake_arguments+=("$argument") ;;
    esac
done

project_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
task_id="$(printf '%s' "$project_dir" | sha256sum | cut -c1-12)"
build_dir="${BETTERFLASH_BUILD_DIR:-/workspace/betterflash-build/${task_id}${build_suffix}}"

for program in cmake ninja c++ flock; do
    if ! command -v "$program" >/dev/null; then
        printf 'BUILD_TOOL_MISSING: Install %s. See the Fedora command in README.md.\n' "$program" >&2
        exit 1
    fi
done
# Build steps inherit the lock, so it lasts until every one of them has exited.
mkdir -p "$build_dir"
exec 9>"${build_dir}/.betterflash-build.lock"
if ! flock -n 9; then
    printf 'BUILD_IN_PROGRESS: Another build is using %s. Wait for it to finish, then retry.\n' "$build_dir" >&2
    exit 1
fi
if [[ -f "${build_dir}/CMakeCache.txt" ]]; then
    configured_source="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "${build_dir}/CMakeCache.txt")"
    if [[ "$configured_source" != "$project_dir" ]]; then
        printf 'BUILD_SOURCE_MISMATCH: This build directory belongs to another checkout. Set BETTERFLASH_BUILD_DIR to a new directory.\n' >&2
        exit 1
    fi
    configured_type="$(sed -n 's/^CMAKE_BUILD_TYPE:[^=]*=//p' "${build_dir}/CMakeCache.txt")"
    if [[ -n "$configured_type" && "$configured_type" != "$build_type" ]]; then
        printf 'BUILD_TYPE_MISMATCH: %s holds a %s build, but %s was requested. Unset BETTERFLASH_BUILD_DIR or set it to a different directory.\n' "$build_dir" "$configured_type" "$build_type" >&2
        exit 1
    fi
fi
cmake -S "$project_dir" -B "$build_dir" -G Ninja \
    -DCMAKE_BUILD_TYPE="$build_type" -DBUILD_TESTING=OFF \
    -DBETTERFLASH_DEVELOPMENT_TOOLS="$development_tools" "${cmake_arguments[@]}"
export CMAKE_BUILD_PARALLEL_LEVEL="${BETTERFLASH_JOBS:-$(nproc)}"
cmake --build "$build_dir"
printf 'Desktop executable (%s): %s/betterflash\n' "$build_type" "$build_dir"

