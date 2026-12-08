#!/bin/sh
# Batch 20 free-climb: the point-source / angle-test calls of profile 27's search (0x725980 MarkupTest_AngleBetween with its query block copied at return + eax,
# 0x723AB0 MarkupTest_GetPointSource's out vector at return) for Up and Right from the DICE_attach hold 898 at tick 100 (S571 -> S592). CALLS ring: 256 entries per tick.
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
. "$WREF_SRC/sessions/chart_lib.sh"
UNIT=l2_cliffclimb; OFF=12446.2,59357.3,-19003.8
[ "$1" = noload ] || cunit $UNIT || exit 1
HOLD=${HOLD:-60}
F=freeclimb
DI=-12101.3,56281.2,-16651.3,2.214; CD=0.8,0.6
export CALLS=1 CALLFN="725980:R5,723AB0:R1"
ccase $F cc20_up_calls $DI 130 $CD "attach, Up from 100: 0x725980 / 0x723AB0 calls of the profile-27 search" 26:100:130
ccase $F cc20_right_calls $DI 130 $CD "attach, Right from 100: the same (checks the decode against cc_dice_right_tests_pts)" 27:100:130
