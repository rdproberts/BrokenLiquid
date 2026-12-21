#!/usr/bin/env bash
# Ubuntu 24.04 x86-64, after setup.sh. Unpack target libraries separately from the host.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
export DEBIAN_FRONTEND=noninteractive
# Qt's host tools enable X11 session management.
apt-get install -y --no-install-recommends g++-aarch64-linux-gnu qemu-user squashfs-tools libsm-dev libice-dev

work="$here/.toolchain/arm64"
mkdir -p "$work/apt"/{lists,archives}/partial "$work/sysroot"
cd "$work"
touch apt/status
cat > apt/ubuntu.list <<EOF
deb [arch=arm64 signed-by=/usr/share/keyrings/ubuntu-archive-keyring.gpg] https://ports.ubuntu.com/ubuntu-ports noble main universe
deb [arch=arm64 signed-by=/usr/share/keyrings/ubuntu-archive-keyring.gpg] https://ports.ubuntu.com/ubuntu-ports noble-updates main universe
EOF
cat > apt/config <<EOF
Dir::Etc::SourceList "$work/apt/ubuntu.list";
Dir::Etc::SourceParts "-";
Dir::Etc::Parts "-";
Dir::State "$work/apt/";
Dir::State::status "$work/apt/status";
Dir::Cache "$work/apt/";
Dir::Cache::archives "$work/apt/archives/";
APT::Architecture "arm64";
APT::Architectures { "arm64"; };
Acquire::Languages "none";
EOF
export APT_CONFIG="$work/apt/config"
apt-get -o APT::Update::Error-Mode=any update
mapfile -t xcb < <(apt-cache pkgnames libxcb | grep -E -- '-dev$' | sort)
apt-get install --download-only -y --no-install-recommends "${xcb[@]}" \
    libx11-dev libx11-xcb-dev libxext-dev libxfixes-dev libxi-dev libxrender-dev libxrandr-dev \
    libxcursor-dev libxinerama-dev libxtst-dev libxkbcommon-dev libxkbcommon-x11-dev \
    libgl1-mesa-dev libegl1-mesa-dev libglu1-mesa-dev libfontconfig1 libfreetype6 libuuid1 libgbm1 libdrm2
for pkg in apt/archives/*.deb; do dpkg-deb -x "$pkg" sysroot; done
# Let CMake find the unpacked libraries through the target prefix.
pc="$work/sysroot/usr/lib/aarch64-linux-gnu/pkgconfig"
sed -i "s|=/usr|=$work/sysroot/usr|" "$pc"/*.pc
ln -sfn aarch64-linux-gnu/pkgconfig sysroot/usr/lib/pkgconfig
