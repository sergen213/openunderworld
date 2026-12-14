# Open puzzle checks

The [route matrix](PUZZLE_PARITY_MATRIX.md) records the current scope. A failed recording can indicate
an input error, an incomplete mechanic or a difference from the Windows route. Only a repeated failure
with the intended inputs establishes a blocker. A test that starts in a later room does not resolve an
earlier gap.

## Where continuous play stops

| Section | Reproduction or evidence gap | Next check |
|---|---|---|
| C01–03 | The [continuous run](TEST_RESULTS.md#into-the-niflheim-alcove) passes checkpoint 633 and collects treasure 11. It plays the in-engine scenes with audio output disabled and records the activation of 696 during playback. | Compare PC handoffs, camera and sound mix. Continue through the low tunnel to the second pit. |
| C02-12 | Fire releases 971. Aiming alone retains it. The drop and fresh restore checks cover the fall and retrieval. Horizontal travel after contact depends on the starting pose. | Compare the same moving release on the slope and beside the pedestal with 970. |
| C02-09–13 | The 45.5-unit X error in 0.77.0 came from using the swim sphere during insertion. Four matched starts now agree to 0.05 on exit X. Pickup entrances still differ between the route recordings. | Match the starting swim velocity, grip and camera through pickup and the two insertion approaches. |
| C02-24–27 | The [corner jump](REVERSE_ENGINEERING.md#jump-from-the-pool-corner) clears the step from four PC starts. Its landing and timing still differ. On the return from shelf 187, approaching the side around (36860, −20040) can leave the player below the incline. The centre route around (37000, −20200) reaches the corner. | Compare the side approach and swim climb-out from the same settled position. Test the alternative three-pole climb separately. |
| C02-29–32 | In 0.78.0 a held Interact releases 751 and four short taps fail. The [PC recordings](REVERSE_ENGINEERING.md#gog-pc-pull-recordings) show the opposite. Two 13-tick strokes also work on PC. | Replace the one-second threshold with the measured stroke and let the linked rail drive the release event. Compare pad contacts and reloads. |
| C03–06 | The gear rooms, Kraken sequence, tomb, ship deck, timed corridor and sinking ship have separate tests. | Link entry, grapple, breakage, reward and return through the yacht. Verify the optional beam move C03-31. |
| C07–10 | The coastal route reaches the Bhogavati approach. The west-wall recording reaches 717. The next corner to 473 is still open. The C09 panel route has a 3–6 tick catch discrepancy. The C10 track at 2664 needs another high-end traversal test. | Check corner eligibility against the PC grip and facing. Compare the same frame on both statue arms before crossing the hub. |
| C11 | The crypt and the two pole mounts have separate coverage. The gallery continuation, shadow puzzle, relic and escape have not been joined. | Check reward 3 and save on the upper scaffolding, then reach both pressure pads. Verify the alternative thrall route C11-27. |
| C12-07–08 | The 0.78.0 porch fixture can drive post 6695 by holding Interact below the window. The original [trigger script](REVERSE_ENGINEERING.md#mexico-window-lever) checks the attached rope on leaving volume 6696. | Verify that pulling from below fails. Record the exit from the sill, gate travel, sideways swing, release and landing inside. |
| C12–15 | The Mexico gate return, timed calendar-to-bike run, every permutation of trial objects, wind-up screw 5611 and return from the belt room still need a continuous comparison. | Restore on opposite sides of each timed gate and verify its timer, collision and bike pose. |
| C16–17 | The tunnel ride and door are covered. The tower, steam hit and optional vaults have no complete replay from the ride. | Compare contact timing while riding the tower, including a missed catch at the steam jet. |
| C18 | The chapter route reaches the triple stack. It has not continued through checkpoint 7666 to the engine hall. | Check the first aid kit, upper-deck return, backtracking and reinforcement triggers. |
| C19–21 | The towers, underwater mechanisms, rune sequence, moving platforms and ending handlers have individual tests. The upper reward routes, relic and destruction order lack a single ice-to-ending run. | Track the bridge and towers from the dive. Replay platform pickups and the final support after restoring each stage. |

## Frame pacing on a virtual display

The [hallway and eye gate runs](TEST_RESULTS.md#hallway-and-eye-gate-streaming)
remove the multi-second wait in both recordings. Separate long frames occur
even while standing still. The same native release build drew 3,300 Vulkan
frames at the bedroom start with VSync off, RT off and a 60 Hz simulation.
Ignoring the first 100 frames, a private virtual KWin session had 10 frames
over 40 ms (maximum 132.66 ms). A headless Gamescope session on the same
GPU had zero (maximum 5.68 ms). Both produced simulation hash
`cf6859c470800393`. The longest sampled tick was under 0.4 ms.

An independent trace of the stationary KWin case showed repeated waits for
a free swapchain image in `VkRenderer::acquireImage` during all seven long
frames. The test does not establish what happens on a physical display.
Compare presentation waits separately from the world and scene durations
when investigating a hitch. Keep the renderer's shared queue lock free
between acquisition attempts so the presentation thread can make progress.

## Study after the tape

OU-CMB-005 was originally reported as missing thralls. Actors 4684 and 4685 were
present above the study. The hall's navigation data left them at the edge.
Both now [descend after a save and reload](CHECKPOINT_VALIDATION.md#croft-manor).
With the player stationary after the tape, 4684 pursues and 4685 stops across
the room. Compare the second actor's detection, the stairs and the narrow
pillar alternative against the PC before closing C11-26 and C11-27.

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
