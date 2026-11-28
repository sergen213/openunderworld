#!/bin/sh
# Re-measure of the WineSweep10 l4_traprooms hazards (REFERENCE_COMPARISON M67 / M68) with the wall-clock `ref tpv`
# holds (WineSweep10's holds counted 1 ms sleeps and could run out early under load).
# tru.exe frame: tru = ours + (-7341.9, 25802.0, -7298.2). `enemy hp` logs health every 5 ms (and every teleport).
#   PART=a  jet.txt     floor jet 5871 (tru 6687.9, 6208.2), held 25 s, refilled under 300 (M68)
#           crush5885.txt  house entry (tru -7286.9, 7702.0) held 1.5 s, then between the jaws of 5885
#                       (tru -7285.5, 7026.1) held 8 s (M67; the hit kills, so it comes last)
#   PART=b  crush5890.txt  entry 1.5 s, then between the jaws of 5890 (tru -7285.5, 3827.4) held 8 s
# Usage: OU_WREF_DIR=... WINEPREFIX=... OU_WREF_CPUS=... OUT=dir PART=a|b sessions/recheck_traprooms.sh
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
: "${OUT:=$OU_WREF_DIR/out}" "${PART:=a}"; mkdir -p "$OUT"
W="$WREF_SRC/w.sh"
"$WREF_SRC/start-kwin.sh" || exit 1
"$WREF_SRC/newgame.sh" > "$OUT/newgame-$PART.log" 2>&1
"$W" wmem goto l4_traprooms; sleep 100
"$W" pole dump -1 > "$OUT/start-$PART.txt"
crush() { # $1 out, $2 jaw y
    ( "$W" ref tpv -7286.9 7702.0 -898.0 1500; "$W" ref tpv -7285.5 "$2" -938.0 8000 ) > /dev/null 2>&1 &
    "$W" enemy hp 11000 5 > "$1"; wait
}
if [ "$PART" = a ]; then
    ( "$W" ref tpv 6687.9 6208.2 -938.0 25000 ) > /dev/null 2>&1 &
    PDX=638 HEAL=300 "$W" enemy hp 26000 5 > "$OUT/jet.txt"; wait
    crush "$OUT/crush5885.txt" 7026.1
else
    crush "$OUT/crush5890.txt" 3827.4
fi
"$W" pole dump -1 > "$OUT/end-$PART.txt"
"$WREF_SRC/stop.sh"
