#!/bin/bash
# Batch20LedgeHang: shimmy variants / hustle chains / idle variants on the middle of ledge 973 (l3_main_bedroom, tru = ours + (9622, 333, -2977)),
# corner shimmies and hustles and saving grabs on l4_temple ledge 1155 (tru = ours + (500.70, 9432.76, -19909.81)).
# Same recorder as chart_ledge19.sh (anim layer pattern per tick, anim call log, +0xBF4 ...). Output $OU_CHART_DIR/ledge20/*.tsv.
# Usage (session dir exported): sessions/chart_ledge20.sh   (PARTS="bedroom temple" selects)
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
. "$WREF_SRC/sessions/chart_lib.sh"
part() { case " ${PARTS:-bedroom temple save chapel} " in *" $1 "*) return 0;; esac; return 1; }
taps() { # taps VK FROM TO STEP: a 4-tick press every STEP ticks
    t=$2; o=""; while [ $t -lt $3 ]; do o="$o $1:$t:$((t+4))"; t=$((t+$4)); done; echo $o; }
export ANIM=1 CALLS=1 VARS=bf4:pd:BF4,c94:pd:C94,ed4:pd:ED4,edc:pd:EDC,a64:pd:A64,a80:pd:A80,ee8:pd:EE8
F=ledge20
if part bedroom; then
UNIT=l3_main_bedroom; OFF=9622,333,-2977
cunit $UNIT || exit 1
S=1137.7,-3997,-2733,0; C=0,-1; J=20:10:14; HOLD=${HOLD:-60}
sleep 150
until SPAWN=$S HOLD=$HOLD CAMFOLLOW=$C,1264,300 "$WREF_SRC/w.sh" chart trace 120 $J | tr -d '\r' | awk -F'\t' '$2==535{f=1} END{exit !f}'; do
    i=$((${i:-0}+1)); [ $i -gt 10 ] && { echo "ledge 973 never caught" >&2; exit 1; }
    SPAWN=$S HOLD=10 "$WREF_SRC/w.sh" chart trace 60 11:5:9 > /dev/null; sleep 10; done
SPAWN=$S HOLD=10 "$WREF_SRC/w.sh" chart trace 120 11:5:9 > /dev/null
M=1537.7,-3997,-2733,0   # 400 further along the ledge: both ends are in reach
if [ -z "$PULLONLY" ]; then
ccase $F mid_right $M 420 $C "hang mid-ledge, Right held 100..400: right shimmy clips (entry, variant), end of the ledge" $J 27:100:400
ccase $F mid_left $M 420 $C "hang mid-ledge, Left held 100..400" $J 25:100:400
ccase $F mid_right_held $M 420 $C "hang mid-ledge, Right 100..400 + Interact held 106..400" $J 27:100:400 45:106:400
ccase $F mid_left_held $M 420 $C "hang mid-ledge, Left 100..400 + Interact held 106..400" $J 25:100:400 45:106:400
ccase $F mid_right_chain $M 420 $C "hang mid-ledge, Right 100..400 + Interact taps every 12 ticks from 106: chained hustles (which one after which)" $J 27:100:400 $(taps 45 106 400 12)
ccase $F mid_left_chain $M 420 $C "hang mid-ledge, Left 100..400 + Interact taps every 12 ticks from 106" $J 25:100:400 $(taps 45 106 400 12)
ccase $F mid_right_chain7 $M 420 $C "hang mid-ledge, Right 100..400 + Interact taps every 7 ticks from 107 (another phase of the same chain)" $J 27:100:400 $(taps 45 107 400 7)
fi
ccase $F mid_pullup $M 260 $C "hang mid-ledge, Jump 100..109 (150 ms): the braced pull-up's clip (pattern per tick) and root path" $J 20:100:109
ccase $F mid_flair $M 400 $C "hang mid-ledge, Jump held 100..300: the flair" $J 20:100:300
ccase $F idle_long $M 2600 $C "hang, no keys 2600 ticks: idle variants (954 / 953)" $J
fi
if part temple; then
UNIT=l4_temple; OFF=500.70,9432.76,-19909.81
cunit $UNIT || exit 1
HOLD=${HOLD:-60}; SETTLE=${SETTLE:-90}
CX=1,0; H=180,-2417.44,-17275.24,1.5708   # pinned 600 over ledge 1155's hang root: falls, air grab, hang
ccase $F t1155_corner_left $H 560 $CX "catch on 1155's west face, Left held 120..520: shimmy to the corner and round it" 25:120:520
ccase $F t1155_corner_right $H 560 $CX "catch, Right held 120..520: to the other corner" 27:120:520
ccase $F t1155_corner_left_hustle $H 560 $CX "catch, Left 120..520 + Interact taps every 12 ticks from 126: hustles into the corner" 25:120:520 $(taps 45 126 520 12)
ccase $F t1155_corner_right_hustle $H 560 $CX "catch, Right 120..520 + Interact taps every 12 ticks from 126" 27:120:520 $(taps 45 126 520 12)
ccase $F t1155_corner_left_held $H 560 $CX "catch, Left 120..520 + Interact held 126..520" 25:120:520 45:126:520
fi
if part save; then
UNIT=l4_temple; OFF=500.70,9432.76,-19909.81
cunit $UNIT || exit 1
HOLD=${HOLD:-60}; SETTLE=${SETTLE:-90}
CX=1,0
# saving grab: the fall limit is 1280.03 under where the fall began (docs/GAMEPLAY.md badAttach); the first run (1400 over) fell past the ledge uncaught
# (the legacy comment: a catch limit on the fall speed), the control (1000 over) caught. In between:
for over in 1150 1250 1300 1340; do
    HP=180,-2417.44,$(python3 -c "print(-17875.24+$over)"),1.5708
    ccase $F t1155_save_${over}_nokey $HP 700 $CX "pinned $over over the hang root, no keys: the catch (plain / saving grab ledgeb_bad_attach_M) and what follows"
done
HP=180,-2417.44,$(python3 -c "print(-17875.24+1300)"),1.5708
ccase $F t1155_save_1300_interact $HP 600 $CX "pinned 1300 over, Interact tapped 200..204: the saving grab's recovery" 45:200:204
ccase $F t1155_save_1300_interact_late $HP 600 $CX "pinned 1300 over, Interact tapped 330..334" 45:330:334
fi
if part chapel; then
# the free hang: l3_chapel's scaffold loop 1009 (no wall under it), as chart_l3_chapel.sh's ch_loop_hang
UNIT=l3_chapel
cunit $UNIT || exit 1
cmeasure $UNIT || exit 1
HOLD=${HOLD:-60}
H=$(tru 4907.6 4594.8 -6063 180); CH=-1,0
ccase $F free_idle $H 400 $CH "free hang on 1009, no keys: ledgeu_idle (990), idle variants"
ccase $F free_left $H 420 $CH "free hang, Left held 120..380: ledgeu_right (984 / 985) mirrored" 25:120:380
ccase $F free_left_hustle $H 420 $CH "free hang, Left 120..380 + Interact taps every 12 ticks from 126: ledgeu_right_hustle" 25:120:380 $(taps 45 126 380 12)
ccase $F free_back $H 300 $CH "free hang, Down held 120..260: the back lean (ledgeu_drop_antic_untargeted)" 28:120:260
ccase $F free_up $H 300 $CH "free hang, Up held 120..260: the up lean" 26:120:260
fi
"$WREF_SRC/w.sh" chart callunhook
