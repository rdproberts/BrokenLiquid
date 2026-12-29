#!/usr/bin/env bash
# Builds BrokenLiquid on a Mac with Apple silicon and runs its tests. Needs what setup.sh installs.
#   scripts/mac/build.sh [--libraries|--no-tests] [mac-dev|mac-release] [gtest filter]
# --libraries stops once Qt, OCCT and the other libraries are built (an hour or two, the first time).
# vcpkg comes from $VCPKG_ROOT, or is cloned into .toolchain/vcpkg-mac at the manifest's baseline.
# (The bash of macOS is version 3.2: no mapfile, no associative arrays.)
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
only=
case "${1:-}" in --libraries|--no-tests) only="$1"; shift ;; esac
preset="${1:-mac-dev}"
filter="${2:-*}"
cd "$here"

if [[ -z "${VCPKG_ROOT:-}" ]]; then
    export VCPKG_ROOT="$here/.toolchain/vcpkg-mac"
fi
if [[ ! -x "$VCPKG_ROOT/vcpkg" ]]; then
    baseline="$(sed -nE 's/.*"builtin-baseline": "([0-9a-f]+)".*/\1/p' vcpkg.json)"
    [[ -d "$VCPKG_ROOT/.git" ]] || git clone --quiet https://github.com/microsoft/vcpkg "$VCPKG_ROOT"
    git -C "$VCPKG_ROOT" checkout --quiet "$baseline"
    "$VCPKG_ROOT/bootstrap-vcpkg.sh" -disableMetrics
fi
export VCPKG_DEFAULT_BINARY_CACHE="${VCPKG_DEFAULT_BINARY_CACHE:-$here/.toolchain/vcpkg-cache-mac}"
mkdir -p "$VCPKG_DEFAULT_BINARY_CACHE"

if [[ "$only" == --libraries ]]; then
    # Into the folder CMake looks in, so that the build does not unpack them again.
    "$VCPKG_ROOT/vcpkg" install --triplet arm64-osx-rel --host-triplet arm64-osx-rel \
        --overlay-triplets="$here/cmake/triplets" --x-install-root="$here/build/$preset/vcpkg_installed" \
        --clean-buildtrees-after-build --clean-packages-after-build
    exit 0
fi

launcher=()
command -v ccache >/dev/null && launcher=(-DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
cmake --preset "$preset" ${launcher[@]+"${launcher[@]}"}
cmake --build --preset "$preset" ${BL_BUILD_OPTIONS:-}
if [[ "$only" != --no-tests ]]; then
    "build/$preset/bin/bl_tests" --gtest_filter="$filter" --gtest_brief=1
fi
