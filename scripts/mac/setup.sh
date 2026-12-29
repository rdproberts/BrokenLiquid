#!/usr/bin/env bash
# What a build on macOS needs besides Xcode's command line tools (xcode-select --install): the build
# tools vcpkg uses, from Homebrew (https://brew.sh). Run once.
set -euo pipefail
if ! xcode-select -p >/dev/null 2>&1; then
    echo "Install Xcode's command line tools first: xcode-select --install" >&2
    exit 1
fi
if ! command -v brew >/dev/null; then
    echo "Install Homebrew first: https://brew.sh" >&2
    exit 1
fi
export HOMEBREW_NO_AUTO_UPDATE=1 HOMEBREW_NO_INSTALL_UPGRADE=1
for tool in cmake ninja pkgconf autoconf autoconf-archive automake libtool ccache; do
    brew list "$tool" >/dev/null 2>&1 || brew install --quiet "$tool"
done
