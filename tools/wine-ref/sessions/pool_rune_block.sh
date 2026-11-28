#!/bin/sh
# l4_pool rune block 5609 (ca_pu_thor_debris, a jointless free body; OU-PZL-010): how fast tru.exe drags it.
# Lara is put 430 north (+y) of the block's origin facing it (tru yaw 0 = facing -y), then (keys: 45 E Interact, 53 S,
# 57 W; `ref trace` = Lara per change, `pole watch` = Lara and the block's instance every 100 ms):
#   pull.txt / pull.watch   E held 0.3 .. 9.5 s, S (pull) 2 .. 9 s
#   push.txt / push.watch   from where the pull left her: E held, W (push) 2 .. 6 s
# Usage: OU_WREF_DIR=... WINEPREFIX=... OU_WREF_CPUS=... OUT=dir sessions/pool_rune_block.sh
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
: "${OUT:=$OU_WREF_DIR/out}"; mkdir -p "$OUT"
W="$WREF_SRC/w.sh"
"$WREF_SRC/start-kwin.sh" || exit 1
"$WREF_SRC/newgame.sh" > "$OUT/newgame-pool.log" 2>&1
"$W" wmem goto l4_pool; sleep 100
"$W" pole dump -1 5609 5488 5489 > "$OUT/start-pool.txt"
"$W" wmem inst > "$OUT/inst-pool.txt"
set -- $(grep '^5609 ' "$OUT/start-pool.txt" | tr -d '\r' | sed 's/.* pos //')
[ -n "$2" ] || { echo "no block 5609" >&2; "$WREF_SRC/stop.sh"; exit 1; }
X=$1 Y=$(awk -v y="$2" 'BEGIN { printf "%.2f", y + 430 }') Z=$(awk -v z="$3" 'BEGIN { printf "%.2f", z + 15 }')
echo "spot $X $Y $Z yaw 0" >> "$OUT/start-pool.txt"
"$W" ref tp $X $Y $Z 400 > /dev/null; "$W" pole yaw 0; sleep 0.3
"$W" ref tp $X $Y $Z 300 > /dev/null; "$W" pole yaw 0; sleep 1.5
try() { # $1 label $2 ms $3.. keys
    L=$1 MS=$2; shift 2
    "$W" pole watch $((MS / 100 + 10)) 100 -1 5609 > "$OUT/$L.watch" 2>&1 &
    GOD=1 "$W" ref trace $MS "$@" > "$OUT/$L.txt"
    "$WREF_SRC/shot.sh" "$OUT/$L.png"; wait
    "$W" pole dump -1 5609 >> "$OUT/$L.txt"
}
try pull 10000 45:300:9500 53:2000:9000
try push 7000 45:300:6500 57:2000:6000
"$WREF_SRC/stop.sh"
