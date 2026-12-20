# Checkpoints, live saves and Treasure Hunt

## Jan Mayen chapter shortcut

An old chapter shortcut can load the snowfield without starting the ride.
From Chapter Select, let the intro finish: Lara must be riding 7229 in
`l5_valgrind_tunnel`, not beside 7528 in `l5_startsnow`. Accelerate to
the closed door, dismount, slide the door open, remount and save. Reload
while seated. The door must stay open and crossing 7472 must start 7403.

Only a legacy idle start at the original chapter spawn without saved
script, runtime or checkpoint progress should replay the handoff.
A manual save made away from the intro must not move Lara back there.
To recover from a manual save already stuck in the snow, choose the
chapter again instead of resuming that save.

## Helheim relic and Arctic trench

`ch19_relic_death_to_portal` starts on the ice. After Lara takes relic
8936, drop into Eitr **before** making another manual save. Death must return
her to 8940 with the relic and 1166.667 health. The next manual save and
reload in the passage must retain both at 8884.

`ChaptersReal.EndgameSaveAndRevisit` dives below the bridge from Treasure
Hunt checkpoint 9094. Taking 9207 in the trench adds one treasure and
requests one autosave. Restarting Treasure Hunt from that save and diving
again must not grant another reward or request another save.

## Fourth-beam reveal

Lighting the final beam records a checkpoint during the gate shot. Finishing the
crown last gives 7321, finishing tier one last gives 7328. In the latter order,
`ou-game` restored all four locks but a run after an 18-second wait left Lara
at Y −21967.721. The checkpoint kept both control locks but lost the track whose
last key releases them. Preserve that track through respawn, not the pre-fall
player camera. A live save and a checkpoint have different camera requirements.

`ch16_reveal_recovery` climbs from the tunnel, misses the pole and dies. After
respawn require the four lit beams, the gate release and four treasures. Wait
for the camera to return, then run to Y ≥ −21700 without another teleport.
The original initializes control at `0x72268C → 0x5D5F40`; `0x5E2CA0` notifies
`0x77A3D0` on spline completion. These calls do not prove the exact PC timing.

**Status: partially implemented.** The measurements below cover save subsystems, scripted room fixtures and
chapter-entry fixtures. They do not establish a complete campaign playthrough or timing parity with Windows.
All file tests used temporary directories or isolated XDG paths. The original game data was read only.

## Return from the tomb and fresh world loads

**Live save, not a respawn.** At checkpoint 76, picking up relic 321 took
health from 700 to 1,000 and maximum health from 1,000 to about 1,166.67.
With an earlier shark bite, health went from 400 to 700 instead. The
recording checks the 300-point gain and zero change across the reload,
not a fixed arrival health. The relic did not fill the new capacity. Save in the
alcove, walks away and reloads with 26 treasures, one relic and five kits.
The first comparison caught a mismatch in both the joint records and the
dynamic transforms for 326 and 36 despite the correct inventory. After the
[relocation fix](PHYSICS_VALIDATION.md#moving-objects-after-death-or-re-entry)
the 71-step replay from the earned west-pool save passed 412 checks, including
the exact first-tick restore. It is not a fresh process playthrough from the
prologue.

**Registration after loading.** An enemy produced by a generator is not
proof that the original room contents were registered. At Helheim 8951 a
cold restore with 28 such enemies skipped 103 original objects. The corrected
restore and the already loaded room agree on 205 objects and 150 physics
bodies, including 8956, 8925 and 8996. The same error at Norse Hub 2085
hid both gems and the grates when a bat was restored first. The two paths
now agree on the 173 Norse Hub object IDs and names. These probes tested
the saved states reached by play, not every checkpoint in those chapters.

## From the burning manor to the Kraken hall

### Quicksave at 56 after both gears

The [pillar-first recording](TEST_RESULTS.md#pull-before-climbing) reaches
checkpoint 56 without a load. The tick log shows `checkpoint_saved` true.
In a separate continuation, save for 0.1 s at 0.2 s of a one-second step,
walk away from 55 (`go 48938 -59185 95`, `wait .7`), then Load with the
same timing. This produced 171 passing steps and 849 checks in 68,888 ticks.

- Room position before saving: (13180.926, −12640.836). Walking moved X to
  12173.715. After loading, both coordinates returned to the saved values.
- Gears 32 and 36 stayed at 3. Platform 27 section 1 stayed at 5 and both
  links were still intact. Handholds 6–9 remained disabled.
- Health 700, 14 treasures, three packs and checkpoint 56 were preserved.
  One save, one load, `save.restored` true, no save or script failures.

This checks a live slot after the puzzle. It does not check death or
loading during the retraction, and is not used to advance the recording.

### The jammed-switch route

The [joined route](TEST_RESULTS.md#kraken-hall) logs checkpoint 75 at the
approach. Crossing 399 activates scene 84. Its end precedes `checkpoint:84>84`
in the same step. The checkpoint is saved, but there is no separate
`autosave:84>84` script event. The final reaction records `checkpoint:58>58`.
At the last tick of the recording `checkpoint_saved` is true, with 16
autosave requests, 14 treasures and three health packs. These observations
show the saves being requested and committed, **not** a successful restore
from every one. No reload or death is used to get to switch 57.

### Quicksave at 58, use a pack, reload

A separate run continued the joined route for 240 ticks. In a fresh profile,
save at 0.2 s, release at 0.3 s in a one-second step. Do the same with Heal
in a two-second step, then Load in a one-second step. This goes through
`ou-game`'s normal save slot, not a placed start or an edited save.

- Before saving: health 250, three packs. After healing: 890, two packs.
- After loading: health 250, three packs, 14 treasures, checkpoint 58.
  Gear 32 still has section 12 at 1 and section 0 at 2. Platform 27 still
  has sections 2 and 3 at 1. Neither walkway has been solved by reloading.
- One save, one load, no errors. `save.restored` was true on the first
  comparable tick. The branch passed 161 steps / 747 checks in 62,750 ticks
  (`236f5a1e4fbbed8f`). No position discontinuity in the three added steps.

This tests **manual reload** after the impact. It does not establish that
dying during the impact or choosing Restart Checkpoint produces the same state.

## PC behavior and native implementation

The [PC controls and save notes](https://tombraiders.net/stella/walks/controls/TR8controls.html) describe returning
to a checkpoint when loading a manual save. The [PC reward guide](https://tombraiders.net/stella/walks/TR8walk/rewards.html)
describes revisiting completed locations with persistent puzzles, exceptions for required traversal and
respawning enemies, and no return to the ships or the finale.

| Evidence in the supplied GOG PC build | Native behavior under test |
|---|---|
| `0x776CB0` posts checkpoint message `0x196 / 1`. `0x5570F0` commits the world and `0x78A3F0` copies the committed save payload. | The script callback in `src/game/Stream.cpp` records the requested checkpoint. `World::tick` commits the last request with the world after that tick's cinematic callbacks, provided Lara survives. |
| `0x5DB6A0` checks the reward bit before posting the same activation to the active checkpoint. | A newly collected treasure or relic refreshes the checkpoint. Used ammunition and health packs follow the saved inventory. |
| `0x5D40C0` and `0x698180` place Lara at an intro. `0x556E90` restores the checkpoint and `0x700060` resets health. | Pause-menu saves and autosaves use `save::captureCheckpoint`. Loading them and dying share `World::loadCheckpoint`. Before the first checkpoint the saved start unit and spawn determine the return point. |
| `uisavemenu` 5 and 6 call `0x788A70` via `0x77D880` or `0x77D8A0`. The latter supplies a destination unit. | In `l7_monastery` intro 8138 vt 60, the script sets ReachedLevel to 8, requests the end save with unitref +700 and queues the credits. The `l1_seafloor` portal identifies the target, stream ID 3, as `l1_seatop`. The main menu and the ending autosave both use this destination. |
| Trigger processing at `0x5CD520`, especially `0x5CD6B6`, tests the level frame and whether the player remains inside. `0x79CE80` dispatches prototype 14, registered at `0x7B6509`. | `script::Runtime` tracks level frames 0 through 2. A live save retains the pending entry check. A checkpoint respawn starts a new check. The actor's own script determines the outcome. |

The native format remains version 3. Older live saves remain readable. A new committed save has
`player.state = checkpoint` and a required `checkpointSave`. The parser cross-checks the header and inventory
before a slot can be used. F5 keeps the port's existing live-save behavior, including the next death's
checkpoint. Airborne F5 loads still resume on an intro. [Save format](../SAVES.md) and
[PC save layout](../re/SAVEGAME.md) give field details and migration rules.

## Checkpoints in actual Windows saves

The [Stella PC archives](https://tombraiders.net/stella/savegame/TR8saves.html) supplied
142 comparison slots from Avalon to the ending and Treasure Hunt. Use the **PC**
archives, extract into a private directory and run the [read-only decoder](REVERSE_ENGINEERING.md#reading-a-retail-checkpoint-without-launching-the-game).
The saves are not shipped with the engine. The 142 decoded `(unit, checkpoint)` pairs,
treasure and relic totals and placed reward sets all agreed with an independent block walk.
There are 131 distinct pairs in 56 units. Of the 142 slots, 134 use 123 different
entries from the proximity survey. The other eight store **cinematic intros**:

| PC slot | Unit | Saved ID |
|---|---|---:|
| Norse 3 | `l1_baldrs_tomb` | 42 |
| Realm 1 | `l1_ship_natla_room` | 1288 |
| Bhogavati 1 | `l2_puzzleroom` | 2936 |
| Puppet 1 | `l2_maproom` | 2626 |
| Xibalba 1 | `l4_ballcourt` | 6400 |
| Land 1 | `l4_pool` | 5548 |
| Helheim 9 | `l7_helheim01` | 8950 |
| Out of Time 1 | `l7_yggdrasil_end` | 8261 |

Windows `0x5D40C0` searches the unit's intros by positive ID without restricting
the search to proximity objects. `0x698180` uses the intro transform. Native
`Stream.cpp` previously fell back to the unit start. `ChaptersReal.CinematicCheckpointRestore`
checks the cinematic destination as well as the proximity path. This is not an
importer for PC save games. In particular 5548 needs the *earned* lower water level:
restoring the position alone over a full pool is lethal. With the belt and lowered
pool, the load and death return to (2484, −145, −22.7) and survive 120 idle ticks.
The nearby marker 5504 used to replace it after one tick. It is dormant. The
proximity scan now skips it, and the earned save still reports 5548 after a death.

### When a marker becomes live

25 of the 309 unique markers start dormant. The PC skips them on introduction
(`0x5C2360`). A script can create a marker, retrieve it and activate it without
waiting for the next tick (`0x4AC0D0` → `0x4AC137` → `0x5BD080`; activation at
`0x776CB0`). 22 of the 25 have direct birth references. Do not infer activation
from the marker appearing in the level data or from Lara walking past it.

- After the Thai yacht movie, 2562 creates and activates 2569. The PC Remnants 1
  slot records 2569. The deck marker 3835 has no direct birth reference.
- Dropping into the Bhogavati courtyard leaves 2817 current, as in Bhogavati 4.
  Crossing 2977 calls 2058 slot 56. Slot 57, reached via grapple 2974, creates
  2068 instead.
- Xibalba slots 5–8 record 4973, 4972, 4975 and 4975. The last two
  mark floor 5234, plane 5247 and bats 5250–5254 dead, unlike the first
  two. [The floor event](REVERSE_ENGINEERING.md#why-the-checkpoint-and-bats-depend-on-a-sound)
  creates 4975. The descent must also reach its 250-unit radius. The
  new descent crosses the marker after fighting all five bats. No direct introduction of the
  dormant 4976 was found in the 82-unit survey.
- The first serpent (5612) waits one second and creates and activates 5505 in
  one handler. 5512 introduces 5503 before the second drain.
- In Jan Mayen the gate movie gives 7403. The first niche only gives 7329 after
  7514 introduces it.
- At Helheim the jar sequence writes 8951 at tick 65,609 of the carried recording,
  then 8940 at 65,669. The latter survives both symbol operations.

Do not concatenate all numbered saves as if they were one replay. Gate 2 has
122 treasures and four relics; Gate 3 has 119 and four, missing 144, 146 and 148.
Gate 4 restores them. Out of Time 9 and Treasure Hunt – Rewards both have
179 treasures (26, 30, 13, 50, 30, 0, 30) and six relics. This checks the inventory
reference, not reachability of all 185 prizes on Linux.

## Checkpoint placement survey

`ChaptersReal.CheckpointListMatchesTheData` and `ChaptersReal/CheckpointRespawn.PlacesLaraOnSolidGround/chN`
cover [the route table](../CHECKPOINTS.md). The survey contains 319 chapter placements for 309 unique
checkpoint intros in 73 units. Ten Croft Manor placements occur in two chapters. The epilogue has no checkpoint.
Each test starts a fresh world with the chapter's gear, restores the specified intro and observes 60 ticks.
This deliberately omits the script and physics history a player would carry into that location.

| Chapter | Placements | Stayed near initial support | Observed exceptions in the fresh scene |
|---|---:|---:|---|
| Prologue | 10 | 10 | None |
| Mediterranean Sea | 57 | 56 | The yacht settles with Lara on its deck at 1000. Checkpoints 672–675 stay on the floor. At 781 and 782 she stays underwater. |
| Coastal Thailand | 78 | 77 | A spider reaches her at 3833. |
| Croft Manor | 24 | 23 | The power-down cinematic moves her from 4598. |
| Southern Mexico | 68 | 55 | A cinematic moves her from five trial-room intros. The initial Eitr covers eight pool intros. |
| Jan Mayen Island | 31 | 29 | The gate cinematic moves her from 7329 and 7281. |
| Andaman Sea | 16 | 16 | None |
| Arctic Sea | 35 | 28 | One slide, one cinematic displacement, four drops to handholds and a fall at 8248. |

The 64 progress tests passed in 510.849 seconds with the original PC data. Of the 319 placements,
294 stayed near the original support and 25 followed the exceptions listed above.
An expected exception counts as a successful observation only. It cannot establish that a real save is safe.
In particular the pool needs the water state at activation and the Arctic arena needs the authored machinery state.

## Reloading the Mediterranean eye door

The save before the last turn is not the save after the reveal. A shark
death before solving returned Lara to checkpoint 234, where she could finish
the puzzle. A jellyfish death after swimming through returned her to 779 on
the far side. A separate menu reload at 234 with the puzzle already solved
preserved the opening.

The four-turn and seven-turn approaches were also replayed with live saves
during the mechanism and the reveal. Across 15 reloads the final saves and
trigger histories matched uninterrupted play. At the last camera tick, loading
used to finish the camera during setup and finish it again when play resumed.
`StreamReal.ReloadAtRevealEndNotifiesOnce` checks that only the normal tick
notifies the script. The door reveal (235:64) still occurs once.

## Persistence fixtures

The two eye-key tests below use live snapshots of the world. A normal manual save
loads its committed checkpoint. The inventory and object state in a live snapshot
can be newer than that checkpoint.

| Test | Actions and observations |
|---|---|
| `ProgressionReal.EyeKeySwimAlignmentAndAnimationEvents` | Reload an approach to 970, the idle grip, insertion at frame 20 and a wheel turn. Check the hand layer, segment 1 at the wheel and the single transfer at frame 45. |
| `ProgressionReal.EyeKeySwimDropRecoveryAndLeftInsertion` | Release 971 while aiming. Load a snapshot taken seven ticks into the fall into a fresh world. Check velocity and settling, then retrieve the same UID with Interact and fit it at 233. The two swim starts are placed fixtures. |
| `Stream.SaveBeforeNeighbourJoinsPreservesFrameAndDeadline` | Save between crossing the portal and the next room loading. The same rooms and offsets return in the same order, and the queued room joins on the original tick. Duplicate rooms and impossible deadlines fail validation. |
| `StreamReal.PoolToRagnarokOnFootThenSaveLoad` | Cross from the pool into Ragnarok. The loaded camera target matches immediately. The next 40 inputs reproduce every position and simulation hash. |
| `PickupsReal.KrakenEntranceUrnGivesItsTreasure` | Break Mediterranean urn 679 using a damage event. Reload with reward 17 on the ground, collect it, reload again and check that no second pickup occurs. |
| `StreamReal.YggdrasilBirthAndDeathMessagesSurviveReload` | Call 8448 vt64 in the final room and inject a lethal hit to child 8675. The four birth effects occur once. Load before posting, while the notification is queued and after delivery. Manager field +120 reaches one exactly once in each branch. Loading the initial state removes all generated actors and their script instances. |
| `StreamReal.RestoreWithHingedDoorsLoaded` | The first death at 5486 restores the scene before the scripted mount. At 5485 the checkpoint contains motorcycle 5482, but Lara respawns on foot. Check the bike, hinge count and Jolt recording acceptance after both deaths and a live reload. |
| `Stream.DetachedLedgeControllerSurvivesReload` | Save after releasing a grip. Restore all three segment parameters without recreating an attachment, load a legacy slot and reject a truncated tuple. |
| `StreamReal.PoolCheckpointsFollowSerpentsAndHammer` | Call the serpent and hammer handlers. Save during each drain and refill. Load seven lowered-pool checkpoints after replacing the water state and check 150 ticks each. The eighth, 5506, stays unavailable over the gap. |
| `StreamReal.PoolFallAnimationSurvivesCheckpoint` | Call the animated falls handler, save at 5502 during the second clip, then check manual load, death restore, normal completion and interruption by the closing animation. |
| `ScriptVm.NativeSequenceRemembersLaunchUntilItFinishesOrIsReplaced` | Save a waiting script, resume it and check that the active animation starts only once. |
| `ch11_study_gauntlet` | KWin and Vulkan, 1,480 ticks and 51 assertions. A placed start at 4698 leads through seven spider kills, 4699, 4621, the tape and 4622. F5 and F9 preserve the right gauntlet, grounded control and all compared state. |
| `Stream.LoadingBeforeFirstCheckpointRestoresTheCorrectStart` and `Stream.LoadingRemovesBikesFromThePreviousSession` | Load an older world in a reused instance. Check start position, enemy population, vehicle set and legacy defaults. |
| `StreamReal.TerrainAndLightsFollowTheSavedScript` | Thailand plane 2571 changes terrain groups 5 and 1 and lights 4 and 3. Check merged collision and lights after loading before and after the change, streaming away and back, and loading a legacy slot. |
| `StreamReal.NorsehubGemPickupAndCheckpoint` | Approach and collect 2388 or 2398 from a placed starting pose. Compare live saves during reach and carry, stow, notifications to the corresponding arm, checkpoint 2082, death and manual load. |
| `StreamReal.PoleRemovalAndMarkupSurviveLiveSave` | The pan's callback switches markup 475. Check the removal of pole 2967 from hole 2969 across a live load and the animation's release event. |
| `StreamReal.InsertedPoleAttachmentSurvivesSaveAndClimb` | Mounted poles 2967 in 2969 and 4823 in 4824. Start attached, save and reload during the hang and again 20 ticks into the climb. Compared grip identity, position, animation and clip time for 12 and 145 ticks against uninterrupted play. Both placements passed. |
| `StreamReal.CalendarWalkAndInsertionSurviveLiveSave` | Load during alignment and during the hosted animation for 6498 into 6506. Assert the socket stays empty until the same event tick and compare clip time, feet position and yaw. |
| `StreamReal.DeathRestoresTheCheckpointSave` | Use the chapel switch after the plate callback. Compare the pillar, ammunition, health, inventory and clock after a death, a pause-menu load, an F5 load and a reward refresh at 4738. |
| `ChaptersReal.CroftManorEndingRunsBothCinematics` | The preload and plane fixture releases from the Manor at tick 206 with synchronous movie callbacks. A live save at tick 90 releases on the same tick without replaying the movies. The destination takes its own checkpoint on its next tick. |
| `Save.TreasureHuntArchiveSurvivesNewGameAndInterruptedWrites` | Retain the ending across autosave rotation, reject reward loss from an older slot, recover damaged primary files and keep a good backup across the next write. |

### Bedroom door

`StreamReal.BedroomGrappleHingeSaveLoad` loads into a new world at four
offsets from the first pull input (−1, +8, +20 and +28 ticks) on each
of [three approaches](REVERSE_ENGINEERING.md#repeating-the-pull-measurements).
The twelve loads restored Jolt state and produced the same serialized
objects as uninterrupted play 140 ticks after the input. This exercises
live save snapshots, including a sleeping anchor and a falling leaf.
Death and a return to the last checkpoint are separate tests.

The optional tenth element of a saved single-axis joint is the remaining
sleep countdown. Older records start awake. During a panel knock the
Jolt snapshot also needs the clearance origin for each affected body.
The version 2 header stores these origins. Other snapshots keep version 1.

## Streaming and scripted checkpoints

### Handles and pending rooms

On loading an older save, `applyState` derives removal of a portable from its
restored graph state. A false visibility flag in an old save used to show the loose
valve over the socket's own handle. The old insertion pairs and disc states stay
intact. `ProgressionReal.EyeKeySwimAlignmentAndAnimationEvents` covers the transfer.

The streaming worker may prepare one room beyond the loaded neighbours. This
room stays out of `runtime.stream.loaded`, `runtime.stream.pending`, script dispatch
and collision. Crossing the portal promotes the prepared work to the normal
request. The original join deadline still applies. See
`Stream.PrepareBeyondPortalWithoutJoiningOrSavingIt` and
`Stream.SaveBeforeNeighbourJoinsPreservesFrameAndDeadline`.

### Mounted parts and loose items

Each active mechanism saves `objects.uber[uid].hiddenGroups` in section order.
A zero persists even if the entry action of an earlier state hid a group.
The loader checks the array length and each unsigned 32-bit value before applying it.
For older saves, it reads the initial assignment, the insertion record when still
occupied, and the last entered state's assignment. During a transition the source
state is the last one entered. Older saves lack a complete history of previous
assignments, so this reconstruction needs separate checks on other mechanisms.

`StreamReal.CalendarWalkAndInsertionSurviveLiveSave` checks a live save during
approach, during insertion, the exact handoff tick, legacy visibility and malformed
masks. `ch13_ballcourt_calendar_solve` checks the stowed pickup, the headless
statue, the mounted head and the reload with the rings separated. Both calendar
routes use an explicit level fixture between the pickup and calendar rooms.

### Pool crossing

The pool crossing establishes an origin of (−20475.40625, −2872.170898, 12591.376953) for
`l4_ragnarok_room`. Previously the camera target jumped from 433.53 to 24,386.34 units from Lara on load.
The player had been rebased while the camera and physics still used the previous frame. A new live save or
checkpoint records `runtime.stream`. Existing slots without this field load at the zero origin.
`save.restored` compares full per-object mechanism records, including parked objects from unloaded rooms.
Ordinary frame hashes are unchanged.

### Serpent gate before the first tick

Four live saves from the Manor and sea route exposed a one-tick gap. Immediately
after `save::apply` the dynamic collision list was empty. A normal tick generated
all three parts of gate 743. `World::rebuildRestoredObjects` now rebuilds them
at load. The ray starts at (36902, −31653, −38375) in the yacht frame and runs
1700 units toward −Y. The following results hold at load and after one idle tick.

| Saved tick | Section 2 | Dynamic bodies | First hit |
|---:|---:|---:|---|
| 34750 | 0 | 29 | 743 |
| 36577 | 4 | 31 | 743 |
| 37519 | −1 | 31 | Clear |
| 38528 | 5 | 32 | Clear |

The last of these four saves is beyond the door at checkpoint 633. The ray comparison is a
loaded-world probe. The separate `ch02_serpent_door` scenario restores one
weight, two weights and the open gate through player save and load inputs.

### Motorcycle and hinge restore order

In `l4_trailstart` the stored rider changes during the first tick after a death. Applying Jolt's recording
after the mount created a constraint mismatch at 5486. Applying it after the dismount lost 19 bodies
at 5485, including the motorcycle, terrain and proxies. In both cases Jolt discarded the state for the
entire scene, even though the number of hinges looked correct. The engine now rebuilds the recorded
motorcycle and player proxy, restores Jolt, then applies this tick's riding changes. The regression
checks the return value of `PhysicsSystem::RestoreState` through `Scene::lastRestoreApplied()`.

### Croft Manor

**Two visits, one save history.** In [Stella's PC saves](https://tombraiders.net/stella/savegame/TR8saves.html),
the type-4 PCUD records for wall switch 4525, door 4520, ring 4526 and
health pack 4364 are byte-identical from Avalon 1 through Remnants 1
and Manor 1–4 (checkpoint 4598 in the secret chamber). At Manor 5,
checkpoint 4453, the bedroom has reset, but main-hall object 4106
has not. At Manor 6, checkpoint 4083, the player has used the four
objects again. The values below are record observations, not a decoded
animation-state enum. `0x5BB653` → `0x5BB66F` identifies the intro
by the word at record offset 0x14.

| PC record | Through 4598 | At 4453 | At 4083 |
|---|---:|---:|---:|
| 4525, DWORD +0x20 | `0x20003` | `1` | `0x20003` |
| 4520, DWORD +0x20 | `0xb0002` | `0` | `0xb0002` |
| 4526, bytes | 688 | 704 | 688 |
| 4364, bytes | 292 | 268 | 292 |

Use the [room dispatchers](REVERSE_ENGINEERING.md#why-the-burning-rooms-reset-a-second-time)
as the boundary. A direct crypt start with no prologue history cannot
catch a second-visit failure.

`ch11_crypt_to_chapel` starts at the ordinary chapter spawn. All 127 checks passed in 19 steps
and 7,858 simulation ticks with KWin, Vulkan and ray tracing. Interact kicks urns 4305 and 4306 and collects
their newly spawned pickups, rewards 80 and 79. After the pillar, perch, tunnel and checkpoint 4303,
volume 4890 invokes 4850 vt62. Generators 4846–4848 produce bats, 4849 stays disabled. The live save
at 4735 preserves both urns, both rewards and all three actors. On reloading, Lara descends to
beam 1028 and reaches the high ledge. Fighting spiders 4879 and 4880 leaves treasure 4754
accessible. Traversing and swinging from pole 1078 leads to treasure 4753. The fourth pickup
raises the running total to four. Lara then jumps back to 1078, traverses and swings in the opposite
direction, lands on the original high ledge and jumps back to beam 1028. Three drops put her on the
chapel floor. After the spider attack she breaks urn 4749 on the right side, picks up its spawned
object 536875661 and reaches five treasures. Each of the five standing pickups plays `hosted:2409`
and posts the collection event after 32 simulation ticks. This run skips movie playback.

An additional headless input experiment crossed scaffold beams 1031, 1032 and 1075,
reached first aid 4756 and traversed bars 4745, 4746 and 4747 to the far gallery.
Their model items are `@4745/100`, `@4746/100` and `@4747/100`. The two upper bars share
markup ID 1078. A test checking that ID alone could pass after skipping a bar.
`GameReal.ChapelUpperBeamFromScaffoldCornerAndSide` and
`GameReal.ChapelPoleTopPicksFirstOfTwoBarsWithSameId` cover the two transfers in isolation.
The extended input experiment used a separate process snapshot for the bar sequence.
Its full in-game replay, second scaffold reload and original Windows comparison remain open.

During a save on the corridor's removable pole, `World::markupOwner` used to find no owner.
The model table excludes portables because the attachment marker determines their grip line.
The save now names that line as item 0 of the inserted object. On a stream rebuild or live
load, `World::poseInserted(true)` reconstructs the grip before resolving Lara's attachment.
This pass leaves the loaded joint, weight and body transform unchanged. Removing the pole
still disables the line. Older saves with no recorded grip cannot reconstruct it by UID.

Saving a bat as a float in the chapel's local coordinates moved its world position by 0.00048828125
on reload. The comparison now passes without a tolerance. `AiReal.ChapelBatRetainsExactFractionalStreamPosition`
checks the position and AI goals across a stream-out, disk-format round trip and stream-in. The native
slot stores local coordinates with a double-precision subtraction and the original stream offset. Old
slots still load with their local positions. The runtime retains the original world position until
the room actually changes frame.

The [PC study route](https://tombraiders.net/stella/walks/TR8walk/10manor.html) places the tape after the
stair hall. In the supplied scripts volume 4669 preloads 4654. Plane 4666 starts vt57, 62, 58 and 60.
Script 12371 vt60 word 68 activates checkpoint 4622 after granting the right gauntlet. A trace of the older
4699 fixture still reported 4621 on tick 231 and 4622 on tick 232. Holding the old checkpoint beyond the
release had been an incorrect test expectation. The extended fixture checks both sides of the transition.
Video is skipped while callbacks run. In 0.77.0 both panther thralls reached their
starting positions, but the loaded hall interfered with [navigation](REVERSE_ENGINEERING.md#study-navigation-layers).
The new `ch11_study_gauntlet` run started them at Z 157.824. It saved during
4685's `jump_down_inair_static`, waited for the landing at −1139.892, then
reloaded into that clip at 256.042. After the restore 4685 reached the intermediate
platform again while 4684 played `jump_across_inair_static`. Both reached the
lower floor at −1881.396 and −1850.069. Actor 4684 began pursuit. This is a
live save. It does not establish a checkpoint restart in midair.

### Southern Mexico pool

The dry placement sweep cannot supply the missing water and hammer history. In `l4_pool`, serpent handlers
5612 and 5613 call `watervolumebase` function 1 on volume 5608. Their vt56 sequence takes the surface
from 2022.5 to 950 and then 400. Their vt55 sequence in reverse order raises it through 950 to 2022.
Checkpoint 5507 is available at the low level. Handler 5606 vt55 removes the lethal falling stream at 5628.
The manual checkpoint fixture restores 5498, 5499, 5500, 5501, 5503, 5504 and 5507 at the low surface.

The former proximity test could activate 5506 while its support was absent. Checkpoint script 13991
consults sticky value 12543 on startup. Hammer 5620 event 2 enables the checkpoint and event 1 disables it
through `instance` function 16. The proximity test now honors that state. This fixture isolates callbacks
and checkpoint placement. The separate [pool input run](../../tests/selftests/ch14_pool_entry.json)
winds the screw back up, puts the rune pillar in place, reaches the hammer, collects relic
5496 and returns to the upper walkway. The subsequent climb uses the rising pool, not a
reset to a dry room.

Animation 5593 vt54 starts clip 7, waits two seconds and launches clip 0. On the supplied Windows binary,
`animated` function 0 at `0x7968C0` creates a sequence through `0x4ADA50`. Startup calls `0x4ABB10`.
Polling goes through `0x4A46C0` and `0x5B1FE0` to the channel completion flag. The VM saves whether the
native call has already started. On restore it waits for completion or replacement. Handler vt55 can
replace clip 0 with clip 5 without the waiting call launching clip 0 again.

### Arctic relic and final supports

Starting from the earned ship arrival, two deaths at relic 8936 (running off
and dropping) restored checkpoint 8940 with the relic, 36 treasures, five
kits and 1,166.667 health. Live reload kept the actual 1,021.278 health in
the alcove. Both continued to 8884. The 68 checks include the distinction
between respawn health and current health.

Both 8362 → 8364 → 8363 (579 checks) and 8362 → 8363 → 8364 (589) reached
monastery checkpoint 8138. The second break fired 8297 → 8262, the last
8298 → 8263. Striking a broken mount did not fire it twice. After death,
checkpoint 8155 restored an intact 8363 (63 checks). These are simulation
runs, not a comparison of the two ending movies.

### Arctic Sea generator shutdown

The Yggdrasil fixture also covers leaving the encounter. Manager 8451 receives vt69 and vt70 in
order. Saving between queueing the calls and processing them used to lose both. Saving immediately
after a load could also substitute a partially rebuilt Jolt scene with zero constraints for the
original six. `ScriptRuntime.OrderedNextTickCallsRoundTripOnce` checks the call order and arguments.
`StreamReal.YggdrasilBirthAndDeathMessagesSurviveReload` compares the pending physics bytes, checks
that Jolt accepts the recording and confirms all four children leave without posting another death.
It repeats the check with a save after the removal request.

## Treasure Hunt

`ChaptersReal.EndgameSaveAndRevisit` continues with the archive earned at the
ending. In the Manor, breaking jar 4305 and taking reward 80 changes the count
from 17 to 18. It writes the 4302 autosave once. Both leaving and revisiting,
and reading the archive in a fresh world, retain the pickup. A separate
recording reached it at tick 121117. The PC reward bit changes between the
first two Manor saves (`0x5DB6CA`, `0x5DB6D7`, checkpoint request `0x5DB86A`).
This proves a missed pickup, not a complete second playthrough.

A separate six-destination run started with 17 treasures. It kept 794 at the
Mediterranean gate, 536875217 in the Manor, 536877529 in Mexico, 536878337
in Jan Mayen, 9198 in the Arctic and 3840 in Thailand through archive saves,
restarts and return visits (23/179, 0/6 relics). The final pickup previously
vanished on restart: in a Thai hunt the deck marker 3835 has not been born.
The port saves the reward against the level start without activating that
marker. PC `0x5C23B0` skips dormant markers and `0x5DB6D7` records the reward
before the checkpoint request; a PC disk write without a marker is unverified.

Returning to the solved Mediterranean gate keeps the three disc masks at
`2a 5c 74`. The retired startup script no longer overwrites the turn counts.
PC `0x5B5740` retires the instance, `0x5BC6A2` saves that fact and `0x5BCC30`
checks it before introduction. This prevents a new reset, not recovery of
turns already overwritten by an older build.

The PC reads the reward bit and translates it into a checkpoint request at
`0x5DB6A0`; `0x788A70` handles the two save targets. Native recovery now also
examines rotated autosaves for progress, without making a synthetic union of
different branches. `Save.TreasureHuntRecoversRewardCheckpointFromRotatedAutosave`
uses real reward identifiers and simulated revisit rooms. A replay of the ending
followed by natural collection of every missed item is still required.

**Menu replay.** Two ordinary ending runs supplied the finished profile
and the checkpoint archive respectively. The archive belonged to the
17-treasure run, not the later 18-treasure run with the relic. Each replay
used a fresh copy of these files, entered Treasure Hunt from the menu and
selected a destination on the PDA. All six selections loaded the units in
the table below, with Treasure Hunt active, 17 treasures and zero relics.
The distinct counters also check that a different ending's relic was not
silently added. This tests the menu and save boundary, not a single
uninterrupted campaign or acquisition of every remaining treasure.

The ending archive retained an opaque script wipe `[1,1,0]`. Before the
fix, the HUD and saves worked but all six worlds appeared black. In the
repeat run the rendered scenes were visible at 1000, 3835, 4302, 5486,
7369 and 9094. The new quicksave **and** its nested checkpoint each
contained `[0,0,0]` at every stop. This checks recovery after the final
wipe, not just successful PDA navigation.

### Leaving the motorcycle on the lower road

`ch16_spiral_recovery` enters on bike 7229, opens the tunnel, saves after
collecting the medicine and first treasure, reloads and drives past the first
thrall. Leave the bike on the next bank and jump inward. After the fatal fall
checkpoint 7403 must put the bike at marker 7404, not down on the abandoned
bank. The check remounts it and rides past the thrall again. It requires one
death relocation, no jump to the bike, and no lost or duplicated treasure.
This covers the upper road in story mode, not a Treasure Hunt death.

### Dismount input across a save

The on-foot interact action is masked while riding. A live save now tracks the
raw motorcycle button separately, as well as rider roll. Holding the button
across a live load must not dismount twice. Releasing it before saving must
leave the first new press usable. Older trackers and checkpoint restores
lack a reliable saved edge, so they consume a button already held on entry.
`ChaptersReal.TreasureHuntEntriesFromPda` exercises the Mexico and Jan Mayen
starts. A chapter entry is not evidence for respawning beyond every timed ramp.


`g_pda.drm` script 3364 vt 17 names six destinations. `ChaptersReal.TreasureHuntEntriesFromPda` checks the
list against the authored program. `ChaptersReal.EndgameSaveAndRevisit` exercises the ending callback, loads
the committed slot and opens all six entries. It checks the spawners in Mexico and Jan Mayen through their
actual trigger and uber-object programs. The level-entry setup is a fixture. Walking, Interact, mounting and
the seat handoff use ordinary simulation input from the actual spawn.

| Location | Entry unit | Revisit mechanism |
|---|---|---|
| Mediterranean Sea | `l1_seatop` | First destination from the completed campaign |
| Coastal Thailand | `l2_cliffclimb` | Direct location entry |
| Croft Manor | `l3_caverns_start` | Direct location entry |
| Southern Mexico | `l4_trailstart` | Volume 6700 calls 6699 vt 55. Spawner 657 births motorcycle 658. |
| Jan Mayen Island | `l5_valgrind_tunnel` | Volume 7402 calls 6715 vt 55. The same action creates a rideable replacement. |
| Arctic Sea | `l7_arctic_sea` | Direct location entry |

The archive lives in `treasure-hunt/checkpoint.ousave` under the native save directory. It is independent
of the ordinary autosave. A saved ending and an in-progress hunt retain world state, including previously
collected reward IDs. An older branch missing previously archived rewards cannot replace that archive.

### Where Arctic Treasure Hunt ends

The passage into the final area closes **after** the last collectible. In the
story, the same walk reaches 8884. On a revisit the wall is intentional. The
[PC reward guide](https://tombraiders.net/stella/walks/TR8walk/rewards.html)
excludes the finale. The level data places all nine rewards 197–205 on the
near side, including the jar with reward 202. The rooms beyond contain health
packs, not treasures or relics. `ChaptersReal.EndgameSaveAndRevisit` checks
collision across the width of the exit in both modes using an isolated room.

Two saved-game checks used the real bridge with all four stones still in
their sockets. Neither moved the wheel, rewrote a reward or skipped a room.

* **Missed relic:** from the PDA save at 9094 with 17 treasures and no relic,
  swim through 9170 and 8939 to 8940, collect jar reward 201, light all four
  runes, take relic 205 and swing back. A separate process read the archive
  at 8940 with 18 treasures and one relic. Both IDs survived travel to 1000
  and back to 9094.
* **Missed jar:** leave 202 intact on the way to the ending at 8138. Return
  from the Mediterranean, swim through the solved bridge and break jar 8925.
  The 18-step simulation passed 130 checks in 15,806 ticks. Reload and change
  locations twice. Exactly one ID was new: 536879837. The relic was retained.

The missed-relic branch also passed in `ou-game` with cinematics enabled,
loading the unmodified post-ending PDA save: 40 steps, 300 checks, 29,100
ticks, simulation `2a999b4f1a71cc10`. The normal campaign removes the wall
on the second level tick. Testing only the first tick sees it in both modes.

### First pool drain after a fall

Missing the grip at 1290 killed Lara. Checkpoint 5505 restored a full pool.
Closing 5612 again made the [upper shield route](https://tombraiders.net/stella/walks/TR8walk/details/midgard16.html)
possible: pull 5620 from the upper walkway, jump to the rim, then save the
grip at 1255 on contact. The rim cost 480 health. Pole 1291 closed 5613
and left water 5608 at −2,466.464. The alternate path went from 5497 to
5503 without 5501. The 18-step simulation from an earned save passed 86
checks in 5,903 ticks. It collected no rewards.

## Jaguar Head Temple gate

`StreamReal.WindowLeverDropAcrossLoad` and `StreamReal.WindowLeverJumpAcrossLoad`
reload 14 positions in the two sill fixtures. The tests compare gate position and
speed on every subsequent tick. Post 6695 receives one return command on tick
712 after a drop or 736 after a jump. Reloading after that command must never
issue it again.

Six snapshots catch Lara in flight without a previous checkpoint. A manual load
then uses the unit start for Lara and preserves the moving mechanism. The other
eight snapshots compare the continued simulation hash. The separate
[pickup replay](../../tests/selftests/ch12_window_to_jaguar_head.json) checks
that the interaction stows item 6604 and triggers checkpoint 6621. Loading
that checkpoint and returning to the road still need continuous coverage.

## Xibalba return gate

After solving the four houses, leaving the council room used to discard its
local completion flag (10130). The doors and thrones could look solved, yet
the return trigger would not open gate 5702. The flag now survives unloading
the room, saving and restoring the checkpoint. `ScriptRealData.TraproomsExitSurvivesUnitEvictionAndRewind`
checks the state. The uninterrupted Manor and Mexico runs both rode through
the gate to the snow without repeating the plates.

An older save can lack the flag in **both** copies. From the cave side, park
the bike on the south plate, dismount, clear the spiders and stand on the
north plate. Walk west past the ramp lip and back. Wait four seconds before
remounting. This opened 5702 and reached checkpoint 6022 in a recovered save
(21 checks, no teleport). The original reveal did not replay.

## Running the checks

Set `OU_GAME_DIR` to the read-only imported data tree and use an isolated XDG data directory. Run these
commands from a configured build directory. Check skipped tests as well as failures.

```sh
./ou_save_tests --gtest_output=json:save.json
./ou_progress_tests --gtest_output=json:progress.json
./ou_script_tests --gtest_output=json:script.json
./ou_ai_tests --gtest_output=json:ai.json
```

The remaining evidence includes real campaign activations for every exceptional placement, the complete
Treasure Hunt route, all alternative puzzle orders, and Windows comparisons of the restore timing and media.
The script fixtures intentionally place Lara or call specific handlers to isolate a save boundary. They
cannot substitute for those runs.
