#!/bin/sh
# Adds BrokenLiquid to this user's menu, with its icon and its file types (.blpart, .blasm, .bldraw);
# `./install.sh --remove` takes them away again. The program stays in this folder: if the folder is
# moved, run this again.
set -eu
here="$(cd "$(dirname "$0")" && pwd)"
data="${XDG_DATA_HOME:-$HOME/.local/share}"
entry="$data/applications/brokenliquid.desktop"
icon="$data/icons/hicolor/256x256/apps/brokenliquid.png"
types="$data/mime/packages/brokenliquid.xml"
refresh() {
    command -v update-mime-database >/dev/null && update-mime-database "$data/mime" || true
    command -v update-desktop-database >/dev/null && update-desktop-database "$data/applications" || true
    command -v gtk-update-icon-cache >/dev/null && gtk-update-icon-cache -q -t "$data/icons/hicolor" 2>/dev/null || true
}
if [ "${1:-}" = "--remove" ]; then
    rm -f "$entry" "$icon" "$types"
    refresh
    echo "BrokenLiquid is no longer in the menu. Its folder is still here: $here"
    exit 0
fi
case "$here" in
    *[\"\`\$\]*) echo "The folder's name has a character a menu entry cannot hold (\" \` \$ \): move it, and run this again." >&2; exit 1 ;;
esac
mkdir -p "$(dirname "$entry")" "$(dirname "$icon")" "$(dirname "$types")"
BL_EXEC="\"$here/AppRun\" %F" awk '/^Exec=/ {print "Exec=" ENVIRON["BL_EXEC"]; next} /^Icon=/ {print "Icon=brokenliquid"; next} {print}'     "$here/brokenliquid.desktop" > "$entry"
cp "$here/brokenliquid.png" "$icon"
cp "$here/brokenliquid-mime.xml" "$types"
refresh
echo "BrokenLiquid is in the menu, and opens .blpart, .blasm and .bldraw files."
echo "For an assistant (MCP), the command is: \"$here/AppRun\" --cli mcp"
