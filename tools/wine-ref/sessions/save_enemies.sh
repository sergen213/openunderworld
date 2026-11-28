#!/bin/sh
# save_enemies.sh [part]: enemies of a tru.exe save loaded through the menus, and an enemy's blows on a standing Lara
# (docs/REFERENCE_COMPARISON.md M40..M46, batch 12, 2026-11-28).
#
#   SAVE=<.TRUSave> sessions/save_enemies.sh start   compositor, boot, LOAD GAME slot 1, then `list`
#   sessions/save_enemies.sh list                    instances with an AI that are enemies (-> $OU_WREF_DIR/se-list.txt)
#   sessions/save_enemies.sh near UID [DX DY DZ]     Lara put at the enemy + (DX, DY, DZ) (default 300 0 60), then
#                                                    `enemy watch` 10 s (AI states) and `enemy fight` 40 s (HEAL=300):
#                                                    its blows as `hurt`, its health, positions (-> se-near-UID.txt)
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); WR=$WREF_SRC; . "$WR/env.sh"; wref_private_prefix
W="$WR/w.sh"; M="$WR/menu.sh"; O=$OU_WREF_DIR
ENEMY='cat_|poacher|thrall|spider|shark|bat_|merc|yeti|naga|tiger|leopard|jaguar|doppel|kraken|soldier'
case "${1:-start}" in
start)
    "$WR/start-kwin.sh" || exit 1
    [ -n "$SAVE" ] && $M install --only "$SAVE"
    $M boot > /dev/null && $M load 1 || exit 1
    sleep 5; "$0" list ;;
list)
    $W wmem state
    $W enemy list | grep -E "$ENEMY" | tee "$O/se-list.txt" ;;
near)
    u=$2; set -- $($W enemy list | awk -v u="$u" '$1 == u { print $3, $4, $5 }')
    [ -n "$1" ] || { echo "no enemy $u" >&2; exit 1; }
    p=$(awk -v x="$1" -v y="$2" -v z="$3" -v dx="${DX:-300}" -v dy="${DY:-0}" -v dz="${DZ:-60}" 'BEGIN { printf "%.1f %.1f %.1f", x + dx, y + dy, z + dz }')
    $W ref tpv $p 1500 > /dev/null; sleep 0.5
    timeout 20 $W enemy watch 10000 50 "$u" > "$O/se-watch-$u.txt"
    HEAL=300 timeout 50 $W enemy fight 40000 5 "$u" > "$O/se-near-$u.txt"
    grep -E 'hurt|hit |heal' "$O/se-near-$u.txt" ;;
*)
    echo "unknown part $1" >&2; exit 2 ;;
esac
