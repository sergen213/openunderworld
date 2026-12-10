#!/bin/sh
# Start tru.exe on the private compositor as the systemd unit $WREF_TRU_UNIT (DXVK d3d9, the GOG wrapper off).
# TRACE_FILE (a Windows path, e.g. Z:\...\tru.trace) is passed on for an apitrace d3d9.dll wrapper in OU_TRU_DIR
# (sessions/render_capture.sh). Wine audio is off (winepulse.drv / winealsa.drv disabled) so runs stay off the speakers; TRU_WINE_AUDIO=1 keeps the drivers for runs that route audio privately. OU_WREF_CPUS (default 0-3) is the taskset CPU list: tru.exe's CPUCount 0x4A21D0
# overflows its stack with 32 CPUs, and parallel harnesses each take their own four CPUs.
WREF_SRC=$(cd "$(dirname "$0")" && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix; wref_display || exit 1
systemctl --user stop "$WREF_TRU_UNIT" 2>/dev/null; systemctl --user reset-failed "$WREF_TRU_UNIT" 2>/dev/null
AUDIO_OFF=";winepulse.drv=d;winealsa.drv=d"; [ "${TRU_WINE_AUDIO:-0}" = 1 ] && AUDIO_OFF=
systemd-run --user --unit="$WREF_TRU_UNIT" -q -p MemoryMax=8G --working-directory="$OU_TRU_DIR" \
    -E DISPLAY="$DISPLAY" -E WAYLAND_DISPLAY= -E WINEPREFIX="$WINEPREFIX" -E WINEDEBUG=-all -E DXVK_LOG_LEVEL=none \
    -E WINEDLLOVERRIDES="d3d9=n;dxwrapper=d${AUDIO_OFF}" -E PATH="$PATH" -E XDG_RUNTIME_DIR="$XDG_RUNTIME_DIR" \
    ${TRACE_FILE:+-E TRACE_FILE="$TRACE_FILE"} \
    taskset -c "${OU_WREF_CPUS:-0-3}" wine ./tru.exe "$@"
