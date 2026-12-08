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
F=beam
export ANIM=1
H=$(tru 4907.6 4594.8 -6063 180); CH=-1,0 # chart_l3_chapel.sh's hang on 1009: Jump 120..124 climbs onto beam 1031; camera -x: Left = along the beam (-y), Right = back (+y), Up = across (-x)
ON="20:120:124"
ccase $F s19_crouch_idle $H 460 $CH "on the beam, Crouch 300..304 alone" $ON 11:300:304
ccase $F s19_crouch_walk $H 460 $CH "on the beam, Left 260..420 + Crouch 300..304: forward + Crouch" $ON 25:260:420 11:300:304
ccase $F s19_crouch_back $H 460 $CH "on the beam, Right 260..420 + Crouch 300..304: stick back + Crouch" $ON 27:260:420 11:300:304
ccase $F s19_crouch_across $H 460 $CH "on the beam, Up 260..420 + Crouch 300..304: stick across + Crouch" $ON 26:260:420 11:300:304
ccase $F s19_sprint $H 520 $CH "on the beam, Left + Shift 260..480: beam sprint" $ON 25:260:480 a0:260:480
ccase $F s19_sprint_jump $H 520 $CH "on the beam, Left + Shift 260..480 + Jump 330..334: sprinting jump" $ON 25:260:480 a0:260:480 20:330:334
ccase $F s19_jump_idle $H 460 $CH "on the beam, Jump 300..304 alone" $ON 20:300:304
ccase $F s19_jump_walk $H 460 $CH "on the beam, Left 260..420 + Jump 300..304" $ON 25:260:420 20:300:304
