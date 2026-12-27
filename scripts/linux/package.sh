#!/usr/bin/env bash
# Builds what Linux users download (PLAN.md Phase 7), in build/package-linux:
#   BrokenLiquid/                                  the program folder (an AppDir: AppRun starts it)
#   BrokenLiquid-<version>-linux-x86_64.tar.gz     that folder; install.sh in it adds it to the menu
#   BrokenLiquid-x86_64.AppImage                   the same in one file (appimagetool: see the end)
#   BrokenLiquid-<version>-linux-symbols.tar.gz   the programs before stripping: kept, to read crash reports with
#   brokenliquid_<version>-1_amd64.deb           Debian and Ubuntu (--deb)
#   brokenliquid-<version>-1.x86_64.rpm          Fedora (--rpm)
#   BrokenLiquid-<version>-x86_64.flatpak        local bundle (--flatpak)
#   SHA256SUMS.txt
#
# Every library the programs need is in the folder, but for those every Linux desktop has (the C and
# C++ runtimes, OpenGL, X11, fontconfig): this is checked, and the packaged programs are then run.
#
#   scripts/linux/package.sh [--arm64] [--no-build] [--deb] [--rpm] [--flatpak] [--all]
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
preset=linux-release
arch=x86_64
triplet=x64-linux-rel
suffix=
strip=strip

build=yes
packages=()
for option in "$@"; do
    case "$option" in
        --no-build) build=no ;;
        --arm64) preset=linux-arm64; arch=aarch64; triplet=arm64-linux-rel; suffix=-arm64
                 strip=aarch64-linux-gnu-strip ;;
        --deb|--rpm|--flatpak) packages+=("${option#--}") ;;
        --all) packages=(deb rpm flatpak) ;;
        *) echo "Unknown package option: $option" >&2; exit 2 ;;
    esac
done
bin="$here/build/$preset/bin"
installed="$here/build/$preset/vcpkg_installed/$triplet"
out="$here/build/package-linux$suffix"
stage="$out/BrokenLiquid"
if [[ "$arch" == aarch64 ]]; then
    if [[ " ${packages[*]} " == *" flatpak "* ]]; then
        echo "Use --deb and --rpm for ARM64. Flatpak is x86-64 only." >&2
        exit 2
    fi
    syslib="${BL_ARM64_SYSROOT:-$here/.toolchain/arm64/sysroot}/usr/lib/aarch64-linux-gnu"
fi
if [[ "$build" == yes ]]; then
    "$here/scripts/linux/build.sh" "$preset"
fi
version="$(sed -nE 's/^\s+VERSION ([0-9][^ ]*).*/\1/p' "$here/CMakeLists.txt" | head -1)"
echo "=== BrokenLiquid $version ==="

# --- The program folder ---------------------------------------------------------------------------
rm -rf "$out"
mkdir -p "$stage/lib"
cp "$bin/BrokenLiquid" "$bin/blcli" "$stage/"
cp -r "$bin/python" "$stage/python"
for folder in iconengines imageformats platforminputcontexts platforms tls xcbglintegrations; do
    cp -r "$installed/Qt6/plugins/$folder" "$stage/$folder"
done
rm -f "$stage"/platforms/libq{linuxfb,vnc}.so # no screens of those kinds
cp "$here/LICENSE" "$stage/LICENSE.txt"
cp "$here/scripts/linux/AppRun" "$here/scripts/linux/install.sh" "$stage/"
chmod +x "$stage/AppRun" "$stage/install.sh"
cp "$here/resources/app/BrokenLiquid-256.png" "$stage/brokenliquid.png"
ln -s brokenliquid.png "$stage/.DirIcon"
sed -e 's|@EXEC@|BrokenLiquid|' -e 's|@ICON@|brokenliquid|' "$here/scripts/linux/brokenliquid.desktop" > "$stage/brokenliquid.desktop"
cp "$here/scripts/linux/brokenliquid-mime.xml" "$stage/"

# --- Licences -------------------------------------------------------------------------------------
licences="$stage/licenses"
mkdir -p "$licences"
rows=""
for copyright in "$installed"/share/*/copyright; do
    name="$(basename "$(dirname "$copyright")")"
    [[ "$name" =~ ^(vcpkg-|gtest$|pkgconf$|egl-registry$|opengl) ]] && continue
    cp "$copyright" "$licences/$name.txt"
    of="$(awk -v p="Package: $name" '$0 == p {found = 1; next} found && /^Version:/ {print $2; exit} /^$/ {found = 0}' \
        "$here/build/$preset/vcpkg_installed/vcpkg/status")"
    rows+="$(printf '  %-18s %s' "$name" "$of")"$'\n'
done
status="$here/build/$preset/vcpkg_installed/vcpkg/status"
qt="$(awk '$0 == "Package: qtbase" {f = 1; next} f && /^Version:/ {print $2; exit}' "$status")"
occt="$(awk '$0 == "Package: opencascade" {f = 1; next} f && /^Version:/ {print $2; exit}' "$status")"
cat > "$licences/README.txt" <<EOF
BrokenLiquid $version is free software under the MIT licence (LICENSE.txt in the folder above).

It is built with the libraries below. The licence of each is in the file of its name in this folder.

$rows
Qt $qt (qtbase, qtsvg) is used under the GNU Lesser General Public License, version 3, and Open CASCADE
Technology $occt (opencascade) under the GNU Lesser General Public License, version 2.1, with the Open
CASCADE exception. Both are separate shared libraries (lib/libQt6*.so*, lib/libTK*.so*, and the plugin
folders): you may replace them with your own builds of the same version.

Their sources, unchanged but for the patches of the vcpkg ports named here:
  Qt                 https://download.qt.io/archive/qt/
  Open CASCADE       https://github.com/Open-Cascade-SAS/OCCT
  Ports and patches  https://github.com/microsoft/vcpkg (the commit is "builtin-baseline" in vcpkg.json);
                     that of opencascade is in cmake/ports of BrokenLiquid's own source
BrokenLiquid's own source, with everything needed to build all of it:
  https://github.com/rdproberts/BrokenLiquid
EOF

# --- The libraries --------------------------------------------------------------------------------
# What every desktop has, and must come from the system: the C and C++ runtimes, the OpenGL drivers
# and the X11 libraries they go with, fonts.
system='^(ld-linux.*|libc|libm|libdl|libpthread|librt|libresolv|libutil|libanl|libmvec|libstdc\+\+|libgcc_s|libGL|libGLX|libEGL|libOpenGL|libGLdispatch|libGLESv2|libdrm|libgbm|libX11|libX11-xcb|libxcb|libxcb-glx|libXau|libXdmcp|libXext|libXrender|libfontconfig|libfreetype|libz|libexpat|libuuid|libbsd|libmd)\.so'
elves() { find "$stage" -path "$stage/python" -prune -o -type f \( -name '*.so*' -o -perm -u+x \) -print | while read -r f; do
    [[ "$(head -c 4 "$f")" == $'\x7fELF' ]] && echo "$f"; done; }
known=
if [[ "$arch" == x86_64 ]]; then known="$(ldconfig -p)"; fi
from_system=()
missing=()
fetched=1
while ((fetched)); do # libraries need libraries of their own
    fetched=0
    while read -r file; do
        for name in $(patchelf --print-needed "$file"); do
            [[ -e "$stage/lib/$name" || -e "$(dirname "$file")/$name" ]] && continue
            [[ "$name" =~ $system ]] && continue
            if [[ -e "$installed/lib/$name" ]]; then
                cp -L "$installed/lib/$name" "$stage/lib/$name"
            elif [[ "$arch" == aarch64 && -e "$syslib/$name" ]]; then
                cp -L "$syslib/$name" "$stage/lib/$name"
                from_system+=("$name")
            elif [[ "$arch" == aarch64 && -e "/usr/aarch64-linux-gnu/lib/$name" ]]; then
                cp -L "/usr/aarch64-linux-gnu/lib/$name" "$stage/lib/$name"
                from_system+=("$name")
            elif found="$(awk -v n="$name" '$1 == n && /x86-64/ {print $NF; exit}' <<< "$known")" && [[ -n "$found" ]]; then
                cp -L "$found" "$stage/lib/$name"
                from_system+=("$name")
            else
                missing+=("$(basename "$file") needs $name")
                continue
            fi
            fetched=1
        done
    done < <(elves)
done
if ((${#missing[@]})); then
    printf 'Not in the package and not on every desktop:\n'; printf '  %s\n' "${missing[@]}"; exit 1
fi
((${#from_system[@]})) && echo "from this system: ${from_system[*]}"

# Kept, not published: the places a crash report (.crash) names are found in these.
mkdir -p "$out/symbols"
cp "$stage/BrokenLiquid" "$stage/blcli" "$out/symbols/"

# Each looks for the others in lib/, wherever the folder is.
while read -r file; do
    case "$file" in
        "$stage"/lib/*) rpath='$ORIGIN' ;;
        "$stage"/*/*) rpath='$ORIGIN/../lib' ;;
        *) rpath='$ORIGIN/lib' ;;
    esac
    "$strip" --strip-unneeded "$file"
    patchelf --set-rpath "$rpath" "$file"
done < <(elves)
echo "$(elves | wc -l) programs and libraries, all they need is there"

# --- Do they run with nothing else? ---------------------------------------------------------------
test="$here/build/package-linux$suffix-test"
rm -rf "$test"
mkdir -p "$test"
# When one of them crashes: its report, with the lines of our own code from the symbols.
crash_reports() {
    local code=$? report line
    ((code)) || return 0
    [[ ! -s "$test/window.log" ]] || tail -n 40 "$test/window.log"
    while read -r report; do
        echo "--- $(basename "$report")"
        while IFS= read -r line; do
            printf '%s\n' "$line"
            if [[ "$line" =~ /(BrokenLiquid|blcli)\(\+(0x[0-9a-f]+)\) && -e "$out/symbols/${BASH_REMATCH[1]}" ]]; then
                addr2line -Cfpe "$out/symbols/${BASH_REMATCH[1]}" "${BASH_REMATCH[2]}" | sed 's/^/    /' || true
            fi
        done < "$report"
    done < <(find "$test" "$stage" -name '*.crash' 2>/dev/null)
}
trap crash_reports EXIT
cat > "$test/test.py" <<'EOF'
import sys, ssl, sqlite3, ctypes
import os
import brokenliquid as bl
os.chdir(os.path.dirname(__file__))
part = bl.new_part()
sk = part.sketch()
sk.rectangle_center((0, 0), 80, 50)
base = part.extrude(sk, 10)
part.hole(base.end_cap, [(0, 0)], size="M6")
part.save("test.blpart")
part.export("test.step")
bl.auto_drawing(part).export("test.pdf")
print("made with", sys.version.split()[0])
EOF
clean=(env -i HOME="$test/home" PATH=/usr/bin:/bin LANG=C.UTF-8)
if [[ "$arch" == aarch64 ]]; then
    while IFS= read -r -d '' binary; do
        if [[ "$(head -c 4 "$binary")" == $'\x7fELF' ]]; then
            readelf -h "$binary" | grep -q 'Machine:.*AArch64' || { echo "Wrong architecture: $binary"; exit 1; }
        fi
    done < <(find "$stage" -type f -print0)
    run_arm=("${clean[@]}" QT_QPA_PLATFORM=offscreen timeout 60s qemu-aarch64 -L /usr/aarch64-linux-gnu
             -E "LD_LIBRARY_PATH=$syslib")
    "${run_arm[@]}" "$stage/blcli" run "$test/test.py"
else
    "${clean[@]}" QT_QPA_PLATFORM=offscreen "$stage/AppRun" --cli run "$test/test.py"
fi
if [[ "$arch" == aarch64 ]]; then
    "${run_arm[@]}" "$stage/BrokenLiquid" --new-instance --nosplash --smoke-test "$test/window.png" \
        --smoke-demo help-update 2>"$test/window.log"
    grep -F 'update 9.0.0: standalone, install button hidden' "$test/window.log"
elif [[ "${QT_QPA_PLATFORM:-}" == offscreen ]]; then
    "${clean[@]}" QT_QPA_PLATFORM=offscreen timeout 20s "$stage/AppRun" --new-instance --nosplash \
        --smoke-test "$test/window.png" --smoke-demo help-update 2>"$test/window.log"
    grep -F 'update 9.0.0: standalone, install button hidden' "$test/window.log"
elif command -v xvfb-run >/dev/null; then
    "${clean[@]}" xvfb-run -a -s '-screen 0 1600x1000x24' \
        "$stage/AppRun" --new-instance --nosplash --smoke-test "$test/window.png" "$test/test.blpart"
    echo "Both programs run on their own (window: $test/window.png)"
else
    echo "blcli runs on its own (xvfb-run is needed to try the window)"
fi
rm -rf "$stage/userdata" "$test/home"

# --- What is downloaded ---------------------------------------------------------------------------
tar -C "$out" -czf "$out/BrokenLiquid-$version-linux-$arch.tar.gz" BrokenLiquid
tar -C "$out" -czf "$out/BrokenLiquid-$version-linux$suffix-symbols.tar.gz" symbols
rm -rf "$out/symbols"
# The AppImage: appimagetool from $BL_APPIMAGETOOL, the PATH or .toolchain/appimage, with the runtime it
# puts in front of the folder (runtime-x86_64) from beside it; without one there, it downloads one.
tool="${BL_APPIMAGETOOL:-$(command -v appimagetool || true)}"
if [[ -z "$tool" && -x "$here/.toolchain/appimage/appimagetool-x86_64.AppImage" ]]; then
    tool="$here/.toolchain/appimage/appimagetool-x86_64.AppImage"
fi
if [[ "$arch" == aarch64 ]]; then
    tool="${BL_APPIMAGETOOL:-$here/.toolchain/appimage/appimagetool-aarch64.AppImage}"
    runtime="$(dirname "$tool")/runtime-aarch64"
    image="$out/BrokenLiquid-aarch64.AppImage"
    # Run the ARM64 packer under QEMU and let it use the host's mksquashfs.
    mkdir -p "$test/packer" "$test/image"
    (cd "$test/packer" && qemu-aarch64 "$tool" --appimage-extract >/dev/null)
    tools="$test/packer/squashfs-root/usr/bin"
    # The validator shipped with the packer also needs QEMU.
    printf '#!/bin/sh\nexec qemu-aarch64 "%s" "$@"\n' "$tools/desktop-file-validate" > "$test/desktop-file-validate"
    chmod +x "$test/desktop-file-validate"
    PATH="$test:$PATH" ARCH=aarch64 qemu-aarch64 "$tools/appimagetool" \
        --no-appstream --runtime-file "$runtime" "$stage" "$image"
    (cd "$test/image" && qemu-aarch64 "$image" --appimage-extract >/dev/null)
    "${run_arm[@]}" "$test/image/squashfs-root/blcli" run "$test/test.py"
    rm -rf "$test/home"
elif [[ -n "$tool" ]]; then
    runtime=()
    if [[ -e "$(dirname "$tool")/runtime-x86_64" ]]; then
        runtime=(--runtime-file "$(dirname "$tool")/runtime-x86_64")
    fi
    image="$out/BrokenLiquid-x86_64.AppImage"
    # Where there is no FUSE (a container, WSL), an AppImage unpacks itself and runs from there.
    APPIMAGE_EXTRACT_AND_RUN=1 ARCH=x86_64 "$tool" --no-appstream "${runtime[@]}" "$stage" "$image"
    unpacked=()
    [[ -e /dev/fuse ]] || unpacked=(APPIMAGE_EXTRACT_AND_RUN=1)
    "${clean[@]}" "${unpacked[@]}" QT_QPA_PLATFORM=offscreen "$image" --cli run "$test/test.py"
    rm -rf "$test/home"
    echo "The AppImage runs"
else
    echo "No AppImage: appimagetool was not found (BL_APPIMAGETOOL, the PATH or .toolchain/appimage)"
fi
for package in "${packages[@]}"; do
    bash "$here/scripts/linux/managed.sh" "$package" "$out" "$version" "$arch"
done
(cd "$out" && shopt -s nullglob && sha256sum -- *.tar.gz *.AppImage *.deb *.rpm *.flatpak > SHA256SUMS.txt)
echo
du -sh "$stage" | awk '{print "Installed: " $1}'
ls -lh "$out" | awk 'NR > 1 && $NF != "BrokenLiquid" {print $NF, $5}'
