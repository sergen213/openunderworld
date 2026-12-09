#!/bin/sh
# Batch 21: l3_caverns_start pillar 963 (axis ours (8533.3, -1264.2), floor z -6242, top root z -4898.8; the user's chapter 11 "pole"):
#   a_*  jumps at the pillar from the cave floor (running, stick, from afar): does tru.exe catch it in the air, from where, with which request
#   b_*  let go (Crouch 11) at different heights (right after the ground attach, mid shaft, during the slide): clip requests, the root
#        after the let-go against the axis, the lowest bone against the floor
# Usage (session dir exported, see chart_lib.sh): sessions/chart_pillarjump21.sh
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
. "$WREF_SRC/sessions/chart_lib.sh"
UNIT=l3_caverns_start
cunit $UNIT || exit 1
cmeasure $UNIT || exit 1
HOLD=${HOLD:-30}; F=pillar; RESETKEYS="28:5:240 11:245:249"; RESET=300; CX=1,0
V=""; i=0; while [ $i -lt 20 ]; do V="$V${V:+,}z$i:b:$(printf %x $((i*64+56))):f"; i=$((i+1)); done
export VARS="$V"
for sd in 1200 900 600 450 350; do S=$(tru $((8533 - sd)) -1264.2 -6237 0)
  ccase $F a_run_d${sd}_j10 $S 330 $CX "${sd} west of the axis on the floor: Forward 100..300, Jump 110..114 (10 ticks into the run start)" 26:100:300 20:110:114
  ccase $F a_run_d${sd}_j25 $S 330 $CX "${sd} west: Forward 100..300, Jump 125..129 (running)" 26:100:300 20:125:129
done
S=$(tru $((8533 - 400)) -1264.2 -6237 0)
ccase $F a_stick_d400 $S 330 $CX "400 west: Forward and Jump together at 100" 26:100:300 20:100:104
ccase $F a_stick_d400_nof $S 330 $CX "400 west: Jump alone 100..104 (standing jump)" 20:100:104
# let go: pillar 963 from the floor (attach 199 up the shaft)
S=$(tru 8303.3 -1264.2 -6237 0)
cground $F b_letgo_attach $S 330 $CX "Forward 100..140 (pillar_attach_ground), Crouch 200..204: let go 199 up the shaft" 26:100:140 11:200:204
cground $F b_letgo_mid $S 400 $CX "Forward 100..180 then Crouch 260..264: let go mid-climb" 26:100:180 11:260:264
for c in 262 266 270 274 278 284; do
  cground $F b_letgo_slide_$c $S 420 $CX "Forward 100..180, Back 260..340 (slide), Crouch $c..$((c+4))" 26:100:180 28:260:340 11:$c:$((c+4))
done
