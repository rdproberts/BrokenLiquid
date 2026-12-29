#!/usr/bin/env bash
# Builds what Mac users download, in build/package-mac:
#   BrokenLiquid.app           the app, with every library it needs
#   BrokenLiquid-arm64.dmg     the same as a disk image, to drag into Applications
#   symbols/                   the programs before stripping: kept, to read crash reports with
#   SHA256SUMS.txt
#
# It is signed for no one in particular ("-"): macOS asks before it opens the app the first time.
# The packaged programs are run once from a folder that is not the build's.
#
#   scripts/mac/package.sh [--no-build] [mac-dev|mac-release]
# (The bash of macOS is version 3.2: no mapfile, no associative arrays.)
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build=yes
if [[ "${1:-}" == --no-build ]]; then build=no; shift; fi
preset="${1:-mac-release}"
bin="$here/build/$preset/bin"
installed="$here/build/$preset/vcpkg_installed/arm64-osx-rel"
status="$here/build/$preset/vcpkg_installed/vcpkg/status"
out="$here/build/package-mac"
app="$out/BrokenLiquid.app"
contents="$app/Contents"
frameworks="$contents/Frameworks"
if [[ "$build" == yes ]]; then
    "$here/scripts/mac/build.sh" --no-tests "$preset"
fi
version="$(sed -nE 's/^[[:space:]]+VERSION ([0-9][^ ]*).*/\1/p' "$here/CMakeLists.txt" | head -1)"
minimum="$(sed -nE 's/^set\(VCPKG_OSX_DEPLOYMENT_TARGET ([0-9.]+)\)/\1/p' "$here/cmake/triplets/arm64-osx-rel.cmake")"
echo "=== BrokenLiquid $version, macOS $minimum or newer ==="

# --- The bundle -----------------------------------------------------------------------------------
rm -rf "$out"
mkdir -p "$contents/MacOS" "$contents/PlugIns" "$contents/Resources" "$frameworks" "$out/symbols"
cp "$bin/BrokenLiquid" "$bin/blcli" "$contents/MacOS/"
cp "$bin/BrokenLiquid" "$bin/blcli" "$out/symbols/"
cp -R "$bin/python" "$contents/Resources/python"
for folder in iconengines imageformats platforms styles tls; do
    [[ -d "$installed/Qt6/plugins/$folder" ]] || continue
    mkdir "$contents/PlugIns/$folder"
    cp "$installed/Qt6/plugins/$folder"/*.dylib "$contents/PlugIns/$folder/"
done
printf '[Paths]\nPlugins = PlugIns\n' > "$contents/Resources/qt.conf"
cp "$here/LICENSE" "$contents/Resources/LICENSE.txt"

iconset="$out/BrokenLiquid.iconset"
mkdir "$iconset"
for size in 16 32 128 256 512; do
    sips -s format png -Z "$size" "$here/resources/app/app.svg" --out "$iconset/icon_${size}x$size.png" >/dev/null
    sips -s format png -Z "$((size * 2))" "$here/resources/app/app.svg" --out "$iconset/icon_${size}x$size@2x.png" >/dev/null
done
iconutil --convert icns --output "$contents/Resources/BrokenLiquid.icns" "$iconset"
rm -rf "$iconset"

documents=
types=
for kind in part:blpart assembly:blasm drawing:bldraw; do
    name="${kind%%:*}"
    id="io.github.rdproberts.BrokenLiquid.$name"
    documents+="<dict><key>CFBundleTypeName</key><string>BrokenLiquid $name</string>"
    documents+="<key>CFBundleTypeRole</key><string>Editor</string><key>LSHandlerRank</key><string>Owner</string>"
    documents+="<key>LSItemContentTypes</key><array><string>$id</string></array></dict>"
    types+="<dict><key>UTTypeIdentifier</key><string>$id</string>"
    types+="<key>UTTypeDescription</key><string>BrokenLiquid $name</string>"
    types+="<key>UTTypeConformsTo</key><array><string>public.data</string></array><key>UTTypeTagSpecification</key>"
    types+="<dict><key>public.filename-extension</key><array><string>${kind##*:}</string></array></dict></dict>"
done
sed -e "s|@VERSION@|$version|g" -e "s|@MINIMUM@|$minimum|" -e "s|@DOCUMENTS@|$documents|" -e "s|@TYPES@|$types|" \
    "$here/scripts/mac/Info.plist.in" > "$contents/Info.plist"
plutil -convert xml1 "$contents/Info.plist"

# --- Licences -------------------------------------------------------------------------------------
licences="$contents/Resources/licenses"
mkdir "$licences"
version_of() { awk -v p="Package: $1" '$0 == p {f = 1; next} f && /^Version:/ {print $2; exit} /^$/ {f = 0}' "$status"; }
rows=
for copyright in "$installed"/share/*/copyright; do
    name="$(basename "$(dirname "$copyright")")"
    [[ "$name" =~ ^(vcpkg-|gtest$|pkgconf$|egl-registry$|opengl) ]] && continue
    cp "$copyright" "$licences/$name.txt"
    rows+="$(printf '  %-18s %s' "$name" "$(version_of "$name")")"$'\n'
done
cat > "$licences/README.txt" <<EOF
BrokenLiquid $version is free software under the MIT licence (LICENSE.txt in the folder above).

It is built with the libraries below. The licence of each is in the file of its name in this folder.

$rows
Qt $(version_of qtbase) (qtbase, qtsvg) is used under the GNU Lesser General Public License, version 3, and Open CASCADE
Technology $(version_of opencascade) (opencascade) under the GNU Lesser General Public License, version 2.1, with the Open
CASCADE exception. Both are separate shared libraries (Contents/Frameworks/libQt6*.dylib and libTK*.dylib,
and Contents/PlugIns): you may replace them with your own builds of the same version, and sign the app
again (codesign --force --deep --sign - BrokenLiquid.app).

Their sources, unchanged but for the patches of the vcpkg ports named here:
  Qt                 https://download.qt.io/archive/qt/
  Open CASCADE       https://github.com/Open-Cascade-SAS/OCCT
  Ports and patches  https://github.com/microsoft/vcpkg (the commit is "builtin-baseline" in vcpkg.json);
                     that of opencascade is in cmake/ports of BrokenLiquid's own source
BrokenLiquid's own source, with everything needed to build all of it:
  https://github.com/rdproberts/BrokenLiquid
EOF

# --- The libraries --------------------------------------------------------------------------------
# Python's modules are complete already (scripts/pack_python.py).
binaries() { find "$contents/MacOS" "$contents/PlugIns" "$frameworks" -type f; }
needed_by() { otool -L "$1" | sed -nE '2,$s/^[[:space:]]+(.*) \(compatibility.*/\1/p'; }
missing=()
fetched=1
while ((fetched)); do # libraries need libraries of their own
    fetched=0
    while read -r file; do
        while read -r library; do
            name="$(basename "$library")"
            case "$library" in /usr/lib/*|/System/*) continue ;; esac
            [[ -e "$frameworks/$name" || "$name" == "$(basename "$file")" ]] && continue
            if [[ -e "$installed/lib/$name" ]]; then
                # Once, under its full name: the shorter ones are links here too, or two copies would load.
                real="$(basename "$(readlink -f "$installed/lib/$name")")"
                [[ -e "$frameworks/$real" ]] || cp "$installed/lib/$real" "$frameworks/$real"
                [[ "$name" == "$real" ]] || ln -s "$real" "$frameworks/$name"
                fetched=1
            else
                missing+=("$(basename "$file") needs $library")
            fi
        done < <(needed_by "$file")
    done < <(binaries)
done
if ((${#missing[@]})); then
    printf 'Not in the package and not part of macOS:\n'; printf '  %s\n' "${missing[@]}"; exit 1
fi

# Each finds the others in Frameworks, wherever the app is, and nowhere else.
while read -r file; do
    chmod u+w "$file"
    strip -x "$file" 2> >(grep -v 'invalidate the code signature' >&2)
    changes=()
    case "$file" in
        "$frameworks"/*) wanted=@loader_path; changes+=(-id "@rpath/$(basename "$file")") ;;
        "$contents"/PlugIns/*) wanted=@loader_path/../../Frameworks ;;
        *) wanted=@executable_path/../Frameworks ;;
    esac
    there=no
    while read -r old; do
        if [[ "$old" == "$wanted" ]]; then there=yes; else changes+=(-delete_rpath "$old"); fi
    done < <(otool -l "$file" | awk '$2 == "LC_RPATH" {f = 1} f && $1 == "path" {sub(/^ *path /, ""); sub(/ \(offset [0-9]+\)$/, ""); print; f = 0}' | sort -u)
    [[ "$there" == yes ]] || changes+=(-add_rpath "$wanted")
    while read -r library; do
        name="$(basename "$library")"
        case "$library" in /usr/lib/*|/System/*|"@rpath/$name") continue ;; esac
        [[ -e "$frameworks/$name" ]] && changes+=(-change "$library" "@rpath/$name")
    done < <(needed_by "$file")
    ((${#changes[@]})) || continue
    install_name_tool "${changes[@]}" "$file" 2> >(grep -v 'invalidate the code signature' >&2)
done < <(binaries)

# A library built for a newer macOS than the app says it runs on would stop it there.
while read -r file; do
    needs="$(otool -l "$file" | awk '$1 == "minos" {print $2; exit}')"
    if [[ -n "$needs" && "$(printf '%s\n%s\n' "$needs" "$minimum" | sort -V | tail -1)" != "$minimum" ]]; then
        echo "$(basename "$file") needs macOS $needs"; exit 1
    fi
done < <(binaries; find "$contents/Resources/python/DLLs" -type f)

# From the inside out: the signature of the app covers those of its parts.
while read -r file; do
    codesign --force --sign - "$file" 2> >(grep -v 'replacing existing signature' >&2)
done < <(find "$frameworks" "$contents/PlugIns" -type f; echo "$contents/MacOS/blcli")
codesign --force --sign - "$app"
codesign --verify --deep --strict "$app"
echo "$(binaries | wc -l | tr -d ' ') programs and libraries, all they need is there"

# --- The disk image -------------------------------------------------------------------------------
image="$out/BrokenLiquid-arm64.dmg"
mkdir "$out/image"
cp -R "$app" "$out/image/"
ln -s /Applications "$out/image/Applications"
hdiutil create -quiet -volname BrokenLiquid -srcfolder "$out/image" -fs HFS+ -format UDZO "$image"
rm -rf "$out/image"

# --- Do they run with nothing else? ---------------------------------------------------------------
# From the disk image, with a home folder of their own, and no library from outside the app and macOS.
test="$(cd "$(mktemp -d "${TMPDIR:-/tmp}/bl-package.XXXXXX")" && pwd -P)" # as the loader writes it
clean_up() {
    local code=$?
    if ((code)); then tail -n 40 "$test"/*.log 2>/dev/null || true; fi
    hdiutil detach -quiet "$test/volume" 2>/dev/null || true
    [[ -d "$test/volume/BrokenLiquid.app" ]] || rm -rf "$test"
}
trap clean_up EXIT
mkdir "$test/home" "$test/volume"
hdiutil attach -quiet -nobrowse -readonly -mountpoint "$test/volume" "$image"
cat > "$test/test.py" <<'EOF'
import ctypes, os, sqlite3, ssl, sys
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
programs="$test/volume/BrokenLiquid.app/Contents/MacOS"
clean=(env -i HOME="$test/home" TMPDIR="$test" PATH=/usr/bin:/bin LANG=en_US.UTF-8 DYLD_PRINT_LIBRARIES=1)

"${clean[@]}" QT_QPA_PLATFORM=offscreen "$programs/blcli" run "$test/test.py" 2>"$test/blcli.log"
"${clean[@]}" "$programs/BrokenLiquid" --new-instance --nosplash --smoke-test "$test/window.png" "$test/test.blpart" \
    >"$test/window.log" 2>&1
[[ -s "$test/window.png" ]]
if outside="$(sed -nE 's/^dyld\[[0-9]+\]: <[^>]*> (.*)/\1/p' "$test"/*.log | grep -vE "^(/usr/lib/|/System/|$test/volume/)")"; then
    printf 'Loaded from outside the app:\n%s\n' "$outside"; exit 1
fi
cp "$test/window.png" "$out/window.png"
echo "Both programs run from the disk image (window: $out/window.png)"

(cd "$out" && shasum -a 256 ./*.dmg | sed 's|\./||' > SHA256SUMS.txt)
du -sh "$app" | awk '{print "Installed: " $1}'
du -h "$image" | awk '{print "Disk image: " $1}'
