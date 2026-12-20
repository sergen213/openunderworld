# PC puzzle observations

These addresses refer to the GOG x86 `tru.exe` with SHA-256
`1fdbd34560ffe6b5fa959666e023e405d6f3166ce3b63b0ae16a6aa4121d1011`.
[Stella's PC guide](https://tombraiders.net/stella/underworld.html) and
[chapter index](https://tombraiders.net/stella/walks/TR8walk/) define the player routes.
The timings and state numbers below come from this executable and the supplied PC data.

## Jan Mayen · first ride and sliding door

[O] In the PC intro 7530, after 0.6 seconds the snowfield bike 7528 is
hidden. `0x79A4B0` → `0x777DD0` posts `0x85` to the bike and player.
The PC ride continues on 7229 in the tunnel. The obstruction before
this handoff is static snowfield terrain, not the sliding door.

[O] Door 7400 has two linked sliders. Each leaf has its own solid
section. Replacing both moving collision proxies with the first
section leaves a path through the closed door. Native checks cover
both leaves and the open path. [U] Impact speed and rebound against
each leaf have not been measured in a matching Windows run.

## Narrow shelves and free corners

[O] The PC shelf transition S439 → S1251 names graph node 175,
not animation pattern 175 (a forward beam flip). The braced pull-up
moves the hands 0.16 units on the first native tick, down from 56.71.
The upward twist uses the first four keys and turns in flight: the
remaining catch rotation fell from 89.84° to 0.34° on the Mexico climb.

[O] On the chapel scaffold the Windows trace leaves phase 2 (1031)
for an unbraced right shimmy (985, frame −4). The repeating stroke
(984) moves 161.07 units in 48 ticks. Native scaffold 1009 now covers
that handoff and the following strokes.

[O] At the convex turn in `b20_sprint_jump` (tick 404), the root is
161.62 units from the joint and 493.83 below it. The idle hand pose
placed the root about 212 units out. On chapel ledge 1076 that put the
outgoing grip over a narrow post: the brace ray hit terrain face 8812
at depth 19.706. Using the measured pivot clears the post and selects
985 at frame −4. [U] The exact PC hand path between samples is unknown.

## Thailand · catch after stepping off the map ledge

S722 transitions 1408/1409 check falling even with the stick centred. S380
466/467 looks for a wall under the pivot. In the supplied PC executable,
`0x739F60` → `0x7396E0` tests toward the point below the pivot, then in four
horizontal directions; `0x72CCD0` limits wall depth to about 316.05 units.
On the ledge opposite ring 2667 the neutral catch previously stayed in
`grapplepull` without a floor. The release and wall-run checks use an earned
ledge save. The chart and disassembly establish the tests, not a measured
frame-by-frame match with Windows.

## Thailand · dropping down the map-room panel

The two releases on [the panel](../../tests/selftests/ch09_maproom_panel_catches.json)
are not identical free falls. T553 leaves the braced grip. In S1037, q44
samples pattern 1461 at joint 107 (`0x751D10`). Terminal velocity sets the
blend (`0x744710`); `0x751FC0` repeats the solve four times (+C22). The
minimum flight is eight 30 Hz frames. It gives the short release a brief
upward velocity. `0x764D80` checks the remaining time (+77C) against half a tick.

From the release tick, the PC reached S533 after 24 ticks on each 632.10-unit
drop and 21 ticks on each 237.04-unit drop. The five catches were 24, 21,
24, 21, 24, each followed by 31 ticks to idle. The previous free-fall path
took 30 and 18. The straight-drop calculation in `Player.cpp` assumes a
starting downward blend; its predicted offsets match the PC samples within
0.003 units. The controller still sweeps for collisions. A lost or moving
target or a blocked descent must not produce a remote catch.

On grips 674–678, compare the first S445 tick separately from the settled
pose at sample 119 (release at 18). The PC's settled root is 161.19 units
out from the target, not the idle hands' 141.78. `0x74EEBA` and `0x74EEDA`
read the base hang height and depth at +252 and +250 before root motion.
Using the same settled offset for the catch and the next release reduced
the native inward error from 19.77 to 0.36 units on all five grips. The
settled vertical error is under 0.48 units.

S533 starts blending pattern 952 on the **catch** tick, not one tick later.
The last flight sample uses the previous velocity; the catch uses impact
velocity (`0x7508E3` → `0x744710`). Blending the middle and downward roots
on a 16-frame clock with a four-frame crossfade brings the first short
catch within 0.42 units vertically. Across 155 S533 samples, the maximum
vertical difference fell from 121.03 to 0.63. Measure the deepest point
separately from the final height: the PC drops 665.28 and 258.42 units
before settling 632.10 and 237.04 below the starting grip.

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

## No Illusions · bedroom door C01-07

The ring on `ma_uo_bedroom_door` (4526) is model 0, attached by hinge 0
to the panel carried by world slider 1. The rail has a 31.605-unit watch.
Follow the child and its carrier when reading motion. The root stays put.

| GOG x86 | Observation | Native code |
|---|---|---|
| `0x6C85C0`, `0x6C8434`, `0x6CBF20` | Aim at the sight feature. The projectile sends the impact in message 0x103. | `World::postGrappleContact` sweeps the hook sphere of radius 10 against the selected model. |
| `0x6A35E0`, `0x699450` | The 5 kg anchor sits 4.74075 units farther along the outward normal. | `World::syncGrappleLoads` adds the anchor at the hit point in the bind frame. |
| `0x73CB40`, `0x6A3F20` | The force uses the old stroke counter. It points to the first bend or to segment 1 of the player. | `World::applyGrappleStroke` applies a point impulse through the hinge. |
| `0x4EC9C0`, `0x4DD710`, `0x4F0800` | A sleeping anchor rejects force until the island wakes. The countdown at body +0x160 starts at 30, in 30 Hz units. | `physics::Scene::step` checks the tip speed and angular speed before sleeping both Jolt bodies. |
| `0x4EF830`, `0x4DD920` | Advance position with solved velocity. Multiply the orientation by the incremental quaternion and normalize. | The loaded rail uses the solved slide velocity and hinge angle increment `2 atan(ω dt / 2)`. |

### Repeating the pull measurements

Record the panel and ring at body offsets +0x80 (position), +0x90
(quaternion), +0xA0 and +0xB0 (velocities), +0x15C (sleep bit 0)
and +0x160 (countdown). Match the sections by model on each load.
Log post-step samples at 60 Hz. Throw on ticks [8, 15) and hold Interact
for 125 ticks starting at the listed tick. No movement input during the pull.
In the Windows pile runs the approach used the house switch, roll under
the beam and jump onto the debris. The Linux comparison starts at the
measured positions in `l3_main_bedroom`. All coordinates below are local.

| Position and yaw | First Interact | Panel travel after 12 ticks | Ring angle (rad) | Watch crossing after press | Detach after press |
|---|---:|---:|---:|---:|---:|
| (−8621.92, −10956.28, 1591.49), 7.799° | 120 | 11.918 | 1.350 | 19 | 24 |
| (−10395.49, −11668.50, 2396.42), 13.677° | 120 | 15.807 | 2.099 | 18 | 23 |
| Same pile, wait 648 more ticks | 768 | 11.973 | 2.191 | 20 | 25 |

The long wait produces an extra wake step. At tick 769 the angle is still
−0.035. At 770 it reaches 0.0343. By contrast, on the short wait the first
movement is on 121. Capturing only the end of the drop hides this difference.
See [physics checks](PHYSICS_VALIDATION.md#bedroom-rail-and-ring) and
[restore checks](CHECKPOINT_VALIDATION.md#bedroom-door).

## The Path to Avalon

### Why the right eye blocked the passage

The second clockwise turn is relative to the **first stop**, not the rest mesh.
In `tru.exe` the transition path `0x6A5C50 → 0x69A900 → 0x5B1EA0` restarts the
clip at zero. In the PC unit, scripts 3930 and 3936 store the eye position in
sticky integer 6732 at +4. Their slot 20 callbacks advance it modulo three.
`src/script/Script.cpp` composes those stops with the playing clip on the root
joint. A turn held on its last frame already contributes one stop. Counting it
twice would introduce another 120° jump. The central opening clip also unwinds
one turn. The same pose drives drawing and contacts.

In order 231 (top), 232 (right), 233 (left), the four-turn solution settles at
0°, 180°, 180°. The PC **Avalon 2** checkpoint 780 records 0.74°, 179.74°,
179.86°. That is a comparison of the solved pose, not identical checkpoint
locations or a measurement of the entire PC cutscene. The seven-turn solution
ends at 120°, 180°, 60°. Its `2a 5c 56` hidden-group bytes also match a live PC
reading after the third left turn. The four-turn masks `2a 5c 74` alone could
not distinguish the old obstruction from the [clear opening](TEST_RESULTS.md#solved-eye-opening).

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

The pickups began from different directions. Compare those separately. The two insertion
errors above belong to 0.77.0. On the PC, S1303 starts at tick 98 in the right-hand recording.
The root reaches X 10753.06 at tick 132 and recedes to 10734.81 as the hips move forward.
The old swimming sphere missed that contact.

At `0x5B64F0`, when the alternate target flag is clear and there is no explicit bone,
the target comes from the segment 1 transform at instance +0x90 → +0x70. The Windows
proxy radius was 79.0139. The cylindrical section shrank from 207.9996 to 189.6334.
At ticks 137 and 147 the contact count was one and segment 1 stayed at X 10833.40.
The wheel face at X 10910.42 minus the radius with two units of clearance gives 10833.406.
`Player::swimUseTick` sweeps the upright capsule with that animated offset and retains
tangential motion. Ordinary swimming continues to use its own collision shape.

The matched-start comparison used two Windows approaches per socket. Each included
151 S1303 ticks and one exit sample. Over 608 samples, the largest absolute component
differences were 0.078 X, 0.444 Y, 0.037 Z and 0.002° yaw, rounded up. The native exit
X was 10734.766 at both sockets. The handoff occurred at +89 on all four runs.
These are isolated pose comparisons. They do not measure camera or finger alignment.

### Releasing and recovering a submerged handle

On the PC, aiming with G or the right mouse button entered S185 and retained 971.
Fire alone and fire while already aiming released it. Repeating the pickup restored
the same instance. At the pickup event the held UID became 971, the link became 1
and the rigid body pointer at +0x274 became zero in the same sample, at ticks 55, 102
and 58 of the three recovery recordings. `World::tickPortablePickup` processes 0x4E
before Jolt builds its list of loose bodies for this reason.

`Portable_MessageHandler` at `0x6B5890` handles 0x156(0). It releases the attachment,
derives owner velocity from the current and previous transforms and applies a linear
impulse of 300 in the yaw direction. The PC body's two primitives contribute 50 and 25
mass units. The [physics checks](PHYSICS_VALIDATION.md#submerged-handle) record
the measured integration order and distinguish the airborne part of the drop from
the contact with the seabed.

### Two handles at one socket

The pickup and the mounted handle use separate meshes. Intros 970 and 971 use
model 5897. Group 8 on each lower disc (232 and 233) contains the mounted handle.
Each has 2,070 indices, material 5886, texture 1348 and a bounding box of
155.9 × 263.2 × 155.5 units. Leaving the pickup visible after the group change
produced a second shaft extending out through the swimmer.

Ghidra shows `Portable_MessageHandler` (`0x6B5890`) sending stimulus `0x20`.
The valve moves from authored state 4 to state 3 (array index 2, flags `0x2001`).
Zword confirms the load of the state flags at `0x6B5F3D`, tests of `0x1000`
and bit 0 at `0x6B5F41` and `0x6B5F48`, and the branch past the attachment path.
In `AnimGraph_EnterState` (`0x6A5660`), bit 0 sets bit 1 at instance offset `0x18`.

At `0x6A5C6A` and `0x6A5C6D`, the PC stores the transition destination (+0x14)
in the graph's +8 slot. The handler checks that slot first, then +4 if it is null.
`portableMeshRetired` checks the insert destination during a clip and the current state
after entry. The hidden object still emits its authored audio events.
The socket script controls group 8. The engine keeps the insertion relationship
for subsequent turns and for saves. A removable pole entering state flags
`0x2008` keeps its own mesh. The symbol groups below change independently.

### Draw groups on individual moving parts

Ghidra traces section state entry through `0x4D7440`, `0x4D5C60` and virtual slot 2.
The TR8 override at `0x6D5EC0` delegates action 8 to `0x4D86A0`. Zword confirms
the pointer load at `0x4D87E6`, instance load from section +0x74 at `0x4D87E9`,
dereference at `0x4D87EC` and full mask write to instance +0x23C at `0x4D87EF`.
The state record can clear the mask. Later states without the action retain it.
Scanning 821 object-list records yielded 204 composite mechanisms and 122 of
these actions on 31 objects. This count is a data survey. Only the checks below
establish behavior for particular actions.

| Mechanism | State change | Expected result |
|---|---|---|
| Jaguar 5477, section 5 | 3 → 4 → 5 | Mask 2 → 0 → 0. Group 2 uses texture 5168 and 1,560 + 372 indices, matching the portable's 1,932. |
| Headdress 6506, section 0 | 1 → 3 → 2 | Mask 1 → 0 → 0. The handle returns with the headdress visible. |
| Shiva 2059 and 2060, section 0 | 0, then 1 → 3 → 1 | Mask 2 while empty. Insertion clears it, including on return to the lowered position. |

`formats::loadUberObject` resolves the pointer. `World::uberAction` applies the mask.
`World::uberHiddenGroups` maps an untagged intro mesh to its first section on model 0.
Other parts use their section tags. Both renderers filter the original submeshes again
when the mask changes. `RealData.LevelBallcourtStreamGroupsAndImfs` counts the visible
indices. `ProgressionReal.UberReceptaclesTakeTheirPortables` checks the two arms and
both calendars, including rejection of the wrong item.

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

### Jump from the pool corner

In the GOG build, resume checkpoint 672 in `l1_kraken_entrance`. In a private
[Wine capture session](../../tools/wine-ref/README.md), source
`sessions/chart_lib.sh` after loading the unit. Measure the local origin before pinning
the four diagnostic starts. Do not include the pins in a progression recording.

```sh
UNIT=l1_kraken_entrance
cmeasure "$UNIT" || exit 1
export SPAWNSYNC=1 GOD=0 ANIM=1
export VARS=pr:q:65c:f,ph:q:660:f,poffy:q:674:f,poffz:q:678:f,pcz:q:648:f,query:pd:a84
HOLD=30 GSETTLE=65 RESET=0
for x in 1421 1445 1468 1492
do
    cground pool_corner "jump$x" "$(tru "$x" 7277 -388 94)" 134 -0.642788,0.766044 "Up the low step" 26:2:89 20:9:21
done
```

The reference offset was (558.18, −2202.97, −882.69). The first settled root
was (1421, 7272.53, −388.44), S40. At sample 9 the PC entered S280. At 14 it
entered S294, request 153. Its parents are S288 and S287. Property 1301 on
S287 specifies an upright capsule with radius 30, cylinder length 268.647
and offset (0, −47.4083, 20). Ghidra and Zword agree on the radius and
cylinder updates in `PlayerProxy_Resize` (0x490E60). The current values at
proxy +0x65C and +0x660 move toward +0x6B0 and +0x6B4. Per 30 Hz frame the
limits are 20 for radius, 40 for cylinder length and 20 for offset distance.

| PC sample | State | Radius | Cylinder | Root Z | Offset Z |
|---:|---:|---:|---:|---:|---:|
| 12 | 280 | 79 | 189.6 | −382 | 0 |
| 14 | 294 | 69 | 209.6 | −381 | 3.9 |
| 16 | 294 | 49 | 249.6 | −333 | 11.7 |
| 18 | 294 | 30 | 268.6 | −299 | 19.4 |
| 22 | 294 | 30 | 268.6 | −248 | 20 |
| 24 | 1033 | 40 | 248.6 | −219 | 10 |

The horizontal velocity stays near (−1224, 1550) through sample 22 while the
wall diverts the actual travel. S1284 follows at 28. The normal controller
uses the chart's shape and resize rate for free running jumps. Its root
trajectory, stick filtering and landing transition still need a closer match.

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

**Historical result (0.78.0).** For the current streamed solution see
[Serpent 751](PHYSICS_VALIDATION.md#streamed-anchors-and-wall-contact).

Five 220 ms Interact presses spaced 350 ms apart release the head in the native test.
Four 100 ms presses failed. `World::tick` accumulates held time for a scripted pull before
`Runtime::grapplePulled` calls the handler. The one-second threshold in 0.78.0
disagrees with the PC measurements below.

#### GOG PC pull recordings

These are isolated reference measurements. Resume checkpoint 673, position the
capture rig in the switch room at unit-local (−954.54, −1866.51, 24) facing
−121.219 degrees and settle on the floor. Record at 60 Hz. Press Grapple on
ticks 8–14. Sample the main chart, upper chart, grapple flags at `0xFAE3C0`
and the two integer counters at `0xFAE3C8` and `0xFAE3CC`. Read world Z from
each instance at +0x28. In these loads, sections 0, 1 and 2 had runtime IDs
1073741956–1073741958. Resolve the children anew on another load. Parent 751
stays fixed, so tracking its position alone misses the entire movement.

| Interact ticks, inclusive | First tick back off the rope | First tick plate 752 was over 45 units down |
|---|---:|---:|
| 120–277 | Still attached at 335 | Never |
| 120–132, 141–153 | 168 | 242 |
| Six ticks each starting 120, 132, 144 and 156 | 167 | 240 |
| Thirteen ticks each starting 120, 141, 162, 183 and 204 | 168 | 241 |

A single hold enters S423 at 120 and returns to S723 at 133. Bit 0x400
remains set until release. The head drops about 15.2 units and rises again.
In the two-stroke trial the second stroke ends 14 ticks before detachment.
The head continues downward with Interact up. Neither a press count nor an
accumulated hold duration predicts that travel.

For the two-stroke comparison use the first Interact sample (S423, tick
120) as +0, not the first increment of the force counter at 121. Project
the position of section 0 minus parent 751 onto the slider axis
(0, 0.342020, −0.939693). Do not subtract the position at the first press:
the settled rail starts at −0.992. The projection reaches 31.753 at +46;
S39 and loss of the hook point follow at +48. Plate 752 first drops more
than 45 units at +122. The PC trace measures plate travel, not its script call.

In the yacht route Grapple starts at 49796 and Interact at 49811, one
tick after contact. At +46 the rail is at 31.540. It passes the limit
at +47, starts the section transition at +48 and calls 751:55 at +49.
Plate 752 reaches −50 and calls 752:54 at +123. Both recordings therefore
show two ticks from crossing to detachment and 74 more to plate depression.
The [room timing control](PHYSICS_VALIDATION.md#streamed-anchors-and-wall-contact)
separates the time allowed for settling from the change of coordinate frame.
The PC trace has no audio channel for comparing the release sounds.

Action 711 at `0x8B171C` points to entry `0x72E920`, exit `0x72E9B0`
and update `0x73CB40`. The update reads player tuning at +0x8A4 through
+0x8B0. Force goes from 379.267 to 126.422 over 12 ticks on a cosine curve.
The slow counter resets when a body exceeds 3.16056 units per 30 Hz frame.
The chart stops a blocked pull on slow tick 13. Joint 0 leaves its watched
range at 31.6056 units. The section drops link 3, then releases the slider
after 0.9 seconds. Script 5395 slot 54 dispatches event 0 to the override
in 5368 slot 55. This order matters for sound and detachment.

## Whose handholds disappear when the west gear moves?

`tru.exe` (Zword): `0x4A5640` resolves a markup reference from its ID and
owner. `0x4A56B0` (SetEnabled) changes bit 31 of the flags at +0x28 on
the direct-box path. It also has a unit-specific path via `0x5B5B00`.
`0x4A5720` (IsEnabled) reports false without a box. This is not a search
for the first object in the calling level file.

The PC files give `l1_krakenstairs_a`, `l1_kraken_room` and
`l1_krakenstairs_b` unit script types 4735, 3477 and 5184 respectively.
All three files contain type 3477. Only the hall owns its boxes 6–9.
A full recording reached the working switch but reported `native markup fn 0`
from the first stair's copy of 3477. There was no surviving scripted intro
in that stair. Starting directly in the hall missed this failure.

The unit script type now identifies the target of a cross-unit reference.
Ordinary objects still use the unit they live in. The association must exist
before intro constructors run: the Thailand lift room uses type 8742 to
disable box 475 during construction. Starting the unit's own thread still
waits for the intros. `StreamReal.PoleRemovalAndMarkupSurviveLiveSave`
checks that order as well as restoration. `ch03_west_walkway` checks the
four live boxes before and after switch 57; a missing box is not a pass.

## What the Kraken explosion volumes detect

With `OU_PROGRESSION_DUMP=l1_kraken_room:540,544,32,84` the
`ProgressionReal.DumpScripts` diagnostic resolves 540 and 544 to types
4698 and 4702. Their common parent 4745 handles slot 19. For argument
zero it resolves the six instance references at offsets 4 through 24
and sends commands to the machinery, including slot 56 on 32.
This is an incoming explosion path, not proof that standing in the volume hurts.

On the supplied PC executable, Zword shows overlap handlers `0x4928C0`
and `0x492980` dispatching special primitive categories 7 and 9 separately.
The damage path `0x4923C0` needs damage, two owners and an enabled attacker.
Its helper `0x48E040` reads the primitive kind at +2. The PC selector
bytes at `0x48E0A0` and addresses at `0x48E08C` map kinds 1, 5, 10 and
13 to 16-bit damage at +0x1C, +0x3E, +0x32 and +0x62 respectively.
Other kinds return zero. This lookup supplies an amount, not a hit test.
The earlier native run lost 200 near (−9065, −11186) and twice that much
after the dive to treasure 16. Both hits came from `squib_explosion_detector`.

Trace the pair before the dispatch. The registration at `0x496360` and
`0x496CB0` leads to `0x48D700` for classes 7/3: primitive bit 0 and
`ObjectBase.oflags & 8` gate the call to `0x4928C0`. For 7/1 and 7/6,
`0x48D590` also requires that object bit before `0x492590`. The detector's
class-6 sphere has radius 927 and damage 200, but its object flags are
`0xD0000010`. It is not a player attacker. `src/game/Hazards.cpp` checks
the model flags, leaving explosion messages and script handling intact.
`GameReal.KrakenExplosionDetectorDoesNotHurtSwimmers` puts the swimmer inside
the sphere, not on a route around it. This is evidence for the pair filter,
not a PC recording of a successful return after the high drop.

## The return over the pool

- Trigger 559 leads back to the upper room. Check checkpoint 76 and the
  dead Kraken separately: entering the right unit alone does not prove
  the old mechanism state survived unloading.
- Jump with the ceiling rope attached. The first takeoff reaches the
  lower lip, then walking off it starts `grapple_rappel_free_swing_forward`.
  The input ends on grounded contact on the other side, **not** after
  a fixed time. Position tests use the local frame of the re-entered room.
- The relic path goes via 106, 125, 126 and the high pole. The ledge slide
  leads to 109 → 146 → 110. Contact on the right part of 110 plays
  `ledgeu_climbupground`, not the braced pull-up.
- For 321 check PC `0x5DB6A0` (collect) and `0x6E7990` (max health).
  Zword confirms the latter calls `0x5D6170`. See [relic rules](../GAMEPLAY.md#collectibles)
  for the reward table. At 700 health this is **not** a full heal:
  it gives 1000 of 1166.67, not 1166.67 of 1166.67.


## Beam clearance in Niflheim and the chapel

The two Forward + Crouch transitions issue request 161. Recording only the animation
misses whether the player stays on the beam. At PC `0x76289F` the test rounds the
lookahead at +0xF4. The chart checks T1687 first (700 units, S938 stays attached),
then T1686 (30 units, S942 clears the attachment with action 407). In
`0x7327F0` lookahead stops at a significant corner. `0x5C9170` uses the horizontal
cross product threshold 0.5. S873 property 561 caps the lookahead at 790.1391.
The obstruction ray runs 316.05563 units above the root (Lara data +0xE90).

The PC chapel recording `b20_sprint_crouch` enters S942 on tick 275, already
half a clip frame in. World Y moves from 4451.82 to 4448.43 and reaches 4431.48
at tick 280. The wall near Y 4118 affects the end of the move. S941, S1032
and S881 follow at 344, 346 and 362. `Player::beam` shares `advanceOnBeam`
with walking for S938. `Game.BeamSomersaultKeepsGripOnlyWithClearance` and
`GameReal.ChapelBeamSomersaultUsesTheForwardTrack` are fixtures. Obtain an
uninterrupted S938 PC recording before claiming timing parity on the long path.

## Study navigation layers

After the tape sequence in `l3_secretchamber`, script actors 4684 and 4685 start
at Z 158. With the study loaded alone the native patrol graph had four jump links.
Streaming in `l3_chamberrockhall` selected its layer 0 instead. Both actors lost
their areas and walked in place above the pit. The selector compared body radius
to the sizes used when building navigation data. The study graph has radius 250
and the hall graph 192. All 17 sampled enemy types had the same radius, 94.82.

In Ghidra follow `EnemyAI_Construct` at 0x634020. Zword confirms the call at
0x63415D with the address of AI +0x1C50. In `EnemyNav_Init` (0x647AE0) that
field starts at zero. At 0x647B69 the code reads the layer number from instance
+0x50 → EnemyData +0x28. The closest-area query at 0x647B7C uses the spawn point.
On success 0x647BA6 stores the layer. This is a separate record from the death
record, whose +0x28 is the regeneration interval. The engine now reads the
layer in `loadEnemyType` and selects it in `Enemies::navFor`. It falls back to
layer 0 if the preferred layer is missing. The original's closest-area checks
for a spawn far from its graph still need separate comparisons.

| Actor from the GOG data | Layer |
|---|---:|
| Small spider / giant tarantula | 1 / 2 |
| Mercenary / poacher | 3 |
| Panther / tiger / panther thrall | 4 |
| Naga | 6 |
| Mayan or Viking thrall / yeti thrall | 11 / 12 |

For the movement decision, `EnemyBehavior_PatrolMove::CanRun` (0x628990)
reads the current point via 0x621BC0 and applies the guard-zone clamp at
0x628A75. The larger of MoveSet +0x1C0 and +0x1C2 goes to
`Enemy_OutsideArrivalTolerance` (0x6498D0). This function measures local
XY separation and calls 0x6497C0, which checks height against EnemyData
+0x3C. The earlier name implied that this was a path query. The path lookup
is separate at 0x662EC0. See [the restore test](CHECKPOINT_VALIDATION.md#croft-manor)
for the observed descent. Pursuit limits on the stairs and pillars remain open.

## Contact and return paths

- **Kraken pool.** Death handling at `0x4A3EC0` calls `0x5B5740`, which
  sets bit `0x20` at `+0x14`. The removal path through `0x5BCC10` and
  `0x5BC4E0` includes the call at `0x5BCAF9` to `0x48EA80`. This differs
  from hiding an object: killed 496 no longer carries a swimmer down with
  the tentacle. For wading compare `0x5D79E6` and `0x5D3860`. Measure
  depth from the water surface, not the bobbing animation root. The
  [pool return](PHYSICS_VALIDATION.md#moving-objects-after-death-or-re-entry)
  tests the two effects separately.
- **Moving between units.** The PC relocation sequence at `0x5D120C` adds
  the offset and calls `0x46D5A0`, `0x46D6C0` and `0x45A240`. Native
  `Objects.cpp` applies the room displacement to cached joint pivots as
  well as object transforms. Compare 326 and 36 after the return, not just
  the visible mesh before the save. For the freighter approach, track
  trigger 1840, cinematic 1780 and the handoff to marker 13 on yacht 1552
  before checkpoint 1554. The arrival placement belongs to the script.
- **Terrain masks.** The player query at `0x4964EB` passes callback
  `0x48D2D0`. Its flag rejections include the `0x0800` bit (`0x48D2EC`),
  which excludes a non-player surface over the Arctic beam. This is not
  a universal collision mask. Ledge clearance at `0x72785E` pushes
  `0x2C19E7`; `0x4616B6`–`0x4616D3` rejects the non-front hit. The
  vehicle-only barrier in the temple approach must stop the bike but not
  a jump onto the steps. The wall queries at `0x74B9E8` and `0x74BAA4`
  also matter at the Thai wall: the player passes 476 and catches 712.
- **Relic swing.** A release near the portal caught 2021 but then moved
  back toward the previous grip, 2019. The native fix distinguishes a
  targeted hang jump from a physical catch. The recording checks that the
  latter stays at X ≤ −13300 throughout, without a position jump. This
  is native regression evidence, not proof of the PC interpolation curve.


## Shared runtime records

### Xibalba calendar retry

Transition 6 on 5464 calls slot 56 on 5477. At member +176, the typed
`uberobjectquery` record is `{569, 5}`. PC `0x79D040 → 0x4AB6A0` uses the
second word to select a query. Query 5 tests section 9 for three alignments;
query 0 tests section 7 for one. Substituting zero could release the handle on
a key-only timeout. Native VM initialization now reads both words. An isolated
zero at +180 in a pre-fix save could have been inserted by the old query
read; a new explicit zero override is saved with the first word to distinguish it.
See `ScriptRealData.BallcourtCalendarQuerySurvivesLegacyAndExplicitZeroSaves`.
The retry gate does not prove the timed ride between the two calendars.

### Which channel members receive a post

Zword, Windows `tru.exe` SHA-256 `1fdbd34560ffe6b5fa959666e023e405d6f3166ce3b63b0ae16a6aa4121d1011`.
At `0x4A36A4` the channel constructor copies the first initialization word to +8.
Vtable `0x84586C` has a getter at slot +8 (`0x5247C0`) returning that word.
`0x4A2E70` passes the sending **member** to `0x5D0670`. The checks at `0x5D0681–93`
permit send modes 0, 2 and 3 only. `0x5D06C2` compares the list entry's member
pointer with the sender. A different reference receives in mode 1 or 2, even
on the same script. The sending reference receives only in mode 3. Each eligible
entry calls slot +4 (`0x4A3800` → `0x796140`, three arguments).

Native `Runtime::deliverMessage` now distinguishes members by instance and offset.
A queued script post saves the offset; older four-field posts retain the owner
comparison because there is no way to reconstruct which member sent them.
`ScriptRuntime.MessageModesAndSiblingListenersSurviveQueuedRestore` exercises this
distinction. This does not establish identical PC dispatch latency: the native queue
delivers at tick start, after unit loads.

### Message delivery on the Arctic dive

The PC subscriber at `0x5D0700` appends list entries (`0x5D0796`, `0x5D07BC`).
Dispatch at `0x5D0670` reads the head at `0x5D06A5`. Sorting native auxiliary
listeners by creation order fixed a reversal, but hid a second fault: Thin Ice
had its own copy of Arctic Sea's controller. Both listened to the same channel.

`unitref.IsLoaded` (`0x4AAEC0`) and `unitref.Get` (`0x4AD310`) both call
`0x5C1B50` with the full stream ID copied from `Level +0x4C` at `0x5D231A`.
Get reads the loaded script at `+0xC8`. A cinematic registration alone is not a
loaded unit. The port now calls the actual owner. On the dive, Thin Ice calls
Arctic Sea slots 27 and 28 before scene 9071 ends. The Arctic controller
receives slot 24 inline during the send, rather than after the hall helper.
`0x4A2E70` → `0x5D0670` calls the listener at `0x5D06E0` before returning
to the sender. Engine posts and undelivered messages from older saves still
run on the next tick. Test names use the room and type, not allocation order.

**Not yet equivalent:** PC `0x4D3F36` calls slot 54 before `0x4D3F4A` sets the
once-event bit. A nested save at 9112 can record socket 9123 with the bit clear;
`0x4D85F4` restores it. Native end-of-tick saves still record a set bit. This
can account for the PC `1110` mask at 8950, but the save alone does not establish
a reload. Do not clear the bit for a live game. Relative order across listener
classes and resuming an in-progress callback still need a trace.

### Mechanism clocks at the Helheim bridge

PC `0x44391E–38` advances animation before automatic transitions. `0x4D7611`
checks the animation wait; `0x4D7647` checks automatic transitions before
`0x4D764C` advances the previous state's age. The age freezes during the wait.
Helheim save 8 has strip 9134 at frame 1 with an active wait and state age
89.907 s. State age cannot serve as the advancing clip cursor. A transition
started by the automatic check receives its first animation tick on the next
update. Matching saved endpoints alone does not imply simultaneous starts.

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

### Helheim after the credits

Monastery script 18497 writes `ReachedLevel` 8. The entry function of 19499
in `l7_helheim01` compares 7 with global sticky 16 and toggles the terrain
reference at +16, model 7. The PC signed comparison is at `0x57DA40`, the
terrain toggle at `0x5C2440` and the collision filter at `0x48D2DA`.
Model 7 maps to collision group 8. Its twelve faces occupy local Y −29,498
to −29,028. Reward 202 is at −27,279. Rays at X −500, 0, 215 and 500
passed through in the campaign save and hit group 8 after the ending.
This is a data and collision comparison, not a matched Windows input trace.

### Land of the Dead: rune pillar 5610

The type-4 record holds a centre of mass, not the joint coordinate. In the
368-byte record, read position at +54, quaternion at +70, section state at
+99 and the fired mask at +32 (decimal; PC `0x4D32CE`, `0x4D34D4`,
`0x4D3F36` and `0x4D6FB7`). In the two Land of the Dead saves either side
of the push, the state stays at 2 while the mask changes from 0 to 1.
The transient drop states are not present in those saves.

Model 14321 has a 500 kg body. The anchor is at the model origin. Subtract
the rotated local mass centre `(0.087, −1.534, 638.929)` from each saved
position before comparing travel (`0x4E1219`, `0x4DB4D0`). The body moves
1,390.573 units along Y and tilts 3.0224 degrees about nearly X. At the
anchor that gives **+1,424.258 Y, −84.230 Z**. The state-6 solved preset
1,434.89 is not the observed travel. The normal Z watch trips below −31.6
(`0x4D11E0`). Two snapshots cannot establish travel speed.

## Mexico window lever

The [window route](https://tombraiders.net/stella/walks/TR8walk/details/unnamed2.html)
loads the post as Lara steps backwards out of the opening. The script in
`l4_trailstart` separates hooking the ring from starting the mechanism.

| Event | Original dispatch | Result |
|---|---|---|
| Hook reaches the target | `0x6CBF20` message 0x103, `0x6A35E0`, `0x799840` | Post 6695 (16028, parent 16052) receives vt 46. Field +12 becomes 1 before vt 57 and state 1. |
| Leave volume 6696 | Type 16029 vt 71, words 8–18 | Check field +12 on the post referenced at +36. Only a true value reaches 16052 fn 7, vt 59, command 0. |
| Enter 6696 | Type 16029 vt 70, word 8 | Call 16052 fn 8, vt 60, command 1. |
| Hook comes off | State 1, fn 9, words 7–30 | `larabase` 26 (`0x777C30`) no longer matches the attached instance. Clear +12, send command 1 and call vt 58. |

In `ca_ei_lever_grapple_post` section 0 starts in 2 after initialization.
Command 0 enters 1 and drives joint 0 at 158.028 with force 474.083.
The X rail travels 1,264.22 game units. Joint 1 carries the gate on a Z rail
with 948.167 units of travel. The 0.75 link moves it into section 1's watched
interval [158.028, 1,580.28). Command 1 changes section 0 from 1 to 3.
It keeps the last drive during the delay. After 1.5 seconds it brakes in
2 unless command 0 restarts it.

The 0.78.0 fixture at (61161, −42611, 4948) exercises the motor from below
and misses the exit condition. I discarded an initial PC measurement at
(63705, −42767, 6530) because Y changed by over 3,600 units before input.

### PC window exit and gate travel

Isolated GOG observation at 60 Hz after loading `l4_trailstart` on foot.
Settle inside the room and check the start for unwanted motion. Local feet
(63640, −42767, 6512.85), yaw 180°, camera following −X. The input intervals
are half-open. Press Grapple [8, 15), Back [100, 156), Drop [710, 718).
The earlier run with Back held until 265 also started the motor on 136.

The root of 6695 stayed still. Capture all three child instances of
`ca_ei_lever_grapple_post`. In these loads the post is X of 1073742005,
the gate Z of 1073742006 and the ring X of 1073742007. Identify the models
again on another load. Values are displacements from the first sample.

| Tick | Post X | Gate Z | Observation |
|---:|---:|---:|---|
| 101 | −0.04 | −0.03 | T1441 enters S731, request 111. She backs up facing the post. |
| 136 | 0.37 | 0.28 | T1406 enters S336, request 197. The gate begins to rise. |
| 183 | 118.73 | 88.66 | T462 enters S312 after 47 samples. Feet are near (64242, −42770, 5827). |
| 219 | 213.54 | 159.82 | First sampled gate displacement above 158.028. |
| 480 | 900.96 | 675.39 | S341, feet near Z 5090. |
| 709 | 1265.99 | 949.44 | Still roped, feet near Z 4688. |
| 710 | 1266.00 | 949.44 | Release. Lara lands outside on tick 742. |
| 803 | 1266.17 | 949.63 | Near the upper limit as the return begins. |
| 962 | 201.40 | 151.06 | Back below the watched threshold. |
| 979 | −5.93 | −4.44 | First sample through zero. Gate settles to −0.21 by 1360. |

Maximum absolute link error over the 1,361 samples was 0.382 units or less.
The gate moved during the ledge animation. This route never used Interact.
The open interval above the watched threshold is not a measurement of player
clearance. This capture ends outside and does not verify the sideways swing.

### Ordering the trigger and the detachment

On the GOG build, trace `0x5CD1B0` with the player and volume instance
arguments. The player X at +0x20 on tick 136 is 15998.56 in the engine's
current frame. That matches the end of 135. The end of 136 is 15991.16.
The volume code reads the opening pose. Both movements are significant.
Commands 0, 1 and 0 run on 136, 137 and 155 as the player crosses the
edge, seats on it and leaves again.

| Tick | Observed calls or fields |
|---:|---|
| 23 | `0x6A35E0` attaches. The target handle at rope +0x64 names the ring. |
| 710 | Lara enters S39. The grapple changes from 6 to 4 and retains the handle. |
| 711 | `0x777C30` still sees the handle. `0x6C5130` then clears it and sets 7. |
| 712 | `0x777C30` sees no handle. `0x4D77A0` sends command 1, `0x4D4A00` starts the transition, `0x4D7440` enters 3. |
| 802–804 | The timer reaches 1.5 on 802. `0x4D7550` starts the transition on 803. State 2 and the first downward step follow on 804. |

Resolve section instances through +0x2D0 → +0 → +0x2EC on each load.
Relative to the returned pointer, +0x70 holds the running transition,
+0x74 the state and +0x78 elapsed seconds. The section update receives
an address 0x10 earlier. The gate's own watch begins transitions on
220 and 963. The gate enters its new states on 221 and 964.

For the powered approach `0x4E2590` builds a shared drive and limit row.
Post speed falls from 5.268 to 5.179 game units per 30 Hz frame on
tick 600. From there the next velocity is 0.1 times the remaining
distance to the upper limit plus its one-unit allowance. The descending
post crosses the lower limit at speed on 979 and reverses on 980.

### Window exit alignment

In `0x72D4F0`, the condition for T1406, the instance stored at
`0x72D539` comes from the chart agent at +8. After the caller removes the
two query arguments, `0x72D5A0` loads that **player instance** for
`0x4D9C20` (+0x20). The second base, returned by `0x699300`, supplies the
rope pivot via `0x4D8D90` (+0x80). With a jump target, the function tests
the horizontal projection of the pivot relative to the player's position
plus 316.05 along the horizontal markup normal (`0x5C3CC0`). A negative projection
stores the target point (+0x9F0) and direction for the transition.

### Side jump through the Jaguar Head Temple window

The comparisons start on the sill in `l4_trailstart`, facing into the temple
at (63640, −42767, 6530), yaw 180°. The measured Windows root settles at
Z 6512.85. The recorder holds the movement camera along world −X. This
isolates the wall controller from the camera. The [native input file](../../tests/replays/grapple_window_jump.txt)
includes 80 settling ticks before tick zero. The recordings start with the
normal hook throw on tick 8, back out from 100 to 156, steer right at 685,
press Jump at 734 and run forward from 753. End ticks are exclusive.

| Up input while holding Interact | Windows release Z | Flight frames at 30 Hz | First S524 tick | First S63 tick |
|---|---:|---:|---:|---:|
| 626–646 | 5137.35 | 18.98 | 785 | 884 |
| 626–641 | 5059 | 17.70 | 782 | 881 |
| No climb | 4805.09 | 10.97 | 769 | 868 |

1. S352 enters S322 at 734. At `0x73C640` the outgoing velocity in the
   local jump frame is (0, 45.828, 44.248) per 30 Hz frame. S321 requests
   profile 53 while Lara still faces the wall. The target remains ledge
   1456, class 2, result 0x200 in all three GOG recordings.
2. `0x6F9560` offsets the arc in **model** Y. On the lowest jump
   `0x728320` rejects two hits at the near end of the sill. The class 2
   candidate at 10.95 frames beats a hand catch at 19.22. The flight sweep
   at `0x727F50` refines the time. Changing the contact class using that
   new time incorrectly turns the step onto the lip into a hang.
3. R760 holds its starting position through tick 742. Four root steps
   move the feet about 219 units along the wall. T256 starts the flight
   on 747. The outgoing turn ends on 748. The fixed target retains the
   solved speed. `0x73EDC0` updates a moving target in flight.
4. T865 starts S524 on reaching the lip. R1011 (`ledge_attach_bad`)
   turns onto the floor from the first sample and releases to the run on
   event 0x14. In the high recording the gate is already descending when
   movement resumes at tick 884, with 828.44 units of lift remaining.

The native implementation uses `Player::jumpOffRope`, `rappelTakeoff`,
`rappelLanding` and the existing ledge, collision and animation queries.
The three paths exercise a fixed sill. They do not establish the response
on a moving ledge or the initial approach from the pillars.

### Side leaps after the take-off animation

The player's position when the button was pressed is not the start of the
flight. The chart first moves the root during `ledgeb_jump_right` (mirrored
on the left). `0x752DD7` → `0x751FC0` → `0x72B5C0` refines the time at
take-off. `0x7238A0` selects the earlier, rising root only for a reachable
height **inside** the horizontal reach. `0x7236E0` enforces the minimum
duration. For a target above the apex, the time is `sqrt(2 * height / gravity)`
before taking the minimum. Recalculate the velocity for that time, not the
speed that gave the original quadratic.

For both side profiles (7/8) the supplied data gives 474.083 units of reach
and eight 30 Hz frames minimum. On the approach to the Thai rim (604) the
remaining gap after take-off is 656.52 across but only 5.30 higher. Taking
the first intersection unconditionally crossed it in one simulation tick.
Using the later intersection took 24, no tick longer than 32.05 units. The
landing grip did not change. The corresponding check in `jump_right_to_the_rim`
rejects discontinuities. In Valhalla the target at 1552 is above the apex;
both the chapter route and the three-relic continuation cleared it and the
next grinders (128 steps each, 773 and 780 checks). These are native
measurements against the PC rule, not matched PC video timings.

### Mounted ring and chin release

On the short column a stationary Jump at an oblique angle releases the
cable. Moving towards the chin and pressing Jump instead uses the grounded
combat jump: T1336 → S751 → T1357 → S752. T1363 selects the attached
in-air clip, S753. The overhead jump onto the rope (T1407) is different.
T1438 in the child pull state takes priority during a pull stroke.

For the free release, S406 sets property 710 to 734. `0x73C813–82B`
writes the launch velocity. Action 423 uses property 479 = 596 and query
54 (property 541); `0x75EAA9` tests `0x254`, `0x75EADB` calls `0x7296C0`.
S289 distinguishes a close catch (flag 4, S535) from the longer S296 arc.
Treating both as ballistic misses the original upper route at 1238. The
long release from 5613 needs the search to reach 1245 without pumping;
traversing to 1248 leads to the block. The PC chart and native tests do
not establish full pose equivalence for both airborne paths.

### Bhogavati reveal music

Both arms play a cue, `mystical_reveal_02` followed by `_03`. The final
music is a separate call by unit script 8742, vt24 word 95, member +116,
after the statue command. `0x7AD005` → `0x79C5C0` → `0x4AE290` leads to
the sound handler. The right and left arm shots specify 11 and 9.5 seconds;
the final shot specifies 11 plus a one-second hold. `shiva_reveal(1)` has
zero delay and 0.7 gain. These are authored times, not wall-clock captures.

### Valve marker after the first turn

At S1409 +39 the second right turn in Windows settles at Y/Z
−2191.72/−2258.61, not the first turn's −2191.52/−2259.01. Marker 10
rotates with the section. `0x703BE4` → `0x46DF20` → `0x46DA20` reads
the current palette. Use the settled turn graph before pressing, once,
not the bind marker or the destination stop. Across +39 through +144,
the maximum native root error on the second right turn went from 0.457
to 0.029 units. The second and third left turns fell from 0.442 and 0.437
to 0.029 each. The first three turns and insertion samples were unchanged.
Root-relative bones 6, 55 and 71 agreed within 0.056 over 424 matched key
samples and within 0.075 over 80 first-left samples. This does not measure
finger contact surfaces, right-foot placement or the IK weights.

### Wall contact and animation timing

On the GOG executable `0x73CD70` calls `0x6B2EE0` to create a planar
constraint at grapple rope +0x30. `0x6B3340` moves the support body at
+0x2C each update. In a separate Wine trace the support body moved away
from the wall during the runoff blend. At tick 184 the separation along
the wall normal was 387.68 game units. The relative speed was 38.76
units per 30 Hz frame. The constraint disappeared on ticks 195–197.

Graphs 209–212 use `0x446BD0` to transfer the stride on a same-side
walk/run change. `0x4428A0` uses the preceding pattern's blend override.
The walk and run rates come from `0x748BE0` and `0x748D40`. Ascending
and descending use `0x748EA0` and `0x749150`. The layer moves at most
0.175 per tick toward the signed angle scaled by 45° on ascent or 90°
on descent. These are Windows measurements. The 0.79.0 build retains
the tested wall approximation while this difference remains open.

## Leaving the ship exterior while a sound fades

The Windows marker dispatcher at `0x594870` dispatches the end action
through vtable offset `0x10` at `0x5949AE`. The envelope stop path
`0x587B80` also dispatches to its child. A stop need not be an immediate
cut. On the native ship route, the exterior left the loaded set at tick
9,170, on entry to `l6_ship_upper_hallway_b`. A released voice still read
the exterior marker's curve from `SoundPlayer::apply` after unload.

`GameSound` now keeps the fading handles with the owning unit, separately
from the trigger slots. Another Start may use the same slot while the old
voice releases. Streaming the unit out cuts remaining voices before freeing
the inline graphs. Reset clears both sets. Muting device output alone does
not prevent the fault: the game clock still advances these envelopes.

## Reading a retail checkpoint without launching the game

The Windows `tru.exe` build above reads `PCUD` in `0x6DB9B0`. The sample files wrap
it in `RGMH` at `0x2028`. The directory stores the absolute offset of the SAVE
payload, not a fixed screenshot size. The header, directory and payload have
separate MSB-first CRC-32 checks. The used length at payload `+0x1357F4` bounds
a sequence of blocks: low byte = class, upper 24 bits = length in words **including**
the header. The first is class 6, version `0xC2C`, length `0x41028`. Its `+0x10`
unit and `+0x90` intro ID select the checkpoint. `0x5BB653` reads the ID from
`+0x14` of a class-4 block before the lookup at `0x5BB66F`.

The award routine at `0x5DB6A0` splits the index into word (`>> 5`) and bit
(`& 31`), tests the word at `+0x3ED90` at `0x5DB6CA` and sets the bit at
`0x5DB6D7` only on first acquisition. `0x5DB738–0x5DB752` update per-kind and
combined counters. Read eight little-endian words each at `+0x3EED0` (treasures),
`+0x3EF10` (relics) and `+0x3EF50` (both): total, then seven regions. Counting
all set bits as pickups is wrong. The two completed slots contain precisely
1–58 and 79–205 from the placed reward list. They have 46 and 48 additional
flags respectively, including flags 1034 and 1035 set only in the Hunt of the two.

`0x4D6F70` calls `0x4D69C0`, writes one presence byte per section, calls
its serializer at vtable `+0x0C` if present, then calls `0x4D66C0` for kind
`0x0B`. **Do not assume a single fixed offset**: a change in preceding saved
links shifts the data. For the sections in the [measured pairs](PHYSICS_VALIDATION.md#saved-mechanism-poses),
the observed record is three floats, four padding bytes and a unit quaternion.
The calendar records are 320 bytes apart. Check the ID, the other sections, the
quaternion norm and an adjacent stationary save before interpreting a displacement.
The tool takes decimal offsets relative to the start of the selected block, not
the container or the first byte after the block header. It never writes the save.

```sh
python3 tools/puzzle-pc-save.py "$slots"/*.TRUSave
python3 tools/puzzle-pc-save.py --motion 6506 464 469 "$slots/Xibalba 10.TRUSave" "$slots/Midgard 1.TRUSave"
python3 tools/puzzle-pc-save.py --motion 5611 119 119 "$slots/Land 1.TRUSave" "$slots/Land 3.TRUSave"
```

## Why the burning rooms reset a second time

The prologue and the route out of the study use the same objects.
Script 11568, method 60, passes zero for the last flag of `uigamedata`
27 (`0x7A0D44`). The branch at `0x77E189` bypasses the call to
`0x556940` at `0x77E283`. Changing chapter does **not** by itself
discard the saved room. See the [PC saves](CHECKPOINT_VALIDATION.md#croft-manor).

The second visit sets symbol 10817 on dispatcher 4086. The three room
scripts 12133 (4527), 11949 (4377) and 11609 (4170) read it through
`instanceref` 15, wait for the target instances with 6, then resolve each
one with 7. The bedroom's calls at offsets 209, 219 and 229 reset the
door, wall switch and grapple door. The hall separately resets the health
pack and the movable chest. Each dispatcher records its own completion
in sticky symbol 10881. These are targeted calls, not a unit restart.

Zword: `instance` 11 (`0x798D20` → `0x4AB3A0`) reads the intro at
instance +0x100, sets flag 0x20, calls `0x5BCBA0` and passes the original
intro and unit to `0x5BD080`. `Runtime::resetIntro` keeps the live slot
stable, discards that receiver's script state and runs its startup again.
`World::bindUber` retires its old sections and detached bodies. Merely
showing the models leaves switch 4525 used and ring 4526 unavailable.

## Skipping a cinematic

The PC skip path runs from `0x4ADBB0` through `0x5B2550` and `0x588C60`
to Stop at vtable +0x14. At `0x585A32` it calls `0x57FFE0`. The path
through `0x580037` pushes `0x800` and calls `0x5BBFD0` at `0x580046`
for variant 2. This is not a loop over the remaining normal timeline
events. In particular, a skip before frame 60 can miss 2626's glow
change. Keep skipped and played-through recordings separate.

## Ending and replay fades

The ending at 8138 leaves a fully opaque black wipe with no time
remaining. On Windows the game loop calls the wipe routine `0x52E8B0`
twice, at `0x5DE266` / `0x5DE270` and `0x5DE7A0` / `0x5DE7AA`.
The pairs select slot 9, first at 100 with no transition, then at zero
over 30 frames. They do not leave the old black layer over the new view.
On a Treasure Hunt chapter change, `World::startChapter` clears the
ending's script fade; the application handles the reveal. Do not clear a
live story fade on ordinary restore. Compare the drawn scene, not just the
PDA, HUD, or log: all three still worked during the permanent blackout.

## Held input during Natla's attacks

The GOG executable registers `NtInput` at `0x7AC4B0`. Slot 1 (`0x798B20`)
passes an action record and pad index to `0x4A5290`. It reads bit `0x04`
at a stride of 48 bytes. `0x482C20` sets that bit both on the initial press
and while held; a release is not another press. `0x4A52C0` copies the action
number from the low byte of the initializer. A zero-filled script local
therefore asks the wrong question even if the input device works.

In the last arena, volumes 8326 and 8323 enter the two timed attacks.
Tracker 8320, type 18710, uses its input member at +196. Slot 61 checks
directions 1–4 before the sequence starts. Generalbank DTP 47 binds these
to negative and positive Y, then negative and positive X, with the inner
threshold at 0.1. The native movement convention reverses the sign of Y.
Slot 9 also checks Jump (14) and Roll (13). The held-stick path sets +200
and starts clock +204 with an alarm of 0.133333 seconds. It is not a test
of whether the movement animation consumed the stick.

`GameReal.EndgameTrackerSamplesHeldStickAtStart` checks that Jump with
sub-threshold motion does not start the clock, an already held direction
does, and the alarm stops it. The older run reached the credits even
though both handlers stopped at the input query. A successful ending alone
is not enough: inspect `script_failures` in the replay report.

## Shiva's beams and the tower descent

The PC saves **Bhogavati 12–15** were paired with native checkpoints 2820,
2064, 2067 and 2769 in that order. All 88 transition fields and 28 beam and
arm animation IDs match. One of the 88 section states differs: at 2769 the
PC stores 3 for section 0 of mirror 2072, while the port stores 2.

| Mirror | PC travel in local units | Native travel | Absolute turn error |
|---|---:|---:|---:|
| 2072 | 2,526.458 | 2,528.466 | 2.236° |
| 2073 | 2,054.513 | 2,051.086 | 3.518° |

The cage endpoints are farther apart in the native recording (4,583.174 units
versus 2,258.488 on PC). This compares displacement, not path length or speed.
The scale can operate from different starting placements. The saves establish
neither identical pushes nor identical timing.

The five Shiva paths are class-3 FX, not triangles in models 10408–10412.
The model resources have no index batches. PC `0x46DACC`–`0x46DB9A` checks
the active model's HInfo markers before other lists by ID. Restricting the
search to one list found only three of the fourteen required markers.
`FxReal.BhogavatiBeamClipsMeetAtMirrorsAndCrystal` checks the authored
endpoints. Do not use emitted pixels or a ray hit to decide mirror alignment.

**The dotted shafts were a texture error.** Texture 131 fades out on the two
U edges. Running U along the beam repeated the transparent edge between
segments. The PC reads a signed repeat at `+0x4E` (`0x5374D2` →
`0x5317E7`–`0x531882`). Negative counts give the reciprocal after reserving
any end textures. The Shiva record uses −10, hence V advances by 0.1 along
the shaft. U spans its width. [Both render paths](TEST_RESULTS.md#shiva-beam-rendering)
now draw the continuous strips with the same gameplay trace.

**Lift-room ring.** Object 2070, type 8782, starts a highlight in slot 54.
It alternates play and wait until slot 55 cancels it. Animated native 3
(`0x7ABD37` → `0x796910` → `0x4A4730`) creates the sequence but does not
play the clip. `0x4A46C0` polls channel zero. Replaying the clip during the
wait prevented the loop from finishing. The native wait also covers a
restore inside the loop (`StreamReal.BhogavatiGrappleFlashWaitsAndRepeatsAfterLoad`).

PC `0x70A77E` tests the jumping player's collision proxy at the pan. A
separate test for feet touching the plate can claim the pan with the
proxy already clear. That arms the return watch prematurely and leaves
the mechanism at state 6 when the opposite plate comes down. See
`ProgressionReal.BhogavatiPanTestsTheJumpProxyNotTheFeet`.


At the upper Valgrind shelves the standing side-jump query is not sufficient.
PC `0x724F77` → `0x7253A1` → `0x6FDD20` runs query 55; the fallback direction
at `0x6FDF97` uses Lara's yaw. The [tower recording](../../tests/selftests/ch16_tunnel_door.json)
waits for the moving pole, catches it from the narrow shelf and continues to
the fourth panel. This tests a successful crossing, not the steam injury.

## Xibalba and the Andaman Sea

### Why the checkpoint and bats depend on a sound

In the temple, loosening head 5236 on the rope lets floor 5234 (type 13229)
cue its sound member at +12. `0x79C610` calls `0x4AE500`, which leaves a
live sound alone. Otherwise it prepares a sound with a timeout and calls
`0x7980D0` on the owner. Gamebase prototype 8 is slot 2, **not** the end
notification. Slot 2 compares its argument with the member (`0x4AE670`,
non-null handle identity) and enters state 1. The 60-second argument
does not mean the game waits a minute before it can break the floor.

Plane 5247 posts the break action through slot 54. State 1 waits for
multibody 93 to report broken, plays the positioned sound, and posts
`floor_break` with ID 1 and text `broken`. Dispatcher 5260 enters its
own state 1, creates 4975 and starts the sequence for bats 5250–5254.
The sound notification must work even with no audio device. In the native
runtime the graph can be cached at cue time; playback still belongs to
sound 3. The mixer timeout and the end callback are not proved equivalent.

### Why the walk back from the exit key could freeze

In `l4_ragnarok_room`, entering 5671 calls 5681 (type 14617). Slot 62 tests
whether 5482 is Lara's current bike before hiding bike, rider and equipment.
The **end** override, slot 64, shows them even if Lara arrived on foot.
`NsInstance` registers 12 at `0x7B4D46`; the thunk `0x798D30` tests a
byte and calls `0x4A4000`. That posts message 7 to an attached component or
updates the instance flags directly. It is not a gear-group operation.

Lara's script is not an ordinary object in the native runtime. Looking up
only objects stopped the handler on the show call. The parent script never
re-enabled enemies or Lara's controls. Both the uninterrupted reveal and the
save made during it return control in `StreamReal.RagnarokRevealReturnsControlOnFoot`.
The key-carrying run climbed past (−32883, −2933, 6927), where the old
recording stopped with nonzero movement input, and reached (−34733, −10003,
7964) on the next flight of stairs.

### Moving water in the belt chamber

On PC, `0x6AC827` reads the signed link ID from the water hook at
`+0x0E` (intro `+0x12`) into `+0xB8`. `0x6C127C` resolves it via
`0x5B3950` into `+0xB4`. The update at `0x6C1238`–`0x6C1276` writes
the current water height (`+0x58`) to the linked instance (`+0x28`),
leaving X and Y alone. In the pool this connects 5608 to 5607.
Check both the surface and collision at the west lip, including on reload;
the linked actor can look right while Lara stands on an invisible shelf.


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
