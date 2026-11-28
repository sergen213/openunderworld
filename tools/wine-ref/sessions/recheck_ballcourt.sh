#!/bin/sh
# Re-measure of two l4_ballcourt rows taken before the wall-clock holds (REFERENCE_COMPARISON M65, M56).
#   fall-<h>.txt   Lara lifted once (`pole lara`, she falls from rest) h above her start floor, `enemy hp` every 5 ms,
#                  refilled to 1000 after each landing (HEAL=1001): the fall damage at h = 1290 / 1500 / 2000 (M65)
#   push.txt / push.watch   push block 6504: Lara 300 from its centre facing it (`ref tp`, `pole yaw`), E held 0.3 ..
#                  10 s, W 2 .. 6 s (push), S 6.5 .. 9.5 s (pull); `pole watch` Lara + block every 100 ms (M56; the
#                  2026-11-10 trial a of gameplaygoal/pushblocks/wine2.sh)
# Usage: OU_WREF_DIR=... WINEPREFIX=... OU_WREF_CPUS=... OUT=dir sessions/recheck_ballcourt.sh
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
: "${OUT:=$OU_WREF_DIR/out}"; mkdir -p "$OUT"
W="$WREF_SRC/w.sh"
"$WREF_SRC/start-kwin.sh" || exit 1
"$WREF_SRC/newgame.sh" > "$OUT/newgame-ballcourt.log" 2>&1
"$W" wmem goto l4_ballcourt; sleep 100
"$W" pole dump -1 6504 > "$OUT/start-ballcourt.txt"
set -- $(grep '^-1 ' "$OUT/start-ballcourt.txt" | tr -d '\r' | sed 's/.* pos //')
[ -n "$3" ] || { echo "no player" >&2; "$WREF_SRC/stop.sh"; exit 1; }
X=$1 Y=$2 Z=$3
for h in 1290 1500 2000; do
    ( sleep 0.3; "$W" pole lara $X $Y $(awk -v z="$Z" -v h=$h 'BEGIN { printf "%.2f", z + h }') ) > /dev/null 2>&1 &
    HEAL=1001 "$W" enemy hp 4000 5 > "$OUT/fall-$h.txt"; wait; sleep 1
done
LINE=$("$W" pole dump 6504 | grep '^6504 ' | tr -d '\r')
BX=$(echo "$LINE" | sed 's/.* pos //' | cut -d' ' -f1) BY=$(echo "$LINE" | sed 's/.* pos //' | cut -d' ' -f2)
BZ=$(echo "$LINE" | sed 's/.* pos //' | cut -d' ' -f3) BA=$(echo "$LINE" | sed 's/.* rot //' | cut -d' ' -f3)
set -- $(awk -v x="$BX" -v y="$BY" -v z="$BZ" -v a="$BA" 'BEGIN { printf "%.2f %.2f %.2f %.5f", x - 300 * cos(a), y - 300 * sin(a), z + 15, a + 1.5707963 }')
echo "spot $*" >> "$OUT/start-ballcourt.txt"
"$W" ref tp $1 $2 $3 400 > /dev/null; "$W" pole yaw $4; sleep 0.3
"$W" ref tp $1 $2 $3 300 > /dev/null; "$W" pole yaw $4; sleep 1.5
"$W" pole dump -1 6504 >> "$OUT/start-ballcourt.txt"
"$W" pole watch 115 100 -1 6504 > "$OUT/push.watch" 2>&1 &
GOD=1 "$W" ref trace 10500 45:300:10000 57:2000:6000 53:6500:9500 > "$OUT/push.txt"; wait
"$WREF_SRC/shot.sh" "$OUT/push.png"
"$WREF_SRC/stop.sh"
