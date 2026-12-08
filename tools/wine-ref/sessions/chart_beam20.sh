#!/bin/sh
# l3_chapel balance beam 1031 (chart_l3_chapel.sh's B spawn: pinned 23 over its axis facing -y, released: she lands on the
# beam, S919) with the anim layer (ANIM=1) for the beam moves the corpus recorded without it (Sweep19Upright): which
# pattern plays on Crouch (alone / forward / back / across, ledge-drop vs somersault vs drop), Shift (sprint) and Jump
# (alone / forward / across). Camera pinned along -y: Up = along the beam (-y), Left / Right across it.
# Usage (session dir exported, see chart_lib.sh): sessions/chart_beam_moves.sh [noload]
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
. "$WREF_SRC/sessions/chart_lib.sh"
UNIT=l3_chapel
[ "$1" = noload ] || cunit $UNIT || exit 1
OFF=3196.89,-2412.27,3634.58 # the measured l3_chapel offset (chart_freecam.sh), no intros binary here
HOLD=${HOLD:-60}
F=beam20
export ANIM=1
H=$(tru 4907.6 4594.8 -6063 180); CH=-1,0 # chart_l3_chapel.sh's hang on 1009: Jump 120..124 climbs onto beam 1031; camera -x: Left = along the beam (-y), Right = back (+y), Up = across (-x)
ON="20:120:124"
# Batch20Beam: beam sprint exits / jumps from the sprint / Crouch variants / jumps along and across (beam 1031 mid beam, y 4594.8)
ccase $F b20_sprint_jump $H 520 $CH "Left + Shift 260..480 + Jump 271..275: jump while sprinting" $ON 25:260:480 a0:260:480 20:271:275
ccase $F b20_sprint_crouch $H 520 $CH "Left + Shift 260..480 + Crouch 275..279" $ON 25:260:480 a0:260:480 11:275:279
ccase $F b20_sprint_shiftoff $H 520 $CH "Left + Shift 260, Shift off at 275" $ON 25:260:480 a0:260:275
ccase $F b20_sprint_stickoff $H 520 $CH "Shift 260..480, Left off at 275" $ON 25:260:275 a0:260:480
ccase $F b20_crouch_backstick $H 520 $CH "standing, Right (back) 300..340 + Crouch 300..304" $ON 27:300:340 11:300:304
ccase $F b20_crouch_left $H 520 $CH "standing, Down (her left across) 300..420 + Crouch 300..304" $ON 28:300:420 11:300:304
ccase $F b20_crouch_diag $H 520 $CH "Left + Down 300..420 + Crouch 300..304" $ON 25:300:420 28:300:420 11:300:304
ccase $F b20_jump_along $H 520 $CH "Left 260..420 + Jump 300..304: walking jump along the beam" $ON 25:260:420 20:300:304
ccase $F b20_jump_across $H 520 $CH "Up (her right) 260..420 + Jump 300..304: jump across, no target" $ON 26:260:420 20:300:304
ccase $F b20_jump_stand_stick $H 520 $CH "standing, Left + Jump together 300..304" $ON 25:300:304 20:300:304
