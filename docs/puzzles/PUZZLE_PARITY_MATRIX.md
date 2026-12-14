# Puzzle parity by PC route

Each cell contains the two-digit suffixes from the corresponding [section](PUZZLE_INVENTORY.md).
For example, 09 in section 02 links to C02-09, the first movable eye handle. Ranges include both
ends. The detailed row contains the action, mechanic, objects, prior status, evidence and follow-up.
This review supersedes older status text where a newer input run exists.

The 661 guide rows include individual actions, alternatives and hazards. Two are reference notes.
C03-36 points ahead to a later use of a ring. C04-25 is a console-only warning. Neither adds a PC puzzle.
Treasure Hunt is tracked separately below. **No entire chapter has original parity verified.**

## Evidence by section

| PC section | Not investigated | Reverse-engineered | Partially implemented | Implemented but unverified | Functionally verified | Regression tested |
|---|---|---|---|---|---|---|
| [01 · No Illusions](../matrix/01_prologue.md) | — | — | 01, 15–16 | 13 | 03, 06, 08–12, 14 | 02, 04–05, 07 |
| [02 · The Path to Avalon](../matrix/02_path_to_avalon.md) | — | — | 05 | 01–04, 06, 08, 18, 20, 27, 31 | 07, 10, 14–17, 19, 21–26, 28, 30, 32 | 09, 11–13, 29 |
| [03 · Niflheim](../matrix/03_niflheim.md) | — | — | 07, 31, 35 | 02–06, 08–30, 32–34 | 01 | — |
| [04 · The Norse Connection](../matrix/04_norse_connection.md) | — | — | — | 01–24 | — | — |
| [05 · God of Thunder](../matrix/05_god_of_thunder.md) | — | — | — | 01–20 | — | — |
| [06 · Realm of the Dead](../matrix/06_realm_of_the_dead.md) | — | — | 06–08 | 01–05, 09–14 | — | — |
| [07 · The Remnants](../matrix/07_remnants.md) | — | — | 01, 07, 20, 30, 45 | 02–03, 06, 08–11, 13, 15–19, 22–23, 25–29, 31–36, 38–44, 46–50, 53, 56 | 04–05, 12, 14, 21, 24, 37, 51–52, 54–55, 57 | — |
| [08 · Bhogavati](../matrix/08_bhogavati.md) | — | — | 10, 14, 16, 42, 53, 60, 64 | 01–09, 11–13, 15, 17–41, 43–52, 54–59, 61–63 | — | — |
| [09 · The Ancient World](../matrix/09_ancient_world.md) | — | — | 04 | 01–03, 05–18 | — | — |
| [10 · A Puppet No Longer](../matrix/10_puppet_no_longer.md) | — | 06 | — | 01–05, 07–12 | — | — |
| [11 · Protected by the Dead](../matrix/11_protected_by_the_dead.md) | — | — | 01, 05, 09, 11, 24, 27–29 | 04, 06–08, 10, 12–23, 26, 30–36 | 02–03, 25 | — |
| [12 · The Unnamed Days](../matrix/12_unnamed_days.md) | — | — | 01–02, 08, 15–16 | 03–06, 10–14, 17–19 | 09 | 07 |
| [13 · Xibalba](../matrix/13_xibalba.md) | — | — | 01, 05, 11, 22, 33, 38–39 | 02–04, 06–10, 12–21, 23–32, 34–37, 40–44 | — | — |
| [14 · The Midgard Serpent](../matrix/14_midgard_serpent.md) | — | — | 02, 04–05, 07–10, 12, 21, 35–36, 40, 42–43, 48, 52 | 01, 03, 06, 11, 13–20, 22–34, 37–39, 41, 44–47, 49–51, 53–57 | — | — |
| [15 · Land of the Dead](../matrix/15_land_of_the_dead.md) | — | 02 | 04, 06, 09, 15 | 01, 03, 05, 07–08, 10–14, 16–21 | — | — |
| [16 · Gate of the Dead](../matrix/16_gate_of_the_dead.md) | — | 21 | 01, 05, 12, 15, 20, 22 | 02, 06–11, 13–14, 16–19, 23 | 03–04 | — |
| [17 · Valhalla](../matrix/17_valhalla.md) | — | — | 06, 09, 14, 20, 24, 40, 51, 60, 65, 68 | 01–05, 07–08, 10–13, 15–19, 21–23, 25–39, 41–50, 52–59, 61–64, 66–67, 69–70 | — | — |
| [18 · Rituals Old](../matrix/18_rituals_old.md) | — | — | 01, 06–08, 10, 16 | 02, 04–05, 09, 11–15, 17–18 | 03 | — |
| [19 · Helheim](../matrix/19_helheim.md) | — | — | 01, 07, 13, 28–29 | 02–06, 08–12, 14–27, 30–33 | — | — |
| [20 · Yggdrasil](../matrix/20_yggdrasil.md) | — | — | 02, 04, 07–09, 11–12 | 01, 03, 05–06, 10, 13–21 | — | — |
| [21 · Out of Time](../matrix/21_out_of_time.md) | — | — | 01, 04, 15, 20, 23 | 02–03, 05–14, 16–19, 21–22, 24–25 | — | — |

## How to read the evidence

**Not investigated** means this review lacks sufficient implementation or executable evidence.
**Reverse-engineered** identifies the mechanism or dependency from PC data, with execution still
outstanding. **Partially implemented** includes compound requirements where one part is still missing.
**Implemented but unverified** includes historical claims and isolated starting positions which have
not demonstrated the transition by gameplay from the normal approach.

**Functionally verified** records the specific action on a successful native input route. **Regression
tested** adds a second run or independent check, such as replay at another presentation rate or a
separate state and timing test. Neither label includes every optional detour, timing, camera or
audiovisual cue. **Original parity verified** requires an equivalent PC trace and all those checks.
Historical verification of a single PC state, speed or rule does not qualify.

| Input evidence | What was checked | Boundary |
|---|---|---|
| [Handle recovery](../../tests/selftests/ch02_avalon_handle_recovery.json) | Pedestal first, three turns before fitting 971, aim, drop, recover, descend, four more turns, reveal callbacks and crossing | Starts on the yacht and stops at checkpoint 779. The drop in flight is saved separately in an isolated test. |
| [Prologue](../../tests/selftests/ch01_prologue_to_avalon.json) | Slab, switch, crawl, grapple door, pickup, pit, chest, collapse, rope swing and drop | The level-end callback fires. The movie and its sound mix still need comparison. |
| [Manor into Niflheim](TEST_RESULTS.md#into-the-niflheim-alcove) | Prologue, yacht, ten treasures, shelf, return jump, exit pole, serpent head, plates, switch, checkpoint 633, block climbs and treasure 11 | One start and four in-engine scenes. The alternative three-pole route and audio output still need comparison. |
| [Yacht to pool](../../tests/selftests/ch02_avalon_eyes_and_treasures.json) | Two handles, four turns, individual glyph masks, crossing, rewards 1–9, low ledge and vault | Stops in the second pool. See [PC measurements](REVERSE_ENGINEERING.md). |
| [Thai coast](../../tests/selftests/ch07_thailand_route.json) | Boat, cliff, pole, grapple crossing, wall kicks and beams to the approach | The route does not clear the Bhogavati courtyard or visit every treasure. |
| [Crypt](../../tests/selftests/ch11_crypt_to_chapel.json) | Urns, pole, scaffold, reload, beam, swing and return | Local entry. The route reaches reward 5, with reward 3 still separate. |
| [Jan Mayen](../../tests/selftests/ch16_tunnel_door.json) | Ride, dismount, move door, remount and cross | The tower rings and later machinery are separate tests. |
| [Andaman](../../tests/selftests/ch18_container_climb.json) | Initial empty bow, five active opponents, reinforcements and three container heights | The upper deck and the transition to the engine hall are still separate. |

## Treasure Hunt

**Partially implemented.** The six entry destinations and two vehicle handoffs have fixture coverage.
See [checkpoint and replay evidence](CHECKPOINT_VALIDATION.md#treasure-hunt) for item persistence
and the distinction between an entry test and a fresh run through the ending.

See [test results](TEST_RESULTS.md) for pass criteria and [open issues](KNOWN_ISSUES.md) for unresolved
routes. A passing scenario started with a fixture cannot raise a chapter to original parity.
