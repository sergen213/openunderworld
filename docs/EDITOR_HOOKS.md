# Editor extension points

The OpenUnderworld Editor lives in its own repository (`openunderworld-editor`, which pins this repository as its
`engine` submodule). This repository only provides engine-side extension points the editor uses. They are opt-in: with
no editor attached the game behaves exactly as before (replays, goldens, self-tests unchanged), and `ou-game` links no
editor code or UI library.

| Extension point | Where | Purpose |
|---|---|---|
| `FrameOptions::sceneRect` | `src/render/Renderer.hpp` | The scene renders into a sub-rectangle of the window (editor viewport panel); a resize rebuilds only the scene targets, debounced (docs/RENDERING.md "Scene rect resize") |
| `FrameOptions::debugView`, `debugDepthRange`, `Renderer::supportsDebugView()` | `src/render/Renderer.hpp` | Buffer views (albedo, wireframe, normals, depth, AO, lighting, shadow atlas, material ids, overdraw; docs/RENDERING.md "Debug views") |
| `Renderer::uiTexture()`, `render::NativeTexture`, `Renderer::renderPreview()`, `render::previewCamera()` | `src/render/Renderer.hpp` | Scene textures for UI image widgets; off-screen thumbnails / mesh and material previews (docs/RENDERING.md "Previews and UI textures") |
| `render::NativeUi`, `Renderer::nativeUi()`, `Renderer::withQueue()`, `FrameOptions::nativeUi` | `src/render/Renderer.hpp` | An app-side UI library draws through the backend's own API after the game UI |
| `Renderer::setMeshTransform()` | `src/render/Renderer.hpp` | Move an uploaded mesh without re-sending vertices |
| `app::gameMain(argc, argv, hooks)`, `app::EditorHooks`, `app::HostContext`, `app::FrameControl` | `src/app/game/EditorHooks.hpp` | ou-game's host loop as the library `ou_game_app`; the editor runs it with its hooks |
| `ou-game --editor ARGS...` | `src/app/game/entry.cpp` | Starts `ou-editor` (next to `ou-game`, else on `PATH`) with `ARGS` |
| `formats::UnitOverrides`, `setUnitOverrides()`, `loadOverrides()`, `parseOriginalUnit()` | `src/formats/Overrides.hpp` | Non-destructive edits of intros, IMF placements and unit lights, applied by `parseUnit` for every consumer |
| `script::Runtime::setPlacement()`, `game::World::setIntroPlacement()`, `World::reenterUnit()` | `src/script/Script.hpp`, `src/game/Game.hpp` | Move a placed instance in a running world; reload the current unit with new overrides |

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
| (deferred requests) | start of each frame, before its events | `HostContext::enterUnit`, `startChapter`, `restore`, `rebuildScene` run here, never inside a tick or between the scene build and the draw |
| `event(const SDL_Event&)` | each polled event, after the game's quit / resize / gamepad hotplug handling, before its input handling | `true` = consumed. Only in interactive runs: never with `--replay-input`, `--self-test`, `--input-script` or `--autopilot`, so recorded input stays as recorded. |
| `control()` | once a frame, after the events | `FrameControl`: relative mouse (none = the game's rule), `tick` (false = the World does not tick; the clock keeps its phase; world sound held), `step` (one tick), `timeScale` (scales the frame time fed to `FrameClock`; a tick stays 1/60 s), `playerInput` (false = empty `Actions` and no mouse look from live devices), `freeCamera` (enemies pose without game-camera culling) |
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
