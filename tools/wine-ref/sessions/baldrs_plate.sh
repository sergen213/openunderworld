#!/bin/sh
# l1_baldrs_tomb press plate 221 and the lock it moves (REFERENCE_COMPARISON M55; docs/GAMEPLAY.md "Tomb gate 45"):
# how fast the plate goes down under Lara and back up, how fast lock 70 follows. Lara is dropped onto the plate's
# origin from 100 above (`ref tp` 300 ms, then free), stands there 8 s, is put 600 west of it (`ref tp`) and left 8 s.
# `pole watch` samples Lara, plates 221 / 219, locks 70, gate 45 every 50 ms (plate.watch).
# Usage: OU_WREF_DIR=... WINEPREFIX=... OU_WREF_CPUS=... OUT=dir sessions/baldrs_plate.sh
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
: "${OUT:=$OU_WREF_DIR/out}"; mkdir -p "$OUT"
W="$WREF_SRC/w.sh"
"$WREF_SRC/start-kwin.sh" || exit 1
"$WREF_SRC/newgame.sh" > "$OUT/newgame-baldrs.log" 2>&1
"$W" wmem goto l1_baldrs_tomb; sleep 100
"$W" pole dump -1 221 219 70 45 > "$OUT/start-baldrs.txt"
"$W" wmem inst > "$OUT/inst-baldrs.txt"
set -- $(grep '^221 ' "$OUT/start-baldrs.txt" | tr -d '\r' | sed 's/.* pos //')
[ -n "$2" ] || { echo "no plate 221" >&2; "$WREF_SRC/stop.sh"; exit 1; }
X=$1 Y=$2 ZT=$(awk -v z="$3" 'BEGIN { printf "%.2f", z + 100 }') XO=$(awk -v x="$1" 'BEGIN { printf "%.2f", x - 600 }')
"$W" pole watch 380 50 -1 221 219 70 45 > "$OUT/plate.watch" 2>&1 &
sleep 1; GOD=1 "$W" ref tp $X $Y $ZT 300 > /dev/null; sleep 8
"$WREF_SRC/shot.sh" "$OUT/plate-on.png"
GOD=1 "$W" ref tp $XO $Y $ZT 300 > /dev/null; sleep 9; wait
"$W" pole dump -1 221 219 70 45 > "$OUT/end-baldrs.txt"
"$WREF_SRC/stop.sh"
