# PC puzzle and route inventory

Use the section link to look up an action, object, relevant code and previous test evidence in
`docs/matrix/`. The IDs in the first column belong to that index. They cover routes and consequences as
well as mechanisms. Counting rows as individual puzzles would inflate the total. The
[parity matrix](PUZZLE_PARITY_MATRIX.md) tracks current evidence and exceptions. A sequence making
progress in a single test does not establish the rest of the chapter.

The reference is the Windows route in [Stella's chapter directory](https://tombraiders.net/stella/walks/TR8walk/)
and the corresponding PC executable. Regional treasure numbers continue between sections.
Checkpoint identifiers are listed in [CHECKPOINTS.md](../CHECKPOINTS.md). The chapter number used
on the command line is different from the 01–21 section index.

## Prologue and Mediterranean Sea

The [joined input route](../../tools/puzzle-campaign.py) has one start, in the
burning manor. The [Niflheim continuation](../../tests/routes/niflheim.json)
covers the return from the jar shelf, checkpoints 634 and 593, the curved
crawl, the pit climb, pack 596, jar 595, checkpoint 594, pack 320 and jar 314.
After checkpoint 75 it plays the Kraken intro, takes the low route to jar 317,
climbs to the jammed switch 57 and drops to grapple the pillar of gear 32.
It ends at checkpoint 58. The second continuous route, `ch03_west_walkway`,
pulls from the entrance before climbing. It operates 57, jumps from the
west walkway to the statue's fingers and the disk, then crosses to 55.
A jammed try, ring pull and second try finish both gears at checkpoint 56.
From there the second recording follows the left arm to switch 30. It
aims at both chains, takes treasure 15 above the switch and dives. The two
submerged pickups, wading pickup and two jar pickups bring the count to 19.
Switch 498 opens the exit. The handholds, beam and low passage lead to the tomb.
The high route with the tentacle attack and the pit fall remain separate checks.

The [Norse Connection route](../../tests/routes/norse_connection.json) continues
from the entrance cinematic, not a placed character. Throw both blocks through
the door, roll under the shutter and use the two plates and grapple. Take 20–23,
cross the broken columns, take 24 in the passage and swing on ring 309. Treasure
25, the kit, pole 324, the two gaps over the entrance and treasure 26 lead to
relic 321. The return via the left wall uses different holds from the approach.
The round hole under the first pool leads back through the solved eye door to
the yacht. See [run boundaries](TEST_RESULTS.md) for which legs were joined.

The joined boarding route takes the anchor from the second yacht. A higher
grab shortens the climb by 222 units without changing the rail. In the
sinking ship, traverse from ladder to valve, cross the divider from Z 5799
to 6048, then climb through the second shaft. The final jump must trigger
both the escape and the Thailand yacht arrival. A start inside the ship
cannot establish that sequence.

The eye door has two recorded solutions. In the [four-turn route](../../tests/selftests/ch02_avalon_eyes_and_treasures.json)
fit both handles and turn top, left, right, right. In the [seven-turn route](../../tests/selftests/ch02_avalon_handle_recovery.json)
fit the right handle first, turn right twice and top once, then fit the left handle.
Turn left, top, left, left. The left disk finishes in a different orientation.
Both routes check the display and the passage into the next unit. The
[opening regression](TEST_RESULTS.md#solved-eye-opening) also checks the wheel
positions: correct hidden groups alone do not prove a clear opening.

| Section and detailed rows | Required chain | Optional routes, failure and recovery |
|---|---|---|
| [C01 · No Illusions](../matrix/01_prologue.md) · 01–16 | Escape the fire, use the handle, crawl under debris, grapple the obstruction, traverse the broken ledge, move the chest, cross the collapsing floor, swing and descend to the hall scene. | Check the health pickup, fire and fall deaths, dropping from the rope, releasing the chest and restarting on either side of the collapse. The hall starts the flashback. |
| [C02 · The Path to Avalon](../matrix/02_path_to_avalon.md) · 01–32 | Dive from the yacht. Retrieve both handles, carry them to the sockets, turn the coupled disks, cross the flooded passage, pass the tentacle and leave the water. At the serpent door, put the collapsed head and blocks on their plates before using the center switch. | Treasures 1–6 in the outer ruins, 7 in the passage, 8 in an urn, 9 on the pool bed and 10 above it. Test the alternate handle order, dropping a handle, pre-insertion turns, pole route, ledge route, early lever, releasing a plate and returning. |
| [C03 · Niflheim](../matrix/03_niflheim.md) · 01–36 | Reach both machinery rooms. Pull the supports and gear, operate the side mechanisms, traverse the moving structure and raise the suspended disk. Break the links, verify the fall, removal of the obstruction and underwater exit. Climb away through the timed escape. | Check the tentacle hazard, cave and jar pickups, premature damage, approach from either side, wall jumps, optional dive, beam recovery and falling into the chamber. |
| [C04 · The Norse Connection](../matrix/04_norse_connection.md) · 01–25 | Enter the side room, move both weights through the opening, hold down the two plates and pull the door while standing on the other plate. Confirm the gauntlet scene, changed route and return to the yacht. | Check a single block, a displaced weight, rolling under the closing door, the perch and pillar route, optional jars, the collapsing route and the detour to the first relic. |
| [C05 · God of Thunder](../matrix/05_god_of_thunder.md) · 01–20 | Board the freighter, climb the containers, reach the aft door, follow the proximity doors down through the engine room and take the correct branch to the scene. | Exercise both container routes, the dive point, health pickups, generator volumes, cover and return through the passage. Check each door before and after its trigger. |
| [C06 · Realm of the Dead](../matrix/06_realm_of_the_dead.md) · 01–14 | Leave the cell, clear the blocked passage as the ship rolls, avoid the falling debris and use the exposed holds, valves, ladders and pipes in the two shafts. Reach the rescue scene. | Check fire and slow motion, missed catches and ladder transfers after the roll. Verify the actual environmental changes before attributing an escape deadline to the water. |

## Thailand and Croft Manor

| Section and detailed rows | Required chain | Optional routes, failure and recovery |
|---|---|---|
| [C07 · The Remnants](../matrix/07_remnants.md) · 01–57 | Swim to the cliff, scale the facade, cross the grapple gap, descend to the streambed, climb the upper ruins and negotiate the pit and wall jumps to the lift. | Cove and cave items, return from a missed pole, dive point, both courtyard approaches to treasure 9, combat interruptions and falls from the upper hall. |
| [C08 · Bhogavati](../matrix/08_bhogavati.md) · 01–64 | Release both lift restraints with the grapple and pole, pull the switch and survive the fall. Take both gems, open the return routes, operate Shiva's pans and cage, fit the gems, move both fan statues along the tracks, check the crystal and Kali passage, then topple the naga. | Check the locked lift, either restraint first, pole extraction and reuse, gem return paths, both pit routes, pan reset and cage wedging, each single reflection, fan regrips, the recovery route and treasures through 25. |
| [C09 · The Ancient World](../matrix/09_ancient_world.md) · 01–18 | Descend the new shaft, arrest the fall, use the gauntlet door, reach the map and reposition the carved wall and bridge by the rim and ring. Verify the exit alignment. | Inspect the spider trigger, side jars, partial push, hanging transfers, upper walkway, the relic alignment and changing the bridge again after collection. |
| [C10 · A Puppet No Longer](../matrix/10_puppet_no_longer.md) · 01–12 | Cross the broken approach, wall-run and jump, use the pole to reach the opening, dive through the tunnel, operate the underwater doors and surface at the boat. | Check wall-run retries, missed jumps into the pool, air and return paths, optional underwater pickups and the chapter transition. |
| [C11 · Protected by the Dead](../matrix/11_protected_by_the_dead.md) · 01–36 | Cross the crypt and scaffolding, move the pole and blocks through the side rooms, keep the furnace lit and align the angel silhouettes. Retract both bars, open the timed doors and make the run. Continue through the study and pillar puzzle to the burning manor and tech room. | Verify pole retrieval, one and two weights, side gates and relic access, single correct window, expired turnstile, retry, optional pillar route, urns and the altered return through the prologue rooms. |

## Southern Mexico

Track the two calendars separately. The head fits 5477; the headdress taken from the
temple fits 6506. Aligning the linked rings is not the end: disengage, correct the
centre, re-engage and race the bike back through the opening controlled by 5464.
The [recorded course](../../tests/selftests/ch12_trailstart_ride_in.json) reaches
6122, then uses the motorcycle, lower pole, rebound, upper pole and weighted ledge
in the spike hallway. The return uses that hallway from the opposite side.

In the pool, the 5547 introduction does not award the belt. The 5548 event does.
Use the gear to reverse the screw and move the pillar, climb the hammer and take
5496. Catching the slab makes the upper serpent jaw usable again. Releasing that
jaw by hanging from the cable starts the rise; the escape is to the rock beside
the neck and out to 5669. See the [saved poses](PHYSICS_VALIDATION.md#saved-mechanism-poses)
for the two drains, screw and calendars.

| Section and detailed rows | Required chain | Optional routes, failure and recovery |
|---|---|---|
| [C12 · The Unnamed Days](../matrix/12_unnamed_days.md) · 01–19 | Cross the first pit by motorcycle, hook the ring from the window, back over the sill, swing through the raised gate, obtain the jaguar head and ride to the first calendar. | Check [the exit trigger and delayed return](REVERSE_ENGINEERING.md#mexico-window-lever), detachment, re-grappling, panther encounters, side urns, the missed jump and dismounting on either side. |
| [C13 · Xibalba](../matrix/13_xibalba.md) · 01–44 | Fit the head, engage and disengage the rings with the two controls. Retrieve the skull through the cracked floor route, reach the second building with the block and pole and align its calendar. Ride through the opened ballcourt before it closes. | Inspect each ring in isolation, the unaligned state, both approaches, returns from the tomb, optional paths and pickups. After a timeout, restore alignment at the affected calendar and repeat the ride. |
| [C14 · The Midgard Serpent](../matrix/14_midgard_serpent.md) · 01–57 | Jump the pits and raise the ramps. Replace the missing clubs and turn the seated figures. Complete the crushers, flame jets, jaguar passage and blades, return all four keys, move the thrones and weight both pads with rider and motorcycle. Continue to the eitr pool, lower both serpents, move the blocks and operate the screw to reach the belt. | Each trial has a separate return path. Test the moving crusher and rescue block, flame poles, hidden jaguar pickups, blade windows, alternative trial orders, a missing key, partial throne travel, falling into eitr and both liquid height changes. |
| [C15 · Land of the Dead](../matrix/15_land_of_the_dead.md) · 01–21 | Use the belt, pillar and screw mechanism to leave the chamber. Restore the route while the eitr rises, recover the key and motorcycle, raise the ramps on the return journey and open the exit. | Inspect the relic route behind the hammer, both escape paths, interrupted flood and missed jumps. The key socket and switch must both matter. |

## Jan Mayen Island and Andaman Sea

| Section and detailed rows | Required chain | Optional routes, failure and recovery |
|---|---|---|
| [C16 · Gate of the Dead](../matrix/16_gate_of_the_dead.md) · 01–23 | Pass the first heavy door, descend the spiral, insert the three blocks and align the base and upper locks. Track the moving rings, pole transfers, steam and gate response. | Test partial insertion, each symbol and alignment in both directions, alternate lock order, steam knockback, the shortcut, tier pickups and the spiral checkpoint. |
| [C17 · Valhalla](../matrix/17_valhalla.md) · 01–70 | Descend the tower and open Valgrind. Navigate the maze, cross the failing bridge and use moving counterweights, chains, rollers and hammers. Free the jam with the block, transfer between machinery rooms and reach the hammer scene. | Check both optional timed doors by motorcycle, block and pole staging, retry after expiry, the relic, maze dead ends, rotating pickups, alternate machinery paths and recovery after falling. |
| [C18 · Rituals Old](../matrix/18_rituals_old.md) · 01–18 | Use the acquired hammer on the second ship, clear the route past the breakable cover and deck encounters, reach the stern, descend through the proximity doors and trigger the final hallway scene. | Check early or delayed encounter triggers, both container climbs, deck pickups and the distinction between this vessel's state and C05. |

## Arctic Sea and replay

| Section and detailed rows | Required chain | Optional routes, failure and recovery |
|---|---|---|
| [C19 · Helheim](../matrix/19_helheim.md) · 01–33 | Dive below the ice, operate the intact statue wheels and clear the restraining swords. Visit both towers and the submerged side passages. Obtain and place the four stones, operate the wheel, cross the drawbridge and reach the portal via the flooded maze and islands. | Test interacting before the locks clear, different stone orders, diving back from the towers, trench and broken-statue pickups, submerged passages, secondary encounters and the portal scene. |
| [C20 · Yggdrasil](../matrix/20_yggdrasil.md) · 01–21 | Follow the open portal, descend the slides, avoid the eitr, traverse the halls and reach the final chamber. | Before leaving, activate the timed symbols for the relic, check stream shutoff and return routes, retry after death in another order and verify maximum health. |
| [C21 · Out of Time](../matrix/21_out_of_time.md) · 01–25 | Rappel down, move the blocking supports, ride the rotating platforms, traverse and break the exposed nodes, pull down the remaining wall, survive both timed dodges and take the moving hold to the last node. | Check inaccessible nodes, partial rotations, missed transfers, flames and falls, order of destruction, end scenes, credits and the completion save. |
| [Treasure Hunt](CHECKPOINT_VALIDATION.md#treasure-hunt) | Start from a completed campaign, select a region, restore its solved environment and retain collected items. Return for previously missed treasures and relics, save and reload. | Revisit solved hubs, replay a collected item, change region and reload the campaign save independently. Track maximum health and reward totals. A constructed profile validates serialization only. |

For runtime observations see [reverse engineering](REVERSE_ENGINEERING.md), [physics](PHYSICS_VALIDATION.md)
and [checkpoint validation](CHECKPOINT_VALIDATION.md). An inventory entry records a dependency to examine.
It does not certify a complete chapter or identify every possible alternative.
