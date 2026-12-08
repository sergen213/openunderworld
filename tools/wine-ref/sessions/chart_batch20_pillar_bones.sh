#!/bin/sh
# Batch 20: the ground pillar attach on l3_caverns_start (pillar 963: axis ours (8533.3, -1264.2), top root z -4898.8, foot z -6242.0; the user's
# "Lara rises from underground at the start of chapter 11"): per tick the root (chart px/py/pz) and the z of bones 0..19 (VARS b:<i*0x40+0x38>,
# the segment matrices *(instance+0x90), chart.c base `b`), against the floor at the pole's foot.
# Usage (session dir exported, see chart_lib.sh): sessions/chart_batch20_pillar_bones.sh
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
. "$WREF_SRC/sessions/chart_lib.sh"
UNIT=l3_caverns_start
cunit $UNIT || exit 1
cmeasure $UNIT || exit 1
V=""; i=0; while [ $i -lt 20 ]; do V="$V${V:+,}z$i:b:$(printf %x $((i*64+56))):f"; i=$((i+1)); done
export VARS="$V" ANIM=1
HOLD=${HOLD:-30}; F=pillar; RESETKEYS="28:5:240 11:245:249"; RESET=300; CX=1,0
S=$(tru 8303.3 -1264.2 -6237 0)
cground $F b20_cav_ground_attach $S 200 $CX "230 west of pillar 963 on the cave floor, Forward 100..140: pillar_attach_ground, bone z per tick" 26:100:140
cground $F b20_cav_climb_up $S 700 $CX "Forward held 100..640: attach, climb to the top, perch" 26:100:640
cground $F b20_cav_slide_down $S 700 $CX "Forward 100..180 (attach, a little climb), Back held 260..600: slide down, pillar_detach_ground" 26:100:180 28:260:600

# A fall past pillar 1194 (l4_temple; the first session's plain falls at 100 from the axis were never caught): Interact (45) held through the fall,
# and a nearer pass, to find what an air catch of a pillar needs (a long fall onto it is the saving grab).
UNIT=l4_temple; OFF=500.70,9432.76,-19909.81
cunit $UNIT || exit 1
cmeasure $UNIT || echo "offset not measured: the doc's kept" >&2
HOLD=${HOLD:-30}; CY=0,1; RESET=300; RESETKEYS="28:5:240 11:245:249"; F=pillar
for d in 100 40; do
  ccase $F b20_fall_interact_d$d $(tru -3160.5 $((-10745 - d)) -400 90) 420 $CY "fall from 860 over the top root, ${d} south of the axis, Interact held 0..300" 45:0:300
done
ccase $F b20_fall_jump_d100 $(tru -3160.5 -10845 -400 90) 420 $CY "same, Jump pressed 20..24 in the air" 20:20:24
ccase $F b20_fall_near_d0 $(tru -3160.5 -10740 -400 90) 420 $CY "fall right down the axis, no keys" 
ccase $F b20_fall_long_interact $(tru -3160.5 -10745 1040 90) 520 $CY "2300 over the top root, on the axis line (0..40 off), Interact held 0..400: the long fall's catch (saving grab?)" 45:0:400
