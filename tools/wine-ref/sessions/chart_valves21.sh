#!/bin/sh
# Batch 21 ValvesSweep21: analogue-stick sweep of the l1_ship_sinking_hall valve wheels under tru.exe (chart.c PAD=deg:down:up: the move stick axes written
# directly, no key). Holds are ours ids (chart/ClimbTraversalReal.SurveyHoldMoves lists them); each case drops her 170 out and 186 over the hold's root (as
# chart_freeclimb20c.sh), she air-attaches it, then the stick is held at ANG degrees from straight up (+ right) over ticks 80..130.
# Usage: sessions/chart_valves21.sh [noload]; env HOLDS="6 3 ..." ANGLES="0 15 ..." (default 6 3 15 14 26 16 and all 24 angles), CALIB=1 / REPRO=1 first (exit after).
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
. "$WREF_SRC/sessions/chart_lib.sh"
UNIT=l1_ship_sinking_hall; OFF=34604.60,3795.87,12744.02
[ "$1" = noload ] || cunit $UNIT || exit 1
HOLD=${HOLD:-60}
F=valves21; CD=0,1
# hold id -> "x z" of its root (ours frame; y of the wall -1237, spawn 170 out)
holdxz() { case $1 in 3) echo "-4236 11059";; 6) echo "-4264 10391";; 12) echo "-4289 9562";; 11) echo "-4289 9404";; 13) echo "-4077 11059";; 14) echo "-4189 10676";;
  15) echo "-4266 10805";; 16) echo "-4110 10933";; 25) echo "-4289 9722";; 26) echo "-4106 10550";; 4) echo "-4325 9246";; 24) echo "-4480 9248";; 23) echo "-4636 9120";;
  10) echo "-4636 8960";; 17) echo "-4669 8834";; 21) echo "-4824 8706";; esac; }
spawn() { set -- $(holdxz $1); tru $1 -1407 $(( $2 + 186 )) 90; }
if [ -n "$REPRO" ]; then # does the old vl6_up reproduce in this prefix? then the same with the analogue stick
  S6=$(tru -4264 -1407 10577 90); S25=$(tru -4289 -1407 9908 90)
  ccase $F rp_vl_j_up $S25 330 $CD "repro: chart_freeclimb20c vl_j_up (the first case of that session)" 26:80:140 20:100:104
  ccase $F rp_vl6_up $S6 260 $CD "repro: chart_freeclimb20c vl6_up" 26:100:160
  ccase $F rp_vl6_up2 $S6 260 $CD "repro 2" 26:100:160
  PAD="0:100:160" ccase $F rp_pad_up $S6 260 $CD "repro: pad 0 deg 100..160"
  PAD="45:100:160" ccase $F rp_pad_ur $S6 260 $CD "repro: pad 45 deg 100..160"
  HOLD=30 ccase $F rp_hold30 $S6 260 $CD "repro: hold 30" 26:100:160
  exit 0
fi
if [ -n "$CALIB" ]; then
  export AXDUMP=1 STICKDUMP=64
  ccase $F v21_cal_6_key_up $(spawn 6) 190 $CD "calibration: hold 6, KEY Up 80..130, axes + stick record dumped" 26:80:130
  ccase $F v21_cal_6_key_ur $(spawn 6) 190 $CD "calibration: hold 6, keys Up+Right 80..130" 26:80:130 27:80:130
  for a in 0 45 90 -45; do PAD="$a:80:130" ccase $F v21_cal_6_a$a $(spawn 6) 190 $CD "calibration: hold 6, pad $a deg, axes + stick record dumped" ; done
  unset AXDUMP STICKDUMP
  # camera yaw: forward = world (dx, dy) = the camera turned away from her heading (+y) by 30 / 60 deg
  for c in 0.5,0.866 -0.5,0.866 0.866,0.5; do
    for a in 0 45; do PAD="$a:80:130" ccase $F v21_cam_6_a${a}_c$c $(spawn 6) 190 $c "hold 6, pad $a deg, camera forward $c" ; done
  done
fi
# One case per (hold, angle): she must START on the hold under test, which the air attach does not guarantee. The fall-grab (profile 45) cannot re-take the hold she
# just let go of (player +0xEA0 detachedMarkup), so a reset that drops her from hold H catches the hold BELOW H instead. Consecutive cases therefore use different holds
# (angle outer loop, holds inner) and every case is checked: at tick 79 she must idle (S571) within 40 of the hold's root, else it is recorded again (up to 3 times;
# the failed attempt left her on another hold, so the next reset catches H).
startok() { # file hold
    set -- "$1" $(holdxz $2)
    awk -F'\t' -v x=$2 -v z=$3 '$1==79 { dx=$6-x; dz=$8-z; ok=($2==571 && dx*dx+dz*dz<1600); exit !ok }' "$1"
}
# warm-up: the first case after a load never catches (the old sessions began with the first-group jump cases): the S25 case of chart_freeclimb20c.sh
ccase $F v21_warm $(tru -4289 -1407 9908 90) 120 $CD "warm-up, not part of the sweep" 26:80:140
# CHEST=1: the chest while she chains hops (segment matrices: bone 14 = the spine the CliffclimbStances test measures, bone 17 = profile 27's chest; translation at +0x30), for the pose-pop limits
if [ -n "$CHEST" ]; then
  CV="c14x:b:3b0:f,c14y:b:3b4:f,c14z:b:3b8:f,c17x:b:470:f,c17y:b:474:f,c17z:b:478:f"
  for spec in "11 26:100:230" "6 26:100:230,27:100:230" "12 26:100:230" "3 26:100:230,27:100:230"; do
    set -- $spec; H=$1; K=$(echo $2 | tr ',' ' '); n=0
    while [ $n -lt 3 ]; do
      n=$((n+1))
      VARS="$CV" ccase $F v21_chest_h${H} $(spawn $H) 280 $CD "chest chain from hold $H, keys $2, attempt $n" $K
      startok "$OU_CHART_DIR/$F/v21_chest_h${H}.tsv" $H && break
      echo "RETRY chest hold $H"
    done
  done
fi
for a in ${ANGLES:-0 15 30 45 60 75 90 105 120 135 150 165 180 195 210 225 240 255 270 285 300 315 330 345}; do
  for H in ${HOLDS:-6 3 15 14 26 16}; do
    n=0
    while [ $n -lt 3 ]; do
        n=$((n+1))
        PAD="$a:80:130" ccase $F v21_h${H}_a$a $(spawn $H) 175 $CD "hold $H, pad $a deg (+ right of up) over ticks 80..130, attempt $n"
        startok "$OU_CHART_DIR/$F/v21_h${H}_a$a.tsv" $H && break
        echo "RETRY hold $H angle $a: started elsewhere" 
    done
  done
done
