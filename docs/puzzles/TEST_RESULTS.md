# Puzzle test results

## 0.79.0 release testing · 2026-12-14 UTC

The Release build passed **205 focused tests**. The first 203 covered gameplay
(58), saves (31), physics (30), progression (11), scripts (43), animation
(24), jumps (5) and AI (1). The two additional checks were
`ProgressionReal.CriticalGates` and
`Ai.GeneratorRemovalHasItsOwnDistanceAndPreservesTotal`. The source and test
trees were unchanged across the reboot. The database generator passed all
20 structure checks.

- The bedroom test checks the grapple pull and the serpent gate test distinguishes
  a held button from repeated tugs. The save tests include 14 positions in the
  [temple drop and jump sequences](CHECKPOINT_VALIDATION.md#jaguar-head-temple-gate).
- During development, the [Jaguar Head input replay](../../tests/selftests/ch12_window_to_jaguar_head.json)
  passed all eight steps in 1,656 ticks from the window. It checks the pickup
  and checkpoint. The approach, return trip and full campaign remain unverified.
  The low jump caught the sill six ticks earlier than on Windows.
- The host froze during compilation of the separate sanitizer build. The full
  bundled replay suite, sanitizer runs and Vulkan and ray tracing checks were
  not completed on this candidate. The documentation counter also rejected the
  existing M94 run-stop status. The same parser error reproduced on 0.78.1.

## 0.78.1 release testing · 2026-12-14 UTC

The pre-tag AppImage passed **119 of 119** cases with `--self-test-puzzles`
in 723.9 seconds of recorded execution time. No cases were skipped. The
script failure count was zero. The guard measured a 2,774 MiB peak with at
least 18,503 MiB available on the host. The SHA-256 of this test build was
`e4aa909cab334b4d731ba92c938d338a8d7abde17ceb57436676b34587d7397f`.

| Starting point | Passed | Steps | Checks | Simulation ticks |
|---|---:|---:|---:|---:|
| Chapter start (`chapter_input`) | 15 | 337 | 1,501 | 149,578 |
| Unit entry (`local_input`) | 10 | 55 | 256 | 22,708 |
| Staged setup (`fixture`) | 94 | 511 | 2,121 | 175,935 |
| Total | 119 | 903 | 3,878 | 348,221 |

All 119 tick counts and all 903 step end snapshots, end conditions and
measurements matched the 0.78.0 release test. Of the previous 3,856 checks,
3,854 were identical. The two changed checks used to require a visible
portable Jaguar Head after insertion. The revised cases require that copy
to disappear. The suite also gained 22 checks. Eight final simulation
hashes differ on routes involving the eye handle, calendars, tower power
blocks or Arctic gears. The hash includes the portable object's hidden flag.

The same AppImage passed **154 of 154** cases under `--self-test` in
856.0 seconds. The report contains 1,075 steps, 4,464 checks and 368,682
simulation ticks, with no skips or script failures. It covers 16 chapter
starts, 11 unit entries and 127 fixtures. Peak memory was 2,804 MiB and
the lowest available memory sample was 18,652 MiB. [puzzle-compare.py](../../tools/puzzle-compare.py)
found zero differences across the 119 common cases, including their steps
and simulation hashes. The general suite drew 509 frames. The puzzle suite
skipped drawing. The separate real-time checks below measure rendering.

### Moving an item into a socket

The first build that retired portable items exposed two failing calendar
cases. Hiding the portable alone left the wrong assembly on screen. The
revised renderer also applies each section's draw group mask. With input
replays, the Jaguar Head (6604) disappeared on tick 981 and the headdress
(5228) on tick 1,354. Each socket showed the fitted part and emitted 9237
on the same tick. In the Mediterranean replay, 971 transferred to 233 on
tick 19,196 and 970 to 232 on tick 20,037. These times identify samples
in the recordings. The game uses authored events to determine the handoff.

The fixtures cover individual mechanisms and recovery cases. See the
[route matrix](PUZZLE_PARITY_MATRIX.md) for gaps in continuous play.

**Existing saves.** A 0.78.0 recording from the yacht produced a save with
both handles seated. Both portable meshes were still visible after reload.
In 0.78.1 the same save hides 970 and 971. The socket masks on 231, 232 and
233 remained 0x34, 0x4E and 0x36. Front and side captures in Vulkan showed
one handle per fitted socket. Both side views used full RT. Two further
0.78.0 saves, before and after the Jaguar Head interaction, showed the empty
mount and the fitted head respectively with full RT. These are visual
and legacy save checks. The Mexico saves used a staged approach.

The [90-tick disc test](#mediterranean-disc-rendering) passed again under
OpenGL, Vulkan without RT and Vulkan with full RT. All three captures
showed eyes and dashes. Each inspector log retained SHA-256 prefix
`6ba15e62aef13d03`, including the change on tick 61. The RT run used
1,201 BLAS with shadows and water reflections.

### Hallway and eye gate streaming

Both pre-tag AppImages ran the same chapter inputs with asynchronous
streaming. The 0.78.1 runs passed all 47 prologue steps and 45 yacht
steps. All 92 end snapshots and measurements matched 0.78.0, as did the
two final simulation hashes (`e87a33dfad7f0930` and `afeb67f169450d06`).
The player entered the same rooms on the same ticks. Peak memory was
2,701 MiB with a minimum of 19,002 MiB available on the host in 0.78.1.

| Room entered | Entry tick | Work joined at tick | 0.78.0 world (ms) | 0.78.1 world (ms) | 0.78.1 scene + upload (ms) | 0.78.1 whole frame (ms) |
|---|---:|---:|---:|---:|---:|---:|
| Bedroom hallway | 3,372 | 3,432 | 2,097.70 | 11.19 | 10.21 | 30.39 |
| Main hall | 7,909 | 7,969 | 705.60 | 0.46 | 6.20 | 19.50 |
| Norse hallway past the eyes | 23,518 | 23,578 | 1,142.84 | 6.93 | 10.05 | 29.86 |

World time covers the simulation tick that adds the new neighbours.
The last column includes that work and the cost of rendering. It was also
the longest frame within 30 frames on either side of each join in this run.
The chapter change at tick 9,788 uses a loading screen and is excluded.
These samples use a fixed render schedule with VSync off. Actual display
rates and wait times depend on the GPU, storage, compositor and scene.

Run each version separately on the RX 7900 XTX (RADV 26.3.2) with the
enhanced preset. Use a fresh output directory per version. The compiler
and shader workers used the default allocator settings. Leave asynchronous
streaming enabled. The suite runner uses synchronous loading, which
changes when some secondary sounds and script events appear.

```sh
out=$(mktemp -d) || exit 1
printf 'Writing reports to %s\n' "$out"
for route in ch01_prologue_to_avalon ch02_avalon_eyes_and_treasures
do
  OU_FRAME_TIMES="$out/$route.time" ou-game --game-dir "$OU_GAME_DIR" \
    --preset enhanced --renderer vulkan --rt off --render-hz 30 \
    --no-vsync --no-overlay --width 480 --height 270 --no-audio --no-movies \
    --self-test "tests/selftests/$route.json" --self-test-report "$out/$route.json" \
    >"$out/$route.log" 2>&1 || exit 1
done
```

The 0.78.1 CSV records elapsed wall time at the next loop boundary. In
these recordings use frames 1,491 and 3,760 for the manor, and 11,789
for the sea. The manor recording starts after 450 introductory ticks.
The older build only logs the world and scene durations for these replays.

## 0.78.0 release testing · 2026-12-14 UTC

The revised pre-tag AppImage passed **119 of 119** puzzle scenarios in 839.5 seconds
of recorded execution time. It peaked at 5,219 MiB, with at least 19,545 MiB
available on the host. No cases were skipped. There were no unresolved script
calls. The SHA-256 below identifies the test binary built before tagging.

`14d57149b45dc131d90eb349414b3aebe35ee741aa476043107e0c1d2892f52d`

| Starting point | Passed | Steps | Checks | Simulation ticks |
|---|---:|---:|---:|---:|
| Chapter start (`chapter_input`) | 15 | 337 | 1,492 | 149,578 |
| Unit entry (`local_input`) | 10 | 55 | 256 | 22,708 |
| Staged setup (`fixture`) | 94 | 511 | 2,108 | 175,935 |
| Total | 119 | 903 | 3,856 | 348,221 |

The staged cases include isolated placements, inventory and checkpoint tests.
These results cover the [recordings](../../tests/selftests). A continuous
campaign and Treasure Hunt remain open in the [matrix](PUZZLE_PARITY_MATRIX.md).

The same package passed **154 of 154** scenarios under `--self-test` in
992.6 seconds, with 1,075 steps, 4,442 checks, 368,682 simulation ticks and
no script failures. Peak memory was 3,370 MiB. The lowest available memory
sample was 19,626 MiB. Of these scenarios, 16 start at a chapter, 11 at
a unit entry and 127 use staged setups. The 119 common scenarios match
across reports in [puzzle-compare.py](../../tools/puzzle-compare.py),
including all step data, entry conditions, ticks and simulation hashes.
The general suite includes 509 frames drawn by the engine test. All other
cases in these two suite reports skip gameplay drawing.

### Mediterranean disc rendering

The 0.78.0 pre-tag AppImage displayed mixed eyes and dashes in three 1024×720
captures on an RX 7900 XTX. I checked the actual images in OpenGL, Vulkan
with RT off and Vulkan with RT full. The latter reported 1,201 BLAS,
ray-traced shadows and water reflections. The 90-tick inspector logs were
byte-identical (SHA-256 prefix `6ba15e62aef13d03`). The group peaked at
1,631 MiB and left at least 20,693 MiB available.

The first diagnostic mistakenly required the visible clue on the initial
tick. With this load the masks for 231, 232 and 233 start at 7e / fe / fe.
On tick 61 the script calls 231:61 and the masks change to 34 / ce / b6.
All three runs match both phases. This is a fixed-camera rendering fixture.
Repeat with `--renderer vulkan --rt off` and `--renderer vulkan --rt full`
and give each capture its own output paths.

```sh
ou-game --game-dir "$OU_GAME_DIR" --level 'pc-w\l1_seafloor.drm' \
  --renderer opengl --rt off --preset enhanced --width 1024 --height 720 \
  --no-vsync --no-overlay --sync-loads --no-audio --no-movies \
  --spawn 6900,-2500,-3390,0 --camera 7800,-1267,-2000,11172,-1267,-2000,0,0,1,60 \
  --frames 90 --render-hz 60 --report-objects 231,232,233 \
  --screenshot discs.ppm --puzzle-log discs.jsonl
```

### Yacht to the eye door at different frame rates

All ten pre-tag AppImage runs passed the 220 checks in the 45-step
`ch02_avalon_eyes_and_treasures` route. Each ended at tick 28,889 with
simulation digest `24999c96e8976fbf`. The six fixed OpenGL schedules
(30, 60, 120, 144, 165 and 240 Hz) and the variable schedule used
`--draw-last`. The variable run had 15,408 frame iterations and 1,926
reported drops. These seven runs test scheduling.

Three runs drew gameplay at 480 × 270 with VSync disabled. Uncapped OpenGL
drew 58,480 frames and reported seven drops. Both 30 Hz Vulkan runs drew
14,444 frames with zero drops. RT was off in one and active at full in the
other. The inspector logs for 231, 232, 233, 970 and 971 matched the
144 Hz log byte for byte. SHA-256 was
`98951ff7abf0431ea8d9f77f48a565ac939e931c99c1e291261be8fd76b90580`.
All ten matched on 42 emitter samples and 26,771 sound events in order,
including 53 disc cues. Audio output was disabled. Running these in
sequence peaked at 2,712 MiB and left at least 17,109 MiB available.

Against [the Windows recordings](REVERSE_ENGINEERING.md), both pickups
lasted 78 ticks, both insertions 151 and all four turns 145. Transfers
occurred at offsets 38 and 89. The carry layer reached full weight in two
ticks and faded over eight on insertion. Across 2,951 full-weight samples,
the key origin stayed 46.993–47.004 units from segment 55 and
37.167–37.174 from 71, inside the measured Windows ranges.

The recordings have different approaches. Exit position differences were
166.479 and 138.577 units for pickups 971 and 970, 0.044 and 0.050 for
their insertions and at most 0.455 for turns. The largest within-window
differences were 516.487 units (insertion of 970) and 121.13° (left turn).
Matching event timing and grip distances leaves those paths, finger poses,
camera motion and audible playback unverified.

### Selected routes

These runs used GOG data, the OpenGL backend and synchronous loads. In self-test
mode `--draw-last` skips gameplay drawing entirely. The three restores in the serpent
room start at a local spawn. The trip from the ice uses chapter selection.
Neither establishes a campaign save from the previous chapter.

| Scenario | Steps | Checks | Simulation ticks | Simulation hash |
|---|---:|---:|---:|---|
| `ch02_avalon_eyes_and_treasures` | 45 | 220 | 28,889 | `24999c96e8976fbf` |
| `ch02_avalon_handle_recovery` | 33 | 201 | 14,000 | `82d7ca747e579541` |
| `ch02_serpent_door` | 17 | 60 | 4,644 | `07463643188e2fe2` |
| `ch11_study_gauntlet` | 12 | 75 | 1,805 | `009f4d247a661229` |
| `ch19_thin_ice_dive` | 3 | 16 | 5,046 | `e4e52d012e1cd03b` |
| `ch19_arctic_sea_from_ice` | 60 | 395 | 43,946 | `90e058ca54b053ef` |
| `ch19_arctic_sea_gears` | 11 | 88 | 10,866 | `df4ba389ed2dd365` |
| `ch19_arctic_sea_stone_niche` | 4 | 18 | 2,615 | `69e4b386239fc17f` |

The handle recovery starts on the yacht without fixtures. Handle 970 attaches at tick
3,535. Handle 971 attaches at 7,397, falls at 7,560 and reattaches at 7,755. No held
UID retains a loose body on that tick. On the last turn the PC and native hidden groups
are 2a / 5c / 56. The route checks the reveal, enters the flooded hallway and reaches
checkpoint 779. The [other route](../../tests/selftests/ch02_avalon_eyes_and_treasures.json)
ends with left mask 74. Expecting 74 on both solutions caused the first comparison to fail.

The eight reruns passed 1,073 checks in 185 steps without script failures. The
group peaked at 1,807 MiB, with 21,362 MiB available at the lowest sample.
The study row includes the midair restore and both descents.
The 60-step run ends with four treasures,
both restored gears, the three raised swords and stones 9270–9273 in sockets 9120–9123.
The rest of Helheim remains open.

### Into the Niflheim alcove

The joined route passed 129 steps and 569 expectations in 48,648 gameplay ticks
(`2a6a71075868c6bb`, OpenGL, 60 Hz, zero gameplay frames drawn). It started in the manor,
used no fixtures and raised no script faults. Two runs produced the same digest.
The second peaked at 2,787 MiB with 20,839 MiB available at the lowest sample.
The engine moved the player at the chapter change, yacht scene and serpent reveal.
All walking, swimming, climbing and puzzle steps used normal input.
Two earlier attempts stopped at the submerged arch and the edge of the stone ramp.
The current recording pauses before the turn at the arch and approaches the ramp
from farther right. See the independent corner tests below.

The event log records 702 activating 696 at script tick 52,798, the end of the
scene at 54,536, then the checkpoint and autosave at 54,549. This resolves the
missing activation in the 0.77.0 log. At tick 54,690 the route crossed checkpoint
633. In [the jar alcove](../../tests/routes/niflheim.json), the kick moved urn
635 through section state 2 to 1. Pickup 536871547 occurred on frame 32 of
`hosted:2409`, raising the count to 11. No relocation occurred on the stairs.
The route checks the pickup frame explicitly.

### Running jump at the pool

The four [PC captures](REVERSE_ENGINEERING.md#jump-from-the-pool-corner) and native
replays began within 0.09 game units after settling. In 135 samples the movement mask
differed on ticks 2 and 89, the edges of Forward. The jump press and release agreed.
All four native replays reached the raised surface with the S287 block.

| Start X | PC finish (local XYZ) | Previous native Z | New native finish | Final distance to PC |
|---:|---|---:|---|---:|
| 1421 | 1245, 7188, −210 | −388 | 1166, 7183, −204 | 79.16 |
| 1445 | 1179, 7148, −204 | −388 | 1166, 7183, −204 | 37.50 |
| 1468 | 1140, 7125, −199 | −200 | 1163, 7182, −203 | 61.34 |
| 1492 | 1185, 7152, −204 | −200 | 1165, 7183, −204 | 36.90 |

The values use full precision before rounding the XYZ columns. The native first
airborne clip began on sample 15 and the running landing on 30. At X 1421 the PC
entered S294 on 14 and S1033 on 24. These are local collision tests with a fixed
camera. They leave the trajectory and timing discrepancies open.

### Thailand column and side wall

The first 0.78.0 AppImage candidate passed 118 of 119 puzzle cases. The old
recording held Left across the gap and relied on an automatic leap. The revised
[route](../../tests/selftests/ch07_thailand_route.json) presses Jump there. On the
next patch of rock, holding Up now reaches the railing in the same 22 ticks
as the PC fixture. The test checks four clips in order and still requires
ledge 934. See [the PC observations](EARLY_CAMPAIGN.md#the-remnants).

The first full replay with the new movement reached step 86. Lara approached
the corner at 40° and jumped off the wrong wall. Turning toward the intended
wall before the run led to a 53° takeoff, the north wall and ledge 756.
The native replay from the yacht through the approach to Bhogavati passed all
96 steps and 303 checks, with no script failures. The report recorded 32,960
simulation ticks and hash `30c62dd89984266e`. There are no placement or
inventory fixtures in this route. It starts at chapter selection.

### Focused checks after 0.77.0

The combined rerun passed all 90 gameplay, 7 save, 44 chart,
18 gate and 29 physics tests. Thirteen additional movement checks passed in the
pool and jump group. The first pass skipped the opt-in switch
survey and failed the Bhogavati cage test. The survey passed with `OU_SWITCH_SURVEY=1`.
The [cage fixture](EARLY_CAMPAIGN.md#bhogavati) also caught a later respawn once
the actors used their authored navigation layers. The second trace showed that
the pan was still supported before death. Keeping the same wait and responding to
the encounter throughout it passed the 18 gate cases and two isolated repetitions.
Each cage run checked both beams, one reveal, checkpoint order and the reload.
These are subsystem results. They do not cover the walk between the two scales.

The enemy tests passed 49 cases and the opt-in `AiReal.Survey` separately with
`OU_AI_SURVEY=1`. In the study fixture both actors completed two jumps while
the hall was loaded. In a second recording without a restore, 4684 began
pursuit and 4685 remained idle at the opposite end of the room. The
[study route](../../tests/selftests/ch11_study_gauntlet.json) checks the
descent with a live restore instead.

### Retreat from the study

Three local native diagnostics used the [study input](../../tests/selftests/ch11_study_gauntlet.json)
from the stair hall. After `in_the_study` or the delay below, use
`go -24400 1900 220`, `go -20620 1900 190`, `wait 0.6` and sample once
per second. All three reached the stairs at about (−20806, 1900, −2845)
without a player placement during the return. Checkpoint 4622 stayed active.

| Departure | Movement | Observed result |
|---|---|---|
| End of step 7, world tick 1,154 | 723 ticks including the remaining lock on movement | Both thralls stayed upstairs through 12 more seconds. Spider 4721 reached the stairs. |
| End of step 12 after the midair save and load, world tick 1,709 | 420 ticks | Thrall 4684 followed to (−21246, 1907, −2592). It and spider 4721 hit Lara. The survival check failed on the eleventh second. |
| End of step 7 followed by 9.25 seconds of standing still, world tick 1,709 | 420 ticks | The return and ten one-second observations matched the reload run in every expectation, measurement and end state. |

This establishes a timing difference. The two later departures agree with
each other. A [PC comparison](https://tombraiders.net/stella/walks/TR8walk/details/manor7.html)
with the same delays is still needed before imposing a boundary on pursuit.
These diagnostics are separate from the packaged suite.

## 0.77.0 release testing · 2026-12-14 UTC

The published stable AppImage is 100,309,496 bytes. Its SHA-256 is
`328492090ce2eaed8d1a4839ec12f62d7e65195907ce16e6a00b717cf4434194`.
The 0.76.1 launcher detected the signed latest manifest, installed 0.77.0 and
reported it current. A comparison with the signed build and original backup
matched both files byte for byte. The launcher self-test also passed.

The fifth candidate passed all **117 puzzle scenarios** on the GOG data in 13 minutes
35 seconds. The test process group peaked at 5,499 MiB and the host kept at least 18,928 MiB
available. No scenario was skipped and no unresolved script call was recorded. This measures the actions in the
[input files](../../tests/selftests). It leaves the gaps in the [chapter matrix](PUZZLE_PARITY_MATRIX.md)
open. In particular, no report establishes a complete campaign or a complete Treasure Hunt run.

| Entry in the report | Scenarios passed | Steps | Checks | What the entry establishes |
|---|---:|---:|---:|---|
| `chapter_input` | 13 | 244 | 894 | A player can reach the recorded objective from the chapter start. |
| `local_input` | 10 | 55 | 256 | Input from the named unit entry reaches the objective. Earlier travel is outside the test. |
| `fixture` | 94 | 499 | 2,045 | A component or room responds under the stated setup. This can include placement, inventory or a staged checkpoint. |
| Total | 117 | 798 | 3,195 | All planned steps ran. |

The general suite passed **152 of 152** scenarios in 16 minutes 6 seconds. Its 970 steps
contained 3,781 checks. There were no script failures or skipped cases. The group peaked at
3,592 MiB with at least 19,486 MiB available on the host. It includes the puzzle cases.
The 117 shared reports matched on starting conditions, steps, measurements, tick counts
and simulation digests. An earlier pair of runs differed in [Arctic Sea message order](KNOWN_ISSUES.md#arctic-sea-message-order).

| General suite | Passed | Steps | Checks |
|---|---:|---:|---:|
| `chapter_input` | 14 | 252 | 923 |
| `local_input` | 11 | 56 | 262 |
| `fixture` | 127 | 662 | 2,596 |

Both suites ran serially in the Linux AppImage with the OpenGL renderer and a 60 Hz presentation
schedule. The pre-tag candidate SHA-256 was `eead252f46f933dab1e3189c78bd755d361a38b8075a6a6e7ff941e22f47fc6d`.
The signed release is rebuilt from the tagged source and has its own manifest and checksum.

### Input routes

These are 60 Hz simulation ticks. The OpenGL suite suppressed drawing for these cases.
The digest can help detect divergence when comparing identical builds and inputs. It is
not a Windows reference or a replacement for the intermediate checks.

| Scenario | Steps | Checks | Ticks | Digest | Last verified boundary |
|---|---:|---:|---:|---|---|
| `ch01_prologue_to_avalon` | 47 | 153 | 8,666 | `619ecc1e4da6d5a8` | End callback in the burning manor |
| `ch02_avalon_eyes_and_treasures` | 45 | 220 | 28,627 | `48199c3a25c82b81` | Both handles, four turns, through the door, treasure 9 and the second pool |
| `ch07_thailand_route` | 96 | 302 | 32,983 | `fb208ec9f13c4e63` | Boat to the Bhogavati approach |
| `ch11_crypt_to_chapel` | 19 | 127 | 7,919 | `9a613e0849d706da` | Local crypt entry, reload and the return from the bar |
| `ch18_container_climb` | 15 | 47 | 3,822 | `33eb7ba97406526a` | Five opponents on the deck and the top of the third container |

### Timing and rendering on the yacht route

The OpenGL runs at 30, 60, 120, 144, 165 and
240 Hz and the variable schedule used `--draw-last`. The variable run made 15,271 frame
iterations and reported 1,908 drops with the injected hitches. Every run reached the same
simulation tick, digest and 220 checks. Those rates exercise the frame scheduler.

Two Vulkan runs on the RX 7900 XTX at 480 × 270 and 30 Hz drew 14,313 frames each with
zero reported drops. One had full ray tracing active and one had it disabled. Uncapped
OpenGL with VSync disabled drew 70,047 frames and reported six drops. All three per-tick
logs for objects 231–233, 970 and 971 matched the 144 Hz OpenGL log byte for byte. SHA-256
was `1eaabae0090c492908d42e54c57d43e8d8475374eda31ad8091cd20d65f9adf7`.
All ten runs agreed on 27 emitter samples and the ordered list of 26,547 sound events,
including 53 disk cues. Audio output was disabled. Peak memory during the uncapped run
was 1,962 MiB. See the [PC comparison](REVERSE_ENGINEERING.md)
for the displayed symbols and poses.

### Continuous input from the manor

The [joined recording](../../tools/puzzle-campaign.py) passed **123/123 steps and 538 checks** on
the fifth candidate. It started chapter 0 once. Handler 4106 transferred control to the yacht at
checkpoint 1000. After both handles, all four turns and the first nine treasures, the player reached
checkpoint 672. The [continuation](../../tests/routes/avalon_exit.json) checked the potion pickup,
treasure 10, the return jump, pole swing and three drops. At checkpoint 673 the player tried the
unpowered switch, grappled the head, carried the blocks and ran against the closed door with
both bars retracted. After the switch and reveal, the player walked to checkpoint 633 in
`l1_krakenstairs_a` with all ten treasures. See [the gate states](REVERSE_ENGINEERING.md#serpent-gate).
There were no script faults or fixtures. The 47,301 gameplay ticks ended at digest `edb250abb88bbf44`.

The run played `001_pro_corridor`, `010_pro_surprise`, `030_med_yacht` and `040_med_ruin` to their ends.
The relocation counter recorded the chapter change at world tick 9,792, the cinematic tail
in the sea at 14,819 and the move onto the stern at 14,832. Cinematic object 997 uses marker 13
on yacht 998 after the fade delay (see `StreamReal.ChapterStartIntros` and
[the chapter scripts](../GAMEPLAY.md)). The only subsequent relocations were in the ruin
scene at ticks 54,964 and 54,971. Checkpoint 696 followed at 54,977. The next 214 player ticks
reached the stairs without another relocation. The scene ran its own script ticks. In this
candidate the outer tick report retained calls 702:64, 696:57, 696:62 and 696:61 plus the end,
checkpoint and autosave events. It missed the initial activation event during playback.
The report's drawn-frame counter covers ordinary gameplay, which used `--draw-last`.
The test skipped pre-rendered movies and audio output. It does not establish cinematic parity.
The joined run is separate from the two suites, which start a fresh process for every scenario.

```sh
dir=$(mktemp -d)
python3 tools/puzzle-campaign.py > "$dir/manor-to-stairs.json"
ou-game --game-dir "$OU_GAME_DIR" --renderer opengl --rt off --preset enhanced \
  --sync-loads --no-audio --no-movies --no-overlay \
  --no-vsync --width 480 --height 270 --render-hz 60 --draw-last \
  --self-test "$dir/manor-to-stairs.json" --self-test-report "$dir/report.json" \
  --puzzle-log "$dir/ticks.jsonl" --report-objects 4106,998,231,232,233,970,971,743,748,749,750,751,752,753,696,702
```

### Focused checks

Two serial sanitizer passes completed [with Vulkan validation](../BUILDING.md#sanitizer--validation-runs).
The protected set passed 41/41 in 1,660 seconds. The overlapping renderer and rate selection passed
13/13 in 166 seconds. In the ballcourt lever recording both 30 and 240 Hz ended on tick 360 with
digest `0af1e7b8cc70079f` and 1,635 particles. Peak memory for the test group was 5,469 MiB.

The separate swim alignment test exposed an attachment error. The corrected build passed
`ProgressionReal.EyeKeySwimAlignmentAndAnimationEvents` under ASan and UBSan with the grip
distances checked after reloading and during swimming. It checks the pickup, transfer, disk turn
and blend events. The [comparison against Windows](REVERSE_ENGINEERING.md#comparing-the-eight-action-windows)
also measures absolute positions. Matching event times can still hide a positional difference.

Targeted development runs passed 13 script cases, the five selected gate cases and two traversal cases
covering the chapel bars and Bhogavati handholds. The Andaman crate case passed again after the
collision checks were tightened. The AI run passed 48 tests and skipped the optional `AiReal.Survey`.
These are component and room tests. None counts as a chapter playthrough.

### What the earlier failures exposed

- A camera query in Xibalba lacked its PC binding. A destroyed Andaman crate left an unresolved
  call and cover active. Check both the script fault list and the collision and cover assertions.
- The ship and shaft cases now observe the actual first-entry events, sounds and positions.
  The shaft route checks all six drops. A synthetic activation would not test those conditions.
- The later pool urn changes its animation graph when struck. Checking only the generic break flag
  missed that change. The route also checks the actual increase in treasure count.
- The spout at 703 started a tick later with deferred drawing. Moving the water update to
  the simulation tick fixed that difference. Check the order of sound events and the emitter
  samples in addition to the digest.

### Reproduce the tests

Use your own GOG installation as `OU_GAME_DIR` and fresh report paths. The AppImage accepts
the same arguments after `game`. Run one command at a time.

```sh
ou-game --game-dir "$OU_GAME_DIR" --renderer opengl --self-test-puzzles puzzles.json
ou-game --game-dir "$OU_GAME_DIR" --renderer opengl --self-test gameplay.json
```

For the full result, require `executed == planned`, `failed == 0`, `not_run == 0`
and `passed == true`. Inspect every result's evidence, step expectations, fault list and
failure reason. Check `timing.drawn`, dropped frames and `rt_active` for render claims.
See [SELFTEST](../SELFTEST.md#bundled-suites-and-puzzle-inspection) for single cases, the
inspector and timing modes. See [checkpoint](CHECKPOINT_VALIDATION.md) and
[physics](PHYSICS_VALIDATION.md) for the additional fixture checks.
