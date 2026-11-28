#!/bin/sh
# l4_ballcourt_poachers.sh [part]: l4_ballcourt "combat 4" after the births (sessions/l4_ballcourt_combat.sh), the traces
# of docs/REFERENCE_COMPARISON.md M44 / M45 batch 12 (2026-11-28): the poachers against the panther, the poachers'
# fire at Lara, who fires.
#
#   SAVE=<chapter-4 .TRUSave> sessions/l4_ballcourt_poachers.sh start   compositor, boot, LOAD GAME slot 1 (the save, at
#                                                                        l4_trailstart), goto l4_ballcourt, `cross` of
#                                                                        l4_ballcourt_combat.sh (births + 70 s idle:
#                                                                        bc-idle.txt), then `shot`
#   sessions/l4_ballcourt_poachers.sh shot     Lara 1080 below / beside poacher_long_range 6538 on the lower court
#                                              (tru (-16373, 1457, -12900)): `enemy watch` 30 s (heals under 600) and
#                                              `enemy fight` 30 s (HEAL=300): her hurts and the AI states at each shot
#
# A death reloads the chapter's checkpoint (6120, far east: no enemies), so every logger here refills her health; after
# one run `start` again. Frame: tru = ours + (5881.3, -10787.3, -15435.9) (l4_ballcourt_combat.sh).
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); WR=$WREF_SRC; . "$WR/env.sh"; wref_private_prefix
W="$WR/w.sh"; M="$WR/menu.sh"; O=$OU_WREF_DIR
case "${1:-start}" in
start)
    "$WR/start-kwin.sh" || exit 1
    [ -n "$SAVE" ] && $M install --only "$SAVE"
    $M boot > /dev/null && $M load 1 || exit 1
    $W wmem goto l4_ballcourt > /dev/null; sleep 90
    $W wmem state
    "$WR/sessions/l4_ballcourt_combat.sh" cross
    "$0" shot ;;
shot)
    $W enemy list | grep -E 'cat_|poacher'
    $W ref tpv -16373 1457 -12900 1500 > /dev/null; sleep 1
    timeout 45 $W enemy watch 30000 50 6532 6537 6538 6539 > "$O/bc-shooter-watch.txt"
    HEAL=300 timeout 45 $W enemy fight 30000 5 6532 6537 6538 6539 > "$O/bc-shooter-fight.txt"
    grep -E 'hurt|heal' "$O/bc-shooter-watch.txt" "$O/bc-shooter-fight.txt" ;;
*)
    echo "unknown part $1" >&2; exit 2 ;;
esac
