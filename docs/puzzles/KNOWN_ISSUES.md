# Open puzzle checks

The [route matrix](PUZZLE_PARITY_MATRIX.md) records the current scope. A failed recording can indicate
an input error, an incomplete mechanic or a difference from the Windows route. Only a repeated failure
with the intended inputs establishes a blocker. A test that starts in a later room does not resolve an
earlier gap.

## Where continuous play stops

| Section | Reproduction or evidence gap | Next check |
|---|---|---|
| C01–02 | The [continuous run](TEST_RESULTS.md#continuous-input-from-the-manor) reaches checkpoint 633 with ten treasures. It plays the in-engine scenes with audio output disabled. The 0.77.0 tick log misses the initial activation of 696 during playback. | Compare PC handoffs, camera and sound mix. Check event capture across nested script ticks. |
| C02-12 | Ctrl descends with the held item. The PC guide also describes firing to let go. The ground release path in `World::meleeInput` does not prove the underwater case. | Record an underwater firing attempt with 970 held and a repeat after picking it up again. |
| C02-09–13 | Both insertions last 151 ticks but the native player ends about 45.5 units farther along X. Y and Z agree within 0.03. At the right socket the PC starts moving back at tick 133 of the recording while the alignment target is still ahead. | Check the proxy shape against the door during S1303. Repeat both approaches and verify the grip through transfer. |
| C02-24–27 | On the return from shelf 187, approaching the edge of the sloping stone around (36860, −20040) can leave the player below the incline. The centre route around (37000, −20200) reaches the corner. | Compare the side of the ramp and the swim climb-out against the PC. Test the alternative three-pole climb separately. |
| C02-29–32 | The native pull accepts five 220 ms presses. Four 100 ms taps did not release 751. One second of accumulated input remains an estimate. | Measure the PC tug and detachment events, then compare plate contacts and block placement at each presentation rate. |
| C03–06 | The gear rooms, Kraken sequence, tomb, ship deck, timed corridor and sinking ship have separate tests. | Link entry, grapple, breakage, reward and return through the yacht. Verify the optional beam move C03-31. |
| C07–10 | The coastal route reaches the Bhogavati approach. The west-wall recording reaches 717. The next corner to 473 is still open. The C09 panel route has a 3–6 tick catch discrepancy. The C10 track at 2664 needs another high-end traversal test. | Check corner eligibility against the PC grip and facing. Compare the same frame on both statue arms before crossing the hub. |
| C11 | The crypt and the two pole mounts have separate coverage. The gallery continuation, shadow puzzle, relic and escape have not been joined. | Check reward 3 and save on the upper scaffolding, then reach both pressure pads. Verify the alternative thrall route C11-27. |
| C12–15 | The Mexico gate return, timed calendar-to-bike run, every permutation of trial objects, wind-up screw 5611 and return from the belt room still need a continuous comparison. | Restore on opposite sides of each timed gate and verify its timer, collision and bike pose. |
| C16–17 | The tunnel ride and door are covered. The tower, steam hit and optional vaults have no complete replay from the ride. | Compare contact timing while riding the tower, including a missed catch at the steam jet. |
| C18 | The chapter route reaches the triple stack. It has not continued through checkpoint 7666 to the engine hall. | Check the first aid kit, upper-deck return, backtracking and reinforcement triggers. |
| C19–21 | The towers, underwater mechanisms, rune sequence, moving platforms and ending handlers have individual tests. The upper reward routes, relic and destruction order lack a single ice-to-ending run. | Track the bridge and towers from the dive. Replay platform pickups and the final support after restoring each stage. |

## Arctic Sea message order

In an earlier pair of runs, `ch19_thin_ice_dive` recorded `-11:24` and `-23:24` in both
orders after `9071:61`. Both reached checkpoint 9094 and the same final state. The test
checks the named wheels but leaves the order of the auxiliary calls open. The native
subscriber loop in `Runtime::deliverMessage` follows program addresses. On PC the
channel appends subscribers at `0x5D0796` or `0x5D07BC` and walks the list from its head
at `0x5D06A5`. Compare the actual call sequences after separate launches and after reload.

## Cross-cutting gaps

- **Lighting.** The Thai beam graph has deterministic tests. Compare both rendered paths with RT on
  and off at the exact watch boundaries. A graph value alone cannot verify beam placement.
- **Interaction.** Clip requests, markers and object transfer do not measure both wrists and feet on
  every mesh. Sample hand-to-marker error and camera cuts when picking up and seating a handle.
- **Replay.** The six Treasure Hunt entries and persistent archive have fixtures. A full campaign
  followed by all six revisits and optional pickups remains open.
- **Presentation.** Fast replays can suppress intermediate draws, movie decoding and sound output.
  Check audible alignment, vibration, sparks, water and camera paths separately from the event logs.
- **Persistence.** See [checkpoint evidence](CHECKPOINT_VALIDATION.md). Test the live controller during
  a buffered move and pending breakage in addition to the checkpoint reached after each action.
