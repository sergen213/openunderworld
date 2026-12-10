#!/bin/bash
# cine_bones_capture.sh [STREAM]: new game -> 001_pro_corridor, then `goto <STREAM's unit>` -> STREAM (default 030_med_yacht, which entering
# l1_seatop starts; any other stream is started with `cine_bones_capture.py play`), with py/cine_bones_capture.py's detours in PoseInstance
# recording every bone matrix tru.exe writes for the characters. STREAM outlasts the ring, so it is dumped every 8 s (env DUMP_EVERY) while it plays.
# Writes $O/001.raw, $O/STREAM-<n>.raw (+ .count), $O/STREAM.first and the reduced $O/001.json.
# Run one Wine session at a time: flock $OU_WORK/ou-wine.lock heavy.sh -m 8G bash cine_bones_capture.sh [STREAM]
WREF_SRC=$(cd "$(dirname "$0")/.." && pwd); . "$WREF_SRC/env.sh"; wref_private_prefix
W="$WREF_SRC/w.sh"; export W OU_WREF_DIR
C="python3 $WREF_SRC/py/cine_bones_capture.py"
STREAM=${1:-030_med_yacht}
read -r UNIT UNIT_ID < <(awk -F'\t' -v s="$STREAM" '$1 == s { print $2, $3 }' "$WREF_SRC/../../docs/formats/cinematics/inventory.tsv")
[ -n "${UNIT_ID:-}" ] || { echo "unknown stream $STREAM"; exit 2; }
O=${O:-$OU_WREF_DIR/cinebones}; rm -rf "$O"; mkdir -p "$O"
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
records() { $W wmem rd $(cut -d' ' -f2 "$OU_WREF_DIR/cinecap_cave.txt") 4 | tr -d ' \r\n' | sed 's/\(..\)\(..\)\(..\)\(..\)/0x\4\3\2\1/'; }
wait_start() { # wait up to $1 s for the records to grow
  n0=$(( $(records) )); s=$SECONDS; until [ $(( $(records) )) -gt $n0 ] || [ $((SECONDS - s)) -ge $1 ]; do sleep 1; done
  echo "playing at $(date +%s.%N) records $(( $(records) ))" | tee -a "$O/times.txt"; }
wait_end() { # until the records stop growing for 4 s (at most $1 s); with $2: dump to $2-<n>.raw every 8 s meanwhile
  s=$SECONDS; last=-1; t=$SECONDS; d=0
  while [ $((SECONDS - s)) -lt $1 ]; do
    n=$(( $(records) )); [ $n = $last ] && break; last=$n
    if [ -n "$2" ] && [ $((SECONDS - t)) -ge ${DUMP_EVERY:-8} ]; then $C dump "$2-$d.raw" | tee -a "$O/times.txt"; d=$((d+1)); t=$SECONDS; fi
    sleep 4
  done
  echo "ended at $(date +%s.%N) records $(( $(records) ))" | tee -a "$O/times.txt"; }
wait_start 400; wait_end 120
sleep 2
$C dump "$O/001.raw" | tee -a "$O/times.txt"
echo $(( $(records) )) > "$O/$STREAM.first" # the ring keeps 001's records: STREAM's start after this count
$W wmem goto "$UNIT"
if [ "$STREAM" != 030_med_yacht ]; then
  i=0; until $W wmem state 2>/dev/null | tr -d '\r' | grep '^main 1 ' | grep -qi "unit $UNIT " || [ $i -ge 60 ]; do sleep 5; i=$((i+1)); done
  sleep 20
  $W wmem state | tee -a "$O/times.txt"
  $C play "$UNIT_ID" "$STREAM" | tee -a "$O/times.txt"
fi
wait_start 400; wait_end 400 "$O/$STREAM"
sleep 2
$C dump "$O/$STREAM-end.raw" | tee -a "$O/times.txt"
"$WREF_SRC/stop.sh"
$C reduce "$O/001.json" 0 "$O/001.raw" # STREAM stays raw (a reduced JSON is ~1 GB): testdata reads the dumps with first seq $(cat $O/STREAM.first)
echo done
