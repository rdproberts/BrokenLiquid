#!/usr/bin/env bash
# Builds BrokenLiquid on Linux and runs its tests (PLAN.md Phase 7). Needs the packages of setup.sh.
#   scripts/linux/build.sh [linux-dev|linux-release] [gtest filter]
# vcpkg comes from $VCPKG_ROOT, or is cloned into .toolchain/vcpkg-linux at the manifest's baseline.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
preset="${1:-linux-dev}"
filter="${2:-*}"
cd "$here"

if [[ -z "${VCPKG_ROOT:-}" ]]; then
    export VCPKG_ROOT="$here/.toolchain/vcpkg-linux"
    if [[ ! -x "$VCPKG_ROOT/vcpkg" ]]; then
        baseline="$(python3 -c 'import json; print(json.load(open("vcpkg.json"))["builtin-baseline"])')"
        [[ -d "$VCPKG_ROOT/.git" ]] || git clone --quiet https://github.com/microsoft/vcpkg "$VCPKG_ROOT"
        git -C "$VCPKG_ROOT" checkout --quiet "$baseline"
        "$VCPKG_ROOT/bootstrap-vcpkg.sh" -disableMetrics
    fi
fi
export VCPKG_DEFAULT_BINARY_CACHE="${VCPKG_DEFAULT_BINARY_CACHE:-$here/.toolchain/vcpkg-cache-linux}"
mkdir -p "$VCPKG_DEFAULT_BINARY_CACHE"

cmake --preset "$preset"
cmake --build --preset "$preset"
if [[ "$preset" == linux-dev ]]; then
    # The tests that open windows draw offscreen; the 3D ones need an X server (xvfb-run).
    QT_QPA_PLATFORM=offscreen "build/$preset/bin/bl_tests" --gtest_filter="$filter" --gtest_brief=1
fi
