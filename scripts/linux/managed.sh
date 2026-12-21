#!/usr/bin/env bash
# Build from the tested folder. Keep the package marker and system launchers out of the portable files.
set -euo pipefail
kind=$1
out=$2
version=$3
arch=${4:-x86_64}
deb_arch=amd64
if [[ "$arch" == aarch64 ]]; then deb_arch=arm64; fi
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
stage="$out/BrokenLiquid"
tmp="$(mktemp -d "$out/../managed.XXXXXXXX")"
trap 'rm -rf -- "$tmp"' EXIT
root="$tmp/root"

# The same payload and paths go into both system packages.
if [[ "$kind" == deb || "$kind" == rpm ]]; then
    app="$root/opt/brokenliquid"
    share="$root/usr/share"
    mkdir -p "$app" "$root/usr/bin" "$share/applications"
    cp -a "$stage/." "$app/"
    rm "$app/install.sh" "$app/brokenliquid.desktop" "$app/brokenliquid-mime.xml" "$app/.DirIcon"
    touch "$app/package-managed"
    ln -s ../../opt/brokenliquid/BrokenLiquid "$root/usr/bin/brokenliquid"
    ln -s ../../opt/brokenliquid/blcli "$root/usr/bin/blcli"
    sed 's|@EXEC@|brokenliquid|;s|@ICON@|brokenliquid|' "$here/brokenliquid.desktop" \
        > "$share/applications/brokenliquid.desktop"
    install -Dm644 "$here/brokenliquid-mime.xml" "$share/mime/packages/brokenliquid.xml"
    install -Dm644 "$app/brokenliquid.png" "$share/icons/hicolor/256x256/apps/brokenliquid.png"
    install -Dm644 "$here/../../resources/app/app.svg" "$share/icons/hicolor/scalable/apps/brokenliquid.svg"
fi

case "$kind" in
deb)
    mkdir -m 755 "$root/DEBIAN"
    cat > "$root/DEBIAN/control" <<EOF
Package: brokenliquid
Version: $version-1
Section: graphics
Priority: optional
Architecture: $deb_arch
Maintainer: BrokenLiquid <rdproberts@users.noreply.github.com>
Homepage: https://github.com/rdproberts/BrokenLiquid
Installed-Size: $(du -sk "$root" | cut -f1)
Depends: libc6 (>= 2.39), libstdc++6, libgcc-s1, libgl1, libglx0, libegl1, libopengl0, libglvnd0,
 libgles2, libdrm2, libgbm1, libx11-6, libx11-xcb1, libxcb1, libxcb-glx0, libxau6, libxdmcp6,
 libxext6, libxrender1, libfontconfig1, libfreetype6, zlib1g, libexpat1, libuuid1, libbsd0, libmd0
Description: Parametric 3D CAD for parts, assemblies and drawings
 Design locally with sketches, part features, assembly mates and drawings.
EOF
    dpkg-deb --root-owner-group -Zxz -z3 --build "$root" "$out/brokenliquid_${version}-1_$deb_arch.deb"
    ;;
rpm)
    # The bundled libraries are private. Keep them out of the system's provides and requirements.
    cat > "$tmp/brokenliquid.spec" <<EOF
Name: brokenliquid
Version: $version
Release: 1
Summary: Parametric 3D CAD for parts, assemblies and drawings
License: MIT
URL: https://github.com/rdproberts/BrokenLiquid
AutoReqProv: no
Requires: glibc >= 2.39, libstdc++, libgcc, libglvnd-glx, libglvnd-egl, libglvnd-opengl
Requires: libglvnd, libglvnd-gles, libdrm, mesa-libgbm, libX11, libX11-xcb, libxcb, libXau, libXdmcp
Requires: libXext, libXrender, fontconfig, freetype, zlib-ng-compat, expat, libuuid, libbsd, libmd
%global debug_package %{nil}
%global __os_install_post %{nil}

%description
Design locally with sketches, part features, assembly mates and drawings.

%install
mkdir -p "%{buildroot}"
cp -a "%{_topdir}/root/." "%{buildroot}/"

%files
%defattr(-,root,root,-)
/opt/brokenliquid
/usr/bin/brokenliquid
/usr/bin/blcli
/usr/share/applications/brokenliquid.desktop
/usr/share/mime/packages/brokenliquid.xml
/usr/share/icons/hicolor/*/apps/brokenliquid.*
EOF
    rpmbuild --define "_topdir $tmp" --target "$arch" -bb "$tmp/brokenliquid.spec"
    cp "$tmp/RPMS/$arch/"*.rpm "$out/"
    ;;
flatpak)
    manifest="$here/io.github.rdproberts.BrokenLiquid.yml"
    flatpak-builder --disable-download --default-branch=stable --repo="$tmp/repo" --state-dir="$tmp/state" \
        "$tmp/app" "$manifest"
    flatpak build-bundle "$tmp/repo" "$out/BrokenLiquid-$version-x86_64.flatpak" \
        io.github.rdproberts.BrokenLiquid stable
    ;;
*) echo "Unknown package: $kind" >&2; exit 2 ;;
esac
