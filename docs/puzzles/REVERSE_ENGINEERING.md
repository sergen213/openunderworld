# PC puzzle observations

These addresses refer to the GOG x86 `tru.exe` with SHA-256
`1fdbd34560ffe6b5fa959666e023e405d6f3166ce3b63b0ae16a6aa4121d1011`.
[Stella's PC guide](https://tombraiders.net/stella/underworld.html) and
[chapter index](https://tombraiders.net/stella/walks/TR8walk/) define the player routes.
The timings and state numbers below come from this executable and the supplied PC data.

## How to check an observation

1. Match the executable hash. Use [Zword](https://github.com/sai2fast/zword) to locate the direct caller,
   instruction and operand. Follow indirect calls through the binding table. Absence from a partial cross-reference
   index does not establish that code is unused.
2. Inspect the target and callers in Ghidra. The [name files](../re/NAMES.md) distinguish functions, structure offsets,
   parameters and local storage. Verify proposed names against the data read or written. Retain the image address
   when assigning a name.
3. Decode the PC unit's actual introductions, markup, script references, clip requests and events. Identify objects by
   unit and UID. A shared mesh name cannot identify an individual mechanism.
4. In an isolated Wine session, record the input edge, chart state, request, pose, mechanism and reward before
   and after the interaction. PC trace ticks here are 60 samples per second. Animation key numbers and the
   30 Hz animation clock use different units. Relative durations survive differences in run-up time.
5. Play the corresponding native scenario and compare each intermediate measurement. A trace started near an
   object establishes local behavior only. See [test evidence](TEST_RESULTS.md) for route boundaries.

## The Path to Avalon

[PC route](https://tombraiders.net/stella/walks/TR8walk/01avalon.html) · [chapter rows](../matrix/02_path_to_avalon.md)

### Pickup, transport and release

On the Windows build, the held pose uses a second section. Sampling only the base swim clip misses the
pose. The inspected section has a stride of 800 bytes, covers bones 14–106, and selects requests 2673 or
2674. At pickup the sampled weights went from 0 to 0.5 to 1. Insertion samples include 1, 0.875 and 0.
The carried item changes owners separately from the chart's return to free swimming.

| PC input near target | Trace at the player | What to check in the port |
|---|---|---|
| Pick up the pedestal handle 970 | S1398 at 147, S1297 at 194, S155 at 272, S154 at 273 | Approach, contact, upper body layer and release to swimming |
| Pick up the other handle 971 | S1398 at 16, S1297 at 63, S155 at 141, S154 at 142 | Same 47-tick approach and 78-tick pickup |
| Fit 970 | S1303 at 98, S155 at 249, S154 at 250 | Keep the handle until the graph transfer and release the layer |
| Fit 971 | S1303 at 12, S155 at 163, S154 at 164 | Marker 11 and the socket's group 8 |
| Right turn | S1409 at 26, aligned by 66, S101 at 171, S154 at 172 | Check the turn, push-off and return of control. The measured X retreat was about 201 units |
| Left turn | S1409 at 16, S101 at 161 | The 145-tick interval repeats for a different handle |

Refer to `src/game/Player.cpp`, `src/game/Melee.cpp`, `src/game/Objects.cpp`,
`ProgressionReal.EyeKeySwimAlignmentAndAnimationEvents` and `ProgressionReal.EyeDoorSolvedByItsHandles`.
The input scenario [ch02_avalon_eyes_and_treasures](../../tests/selftests/ch02_avalon_eyes_and_treasures.json)
checks the carried UID while crossing the ruins and the inverse relationship after insertion.

For 971 the key moved 29.7 units between PC samples 100 and 101, **38 ticks** after S1297
began. The native pickup changed the held UID after the same interval. At sample 141 (S155)
the PC upper-body weight was still zero. At 142 and 143 it was 0.5 and 1. The original native
trace started the blend one tick early. `World::tickFlinch` now waits for the first swimming
tick after pickup. The insertion fade runs in the opposite direction, from 0.875 on entry
to 0.125 six ticks later and zero on the next tick. The test also checks the pickup after
restoring an approach. Finger contact, exact joint rotations and camera comparisons remain open.

For the Key A model shared by 970 and 971, the PC captures `carryBones4` and
`carryBones6` contain 239 and 281 samples. Distances from the key origin to segment 55
span 46.903–47.107 game units. Distances to segment 71 span 37.073–37.260.
The other hand (80) moves through 93.534–157.481 units. Constraining both wrists to
the key would remove that motion.

The first native grip test measured 23.67 units to segment 55 and 0.86 to segment 71.
The key origin was following the parent marker. The pickup actually has two frames.

1. `Portable_MessageHandler` at `0x6B5890` handles 0x17B. It reads the carrier's
   marker from portable data +0xE. This is marker 5 on segment 71 for the valve.
2. `Portable_PickUp` reads the signed child marker at `0x6A6ABD` (+0xC).
   Zword confirms the non-encumbering branch at `0x6A6C25` passes marker 1 and a
   marker flag to `INSTANCE_AttachToParent` at `0x6A6C45`. A negative index
   selects segment zero instead. The Arctic gear uses that path and carrier marker 80.
3. `0x5B4E11`–`0x5B4E21` write the two indices and two flags to the link at instance
   +0x1D0. Ghidra shows `INSTANCE_BuildMatrices` at `0x5B8100` consuming child
   +0x224 and parent +0x222 with modes +0x221 and +0x220. It inverts the child's frame.
4. `World::poseHeld` now computes `parentMarkerWorld * inverse(gripInItem)` after
   sampling the upper-body layer. This aligns the grip with the hand independently of
   the loose key's original heading. The pickup and socket transfer remain separate events.

To sample the same quantities from the normal yacht start, run a single scenario
with fresh report paths. Keep `contact_bones` and `objects` from the same tick.

```sh
ou-game --game-dir "$OU_GAME_DIR" --renderer opengl --no-vsync --sync-loads \
  --self-test tests/selftests/ch02_avalon_eyes_and_treasures.json --self-test-report route.json \
  --puzzle-log eyes.jsonl --report-objects 231,232,233,970,971
```

Select the records with `held` equal to 970 or 971 and `upper_weight` equal to 1.
Measure the Euclidean distance from `objects[held].position` to each segment in
`contact_bones`. The times above are relative to clip entry. Do not compare
absolute approach coordinates across different streaming origins.

The packaged 144 Hz input replay produced the following samples at full carry weight.

| Item | Ticks held at full weight | Distance to 55 | Distance to 71 | Distance to 80 |
|---|---:|---:|---:|---:|
| 971 | 2,616 | 46.992–47.003 | 37.165–37.175 | 93.613–152.919 |
| 970 | 359 | 46.994–47.002 | 37.168–37.174 | 93.616–151.478 |

Each pickup took 78 ticks and attached at +38. Each insertion took 151 ticks and transferred
ownership at +89. All four turns took 145 ticks. The two three-sample blends and both eight-sample
fades matched the PC weight sequence. The test checks both near-hand distances over every tick
of the loaded swims and the receiving socket at each insertion.

For an independent Wine run, record `carried:pd:858,held:D858:58` in the chart tool's `VARS`.
Player data +0x858 points to the carried instance. Instance +0x58 is its UID, printed in hex.
Player data +0x500 leads to the inventory. A zero read through that path cannot establish
when Lara let go.

### Comparing the eight action windows

The initial 0.77.0 capture used a streamed seafloor origin of (0.3, 0.5, −39497.9).
For the [Wine comparison](../SELFTEST.md#compare-animation-timing-with-a-windows-recording),
give the recordings in their native order. Pair the two pickups with S1297 and
`hosted:2672`, both insertions with S1303 and `hosted:2675`, and each turn with S1409
and `use:2671`. Compare positions after subtracting the room origin.

| Native action | Duration in both runs (ticks) | Exit position error (game units) |
|---|---:|---:|
| Pickup 971, then 970 on the second approach | 78 each | 184.36 and 111.79 |
| Insert 971 on the left, 970 on the right | 151 each | 45.51 and 45.50 |
| Turn top, left, right, right | 145 each | 0.05, 0.05, 0.05, 0.44 |

The pickups began from different directions. Test matched starting poses separately.
For the right-hand insertion the PC starts at tick 98. The PC root reaches X 10753.06
at tick 132, moves back as Y and Z settle and reaches X 10734.81 by tick 150. Both
native insertions end 45.5 units farther forward. Their Y and Z differences are below
0.03 units. The cause of that correction is still under investigation.

### Why every disk could show the same symbol

The model includes coincident surfaces with different symbols. Two inspected assets (5884 and 5909)
have 1,938 triangles in the corresponding overlays. Which member of each group pair is hidden determines
the clue. Rendering both surfaces let depth order determine which texture won. The Vulkan capture showed
dashes everywhere and the OpenGL capture showed eyes everywhere.

The PC script native at `0x798F10` calls through `0x776890` to `INSTANCE_HideUnhideDrawGroup`
(`0x5B3DD0`). `RenderModel_HideDrawGroupsByMask` (`0x5B4150`) and
`cdc::CommonRenderModelInstance::SetDrawGroupHidden` (`0x4F50F0`) apply the result. Bit n−1 hides
group n. Groups 2/3, 4/5 and 6/7 select symbols. Group 8 controls the socket. Keep the mask on each instance
in `src/script/Script.cpp`, propagate it through `src/game/World.cpp` and the scene cache in
`src/app/game/main.cpp`. Never edit the shared texture to encode a solution.

Masks are hexadecimal in UID order **231 / 232 / 233**. These observations include two legal orders.
A mask alone does not prove door motion. A turn can move a disk without changing the hidden bits.

| Run | Boundary | Hidden groups |
|---|---|---|
| PC, first handle on right | Turn right twice and top once before fitting 971 | 2c / 5c / b6 |
| PC | Fit 971 on left | 2c / 5c / 36 |
| PC | Turn left | 2c / 5c / 72 |
| PC | Turn top and left | 2c / 5c / 5a |
| PC | Turn left once more and pass through | 2a / 5c / 56 |
| Native, opposite pickup order | Before inserting either handle | 34 / ce / b6 |
| Native | 971 on left, 970 on right | 34 / ce / 36 → 34 / 4e / 36 |
| Native | Turn top and left | 34 / 4e / 36 → 2c / 4e / 74 |
| Native | Turn right twice, then swim through | 2c / 6c / 74 → 2a / 5c / 74 |

### Item awards and pool traversal

`Player_HandleAnimEvent` (`0x716F30`) posts command 0x4E as message 0x17B and 0x52 as 0x1A9.
Follow `AnimGraphObject_MessageHandler` (`0x6C2530`), `AnimGraph_HandleMessage` (`0x6B4440`),
and `AnimGraph_PickAnyTransition` (`0x6B3BD0`). A flag at transition +0x30 invokes
`Rewards_Collect` (`0x5DB6A0`). See `src/formats/AnimGraph.hpp` and `src/game/Stream.cpp`.
The health pickup 680 on the shelf entered S1392 at 184 and S1411 at 227. It hid at 259, 32 ticks after
entry, and the player reached S40 at 313. Hosted request 2409 has a lead of −2 keys. The underwater
treasure uses request 2412 with a lead of −3 keys and an observed 34-tick interval. The urn at 679 reports
its graph state, so a generic breakable-object flag cannot prove that it awarded the treasure.

The low exit by ledge 186 plays request 891 (S242). For the later bar 684 the PC chart passed through
S256, S305, S619 and S445. The observed turn went from +90° to −90°. After the fling, the measured hanging
root was near (2503, 4586, 2035) in local coordinates. The native fixture reached ledge 199 with about
19 units less Y clearance. This fixture used a staged shelf approach. The [input recording](../../tests/routes/avalon_exit.json)
also reaches the bar from the water with treasure 10. It checks the hang, fling and three drops.
The clearance and hand poses still need a matched PC comparison.

### Serpent gate

The following numbers are native observations of the GOG data. In `l1_kraken_entrance` inspect
743, 748–753, 696 and 702. Joint 3 on 743 tracks the bar on the head side. Joint 0 tracks
the bar on the block side. Both start near 0 and travel to 663.72. These bars can move
while the door itself is still solid.

| Input | State to check |
|---|---|
| Try switch 748 before loading the pads | The use event runs. Both plate joints and bars stay at 0. |
| Attach to 751 and tug | Attachment alone leaves 752 up. Calls 751:55 and 752:54 precede the sustained depression. |
| Step off 753 with just 749 left on it | 753:55 releases the pad. Bar 0 returns, bar 3 stays out. Section 2 returns to 3. |
| Leave 749 and 750 on 753 | Both plates stay below −45. Section 2 is 4. Running toward the closed door stops near world Y −32547 in the yacht frame. |
| Operate 748 | Calls 702:62 and 743:59 precede the reveal. Section 2 goes through 8 and settles at 5. Scene 696 ends and the player can reach checkpoint 633. |

Five 220 ms Interact presses spaced 350 ms apart release the head in the native test.
Four 100 ms presses failed. `World::tick` accumulates held time for a scripted pull before
`Runtime::grapplePulled` calls the handler. The one-second threshold is inferred. Measure
short taps and a held press separately on the PC before using this as timing evidence.

## Shared runtime records

### Effects at the water surface

`Fx_UpdateEmitters` at `0x540B80` uses the [definition's water flags](../formats/EFFECTS.md)
and the camera state at `0x5EA390`. The native camera flag and enter/leave particle lists used
to update only while drawing. A draw-skipped replay retained a dry camera after the dive. This
changed the shared particle sequence, including the timing of distant bird calls. The disk
events and all gameplay checks agreed, so the simulation digest alone missed the difference.

`EffectsView::waterTick` now evaluates the camera and moves the particle owner during the
fixed tick. It uses the same stacked water volumes and wave surfaces as the interpolated draw.
The probe `engine.fx_underwater` checks this flag independently of `water.under`, which
describes Lara. Check both the yacht deck and the dive. The draw still owns the underwater
filter, light shafts and fog.

### First tick of a streamed effect

In the native yacht replay, the entrance spout (`fx_water_spout_med_krak_entrance_ist`,
owner 703) started on tick 23,255 at 144 Hz and 23,256 at 30 Hz. Both runs passed the
mechanism checks. [The trace comparator](../SELFTEST.md) caught the difference on
tick 23,255, with 27 sound entries in one trace and 12 in the other.

`EffectsView::sync` now checks for changes to streamed units, script visibility, new
objects and enemies on the simulation tick. It registers new emitters after the sound
update even on a tick between draws. The same source versions at draw time keep the
existing emitters. Both OpenGL replays then started the spout on tick 23,255.
These are relative native observations. The PC onset still needs a matching recording.

### Function references

| PC code | Observation | Native use |
|---|---|---|
| `0x710A20` Player_FindWaterVolume | Ranks overlapping class 33 candidates by signed priority, then surface, then flow strength | `Player.cpp` water selection |
| `0x6AC720` WaterVolume_TypeHookInit, `0x6ACB60` WaterVolume_GetFlow | Hook starts at intro +4. Intro +0x4C supplies priority at +0xC0, +0x38 and +0x3A supply source and sink. Radius is +0x6C in the live water record | `World.cpp` water markup and flow |
| `0x72EA53` within PlayerSC_EnterGrappleSwing | Loads the tuning block from instance +0x50. Mass and damping at +0x8D8 and +0x8DC go to Rope_CreateBodyAtTarget at `0x72EAD5` | `Grapple.cpp` rope parameters |
| `0x710A20` final stores | The same offsets relative to the live player record hold a markup pointer and an instance pointer. +0x8E0 holds surface Z | Keep tuning and runtime structures separate |
| `0x778060` LaraBase_ResetFallOrigin | Copies player Z to +0x6DC and clears +0x6E0 | `Player::resetFallOrigin` |
| `0x777D10`, `0x777D50`, `0x777D70` | Set, add and clear one-based bits at +0xEFC. `0x6F0890` tests the mask and time since the previous variation | `Script.cpp` variation control |
| `0x4A46C0` NtAnimatedSequence::IsWaiting | The active sequence waits on channel zero. `0x5B1FE0` tests bit 9 of the channel flags at +0x4C | `Script.cpp` animation wait |

The [early routes](EARLY_CAMPAIGN.md), [checkpoint tests](CHECKPOINT_VALIDATION.md) and
[later routes](LATE_CAMPAIGN.md) record the level-specific controllers, contact windows, function references
and remaining comparison gaps. No executable, asset dump, save or extracted clip is part of the release.

## Xibalba and the Andaman Sea

### A script call with no side effect

The camera table at `0x7ABE60` routes a group of one-argument calls through `0x796C20` or
`0x796BB0` to `0x79D8E0`. The callee returns with `ret 4`. Camera function 1 previously stopped
the temple block sequence as an unknown native. `src/script/Script.cpp` now accepts only the
observed slots with their argument count. The test still requires the block and floor changes.
An effectful camera method or a different prototype needs its own evidence.

### Cover removed by a breakable crate

The initial chapter-start run on the Andaman deck kept hitting 7861 in front of 7661.
The graph had taken the hit, but execution stopped in virtual method 55. Tracking the caller
through the Windows native table identified two calls to `instance` 63 before the delay in method 19.

| PC address | Observation |
|---|---|
| `0x798F50`, `0x7769A0` | Check the argument address, resolve the receiver's unit with `0x5C1B50`, read the second waypoint word. An address of zero differs from an address holding node zero. |
| `0x66A640`, `0x66A240` | Store a five-word override. Match a kind-1 entry by unit and node, then set three floats at +0x78, +0x7C and +0x80 in its 0x90-byte record. The script supplies zero for all three. |
| `0x669D00`, `0x623610` | The planner builds cover flags and checks the cover cone. These fields are the angle, depth and height. The position stays unchanged. |
| `0x655390`, `0x66A670` | Save up to 1,000 pairs at game state +0x3EFB8 with count at +0x3EFB4. Load replays the pairs with zeroes for all three floats. |

The Linux port uses the streamed unit name and flattened node index in `Enemies::disableCover`.
The hit disables nodes 179 and 180. The crate is still solid at tick 5 and hidden by tick 8.
The tests check both the blocking ray and the other nodes. They do not require all enemies in
the loaded unit to disappear. In the [PC route](https://tombraiders.net/stella/walks/TR8walk/17andaman.html)
further arrivals can follow the first group. The [chapter replay](../../tests/selftests/ch18_container_climb.json)
checks the first five, verifies the distant reinforcements and returns to the aisle before the climb.
It reaches the double stack at Z 5140 and stands on the triple stack at Z 5776.
The exact reinforcement timing and enemy choices need a paired runtime trace.
