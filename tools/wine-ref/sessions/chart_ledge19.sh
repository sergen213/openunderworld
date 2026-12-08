#!/bin/sh
# Sweep19Ledge: hang / shimmy / hustle / lean traces at ledge 973 with the anim layer, the anim call log and player +0xBF4 / +0xC94 (see docs/re/PLAYER_CHART.md native 78).
# Chart reference corpus, l3_main_bedroom (new-game prologue, its own frame: tru = ours + (9622, 333, -2977)).
# Ledge 973 (the prologue wall, GameReal.HangLeapsMatchTruTraces): every hang case starts with the standing jump from
# ours (-8484.3, -4330, 244) facing the wall (tru yaw 0 = ours -90 deg; tru forward (sin yaw, -cos yaw) = -y), which
# catches the ledge ~57 ticks after the press; the action keys start at tick 100. Camera pinned behind her (0,-1).
# Needs a running session in the prologue (newgame.sh, or `load`: a fresh session); run with the session's OU_WREF_DIR / OU_WREF_NAME exported.
# The spawn stands in a fire trigger: GOD (default) keeps her health full.
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
. "$WREF_SRC/sessions/chart_lib.sh"
UNIT=l3_main_bedroom; OFF=9622,333,-2977
[ "$1" = load ] && { cunit l3_main_bedroom || exit 1; }
"$WREF_SRC/w.sh" wmem state | grep -qi "unit l3_main_bedroom" || { echo "not in l3_main_bedroom: run newgame.sh (or pass load)" >&2; exit 1; }
S=1137.7,-3997,-2733,0; C=0,-1; J=20:10:14; HOLD=${HOLD:-60}
# Warm-up: in two fresh sessions (2026-11-21) the first jumps at 973 found no ledge (a plain jump and landing in the
# first three cases, ~70 s of game time after the prologue began, also after two unrecorded jumps); later cases caught
# it. [U] what enables it (a prologue script?). Wait until the prologue has run 3 minutes, and probe with a grab.
[ "$1" = load ] && sleep 150
until SPAWN=$S HOLD=$HOLD CAMFOLLOW=$C,1264,300 "$WREF_SRC/w.sh" chart trace 120 $J | tr -d '\r' | awk -F'\t' '$2==535{f=1} END{exit !f}'; do
    i=$((${i:-0}+1)); [ $i -gt 10 ] && { echo "ledge 973 never caught" >&2; exit 1; }
    SPAWN=$S HOLD=10 "$WREF_SRC/w.sh" chart trace 60 11:5:9 > /dev/null; sleep 10; done
SPAWN=$S HOLD=10 "$WREF_SRC/w.sh" chart trace 120 11:5:9 > /dev/null
F=ledge

export ANIM=1 CALLS=1 VARS=bf4:pd:BF4,c94:pd:C94,ed4:pd:ED4,edc:pd:EDC,a64:pd:A64,a80:pd:A80,ee8:pd:EE8
F=ledge19
ccase $F up_hold $S 300 $C "hang, Up held 100..250: lean up and release; anim layer, +0xBF4" $J 26:100:250
ccase $F back_hold $S 260 $C "hang, Down held 100..200: back lean and release" $J 28:100:200
ccase $F right_end $S 700 $C "hang, Right held 100..650 to the ledge end: shimmy then end lean" $J 27:100:650
ccase $F left_end $S 700 $C "hang, Left held 100..650 to the other end" $J 25:100:650
ccase $F hustle_inside $S 300 $C "Left 100..300, Interact 106..110 and 128..132 (14 ticks before the first hustle ends: inside the last 8 frames?)" $J 25:100:300 45:106:110 45:128:132
ccase $F hustle_outside $S 300 $C "Left 100..300, Interact 106..110 and 118..122 (24 ticks before the end: outside)" $J 25:100:300 45:106:110 45:118:122
ccase $F hustle_held $S 300 $C "Left 100..300, Interact held 106..300" $J 25:100:300 45:106:300
ccase $F shimmy_stop $S 260 $C "Left 100..140, released: shimmy start/stop clips" $J 25:100:140
ccase $F hustle_stop $S 260 $C "Left 100..150, Interact 106..110, stick released at 150 mid-hustle" $J 25:100:150 45:106:110
ccase $F jump_back $S 300 $C "Down 100..200 + Jump 150..156" $J 28:100:200 20:150:156
ccase $F jump_up $S 300 $C "Up 100..200 + Jump 150..156" $J 26:100:200 20:150:156
ccase $F hustle_right_end $S 400 $C "Right 100..400 + Interact 106..110 and 140..144 towards the right end" $J 27:100:400 45:106:110 45:140:144
"$WREF_SRC/w.sh" chart callunhook
