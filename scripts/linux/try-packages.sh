#!/usr/bin/env bash
# Installs the packages of build/package-linux the way people do, runs them and takes them away again
# (docs/RELEASING.md, step 5). Changes the system it runs on: for a virtual machine or a hosted runner.
#   the .deb     on this Debian or Ubuntu (apt-get)
#   the .rpm     in a Fedora container (docker)
#   the Flatpak  for this user (flatpak, with its runtime installed); its window too, under xvfb-run
#
#   scripts/linux/try-packages.sh [deb] [rpm] [flatpak]     all three without a name
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
out="$here/build/package-linux"
id=io.github.rdproberts.BrokenLiquid
version="$(sed -nE 's/^\s+VERSION ([0-9][^ ]*).*/\1/p' "$here/CMakeLists.txt" | head -1)"
(($#)) || set -- deb rpm flatpak
sudo=(sudo); ((EUID)) || sudo=()

work="$(mktemp -d "$HOME/brokenliquid-try.XXXXXX")" # in the home folder: all of it that a Flatpak may see
trap 'rm -rf "$work"' EXIT
chmod 755 "$work"
cat > "$work/try.py" <<'EOF'
import os
import brokenliquid as bl
part = bl.new_part()
sketch = part.sketch()
sketch.rectangle_center((0, 0), 80, 50)
base = part.extrude(sketch, 10)
part.hole(base.end_cap, [(0, 0)], size="M6")
assert 39000 < part.volume < 40000, part.volume
if folder := os.environ.get("TRY_FOLDER"):
    part.save(os.path.join(folder, "try.blpart"))
    part.export(os.path.join(folder, "try.step"))
print("a part of", round(part.volume), "mm3")
EOF

for kind in "$@"; do
    echo "=== $kind ==="
    case "$kind" in
    deb)
        cp "$out/brokenliquid_$version-1_amd64.deb" "$work/try.deb"
        "${sudo[@]}" apt-get install -y -q "$work/try.deb"
        blcli --version | grep -F "BrokenLiquid $version"
        QT_QPA_PLATFORM=offscreen blcli run "$work/try.py"
        "${sudo[@]}" apt-get remove -y -q brokenliquid
        [[ ! -e /opt/brokenliquid && ! -e /usr/bin/brokenliquid ]]
        ;;
    rpm)
        docker run --rm -v "$out:/packages:ro" -v "$work:/work:ro" -e QT_QPA_PLATFORM=offscreen fedora:latest sh -euc "
            dnf install -y -q /packages/brokenliquid-$version-1.x86_64.rpm
            blcli --version | grep -F 'BrokenLiquid $version'
            blcli run /work/try.py
            dnf remove -y -q brokenliquid
            test ! -e /opt/brokenliquid -a ! -e /usr/bin/brokenliquid"
        ;;
    flatpak)
        flatpak install --user --noninteractive "$out/BrokenLiquid-$version-x86_64.flatpak"
        in_flatpak=(flatpak run --user --env=TRY_FOLDER="$work")
        "${in_flatpak[@]}" --env=QT_QPA_PLATFORM=offscreen --command=blcli "$id" run "$work/try.py"
        xvfb-run -a -s '-screen 0 1600x1000x24' "${in_flatpak[@]}" "$id" --new-instance --nosplash \
            --smoke-test "$work/window.png" "$work/try.blpart"
        [[ -s "$work/window.png" ]]
        flatpak uninstall --user --noninteractive "$id"
        ;;
    *) echo "Unknown package: $kind" >&2; exit 2 ;;
    esac
    echo "The $kind installs, runs and goes away again"
done
