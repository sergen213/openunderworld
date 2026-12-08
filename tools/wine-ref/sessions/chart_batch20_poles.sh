#!/bin/sh
# Batch 20 poles / ladders / pillars / perches / wall hug: one session, three units (README: one `goto` per fresh session).
#   l4_temple   pillar 1194 / perch 1190: long falls past them (the saving grab, pillar_attach_air_bad / perch_attach_air_bad)
#   l4_traprooms poles 1336 / 1337: pole-top sideways jumps (q69 / q70), run, hand over hand to the end, pole para -> perch,
#               a long fall onto the pole (bad attach)
#   l2_puzzleroom shelf 476: the stick pushed TOWARD the shelf's edge (the earlier attempts only walked along it): wall hug entry,
#               the hug's jumps, a fall onto the shelf
# Usage (session dir exported, see chart_lib.sh): sessions/chart_batch20_poles.sh [temple|traprooms|puzzle]...
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
. "$WREF_SRC/sessions/chart_lib.sh"

UNITS=${*:-"temple traprooms puzzle"}
has() { case " $UNITS " in *" $1 "*) return 0 ;; esac; return 1; }

if has temple; then
UNIT=l4_temple; OFF=500.70,9432.76,-19909.81
cunit $UNIT || exit 1
cmeasure $UNIT || echo "offset not measured: the doc's kept" >&2
HOLD=${HOLD:-30}; CY=0,1
RESET=300; RESETKEYS="28:5:240 11:245:249"   # a pillar / perch hold survives the teleport: slide down, let go
# pillar 1194: axis ours (-3160.5, -10745.7), her root on the top z -1260; start 100 south of the axis facing it (+y), H over the top
for H in 700 1500 2300; do
  ccase pillar b20_p1194_fall_${H} $(tru -3160.5 -10845.7 $((-1260 + H)) 90) 420 $CY "long fall past pillar 1194 from ${H} over its top root height, 100 south of the axis, no keys" 
done
ccase pillar b20_p1194_fall_2300_interact $(tru -3160.5 -10845.7 1040 90) 520 $CY "fall from 2300 over the top: Interact (45) pressed 150..154 after the catch" 45:150:154
ccase pillar b20_p1194_fall_2300_crouch $(tru -3160.5 -10845.7 1040 90) 520 $CY "fall from 2300 over the top: Crouch 150..154 after the catch" 11:150:154
# perch 1190 on pillar 1191: her root on the top at ours (-6620, -12345, -1700)
for H in 700 2300; do
  ccase perch b20_p1190_fall_${H} $(tru -6620 -12445 $((-1700 + H)) 90) 420 $CY "long fall onto perch 1190 (pillar 1191's top) from ${H} over the perch, 100 south, no keys"
done
fi

if has traprooms; then
UNIT=l4_traprooms; OFF=-7341.9,25802.0,-7298.2
cunit $UNIT || exit 1
unset RESET RESETKEYS   # the temple section's pillar reset (Down 240 ticks + Crouch) would drop her off a pole top into a long wait
HOLD=${HOLD:-60}
P=6942.22,4947.40,84.42,3.14159; CP=0,1; F=pole
ccase $F b20_top_jump_left $P 520 $CP "pole top, then Left 300..340 + Jump 304..308: q69/q70 sideways jump" 20:140:144 25:300:340 20:304:308
ccase $F b20_top_jump_right $P 520 $CP "pole top, then Right 300..340 + Jump 304..308" 20:140:144 27:300:340 20:304:308
ccase $F b20_top_run_left $P 520 $CP "pole top, then Left held 300..460: top run along the pole" 20:140:144 25:300:460
ccase $F b20_top_run_right $P 520 $CP "pole top, then Right held 300..460" 20:140:144 27:300:460
ccase $F b20_top_up_hold $P 460 $CP "pole top, then Up held 300..420: the forward lean" 20:140:144 26:300:420
ccase $F b20_top_down_hold $P 460 $CP "pole top, then Down held 300..420: the back lean" 20:140:144 28:300:420
ccase $F b20_top_jump_up_fresh $P 520 $CP "pole top jump up again for the side drift (Wine 90 units aside): Jump 300..304" 20:140:144 20:300:304
ccase $F b20_hoh_right_long $P 1400 $CP "grab, Right held 120..1300: hand over hand to the pole's end and beyond" 27:120:1300
ccase $F b20_hoh_left_long $P 1400 $CP "grab, Left held 120..1300" 25:120:1300
ccase $F b20_para_jump $P 520 $CP "grab, Right 120..200 (turn along, a little hand over hand), Jump 260..264: hpole_para_to_perch" 27:120:200 20:260:264
ccase $F b20_para_jump_left $P 520 $CP "grab, Left 120..200, Jump 260..264" 25:120:200 20:260:264
ccase $F b20_fall_1500 6942.22,4947.40,1334.42,3.14159 400 $CP "pinned 1500 over the grab's start height: long fall onto the pole (bad attach?)" 
fi

if has puzzle; then
UNIT=l2_puzzleroom
unset RESET
cunit $UNIT || exit 1
cmeasure $UNIT || exit 1
HOLD=${HOLD:-60}; F=wallhug; RESETKEYS="28:5:40"
S=$(tru -14421.7 43429.9 2005.1 180); C=-1,0   # 88.5 in from shelf 476's line (y 43518.4) facing along it (-x); Right = +y = toward the edge
cground $F b20_push_right $S 360 $C "Right held 10..160: the stick toward the shelf's edge, from 88.5 in (wall hug entry?)" 27:10:160
cground $F b20_push_right_walk $S 360 $C "Walk + Right held 10..160" a4:10:160 27:10:160
cground $F b20_push_up_right $S 400 $C "Up + Right held 10..160 (diagonal toward the edge)" 26:10:160 27:10:160
for k in 26:Up 28:Down 25:Left 27:Right; do v=${k%%:*}; n=${k##*:}
  cground $F b20_push_right_jump_$n $S 520 $C "Right 10..160 (entry?), then $n held 260..320 + Jump 270..274: jump from the hug (q68 / q55) or from the shelf" 27:10:160 $v:260:320 20:270:274
done
cground $F b20_push_right_jump_plain $S 480 $C "Right 10..160, Jump 260..264 with no stick (twist jump q55)" 27:10:160 20:260:264
cground $F b20_push_right_shimmy_up $S 520 $C "Right 10..160, then Up held 260..460: shimmy along" 27:10:160 26:260:460
cground $F b20_push_right_crouch $S 420 $C "Right 10..160, Crouch 260..264" 27:10:160 11:260:264
# falls onto the shelf from above: the landing attach (S613 -> bbeam_idle_adjust_fwd -> Wall_Hug_Idle), 88.5 in
ccase $F b20_fall_onto_120 $(tru -14421.7 43429.9 2105 180) 300 $C "pinned 120 over the shelf, 88.5 in, facing along it: lands" 
ccase $F b20_fall_onto_wall_120 $(tru -14421.7 43429.9 2105 -90) 300 0,-1 "pinned 120 over the shelf facing the wall (-y): lands" 
fi
