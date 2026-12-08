#!/bin/sh
# Batch20Ground: ground / air locomotion on the open floor of l3_main_bedroom (new-game prologue, tru = ours + (9622, 333, -2977))
# with the anim layer (ANIM=1, CALLS=1) so every 0x4428A0 AnimLayer_PlayPattern / 0x441FB0 AnimLayer_StartClip request shows its start / blend and the clip time it leaves:
# stop distances (run / walk / sprint), crouch walk, turns in place and on the move, forward roll, the swan dive window,
# the manor staircase (ours (-8000, -5500 .. -7600), risers 97..100) walked / run / sprinted up and down, and falls of
# 300..1200 onto the flat floor. Open floor: tru (1137.7, -2400, -2733) facing -y (yaw 0), 1734 to the prologue wall.
# Usage (session dir exported): sessions/chart_ground20.sh [noload]
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
. "$WREF_SRC/sessions/chart_lib.sh"
UNIT=l3_main_bedroom; OFF=9622,333,-2977
[ "$1" = noload ] || { cunit $UNIT || exit 1; sleep 120; }
"$WREF_SRC/w.sh" wmem state | grep -qi "unit l3_main_bedroom" || { echo "not in l3_main_bedroom" >&2; exit 1; }
HOLD=${HOLD:-30}
export ANIM=1 CALLS=1
F=ground20; C=0,-1
S=1137.7,-2400,-2733,0
FWD=26; BACK=28; LEFT=25; RIGHT=27; JUMP=20; CROUCH=11; WALK=a4; SPR=a0
# stop distance: Forward held then released; the trace's px / py after the stop settles
ccase $F g_run_stop_full $S 170 $C "Forward 10..70 (1 s of run) then released: ng_running_stop distance" $FWD:10:70
ccase $F g_run_stop_short $S 150 $C "Forward 10..40 then released" $FWD:10:40
ccase $F g_run_stop_long $S 190 $C "Forward 10..90 then released (1.33 s of run)" $FWD:10:90
ccase $F g_walk_stop $S 220 $C "Walk + Forward 10..90 then released" $WALK:10:90 $FWD:10:90
ccase $F g_sprint_stop $S 170 $C "Sprint + Forward 10..50 then released" $SPR:10:50 $FWD:10:50
# crouch: Crouch held, Forward (crawl) and its turns
ccase $F g_crouch_crawl $S 260 $C "Crouch from 5, Forward 40..150: crouch walk speed (Crouch_Front), then release" $CROUCH:5:200 $FWD:40:150
ccase $F g_crouch_turn $S 200 $C "Crouch from 5, Left 40..120: turn crouched" $CROUCH:5:180 $LEFT:40:120
ccase $F g_crouch_back $S 200 $C "Crouch from 5, Down 40..120: turn round crouched" $CROUCH:5:180 $BACK:40:120
# turning in place: the stick 90 / 180 degrees off her heading from rest
ccase $F g_turn_left $S 150 $C "Left 10..80 from rest: turn in place (ng_idle_turn_90) then walk" $LEFT:10:80
ccase $F g_turn_right $S 150 $C "Right 10..80 from rest" $RIGHT:10:80
ccase $F g_turn_back $S 150 $C "Down 10..80 from rest: 180" $BACK:10:80
ccase $F g_turn_left_walk $S 180 $C "Walk + Left 10..80 from rest" $WALK:10:80 $LEFT:10:80
# turning on the move: run, then the stick 90 degrees off
ccase $F g_run_turn_left $S 200 $C "Forward 10..120, Left 50..120: turn while running (ng_running_turn?)" $FWD:10:120 $LEFT:50:120
ccase $F g_run_turn_right $S 200 $C "Forward 10..120, Right 50..120" $FWD:10:120 $RIGHT:50:120
ccase $F g_run_turn_back $S 220 $C "Forward 10..70, then Down 60..130: reverse the run" $FWD:10:70 $BACK:60:130
ccase $F g_walk_turn_left $S 240 $C "Walk + Forward 10..140, Left 60..140" $WALK:10:140 $FWD:10:140 $LEFT:60:140
# forward roll (Crouch while running) and its distance
ccase $F g_roll_run $S 200 $C "Forward 10..90, Crouch 60..64: ng_roll_front from the run" $FWD:10:90 $CROUCH:60:64
ccase $F g_roll_sprint $S 200 $C "Sprint + Forward 10..70, Crouch 40..44: roll from the sprint" $SPR:10:70 $FWD:10:70 $CROUCH:40:44
# swan dive: Jump then Crouch in the air (ours: crouch while a forward jump still rises)
ccase $F g_swan_stick_early $S 220 $C "Forward + Jump 10..14 (stick jump), Crouch 24..28" $FWD:10:80 $JUMP:10:14 $CROUCH:24:28
ccase $F g_swan_stick_late $S 220 $C "Forward + Jump 10..14, Crouch 32..36" $FWD:10:80 $JUMP:10:14 $CROUCH:32:36
ccase $F g_swan_run_a $S 240 $C "Run 10..90, Jump 40..44, Crouch 46..50" $FWD:10:90 $JUMP:40:44 $CROUCH:46:50
ccase $F g_swan_run_b $S 240 $C "Run 10..90, Jump 40..44, Crouch 56..60" $FWD:10:90 $JUMP:40:44 $CROUCH:56:60
ccase $F g_swan_run_c $S 240 $C "Run 10..90, Jump 40..44, Crouch 70..74 (late)" $FWD:10:90 $JUMP:40:44 $CROUCH:70:74
ccase $F g_swan_stand $S 200 $C "Standing jump 10..14, Crouch 20..24 (no forward speed)" $JUMP:10:14 $CROUCH:20:24
# falls onto the flat floor, straight down (Forward 3 ticks after the pin releases for the forward ones)
for h in 300 600 900 1200; do
    z=$((h - 2733))
    ccase $F g_fall_$h "1137.7,-2400,$z,0" 160 $C "pinned $h over the floor, released: fall and landing (health refilled each frame)" $FWD:300:301
    ccase $F g_fall_fwd_$h "1137.7,-2400,$z,0" 180 $C "pinned $h over the floor, Forward from the release: fall and landing" $FWD:0:60
done
# the staircase: spawn at its foot (ours (-8000, -5500, 900), tru yaw 0 = up the -y flight to ours y -7600, z 1766)
ST=1622,-5167,-2090,0
ccase $F g_stairs_walk_up $ST 260 $C "Walk + Forward 10..240 up the manor staircase" $WALK:10:240 $FWD:10:240
ccase $F g_stairs_run_up $ST 200 $C "Forward 10..190 up the staircase (run)" $FWD:10:190
ccase $F g_stairs_sprint_up $ST 200 $C "Sprint + Forward 10..190 up the staircase (ng_sprint_up_stair, request 740)" $SPR:10:190 $FWD:10:190
# the top: ours (-8000, -7600, 1800) yaw +90 = tru yaw pi, camera +y
TOP=1622,-7267,-1195,3.14159
ccase $F g_stairs_walk_down $TOP 260 0,1 "Walk + Forward 10..240 down the staircase" $WALK:10:240 $FWD:10:240
ccase $F g_stairs_run_down $TOP 200 0,1 "Forward 10..190 down (run)" $FWD:10:190
ccase $F g_stairs_sprint_down $TOP 200 0,1 "Sprint + Forward 10..190 down (ng_sprint_down_stair)" $SPR:10:190 $FWD:10:190
