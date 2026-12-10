#!/bin/bash
# cine_capture.sh: new game -> 001_pro_corridor, then `goto l1_seatop` -> 030_med_yacht, with py/cine_capture.py's detours on
# UpdateCamera / PoseInstance recording what tru.exe computes each frame. Writes $O/{001,030}.raw (+ .count) and the
# reduced JSON. Run one Wine session at a time: flock $OU_WORK/ou-wine.lock heavy.sh -m 8G bash cine_capture.sh
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
W="$WREF_SRC/w.sh"; export W OU_WREF_DIR
C="python3 $WREF_SRC/py/cine_capture.py"
O=${O:-$OU_WREF_DIR/cine}; rm -rf "$O"; mkdir -p "$O"
"$WREF_SRC/build.sh" > "$O/build.log" 2>&1 || { echo build failed; exit 1; }
"$WREF_SRC/start-kwin.sh"
systemctl --user stop "$WREF_TRU_UNIT" 2>/dev/null; wineserver -k 2>/dev/null; sleep 2
"$WREF_SRC/tru.sh"
i=0; until $W wkey click "Tomb Raider: Underworld - Setup" Ok | grep -q clicked || [ $i -ge 60 ]; do sleep 5; i=$((i+1)); done
sleep 30
k() { $W wkey key $1 250 > /dev/null; sleep ${2:-6}; }
k 26; k 0D; k 25; k 0D 8
"$WREF_SRC/shot.sh" "$O/menu.png"
$C install | tee "$O/install.log"
$W wkey key 0D 250 > /dev/null; sleep 3; $W wkey key 0D 250 > /dev/null
# the ring index of the detours (py/cine_capture.py) grows while a cutscene plays
records() { $W wmem rd $(cut -d' ' -f2 "$OU_WREF_DIR/cinecap_cave.txt") 4 | tr -d ' \r\n' | sed 's/\(..\)\(..\)\(..\)\(..\)/0x\4\3\2\1/'; }
wait_cine() { # wait up to $1 s for the records to grow, then until they stop growing for 4 s (at most $2 s)
  n0=$(( $(records) )); s=$SECONDS; until [ $(( $(records) )) -gt $n0 ] || [ $((SECONDS - s)) -ge $1 ]; do sleep 1; done
  echo "playing at $(date +%s.%N) records $(( $(records) ))" | tee -a "$O/times.txt"
  s=$SECONDS; last=-1; while [ $((SECONDS - s)) -lt $2 ]; do n=$(( $(records) )); [ $n = $last ] && break; last=$n; sleep 4; done
  echo "ended at $(date +%s.%N) records $(( $(records) ))" | tee -a "$O/times.txt"; }
wait_cine 400 120
sleep 2
$C dump "$O/001.raw" | tee -a "$O/times.txt"
$W wmem goto l1_seatop
wait_cine 400 300
sleep 2
$C dump "$O/030.raw" | tee -a "$O/times.txt"
$W wmem state > "$O/state.txt" 2>&1
"$WREF_SRC/stop.sh"
$C reduce "$O/001.raw" "$O/001.json"
$C reduce "$O/030.raw" "$O/030.json"
echo done
