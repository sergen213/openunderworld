#!/bin/sh
# Batch 21, third take: the other jumps a player makes at a pillar, and a second pillar.
#   l3_caverns_start pillar 963 (axis ours (8533.3, -1264.2)): STANDING jump (Jump alone), STICK jump (Forward and Jump on the same tick), a jump
#     3 / 6 ticks into the walk start, each from 300 / 500 / 700 out of the axis (the walk-start ones 500 only);
# (A first version also ran l4_temple pillar 1194's plinth: its floor is only ~250 across, the spawns 350+ south fell into the pit and respawned; the
#  second pillar is chart_pillarjump21d.sh's l1_baldrs_tomb pillar 14.)
# Usage (session dir exported, see chart_lib.sh): sessions/chart_pillarjump21c.sh
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
. "$WREF_SRC/sessions/chart_lib.sh"
CX=1,0; CY=0,1; F=pillar
V=""; i=0; while [ $i -lt 20 ]; do V="$V${V:+,}z$i:b:$(printf %x $((i*64+56))):f"; i=$((i+1)); done
export VARS="$V"
RESETKEYS="28:5:300 11:305:309"; RESET=360
UNIT=l3_caverns_start
cunit $UNIT || exit 1
cmeasure $UNIT || exit 1
HOLD=30
for sd in 300 500 700; do S=$(tru $((8533 - sd)) -1264.2 -6237 0)
  ccase $F d_stand_s$sd $S 330 $CX "${sd} west of the axis: Jump alone at 100 (standing jump)" 20:100:104
  ccase $F d_stick_s$sd $S 330 $CX "${sd} west: Forward and Jump together at 100 (stick jump)" 26:100:300 20:100:104
done
S=$(tru $((8533 - 500)) -1264.2 -6237 0)
ccase $F d_walk3_s500 $S 330 $CX "500 west: Forward at 100, Jump at 103" 26:100:300 20:103:107
ccase $F d_walk6_s500 $S 330 $CX "500 west: Forward at 100, Jump at 106" 26:100:300 20:106:110
