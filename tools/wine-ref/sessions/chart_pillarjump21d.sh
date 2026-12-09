#!/bin/sh
# Batch 21, fourth take: (1) the stick / walk-start jump thresholds on l3_caverns_start pillar 963 (axis ours (8533.3, -1264.2)): a stick jump aimed at the pillar
# from 700 out (take-off 623, chart_pillarjump21c.sh) but not from 500 / 400 / 300, so 550 / 600 / 650 out; a jump 3 and 2 ticks into the walk start (the 3-tick take of
# the third session was lost to a pillar hold that survived the reset); (2) let go high up pillar 963; (3) a SECOND pillar, l1_baldrs_tomb pillar 14 (ours index 2, axis (-3162.5, -11375.3), floor 2481.4,
# top root 4745: 2264 tall against the caverns pole's 1343; flat floor 1100 west of it): running jumps from 450 / 650 / 850 west, a stick jump from 700 and 500, a
# standing jump from 500, and the let-go right after the ground attach.
# Usage (session dir exported, see chart_lib.sh): sessions/chart_pillarjump21d.sh
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
. "$WREF_SRC/sessions/chart_lib.sh"
CX=1,0; F=pillar
V=""; i=0; while [ $i -lt 20 ]; do V="$V${V:+,}z$i:b:$(printf %x $((i*64+56))):f"; i=$((i+1)); done
export VARS="$V"
RESETKEYS="28:5:300 11:305:309"; RESET=360
UNIT=l3_caverns_start
cunit $UNIT || exit 1
cmeasure $UNIT || exit 1
HOLD=30
# let go high up the shaft (the third session's take began on a pillar hold that survived the reset and climbed to the top instead): is she caught again in the
# ~700 fall beside the shaft? Ours was (a 0.3 s regrab delay, then the air catch).
S=$(tru 8303.3 -1264.2 -6237 0)
cground $F g_letgo_high $S 500 $CX "Forward 100..200 (attach, climb ~480 up), Crouch 230..234: let go high, the fall beside the shaft" 26:100:200 11:230:234
S=$(tru $((8533 - 500)) -1264.2 -6237 0)
ccase $F g_walk3_s500 $S 330 $CX "500 west: Forward at 100, Jump at 103" 26:100:300 20:103:107
ccase $F g_walk2_s500 $S 330 $CX "500 west: Forward at 100, Jump at 102" 26:100:300 20:102:106
for sd in 550 600 650; do S=$(tru $((8533 - sd)) -1264.2 -6237 0)
  ccase $F g_stick_s$sd $S 330 $CX "${sd} west: Forward and Jump together at 100 (stick jump)" 26:100:300 20:100:104
done
UNIT=l1_baldrs_tomb
cunit $UNIT || exit 1
cmeasure $UNIT || exit 1
for sd in 450 650 850; do S=$(tru $((-3162 - sd)) -11375.3 2486 0)
  ccase $F h_run_s${sd}_j10 $S 330 $CX "${sd} west of pillar 14: Forward 100..300, Jump 110..114" 26:100:300 20:110:114
done
S=$(tru $((-3162 - 500)) -11375.3 2486 0)
ccase $F h_stand_s500 $S 330 $CX "500 west: Jump alone at 100" 20:100:104
ccase $F h_stick_s500 $S 330 $CX "500 west: Forward and Jump together at 100" 26:100:300 20:100:104
S=$(tru $((-3162 - 700)) -11375.3 2486 0)
ccase $F h_stick_s700 $S 330 $CX "700 west: Forward and Jump together at 100" 26:100:300 20:100:104
S=$(tru $((-3162 - 230)) -11375.3 2486 0)
cground $F h_letgo_attach $S 330 $CX "Forward 100..140 (pillar_attach_ground), Crouch 200..204: let go 199 up the shaft" 26:100:140 11:200:204
