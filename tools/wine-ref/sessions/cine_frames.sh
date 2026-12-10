#!/bin/bash
# cine_frames.sh STREAM F,F,...: play cutscene STREAM in tru.exe and capture the listed stream frames: a PNG of each
# (the presented frame whose camera update had that current frame), its camera matrix / FOV, the projections the
# renderer built and the back-buffer size (py/cine_frames.py). New game first; 001_pro_corridor is captured as the
# prologue plays it, any other stream after `wmem goto <its unit>` through 0x4ADB50 Cinematic_Play in the game thread.
# OUTFIT=keep keeps the prologue outfit after the goto (default: the unit's own, py/cine_frames.py unit-outfit).
# STEP=0 leaves tru.exe's cutscene step mode off (default on: one whole stream frame per drawn frame, fraction 0).
# Writes $O (default $OU_WREF_DIR/frames/STREAM): frame_FFFF.png, STREAM.raw (+ .count), STREAM.json, serve.log, state.txt.
# One Wine session at a time: heavy.sh -m 8G flock -w 20 -E 99 $OU_WORK/ou-wine.lock bash cine_frames.sh STREAM F,F
set -u
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
STREAM=${1:?stream}; FRAMES=${2:?frames}
W="$WREF_SRC/w.sh"; export W OU_WREF_DIR WREF_SRC
C="python3 $WREF_SRC/py/cine_frames.py"
INV="$WREF_SRC/../../docs/formats/cinematics/inventory.tsv"
read -r UNIT UNIT_ID < <(awk -F'\t' -v s="$STREAM" '$1 == s { print $2, $3 }' "$INV")
[ -n "${UNIT_ID:-}" ] || { echo "unknown stream $STREAM (not in $INV)"; exit 2; }
O=${O:-$OU_WREF_DIR/frames/$STREAM}; rm -rf "$O"; mkdir -p "$O"
log() { echo "$(date +%T) $*" | tee -a "$O/session.log"; }
state() { $W wmem state 2>/dev/null | tr -d '\r'; }
"$WREF_SRC/build.sh" > "$O/build.log" 2>&1 || { echo build failed; exit 1; }
"$WREF_SRC/start-kwin.sh" > /dev/null
systemctl --user stop "$WREF_TRU_UNIT" 2>/dev/null; wineserver -k 2>/dev/null; sleep 2
"$WREF_SRC/tru.sh"
i=0; until $W wkey click "Tomb Raider: Underworld - Setup" Ok | grep -q clicked || [ $i -ge 60 ]; do sleep 5; i=$((i+1)); done
sleep 30
k() { $W wkey key $1 250 > /dev/null; sleep ${2:-6}; }
k 26; k 0D; k 25; k 0D 8
"$WREF_SRC/shot.sh" "$O/menu.png"
$C install | tee -a "$O/session.log"
[ "${STEP:-1}" = 1 ] && $C step on | tee -a "$O/session.log"
[ "$STREAM" = 001_pro_corridor ] && $C arm "$FRAMES"
$W wkey key 0D 250 > /dev/null; sleep 3; $W wkey key 0D 250 > /dev/null
handler() { $W wmem rd E7F1C0 4 | tr -d ' \r\n'; }
if [ "$STREAM" != 001_pro_corridor ]; then
  # in play (the prologue), then 001_pro_corridor played and over
  i=0; until state | grep '^main 1 ' | grep -qv 'player 00000000' || [ $i -ge 60 ]; do
      state | grep -q '^main 10 ' && $W wkey key 0D 250 > /dev/null; sleep 10; i=$((i+1)); done
  i=0; until [ "$(handler)" != 00000000 ] || [ $i -ge 60 ]; do sleep 2; i=$((i+1)); done
  i=0; until [ "$(handler)" = 00000000 ] || [ $i -ge 150 ]; do sleep 2; i=$((i+1)); done
  sleep 5; log "prologue: $(state)"
  [ "${OUTFIT:-unit}" = unit ] && $C unit-outfit | tee -a "$O/session.log"  # OUTFIT=keep: the prologue's sweater
  $W wmem goto "$UNIT" | tee -a "$O/session.log"
  i=0; until state | grep '^main 1 ' | grep -qi "unit $UNIT " || [ $i -ge 60 ]; do sleep 5; i=$((i+1)); done
  sleep 20; log "loaded: $(state)"
  $W wmem inst > "$O/instances.txt" 2>&1
  $C arm "$FRAMES"
  $C play "$UNIT_ID" "$STREAM" | tee -a "$O/session.log"
fi
$C device "$O/device.json" | tee -a "$O/session.log"
$C serve "$O" "${SERVE_TIMEOUT:-900}" | tee -a "$O/session.log"
sleep 2
$C dump "$O/$STREAM.raw" | tee -a "$O/session.log"
state > "$O/state.txt"
"$WREF_SRC/stop.sh"
$C reduce "$O/$STREAM.raw" "$O/$STREAM.json" "$STREAM" "$O" | tee -a "$O/session.log"
log done
