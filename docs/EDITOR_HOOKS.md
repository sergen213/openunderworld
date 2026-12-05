# Editor extension points

The OpenUnderworld Editor lives in its own repository (`openunderworld-editor`, which pins this repository as its
`engine` submodule). This repository only provides engine-side extension points the editor uses. They are opt-in: with
no editor attached the game behaves exactly as before (replays, goldens, self-tests unchanged), and `ou-game` links no
editor code or UI library.

| Extension point | Where | Purpose |
|---|---|---|
| `FrameOptions::sceneRect` | `src/render/Renderer.hpp` | The scene renders into a sub-rectangle of the window (editor viewport panel); a resize rebuilds only the scene targets, debounced (docs/RENDERING.md "Scene rect resize") |
| `FrameOptions::debugView`, `debugDepthRange`, `Renderer::supportsDebugView()` | `src/render/Renderer.hpp` | Buffer views (albedo, wireframe, normals, depth, AO, lighting, shadow atlas, material ids, overdraw; docs/RENDERING.md "Debug views") |
| `Renderer::uiTexture()`, `render::NativeTexture`, `Renderer::renderPreview()`, `Renderer::renderPreviewUi()`, `Renderer::readPreview()`, `render::previewCamera()` | `src/render/Renderer.hpp` | Scene textures for UI image widgets; off-screen thumbnails / mesh and material previews; previews shown from the GPU (docs/RENDERING.md "Previews and UI textures") |
| `render::NativeUi`, `Renderer::nativeUi()`, `Renderer::withQueue()`, `FrameOptions::nativeUi` | `src/render/Renderer.hpp` | An app-side UI library draws through the backend's own API after the game UI |
| `Renderer::setMeshTransform()` | `src/render/Renderer.hpp` | Move an uploaded mesh without re-sending vertices |
| `app::gameMain(argc, argv, hooks)`, `app::EditorHooks`, `app::HostContext`, `app::FrameControl` | `src/app/game/EditorHooks.hpp` | ou-game's host loop as the library `ou_game_app`; the editor runs it with its hooks |
| `ou-game --editor ARGS...` | `src/app/game/entry.cpp` | Starts `ou-editor` (next to `ou-game`, else on `PATH`) with `ARGS` |
| `formats::UnitOverrides`, `setUnitOverrides()`, `loadOverrides()`, `parseOriginalUnit()` | `src/formats/Overrides.hpp` | Non-destructive edits of intros, IMF placements and unit lights, applied by `parseUnit` for every consumer |
| `formats::TriggerShape`, `TriggerOverride`, `UnitOverrides::triggers`, `Intro::trigger`, `script::introKind()` | `src/formats/Formats.hpp`, `src/formats/Overrides.hpp`, `src/script/Script.hpp` | Trigger volume / plane shapes from the override set (resized retail volumes, editor-added volumes without data); the runtime's intro classification ("Trigger shape overrides") |
| `script::Runtime::setPlacement()`, `game::World::setIntroPlacement()`, `World::reenterUnit()`, `World::reloaded()`, `World::placePlayer()` | `src/script/Script.hpp`, `src/game/Game.hpp` | Move a placed instance in a running world; reload the current unit with new overrides; a fresh World for the PIE Stop; Lara placed for "Play from here" |
| `cdc::BigfileSet::archives()`, `cdc::Bigfile::read(record, offset, length)`, `cdc::readDrmHeader()` | `src/cdc/Cdc.hpp` | Asset catalogs: every archive's records, ranged reads, a DRM's dependencies and section table from its leading CDRM block(s) only (`RealData.DrmHeaderMatchesFullParse`) |
| `formats::ProjectMesh`, `writeProjectMesh()`, `readProjectMesh()`, `UnitOverrides::meshes` / `Unit::projectMeshes` | `src/formats/ProjectMesh.hpp`, `src/formats/Overrides.hpp` | Imported static meshes (.oumesh, RGBA8 textures) placed in a unit by the override set: drawn by `loadLevelScene` (origin tag ` @project <uid>`), solid when `collide` (`game::loadUnitData` adds their triangles, face mask 3); `ProjectMesh*` tests |
| `World::onScriptTick`, `game::graph::GraphRuntime` and the graph schema (`fromJson` / `toJson`, `nodeSpecs`) | `src/game/Game.hpp`, `src/game/EventGraph.hpp` | Authored event graphs run inside the tick after the scripts (section "Event graphs") |
| `HostContext::startEffect` | `src/app/game/EditorHooks.hpp` | Start an object's particle definition now (fx::Library + fx::System) |
| `World::laraAnim()` | `src/game/Game.hpp` | Lara's crossfade layers (anim::AnimController, read only) for the editor's Animation panel |
| `UnitOverrides::sfxMarkers`, `audio::applySfxOverrides` | `src/formats/Overrides.hpp`, `src/audio/SfxOverrides.hpp` | Sound emitter (sfxmarker) position / trigger radius overrides, applied where GameSound parses a unit's markers |
| `anim::setAnimOverrides()`, `anim::AnimOverrideSet`, `cdc::setReadFilter()`, `World::reloadAnims()`, `World::playLaraClip()`, `action.laraClip` | `src/anim/AnimOverrides.hpp`, `src/cdc/Cdc.hpp`, `src/game/Game.hpp`, `src/game/EventGraph.hpp` | Non-destructive animation edits: replaced and added clips, edited anim patterns and command events, per object DRM; a running world picks them up (section "Animation overrides") |
| `HostContext::objectFx` / `startBirth` / `startDef` / `stopEffects` / `tickEffects` | `src/app/game/EditorHooks.hpp` | Effect previews: an object's decoded effects, started (possibly an editor-modified copy) as an editor owner, stopped, advanced in Edit mode |

The editor's architecture, audit and progress report are in the editor repository's `docs/`.

## The host loop as a library

`ou-game` is `src/app/game/entry.cpp`: `main()` calls `app::gameMain(argc, argv, nullptr)`. The loop itself
(`src/app/game/main.cpp` and its helpers) is the static library `ou_game_app`, which the editor links with its own
`EditorHooks`. Every hook call in `gameMain` is `if (hooks)`: with `nullptr` nothing differs from the game before the
split. The engine's CMake works as a subproject (`add_subdirectory(engine)`: every path is relative to
`CMAKE_CURRENT_SOURCE_DIR` / `CMAKE_CURRENT_BINARY_DIR`); set `OU_BUILD_TESTS=OFF` there to skip the engine's tests.

## Hook calls, in loop order

| Hook | Called | Contract |
|---|---|---|
| `start(HostContext&)` | once, after window, renderer, World, first scene upload, before the first frame | `false`: `gameMain` returns 1. The `HostContext` stays valid until `shutdown` returns. |
| (deferred requests) | start of each frame, before its events | `HostContext::enterUnit`, `startChapter`, `restore`, `reloadWorld`, `playFrom`, `rebuildScene` run here, never inside a tick or between the scene build and the draw |
| `event(const SDL_Event&)` | each polled event, after the game's quit / resize / gamepad hotplug handling, before its input handling | `true` = consumed. Only in interactive runs: never with `--replay-input`, `--self-test`, `--input-script` or `--autopilot`, so recorded input stays as recorded. |
| `control()` | once a frame, after the events | `FrameControl`: relative mouse (none = the game's rule), `tick` (false = the World does not tick; the clock keeps its phase; world sound held), `step` (one tick), `timeScale` (scales the frame time fed to `FrameClock`; a tick stays 1/60 s), `playerInput` (false = empty `Actions` and no mouse look from live devices), `freeCamera` (enemies pose without game-camera culling) |
| `ticked(const World&)` | after each `World::tick` of the frame (none while `FrameControl::tick` is false; several when the clock catches up or `timeScale` > 1) | read only: the tick's last-tick state (`script().events()`, `tickTimes`) before the next tick replaces it (the editor's runtime panels log events here) |
| `rendererChanging()` | before a graphics renderer swap shuts the current renderer down | release UI resources made with the old device / context / window |
| `rendererChanged(HostContext&)` | after a graphics renderer swap | `window`, `renderer`, `rendererName` are the new ones; backend resources made for the old renderer are gone |
| `camera(render::Camera&)` | each drawn frame, after the game camera, its shake and `--camera` | the render camera only: ticks never read it (effects and AI use the tick's camera) |
| `frame(FrameOptions&, loading)` | just before `Renderer::drawFrame`, also for the loading screen's frames (`loading` = true) | add `debugLines`, `sceneRect`, `nativeUi`, `meshOpacity`; spans must point at storage kept until the next frame (GL caches line uploads by pointer and size) |
| `shutdown()` | once, on any exit after `start` (quit, `--frames`, self-test end, errors), before the renderer shuts down | release backend resources here |

`HostContext` also gives the World, the bigfile, the composed `SceneData` (mesh index = renderer mesh index) with
`sceneVersion` (+1 per upload), script objects' intro uid -> scene mesh indices, per-unit scene mesh ranges, the
`FrameClock`, the mixer and `GameSound`, the applied graphics config and its resolved settings, `setGraphics` (the
AUDIO/VISUAL > GRAPHICS apply path, renderer swap included), `resetAudio` / `resumeAudio`, `screenshot` (the next drawn
frame as PPM) and `quit`. A snapshot is `save::capture(*host.world)`; `HostContext::restore` puts it back.

## Play in Editor

Stop must bring the editor's world back exactly. The editor's Edit-mode world never ticks, and a World that never
ticked cannot be saved: before the first tick the physics scene and the units' script objects are not built yet, so
`save::apply` of a tick-0 `save::capture` rebuilds a different physics scene (the log line `physics: saved scene not
rebuilt alike (0 bodies missing:), state not restored`: the constraint count differs) and different object states,
into a fresh World as much as into the played one (l2_cliffclimb and l4_ballcourt). From one tick on, a capture applied
into the played world or a fresh one continues bit for bit (`World::stateHash`, 120 ticks checked on both units), as
`StreamReal.SaveContinuesBitIdentically` covers; its baseline failures are unrelated (cases that no longer reach their
saving state, the l4_temple script difference).

So Stop is a reload: `HostContext::reloadWorld(unit, spawn, chapter)` destroys the World and makes a fresh one as
`gameMain` makes it at startup (`World::reloaded`: the published unit overrides, background streaming, player driver,
fov, targeting, rumble and shake data, costume, tailoring, hints and callbacks carried over; the chapter's gear and
loadout as a direct `--level` / `--chapter` start), clears effects, re-attaches `GameSound`, resets and resumes audio and
rebuilds the scene. `host.world` then points at the new World. Pass the unit and spawn the Edit world was loaded with
(none = its player intro) and `World::chapter` read at Play: the result has a fresh load's `World::stateHash` exactly
(`PlacementReal.ReloadedIsAFreshLoad`), on every tick after too. Game state the Edit world had beyond a fresh load
(collected pickups, a checkpoint, finds from an earlier chapter) is not carried: Stop gives the level as it loads.

`HostContext::playFrom(unit, spawn)` is "Play from here": Lara stands at `spawn` (in the loaded `unit`'s frame, dropped
onto the floor below) facing its yaw, the camera behind her, without a level load (`World::placePlayer`, as a script
teleport); call it after starting Play.

### Runtime inspection

What the PIE panels read, all const and cheap, between frames (the last tick's values):

| What | Read |
|---|---|
| Triggers / volumes Lara is in | `world.script().objects()`: `inside` (Lara in the volume this tick), `firstIn` (she entered this tick), `holds` (other instances inside), with `uid`, `unit`, `name` |
| Script events of the last tick | `world.script().events()` (dispatch order: kind, target, ...) |
| Camera | `world.camera()` (position, target, yaw, pitch, fov), `cameraMode()`, `cameraDistance()`, `cameraUnit()`, `cameraPivot()`, `splineCameraActive()`, `cameraTriggerList()` |
| Lara | `world.player().state()`: `state` (`game::stateName`), `clip`, `clipTime`, `pos`, `vel`; `world.currentUnit()`; `world.health()` |
| Lara's chart (`--traversal chart`) | `world.playerDriver()` (null without the chart) `->chartState()`: the player chart's state index, -1 while it does not drive her |
| Enemies | `world.enemies().all()`: `uid()`, `type().name`, `state().mode` (`ai::modeName`), `health()`, `alive()`, `position()` |
| Tick cost | `world.tickTimes`: `scriptMs`, `physicsMs`, `playerMs` of the last tick |
| Effects | `host.fx`: `particleCount()`, `ribbonCount()`, `glowCount()`, `emitterCount()`, `boltCount()`, `faceCount()`, `filterCount()` |

Runs with hooks must use absolute scratch `XDG_DATA_HOME` / `XDG_CONFIG_HOME` like any ou-game test run: a quick
save, a `--config` write-back and the profile go there.


## Unit overrides

An override set is a map unit name → `formats::UnitOverrides` (per intro uid: position / rotation / scale / object id /
flags / `deleted`; per IMF index: new matrix plus the original it was made against; per unit-light index: the editable
values plus their originals; `added` intros with editor uids, `formats::isEditorUid`, bit `0x10000000`, optionally
copying an original intro). Edits are in the unit frame. The JSON form (one versioned document per unit,
`levels/<unit>.json` in an editor project) is described in `Overrides.hpp`; `loadOverrides(dir)` reads a directory.

A host publishes a set with `formats::setUnitOverrides(bigfile, set)` before the world loads (or then calls
`World::reenterUnit()`); `clearUnitOverrides()` removes it. The set is immutable and swapped atomically, so the
streaming worker may parse units at any time. `parseUnit` matches a unit by the fingerprint of its level section and
applies its overrides; with no set published it is the original parser alone (the game never publishes one).
`parseOriginalUnit` always returns the data's own values. Edits whose original record no longer matches are skipped
(`applyOverrides` returns the reasons).

Not covered yet: saves do not record the override set (`OverrideRegistry::version` distinguishes sets for that);
an editor intro must not be a reward urn (born uids keep only the parent's low 24 bits).

## Live placement edits

`World::setIntroPlacement(unit, uid, pos, rot, scale)` moves a loaded intro now: its script object
(`Runtime::setPlacement`) and colliders (rebuilt at once, hinge angles kept), the unit's intro marker, checkpoint and
pickup records. It returns the new world matrix for the meshes tagged `@intro <uid>` (the host moves them,
`Renderer::setMeshTransform`) and flags `needsReenter` with a reason when runtime state built at load cannot follow
(loose or jointed bodies, grapple targets, breakables, bikes, bends, enemies, urn births): the host writes the edit
to the overrides and calls `World::reenterUnit()`, which reloads the current unit with Lara and the camera orbit kept
(the host drops its own cached unit scenes first). Scale reaches only the render matrix.

## Project meshes

The editor imports glTF / OBJ models into a project as `.oumesh` files (`formats/ProjectMesh.hpp`: vertices in
`scene::Vertex` layout, a triangle list, submeshes naming RGBA8 textures). An override document places them:
`"meshes": [{"uid", "asset", "position", "rotation", "scale"?, "collide"?}]` (unit frame, intro transform order
T * Rx * Ry * Rz * S); `loadOverrides` resolves a relative `asset` against the project root. `applyOverrides` copies them
to `Unit::projectMeshes` (uids > 0, unique per unit, their own id space). With no override set nothing changes:
`Unit::projectMeshes` is empty for game data. Texture ids are `kProjectTextureBit | hash(path) | index`, out of the cdc
section id range. A placement whose file cannot be read is a scene warning and no collision.

## Profiling

| Hook | What | Cost |
|---|---|---|
| `HostContext::drawMs` | CPU time of the last frame's `Renderer::drawFrame` (command recording and submission, not the GPU), ms; written by `gameMain` after each scene draw | two clock reads per frame |
| `Renderer::gpuPasses()` | Vulkan with `OU_VK_PRESENT_STATS` set at start: the last timed frame's GPU time per pass (`{name, ms}`: uploads + BLAS refits, TLAS update, shadow map, planar reflection, scene draws, copies + screen readers, Enhanced water, fx + lines, FSR masks, sun shafts, post, FSR / FG / end); empty otherwise and on GL | a copy of 12 values; the timestamps exist only with the variable |

## Rendering settings from the editor

| Member | Purpose |
|---|---|
| `HostContext::setGraphics(g, d)` | The AUDIO/VISUAL > GRAPHICS apply path (live; a renderer change swaps the backend). While an editor is attached no graphics are written back to `--config`'s file, neither the editor's nor the in-game menu's: the editor keeps its own in its preferences. |
| `HostContext::setBrightness(b)` | The post pass's gamma (`gfx->brightness`, clamped to 0.5..2), live; `setGraphics` keeps brightness as the menu slider owns it. |
| `HostContext::timeOfDayHours()` | The hour (0..24) the last frame's time of day showed; negative when none applies (mode Default, an indoor unit). |
| `HostContext::setTimeOfDayHours(h)` | Re-phases the cycle (`TimeOfDay::Cycle`, game time) so it shows `h` now. Day / Night are fixed hours (12:00 / 21:00). |

## Light and environment overrides (format version 2)

`formats::UnitOverrides` version 2 adds two editable parts, applied by `parseUnit` like the version 1 records:

- Light records (`LightValues`) gain optional `nearWidth`, `fadeDistance`, `fadeRange` and `flickerPeriod`. A record
  without them (every version 1 document) neither compares nor sets them, so old documents still apply.
- `environment` (`EnvironmentOverride {original, values}` of `EnvironmentValues`): the unit's fog colour / near / far,
  under-water fog colour / near / far, ambient, sun direction and colour, PSSM split fractions, shadow depth / slope
  bias and far plane (`scene::Environment`). Like the other records it applies only while the unit's own values equal
  `original` (otherwise `applyOverrides` reports "environment: the unit's values are not the ones the override was
  made for").

Version 2 documents are refused by version 1 readers (`overridesFromJson` rejects a newer `version`).
`HostContext::rebuildScene()` now also drops the cached per-unit looks (`effects.unitWater`: fog, ambient, sun, water),
so an environment override reaches `FrameOptions::unitLook` on the next frame. Tests: `Overrides.*` in
`tests/test_overrides.cpp` (round trip, apply, version 1 records, mismatch, bad documents).

## Physics and collision debug

Read-only queries for the editor's physics panel and viewport overlays. None of them adds, removes, wakes or moves a
body or constraint, so a scene that is queried steps and saves exactly as one that is not
(`Physics.DebugViewLeavesTheSimulationAlone` compares `Scene::save()` bit for bit with contact recording on and every
query made each step). Lines are `collision::DebugLine` (world units, RGBA8 little-endian like `render::DebugLine`).

| Member | Purpose |
|---|---|
| `physics::Scene::debugInfo()` | Every Jolt body: `DebugKind` (terrain, collider, loose, joint, plate, joint3, hinge, ragdoll, vehicle, rope, character), the caller's key (loose / vehicle id as `uint32`, joint key, ragdoll `id << 32 \| bone`, index otherwise), terrain unit name, layer index, motion type, asleep, sensor, centre of mass, rotation, linear / angular velocity, world AABB, mass (kg, 0 = static / kinematic), friction, restitution. |
| `physics::Scene::layerTable()` | The object layers (joint, solid, loose, vehicle, plate, lara, heavy, rope): broad-phase layer and a bit per layer it collides with, read from the scene's own filter tables. |
| `physics::Scene::debugLines(out, draw)` | `kDrawShapes` (each body's Jolt shape as triangles, at most `kDebugMaxTriangles` a body, coloured by `debugKindColor`, grey asleep), `kDrawConstraints` (frame axes at each constraint's pivot with lines to its bodies, hinge limit arcs and slider limit segments about the joint's world axis, three-axis joint limits, gear links, vehicle suspensions / wheels / ground contacts), `kDrawContacts`, `kDrawVelocities` (0.25 s of travel; spin 30 units per rad/s), `kDrawBounds`, `kDrawCentres`. |
| `physics::Scene::recordContacts(on)` / `contacts()` | While on, the contact listener copies each step's manifold points (point, normal, depth; at most `kDebugMaxContacts`) as Jolt reports them (added and persisted contacts; sleeping bodies report none). Off by default; turning it off clears the list. |
| `physics::primLines(o, model, out)` | An object's collision primitives (`ObjectPhysics::prims`: box, sphere, capsule along local Z) at a world pose, solid ones and the rest in two colours. Mass properties: `physics::massProps(o)`. Friction and restitution are not decoded from the data (Jolt's defaults, or `Joint3::friction`). |
| `collision::terrainLines / dynamicLines / markupLines / cameraLines` | `CollisionDebug.hpp`: terrain faces coloured solid / passable / disabled terrain group, the moving solids, markup polylines and MarkUp boxes (water volumes are type 10) in `markupColor(type)`, camera record polylines with tangent ticks and their markup links, focus points with their radius. `DebugFilter` limits by distance from an eye and by a line budget. |
| `collision::CollisionMesh::terrainGroupCount / terrainGroupModel / terrainGroupIndexEnabled` | Terrain groups by index (`Face::group`): how many, the unit model-list index (the `setTerrainGroupEnabled` key), enabled. |
| `collision::boxLines / sphereLines / capsuleLines / crossLines / probeLines` | Shape helpers. |
| `BodyDebug::owner`, `game::bodyOwner(body)` | A collider's `Dynamic::id`; `bodyOwner` maps any body to the intro uid World keyed it by (loose uid or piece `-(uid*64+k+1)`, joint / plate / joint3 `uid << 32 \| index`, ragdoll / vehicle uid, collider owner; 0 none). |
| `Scene::kDrawSleeping` | Grey for sleeping bodies in `debugLines` (part of `kDrawAll`); without it they keep their kind's colour. |
| `game::World::recordPhysicsContacts(on)` | `Scene::recordContacts` on the World's scene (the editor's only write to it; no simulation change). A fresh World (PIE Stop) starts with it off. |
| `game::laraCollisionDebug(world)` / `laraDebugLines` | `game/WorldDebug.hpp`: Lara's capsule (feet + stepUp + radius to her standing or crouched top) and her ground probe with its hit, as `Player` casts them. |

Tests: `Physics.DebugViewLeavesTheSimulationAlone`, `Collision.DebugEmittersDrawWhatTheyAreGiven`,
`CollisionRealData.DebugTerrainLinesShowDisabledGroups`.

## Water volume overrides

`UnitOverrides::water` (format version 2): per `watervolume` intro uid a `WaterOverride {original, values}` of
`formats::WaterValues`: half extents (+0x54..+0x5C), depth (+0x34), sea waves on (+0x4E bit 1), wave scale (+0x6C),
four waves (kx, ky, height share, speed), current strength / radius (+0x3C / +0x40) and horizontal-only (+0x4E bit 0).
`WaterValues::read(data)` decodes them from the intro data; `game::findWater` applies the published set's values while
the data still reads `original`, so swimming, buoyancy, the under-water view, `FrameOptions::waterVolumes` and the
sea's wave registers follow. Like other unit data they take effect when the unit loads (`World::reenterUnit()`).
`applyOverrides` only reports uids without intro data. Tests: `Overrides.WaterReadAndUnknownIntro`, the JSON round
trip, `GameReal.FindWaterAppliesWaterOverride`.

## Event graphs

Authored event graphs are an editor extension layer over the original scripts (the editor repository's
`docs/event-graph.md`): one graph per unit, stored by an editor project as `levels/<unit>.graph.json` in the schema of
`src/game/EventGraph.hpp` (`"schema": "ou-event-graph"`, versioned; `game::graph::fromJson` validates, `toJson` writes).
`formats::loadOverrides` skips `*.graph.json`.

`World::onScriptTick` (unset in the game) is called inside `World::tick` right after `script::Runtime::tick` and the unit
scripts' player-unit callbacks, before teleports, pickups and object physics; `World::reloaded` carries it. A
`game::graph::GraphRuntime` attached there runs the graphs of the loaded units: events from `script().events()` (Enter,
Out, FirstIn, Use), timers and level starts counted in ticks; conditions read the tick's state (Lara, script objects,
its own flags and counters); actions go through public APIs only (`Runtime::call`, `sendMessage`, `birth`,
`setHidden`, `setBody`, `World::cameraShake`, and the host callbacks `playSound` / `startEffect`). It keeps no wall
time and no randomness, so a run is as deterministic as the World. A new World, or ticks that do not follow on (a
restore, a reload), start a new session (its state cleared). Graph state is not saved in game saves.

`HostContext::startEffect(object, def, world, owner)` starts particle definition `def` of `pc-w\<object>.drm`'s effects
through the host loop's `fx::Library` and `fx::System` (false: effects off, no such object effects, `def` out of range).

## Sound emitter overrides

A unit override document may carry `"sfxMarkers": {"<index>": {"id", "original": [x,y,z], "position"?: [x,y,z],
"radius"?: {"<trigger>": r}}}` (formats::SfxMarkerOverride, keyed by the index in `audio::parseSfxMarkers`' list; unit
frame). `audio::applySfxOverrides` applies a record only while the marker still has that id and original position, and
a radius only to an existing trigger; it returns what it skipped. GameSound applies the registry's overrides in
`syncUnits` and, when the published registry version changes (the editor publishes an edit), re-reads every unit's
markers: their playing marker sounds stop and the triggers start over. Without a registry (the game) nothing changes.
The markers' sounds (inline SoundPlex graphs) have no override.

## Effect previews

`HostContext::objectFx(object)` is `fx::Library::get` (null without effects). `startBirth(fx, world, owner)` and
`startDef(fx, def, world, owner)` run `fx::System::startBirth` / `start` with the given ObjectFx, which may be an
editor-modified copy of the decoded one: only the effects it starts use it. `stopEffects(owner)` is `stopOwner` (live
particles finish), `tickEffects(camera)` one 60 Hz `fx::System::tick`: the world does not tick in Edit mode, so the
editor advances the system while its preview runs (every live effect moves with it). The editor previews as owner
`0x7E0FFEC7`.

## Terrain group overrides

`UnitOverrides::terrainGroups` (optional key `"terrainGroups": {"<model index>": bool}` of a version 2 document): a
terrain group's collision on or off as its unit's collision loads, keyed like `CollisionMesh::setTerrainGroupEnabled`
(the unit model-list index scripts toggle groups by). `game::loadUnitData` applies them; a model the unit has no group
for is logged (`overrides: <unit> has no terrain group of model N`). Scripts may still toggle the group afterwards, as
in the game. Like the other unit data they reach a loaded unit when it re-enters. Tests: `Overrides.TerrainGroupsRoundTrip`,
`GameReal.LoadUnitDataAppliesTerrainGroupOverride`.

## Trigger shape overrides

`UnitOverrides::triggers` (format version 2, key `"triggers"`): per trigger volume / plane intro uid a
`formats::TriggerOverride {original?, values}` of `formats::TriggerShape` (intro data +0x30 type 1 box / 2 sphere,
3 = a plane's; +0x34..+0x3C half extents; +0x40 radius; +0x44 one-sided for planes; `TriggerShape::read(data, plane)`
decodes it). `applyOverrides` puts it on the intro (`Intro::trigger`, never set by the parser); `script::Runtime::introduce`
uses `values` instead of the data's shape while the data still reads `original`, or, without `original`, for an intro
without data: an editor-added `triggervolume` / `triggerplane` intro becomes a live volume / plane that fires
Enter / FirstIn / In / Out (planes: Cross) events with no script. A volume takes types 1 / 2, a plane type 3; other
combinations are ignored. With no override set nothing changes. `script::introKind(name, scriptId, types)` is the
runtime's intro classification (by object name, volume / plane by the scripts' native base), shared with the editor's
placement palette. Tests: `Overrides.*` (round trip, apply, bad documents), `ScriptRealData.TriggerShapeOverride`
(l4_pool: a resized retail volume, an editor sphere entering, a mismatched original ignored).

## Window close

`EditorHooks::closeRequested()` is asked on every `SDL_EVENT_QUIT` (window close button, desktop logout, SIGINT /
SIGTERM) of an interactive run, and of the loading waits (loading screen hold, `World::onLoadWait`), when hooks are
attached. `true` (the default) ends the loop as before; `false` keeps it running: the editor shows Save / Don't Save /
Cancel for unsaved changes and ends the loop itself through `HostContext::quit`. Without hooks (`ou-game`), and in
replay, self-test, input-script and autopilot runs, a quit ends the loop exactly as before.

## State hash log

`OU_STATE_HASH_LOG=<file>`: the host loop writes `"<World::ticks> <World::stateHash, 16 hex>"` after every `World::tick`,
in `ou-game` and in an attached editor alike (unset or empty: nothing is computed or written). The editor's
`play_determinism` test runs the same input script through `ou-game` and through `ou-editor`'s Play and compares the two
logs line by line, so an attached editor provably leaves the simulation as the game runs it.

## Playing a project (`ou-game --project DIR`)

`ou-game --project DIR` plays an OpenUnderworld Editor project in the standalone game (`app/game/PlayProject.hpp`):
before the first World loads, every `DIR/levels/<unit>.json` override document is published as the editor publishes it
(`formats::loadOverrides` + `formats::setUnitOverrides`), and every `DIR/levels/<unit>.graph.json` event graph runs in a
`game::graph::GraphRuntime` on `World::onScriptTick` (hooked again on any new World; its sounds and effects play through
the game's mixer and effect system). Without the flag none of this runs. A malformed project stops the game with the
file named. The project id is `"<project.json name> <FNV-1a 64 of levels/ names and bytes, 16 hex>"`; quick saves and
autosaves record it (`SaveGame::project`, key `"project"`, absent without a project, so other saves are unchanged), and
loading a save whose project is not the one in play (or one in play when the save has none) prints a warning. The flag
is for the standalone game: with an editor attached it is an error (`ou-editor --project DIR` opens the project
itself). Tests: `Save.RecordsTheProject`; the editor's `editor_game_project_play` (an editor-made project changes the
ballcourt lever run's stateHash, and `ou-game --project` matches `ou-editor --project`'s Play tick for tick).

### Following the project's saves (`--project-watch`)

`ou-game --project DIR --project-watch` (it needs `--project`) reads the project again, in place, when its files change,
so the editor's Save shows in the running game without a restart. Every 250 ms, at a frame's start, `ProjectWatch`
compares the size and modification time of every file under `DIR` (not the dot folders such as `.autosave` / `.cache`,
`screenshots/`, nor `.tmp` / `.bak`); a change counts once no file was written in the last 150 ms (a save writes its
files one after the other). Then `loadPlayProject` runs again: the project is read and checked completely first, and
published only when every section loaded, so a malformed or half-written project changes nothing. On success the new
overrides are published, the event graphs swapped (their runtime state starts again), the current unit entered again in
place (`World::reenterUnit`: Lara's place and facing, her health, the camera and the neighbours' streaming stay; the
unit's script objects and enemies start from the new data), the cached scenes and effects dropped, the saves' project id
updated, `ou-game: project NAME reloaded at tick T: ..., state HASH` written to stderr and "Project reloaded" shown. A
refused project writes `ou-game: project reload refused, the old data stays: <file>: <why>` and shows "Project reload
refused: ..." for 6 s; the same bytes are not tried again until they change. A change that leaves the project id
(the fingerprint of what the game reads) as it was reloads nothing.

With the flag, `SIGUSR1` raises the window (`SDL_RaiseWindow`, then `SDL_FlashWindow` until focused: a compositor that
does not let a program raise itself only flashes its taskbar entry). This is how the editor's Focus Game works.

`app/game/PlayProject.cpp` lists every part of a project the game loads in one table (`kSections`, one function per
section: it reads and checks its files with `Ctx::read`, which also feeds the project id, and returns what publishes
them). A new project section is one function and one line there; reloading follows without further code. Without
`--project-watch` nothing of this runs and the plain game, replays and self-tests are unchanged. Tests: the editor's
`editor_game_project_reload` (a project swapped under a running `ou-game --project-watch` before its first tick: the
first 360 ticks equal a fresh load of the new project; a malformed project is refused and the run goes on) and
`editor_selftest_play_in_game_*` (the editor starts the game, saves, and the game reloads).

## Kept previews and culled collision debug

`Renderer::renderPreviewKept(slot, part, camera, w, h, look)`: `renderPreview` for a part drawn again with only its
vertices changing. The renderer keeps the part's GPU buffers and textures under `slot` while `previewLayout(part)`
(counts, indices, submeshes, textures) is unchanged and uploads only the vertices; `releasePreview(slot)` frees them.
The default
implementation is `renderPreview`. `collision::DebugFilter::clip`
(optional clip-space matrix): the debug line emitters drop triangles, faces and markup outside the view frustum, besides
the radius test (`DebugFilter::shows`). Unset, nothing changes. Tests: `Collision.DebugEmittersDrawWhatTheyAreGiven`,
`VulkanRenderer.PreviewRendersAnObjectOffscreenLikeGl` (kept and UI previews on both backends).

`Renderer::renderPreviewUi(slot, part, camera, w, h, look)`: the kept preview left on the GPU and returned as a
`NativeTexture` the UI pass samples (no readback, no UI texture upload; GL and Vulkan); `readPreview(slot)` its pixels
for tests (waits). The editor's `UiImage` holds one per view (Vulkan: a Dear ImGui descriptor set per image, freed a
few frames after the image changes; a UI backend restart drops them).

## The active project and packages (`--config`, `--no-project`)

`ou-game --config FILE` also reads `launcher.active_project`: the id of an installed project (docs/PROJECTS.md), played as
`--project <its folder>` would (before the first World, same loader, same id in saves). `--project` wins; `--no-project` plays the
unmodified game; a missing project warns and plays unmodified. A save made with another project (or none) is refused by the load
(`quickLoad`, message on screen) unless `--project-watch` is on; the menus show `PROJECT: <name>` (`Menus::projectLabel`) and
each save slot its project (`SaveSlot::project`). Without a project nothing changes: replays, goldens and self-tests are byte-identical
(a `--load` of a save made with a project and no project now fails instead of warning).

## Animation overrides

Animation data had no override path: every consumer decodes the clips of `pc-w\<object>.drm` itself (Lara's library and
her outfits, weapon, bike and switch clips, the chart and its shadow's durations, enemies, script objects with an anim
graph, Uber objects, the viewer). The layer therefore sits under all of them, at the one place they all read from:

- `cdc::setReadFilter(filter)` (`Cdc.hpp`): a process-wide, immutable-once-published hook `BigfileSet::read` calls on every
  successful read with the path and the bytes. Null (the game's state) is one atomic load and changes nothing.
  Archive-level reads (`Bigfile::read(record)`, the asset catalog) are not filtered: they show the original.
- `cdc::UnfilteredReads` (RAII, per thread): reads on that thread bypass the filter, so the editor can show a clip's retail data
  beside its edited version.
- `anim::setAnimOverrides(set)` (`anim/AnimOverrides.hpp`) installs such a filter. `AnimOverrideSet` maps an object (the
  DRM's lower-case stem: `lara`, `cat_panther`, `ms_ei_switch_oneway_wall`) to `ObjectAnimEdits`:
  - `ClipEdit`: an animation id with a whole `anim::Clip` (keyCount, timePerKey, tracks per segment / channel,
    alignPos / alignRot). An id that has a section in the DRM replaces that clip; a new id with a unique `name` is added
    (a new type-2 section and an entry at the end of the object DTP's animation list, so its list index is the original
    count + its order). Optional `commands` replace the clip's plain command events (record info & 3 == 2, `ClipCommand`:
    frame, info flags, the record's bytes from +4; the command id is the byte at record +8): other event records (effects,
    sounds) stay, the event DTP's pointers are rebased; a clip with no event list gets a new DTP.
  - `PatternEdit`: pattern `index` of the object's pattern table (rate, mode, blend, start, nextBlend, mirror, blendType,
    window, the list indices of its sub-clips); indexes after the last append a pattern. Sub-clip weights are kept by
    position (new positions: 1 for the first, else 0).
  The read of an edited object returns a patched raw DRM (`patchObjectDrm`: `toDrmImage`, the edits, `serializeDrm`; the new
  list, pattern table and their pointer relocations are appended to the object DTP, the old ones stay as dead data). It is
  cached per object while the set stays. An edit that cannot apply is skipped and named in `animOverrideWarnings()`.
  The edits of `lara` also apply to every `lara_*` outfit DRM without an entry of its own (the outfits carry the same
  1744 clips and 1502 patterns).
- `anim::encodeClip(clip, original)`: a clip as a section payload (constant channels mode 1, others mode 0; header fields
  the `Clip` does not model and the extra channels after the bones' own come from `original`). Every one of lara.drm's
  clips decodes -> encodes -> decodes to the same `Clip` (`AnimOverridesReal.EveryLaraClipReencodesExactly`). Piece-wise
  channels (mode 2) come back as per-key values.
- Persistence: `writeObjectAnimEdits` / `readObjectAnimEdits` / `loadAnimOverrides(dir)`: one versioned JSON document per
  object (`animations/<object>.json` in an editor project; `format` "ou-anim-overrides", `version` 1). A channel is `null` (the
  default), a number (constant) or base64 of keyCount little-endian f32. `ou-game --project DIR` publishes DIR/animations/*.json
  before the first World (`PlayProject::animObjects`); the files are part of the project id saves record.

Running worlds: loaded data keeps what it loaded. `World::reloadAnims()` (between ticks) re-reads Lara's clips and patterns
into her library in place (`refreshLaraAnims`: an existing clip keeps its address, so her controllers keep playing; a clip
now shorter holds its last key or wraps, `anim::sample` clamps and ignores a short track), drops the enemy-type and
script anim-set caches and the Uber anim data, and re-enters the current unit (`reenterUnit`: scripts, enemies and placed
objects restart; Lara stays). `World::reloaded()` (PIE Stop) refreshes its copy of the library first when
`anim::animOverridesVersion()` changed since the library loaded, so a reloaded world always has the published edits.
Not refreshed in a running world: carried-object ("hosted:") clips and portable data, and the `--traversal chart`
driver's request lengths and foot events (a reloaded World has them). Clips an override adds to `lara` are loaded into
Lara's library by name (`anim::addedClipNames`), so `World::playLaraClip(name)` and the event graph's `action.laraClip`
("Play Lara Clip", appended to the node palette) can play them: Lara plays it once in `State::Melee` with its root
motion, input locked, then stands idle.

With no set published nothing differs: no filter is installed, `refreshLaraAnims` is never called by the game, and
`animOverridesVersion()` stays 0 (tests `AnimOverridesReal.NoSetMeansUntouchedBytes`, the replay and golden tests).
