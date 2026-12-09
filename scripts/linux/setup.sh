#!/usr/bin/env bash
# The packages a Linux build needs (Ubuntu 24.04 or Debian 13): compilers, the build tools vcpkg uses,
# and the X11, xcb and OpenGL headers Qt builds against. Run once, as root.
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
packages=(
    build-essential cmake ninja-build git pkg-config curl zip unzip tar patchelf
    autoconf autoconf-archive automake libtool bison flex gperf python3 python3-venv linux-libc-dev
    libx11-dev libx11-xcb-dev libxext-dev libxfixes-dev libxi-dev libxrender-dev libxrandr-dev
    libxcursor-dev libxinerama-dev libxtst-dev libxkbcommon-dev libxkbcommon-x11-dev
    libgl1-mesa-dev libegl1-mesa-dev libglu1-mesa-dev
    xvfb
)
mapfile -t xcb < <(apt-cache pkgnames libxcb | grep -E -- '-dev$' | sort)
apt-get update -q
apt-get install -y -q --no-install-recommends "${packages[@]}" "${xcb[@]}"
missing=0
for p in "${packages[@]}" "${xcb[@]}"; do
    dpkg -s "$p" >/dev/null 2>&1 || { echo "not installed: $p"; missing=1; }
done
exit $missing
