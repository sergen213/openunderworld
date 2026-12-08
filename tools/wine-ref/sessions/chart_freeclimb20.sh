#!/bin/sh
# Batch 20 free-climb reference: the diagonal hold moves and a chain from the DICE_attach hold 898 (l2_cliffclimb, same spawn as chart_l2_cliffclimb.sh's
# cc_dice_* cases). Keys: VK 26 up, 28 down, 25 left, 27 right, 20 jump. Usage: sessions/chart_freeclimb20.sh [noload]
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
. "$WREF_SRC/sessions/chart_lib.sh"
UNIT=l2_cliffclimb; OFF=12446.2,59357.3,-19003.8
[ "$1" = noload ] || cunit $UNIT || exit 1
HOLD=${HOLD:-60}
F=freeclimb
DI=-12101.3,56281.2,-16651.3,2.214; CD=0.8,0.6
ccase $F cc20_ul $DI 280 $CD "attach, Up+Left 100..160: first move target" 26:100:160 25:100:160
ccase $F cc20_ur $DI 280 $CD "attach, Up+Right 100..160" 26:100:160 27:100:160
ccase $F cc20_dl $DI 280 $CD "attach, Down+Left 100..160" 28:100:160 25:100:160
ccase $F cc20_dr $DI 280 $CD "attach, Down+Right 100..160" 28:100:160 27:100:160
ccase $F cc20_chain $DI 640 $CD "attach, Up 100..152 (hold 5), Up+Left 175..235, Up+Right 260..320, Right 345..405, Down 430..490, Left 515..575" \
    26:100:152 26:175:235 25:175:235 26:260:320 27:260:320 27:345:405 28:430:490 25:515:575
