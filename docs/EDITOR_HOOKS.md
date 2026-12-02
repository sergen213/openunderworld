# Editor extension points

The OpenUnderworld Editor lives in its own repository (`openunderworld-editor`, which pins this repository as its
`engine` submodule). This repository only provides engine-side extension points the editor uses. They are opt-in: with
no editor attached the game behaves exactly as before (replays, goldens, self-tests unchanged), and `ou-game` links no
editor code or UI library.

| Extension point | Where | Purpose |
|---|---|---|
| `render::NativeUi`, `Renderer::nativeUi()`, `Renderer::withQueue()`, `FrameOptions::nativeUi` | `src/render/Renderer.hpp` | An app-side UI library draws through the backend's own API after the game UI |
| `FrameOptions::sceneRect` | `src/render/Renderer.hpp` | The scene renders into a sub-rectangle of the window (editor viewport panel) |
| `Renderer::setMeshTransform()` | `src/render/Renderer.hpp` | Move an uploaded mesh without re-sending vertices |
| `app::gameMain(argc, argv, hooks)`, `app::EditorHooks`, `app::HostContext`, `app::FrameControl` | `src/app/game/EditorHooks.hpp` | ou-game's host loop as the library `ou_game_app`; the editor runs it with its hooks |
| `ou-game --editor ARGS...` | `src/app/game/entry.cpp` | Starts `ou-editor` (next to `ou-game`, else on `PATH`) with `ARGS` |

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
