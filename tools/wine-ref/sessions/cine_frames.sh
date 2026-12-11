#!/bin/bash
# cine_frames.sh STREAM F,F,...: play cutscene STREAM in tru.exe and capture the listed stream frames: a PNG of each
# (the presented frame whose camera update had that current frame), its camera matrix / FOV, the projections the
# renderer built and the back-buffer size (py/cine_frames.py). New game first; 001_pro_corridor is captured as the
# prologue plays it, any other stream after `wmem goto <its unit>` through 0x4ADB50 Cinematic_Play in the game thread.
# OUTFIT=keep keeps the prologue outfit after the goto (default: the unit's own, py/cine_frames.py unit-outfit).
# GOTO=<unit> jumps to another unit than the inventory's (one that loads the stream's unit too).
# PLAYDELAY=<s> waits before the play; PREPLAY=<stream>[,...] plays other streams of the unit first.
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
UNIT=${GOTO:-$UNIT}  # GOTO=<unit>: jump there instead (the stream's unit must still be loaded with it)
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
# POLL=<s>: while serving, every <s> seconds log the game state, the handler and its current frame (+0x2C) to poll.log
# and grab the window (poll-HHMMSS.png): when does the picture go black, and what changes with it
poll_bg() {
  ( while kill -0 $SERVE 2>/dev/null; do
      be() { sed 's/\(..\)\(..\)\(..\)\(..\)/\4\3\2\1/'; }  # wmem rd prints the bytes in memory order
      h=$(handler | be); cur=-; [ "$h" != 00000000 ] && cur=$((0x$($W wmem rd $(printf '%X' $((0x$h + 0x2C))) 4 | tr -d ' \r\n' | be)))
      echo "$(date +%T) $(state) handler $h current $cur" >> "$O/poll.log"
      "$WREF_SRC/shotc.sh" "$O/poll-$(date +%H%M%S).png" > /dev/null 2>&1
      sleep "$POLL"; done ) &
}
if [ "$STREAM" != 001_pro_corridor ]; then
  # in play (the prologue), then 001_pro_corridor played and over
  i=0; until state | grep '^main 1 ' | grep -qv 'player 00000000' || [ $i -ge 60 ]; do
      state | grep -q '^main 10 ' && $W wkey key 0D 250 > /dev/null; sleep 10; i=$((i+1)); done
  i=0; until [ "$(handler)" != 00000000 ] || [ $i -ge 60 ]; do sleep 2; i=$((i+1)); done
  i=0; until [ "$(handler)" = 00000000 ] || [ $i -ge 150 ]; do sleep 2; i=$((i+1)); done
  sleep 5; log "prologue: $(state)"
  [ "${OUTFIT:-unit}" = unit ] && $C unit-outfit | tee -a "$O/session.log"  # OUTFIT=keep: the prologue's sweater
  # armed before the goto, served from then on: a unit whose script plays the stream at load (030_med_yacht in l1_seatop)
  # runs it at once, at one stream frame per update
  # LOADPLAY=wait: the unit plays another stream at load (l1_cineseatop plays 030_med_yacht): let it end, then arm and play
  # this one; LOADPLAY=replace: play this one over it at once
  serve_bg() { $C arm "$FRAMES"; $C serve "$O" "${SERVE_TIMEOUT:-1200}" >> "$O/session.log" 2>&1 & SERVE=$!; }
  [ "${LOADPLAY:-auto}" = auto ] && [ -z "${PREPLAY:-}" ] && serve_bg
  $W wmem goto "$UNIT" | tee -a "$O/session.log"
  # the unit name changes at once; loading is main mode 10, then play (1) with a player again
  i=0; until state | grep -q '^main 10 ' || [ $i -ge 30 ]; do sleep 1; i=$((i+1)); done
  if state | grep -q '^main 1 .*flags [0-9a-f]*[13579bdf] '; then
      # seen twice (l1_cineseatop, l4_ballcourt): the change stays pending (gameTracker flags bit 0) and nothing loads
      log "goto $UNIT pending, never loaded: $(state)"; kill $SERVE; "$WREF_SRC/stop.sh"; exit 3; fi
  i=0; until state | grep '^main 1 ' | grep -qi "unit $UNIT " && ! state | grep -q 'player 00000000' || [ $i -ge 60 ]; do
      sleep 5; i=$((i+1)); done
  log "loaded: $(state)"
  $C device "$O/device.json" | tee -a "$O/session.log"
  i=0; until [ "$(handler)" != 00000000 ] || [ $i -ge 10 ]; do sleep 2; i=$((i+1)); done
  if [ "${LOADPLAY:-auto}" = wait ]; then
      i=0; until [ "$(handler)" = 00000000 ] || [ $i -ge 300 ]; do sleep 2; i=$((i+1)); done
      sleep 5; log "load-time stream over: $(state)"; serve_bg; fi
  # PREPLAY=<stream>[,<stream>...]: play other streams of a loaded unit first, in order, letting each end, then arm and play
  # this one (340_hel_endgame: on a fresh l7_yggdrasil_end load 320_hel_boss has not played; 340 carries Lara into its trigger
  # and 320's open stops 340. l2_maproom: Cinematic_Play plays the unit's first stream not played yet, whatever the index, so
  # 100_tha_thor needs PREPLAY=095_tha_powerup; 100 then ends in a level load, so 105_tha_powerdown is not reachable this way)
  if [ -n "${PREPLAY:-}" ]; then
      for p in ${PREPLAY//,/ }; do
          $C play "$UNIT_ID" "$p" 2>&1 | tee -a "$O/session.log"
          i=0; until [ "$(handler)" != 00000000 ] || [ $i -ge 30 ]; do sleep 1; i=$((i+1)); done
          i=0; until [ "$(handler)" = 00000000 ] || [ $i -ge 600 ]; do sleep 2; i=$((i+1)); done
          sleep 5; log "pre-play $p over: $(state)"; done
      serve_bg; fi
  $W wmem inst > "$O/instances.txt" 2>&1
  sleep "${PLAYDELAY:-0}"  # PLAYDELAY=<s>: let the unit's neighbours stream in before the play
  if [ "${LOADPLAY:-auto}" = replace ]; then  # play this one over the load-time stream, while its unit is still loaded
      log "replacing the load-time stream (handler $(handler))"; serve_bg; $C play "$UNIT_ID" "$STREAM" | tee -a "$O/session.log"
  elif [ "$(handler)" != 00000000 ]; then log "a stream plays at load: not started again"
  else $C play "$UNIT_ID" "$STREAM" 2>&1 | tee -a "$O/session.log"
       [ "${PIPESTATUS[0]}" = 0 ] || { log "play failed: not serving"; kill $SERVE; }; fi
  [ -n "${POLL:-}" ] && poll_bg
  wait $SERVE
else
  $C device "$O/device.json" | tee -a "$O/session.log"
  $C serve "$O" "${SERVE_TIMEOUT:-900}" | tee -a "$O/session.log"
fi
sleep 2
$C dump "$O/$STREAM.raw" | tee -a "$O/session.log"
state > "$O/state.txt"
"$WREF_SRC/stop.sh"
$C reduce "$O/$STREAM.raw" "$O/$STREAM.json" "$STREAM" "$O" | tee -a "$O/session.log"
log done
