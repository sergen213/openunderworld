# Puzzle physics and timing

The native world steps at 60 Hz (`game::kTickSeconds`). A render frame may contain zero, one or
several simulation ticks. The grade of a replay depends on its observed states and its starting point.
See the [run ledger](TEST_RESULTS.md) for measured presentation rates and the
[PC readings](REVERSE_ENGINEERING.md) for original time units.

## A hanging load without a scale pan

At the first serpent, the weight of Lara on pole 1291 must rotate jaw
5612. PC `0x6EC510` → `0x5D37C0` sends the load at the point of attachment
(message `0x2B`). The joint response, not entry into hint volume 5586,
triggers the drain. Crossing −5° sends `5612:56`, followed by `5561:62`
and `5561:63`. The jaw reaches −20° (−0.3491 radians) and stays there after
release. The same load must not turn an unrelated static pole.

The [pool approach](../../tests/selftests/ch14_pool_entry.json) checks the
angle and samples `water.5608.height` away from Lara. Surface Z moved from
2661.536 through 1919.036 to −728.464. The intermediate sample must still
be in motion; a direct jump to the bottom fails. It remains drained when
Lara swings back to the rocks and climbs to ledge 1250. Missing, disabled
or unloaded water is not a height of zero. This room start is not evidence
for riding here from the throne room.

## Saved mechanism poses

For the Avalon gate, the minimum measured radius of a visible **vertex** on
the centre wheel rises from 0.3 when closed to 669.8 when open. Both outer
wheels finish at least 921.1 units from the axis on both recorded solutions.
These are geometry checks, not a collision radius. The [swim through the opening](TEST_RESULTS.md#solved-eye-opening)
tests clearance separately.

In the throne room, parking the motorcycle holds 5718 down while Lara steps
on 5717. Seal 5719 changes the active terrain. The prepared collision query
must switch with it: the test ray hits Z 4422, then 3591 when open, and 4422
again on restoration (`PhysicsReal.TraproomsTerrainSwitchRetiresPreparedSeal`).
`ProgressionReal.TraproomsParkedBikePlates` checks the parked load. Riding
under the opened seal reaches checkpoint 5792 without a position override.

These [PC save pairs](REVERSE_ENGINEERING.md#reading-a-retail-checkpoint-without-launching-the-game)
measure the travel between two recorded states. Offsets are decimal, first slot → second.
For a quaternion pair use `2 acos(abs(dot(normalize(a), normalize(b))))`. Compare the
shortest rotation, **not** the signed stroke of a joint after several turns. For example,
the native west centre reads −4.726 radians at the stop, not a rotation of −4.726 degrees.

| Mechanism | Windows slots | ID, section offset | Windows change | Native input change |
|---|---|---|---:|---:|
| East centre and outer | Xibalba 2 → 3 | 5477, 464 and 1104 | 90.70° and 151.66° | 89.18° and 150.77° |
| West centre and outer | Xibalba 10 → Midgard 1 | 6506, 464 → 469 and 1104 → 1109 | 86.28° and 150.21° | 89.21° and 150.79° |
| West lift | Same | 6506, 144 → 149 | +362.71 Z | +360.30 Z |
| Screw down | Midgard 13 → Land 1 | 5611, 119 | −355.73 Z | −357.11 Z |
| Screw up | Land 1 → 3 | 5611, 119 | +354.73 Z | +352.78 Z |
| Upper jaw down and up | Midgard 10 → 13; Land 1 → 3 | 5612, 84 | 21.14° and 21.18° | 20° and 20° |
| Lower jaw down | Midgard 10 → 14 | 5613, 96 | 21.23° | 20° |

The east turns persist through Xibalba 9. The west lift changes by less than
0.01 between Midgard 1 and 2. Both native calendars send the successful alignment
calls and the bike crosses the opening. These are endpoint comparisons, not matching
trajectories. Joint limits, compliance, initial rotation and settling time can all
affect the result. Do not change the travel limits to force a match to one save.

## Crusher clearance and the return climb

The mounted grapple shifts the ring block between the closing jaws. Holding
the cable until the block actually clears the jaws matters: 9.6 seconds left
5884 at Y −19980.45 instead of past −18700. The updated recording allows
36 seconds for the pull. With the block in the gap, jaw 5889 stops at 233.27.
Releasing it permits full closure and reopening. The two-jaw clearance check
uses the current block position; it must not freeze the entire oscillator.
After a stalled save the next 552 ticks matched uninterrupted play on both a
same-world load and a fresh-world load. Two unrelated empty thrones differed
before the first tick and agreed on it.

The native climb search used to add a distance penalty to a negative miss
before discarding it. At distances over 10,000 this could turn a miss into
a catch across the hall. `Climb.cpp` rejects the miss first. The measured
catches include 1303 → 1318 (29.98 original frames) and 1322 → 1333
(18.46), rather than the distant wall. On the way in, the rebound from
the lower pole's wall to 6015 uses the original pole result when a ledge is
not available. `0x725354` reads `+0x5D0`; `0x70FE22` runs the search. The
upper pole is a known type-6 hit at 12.19 original frames.

## Counterweights and turning shafts

The empty scripted carriers in `l5_valaskjalf` need their looping animation on
introduction. PC `0x6B4B10`, `0x6A573F`, `0x6A5867` distinguish introduction,
clip and loop. Across the 82 units the matching graphs occur on 6950, 6952 and
rollers 6963–6966 and 6968–6971. On the band of 6953 Lara rides from Z −42837
to −40309. The authored shaft hinges 6982–6984 drive the pole markup at 25°/s;
6984 stays jammed until the release callback. See `ValaskjalfBandedCounterweightsTravel`
and `ValaskjalfGearShaftsRespectTheJam`. The input run reaches the overhead
chain, bars and second hammer.

The next gear (6985) has power even while stopped. Its moving mesh must hit
the push block (6973), not overlap it or collide with a second, stationary
copy of itself. In `ValaskjalfPullBlockFreesTheGear` it stops near 1.41°,
stays blocked across a restore and passes 45° after the pull. In the chapter
run, moving the block about 2,228 units released the hammer, paired weight,
shaft and chains at tick 87,141. A missed grip did not release them.

### Jan Mayen: comparing the PC saves

The four glyphs (7312–7315) finish inside the two-degree window in both games.
Their signed PC errors are +0.56°, −1.98°, −1.64° and +1.22°. The chapter
recording finishes at −1.83°, +1.83°, −1.83° and +1.83°. The two leaves of
7334 travel 665.59 and 665.64 units in Valhalla 1 → 2, against 663.72 on
both sides in the recording. Checkpoint 7321 alone cannot prove a release:
Gate 7 and Valhalla 1 both use it, but section states change from `[0,0,0]`
to `[0,0,-1]` and later `[3,1,1]`.

In Valhalla 9 → 11 the block moves 2,241.08 units along Y. Shaft 6984 changes
from motor with zero travel (`0x22`) to motor alone (`0x02`); gear 6985 stays
powered. Both games use motor settings of 25°/s and 40°/s respectively, with
bounds of 500,000 and 50,000. The stopped gear is at 1.35° on PC and reaches
1.41° on Linux. These are snapshots, not a measurement of rotation speed.
Read the rigid section at `0x6B94F7` and joint fields at `0x69B973`;
`0x4D34D4` and `0x4D34EA` write the section state words.

## Moving objects after death or re-entry

- **Changed body order on a load.** In the Thailand → Manor handoff
  a new joint took an ID reserved for an older collider before that
  collider was rebuilt. Retiring the proxy later freed a body still in
  use. The memory check traced the removal to `Scene::setColliders`.
  `Physics.NewJointCannotStealReservedBodyOnRestore` changes the topology,
  removes the new joint and checks that the restored slider still works.
  A chapter save taken before the new player unit exists must not include
  the preceding level's physics cache. The older save reached the study
  through six reloads without the invalid access; this does not turn its
  already mismatched scene into a bit-identical recording.

- **Dead carrier.** On the swim from treasure 19 to switch 498, scripted death
  of tentacle 496 must remove its contact, not just its mesh. In the failing
  approach, a swimmer near (33421, −51698) inherited roughly −120 vertical
  units per tick from the descending section and passed through the pool floor.
  The same saved approach now reaches the wading animation and operates 498.
  A visibility change alone is not evidence that a surface should disappear.
- **Relocated joints.** The trip to the tomb unloads the Kraken room. The
  returning room has a different origin. The wall grapple (326) and the left
  gear (36) used the original pivots until a load rebuilt them, so on the next
  tick their colliders no longer matched the uninterrupted run. Compare both
  the body state and the section joints after the first physics step, not just
  the inventory and checkpoint. See [save checks](CHECKPOINT_VALIDATION.md).
- **Vehicle surfaces.** A mask-zero cover over the spike pits at 6126 stopped
  the bike even though the PC class-11 query excludes it. The next curtain,
  at the temple dismount, has mask 3 and remains a barrier to the motorcycle.
  The on-foot test is a separate question.

## Ground contact before and after a mechanism moves

- **Staircase 6045.** Lowering the column rotates two leaves about fixed pivots.
  A translation-only test picks the column rather than the slopes. PC box flags
  `0x1310` take the slide branch (`0x5DD356` → `0x5D3AF0`, mask `0xA00`).
  Both 30° slopes carry Lara downhill. The gate test tracks the supporting
  collision part and foot height to the ground, not her height over the pivot
  after she has slid off. A misplaced collision box or a fall through either
  leaf still fails the check.
- **Jaw 5612.** Directly below the chin the water is lethal and there is no
  floor. Jump while already suspended releases the hook. Starting instead on
  the stone lip distinguishes a grounded pull from the load after takeoff.
  Check the drain while grounded, wait for control, jump forward, then check
  the return of the joint, rising liquid and sustained swing.

## Streamed anchors and wall contact

- **First pull.** `0x72D720` tests the attached state, including a clear
  `0x400` flag and rope length above 395.07. T1438 has no fixed settling
  delay. In the room control a single hold peaks at 14.90, then returns to
  rest without releasing. Restoring a save during the first of two quick
  strokes preserves the release and plate ticks below.
- **Serpent 751.** A zero-origin room test cannot catch applying a world pivot to a
  room-local attachment. In `World::liveGrapple` (`src/game/Combat.cpp`) move the
  world-space sight point. In the streamed recording at the first pull and 34 ticks
  later the anchor descends 18.21 units, versus about 17.5 on PC. The rail reaches
  20.58; the two strokes release it after 49 ticks and plate 752 signals after 123.
  The first Interact press follows Grapple by 15 ticks here, versus 112 on PC.
  In the isolated checkpoint 673 room, changing only that interval from 15 to
  112 moves release and plate depression from +49/+123 to the PC's +48/+122.
  At +46 the rail reaches 31.55 with the short wait and 31.76 with the long
  wait, on opposite sides of the 31.6056 limit. The offset begins in the
  rail travel, not in dispatch. The old counterweight path attached at the
  sight point instead of the ring surface. Applying the hook sphere sweep
  (`0x6C8434` → `0x6A35E0`) reduced settled rope length from 2047.45 to
  1949.35 versus 1947.05 on PC. Both release and plate timings above held.
  See the [PC measurements](REVERSE_ENGINEERING.md#gog-pc-pull-recordings).
- **Arctic post 8160.** At the lip, the pivot can be farther from the plane of
  Lara's hands (1635) than the available rope (1557). No point satisfies both
  constraints. The old tangent iteration could move her 1443 units in one tick.
  `ropeOnWall` (`src/game/Grapple.cpp`) keeps the contact in that case and projects
  to the plane/sphere intersection when there is one. Check both
  `Game.RappelContactDoesNotLaunchPastAnUnreachablePivot` and the descent in
  `ch21_platform_ride`. The point test alone cannot establish a safe dismount.
- **Ship ladder 234.** The first valve wall is a hand-to-rail transfer, not a jump
  at the ladder's feet. Check both directions from 228, the settle clip, contact
  height and the subsequent rung movement. Zword: `0x70F300`, `0x5D57A0`
  (rail segment), `0x74DCD0` (hand alignment). See `src/game/Player.cpp` and
  `src/game/Climb.cpp`.

## Moving the belt pillar into the hollow

The [PC anchor measurement](REVERSE_ENGINEERING.md#land-of-the-dead-rune-pillar-5610)
uses the same reference point as the joint. From the chapter 12 start the
native pillar reached +1,424.867 Y and −77.891 Z. It crossed the drop watch,
stayed in the hollow, supported the return jump and allowed the exit to Jan
Mayen. Jolt keeps orientation fixed. The PC solver builds three angular
correction rows (`0x4EEE50` → `0x4E5C10`), but the saved body still tilts.
The vertical difference and residual tilt remain unmatched.

* **Interrupted push:** release at 3.05 seconds. The pillar stopped at
  Y 716.141, Z −9.045, with prompt 5610 still available. Reface the pillar,
  grip and push for 2.8 seconds. It settled at Y 1,424.828, Z −77.586 with no
  damage. This is a simulation branch from an earned pool save.
* **Through route:** stay centred and hold until it sinks instead of relying on
  momentum after release. The previous recording sometimes stopped at Y 692.75.
  The full ride passed 486 steps and 2,330 checks in 218,873 ticks, including
  the second crossing on the pillar and exit through the key gate.

## Pool and shutter contacts

- **Reward shelf.** On a jump out of the water near the west shelf, the
  root could stop below the top as the lower hemisphere hit the edge.
  Bound the down probe by the radius of that hemisphere even when the clip
  offset lowers its centre. The movement and chart probes must agree.
  `GameReal.KrakenPoolJumpLandsOnRewardShelf` requires the landing on
  the shelf around local Z −948, not just a jump animation. The extent
  is inferred from the contact; PC `0x71B910` is not a numerical match.
- **Detector.** After the dive and before treasure 16, a non-attacker
  sphere used to take 400 health. See the [original pair tests](REVERSE_ENGINEERING.md#what-the-kraken-explosion-volumes-detect).
  The player must still take damage from an active crusher, flame or roller.
- **Tomb door.** Both weights have to make it through 223. With the same
  closing-door timing a standing capsule took 100 damage during the roll.
  Hazard overlap now uses the movement capsule (height 260 during the
  roll instead of 489.2). Check the weight positions, Lara on the other
  side and `step.health_lost = 0`; invulnerability would not prove clearance.

## Valhalla: fixed lever and inserted pole

The two timed doors have different grips. At the fixed wall lever (7188)
Lara previously caught the grip but the slider stayed at zero. The grip
rides a vertical motor and the frame watches its travel. Her weight now
takes the slider past −474 (observed −553.1) and the treasure door 7187
opens. Unlike pole socket 7189, this does not require an inserted item.

In the PC executable the attachment load goes through `0x6EC510`
(call `0x6EC5FA`); the portable attachment uses `0x6B5890`
(call `0x6B5FA8`). The motor and watch filter is a native approximation.
From the same earned court save, separate rides reached the treasure
door in 12.13 of 15 seconds and the relic door in 37.17 of 37.5 seconds.
The return switches are 7192 and 7228. These are native times, not PC
measurements. See the [treasure](https://tombraiders.net/stella/walks/TR8walk/details/valhalla4.html)
and [relic](https://tombraiders.net/stella/walks/TR8walk/details/valhalla5.html) routes.

## Weight of an inserted pole

On PC the class-6 attachment constrains a separate body to the marker
(`tru.exe` `0x6C22A0` → `0x6B6440`). The 50 kg track is not the inserted
object. Pole 2665 weighs 180 kg. Poles 6503 and 7190 each weigh 90 kg.
The native constraint now includes the inserted mass, gravity and the
motor's impulse budget for that simulation tick. The additional 55 kg
during an actual hang and the initial unloaded position are estimates.
See `src/game/Objects.cpp`, `src/game/World.cpp` and the Jolt joint code.

In the map room the pole starts high. Leaving the upper watch interval
[1800, 2500] arms the script. Leaving [800, 2500] at the bottom opens
gate 2666. Reaching the first interval alone must not count.
`ProgressionReal.MaproomPoleCarriesLaraToFlushGate` checks that Lara rides
down, that restoring a save partway through the stroke reproduces the
result, and that the unloaded pole returns. The isolated script test is
`PuzzleScriptsReal.MaproomPoleOpensFlushGateOnlyPastTheLowerEdge`.
Neither starts at the bridge or swims through the opened exit. PC travel
time, the jump from the slabs and the continuous swim are still open.

### The closing gate in Xibalba

The class-6 slide on 6502 has stops at −400 and 0, with a return speed
of 70 units/s. The range around −600 in the script is a watch, not the
stroke. See the PC limit and motor reads at `0x6B698D`–`0x6B6ABD`.
In `ch13_ballcourt_pole_gate`, gate 6505 rises twice the distance the
lever drops. It is 800 up during the hang, 708 up by landing and 464 up
after the roll across the threshold. Lever and door are both back at 0
at checkpoint 6388. Walking slowly instead got Lara hit. The roll itself
has no damage or relocation. The two later position changes belong to
the calendar scene. The precise PC closing time remains unmeasured.

### Contact on a returning swing

On the west side of the Kraken pool, `ch04_kraken_swing` returns towards
the ring and touches the floor at (−1713, −4531, 4014). The swing must
land there, not pay out more rope, walk off and swing into the wall.
Transition T471 checks ground contact after eight chart frames. The
return direction is not a veto. `Game.ReturningSwingLandsInsteadOfPayingOutRopeOnFoot`
and `Game.RappelContactDoesNotLaunchPastAnUnreachablePivot` cover distinct
cases: a real floor landing and an unreachable wall constraint.

## What drives each mechanism

| Mechanism | Input to the native simulation | What would disprove the current interpretation |
|---|---|---|
| Rotating and sliding parts | `loadRigidJoints` reads each model's angular limits and motor bits at +0x34. PC `0x6B6440` distinguishes the low three limit bits from the next three motor bits. `Scene::setJoints` builds constraints for those records. | A second piece taking the first model's stops, drive or sounds. |
| Gears and linked arms | `0x4E17B0` and `0x4E1FF0` link two scalar joint coordinates. Jolt's hinge angle wraps. Keep the driver's turn count when applying a fractional ratio. Watchers may still compare wrapped angles. | A phase jump at ±π, movement during disconnection or a snap when re-engaged. |
| Loose bodies and plates | The character proxy moves with the capsule. Heavy bodies bear on plates through Jolt contacts. Kinematic loads contribute a weight impulse over the simulation interval. See `Scene::Impl::driveCharacter` and the collision filter in `src/physics/Physics.cpp`. | A nearby stationary object opening a gate without touching the pad, a second weight having no effect, or a plate sticking after unloading. |
| Hanging pans and cage | `World::makeUberSwing` uses marker axes and each body's bind frame. The cage collides with the suspended pan. The actuator reverses independently of the blocking contact. | A pan following an imposed angle through a cage, a discontinuity on restore, or a second activation when the cage clears. |
| Moving anchors | `Grapple.cpp` updates the moving endpoint, rope path and length. The swing uses the body mass of 55 and damping of 0.022 from the player tuning block. Its per-frame damping conversion is inferred. | A valid hook with no corresponding load or event, releases at a different length, or a moving endpoint that stays behind. |
| Breakable cover | The crate's script disables planner cover, then hides its geometry after the authored delay. Collision follows visibility for the hit-gated graph. | A projectile passing through during the delay, hitting invisible geometry after it, or a neighbour losing its cover. |

These observations do not measure every mass, material pair, damping constant or contact manifold.
In particular the player's load on a pan and the pendulum correction are still estimates.
Keep original tuning fields separate from live player fields at numerically equal offsets.

## Mounted pulls, plate surfaces and moving supports

On the PC, the mounted cable update calls wrap (`0x6C8863`) before length
(`0x6C886A`). Reach and pose use the bend nearest the player when present
(`0x6A4B74`, `0x748472`), not a straight line through the obstacle. The native
mounted path now uses routed length and turns toward that last pivot.
`Game.MountedGrappleFollowsTheBendThroughAStrokeAndRelease`
isolates a stroke, the bend and release. It does not measure the PC force at
each knot, or a moving obstacle entering a previously straight, stationary rope.

`Physics.PlateTracksChangesToItsContactSurface` checks the actual contact surface
after a bind transform changes or collision is disabled. The old shape must
not continue to carry the load. `Physics.RemovingOneOfTwoIdenticalPlatformsDoesNotLaunchItsLoad`
checks that removing a matching platform cannot donate its previous transform
to the surviving one. Both are Jolt subsystem checks, not chapter recordings.

## Bedroom rail and ring

The [three GOG pulls](REVERSE_ENGINEERING.md#repeating-the-pull-measurements)
exercise both directions of the hinge reaction. The measured anchor has
linear and angular sleep thresholds of 0.01 per game frame. The panel and
ring have thresholds of 1 and 0.03. The native hinge carries the hook as
a point mass. During the pull it keeps Jolt's solved momentum. Applying
the positional correction again advanced the slide by up to 1.30 extra
units after 12 ticks and released the door early on the long wait.

`StreamReal.BedroomGrappleHingeSaveLoad` checks the travel to within
0.4 units and the angle to within 0.05 radians at that sample. All three
watch crossings and release ticks matched. `ProgressionReal.PrologueRingDoorPulledOffByTheGrapple`
also checks that the detached panel clears the sill and comes to rest.
The detached leaf could brake on the lintel and remain 174 units above the
sill. `Physics.cpp` now distinguishes a supporting floor from overhead contact
by the **signed** normal on the knocked panel. In the sticking case it fell
935 units into the room and 65.8 below the sill. The PC sample was 1047 and 116
below. The final tumble and exact tip trajectory still differ. This is a
local interaction check, not proof of identical debris motion.

## Window lift in Southern Mexico

Leaving 6696 while attached to 6695 starts the post. Its horizontal displacement
drives the gate at 0.75 times that distance. `GameReal.GrappleLeverJointIndependentOfRenderRate`
compares the pair across presentation rates. `GameReal.GrappleLeverReturnsWhenReleased`
checks the first lift, the watched interval and the delayed closing movement against
the [GOG samples](REVERSE_ENGINEERING.md#pc-window-exit-and-gate-travel).

The wall run uses an authored wall plane and the Jolt rope step. The higher
entry reaches the sill on tick 785 and runs on 884. In the no-climb comparison
the native catch was six ticks early. The exact wall constraint, blend clocks
and trajectories at other release heights remain open.

## Room transitions

The loader uses the portal pair and the source room's offset to build both Jolt meshes in world space.
The solid keeps the original triangle filtering. The query mesh retains the face IDs used by weather and
material checks. Body registration, face filters and the order of simulation events stay on the main thread.
An arrival through another portal or a different offset in a save invalidates the prediction when the
final transform differs. `Physics.StreamedTerrainUsesTheFinalPortalOffset` checks the floor height after
each change and verifies that querying the room creates no physics body.

The water mask tests terrain first. Where no terrain is in reach a moving body cannot create a shore.
At a shore the closest face still wins, including the previous terrain priority on an exact tie.

## Jump onto the stone ramp

`GameReal.KrakenPoolRunningJumpClearsTheRampFromTheCorner` replays the
[four PC starts](REVERSE_ENGINEERING.md#jump-from-the-pool-corner) with the
loaded stick rate. A pass requires a running jump, no fall into the pool and a
standing finish at X below 1340, Y within 100 of 7160 and Z within 20 of −205.
These bounds identify the upper surface. Use the PC samples to judge the trajectory.
The original standing sweep left the two closest starts at Z −388.

`Player::airMove` slides the airborne proxy against the wall without consuming
the horizontal launch velocity. The foot probe still determines when the root
lands. Elapsed jump time and the query already travel with a live save.
Keep the player mask on both airborne and swimming sweeps. The general mask
also collides with invisible object 4365 in the manor, blocking the earlier
back jump off the molding. Test both rooms after changing these queries.

## Submerged handle

In two PC drops of 971, the body at instance +0x274 had mass 75, damping 0.01
per 30 Hz frame and zero primitive buoyancy. Horizontal speed began at 300 / 75
per frame. After one 60 Hz tick it was 3.98. Body +0xA8 gave the following vertical
velocities in game units per 30 Hz frame.

| Tick after release | PC | Native check |
|---:|---:|---|
| 1 | −1.50003 | Within 0.001, same origin as the last grip plus one velocity step |
| 2 | −2.99256 | Reproduced by multiplying the previous velocity by 0.995 and subtracting 1.5 |
| 20 | −28.61741 | Within 0.002, including after restoring in flight |

Jolt damps the new gravity increment along with the previous velocity. The submerged
class-50 body compensates for that single increment in `Scene::Impl::buoyancy`.
Its gravity factor returns to one outside the water. This preserves the separate yacht
buoyancy, plate weights and motors. The value 3 comes from the PC trace and the
launch calculation at `0x6B53A0`. Other portable shapes need separate measurements.

`ProgressionReal.EyeKeySwimDropRecoveryAndLeftInsertion` checks the first movement,
settling near Z −3964.3, re-engagement, pickup and left-socket insertion. The drop starts
from an isolated pickup. The initial hand pose and seabed contact differ between runs.
The post-contact horizontal trajectory has no parity grade.

## Changing ground and grips

* **Pool 5608.** `StreamReal.PoolCheckpointsFollowSerpentsAndHammer`
  checks the [linked actor](REVERSE_ENGINEERING.md#moving-water-in-the-belt-chamber)
  at several heights. The top of the collision beneath the west lip is 108.64
  units below the actor's origin. Use the posed collision once. Applying
  water displacement again to those vertices moves the contact twice.
* **Valgrind steam.** A previously firm grip can become a saving grab:
  the impact enters `ledgeb_bad_attach_M` and Interact starts
  `ledgeb_bad_attach_recover`. `GameReal.SteamForcesSavingGrabOnFirmHold`
  covers that transition. In the separate tower replay the hit costs 250
  health. With Interact at tick 682 the player recovers. With no input
  the grip fails at 758 and the next catch is 1751 at 800. These are
  ticks relative to the approach save, not PC frame numbers.

## Checks and tolerances

| Evidence | Assertion | Scope |
|---|---|---|
| `Physics.FractionalGearLinkPreservesPhaseAcrossTurnsAndReengagement` | For the 2/3 test ratio the follower stays within 0.1° of the unwrapped relationship. The driver travels beyond 300°, disconnects, reconnects and reverses past −180°. | Synthetic Jolt assembly. The ratio is a test input. |
| `Physics.IdleLinkageSleepsAndWakesFromEitherEnd` | Both directions of a settled linkage respond to renewed input. | Synthetic Jolt assembly. |
| `Physics.PushBlockWeighsOnAPlate` and `Physics.PlatesWeighedByContactsAndProxyPushesLooseBodies` | Contacts and proxy movement drive the plate and loose bodies. | Component tests. The serpent room still needs both loads in a continuous run from the yacht. |
| `Physics.SavedSceneContinuesBitIdentically` | Check live motion and saved physics state after restoration. | Isolated scene on the same build. Cross-platform bit identity is untested. |
| `ProgressionReal.BhogavatiOppositePanBeforeArmStops` | The arm reverses in motion. The native reload stays within 0.002 radians of the uninterrupted run for 316 ticks. | Authored room with placed actor. |
| `ProgressionReal.BhogavatiCageAndBothBeams` | Stones, independent mirror placement, contact, two lit paths, graph sections, terrain changes, one activation and checkpoint order. | Room fixture. See the [angles and item identities](EARLY_CAMPAIGN.md#bhogavati). |
| `ProgressionReal.AndamanCrateReleasesCollisionAfterTheScriptedDelay` | At five ticks the obstruction still exists. At eight it has cleared. Check the saved unit and node pair and adjacent nodes. | Real room fixture plus a separate [chapter-start replay](../../tests/selftests/ch18_container_climb.json). |

## Render and save checks

The mirror test reads the mechanism graph and authored angle and position windows. It has no screen
samples. A visible beam, readable glyph and correct shadow are separate presentation checks. The
Mediterranean glyph capture does not measure the Thai light paths.

For a timing comparison, start from the same input scenario on the same build. Compare each step's
ending reason, tick count, probes, unresolved script calls and simulation digest. Record drawn frames,
actual RT state and dropped frames alongside the requested render rate. A fast simulation with zero
drawn frames cannot verify visual output. Checkpoint tests additionally require the held object,
joint limits, collision and trigger state to agree on the first resumed tick. See
[checkpoint evidence](CHECKPOINT_VALIDATION.md) for the restore cases and remaining gaps.
