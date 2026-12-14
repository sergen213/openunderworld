# Puzzle physics and timing

The native world steps at 60 Hz (`game::kTickSeconds`). A render frame may contain zero, one or
several simulation ticks. The grade of a replay depends on its observed states and its starting point.
See the [run ledger](TEST_RESULTS.md) for measured presentation rates and the
[PC readings](REVERSE_ENGINEERING.md) for original time units.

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
The final tumble and the exact tip trajectory still need a frame-by-frame
comparison. This is a local interaction test.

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
