# Southern Mexico through the Arctic Sea

The [chapter matrix](../matrix/14_midgard_serpent.md) uses the prologue as chapter 1. Its IDs are one higher than the numbers on the corresponding PC walkthrough pages. Keep those IDs when comparing test results. A room replay starts at a chosen room position, so it cannot establish that the preceding chapter delivers the player, equipment or checkpoint correctly.

## C12 · The Unnamed Days

[PC route and route-order warning](https://tombraiders.net/stella/walks/TR8walk/11unnamed.html) · [gate climb](https://tombraiders.net/stella/walks/TR8walk/details/unnamed2.html) · [prior inventory](../matrix/12_unnamed_days.md)

| IDs | Conditions to check | Evidence and gaps |
|---|---|---|
| C12-01–05 | Bike 5482, tunnel, first pit, road reveal and temple approach. Break jars on foot or on the bike. Collect 1–3 on foot. | [Ride](../../tests/selftests/ch12_trailstart_ride_in.json) covers 6712 → 6704 → 6677 and remount. Check camera, checkpoint and approach on foot. |
| C12-06–11 | Climb the two pillars, wall and window. Lower Lara onto the line so her weight on post 6695 raises the gate. Adjust the rope, swing through the opening, detach, recover mask 6604 and jar 4, then jump back to the beam. | [Window release](../../tests/selftests/ch12_trailstart_lever_gate.json) and [entry and pickup](../../tests/selftests/ch12_window_to_jaguar_head.json) start at the sill. The pillar climb, jar and way back to the road remain separate. |
| C12-12–19 | Two panthers on departure, jars 5–7 before the tunnel, headlight, road fork, pickups 8–9, low entrance and calendar scene. | The guide reports going left at the fork may affect the first ramps much later. Exercise both roads, returning and reloading, then verify both upstream ramps when entering C14. Causality is unconfirmed. |

## C13 · Xibalba

[PC route](https://tombraiders.net/stella/walks/TR8walk/12xibalba.html) · [dial sequence](https://tombraiders.net/stella/walks/TR8walk/details/xibalba2.html) · [block](https://tombraiders.net/stella/walks/TR8walk/details/xibalba8.html) · [alternate climb](https://tombraiders.net/stella/walks/TR8walk/details/xibalba11.html) · [prior inventory](../matrix/13_xibalba.md)

| IDs | Required observations |
|---|---|
| C13-01–04 | Insert mask **6604** into 5477, section 5. Align the middle marking with the outer one by pushing the central handle. Separate the rings using the side handle. Rotate the inner marking into line and restore the outer handle. Confirm the first partial court reveal. |
| C13-05–13 | Two cats, both pits, the road jar 10, optional court loop 11–15 and upper trail 16–17. The lower route may change the panther encounter. At the forecourt verify jars 18–21, including a pole placement for 19, and the encounter before entry. |
| C13-14–21 | Either pole 5240 or 5241 can enable the outer climb. Account for withdrawing a previously used pole, socket insertion, lateral transfers, wall holds, beam landing and entry through the opening. The pit rim and upper rooms include 22–24. |
| C13-22–31 | Route the rope from 4951 across 5236. Repeated pulls dislodge the block, breaking the floor. Descend the new broken edge to the altar and take **5228** from 5249. Include 25 and 26. Climb out via the columns or the alternate rope ascent. Test the following motorcycle ramps after either exit, including the encounter on returning outside. |
| C13-32–44 | On the other road check the pit, branching routes, encounter and parking below the wall opening. Block 6504 enables the pole insertion from above. Pole 6503 and lever 6502 open 6505, so turn on the pole and swing through. After jars 27–28, insert the headdress into 6506 section 0 and repeat the dial sequence. The second solve raises the serpents and opens a closing ramp. Test the timed motorcycle run, pit beyond the stair and closing cinematic. After expiry the first dial needs only its outer handle. Reopen and test the return via its two pits. |

The [mask route](../../tests/selftests/ch13_ballcourt_calendar_solve.json) and the [headdress route](../../tests/selftests/ch13_ballcourt_headdress_calendar.json) each obtain the actual portable from its own unit. A level fixture then transfers Lara, with that item, to the corresponding calendar checkpoint. These routes avoid developer copies 6499 and 6498. The tests solve each calendar as the first one, so the expected reveal is only half the court. [The floor collapse](../../tests/selftests/ch13_temple_block_topple.json), [altar pickup](../../tests/selftests/ch13_temple_headdress.json) and [swing through the pole gate](../../tests/selftests/ch13_ballcourt_pole_gate.json) are separate fixtures. The complete ride through both calendars, timed descent, expiry, retry and pickup retention through natural streaming remain open.

### C13-11 · Forecourt and upper ambush

The first plane in `l4_temple` (5287, slot 54) asks 5261 and 5262 to spawn 5255, 5256, 5263, 5266 and 5267. The script obtains integer HP on each selected actor via `health.9` before subtracting all but one point from 5255 and 5263. Reading Lara's health here changed the outcome of the encounter. After the authored wait, 5256 and 5263 receive each other as targets with scores 1 and 100. On the upper approach, 5289 slot 72 calls 5261 slot 63. Actor 5258 targets 5265, whose health has been reduced to one. The references to 5257 in this chain did not produce a birth.

The PC native at 0x797680 calls 0x779290. It clamps the score and calls 0x664950 to flag the candidate. The target and score are stored at +0x28 and +0x30 by 0x653D50. The comparison at 0x669890 supports priority ordering. The [native AI](../../src/game/ai/Enemy.cpp) currently gives the strongest scripted rival priority over a visible player. Score decay and the full fight still need Windows measurements. [TempleAmbushReadsActorHealthAndPairsRivals](../../tests/test_gates.cpp) passed both waves, including restoration between them. This is a dispatcher fixture.

### Calendar mechanics

1. [Earlier investigation](../re/PUZZLE_BLOCKERS.md) found the watch windows, section 9 counter and absence of a transition merely for gripping the side handle. The PC interpreter at 0x4D86A0 handles operations 22 and 23 at 0x4D883F and 0x4D8856. Their record pointer at +4 selects an existing joint. Both calendars reference joint 8, a 2/3 gear link between the inner and middle hinges. In the local survey of 204 parsed uber assets, only these two have those operations. [Uber.cpp](../../src/formats/Uber.cpp) resolves the pointers after the original joint indices are assigned.
2. The PC helpers at 0x4D6270 and 0x4D62A0 use the list at composite +0x74. In each entry +8 identifies the record and +0x1C its live link. 0x4E1FF0 enables bit 0x8000 at link +0x174 and at 0x4E2063 stores phase +0x8C from the current coordinates (+0x84 minus +0x88 times +0x80). 0x4D9F30 disables that bit. The [game](../../src/game/Objects.cpp) enables and releases the link, persists its phase separately from the active indices, and moves the handle tangent with its parent joint. The [Jolt constraint](../../src/physics/Physics.cpp) unwraps the driver before multiplication, keeping fractional turns continuous through ±π.
3. A Linux idle run had drifted 7.24° on joint 3 of 6506 by tick 1,470. In a separate private Wine observation all 22 calendar instances retained their positions to 0.01 unit and angles to 0.0001 radian across four samples spaced 15 seconds apart. Linked assemblies with operation 23 can now sleep and wake on force from either partner. The PC idle observation says nothing about its solver internals. The force and wrap tests in [test_physics.cpp](../../tests/test_physics.cpp) are isolated fixtures.
4. The first full Linux room checks passed 11/11 mask steps and 10/10 headdress steps. Joint 2 reaches about −314° with joint 4 at −209°. The side handle raises joint 3 to 32°, separating the rings. The centre then rotates alone to −271° while joint 4 stays within 2° of its earlier position. Returning the side handle advances the completion counter. Mask callbacks were 5477:55 → 5464:56 → 5471:62 → 5471:63 → 5467:55. Headdress callbacks were 6506:55 → 5464:55 → 5470:62 → 5467:54 → 5470:63. The mask replay also saves and reloads with the rings apart. On the reverse route the `185_mex_calendar` scene causes two authored position changes before the first interaction. Their separate test step verifies its trigger, end and checkpoint.

## C14 · The Midgard Serpent

The [PC route](https://tombraiders.net/stella/walks/TR8walk/13midgard.html) and [chapter matrix](../matrix/14_midgard_serpent.md) include the following checks outside the four turns. The houses may be visited in any order.

| IDs | Progression and optional checks |
|---|---|
| C14-01–06 | The exit lever still needs a key. Ride through four turns past jar 29. Clear the first two ramp pairs, stop at the third pit, traverse the wall poles and raise its ramps. Check spider arrivals, the boost from the edge of the previous pit and the separate arrival cinematic. Test both earlier calendar orders for missing ramps. |
| C14-11–15 | In the Rattling House, time six crusher pairs. Pick up its key and verify the hazard also catches pursuing enemies. Pull the ringed block onto the route, climb onto it, chimney up above the closing blocks and collect 32. The [crusher replay](../../tests/selftests/ch14_traprooms_crusher_house.json) has its own starting fixture. |
| C14-16–22 | Approach the Flame House via the carved head, beam and hooked pole. Test reaching the extreme end before the jump. Collect 33–35. Use the jet pauses, poles and crouch for the inward and outward routes. The branch above the entrance yields 36. Verify the flame key, jet damage and the return swing. |
| C14-23–26 | Grapple across to the Jaguar House. Check the dark passage, roll under rubble, jars 37 and 39, loose item 38, the key and the extended jump to 40. Include spider encounters on the way out. |
| C14-27–32 | Use the skeleton columns and wall jump for the Razor House. Include both approaches to 41. Time spear rows, the blade gaps and crouching. Collect the key, climb the rear wall and traverse above the blades. Check 42 by the exit, jars 43–45 and encounters on returning. Test picking up keys before and after other portables, including the reported inventory problem. |
| C14-33–39 | The coloured inserts free the four rails. Push all four to open the entrance. Motorcycle and player must occupy opposite pads together to open the lower route. Descend past the jar branch, rock ramp and second cave-in. Check acquisition of the exit key, the carved hall scene and 46. |
| C14-40–47 | The pool introduction starts the enemy sequence. Contact with eitr is fatal. Check early movement of the optional carved block separately. Cross the walkway gap, operate the high serpent pole and descend as the first water level drops. The block beneath the upper ring also provides a recovery route. |
| C14-48–54 | Test the collapsing beam, pillar gap, ceiling swing, shield pull, shield traverse, jar 47 and second serpent. Include intentional release and recovery during the swings. Confirm the second drain and the shield-dependent checkpoint separately. |
| C14-55–57 | Reach the low platform, recover 48, pull the carved screw down with the grapple, and climb the short pillar to the statue foot. Check both handover and continued water state before the belt route. |

Ambient controller 5923 uses `corebase` 8 to wait between one and seven seconds. Returning zero could spin the handler. The [script runtime](../../src/script/Script.cpp) now handles integer and floating ranges (0x795E50 and 0x795E70, integer remainder at 0x4A2CA0). Live saves must preserve the corresponding random stream. These calls are separate from trial completion.

### C14-07 to C14-10 · Lords of Xibalba

[PC route and club warning](https://tombraiders.net/stella/walks/TR8walk/13midgard.html) · [prior inventory](../matrix/14_midgard_serpent.md)

The second club was blocked by invisible terrain. The earlier matrix identified the failed approach and attributed the four turns to nearby planes. The actual turn callbacks belong to the following four active thrones in `l4_traprooms`.

| Position in unit coordinates | Statue | Turn effect | Door |
|---|---|---|---|
| Northwest | 5711 | 5699 | 5727 |
| Southwest | 5712 | 5700 | 5725 |
| Southeast | 5709 | 5697 | 5731 |
| Northeast | 5710 | 5698 | 5729 |

1. Arrival cinematic 5703 plays `195_mex_lords`. Door 5702 closes behind Lara. Its root is a vertical slide with a stop at 1,000 units and an opening motor rated at 150 units/s. Disabling the motor allows the body to fall under gravity.
2. Club 5883 fits the hand of 5891. Club 5882 is at (2246, −27040, 6343) on the landing of the intact stairs and fits 5892. Each loaded hand moves toward −150 and reports entry into its pressure range to seal 5701. The first alone must leave the corner thrones locked. Check dropping, recovering and reloading a loose club separately because the PC game could lose it.
3. The second plate leads to the seal's raised flag at field +268 and then to virtual function 54 on all four thrones. Their supertype 14785 holds progression at +40. Stage 4 drives joint 1 from upright to 90° at 45°/s. The 3-second alarm releases the clamp stops, allows the main turn from −89° to 90° and re-enables interaction. On the upright model, handle marker 11 sits 522.9 units above the base on the sceptre. Models 2 and 3 have mass but no solid primitive flag.
4. Turning through the range on planar axis 3 (watch 4, 89° to 100°) dispatches virtual function 34 and then 58, locks the angle at 89°, changes +40 to stage 5, and starts the linked door and camera. The separate rail watch 7 on axis 2 must remain inactive. Entries into the room and calls on the nearby planes cannot stand in for this turn.
5. The key phase releases rail travel to −1,500 units at stage 8. Watch 7 covers −2,100 to −1,420. It reports the slide to seal 5701, pins the position at −1,445 and disables the grip at stage 10. The four inserts, four pushes and two live pads (5717, 5718) are later dependencies. `ProgressionReal.TraproomsSeal` seeds earlier progress and exercises only the pads. It cannot certify the four houses, key route or bike ride.

The seal also changes AI navigation. In `l4_traprooms`, dispatcher 5919 has eight `jumphelper` references to stream 18, link records 11–18. The end of cinematic 13 turns these links off. The raised seal turns them on and the last reveal turns them off. `XibalbaJumpLinksFollowTheSealAcrossLoad` verifies the first two changes and restoration, including the unaffected neighbouring record. This passes at the message boundary. A blocked planner callback can still prevent the rest of that message from running.

The Windows resolver at 0x4A5400 indexes 0x48-byte links in the level's +0x48 array. 0x4A5440 enters 0x48C3B0 to identify the live link by its record pointer and switch the handle at +0xC. The [native navigation mesh](../../src/game/ai/Nav.cpp) uses the source unit and original record index because each navigation layer can omit different links.

### C14 · Scripted movement around the seal

1. In function 66, 5919 births actor 5927, immediately obtains its script instance and sends the `waypointnode` local at +4. Deferring the entire birth to the end of the tick made that lookup return null. The [runtime](../../src/script/Script.cpp) now exposes the new enemy before the function resumes and reuses its script when appending it to the object list.
2. Windows handlers 0x777110 and 0x777140 pass the current or explicit stream unit to 0x777080. At 0x62F7A0 the selected planner record's +0x50 array supplies a 0x60-byte node. The position at node +0x30 is transformed into world coordinates. Its mode comes from +0x40. A single waypoint clears the look flag at 0x62F89F, sets path count 1 and clamps the patrol order at path +0x48 to 1–4. [Enemy.cpp](../../src/game/ai/Enemy.cpp) runs this as a one-point patrol. The extra scalar supplied with the node has no identified effect in this function.
3. On the scripted cleanup, function 68 sends `instance` 26 to the spider references 5927–5939. Marker 6013 is an intro with no script. The target transform comes from 0x5BE060 and 0x5BE0E0 via 0x4A4140. Moving an active body must update Jolt as well as its actor, or the next step moves it back.

[XibalbaPlannerPointSurvivesLoad](../../tests/test_gates.cpp) passed the birth, record 0 node 71 at (1514.37, −38437.67, 6320.99), save and load, and placement of an active ragdoll at (11604.04, −32286.94, −1124.71). The test supplies the two message boundaries and sets up a dead actor. [ScriptedNodeReplacesALoopAndFinishesOnce](../../tests/test_ai.cpp) checks progression to the point over time, stopping and resumption of the previous patrol. The spider encounter and full seal sequence still need a continuous player route.

### C14-40 · Pool encounter

Dispatcher 5636 slot 64 creates 5645. Its slot 69 resolves the sound on the caller's native `bark` member at +16. In the PC path, 0x797660 → 0x776EE0 → 0x4A4210 → 0x595050 → 0x594EA0 resolves DTP 14171 from the unit. [PoolBarkResolvesDtpAndOwner](../../tests/test_gates.cpp) passed with the actor UID, member offset and sound record checked in the audio callback. This establishes event routing. Playback, spatial attenuation and relative audio timing still require capture.

### Windows evidence and implementation

The supplied PC executable had SHA-256 `1fdbd34560ffe6b5fa959666e023e405d6f3166ce3b63b0ae16a6aa4121d1011`. Addresses below use its preferred image base. Data observations refer to unmodified PC object and unit DRMs.

| Observation | Evidence | Linux path |
|---|---|---|
| Motorcycle barriers exclude Lara | Physics initialization at `0x4964EB` registers `0x48D2D0` for class 7 against terrain. This rejects TerrainGroupExtra flag `0x20000`. Class 11 uses `0x69CE70` via `0x4964AF`, and the ray filter `0x48EF50` also rejects that bit. | [Terrain decoding](../../src/collision/LevelCollision.cpp) keeps vehicle probes active and excludes the faces from Lara's collision and player rays. |
| Independent joint stops, motors and sounds | `0x6B6440`, class 34 data +0x2C points to +0x30 records of 0x68 bytes. Each has a marker index, three limit pairs at +4, speed/bound pairs at +0x1C, flags at +0x34, sound position at +0x61 and a SoundPlex pointer at +0x64. | [Object reader](../../src/physics/Physics.cpp) and [joint drive, placement, grip, sound](../../src/game/Objects.cpp) share the authored records. |
| Native velocities and motor commands | Multibody 81 at `0x4A9E10` calls `0x4A5F60`. The first two planar speeds are scaled by 30, the third by 30 × 180/π. Natives 84 and 87 reach `0x4DA0C0` and `0x4DA190` through `0x4A9FC0` and `0x4AA140`. | The Jolt drive retains its selected axis. [Range callbacks](../../src/script/Script.cpp) store joint and axis and preserve them across reloads. |
| Interaction on/off | Instance 16 via `0x798D80` and `0x4A3F10` posts 0x2F or 0x31. `0x6B8720` updates the multibody flags. | The script's disabled flag survives a save. The moving handle resolves against the model carrying its marker. |
| Timed ambient sounds | Dispatcher 5923 in type 15087 loops over a random 1 to 7 second wait. CoreBase 8 uses unsigned remainder at `0x4A2CA0`, and 9 uses a 23-bit fraction at `0x4A2CD0`. Both consume the additive generator at `0x597780`, initialized by `0x5976F0`. | A zero wait used to exhaust the VM instruction budget. The saved script generator uses the constructor's seed 12345 for repeatable replays. Windows reseeds from the timestamp counter at `0x4A2C1C`, so identical random choices across platforms are not expected. |

The terrain survey read 82 shipped units. Fifteen collision groups with this flag occurred in Mexico and Jan Mayen, including the two around the seats and stairs. None occurred in the prologue or `l2_junglehub`. The change does not reinterpret the independent 0x800 flag. Test `CollisionRealData.ThroneRoomStairsExcludeOnlyTheBike` checks the curtain from (3890, −29900, 5230), Lara's ray and capsule and the surviving stair surface.

For the Windows room fixture, use the [private reference tools](../../tools/wine-ref/README.md) with a disposable prefix. Request `l4_traprooms`, sample the player, seal, door and four thrones with `pole watch`, and walk from the entry toward the statue room. The observed world offset for that run was approximately (−7342.10, 25801.51, −7298.09) relative to unit coordinates. Door 5702 moved from z −1410 to −2412 during the arrival cinematic. Samples at 200 ms showed −1410.75, −1487.07, −1681.58, −1986.83, −2395.83 and −2422.48 before settling. The original thrones stood about 88° clockwise from their intros. The port applies the scripted −90° stop. The PC cutscene, initial angles and door motion are reference observations. A precise frame, sound and camera comparison through the turn remains open.

The second Windows run used the same unit offset and a fixed 60 Hz chart. On the intact northwest stair run, the starting position was (3850, −29660, 4744), yaw 135°. Forward from ticks 7 through 210 took Lara through (3288, −29044, 5118) at tick 57, (2359, −28111, 5909) at tick 119 and (1758, −27510, 6321) at tick 159. The separate descent from (1980, −27152, 6321), yaw −45°, reached (3392, −28773, 5188) at tick 119. Leaving the stair edge led into chart 1026, then 1421. This verifies a walkable incline in both directions. Comparing exact running speed, camber and the edge catch requires identical input on both engines.

The [Linux room replay](../../tests/selftests/ch14_traprooms_club_throne.json) starts inside the arrival volume. The scripted arrival changes Lara's position twice. The manual reload restores the saved position. The latest report records no other teleports and no loss of health. In the first successful extended run, 11 steps took 12,938 simulation ticks. Club pickup clip 3276 and insert clip 3290 played for each statue. The first insertion kept the turning handle disabled. The second drove the handle and both clamps to 90°. The northwest trial door opened first while the three others stayed down. The southeast route required dealing with spiders. In the unfought run, bites killed Lara during the fourth turn and the checkpoint placed her elsewhere. Treat this as a failed attempt. Each of the four 89° turns ended with its own door 1,000 units up. Joint sound events were logged with audio output disabled. Camera callbacks, sound cues and clips do not demonstrate the rendered poses, mix or camera motion.

After generator restoration the two large spiders 5931 and 5932 entered the court as Lara approached club 5883. Waiting at the cutscene exit exposed only the smaller spiders. Ignoring the larger pair killed her at tick 4072 during the first turn. The revised replay approaches 5883, clears the court through standard controls and checks both larger spiders before the pickup. The 0.77.0 candidate AppImage passed all 15 steps and 102 assertions in 13,753 simulation ticks with no script faults. Health was 1000 after the fight and after the last turn.

The targeted tests included `GameReal.TrapRoomsThronesTurnToTheirJointLimit`, `StreamReal.TrapRoomsThroneTurnSurvivesALoad` and `ScriptRealData.TrapRoomRangeWatchesKeepTheirAxesAcrossReload`. These are subsystem fixtures. The room replay does not validate the approach by motorcycle, retrieving all four keys, pushing the statues after the keys or opening the road down.

## C15 · Land of the Dead

[PC route](https://tombraiders.net/stella/walks/TR8walk/14landofdead.html) · [alternate route](https://tombraiders.net/stella/walks/TR8walk/details/landofdead2.html) · [prior inventory](../matrix/15_land_of_the_dead.md)

| IDs | Conditions to preserve | Open validation |
|---|---|---|
| C15-01–06 | Wind screw 5611 up to return the head and arm. Move rune pillar 5610 with belt and gauntlets. Relic 4 is accessible from the arm by rolling beneath the hammer or via the lower serpent, middle walkway, moved pillar and hammer. | Check both approaches and the ability to lower the pool again if the setup was missed. Verify the camera recovers from clipping under the hammer. |
| C15-07–11 | The direct route visits the projecting slab and returns to the moved pillar before choosing the upper chin ring. Descending to the walkway can start a separate encounter. The alternate path can use the ring from the hammer. | Trace 5625/5634 and anchor 5511 while aiming. Hanging weight must open the mouth, refill the pool and allow the rope climb and swing to safety. |
| C15-12–16 | Pull rune block 5609 to reveal 5488/5489, treasures 49 and 50. Recover key 5695 on return if it was missed. Push rubble block 5660 to clear the motorcycle. Reopen 5702 from the return route. | Compare reload before and after the belt acquisition. Check that the belt, key and health items persist through death. |
| C15-17–21 | The return ride crosses two ramps before the opposite collapsed pair. Reach the counterweight by the poles, then boost across. Insert the key at 6501, pull 5469 and clear the exit pit before the call and chapter transition. | Verify bike and ramp continuity across streaming and Treasure Hunt. The switch alone cannot establish departure. |

## C16 · Gate of the Dead

[PC route and checkpoint warning](https://tombraiders.net/stella/walks/TR8walk/15gateofdead.html) · [base](https://tombraiders.net/stella/walks/TR8walk/details/gateofdead2.html) · [lower](https://tombraiders.net/stella/walks/TR8walk/details/gateofdead3.html) · [middle](https://tombraiders.net/stella/walks/TR8walk/details/gateofdead4.html) · [steam](https://tombraiders.net/stella/walks/TR8walk/details/gateofdead5.html) · [prior inventory](../matrix/16_gate_of_the_dead.md)

| IDs | Progression and recovery checks | Current evidence |
|---|---|---|
| C16-01–05 | Arrival 7530, medicine behind the starting point, bike 7229, door 7400 moved by hand, then walking or riding through plane 7472. | [Tunnel door](../../tests/selftests/ch16_tunnel_door.json) checks the cinematic and remount at marker 7404. |
| C16-06–13 | Jar 1 by the upper medicine, descending spiral gaps, optional enemies, gate volume 7471, encounter, jar 2 beneath the ramp and jar 3 by the gate. Compare jumping the third hole against cutting across it. | The guide reports dying below and respawning at the top while the bike stays below. Test this after 7464 and before entering the ruin, including manual reload and Treasure Hunt. A route from the gate intro cannot establish bike continuity. |
| C16-14–15 | Place three loose carvings 7498–7500 in the base. Observe the ladder rings starting. Touch the rune panel, grip, push right or take the longer left turn. Record the beam strike, camera, brake and lock count. | [Power](../../tests/selftests/ch16_tower_power.json) checks counter-rotation. [Base](../../tests/selftests/ch16_tower_base_panel.json) checks joint 0 of 7312 and release during the brake. The beam is feedback for the alignment event. |
| C16-16–19 | Ride the lowest holds on 7501–7504. Stand on an approaching pole, move inward, perch on the next hold and catch the higher pole to reach the medicine. Turn the panel left. Pass three stationary steps, side transfer and the opposing poles of 7492–7496 and 7505–7506. Collect jar 4. Turn the next panel right. | Compare Lara's position to the moving pole throughout transfer, settling and save/load. No linked climb demonstrated here. |
| C16-20–23 | On 7497 and 7507–7509 time the handhold, standing and pole transitions around the vents. Verify scald, recovery and fall. Collect 5 and 6, one jar and one loose item, then turn left. | Each solved level contributes one beam. Any order is valid, including climbing back to a missed panel. Check four distinct alignments, gate 7334 and entry to C17. |

## C17 · Valhalla

[PC route](https://tombraiders.net/stella/walks/TR8walk/16valhalla.html) · [first timed door](https://tombraiders.net/stella/walks/TR8walk/details/valhalla4.html) · [relic ride](https://tombraiders.net/stella/walks/TR8walk/details/valhalla5.html) · [gear climb](https://tombraiders.net/stella/walks/TR8walk/details/valhalla7.html) · [return from 28](https://tombraiders.net/stella/walks/TR8walk/details/valhalla11.html) · [prior inventory](../matrix/17_valhalla.md)

| IDs | Dependencies and failure cases |
|---|---|
| C17-01–04 | Descend after the last tower alignment. Verify both the pole and handhold transfers back to the spiral. The gauntlet grip slides gate 7334 right. Keep access to the motorcycle. |
| C17-05–18 | Check each fork on foot and mounted, including ramps, collisions, encounter bypasses, the approach to 7227 and treasures 7–20. Check the bike's location after death, checkpoint reload and returning to the maze. |
| C17-19–27 | Move the same block to both lever positions. Keep a bike-sized path under the arch. Pole 7188 operates timed door 7187 to treasure 21, with inside release 7192. At the other side, 7190 drives 7189 through the −600 to −474 window. Callback 34 sends 57 to 7227 in the other unit. Time the bike route from release through the fork sequence to relic 7280 and exit switch 7228. Retry after the first timeout with the additional enemies. |
| C17-28–39 | Chimney entry and treasure 22, collapse trigger 7010, angled chute, breaking hold, snapping pole and wall jump onto the surviving walkway. The lower path below room 6 passes the later treasure route. Check falling floor 6975. |
| C17-40–49 | Recover 23 in room 1. In room 2 use the weight, geared shafts, moving chain and roller timing to reach 24 and the hammer crossing. Test the rightward transfer, jammed mechanism and high entry to room 3 for 25. |
| C17-50–56 | The chain on the right initially stands still. Descend, remove the block obstructing 6985 and reuse it for 26. Verify counterweight 6951, wall rebound and the reverse climb through the now live chain and both sets of rollers to the next hammer. |
| C17-57–64 | Pool route and grapple wall run to 27 in room 4. Chimney ascent, L-shaped walkway, optional tunnel from 5 to 6 and upper 28. Check the camera switch on returning from 28 and the alternative left-hand approach. Cross using 6750. |
| C17-65–70 | Scene 7036, treasures 29–30, rebound climb, chain moving against travel, roller pole, final hammer and **left** transfer to the collapsing path. Verify camera, final ledge, pickup scene and Mjolnir progression. |

The [maze approach](../../tests/selftests/ch17_maze_to_relic_door.json) stops at the closed door. `ProgressionReal.PoleHoleLeverOpensRewardDoor` isolates the cross-unit lever. The [hammer chamber](../../tests/selftests/ch17_hammer_chamber.json) starts at 7067 after the fourth crossing and reaches 6846, `250_val_hamm`. The two timed rides and hammer traversals still require continuous input runs.

### Scripted actor routes

[ValaskjalfDispatchersOwnTheWaypointReferences](../../tests/test_gates.cpp) checks the planner nodes supplied by the original **dispatcher**. The target actor may live in another streamed unit. The same binding passed `BhogavatiPlannerPointUsesTheDispatchersUnit` and `JunglehubDisturbanceContinuesIntoBothPlannerPoints`. The latter checks the C07 sequence 3643 → 2570 → two disturbances → waypoints 2576 and 2577 → sound. The PC path 0x797590 → 0x777420 → 0x6FFFC0 broadcasts message 0xBF at the player. The separate path 0x797790 → 0x7772F0 clears the actor's guard zones at +0x2D50 and +0x2D80.

The C07 gallery exposed another shared fault. In `EnemyBehavior_Melee::CanRun`, 0x6350FD checks attack-record +8 bit 0x400000. PC code obtains both geometry positions at 0x63507A and 0x6350B8 and casts a flag-3 ray at 0x635118. [JunglehubTigerChecksContactAcrossTheGalleryLip](../../tests/test_ai.cpp) uses the terrain around 798 and the tiger's +0x8C static attack with 100 damage. Before the correction, the animation list supplied a different clip with no matching record. A ray from the attacker's capsule centre hits terrain 242 units along the 580-unit segment to a hanging target. The test checks the attack decision, a drop over the lip during the attack, and the same attack with both actors on the gallery. All 48 AI tests passed. Capsule centres and the second check in the contact window remain inferred. The PC approach and detection timing require separate comparison.

### Falling beneath the Valhalla machinery

Dispatcher 7232 in `l5_valaskjalf_entry` enters state 1 on call 73. It requests a 20-frame fade and waits 30 frames before calling `health.5`. The PC handler at 0x4A5110 posts message 9. At 0x71F336 the player requests state 8, subtype 2, and 0x75AD42 skips the usual death animation and ragdoll. [Combat](../../src/game/Combat.cpp) retains that distinction even while airborne and through the saved health clocks.

[ValaskjalfFallWaitsForTheScriptedDeath](../../tests/test_gates.cpp) passed with the original script. At 50 simulation ticks Lara still lives. At tick 70 the script has requested death, with no death clip, and by tick 150 the ragdoll is still inactive. The fixture starts the dispatcher directly. Entering the corresponding fall volume during the full crossing remains a separate check.

## C18 · Rituals Old

[PC route](https://tombraiders.net/stella/walks/TR8walk/17andaman.html) · [container sequence](https://tombraiders.net/stella/walks/TR8walk/details/andaman2.html) · [prior inventory](../matrix/18_rituals_old.md)

| IDs | Dependencies and failure cases |
|---|---|
| C18-01–09 | Chapter entry 7652 places Lara at the bow. Verify the inherited equipment, destructible crate and first aid pickup. Deck reinforcements depend on leaving the stairs, time spent below and starting the climb. The [bow replay](../../tests/selftests/ch18_bow_deck.json) covers the first wave. |
| C18-10–15 | The [container route](../../tests/selftests/ch18_container_climb.json) uses 1765 → 1763 → 1766, single to double to triple stack. Compare the chimney route. Test the kit on the double stack and the third kit by the helipad crates. Both deck sides lead to the grate, stairs, helipad and stern. Check extra arrivals after circling the deck and backtracking. |
| C18-16–18 | The two automatic door sequences include doors 7642, 7643 and 7621 and approach volumes 7644, 7646, 7622 and 7623. Continue through the engine room, corner, short stairs and left branch. Compare early and late arrivals of enemies. The [hall replay](../../tests/selftests/ch18_engine_hall_to_cell.json) uses a loadout fixture at 7557, then checks preload volume 7566, plane 7565 and the cell scene. Validate the transition to `l7_thin_ice` with the previous chapter's actual loadout. |

There are three health pickups here. The PC guide lists no treasure, relic or puzzle key for the chapter.

## C19 · Helheim

[PC route and maze](https://tombraiders.net/stella/walks/TR8walk/18helheim.html) · [trench](https://tombraiders.net/stella/walks/TR8walk/details/helheim2.html) · [portal pool](https://tombraiders.net/stella/walks/TR8walk/details/helheim3.html) · [prior inventory](../matrix/19_helheim.md)

The unit script `l7_arctic_sea` type 19610 uses two sticky integers. Field +28 counts raised swords and +56 counts inserted stones. Virtual function 24 tests whether their sum has reached eight. This makes duplicate notifications dangerous. Check a save after every partial count and ensure the initially raised sword is counted once. A separate condition at four stones sets the global flag at +2440.

| Row or mechanism | Wheel | Target | Initial state and evidence |
|---|---|---|---|
| Left, outer | 9095 | 9099 | Wheel event 80001 drives the arms referenced by unit +100. Arm sections start at [0, 2, 2]. |
| Left, middle | 9096 | 9101 | Event 80002 reads unit +108. Sections [0, 2, 2]. |
| Right, outer | 9097 | 9100 | The sword is already raised. Sections [1, 2, 2]. |
| Right, by building | 9098 | 9102 | Event 80004 reads unit +112. Sections [4, 1, 1]. Missing gears 9274 and 9281 belong here. |
| Bridge | 9103 | 9116 | Constructor sets state 2. Failed use invokes 19(2), waits 1.5 s and rattles 9114 and 9115. Unit function 24 unlocks it with 62 at the threshold and records +248. Use still needs to send 20(0). |

The old comment about 9279 solving the arms at load was misleading. Script 19950 has a state callback 20 which emits the bridge message. It is not a constructor. The [interpreter](../../src/script/Vm.hpp) already distinguishes these. The old isolated test sent command 3 to the fully geared left statue. The revised [gear fixture](../../tests/test_gates.cpp) checks the two initially empty sockets on 9102 and requires that seating one gear leaves the other empty without unlocking 9098. This fixture places Lara near records. The older bridge fixture also explicitly invokes its unlock for the positive case.

| IDs | Extra dependencies and optional branches |
|---|---|
| C19-01–09 | Ice entry, unlimited-air descent and sharks lead to the six statues. Two are broken. Look inside the broken left one for treasure 1, then search the trench for 2–4 near the shadow, cave and far wall. Monitor the glow on both loose gears and the safe-area callbacks from 9280 while moving them. |
| C19-10–19 | Either tower may come first. The left approach, dry ladder climb, beam jump, small drop shaft, flooded side corridor and front room hold treasures 5–10. Stone 9270 rests on 9276, 9272 on 9277 and 9273 on 9278. The two niches 9120 and 9121 share the left rune path. Taking multiple stones before placement and seating one on the other side must work. Treasures 11–13 are behind the right niches, through a broken window and on the low approach. |
| C19-20–24 | Right air pocket, ladder, corner crossing, suspended beams and final wall lead to 9271 in holder 9275. Recover jar treasures 14–16. Check the drop to the beam, return swim, right pair 9122 and 9123, red runes and gate. PC reports vary on whether the last four sharks appear. |
| C19-25–28 | After lowering the bridge, the cave-in's upper gap admits Lara to a flooded maze. Six junctions offer 17–22. The exit stairs lead to tank removal and the portal scene. On the near side check jars 23 and 24 and the rune at the entrance. Compare respawn from the ledge, after leaving it and on a harder difficulty. |
| C19-29–33 | The lower shelf, fallen column spur, wall corner, vertical posts, slanted slab and island circuit contain 25–29. Record the other symbols, including the one beyond the long jump. The angled column and final ledge activate the portal scene. The symbols matter on the relic route in C20. |

The [tower stone replay](../../tests/selftests/ch19_arctic_sea_tower_stone.json) already checks that dry pickup of a key leaves it stowed. The older claim that crouching drops this stone predates that event handling. Testing individual holders does not establish a complete four-stone route.

### C19-11 · Left tower

The [left tower replay](../../tests/selftests/ch19_arctic_sea_left_tower.json) starts at checkpoint 9112. It passes eight input stages and 48 checks over 4,995 ticks, from the swim and climb-out through 2063, 2055, beams 2043 and 2042, ladder 2044 and the upper lip 2075. The route activates 9223 and collects and stows 9270 using hosted clip 3081. It does not cover the approach from the yacht.

The previous ladder solver accepted a low beam even after the trajectory crossed a distinct high lip. From the top of ladder 2044, query 22 reaches the lip near frame 16.8 and the beam around frame 32. [Player::ladderJumpTarget](../../src/game/Traverse.cpp) now compares the order of contacts and keeps a beam's own side lips associated with that beam. The replay uses a second climb input after catching 2075. Whether Windows lands on the top directly still needs a matched recording.

### C19-20–24 · Right tower and drawbridge

The [right tower replay](../../tests/selftests/ch19_arctic_sea_right_tower.json) uses the checkpoint 9112 position. All 27 steps passed after moving the approach to the exposed side of holder 9275. It covers the air pocket, the corner, ladders and beams, dry stone 9271, all three optional jars (9196, 9197, 9194), the drop from the side shelf and the return through the low passage. The final checks read stone 9271 in socket 9123, strip 9134 lit, strip 9135 dark and three treasures after a manual load.

At the end of beam 2038, query 102 selects ladder 2046, segment 1. Filtering out type 9 produced a vertical jump back onto the beam. The targeted takeoff now reaches the ladder by holding forward and jumping from the stopped position. The upper transfer reaches 2045, 2039 and 2040, then ledges 2068 and 2071. The route leaves the optional side shelf by 2070 and returns to beam 2039 before dropping.

The [continuous route](../../tests/selftests/ch19_arctic_sea_from_ice.json) starts chapter 7 on the ice. Its first successful run completed 60 steps and 395 checks in 45,399 simulation ticks with no script faults. It tested all four sword conditions, including the raised sword, collected the doorway potion 9213 and treasure 6, then returned through the lower passage. In collection order, 9270 went into 9120, 9272 into 9121, 9273 into 9123 and 9271 into 9122. Without healing, a shark killed Lara during the final socket test. The successful run used the potion before crossing to the right tower. It verified the chain releases (9114 and 9115 call 56), bridge 9116 call 55, the end of its motion and a manual reload with the four socket links, strips and treasures intact. The submerged hall, portal room, remaining treasures and relic lie beyond this run.

That first run exposed missing player animation. The mechanism started moving while Lara stayed in her swim idle. The PC `ar_ei_switch_oneway` has three use transitions, each with an animation request at transition +0x28 and count +0x2C. The 16-byte record contains key 3, kind 1 and a pattern index. All 49 use transitions in the object list were inspected. Outside rewards only this switch, the flush tunnel switch and the two eye pieces request a swimming clip.

| Transition ID | Object clip | Pattern | Player clip |
|---|---|---|---|
| 0 | 3260 active pull | 1 | 2671 pull, 73 frames |
| 1 | 3262 reset | 0 | 2441 push, 39 frames |
| 2 | 3264 failed pull | 2 | 3263 refusal, 61 frames |

In the isolated PC contact trace at locked wheel 9103, Lara starts in 154 near (5680, −35960, −23923). The press at tick 16 enters 1409, tick 137 enters 101 and tick 138 returns to 154. Her final heading is −87.66° and the seated position is (5671.77, −35952.04, −23966.07). This measures a refusal. It does not validate lowering the bridge on PC.

The Linux room probe entered `use:3263` on tick 107 and left on tick 228. At update 10 she reached (5671.38, −35950.55, −23838.60), within 0.02 units of the PC contact point. Her final position was (5671.78, −35952.04, −23966.06) at −87.66°. Both runs held the interaction for 121 ticks. Linux returned to the idle clip on the same update that PC reported 101. State 101 itself and the intervening animation blend still need comparison.

### Underwater pickup and insertion

From the authored checkpoint 9112 position, [repair and raise the swords](../../tests/selftests/ch19_arctic_sea_gears.json) passed 11 steps, including a manual load with both gear bodies checked. [The side passage](../../tests/selftests/ch19_arctic_sea_side_passage.json) passed five steps. It goes through the left tower, along the flooded corridor, up the shaft to the front room and back. Lara carries 9272 and 9273 together, then seats them one at a time. Each niche reports its own event and lights its own rune strip. [The single-stone route](../../tests/selftests/ch19_arctic_sea_stone_niche.json) passed four steps, including the locked wheel before and after. Its two-second pickup check used to sample clip 2412 before event 0x52. The replay now waits for actual stow, return to swimming and completion of the rune animation. [The tower test](../../tests/selftests/ch19_arctic_sea_tower_stone.json) passed three steps at 9270. These are separate room replays. Neither dry climb nor all eight requirements in one playthrough has been demonstrated here.

The Windows carrier and receptacle do not necessarily use the same marker. The portable record supplies the carrier marker at +0x0E and the snap flag at +0x1A. The marker query at 0x6B5F84 and the asset records distinguish marker 5 on Lara's segment 71 for a Mediterranean key from marker 80 on her root for a gear. In [Objects.cpp](../../src/game/Objects.cpp) the posed portable follows the actual carrier frame. On a no-snap underwater release the last frame is saved relative to the moving section. This prevents both gears ending up at marker zero on the statue. Save inspection must check the inserted model transform as well as the holder ID.

Observed on PC under Wine in isolated poses at the mechanism. These captures measure the interaction, not the journey to the statue. Times below count 60 Hz simulation updates. The PC statue origin was (−6889.19, 1251.48, −19016.77). Positions are displacements from that origin.

| Gear | Socket | Final position relative to statue | Source |
|---|---|---|---|
| 9274 | Lower, section 2 | (−3573.73, 58.12, 3099.83) | 9102 marker 6, then release |
| 9281 | Upper, section 1 | (−2653.64, 104.79, 5646.48) | 9102 marker 5, then release |

1. The swimming sensor uses the centre and two points about 395 units above and below, as selected by the category 3 query at 0x6FEDE0. A standing sensor misses valid swim positions.
2. In the observed pickup Lara enters state 1398 for two 48-update turns. State 1297 runs hosted clip 4147. Its event 0x4E at frame 18 gives her the gear.
3. At insertion, one turn starts at update 16. State 1303 starts at 63, settles over six frames and releases at 127 on event 0x4D in clip 4149. The last carried pose is at frame 28.5. Return states 155 and 154 occur at updates 189 and 190.
4. The same path handles key 970 in the Mediterranean. Its pickup uses clip 2672 and holder 232 uses 2675. This holder starts immediately from the observed approach, then aligns while the clip runs. [EyeKeySwimAlignmentAndAnimationEvents](../../tests/test_gates.cpp) exercises both interaction phases and save restoration. The key pickup pose is within four units of the PC sample. The final resting Z after pickup and X after insertion differ by about 40 and 46 units. Check collision and swim recovery before claiming pose parity.

## C20 · Yggdrasil

[PC route](https://tombraiders.net/stella/walks/TR8walk/19yggdrasil.html) · [rune circuit](https://tombraiders.net/stella/walks/TR8walk/details/yggdrasil2.html) · [alternate approach](https://tombraiders.net/stella/walks/TR8walk/details/yggdrasil3.html) · [prior inventory](../matrix/20_yggdrasil.md)

| IDs | Dependency and edge case |
|---|---|
| C20-01–06 | Before the irreversible slide collect jar 30 and the corner health item. From the exit rune sprint and jump to the pillar island. Test both the vertical pole route and the direct jump to the angled slab. Across the wall holds, include the corner transfer to the broken column. |
| C20-07–12 | Light the rune beyond the fallen column, then the one at the entrance. Return to the slab, swing to relic 8936 only when the falling Eitr stops. Also start at the entrance after a death, go to the fallen column first, then the pillar island and exit. Check timing, death during the swing and health capacity after a death with the relic. |
| C20-13–17 | Check health behind the left turn, the slide and the initial group of four. Fight through the hall or run past it. Count spawns and despawns after the next corner. Verify the waterfall scene (8804, 8789 and 8773) and inventory continuity. |
| C20-18–21 | On returning to gameplay verify the two Vikings, yeti at the junction and health item. Jump at the end of the slide over the pool. Clear the next corner encounter, drop and approach the walkway. Check 8303, 8312 and 8261 and the start of `320_hel_boss`. |

In `l7_helheim01` dispatcher 8997 (type 19552) tracks runes 8993–8996 in bytes +8 through +11. Calls 63–66 set the respective flags. Call 62 requires the full set to start the 60-second clock at +16, clear +12, call 8998/56, switch terrain group (27, 6) off and invoke 8948/63. On matching clock expiry, function 1 clears the flags, sends 57 to all four switches, restores the group and invokes 8998/55 and 8948/62. No independent timer before the fourth rune was found in this handler.

[HelheimRunesTimeTheFallAndRestoreItsSoundAnchors](../../tests/test_gates.cpp) exercises 8996 → 8994 → 8993 → 8995. It places Lara on each ledge, then uses normal interaction. It passed the four switch transitions, clip 4129, fall shutoff, camera shake, sound request sequence and timed reset in both the live and reloaded world. Sensor entry starts the two sounds at offsets 8 and 12 of object 8948 on markers 9021 and 9022. The far sensor stops them. The fourth rune stops both again and requests the separate completion cue on 9021. The original anchors read the intro UID at +4 and resolve position from intro +0x10 at playback (0x4A5600, 0x5BE060). The test observes sound dispatch, with no measurement of audible playback. The [continuous input fixture](../../tests/selftests/ch20_helheim01_rune_symbols.json) reaches just 8995. Traversal, the relic pickup and comparison of the full route against Windows remain open.

## C21 · Out of Time

[PC route](https://tombraiders.net/stella/walks/TR8walk/20outoftime.html) · [first support](https://tombraiders.net/stella/walks/TR8walk/details/outoftime2.html) · [final ascent](https://tombraiders.net/stella/walks/TR8walk/details/outoftime10.html) · [prior inventory](../matrix/21_out_of_time.md)

| IDs | Dependency and edge case |
|---|---|
| C21-01–07 | Middle ring to the first moving platform and grapple descent. The lower landing is offset. Swing before release. Test the lower wedge jumps, landing roll, two pushable panels, collapsed third route, enemy pressure and the chimney return. |
| C21-08–14 | Reach the first exposed mount via the walkway gap or a passing platform. Check the falling debris, blocked versus exposed alcove, chimney climb and first slow-motion dodge by jumping up. |
| C21-15–19 | Follow the upper ring counter-clockwise. Wall run on the grapple, push the third panel, return and climb the rope to the ledge. Use a platform to reach another mount. Verify the fire areas, camera and landing timing. |
| C21-20–23 | Transfer between the two highest moving rings and onto the turning cylinder. Check the second dodge by dropping down. Transfer to the rotating hold above it, release onto the slope and descend to the remaining mount. |
| C21-24–25 | Verify the last collapse, ending, credits, end save, menu replacement and access to all revisit areas. Track six health items across the arena. There are no chapter treasures. |

The arena includes 82 movers, towers 8398–8400 and mounts 8362–8364. The scene breaks one support. The others retract by command 0, reaching state 3. A push into the [1074.6, 1137.8) joint interval raises event 14 and state 2. The corresponding mount's use record references marker 13 with radius 474.1. Check its own lock before striking. Follow 20 → 54 → 8360, including `330_hel_thralls`, then 66 → 67 → 8263 for `340_hel_endgame`. In `l7_monastery`, 8138/60 handles `342_hel_endgame` and completion. Verify each UID against the walkway order in the PC run.

[First platform boarding](../../tests/selftests/ch21_platform_ride.json) uses normal controls. The [arena and credits tests](../../tests/test_gates.cpp) place Lara at individual exercise positions. They do not prove the transfers, timed dodges, an uninterrupted ending or Treasure Hunt access.

In `l7_yggdrasil_end`, 8235 call 63 starts a monitor for the selected pair. It stores Lara’s integer health percentage at +12. On PC, 0x70A32A and 0x70A34E return integer current and maximum health. Native `health.9` reads current health and `health.8` at 0x4A5220 computes the truncated percentage. [YggdrasilMonitorTestsADecreaseInIntegerHealthPercent](../../tests/test_gates.cpp) passed using a controlled health fixture. Both 997.75 and 990.25 out of 1000 read as 99. At 989.75 the script calls `health.1` with 12345. This covers the comparison and the consequence only.
