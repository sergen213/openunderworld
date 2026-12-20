# Puzzle test results

## Climbing and route checks · 0.83.3

The standalone Thailand route reached the Manor in OpenGL Original:
447 steps, 1,575 checks, 159,293 ticks. The Vulkan shelf captures showed
an unbraced shimmy, a pull-up onto the narrow shelf and the next jump.
The two chapel paths passed 176 and 74 steps. A separate simulation
from the Mexico exit reached the monastery in 423 steps (2,567 checks).

The continuous game run passed 1,410 steps before Lara missed ledge
1238 on the upper serpent swing. The chapter-start release catches that
ledge in the separate Mexico run. An uninterrupted finish with these
climbing changes is not verified.

## Jan Mayen opening · 0.83.2

`game_cine_menu_load_scene` compared the same chapter shortcut loaded
from the menu and at startup. OpenGL Original frames 648 and 924 were
identical. The downloaded AppImage also played all 1,451 frames after
Load Game on Vulkan Enhanced with full RT, then mounted bike 7229.

Compared with the Windows captures at 205, 648, 922 and 1269, both
native paths show the winter jacket, snowfield, ice cliffs and tunnel
in the corresponding shots. The snow density and cliff brightness
still differ. This is not a pixel match to Windows.

## Jan Mayen · 0.83.1

The downloaded AppImage passed seven input runs (178 checks) with
the legacy chapter shortcut and an earned approach. Tests covered
throttle, both closed leaves, opening on foot, remounting, saving
and reloading, then crossing the doorway. The Mexico pit and traproom
approaches also passed. These are native gameplay checks, not a
frame-by-frame Windows impact comparison.

## Puzzle continuity · 0.83.0

`campaign_ending` passed from the prologue to the monastery in one
process: 1,880 steps, 9,181 checks, 855,828 input ticks, 12 saves and
reloads, no fixtures or reported script failures (`07e61ffa6f9572b1`).
The ending ran 8297 → 8263 → 8138 and requested the final autosave.
Lara finished with 91 treasures and four relics. The chapter-only
Mexico ride also passed 486 steps and 2,334 checks.

This checks one playable route, not every solution or every frame.
The OpenGL Original run used synchronous loading, the 60 Hz clock,
no audio device, no movie files and `--draw-last`. The in-engine
cutscenes still ran. The test watches the moving weight and the three
orbiting stones before jumping; fight length and cutscene playback
can both change the arrival time.

In Mexico, the event-only test missed a death during the entrance to
Xibalba. While the cutscene showed its own motorcycle, the live bike
coasted into the pit and the world clock went backwards on respawn.
Keeping Lara seated would miss the actual exit. The original stream
ends at local (−5107.62, 24532.46), not on the parked bike near marker
6406. In Jan Mayen the shaft and gate have separate player exits and
bike markers 7404 and 7473. Check these positions, not just survival.
The west calendar calls 5470:63 from 5470:62 before 5467:54, as in
the original state-entry script.

The Arctic relic recovery passed 118 steps and 837 checks over 78,937
input ticks (`35024ac57ac5d928`). Death in Eitr restored checkpoint
8940 with the relic; the route continued to a further save and reload.
The separate Treasure Hunt check kept the trench pickup across reload.

The Windows ledge recordings reach the top in 34 ticks on a moving
pull-up, 49 from rest and 147 for the handstand. The moving pull-up
still differs by 1.56 units in height. The Thailand panel catch matched
the catch tick, with a maximum vertical difference of 0.63 units over
155 samples.

The original chapel and backward rope jumps take 13 ticks from the
button press to free flight. Eleven ticks into flight, each has moved
347.66 units horizontally and 174.16 up. The forward rope transition
comes from the animation graph, not a separate recorded jump. Aimed
pole releases still differ: one measured flight took 47 ticks over
811.19 units here, versus 46 over 826.79 on Windows.

The eight measured Windows pickup, insertion and turn durations agree.
The Mediterranean ring catch still differs in rope length (1,949.35
versus 1,947.05 units in the checkpoint comparison). Timing matches
do not establish identical motion, camera, sound or rendering.

## Mediterranean eye door in older saves · 0.82.1

A yacht quicksave and the subsequent checkpoint 234 had saved the eye positions
but not the visibility of the matching symbols or handles. Before repair, all
three wheels drew every group. Diving from the same quicksave now shows three
eyes, four dashes and two empty side sockets (`34/ce/b6`, top/right/left).
The checkpoint shows just the right handle (`34/4e/b6`), with 971 installed
in 232 and 970 still loose. OpenGL and Vulkan with full RT agreed on that
checkpoint. `ProgressionReal.EyeDoorSolvedByItsHandles` also checks a save
before the symbols appear, both insertions, the solved opening and re-entry.

## Mediterranean, chapel and Arctic controls · 0.82.0 development

The side swim at the potion shelf passed 61 steps and 292 checks. The reverse
chapel order passed 74 steps and 442 checks, including saving during the
third pull of 4822, reloading it and returning to 4819. These were game runs
before the final message timing change, not a full campaign or Windows match.

In a separate control, script delivery moved checkpoint 9112 from tick 43149
to 43148. Socket 9123 was at time zero. On hammer 6948 the old position gave
84.04 units of clearance against an 85.01 contact threshold. Testing after
rider movement gave 152.20. Waiting 9.55 seconds before crossing survived;
letting go in the return path still delivered 12,345 damage.

## Release 0.80.0 and return paths

The [published AppImage](https://github.com/sergen213/openunderworld/releases/tag/v0.80.0)
passed both approaches to the eye gate, including checkpoint 779. These
are simulation checks with the named backend, not new visual captures.

| Route | Backend | Steps | Checks | Ticks | Simulation |
|---|---|---:|---:|---:|---|
| Both handles and the nine treasures | Vulkan | 45 | 226 | 28,969 | `40017f7093486562` |
| Drop and recover a handle | OpenGL | 33 | 204 | 14,672 | `f585a7c050eb9238` |

The later `ch16_spiral_recovery` run passed 20 steps and 120 checks in
8,350 ticks (`2eb851d7782b7ca5`). The player parked below the first thrall,
fell 8,921 units and died. Checkpoint 7403 returned bike 7229 to marker
7404. The rider mounted it and descended again. This checks the campaign
bike, not the separate Treasure Hunt spawn.

## Alternate routes and interruptions

* `ch13_calendar_retry`: 213 steps and 1,093 checks, 98,714 ticks, `f195046fb65c85ed`.
  From the Mexico chapter start, let the stairs close. Keep both inserts in place,
  cross the two pits back, stop the first outer ring short, then finish turning
  only that ring. Cross both pits again and reach checkpoint 6122 with 250 HP.
* `ch15_lower_chin`: 493 steps and 2,359 checks, 222,129 ticks, `d03d7697fc151149`.
  Starting at the trail, climb 5613 without pumping. Take 1245 and 1248, escape
  the thralls, clear the broken span and climb via the moved pillar to relic 5496.
  Hook 5612 from the hammer and return to the neck. Leaving triggers outlet 5593
  instead of 5594. Finish on the motorcycle in Jan Mayen. Both runs used the
  simulation runner, not a comparison of rendered camera frames.
* In a separate 34-step simulation the two weapon switches equipped Mjolnir.
  Its bolt broke 7868 on the bow. Taking that kit before the double stacks
  and continuing via the chimney brought three kits to the Arctic (208 checks).


* `ch17_timed_vaults` starts at the Jan Mayen tunnel. Climb all four tiers,
  slide the gate apart and wait for the first door to shut. Insert the pole
  for the relic instead. Loop north to 7227, take relic 7280 and the kit,
  release the door from inside, then return and retry the original lever.
  Ride through 7187, collect 7167 and kit 7171, escape and reach 7066.
  A separate, extended recording continued through the monastery save:
  451 steps, 2,652 checks, 287,814 ticks in `ou-game`, `c02e2129f7593583`.
  It finished with 37 treasures and two relics. On that ride the relic
  threshold had only about a third of a second to spare.
* The ordinary north route also exercised the side trip down the blue pool
  wall (6749). It recovered a weak grip on the return, used 6750 for the
  other crossing and climbed against chain 1576 before the hammer chamber.
  In Helheim it took the lower jar before the central loop, crossed beam
  2018 to the island and returned with the second jar. These were separate
  actions, not consecutive pickups.
* In Thailand, two courtyard attackers came down the stairs before the third
  joined. At the deep pit the approach ran from 387 through the broken beams
  to three poles. The arm descent moved 2063 to 0.524 radians before gem
  2388 entered 2060. The first wave at the broken statue and second behind
  the door were observed in combat, not inferred solely from spawn counts.
  The timing of the PC attacks was not measured.
* At the burning manor the bends leading to 973 cost 300 health per burn.
  A separate scuba run retained full air at the end of 32 submerged steps
  over 25,523 ticks. In the Kraken room the first use of the jammed switch
  issued the pillar-perching instruction. These checks cover runtime state
  and prompt delivery, not the appearance of the HUD.

## Joined input routes

### The thrones and the return to the bike

From the earned Xibalba save at 5704 the rider collects both clubs, turns the
seats, brings back the crusher, dark, razor and fire keys and pushes each freed
throne. The 109-step input recording passes 510 checks (59,146 ticks,
`8a25ef3c9b4b56fc`). Its save at 5736 starts the next run.

Parking on 5718 and walking onto 5717 triggers both plates, the throne sequence
and seal 5719. The same bike rides down through 5792 and the cave-ins. Lara
takes the Xibalba key, climbs through the gap and enters the pool, acquires
the belt and relic, returns for the buried pair and drops back beside the
parked bike. 143 steps, 592 checks, 50,607 ticks, `6d0cb7aec9f0b0d0`, checkpoint
5669, 10 treasures and one relic. The carved hall's authored cinematic moves
Lara once. These are consecutive saves, not a single session from the prologue.

### Andaman chimney

The alternate climb takes two rebounds from the deck, catches 1764 then 1763,
and takes the kit. It reaches 7666 at tick 4561 and 7557 at 10716. It enters
`l7_thin_ice` at 11434 (31 steps, 120 checks, `ca4e3bb3c64e45f2`).


These local simulation runs used the supplied PC data and normal controls.
A recording can begin at a chapter boundary or an earlier earned save. That
is not evidence that the previous chapter reached it. The simulation hashes
identify these runs, not expected hashes for future revisions. The older
Kraken routes below record intermediate stops during the investigation.

| Start → stop | Steps | Checks | Ticks | Simulation |
|---|---:|---:|---:|---|
| Manor chapter start → both calendars → trials → belt and relic → ride to Jan Mayen (23 treasures, 2 relics) | 662 | 3,145 | 287,525 | `36e893b30259ba91` |
| Southern Mexico chapter start → same exit on bike 5482 (10 treasures, 1 relic) | 486 | 2,330 | 218,785 | `4e9afb77dbfe9f79` |
| Earned map room ledge → two wall runs → Thai relic 2588 → grapple 2595 | 34 | 272 | 8,116 | `0ddf758e5d9e740a` |
| Earned council arrival 5704 after prologue → snow (55 treasures, 3 relics) | 275 | 1,236 | 124,868 | `ef88b3d8b02dc963` |
| Prologue → all 26 Mediterranean treasures and relic → both ship shafts → Thailand | 348 | 1,870 | 153,931 | `4ddc87df3502c9b3` |
| Saved after the Mediterranean relic → second yacht → smoke door 1294 | 51 | 313 | 29,846 | `4eb500f29883b7b1` |
| Thai yacht → first Shiva gem → 2086 | 199 | 703 | 66,815 | `934cc11942349c55` |
| Thai yacht → both gems → both pits → pagoda | 268 | 964 | 88,003 | `26ea465bc28a967f` |
| Earned pagoda save → upper doorway 1904 | 12 | 46 | 5,818 | `55c8592934d61ad7` |
| Upper doorway → first Shiva beam → open opposite bracket 2983 | 28 | 106 | 15,096 | `8880817467448a0b` |
| Upper doorway → both Shiva beams → statue activation at 2074 | 62 | 233 | 32,197 | `49a30428289f8bff` |
| Earned 2074 → Naga statue → shaft swing → gauntlet door 2624 | 11 | 36 | 3,558 | `289d58b2ba364979` |
| Earned 2769 → shrine → map bridge → both underwater gates → Manor | 103 | 312 | 29,241 | `718fafa51d9023bb` |
| Croft Manor crypt → departure → first calendar → 6123 | 241 | 1,161 | 97,722 | `8cea4f0011f773ef` |
| Earned crypt save → departure → first calendar → 4974 | 244 | 1,191 | 99,342 | `af8d8b764682a750` |
| From 4974 → headdress → west dismount | 88 | 382 | 36,827 | `9b3f3d38f89badad` |
| West dismount → align 6506 → log jump at 6128 | 32 | 180 | 16,489 | `66bcfddf3c720618` |
| From 6128 → ramp → remount at 6122 | 4 | 26 | 1,584 | `bddf19087f2e8cd9` |
| From 6122 → pits → lower pole 6016 | 8 | 48 | 2,265 | `8d015bb6f88f78c9` |
| Mexico chapter start → first calendar → temple stairs 4974 | 68 | 375 | 31,017 | `a0f8fd956fe7f615` |
| Mexico chapter start → upper temple → statue through floor (before dormant-marker correction) | 100 | 509 | 44,408 | `f05230c98ee99469` |
| Mexico chapter start → fallen statue → headdress at 4971 | 110 | 559 | 47,165 | `f6f5a5ca39ffb2ce` |
| Mexico → return to 6122 → wall rebound → weighted ledge → trial room | 211 | 1,079 | 90,849 | `0bc325f1f269196f` |
| Reload at the earned remount → all four keys and thrones | 109 | 510 | 59,146 | `8a25ef3c9b4b56fc` |
| Pool entrance → first serpent → chimney at 5499 | 30 | 133 | 8,644 | `72015ea82caeeb07` |
| Pool entrance → both drains → shield → screw → belt at 5548 | 68 | 275 | 19,155 | `49891b344e146400` |
| Pool entrance → belt → relic → rising water → 5669 | 110 | 416 | 30,062 | `7d152f9569eb59ae` |
| Pool entrance → belt and relic → treasures 5488/5489 → key 5695 → rubble 5660 | 130 | 505 | 38,086 | `c47420a1af563757` |
| Jan Mayen start → snapping pole → counterweight → second hammer | 116 | 684 | 81,911 | `13aad918854c2746` |
| Jan Mayen → stone weight → pull jam → hammer release | 127 | 759 | 87,704 | `1be8ff8dbd620408` |
| Jan Mayen → third hammer crossing | 136 | 821 | 92,235 | `d74ddeab8d1adb4d` |
| Jan Mayen ride → four locks → Valgrind gate → 7281 | 68 | 382 | 40,143 | `5bd772612e5042f7` |
| Same start → maze, pole lever and ledge 1603 at 7172 | 75 | 434 | 52,903 | `7def68d093d04a62` |
| Same start → hammer hall and reward jar 7066 | 77 | 447 | 56,191 | `2f90ecce8b8209d8` |
| Same start → collapsing walkway → snapping pole → beam 1563 | 83 | 485 | 59,798 | `98c9bc31339fdacd` |
| Arctic ice → both towers → relic → monastery and credits | 211 | 1,344 | 134,686 | `f435ef1c2a17eca2` |
| Andaman climb → Arctic → ending callback and save 8138 | 245 | 1,476 | 142,126 | `0196e02c4075d23f` |

The Manor route leaves through 4128 → 4108 → 4070 with all 13 treasures,
the relic and six save/load cycles. It keeps the same world through the
movie and bike transition. Mexico adds two treasures before the calendar.
The Thai route confirms that 2388 opens 2387 and 2400, not the other pair.
The movement replay from 2769 carried 28 treasures and one relic into
the shrine. It collected 27–30 of Thailand's 30 treasures, reached 2505
through the pole gate, refilled air in the pocket, turned the wheel at
2506 and fired 2564 → 2565. At the crypt it had 32 treasures and one
relic. The five map-room sound checks require the game runner and are not
in the 312 movement checks. This save is not a fresh Thai chapter start.

The rows from the earned crypt save to 6016 are successive **save continuations**.
They use ordinary movement, not placed starts. Do not count them as one uninterrupted
game process. At the crypt Lara carried 32 treasures and one relic, and on the ride
through the ramp she had 47 and two. The bike passed the gate during graph 5.
The entry sequence ran through 5481, 6410 and 6389 before graph 7. The Windows
Midgard 1 slot also records 6122. Neither this check nor the later Land 4 slot at
the same location establishes a matching timer in both directions.

The pool run starts at the room intro, not at the calendar. Lara crossed
the cracking span, turned the shield, hung from the second nostril pole
and wound down the screw from three sides without releasing the cable.
Trigger 5566 played 5548 and granted the belt. The earlier 5623 → 5547
is the introduction, not the reward.
In the longer recording Lara then reversed the screw, moved the pillar, climbed
the hammer and picked up 5496 with `hosted:3593`. The jaw grapple changed from
pull to swing. The surface rose from −2466.46 through −2236.96 to −1846.96 on
the climb. She jumped off beside the neck and escaped on foot to 5669, also
the checkpoint in the PC Land 3 save. This route does not supply a motorcycle.

The Arctic run uses four symbols, a return swing, the live relic save and
checkpoint 8261. After the two dodges and final support, the credits event
and end save at 8138 occur with 18 treasures and relic 8936. An earlier
17-treasure run separately exercised the archive and re-entry into Treasure
Hunt at `l1_seatop`. The earlier attacks reported an unsupported
input query. With held movement available to the tracker, the 245-step run
finished without script errors. See [the timer test](REVERSE_ENGINEERING.md#held-input-during-natlas-attacks)
and [separate menu replay](CHECKPOINT_VALIDATION.md#treasure-hunt).
Neither check watched the final movie or collected every reward.


### What the joined opening checks

`tools/puzzle-campaign.py ch03_west_walkway` starts at chapter zero.
There are no placed starts or script faults in the 348-step report. Lara
loaded her own quicksave after taking relic 321, returned to the ship with
26 treasures, caught the chain 222 units higher than on the isolated ship
recording and stood on the same rail (local Z 5425.94). The escape through
both shafts fired 1005 then 2562, ending in `l2_cliffclimb`. Movie playback
was off. These are event and progression checks, not a review of the films.

### Windows movement comparison

Of 14 supplied Windows takes played against the native chart, six matched
the complete state sequence. They were `hang_grab`, the three `lad_a234`
takes, `jh_stick_jump_wall` and `tr_pole_grab`. The last differed by up to
11 ticks and 90° in yaw. A state match does **not** establish pose parity.
`t1155_pullup` matched only to tick 174 and is not counted. Two other takes
were truncated. `kraken_run_up_slope` had an unmarked drag at tick one and
`mh_swing` already disagreed at tick zero. The 941 hurdle, 476 side jump
and 2054 wall entry diverged at the first, fourth and first transitions
respectively after their common states. Exact input edge timing was not
recorded for these takes; a clean matched-start capture is still needed.

### Solved eye opening

Both recordings start on the yacht, turn the fitted handles and swim into
`l1_norse_hallway_a` at checkpoint 779. The four-turn route passes 226 checks in
45 steps (28,969 ticks, `40017f7093486562`); handle recovery and seven turns pass
204 in 33 steps (14,672 ticks, `f585a7c050eb9238`). These are gameplay runs, not
teleports to an already open door.

After loading a save earned before the last turn, one press drives the right
wheel from the first stop to the second. The opening is still closed at +440
ticks, partway open at +766 and clear at +989. Before the correction the same
view at tick 22,355 showed a solid wedge across the right side of the throat
and a hole at the bottom. The visibility masks were identical. At the player's
reported position (10421, −2191, −41758) both OpenGL and full-RT Vulkan now
show a clear passage, including on a solved save from before the correction.
The seven-turn recording also clears it after the left wheel wraps to zero.
`ProgressionReal.EyeDoorSolvedByItsHandles` checks the pose during a turn,
restoration, collision and the crossing. See [the PC comparison](REVERSE_ENGINEERING.md#why-the-right-eye-blocked-the-passage).

**Last-turn input.** On each earned approach, 10 input variations used the
normal input mapping with an isolated keyboard and mouse and a virtual
controller. Interact was E or Y; middle mouse required rebinding. A single
press, rapid repeats, a held button, an attempted interruption and disconnect
or reconnect never generated an extra turn. In all 20 runs Lara was released
at tick 151 and the opening completed once at tick 967. She could swim away
while it opened. These tests cover input, not rendering or a physical gamepad.
See [reload and death checks](CHECKPOINT_VALIDATION.md#reloading-the-mediterranean-eye-door).

### Eye-door handle contact

The 28-step yacht recording (`13ff2b8981faddcc`, 22,343 ticks) sampled
the skinned hands, not just animation names. Distances are game units.
The wrist pivot sits inside the arm. Its distance from a grip is not a
gap between the visible hand and the handle.

| Action | Three consecutive ticks | Wrist to grip | Hand surface to grip |
|---|---|---|---|
| Pickup, left | 16,544–16,546 | 93.26 → 86.76 → 87.56 | 0.013 → 0.006 → 0.012 |
| Insertion, right | 19,283–19,285 | 84.52 → 88.47 → 88.37 | 0.021 → 0.002 → 0.002 |

During the turn, the gaps reached 3.205 and 3.392 at tick 20,785.
This measures Linux contact only. It does not establish the PC wrist pose,
foot placement or the need for a change to the IK solver.

### Shiva beam rendering

Both the Fan and Long paths showed all five beam segments on Vulkan with
RT off and full. Each pair agreed on the simulation: `f115efd0b34bd0d6`
at tick 13,184 and `80ea2fd69e4dfe6b` at tick 13,808 respectively.
The four original captures showed repeated gaps. After correcting the
[strip coordinates](REVERSE_ENGINEERING.md#shivas-beams-and-the-tower-descent),
both views showed continuous beams with RT off and full. The JSONL traces
remained byte-identical within each view across both builds and both
settings. The full runs built 6,267 BLAS each; the off runs built none.
This is not a pixel comparison with the Windows version.

## Kraken hall

**Local Release build, after 0.79.0.** The [joined recording](../../tools/puzzle-campaign.py)
starts in the burning manor. It passed **158 steps and 731 checks** in 62,510
simulation ticks (`193743f89027c6c8`), with no fixtures, reloads, deaths or
script faults. It ends at checkpoint **58** in `l1_kraken_room` with 14
treasures and three health packs. It does not complete Niflheim.

1. The prologue transitions to the yacht. Both handles, three discs, the
   return from the shelf, pole, two serpent pulls and both plates lead to 633.
2. The [Niflheim leg](../../tests/routes/niflheim.json) crosses the pits,
   collects packs 596 and 320 and treasures 11–13. Plane 399 activates scene
   84. `045_med_kraken` plays 2,161 frames before control returns.
3. The next three side jumps reach 98, 100 and 99. The slide ends without
   damage. Jar 317 yields treasure 14 at pickup frame 32.
4. From the lower floor Lara climbs 1,896 units, jumps out of a slide, catches
   pole 152, moves along it and swings to 128. Two reaches and the inside
   corner lead to the jammed switch 57. The column remains upright.
5. Dropping back to the floor costs 599.2 of 700 health. A mounted pull
   produces `joint:32:18`, followed by `script:32:64` and `script:33:80`
   during the fall. Gear 32 sections 12 and 0 end at 1 and 2. Both chains
   stay locked. The return to operate the freed switch remains unrecorded.

The position-jump counter is nonzero only at the prologue handoff (1),
yacht scene (2), ruin scene (2) and Kraken intro (2). It is zero during
the climb, swing, fall and pull. The minimum health over the run is 100.
The simulation-only run records sound requests, not audible playback.
It plays in-engine scenes but does not validate movies or screen output.

### Pull before climbing

`ch03_west_walkway` takes the same path from the fire to the lower room.
From the foot of the steps, face the ring on the pillar, grapple and hold
Interact. After the impact return to the steps, climb, slide to the pole and
use 57. This avoids the high drop. The recording continues across the hall
to the second gear. All **168 steps / 809 checks** passed in 68,627 ticks
(`af34cc760f2a9516`) without a placed start, reload, death or script fault.
The two recordings share the same climb and pillar input segments.

The lever plays `use:2605`. The call sequence includes `32:55`, `30:63`,
`33:70`, `27:55`, with sound request `script:33:48`. Gear 32 section 0
leaves 2 for 8 for **one tick**, then moves for 19.01 seconds and settles
at 3. Platform 27 ends at `[1, 6, 1, 1]`. Switch 57 ends in script state 2.
Checkpoint 58 is saved. [Handholds 6–9](REVERSE_ENGINEERING.md#whose-handholds-disappear-when-the-west-gear-moves)
exist and are enabled before the switch, then disabled in live collision.
A missing box or an aborted script fails the suite.

### Across the statue to the second gear

Run down the west walkway. Jump slightly right to the statue's fingers,
then left onto the round platform. Running straight off the walkway
instead falls into the water. The recorded landings in room coordinates
are (−3214, −11857, 2169) and (−1121, −11453, 2084). Both have a running
jump and landing animation and finish on solid ground.

Walk around the central post. At the far end leave the bridge to the
south and go around the tentacle, not over the hole in the floor.
The first use of 55 gives `36:56 → 55:58` and leaves platform section 1
at 6. After that reset, grapple 36 and hold Interact. Joint 0 locks at
518.34 inside the 512–537 watch. The rope releases. Use 55 again:
`36:56 → 30:62 → 33:71 → 27:55`, sound requests `script:33:48` and
`script:33:80`, then checkpoint 56. Both gears settle at 3. Platform
27 ends at `[1, 5, 1, 1]`, both links intact. Health remains 700, with 14
treasures and three packs. No damage or relocation during the crossing.
The return along the statue's arm to switch 30 is not in this run.


Reproduce with `ctest --test-dir build -R '^game_selftest_ch03_west_walkway$'`
or use `build/ch03_west_walkway.json` in place of `build/campaign_yacht.json`
with `--report-objects 27,28,29,30,32,33,36,55,56,57,58`. The [quicksave test](CHECKPOINT_VALIDATION.md#quicksave-at-58-use-a-pack-reload)
is on the other branch, after trying the jammed switch.

To reproduce with Python available when configuring CMake, use a writable
scratch directory outside the original game. `$B` is the build directory
and `$OU_GAME_DIR` points at the original PC installation.

```sh
out=$(mktemp -d)
XDG_CONFIG_HOME="$out/config" XDG_DATA_HOME="$out/data" XDG_STATE_HOME="$out/state" \
  "$B/ou-game" --game-dir "$OU_GAME_DIR" --renderer opengl --rt off \
  --preset enhanced --no-audio --sync-loads --no-movies --no-vsync --no-overlay \
  --draw-last --render-hz 60 --self-test "$B/campaign_yacht.json" \
  --self-test-report "$out/route.json" --puzzle-log "$out/ticks.jsonl" \
  --report-objects 231,232,233,970,971,743,748,749,750,751,752,753,696,633,634,593,594,595,596,314,320,410,84
```

### Matched original inputs and limits

`tools/puzzle-wine.py` compared that tick log against eight original GOG
captures. The recordings identify matching actions, **not identical starts**.
Both pickups lasted 78 ticks each, both insertions 151 each and all four
turns 145 each on both platforms. The two insertions ended within 0.05
units of the PC position. The largest position error *during* a clip was
505.11 units (`insert970`); the largest yaw error was 121.19° (`leftTurn`).
The second right turn stayed within 0.46 units. The three available weight
channels agreed. Held-object samples were absent. The timing result alone
does not establish hand or body alignment.

From the folder containing the original TSVs, with `R` pointing at the source:

```sh
python3 "$R/tools/puzzle-wine.py" "$out/ticks.jsonl" \
  --window 1297 hosted:2672 collect971.tsv --window 1303 hosted:2675 insert971.tsv \
  --window 1297 hosted:2672 collect970.tsv --window 1303 hosted:2675 insert970.tsv \
  --window 1409 use:2671 topClose.tsv --window 1409 use:2671 leftTurn.tsv \
  --window 1409 use:2671 rightTurn.tsv --window 1409 use:2671 rightTwice.tsv
```

### Traversal and recovery

- `Game.HurdleUsesReachableFloorOnStackedLedges` checks both grounded and
  jumping approaches. A low obstacle on an upper floor must not carry the
  player from the floor below. PC query 96 (`lara.drm` entries `0x2BF54` and
  `0x2C0C0`, predicate `tru.exe` `0x725870`) compares height with the query
  origin, independently of the obstacle's height above its own floor.
- `ch06_hallway_roll`: 66 checks, 3,444 ticks. From bar 251 through holds
  213 and 228, a right reach settles on ladder 234. Climbing reaches z 1157.
  The second shaft is a separate start.
- `ch21_platform_ride`: 122 checks, 6,072 ticks. Contact at 8160, payout
  and descent to 8180 have zero displacements flagged. The player collects
  8171 and reaches the first support and checkpoint 8178. Earlier scene
  placements and the orbit restore are separate from the descent.
- The [weight-pole checks](PHYSICS_VALIDATION.md#weight-of-an-inserted-pole)
  and [save checks](CHECKPOINT_VALIDATION.md) are subsystem evidence. No
  placed start or isolated restoration extends the continuous run above.


### Local regression and rendering checks · 2026-12-17

Run each command with a separate writable profile, the original game
directory and the same Release build. These runs used OpenGL, RT off
and `--render-hz 60` with the default fixed simulation tick.

| Command | Scenarios passed | Steps | Checks | Chapter input / local input / fixture |
|---|---:|---:|---:|---:|
| `--self-test-puzzles puzzles.json` | 123/123 | 1,346 | 6,054 | 17 / 10 / 96 |
| `--self-test gameplay.json` | 158/158 | 1,518 | 6,640 | 18 / 11 / 129 |

The 123 puzzle cases are included in the gameplay set. Every shared
simulation hash matched. Neither report skipped a case or recorded a
script failure. The [live save at 56](CHECKPOINT_VALIDATION.md#quicksave-at-56-after-both-gears)
is a separate run. The route comparison tests passed 4/4. The focused
native checks covered 83 distinct tests including construction, movement,
puzzle logic and persistence. These counts are **not** counts of completed
puzzles. Both reports set `campaign_parity_verified` to false.

### Other gameplay regressions

- `ch04_kraken_swing` lands on the return at tick 218. It no longer
  pays out rope while standing on the far ledge.
- `ch07_thailand_route` uses a hang and drop from the boat to platform
  382, 57.55 units below deck. The old vault used a different floor.
  The route passed 96 steps / 304 checks in 33,105 ticks (`1f6b22d7a95a66f8`).
- `ch13_ballcourt_pole_gate` rolls under gate 6505 while it closes, with
  no health loss. It reaches 6388 with the door down: 11 steps / 52 checks.
  See [lever travel and timing](PHYSICS_VALIDATION.md#the-closing-gate-in-xibalba).

The lift-switch test in Bhogavati drew the scene in a private KWin
session at OpenGL 30, 60, 120, 144, 165, 240, variable and uncapped rates,
plus Vulkan 60 with RT off and full. All ten runs took 392 simulation
ticks, hash `1b30d9e95ab30288`. `tools/puzzle-compare.py` found no change
against the 60 Hz control. Variable pacing dropped 26 presentation frames,
uncapped dropped one. These are not missing simulation ticks.

The separate fan recovery replay took 3,149 ticks (`39a3c20f2c007cbd`)
under Vulkan 60 with RT inactive and active. This checks the unlit
recovery, not the completed reflection puzzle or every lighting mode.

## 0.79.1 release testing · 2026-12-17 UTC

The signed Linux AppImage from `29d0cd8812` passed both Mediterranean gate
routes. Each began on the yacht and swam through the solved door to 779. Neither
reported a script failure. These results use the published build, separate
from the [development captures](#solved-eye-opening).

| Renderer and controls | Checks | Ticks | Simulation hash |
|---|---:|---:|---|
| Vulkan, four turns | 226 | 28,969 | `cc8c791f4262227e` |
| OpenGL, handle recovery and seven turns | 204 | 14,661 | `2311f3c2c36964f9` |

The six focused tests also passed in a clean release build, including reload
at the last tick of the camera reveal. The signed update manifest, AppImage,
checksum and delta file matched their downloads.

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
