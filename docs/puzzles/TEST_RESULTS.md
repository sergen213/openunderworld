# Puzzle test results

## 0.77.0 release testing · 2026-12-14 UTC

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
