#!/bin/sh
# Re-measure of WineSweep10's health regeneration (REFERENCE_COMPARISON M111) with the wall-clock `ref tpv` holds.
# New-game prologue (l3_main_bedroom, no goto). Lara is held alternately outside (tru 5357.8, 6291.0) and in
# `firetriggervolume` 4517 (2126.3, -3559.6), three entries of 2.5 s (300 a burn: 1000 -> 100), then outside for
# 35 s while `enemy hp` logs her health every 5 ms (regen.txt); then the health word is written to 100 and logged
# for 3 s (write.txt: what the regeneration does with a written value).
# Usage: OU_WREF_DIR=... WINEPREFIX=... OU_WREF_CPUS=... OUT=dir sessions/recheck_regen.sh
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
: "${OUT:=$OU_WREF_DIR/out}"; mkdir -p "$OUT"
W="$WREF_SRC/w.sh"
"$WREF_SRC/start-kwin.sh" || exit 1
"$WREF_SRC/newgame.sh" > "$OUT/newgame-regen.log" 2>&1
"$W" pole dump -1 > "$OUT/start-regen.txt"
O="5357.8 6291.0 -2890.4" F="2126.3 -3559.6 -2890.4"
( for i in 1 2 3; do "$W" ref tpv $O 1500; "$W" ref tpv $F 2500; done; "$W" ref tpv $O 35000 ) > /dev/null 2>&1 &
PDX=638 "$W" enemy hp 50000 5 > "$OUT/regen.txt"; wait
( "$W" ref tpv $O 3500 ) > /dev/null 2>&1 &
"$W" enemy hp 3000 5 100 > "$OUT/write.txt"; wait
"$WREF_SRC/stop.sh"
