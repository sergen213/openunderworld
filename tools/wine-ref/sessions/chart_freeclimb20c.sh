#!/bin/sh
# Batch 20 free-climb, l1_ship_sinking_hall valve wheels (ch06 second shaft; ours holds 25 = group 1's top (-4289, -1237, 9722), 6 / 26 / 14 / 15 / 16 / 3 = group 2).
# She is dropped in the air 170 out from the wall (open side -y, facing +y) and 186 over a wheel and air-attaches it (chart_freeclimb20.sh's trick), then PLAIN keys
# (keyboard only: the harness has no analogue stick) are pressed at tick 80..: Up / Left / Right alone, the diagonals, Jump at tick 100 for the DICE jump.
# Keys: VK 26 up, 28 down, 25 left, 27 right, 20 jump. Usage: sessions/chart_freeclimb20c.sh [noload]
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
. "$WREF_SRC/sessions/chart_lib.sh"
UNIT=l1_ship_sinking_hall; OFF=34604.60,3795.87,12744.02
[ "$1" = noload ] || cunit $UNIT || exit 1
HOLD=${HOLD:-60}
F=freeclimb; CD=0,1
S25=$(tru -4289 -1407 9908 90); S6=$(tru -4264 -1407 10577 90); S15=$(tru -4266 -1407 10991 90)
J=20:100:104
ccase $F vl_j_up $S25 330 $CD "group 1 top, Up 80..140 + Jump 100..104: the DICE jump up" 26:80:140 $J
ccase $F vl_j_none $S25 330 $CD "group 1 top, Jump only 100..104" $J
ccase $F vl_j_left $S25 330 $CD "group 1 top, Left 80..140 + Jump" 25:80:140 $J
ccase $F vl_j_right $S25 330 $CD "group 1 top, Right 80..140 + Jump" 27:80:140 $J
ccase $F vl_j_ul $S25 330 $CD "group 1 top, Up+Left 80..140 + Jump" 26:80:140 25:80:140 $J
ccase $F vl_j_ur $S25 330 $CD "group 1 top, Up+Right 80..140 + Jump" 26:80:140 27:80:140 $J
ccase $F vl_up_hold $S25 420 $CD "group 1 top, Up held 80..400, no Jump" 26:80:400
ccase $F vl6_up $S6 260 $CD "group 2 bottom wheel, Up 100..160" 26:100:160
ccase $F vl6_left $S6 260 $CD "group 2 bottom wheel, Left 100..160" 25:100:160
ccase $F vl6_right $S6 260 $CD "group 2 bottom wheel, Right 100..160" 27:100:160
ccase $F vl6_ul $S6 260 $CD "group 2 bottom wheel, Up+Left 100..160" 26:100:160 25:100:160
ccase $F vl6_ur $S6 260 $CD "group 2 bottom wheel, Up+Right 100..160" 26:100:160 27:100:160
ccase $F vl6_down $S6 260 $CD "group 2 bottom wheel, Down 100..160" 28:100:160
ccase $F vl15_up $S15 260 $CD "group 2 middle wheel (15), Up 100..160" 26:100:160
ccase $F vl15_ul $S15 260 $CD "group 2 middle wheel (15), Up+Left 100..160" 26:100:160 25:100:160
ccase $F vl15_ur $S15 260 $CD "group 2 middle wheel (15), Up+Right 100..160" 26:100:160 27:100:160
ccase $F vl15_left $S15 260 $CD "group 2 middle wheel (15), Left 100..160" 25:100:160
export CALLS=1 CALLFN="725980:R5,723AB0:R1"
ccase $F vl_j_up_calls $S25 200 $CD "group 1 top, Up 80..140 + Jump: 0x725980 / 0x723AB0 calls" 26:80:140 $J
ccase $F vl6_up_calls $S6 130 $CD "group 2 bottom wheel, Up from 100: the profile-27 calls" 26:100:130
ccase $F vl15_ul_calls $S15 130 $CD "group 2 middle wheel, Up+Left from 100: the profile-27 calls" 26:100:130 25:100:130
unset CALLS CALLFN
export STICKDUMP=512
ccase $F vl6_stickdump $S6 300 $CD "group 2 bottom wheel, Up 100..130, Left 150..180, Right 200..230 with the controller record dumped (axis offsets for an analogue injection)" 26:100:130 25:150:180 27:200:230
unset STICKDUMP
