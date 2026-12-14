# Saves, checkpoints, respawn

Code: `src/save` (`Save.hpp`: format, slots, atomic files, `capture`/`apply`), `src/game/Stream.cpp` (checkpoints,
respawn, `World::enterUnit`), `ou-game` (F5/F9, `--load`, `--die`). Tests: `tests/test_save.cpp`.

Labels: **[O]** observed in game data, in our tru.exe decompile (GOG v1.1.0.0 VAs, `decomp_all.c`) or in a run;
**[I]** inference / our design; **[U]** unknown.

## Where saves live

- Directory: `$XDG_DATA_HOME/openunderworld/saves` (fallback `~/.local/share/openunderworld/saves`) — the same
  directory the launcher's **Saves** tab backs up and restores (LAUNCHER.md). The launcher copies the whole
  directory, so the `.bak` files below are backed up too.
- One file per slot: `<slot>.ousave`. Slot names are 1–32 characters of `[A-Za-z0-9_-]`; anything else is rejected
  (no paths). `ou-game` uses the slot `quick`.
- Backup slot: `<slot>.ousave.bak` is the previous content of the slot.
- `autosave` is the slot ou-game autosaves into (chapter starts, checkpoints; GAMEPLAY.md "Menus"); the menus do not let a
  save overwrite it.
- `profile.json` stores completed chapters, the ending and reward unlocks. A damaged or missing profile falls back
  to `profile.json.bak`. If both are unreadable, the profile starts empty.
- `treasure-hunt/checkpoint.ousave` and its backup keep the ending and subsequent Treasure Hunt progress outside
  the ordinary slots. Starting New Game can rotate the autosave without losing the completed world. The archive
  rejects older saves that lose any previously collected treasure or relic. A finished installation with only
  a legacy ending autosave can still start Treasure Hunt.

## What each save resumes

Pause-menu saves and autosaves use `save::captureCheckpoint`. They resume the last committed checkpoint or
level start using the same world restore as death. A treasure or relic refreshes an active checkpoint.
The clock, inventory, scripts, mechanisms and physics all come from that snapshot. The PDA map still uses
the live reveal history [I]. F5 uses `save::capture` to keep the port's live quicksave, including the checkpoint
to use on a later death. See [checkpoint verification](puzzles/CHECKPOINT_VALIDATION.md) for fixture coverage.

## Writing (atomic, with a backup)

`save::writeFile` (tested by `Save.AtomicWriteKeepsBackup`):

1. Write the new bytes to `<slot>.ousave.tmp` and `fsync` it.
2. If the slot exists, hard-link it as `<slot>.ousave.bak.tmp` and `rename` that over `<slot>.ousave.bak`. The
   backup is replaced atomically, so there is never a moment without one.
3. `rename` the tmp file over `<slot>.ousave` (atomic on POSIX), then `fsync` the directory.

A crash at any step leaves the slot either old or new, never partial. A leftover `.tmp` is ignored and overwritten
by the next save.

Reading (`save::readFile`) parses the slot. If the slot is missing or invalid, it falls back to the `.bak` file and
reports it: `ou-game` logs `(from .bak)`. If both are bad, the error names both failures.

## Format (version 3)

A text header line, then a JSON object:

```
OUSAVE <version> <crc32 of the body, 8 hex digits> <body length in bytes>\n
{ ...JSON body... }
```

- The CRC is zlib `crc32` of the exact body bytes.
- A file is rejected (`save::SaveError`) on any of these:
  - wrong magic, missing header;
  - body length ≠ header length (truncation or trailing bytes);
  - CRC mismatch (corruption);
  - a version above the current one, or below 1;
  - a body that is not a JSON object;
  - a missing or ill-typed required field (`unit`, `player.state` / `pos` / `yaw`);
  - an unknown player state name;
  - `script` that is not an object.

  `Save.RejectsCorruptAndTruncated` covers each case.

New slots keep the stream frame shared by Lara, the camera, rigid bodies and animation. Room data such as
checkpoint intros remains local to the room. The loader adds the saved room offset before spawning Lara.
Old slots without a saved stream continue to load their current room at the zero origin.

| Field | Type | Meaning |
|---|---|---|
| `unit` | string | unit base name (`pc-w\<unit>.drm`) |
| `ticks` | int | simulation ticks played when saved; a load sets the World's clock to it (waves, stream timers) |
| `player.state` | string | `checkpoint` for a committed snapshot, otherwise `game::stateName` (`idle`, `run`, `hang`, `swimtread`, …) |
| `player.pos`, `vel` | [x, y, z] | feet position in the saved stream frame, air velocity |
| `runtime.stream` | object, optional | `loaded` lists [room, [x, y, z]] in collision merge order. `pending` lists [room, source, join tick] for asynchronous loads. The portal graph still selects the neighbours. |
| `player.yaw`, `pitch` | number | heading; swim pitch |
| `player.clip`, `clipTime`, `clipRate`, `loop` | | Lara's current clip and its unbounded time |
| `player.ledge` | null or `{unit, index, seg, t, side}` | hung-on ledge: markup `index` within `unit`'s markup; an object's markup (push-block edges, World::tickObjectMarkup) is `unit` `"@UID"`, `index` its model item — dropped on load when the object's markup is not placed yet (a hang there falls) |
| `player.water` | null or `{unit, index}` | water volume Lara swims in, same addressing |
| `player.runJump`, `regrabCooldown` | | controller details |
| `player.controller` | object or null | the rest of `game::PlayerState`: `clipMix`, `mix` (blend space), `hurdle` (obstacle move: next, mix, alt, draw, draw offset, edge, out, height, end z, far ledge as `[unit, index]` or null, its segment, t, side), `savingGrab`, `flight` (HangJump), `fallHeight`, `climb` (hold as `[unit, index]`, stance, warp, rock normal, warp from / to, their yaws), `grapple` (anchor uid, anchor, rope length, kind), `sprintUsed`, `swimSpeed` (the swim speed ramp, -1 out of the water; missing = from the velocity), `balance` (on a beam: tip build-up, about to fall, grace, unbalanced / balanced / not-improving / full-lean times, clock, last flip, mean flip period, flip reference angle, held stick heading, lean, lean weight, side, flip direction, fall flag; `PlayerState::Balance`); positions in the saved stream frame; missing/null (older saves) = their defaults |
| `camera.yaw`, `camera.pitch` | number | follow-camera orbit |
| `camera.seen` | number, optional | the view yaw Lara's last tick swam by (`Player::seenCameraYaw`: the swim turn carries the camera's turn since then); missing (older saves, or none since a restore) = the first tick after the load sees no camera turn |
| `runtime` | object or null | `World::serializeRuntime()`: `camera` (orbit camera position, target, angles, `up` and `fov`, `focus` and `orbit` = its lag, desired point, distance, mode blend, look-idle clock, last moves, level-camera hint as (unit, markup index); `spline` = a playing reveal camera: its unit, spline index, script value, camera and target tracks [state, resume, pause, time, u, node, position in the spline unit's frame, next key event], ended / notified / held, FOV blend; `blendOut` and `blendFrom` = the blend back to the orbit camera), `hair` (Lara's hair particles: current, previous, animated positions), `anim` (her crossfade layers: clip names, times, fades), `aimTime`, `bones` (her pose, which the next tick's camera reads), `playerUnit` (the unit the scripts were last told she is in: no level-load callbacks again), `air`, `submerged`, `hingeLimits` (multibody 77 limits per object); missing/null (older saves) = seeded as `World::restore` does (no spline camera) |
| `chart` | object or null | `--traversal chart` (docs/re/PLAYER_CHART.md "Drive mode"): Lara's state chart, `PlayerDriver::save()` version 1: `lara` / `upper` (agent 0 / 1: `state`, `queued`, `last` transition, `counter` = the animation-end counter, `time` / `total` = state / total time in 30 Hz frames, `clip` = the clip clock, `mirror`, `defer7` = agent +0x53C, `fields` = agent scratch by offset), `playerInt` / `playerFloat` / `agentFloat` (the chart-side player and agent stores by tru.exe offset), `launched`, `mask` (collision mask 0xFADA74), `attach` (`param` of +0xC94; the markup is the save's ledge reference). The load restores it without running the state's actions (`ChartRuntime::restore`). null (legacy traversal, older saves, a chart parked at a boundary) or an airborne save = the chart starts afresh where she stands |
| `combat` | object or null | `World::serializeCombat()`: `weapon`, `secondary`, `guns` (clips, reserves), `adrenaline`, and `state` (draw, aim, lock target as enemy uid, cooldowns, reload, recoil clocks, spread RNG, held buttons, head-shot window); missing `state` (older saves) = holstered |
| `checkpoint` | null or `{unit, id}` | last checkpoint: intro unique id in `unit` |
| `checkpointSave` | object or null | Committed `ticks`, `collected`, `born`, `found`, `grenades`, `flashlight`, `script`, `enemies`, `vehicles`, `combat`, `objects`, and the world part of `runtime`. Before the first checkpoint, `startUnit` and optional `startSpawn` retain the original spawn across room changes. A live save can have no snapshot yet. |
| `collected` | [int] | intro unique ids of picked-up rewards (a treasure from an urn: `formats::bornUid(urn)`) (`World::collected`, src/game/Progress.hpp) |
| `born` | [int] | Dynamic IDs from broken urns and scripted spawners, including the Treasure Hunt motorcycles. Only collected rewards contribute to the reward counts. |
| `chapter` | int | `game::kChapters` index; missing (older saves) = the unit's `l<N>_` prefix, else 0 |
| `found` | [int, int, int] | rewards collected per kind: treasures, relics, health packs (PDA counts; health packs = carried, a use takes one); missing = 0s |
| `grenades` | int or null | sticky grenades carried (`World::grenades`); missing / null = left as the world starts them (6) |
| `flashlight` | bool | the personal light is on; missing = off |
| `treasureHunt` | bool | a Treasure Hunt game (`World::treasureHunt`); missing = off |
| `health` | number or null | Lara's health (`World::health`); missing/null (older saves, or saved while dead) = full; must be > 0 |
| `script` | object | `script::Runtime::serialize()` (src/script): per-intro trigger/switch/door/block state (anim-graph clocks included), opaque here. Its `runtime` block (version 1) holds the running scripts: `aux` (unit / global script instances by (unit, type): uid, fields, strings, properties), `player` (Lara's script uid), `nextAux`, `live` (intros alive when saved), `machines` (per intro: the suspended VM thread and sleeping fibers as frames of object uid, function owner type + index, pc, locals, stack; `mainPending`; constructor-made setup: joint ranges, Lara tracking, spline ranges), `threads` (unit scripts' threads by uid), `clocks`, queued `messages`, `tick`, `playerUnit`, the screen fade, control / UI flags, the last plane-crossing position. A load gives the unit scripts their saved uids and resumes live intros and unit scripts when their unit loads, without running their constructors or startup again; missing (older saves) = threads start afresh |
| `enemies` | object or null | `ai::Enemies::serialize()`: `states` (intro uid → full enemy state in its unit's frame: mode, pos, yaw, clip + time, health, AI timers, aim RNG; first spawn under its generator UID and later spawns under distinct UIDs; loaded and streamed-out enemies), `generators`, `firedGenerators`, `deadAtCheckpoint`, `guards` (intro uid → guard zones `[record, node, inner, outer]`; older saves: none until the intro scripts' constructors set them); states also hold the cover node and its cooldown (modes 14 return, 15 cover, 16 crawl); missing/null (older saves) = fresh enemies in the loaded units |
| `vehicles` | object or null | `World::serializeVehicles()`: `riding` (uid of the bike Lara is on, 0 = none), `mounts`, `bikes` (per motorcycle intro uid: `unit` and `pos` in that unit's frame, `yaw`, `pitch`, `roll`, `speed`, `steer`, `wheel`, `rearWheel`, `air`, `stunt` (0 none, 1 burnout, 2 power slide, 3 donut), `stuntT`, `stuntDir`, `vel`, `airStartZ`, `kick`, `brakeT`, `hopT`, `landT`, `phase` parked/mount/ride/dismount, `t`); missing/null (older saves) = newly spawned vehicles for the current units, missing newer fields = 0. The ridden bike's Jolt body is in `objects.physics` (key `v<uid>`). Lara on a bike is `player.state` `vehicle` (GAMEPLAY.md "Motorcycle"). Optional `boats` (GAMEPLAY.md "Driving the yacht"; the save version stays 3): present once a yacht's wheel was taken, per yacht `uid`, `phase`, `helm` (0 saloon, 1 flybridge), `t`, `throttle`, `rudder`, `coast`, `from`, `fromYaw`, `vel`, `spin`; missing = never driven (the record is cleared). While she holds a wheel `riding` is the yacht's uid, so a build without the feature refuses that save instead of loading her seated in the air. The hull's pose is the yacht object's own state (`script`, `objects.physics`) |
| `objects` | object or null | `World::serializeObjects()`: `uber` (per uber object uid: `sections` [state, transition, seconds, transition length] (older saves have a fifth entry, ignored), `fired` once-events mask, `commanded`, `intangible` (action 5), `grappleOff` (action 0x1A, not a grapple target; missing = false), `motion` [t, active], `joints` [joint index, position, velocity per frame, limit lo, hi, limit on, motor speed per frame, bound, motor on], `links` (created link joints), `watches` [section, joint, range, mode, inside]), `held` (uid of the portable Lara carries, 0 = none), `stowed` (uids of the key items stowed on her, oldest first; only when she has any; missing = none), `physics` {`version` 1, `state` hex of `physics::Scene::save`: body IDs by entity, constraint zeros, Jolt's recorded state; a load continues the simulation bit for bit, docs/formats/PHYSICS.md "Saves"; missing = the scene is rebuilt from the objects}; missing/null (older saves) = uber objects start in their default states. Objects not streamed in since a load keep their saved entry; `hazards` (only where the loaded units have damaging collision primitives: [uid, n-th primitive of that object, x, y, z] = where each stood a tick ago, so a solid one's "it moves" test gives the same hit on the same tick after a load; absent = at rest) |

Additional optional v3 fields carry puzzle state across a load.

- `runtime.terrain`, `runtime.lights` and `runtime.disabledMarkup` restore per-unit geometry, light overrides and
  disabled interaction markup, including when that unit streams back in.
- `script.globalStickies` carries game-global values shared by multiple unit programs. `script.runtime.spawnFrame`
  records an unfinished level-entry check in a live save to avoid losing or duplicating a spawn callback.
- `vehicles.placement` stores a pending motorcycle marker operation and its simulation tick.
- `checkpointSave.saveTarget` records a destination stream unit requested by `uisavemenu` 6. Loading the
  ending's committed save starts Treasure Hunt at `l1_seatop` using that target and the ending's ReachedLevel.
- `player.controller.interaction` in a live save retains walk-up alignment, pending use, handle, insert/remove
  timing, the associated clip resources and interaction button state. References use authored record indices.
- The live controller also keeps the jump target flags and class, the stop at a beam end, a queued fast
  climb and the remaining ladder take-off delay. Older version 3 saves default these fields to zero or false.

Ledge and water indices are stored as (unit, index within that unit), not as indices into the merged collision mesh.
That index depends on which units happen to be loaded and in what order.

Numbers are written with round-trip precision. Float state is restored bit-exactly (`Save.RoundTripIsExact`).

### Versions and migration

- **1** — the development draft format. It was never released; it is kept as the migration test case.
  - Fields: `unit`, `player.{state,pos,yaw}`, and `checkpoint` as a bare intro id of the save's unit.
  - No camera, items or script.
- **2** — up to 0.42: no `checkpointSave` (a death kept the world as it was and reset Lara's weapons).
- **3** — current.

`parse()` migrates 1 → 2 → 3:

- `checkpoint: <id>` becomes `{unit: <save unit>, id}`;
- missing fields take defaults (camera behind Lara, no items, empty script state);
- 2 → 3: `checkpointSave` is null, so the game as it is one tick after the load is what the next death restores
  (Lara still respawns on the saved checkpoint).

Saves are always written as the current version. Newer versions are rejected, never guessed.
`Save.MigratesVersion1` loads a hand-written v1 file, `Save.MigratesVersion2` a version-2 body.

## Load

`save::apply` routes `player.state = checkpoint` to `World::loadCheckpoint`. The snapshot is required and its
duplicate inventory, clock and checkpoint metadata must agree. The following steps apply to live slots.

1. Sets the World's clock (`ticks`), then calls `World::enterUnit` with the saved position and stream. This
   loads the current room and its portal neighbours with their saved offsets and order (LEVELS.md “Streaming”).
2. Maps ledge/water back to merged-mesh indices.
3. `World::restore` sets the full player state and the camera, then `World::restoreRuntime` the orbit camera's lag,
   Lara's hair, crossfade and pose, air and the scripts' player unit (`runtime`).
4. Restores the checkpoint, the collected items, the script state, Lara's health (`World::setHealth`;
   `Save.HealthRoundTrip`), the enemies (`World::restoreEnemies`: every enemy of the loaded units is recreated
   from the saved state or, if the save never saw it, from its intro; `AiReal.EnemyStateSaveRestore`), the bikes,
   the weapons (in hand as saved) and the objects.

The scripted objects themselves come with their units on the next tick (`script::Runtime::setUnits`): intros alive in
the save take their saved state and threads instead of running their constructors (`resume`), and the unit scripts
their saved uids, fields and threads instead of their startup. Dormant intros the scripts introduced (instanceref Birth;
LEVELS.md "Dormant intros") are listed in `script.runtime.born` and come back with their unit like the others.
Instances away from their birth unit (what Lara carried into another unit, in her hands or stowed; a motorcycle ridden
there) are listed in `script.runtime.away` as `[uid, birth unit, unit, x, y, z]` (the place in `unit`'s frame; only
when there are any, missing = none): a load makes each in the unit it is in from its birth unit's intro (that unit's
DRM is read when it is not loaded), with its saved state, and its birth unit does not introduce it.
`script.runtime.order` lists every script object's uid in the running world's order (the order objects update and
hash in); a load makes units' own objects first, then born intros, then away instances, and then sorts them back into
this order (objects it does not name stay last in their own order; missing in older saves = the load's order).

Intros flagged hidden at birth keep that default across loads, including older records which wrote
`hidden: false` for every untouched object. An explicit show on one of these intros writes `shown: true`.
This keeps hidden generator contact shapes out of the room while allowing the script to show them.

A suspended VM frame has an optional seventh value, `true`, when the native call at its saved program
counter is already running. Six-value frames retain the old initial-call behavior. For example, the
pool's falling liquid uses `animated` function 0. On load, the script checks the animation channel
before continuing. Launching the clip again would restart its timer and could overwrite a replacement.

`player.controller.detachedLedge` optionally holds the last segment, distance along that segment and side
after Lara releases her grip. Her attachment remains empty. This keeps the player state identical on
reload at the chapel entrance after climbing the wooden pole.

`enemies.generators` stores the enabled flag, remaining delay, random state and child IDs for each
loaded or streamed-out generator. Its first child retains the original UID, and subsequent children
have separate entries in `enemies.states`. An older slot with just `firedGenerators` keeps its single
existing child and leaves that generator disabled until another explicit activation.

The optional `retired` count keeps the original lifetime and group limits after children leave the scene.
`pendingRemoval` names how many of the oldest children the next update must remove after generator
function 5. `enemies.nextChild` prevents reusing a retired ID on load. With older records the allocator
starts after the highest surviving ID. Actor records preserve any pending birth and final-death calls.
Each generated child's script has a distinct ID with bit `0x10000000` set, so it can coexist with
the generator that created it. The loader rebuilds those scripts from their object data before the
next simulation tick. A posted message stays in the script queue even when its sender leaves the room.

`runtime.calls` preserves the ordered calls waiting for the next simulation tick. Each entry stores
the recipient, method and arguments. For example, reloading just after the Yggdrasil manager queues
its disable and removal methods must deliver both once, in order. A missing array means an empty queue.

On the first tick after a load, the world reconstructs the original Jolt bodies and constraints
before applying the physics recording. Saving again before that tick copies the pending recording
intact. Recording the partially rebuilt scene instead lost the six joints in the Yggdrasil fixture.

A state in a shifted room records the optional `frame` translation. Positions on disk remain in the
unit's local frame. The engine uses double precision for the coordinate conversion and retains the
original stream offset while the room is unloaded to avoid another rounding step when it returns.

The simulation then continues bit for bit. `StreamReal.SaveContinuesBitIdentically` ticks N, saves, loads into a
fresh World and ticks M more beside the uninterrupted run on `l4_ballcourt` (plane 6546 births the poachers its
scripts kill, ragdolls),
`l1_ship_exterior` (Lara runs at the mercs firing, locked on: alerts, a kill), `l4_pool` (running, jumping, swimming)
and `l2_cliffclimb`, and with the save taken in each controller state: hanging (l4_temple ledge 1187), shimmying
along it, free climbing mid-step (l2_cliffclimb DICE holds), swinging on l4_pool's grapple anchor 5511, on
l1_ship_sinking_hall's ladder 234, on l4_temple's balance beam 1079, under l4_pool's goo, mid chapter-intro sequence
(chapter 5 after `230_val_intro`, before its handler mounts her), riding bike 5482 (chapter 4) and with
l1_kraken_room's reveal camera (spline 9) playing: `World::stateHash` equal on every tick and the same capture at the
end. On a mismatch it names the `World::stateParts` that differ at the first such tick and the JSON fields of the two
captures. Enemies are kept in uid order (`ai::Enemies::add`), so a load, which streams its units afresh, ticks them in
the saving run's order.
`StreamReal.PoolToRagnarokOnFootThenSaveLoad` saves in `l4_ragnarok_room` after entering from `l4_pool` at offset
(−20475.4, −2872.2, 12591.4). The test compares the camera target immediately and exact positions and state
digests for 40 further ticks. Rebasing only the player used to displace the target by over 24,000 units.
`Stream.SaveBeforeNeighbourJoinsPreservesFrameAndDeadline` exercises a reload with an outstanding neighbour
request and checks the original join tick.

Not saved [I]: FMV cinematics play inside one World tick (`World::onCinematic`), so there is no save point inside one;
a save taken airborne (`fall`, `jump`) resumes at the checkpoint, as tru.exe's loads do; VM constant texts come back
as copies (a string member written after the save no longer aliases them). The interaction and grapple button
latches round-trip with a live save. Light, grenade and bike latches can still suppress a press on the first tick.

## Checkpoints and respawn

- [O] tru.exe births Lara in `0x5D40C0`. If a checkpoint id is stored in the game state (`DAT_00c59264 +0x90` /
  `+0x114`), it places the player at the intro with that unique id: `FUN_00698180` copies its transform to the
  player intro. Otherwise it chooses among intros of the objects `checkpoint` / `invis_checkpoint`
  (`OBTABLE_GetObjectID`), then calls the save routine `0x5570F0` ("Save Game").
- [O] Death/restore goes through `0x556E90` ("MAIN checkpoint restore %s ... ID wanted = %d"). That function also
  checks the save version ("Wrong version for save").
- [O] The checkpoint object's birth (`0x6B0040`) compares its intro id with the stored checkpoint id to show the
  activated state.
- [O] What activates a checkpoint: message 0x196 / 1 from the script native `checkpointbase` 3; the activation saves
  the whole game (`0x5570F0`), as do a reward's first collection and the level start. The full decode is in
  docs/GAMEPLAY.md "Checkpoints and respawn".
- `UnitData::checkpoints` holds the ID, position and heading (rotation z − 90°) of every `checkpoint` and
  `invis_checkpoint` intro. Explicit script activations take precedence. The last activation in the tick
  selects `World::checkpoint()` and the engine records `World::checkpointSave()` when that tick ends.
  [I] The proximity fallback requires Lara's feet within 250 units horizontally and 400 vertically. It
  skips dead and disabled objects. In `l4_pool`, 5506 is disabled while the hammer is closed.
- `World::respawn()` (death, after the 90-frame wipe) sets the clock back, calls `enterUnit(checkpoint unit)`,
  restores the checkpoint save (scripts with music / reverb, enemies, vehicles, weapons and rounds, objects and
  physics, water levels, `collected` / `born` / `found`, grenades, the light) and places Lara at the checkpoint
  intro, or at the start unit's spawn with the level start's save if no checkpoint was touched, at full health.
  Death comes from Combat (health ≤ 0 on the ground); `ou-game --die SECONDS` forces it.
- Enemies come back exactly as the checkpoint save holds them (`World::restoreEnemies`): dead ones stay dead,
  the others are where and how they were at that moment, generator spawns included. (`ai::Enemies::reset` with its
  dead-at-checkpoint set remains for a World without units.)

## ou-game

```
ou-game --game-dir DIR                     # F5 quicksave, F9 quickload (slot "quick")
ou-game --game-dir DIR --load quick        # start from a slot
ou-game --game-dir DIR --die 2.5           # die at 2.5 s, respawn at the last checkpoint
ou-game --game-dir DIR --input-script tests/replays/save_move_load.txt --frames 240
```

Input scripts drive saves with `save` and `load` actions (press edges, like `jump`). Every save/load/respawn logs:

```
ou-game: <saved|loaded|died, respawned> ...: unit U state S pos X Y Z (unit frame) yaw Y clip C t T checkpoint ID
```

Verification:

- [O] `tests/replays/save_move_load.txt`, 2026-10-18, `XDG_DATA_HOME` set to a temporary directory:
  - the save at 2.0 s and the load at 3.5 s logged identical lines: unit `l4_ragnarok_room`, state run, pos
    3685.266 2829.039 −7850.686, yaw −3.1416, clip ng_run t 1.3333, checkpoint 5502;
  - the slot file was 528 bytes, header `OUSAVE 2 36a60efc 506`.
- [O] `tests/replays/pool_to_ragnarok.txt` with `--die 2.5 --frames 200`, 2026-10-18:
  - Lara had touched l4_pool checkpoint 5502 on her way out, then crossed into ragnarok at tick 104;
  - the respawn at tick 150 logged `unit l4_pool ... pos -15549.563 -288.284 4721.234 ... checkpoint 5502`: the
    checkpoint intro, ground-snapped, heading 0.5°;
  - the stream was back to {l4_pool, l4_ragnarok_room}, and the tick-200 screenshot shows Lara on the pool-side
    walkway by the doorway.

## The original game's saves

- [O] From tru.exe:
  - Saves go under `CSIDL_PERSONAL` (My Documents), via `SHGetFolderLocation`, with fallbacks `Personal` and
    `C:\My Documents`, in `Eidos\Tomb Raider - Underworld\` (`0x78B550`).
  - `0x7744E0` registers generic storage categories: `savegame%02d.sav` (10, limit 0x140000 bytes),
    `Screenshot%03d.ss` (100), `profile.pro` (1).
  - The PC writer itself produces `<name>.TRUSave` and `Autosave.TRUSave`. A file holds an `RGMH` metadata record,
    a `PCUD` header, a CRC-32 block table and the 0x140000-byte save buffer. A disk save copies the committed buffer,
    i.e. the last checkpoint [I high]. See [re/SAVEGAME.md](re/SAVEGAME.md) §5.
  - The contents are the engine's SAVE block buffer (`0x556310`: "illegal save type", "save %d is too big",
    "SAVE_BufferIntro", per-intro saved instances). It also holds the PDA map and gear ("evControlSaveData").
- [U] The binary layout of `.sav` / `.pro`. No public documentation was found, and no original saves were available
  for testing: no Wine prefix held an `Eidos\Tomb Raider - Underworld` folder.
- Import is **not implemented**. It would need a real `.sav` to reverse the SAVE block types against `0x556310` and
  `0x556E90`. OpenUnderworld never reads or writes the original saves.
