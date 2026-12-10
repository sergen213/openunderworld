#!/bin/sh
# Session child of the private compositor: publish its Xwayland DISPLAY (and, for compositor screenshots, its Wayland socket
# and D-Bus session as OU_WREF_WAYLAND / OU_WREF_DBUS: never exported by wref_display), then keep the session alive.
printf 'DISPLAY=%s\nOU_WREF_WAYLAND=%s\nOU_WREF_DBUS=%s\n' "$DISPLAY" "$WAYLAND_DISPLAY" "$DBUS_SESSION_BUS_ADDRESS" > "$OU_WREF_DIR/display.env"
exec sleep infinity
