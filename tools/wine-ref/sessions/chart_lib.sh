# Sourced by the chart_*.sh sessions: record lockstep chart traces (src/chart.c) into the reference corpus
# $OU_CHART_DIR/<family>/<name>.tsv with a sibling <name>.case.json (py/chart_case.py), contract in
# W/chart/wine/README.md. The caller has sourced env.sh (through w.sh) and set UNIT and OFF (tru = ours + OFF, "dx,dy,dz").
#   ccase FAMILY NAME "x,y,z,yaw" (tru frame) TICKS "camdx,camdy" "notes" vk:down:up ...   (key times in ticks)
# Each case first runs an unrecorded reset (RESET ticks, default 150: pinned at the spawn for HOLD ticks, then free with
# RESETKEYS, default Crouch 5..9 = let go): a hang survives a teleport (she stays attached to her ledge), so the reset
# drops her out of it; a fall left by the previous case has ended in the idle before the recorded hold begins.
# ONLY="case names": record only those cases of a session. Env per case: HOLD (ticks pinned at the spawn, default 30), SETTLE (free frames after the pin before tick 0, not
# recorded, default 0: tick 0 then starts in the idle the landing ends in), CAMDIST / CAMH (default 1264 / 300), VARS.
: "${OU_CHART_DIR:=$OU_WORK/chart/wine}"
CHART_PY="$WREF_SRC/py/chart_case.py"
ccase() {
    fam=$1; name=$2; sp=$3; ticks=$4; cam=$5; notes=$6; shift 6
    if [ -n "$ONLY" ]; then case " $ONLY " in *" $name "*) ;; *) return 0 ;; esac; fi   # ONLY="name ...": just those cases
    d="$OU_CHART_DIR/$fam"; mkdir -p "$d"
    cf=""; [ -n "$cam" ] && [ -z "$NOCAM" ] && cf="$cam,${CAMDIST:-1264},${CAMH:-300}"   # NOCAM=1: tru's own camera, unpinned
    [ "${RESET:-150}" -gt 0 ] && PAD= SPAWN="$sp" HOLD="${HOLD:-30}" CAMFOLLOW="$cf" "$WREF_SRC/w.sh" chart trace "${RESET:-150}" \
        ${RESETKEYS-11:5:9} > /dev/null
    SPAWN="$sp" HOLD="${HOLD:-30}" SETTLE="${SETTLE:-0}" OFFSET="$OFF" CAMFOLLOW="$cf" "$WREF_SRC/w.sh" chart trace "$ticks" "$@" \
        | tr -d '\r' > "$d/$name.tsv"
    python3 "$CHART_PY" write "$d/$name.case.json" --unit "$UNIT" --offset "$OFF" --spawn "$sp" --hold "${HOLD:-30}" \
        --settle "${SETTLE:-0}" --ticks "$ticks" --cam "$cf" --notes "$notes" -- "$@"
    python3 "$CHART_PY" summary "$d/$name.tsv" | cut -c1-600
}
# Position check after a goto: prints the player position; returns 1 if she is not near "x,y" (tru) within 20000.
cnear() {
    "$WREF_SRC/w.sh" wmem state | tr -d '\r' | awk -v xy="$1" 'BEGIN{split(xy,a,",")} {print}
        / pos /{for(i=1;i<=NF;i++) if($i=="pos"){dx=$(i+1)-a[1]; dy=$(i+2)-a[2]; if(dx*dx+dy*dy>4e8) exit 1}}'
}
# cunit UNIT: a fresh session in UNIT (README: only the first `wmem goto` of a session is reliable): stop, compositor,
# tru.sh, the front end driven by its state (not newgame.sh's fixed key list, whose presses were lost or landed in the
# attract movie on a loaded machine), goto, wait for the load. Prints the start position.
cunit() {
    "$WREF_SRC/stop.sh"; "$WREF_SRC/start-kwin.sh" > /dev/null || return 1
    # The private prefix's autosave is the last checkpoint of the previous session (a goto unit): with it the centre item
    # is RESUME GAME, which loads that unit instead of the prologue. Remove it (inside the prefix only; wref_private_prefix
    # has checked that no user directory links out) so the front end offers PLAY GAME again.
    wref_private_prefix; rm -f "$WINEPREFIX"/drive_c/users/*/Documents/Eidos/"Tomb Raider - Underworld"/Autosave.TRUSave
    "$WREF_SRC/tru.sh" || return 1
    # Setup dialog (if it opens): Ok. Main state 6 = "Create autosave file?" (NO selected: Left, Return); front-end
    # sub-state 7 = the attract movie after ~60 s idle (Escape); the main menu (main 10, sub-state 3): Return = PLAY GAME,
    # then Return on the difficulty (Tomb Raider selected). Up to ~10 min on a loaded machine.
    i=0; until "$WREF_SRC/w.sh" wmem state 2>/dev/null | grep -q "^main 1 " || [ $i -ge 60 ]; do
        "$WREF_SRC/w.sh" wkey click "Tomb Raider: Underworld - Setup" Ok > /dev/null 2>&1
        st=$("$WREF_SRC/w.sh" wmem state 2>/dev/null | tr -d '\r')
        case "$st" in
            "main 6 "*) "$WREF_SRC/w.sh" wkey key 25 200 > /dev/null; sleep 2; "$WREF_SRC/w.sh" wkey key 0D 200 > /dev/null ;;
            "main 10 fe 7 "*) "$WREF_SRC/w.sh" wkey key 1B 200 > /dev/null ;;
            "main 10 fe 3 "*) "$WREF_SRC/w.sh" wkey key 0D 200 > /dev/null ;;
        esac
        sleep 10; i=$((i+1)); done
    "$WREF_SRC/w.sh" wmem state | grep -qi "unit l3_main_bedroom" || { echo "new game did not reach the prologue" >&2; return 1; }
    [ "$1" = l3_main_bedroom ] && return 0
    # 2026-11-21: a goto 10 s after play began, while gameTracker flag 1 was still set (the prologue's opening
    # cinematic), left the game without frames (l3_main_hall): wait for the flags to clear first.
    i=0; until "$WREF_SRC/w.sh" wmem state | tr -d '\r' | grep -q " flags 00000000 " || [ $i -ge 60 ]; do sleep 5; i=$((i+1)); done
    sleep 20; "$WREF_SRC/w.sh" wmem goto "$1"; sleep 100
    i=0; until "$WREF_SRC/w.sh" wmem state | grep -qi "unit $1 " || [ $i -ge 12 ]; do sleep 10; i=$((i+1)); done
    "$WREF_SRC/w.sh" wmem state | tr -d '\r' | grep -i "unit $1 " || { echo "goto $1 failed" >&2; return 1; }
    # 2026-11-22: about half the l3_chapel gotos end with gameTracker flags 0x4000 and no frames advancing (every trace
    # S-1, or the next SPAWN lands in a stale state): wait up to 2 min for the flags to clear, else fail (callers retry)
    i=0; until "$WREF_SRC/w.sh" wmem state | tr -d '\r' | grep -q " flags 00000000 " || [ $i -ge 12 ]; do sleep 10; i=$((i+1)); done
    "$WREF_SRC/w.sh" wmem state | tr -d '\r' | grep -q " flags 00000000 " || { echo "goto $1: flags stay set" >&2; return 1; }
}
# cground: ccase with SETTLE (default 90) free frames before tick 0, for cases that start standing (the pin's landing
# has ended in the idle); cases that start with a fall or catch (hangs, holds, ladders) use ccase.
cground() { _s=${SETTLE:-0}; SETTLE=${GSETTLE:-90}; ccase "$@"; SETTLE=$_s; }
# cmeasure UNIT: OFF (tru = ours + d) from the instances present in both frames: `wmem inst` after the goto against
# our intros of the unit (ours/intros.cpp, its binary at $OU_INTROS, default $OU_WREF_DIR/intros/intros), solved by
# py/offset.py. Writes $OU_WREF_DIR/offset_UNIT.txt; returns 1 when too few instances agree.
cmeasure() {
    d="$OU_WREF_DIR/intros"; mkdir -p "$d"
    [ -s "$d/$1.txt" ] || "${OU_INTROS:-$d/intros}" "${OU_GAME:-/mnt/1st4TB/Tomb Raider Underworld}" "$1" > "$d/$1.txt" || return 1
    "$WREF_SRC/w.sh" wmem inst | tr -d '\r' > "$OU_WREF_DIR/inst_$1.txt"
    r=$(python3 "$WREF_SRC/py/offset.py" "$d/$1.txt" "$OU_WREF_DIR/inst_$1.txt") || { echo "$r" >&2; return 1; }
    echo "$1 $r" | tee "$OU_WREF_DIR/offset_$1.txt"; OFF=${r%% *}
}
# tru X Y Z YAWDEG: a spawn given in our frame (as the GameReal tests give it) as the tru frame "x,y,z,yawrad" for ccase.
tru() { echo "$OFF" | awk -F, -v x="$1" -v y="$2" -v z="$3" -v w="$4" '{printf "%.2f,%.2f,%.2f,%.5f", x+$1, y+$2, z+$3, (w+90)*3.14159265/180}'; }
# creplay CASE.json NEWNAME [FAMILY]: record a case again from its .case.json (spawn.tru, hold, settle, camera, keys) with
# the current env columns (VARS, ANIM, CALLS, RAY) under FAMILY/NEWNAME (default: the case's own family).
creplay() {
    eval "$(python3 - "$1" <<'PY'
import json, sys
c = json.load(open(sys.argv[1])); s = c['spawn']
print('_sp=%s _ho=%d _se=%d _ti=%d _cam=%s _keys="%s"' % (','.join('%g' % v for v in s['tru']), s.get('hold_ticks', 30),
      s.get('settle_ticks', 0), c['ticks'], ','.join((c.get('camera_follow') or '').split(',')[:2]), ' '.join(c['keys_vk_down_up_ticks'])))
print('_notes="replay of %s with extra columns"' % sys.argv[1].split('/')[-1][:-10])
PY
)"
    fam=${3:-$(basename "$(dirname "$1")")}
    HOLD=$_ho SETTLE=${CSETTLE:-$_se} ccase "$fam" "$2" "$_sp" "$_ti" "$_cam" "$_notes" $_keys   # CSETTLE: override the case's settle
}
