#!/bin/sh
# shotc.sh OUT.png: screenshot of tru.exe's window taken by the private compositor (KWin ScreenShot2 through spectacle),
# cropped to the window. Unlike shot.sh (XGetImage on the Xwayland window) it cannot return an older frame when
# Xwayland hands the game's presented buffers to the compositor without copying them into the window (seen 2026-12-10:
# a cine_frames.sh shot of 080_tha_yacht frame 100 held frame 0's picture).
WREF_SRC=$(cd "$(dirname "$0")" && pwd); . "$WREF_SRC/env.sh"; wref_display || exit 1
W=$(xdotool search --name '^Tomb Raider: Underworld$' | head -1)
eval "$(xdotool getwindowgeometry --shell "$W")"
T=$(mktemp --suffix=.png)
env -u DISPLAY WAYLAND_DISPLAY="$OU_WREF_WAYLAND" DBUS_SESSION_BUS_ADDRESS="$OU_WREF_DBUS" timeout 20 spectacle -b -n -f -o "$T" > /dev/null 2>&1
magick "$T" -crop "${WIDTH}x${HEIGHT}+${X}+${Y}" +repage "$1"; rc=$?
rm -f "$T"; exit $rc
