#!/usr/bin/env bash
# Runs the app's demos and saves a picture of the window after each, to look through: the quickest way to
# see whether the 3D view, the sketches and the drawings come out right (docs/MAC.md).
#   scripts/mac/pictures.sh [mac-dev|mac-release] [demo...]     into build/<preset>/pictures
# A window opens and closes for each. Settings go into a folder of their own, not into the user's.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
preset="${1:-mac-dev}"
shift || true
demos=("$@")
if ((${#demos[@]} == 0)); then
    demos=(home part part-fillet part-section-keys part-style-wireframe part-thread part-render measure
           section-right sketch-edit sketch-splines sketch-text assembly-mate assembly-explode assembly-motion
           drawing drawing-section python help)
fi
out="$here/build/$preset/pictures"
mkdir -p "$out/user"
export XDG_CONFIG_HOME="$out/user" XDG_DATA_HOME="$out/user"
failed=0
for demo in "${demos[@]}"; do
    options=(--smoke-test "$out/$demo.png")
    [[ "$demo" == home ]] || options+=(--smoke-demo "$demo")
    case "$demo" in measure|section*) options+=("$out/part.blpart") ;; esac # on the bracket the part demo saves
    "$here/build/$preset/bin/BrokenLiquid" "${options[@]}" > "$out/$demo.txt" 2>&1 &
    pid=$!
    waited=0
    while kill -0 "$pid" 2>/dev/null; do # macOS has no timeout(1)
        if ((waited >= 90)); then kill "$pid" 2>/dev/null || true; break; fi
        sleep 1
        waited=$((waited + 1))
    done
    code=0
    wait "$pid" || code=$?
    if ((code == 0)) && [[ -s "$out/$demo.png" ]]; then
        echo "ok      $demo"
    else
        echo "FAILED  $demo (exit code $code, see $out/$demo.txt)"
        tail -n 40 "$out/$demo.txt" | sed 's/^/        /'
        failed=$((failed + 1))
    fi
done
echo "Pictures: $out"
exit $((failed > 0))
