#!/bin/sh
# Exercises the actual WineWindow hooks without an NSApplication or a display.
set -eu
root=$(mktemp -d "${TMPDIR:-/tmp}/np-window.XXXXXX")
trap 'rm -rf "$root"' EXIT
clang -fobjc-arc -framework AppKit -framework QuartzCore -mmacosx-version-min=15.0 \
    -Wall -Wextra -Werror "$(dirname "$0")/window-app.m" "$(dirname "$0")/../camera.m" -o "$root/window"
unset NOTPROTON_GAME_SPACE_TRACE NOTPROTON_GAME_SPACE
NOTPROTON_VIRTUAL_DISPLAY=1 "$root/window"
NOTPROTON_GAME_SPACE=0 "$root/window"
