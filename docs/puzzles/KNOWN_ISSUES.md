# Open puzzle checks

The [route matrix](PUZZLE_PARITY_MATRIX.md) records the current scope. A failed recording can indicate
an input error, an incomplete mechanic or a difference from the Windows route. Only a repeated failure
with the intended inputs establishes a blocker. A test that starts in a later room does not resolve an
earlier gap.

## Climbing and motorcycle comparisons

- Both chapel corners (1009 and 1076) now enter a free hang on the
  recorded approach. The intermediate hand positions on 1076 still need
  a frame-by-frame comparison with Windows.
- The [Jan Mayen shortcut](CHECKPOINT_VALIDATION.md#jan-mayen-chapter-shortcut)
  and both sliding leaves have native input coverage. A paired Windows
  collision recording is still needed to compare impact and rebound.

## Where continuous play stops

| Section | Reproduction or evidence gap | Next check |
|---|---|---|
| C01–03 | Trying 57 before pulling the pillar costs 599 health on the drop. The southern return clears detector 541 without another hit. Cutting the corner can still cost 100 from the tentacle. | Match the approach and tentacle timing against Windows. |
| C02-12 | Fire releases 971. Aiming alone retains it. The drop and fresh restore checks cover the fall and retrieval. Horizontal travel after contact depends on the starting pose. | Compare the same moving release on the slope and beside the pedestal with 970. |
| C02-09–13 | The 45.5-unit X error in 0.77.0 came from using the swim sphere during insertion. Four matched starts now agree to 0.05 on exit X. Pickup entrances still differ between the route recordings. | Match the starting swim velocity, grip and camera through pickup and the two insertion approaches. |
| C02-24–27 | The [corner jump](REVERSE_ENGINEERING.md#jump-from-the-pool-corner) clears the step from four PC starts. On the way back from 187, a clear climb animation without ground at the end no longer takes Lara out of the water. | Compare the landing and timing of the corner jump and the exact point where Windows allows a climb. |
| C02-29–32 | A single hold does not drop head 751. Four taps work locally. The yacht route pulls as soon as the hook attaches; the same two strokes after the PC settling interval match the PC release and plate ticks in the isolated room. | Compare the hook path and audio with the [PC recordings](REVERSE_ENGINEERING.md#gog-pc-pull-recordings). The PC traces do not cover an immediate pull. |
| C03–06 | The ship escape now reaches Thailand through both shafts. Treasure 15 took four wall rebounds instead of the two described. | Compare the intended chimney approach, high route and moving crates with Windows. |
| C07–10 | The long way across the second pit uses 445 → 443 → 444. Both mirrors activate the statue. The [shrine run](TEST_RESULTS.md#joined-input-routes) reaches the Manor via the rotating hub, pole gate and wheel. The C09 [drop timing](REVERSE_ENGINEERING.md#thailand--dropping-down-the-map-room-panel) matches at five grips. The largest vertical error over 155 catch samples was 0.63 units. | Compare the short grapple route, relic detour and gauntlet glow on skipping 2626. |
| C11 | The [crypt route](../../tests/selftests/ch11_crypt_to_chapel.json) now reaches Mexico with 13 treasures and the relic. This does not verify the optional fight order. | Compare the narrow pillar escape and thrall pursuit in C11-27. |
| C12-07–08 | Leaving 6696 while hooked raises the gate. Pulling from the porch leaves it closed. | Compare the initial wall constraint, low jump and release blends against the PC. |
| C12–15 | The [ride](../../tests/selftests/ch12_trailstart_ride_in.json) and the longer Manor route reach Jan Mayen. The first outer ring alone also restarts the timed run. Both relic approaches reach the exit. [Old saves may need both plates again](CHECKPOINT_VALIDATION.md#xibalba-return-gate). | Compare timeout and re-entry with the PC. The west centre differs by 2.93° from one PC save. |
| C16–17 | Both timed vaults and the inside releases work. Completing tier one last also opens both gate leaves. The return from the blue pool took the lower beam, not the long jump. | Compare the third shaft escape and the exact PC camera on respawn. A checkpoint from before 0.81.0 may already be missing the reveal that restores control. |
| C18 | Both the [container climb](../../tests/selftests/ch18_container_climb.json) and the [chimney jumps](../../tests/routes/andaman.json) reach the Arctic. The hammer breaks the bow crate and exposes its kit. | Compare the upper-deck return and backtracking. Reinforcements still arrived after the first wall plant. |
| C19–21 | The [ice-to-credits run](TEST_RESULTS.md#joined-input-routes) collects 8936, returns through the portal, breaks the supports and reaches 8138. This is one route, not every reward or order. | Compare a death after the relic, alternate support order, final film and menu handoff. |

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

The doubled Arctic listener is removed. `ch19_thin_ice_dive` checks the owner
before and after scene 9071. [Callback timing](REVERSE_ENGINEERING.md#message-delivery-on-the-arctic-dive)
now places 9112 on the insertion tick. The save still captures the once bit
after the callback. Compare mixed subscriptions and restoring inside the callback.

## Other reproduction cases

- Reloading the open Mediterranean door can repeat its mechanism sound. The
  one-frame open pose must be distinguished from the full opening sequence.
- The continuous recording reached the Thai scale. Pushing straight from
  −86.53° caught the east corner. The adjusted stick direction cleared the
  corner in isolation; the entire campaign has not been certified.

## Cross-cutting gaps

- **Lighting.** The [Thai beams](TEST_RESULTS.md#shiva-beam-rendering) are continuous with RT off and
  full. Compare brightness to the PC at the same mirror positions.
- **Interaction.** [Repeat turns](TEST_RESULTS.md#eye-door-handle-contact) now use the posed handle.
  Compare foot placement and camera cuts with a matched Windows recording.
- **Replay.** A missed pickup in each of the six regions survived restart. A complete
  sweep of the remaining rewards and relics in one archive is still unverified.
- **Presentation.** Fast replays can suppress intermediate draws, movie decoding and sound output.
  Check audible alignment, vibration, sparks, water and camera paths separately from the event logs.
- **Persistence.** See [checkpoint evidence](CHECKPOINT_VALIDATION.md). Test the live controller during
  a buffered move and pending breakage in addition to the checkpoint reached after each action.
