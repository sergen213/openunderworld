#!/bin/sh
# Batch 21, second take (validation of the table fitted from chart_pillarjump21.sh): running jumps at l3_caverns_start pillar 963 from other distances
# (spawn 708 / 808 / 560 / 1008 out: take-off ~600 / 700 / 450 / 900) with the jump pressed 10 and 25 ticks into the run, and stick jumps (Forward + Jump
# together) from 250 / 600 out, to see whether tru.exe ever aims a stick jump at the pillar. (chart_pillarjump21.sh's j25 cases were lost to ccase's `d`.)
# Usage (session dir exported, see chart_lib.sh): sessions/chart_pillarjump21b.sh
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
. "$WREF_SRC/sessions/chart_lib.sh"
UNIT=l3_caverns_start
cunit $UNIT || exit 1
cmeasure $UNIT || exit 1
HOLD=${HOLD:-30}; F=pillar; RESETKEYS="28:5:240 11:245:249"; RESET=300; CX=1,0
for sd in 560 708 808 1008; do S=$(tru $((8533 - sd)) -1264.2 -6237 0)
  ccase $F c_run_s${sd}_j10 $S 330 $CX "${sd} west of the axis on the floor: Forward 100..300, Jump 110..114 (10 ticks into the run start)" 26:100:300 20:110:114
  ccase $F c_run_s${sd}_j25 $S 330 $CX "${sd} west: Forward 100..300, Jump 125..129 (running)" 26:100:300 20:125:129
done
for sd in 250 600; do S=$(tru $((8533 - sd)) -1264.2 -6237 0)
  ccase $F c_stick_s${sd} $S 330 $CX "${sd} west: Forward and Jump together at 100 (stick jump)" 26:100:300 20:100:104
done
