# Phase 0 audit: application lifecycle and platform (ou-game, ou-viewer, ui, config, platform)

Repo: /mnt/1st4TB/Projects/openunderworld (main). All line numbers are from the current tree. Note: `docs/audit/PROTECTED_SYSTEMS.md` cites older main.cpp lines (e.g. PollEvent at 3046); the real ones are below.

## Executables (CMakeLists.txt)

| target | source | links | role |
|---|---|---|---|
| `ou-game` (L550) | `src/app/game/{main,Autopilot,SelfTest,Cinematic,Sound}.cpp` | ou_game ou_save ou_ui ou_render_gl ou_render_vk ou_config ou_video ou_audio ou_fx | the game |
| `ou-viewer` (L292) | `src/app/viewer/main.cpp` | ou_render_gl ou_render_vk ou_placeholder ou_formats | DRM / level fly-camera viewer |
| `ou-launcher` (L470) | `src/launcher/main.cpp` (Qt 6) | | config editor; starts `ou-game --config FILE [launcher.game_args]` detached (main.cpp:1178-1205) |
| tools | ou-asset, ou-audio, ou-import, ou-text, ou-movie, ou-imgdiff, ou-sign, ou-chapter-data, ou-golden | | CLI tools |

`ou_ui` (L547) = `src/ui/{Ui,Hud,Art,Pda}.cpp`, linked to `ou_render_common ou_locale ou_formats`.

## (a) How it works now

### 1. ou-game CLI (`main.cpp:66-118` Options, `120-158` usage, `160-300` parseArgs)

The `--config FILE` pass runs first (L161-174). It loads `config::Config` into `gameDir`, `renderer`, `width`, `height`, `fov`, `vsync`, `fullscreen`, `graphics`, `game`, `controls`, and keeps `configPath` plus `configWritten` as the merge base. Other flags then override it.

Without `--config`, the user's config.json is never read (XDG alone does nothing).

Flags:
- **Boolean:** `--no-vsync`, `--fullscreen`, `--no-overlay`, `--show-collision`, `--show-triggers`, `--show-enemies`, `--no-enemies`, `--intro`, `--no-audio`, `--sync-loads`, `--no-movies`, `--no-cinematics`, `--draw-last`, `--self-test-trace`, `--chart-shadow`.
- **Graphics (valued):** every graphics flag goes through `config::applyGraphicsFlag(GraphicsConfig&, flag, value)`: `--preset`, `--msaa`, `--rt*`, `--ao*`, `--water*`, `--ocean`, `--atmosphere`, `--shafts`, `--weather`, `--upscaler`, `--fsr-quality`, `--sharpness`, `--frame-generation`, `--fx`, `--anti-lag`, `--tonemap`, `--time-of-day`, `--day-length`, `--brightness`, `--shaders`.
- **Entry:**
  - `--game-dir` (required)
  - `--level pc-w\\unit.drm` (trimmed to the unit name)
  - `--chapter 0-8` (`game::kChapters`)
  - `--load SLOT`
  - `--cine NAME [--cine-shots N]`
  - `--spawn X,Y,Z,YAWDEG` (gives `game::Spawn`)
  - `--camera X,Y,Z,TX,TY,TZ[,UX,UY,UZ[,FOV[,NEAR]]]` (overrides the render camera and the fx range gate)
  - `--camera-follow DX,DY[,DIST,HEIGHT]`
  - `--target X,Y,Z`
  - `--weapon`
  - `--die SEC`
  - `--lang`
  - `--traversal legacy|chart`
- **Run control:**
  - `--frames N` (exit after N frames, final report)
  - `--screenshot out.ppm` (written via `renderer->readBackbuffer` at the last frame, L4426)
  - `--render-hz HZ` (fixed virtual dt)
  - `--input-script`, `--autopilot PLAN --record-script OUT`, `--record-input` / `--replay-input` (EventLog)
  - `--self-test FILE [--self-test-report OUT]`
  - `--report-objects UID,...`
  - `--music-wav`
  - `--chart-trace/state/rng`
  - `--water-debug 0-6`
  - `--width/--height/--fov/--renderer auto|opengl|vulkan`
- **Subcommand:** `ou-game chart-dump ...` (L2259-2282).

Without `--level/--chapter/--load/--cine` the game starts at the main menu (`menuStart`, L2310).

### 2. Startup order (`main` L2257)

1. **Arg parse.** `SelfTest::load(opt.selfTest)` overrides level/spawn/chapter/load, cinematics, movies and ocean (L2284-2307). It refuses save/load scenarios unless `XDG_DATA_HOME` is redirected (`selftest::unsafeSaveReason()`).
2. **Simulation data before any window** (L2312-2507):
   - `cdc::BigfileSet(gameDir, specMask)`
   - optional `chart::Shadow`
   - `locale::loadStrings`, `ui::loadArt(bf)`
   - `std::make_unique<game::World>(unitLoader, unit, loadLaraAnims(...), spawn)`
   - `World::setAsyncStreaming(worker lambda)`, unless `--sync-loads`
   - `streamed.build(...)` produces `scene::SceneData`
3. **SDL** (L2509): `ou::platform::SdlInit sdl(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)`; when `!sdl.ok`, return `kExitSkip` (77). Movies get their own plain window (`playMovie`, L2516).
4. **Audio** (L2538-2574): `audio::Mixer`, `Music`, `app::GameSound` (also under `--no-audio`, so script timing holds).
5. **Renderer and window** (L2576-2592), in this order:
   - `render::selectRenderer(opt.renderer, render::createBackend, chosen, note, error)`, which calls `preWindowSetup`
   - `SDL_CreateWindow("OpenUnderworld", w, h, renderer->windowFlags() | RESIZABLE | HIGH_PIXEL_DENSITY | [FULLSCREEN])`
   - `renderer->init(window, error)`, `setVsync`, `upload(scene)`
   The GL context or Vulkan surface is created inside the backend's `init`; the app never touches GL or Vk directly. `WindowPtr` is declared before the renderer so its destruction order is safe.
6. **UI and live-apply** (L2646-2980): `ui::Menus menus`, `ui::Hud hud`, menu movie, and these lambdas:
   - `fillControls`/`applyControls`
   - `fillGraphicsMenu`/`applyGraphics`
   - `applyLanguage`/`applyVolumes` (write-back)
   - `menuAudio`/`resetAudio`/`resumeAudio`
   - `loadGame`, `openPause`, `fillPda`, `act(ui::Action)` (L3126), `nav(ui::Nav)` (L3240), `useDevice` (L2979)
   - a blocking loading screen (`drawLoadingFrame`, L3004-3065: its own SDL_PeepEvents mini-loop + `SDL_Delay(5)`)
7. **Loop setup** (L3364-3450):
   - `interactive = !script && !replay && !autopilot && !selfTest`
   - `selfTest->attach(*world)`, `selftest::Engine engineState`
   - `SDL_SetWindowRelativeMouseMode(window, interactive && !menuStart)`
   - `platform::DeviceState devices`, pads map
   - `engine::FrameClock clock(game::kTickSeconds /*1/60*/)`
   - `bool overlay = !opt.noOverlay`
   - `handleInput` lambda

### 3. Main loop (`while (running)` L3452 - L4440)

```
renderer->beginInput();                       // Anti-Lag marker
while (SDL_PollEvent(&e)) {                   // L3456
  QUIT -> running=false; GAMEPAD_ADDED -> open (not in replay/selftest);
  WINDOW_PIXEL_SIZE_CHANGED -> renderer->resize({w,h}) (only for current window);
  if (!replay && !selfTest) handleInput(e);
}
if (interactive) SDL_SetWindowRelativeMouseMode(window, menus.screen()==None);
dt = renderHz ? 1/renderHz : wall delta;
for (n = clock.advance(dt); n>0; --n) {        // L3474 fixed 60 Hz
  replay events / selfTest->deviceEvents(*world) -> handleInput
  Actions a = selfTest ? selfTest->actions(w, readDevices(...)) : script ? script->at(appTicks)
            : autopilot ? autopilot->step(...) : game::readDevices(opt.controls, devices);
  moveFilter (tru.exe stick filter); ++appTicks; mixer pause/mix
  if (menus.screen()!=None) { scriptNav; sonar fly; selfTest->paused(); continue; }  // world frozen
  pause/pda edges; mouse look into a.look; quicksave/load edges
  world->tick(a); chartShadow->tick; respawn audio; selfTest->observe(*world)
  autosave; script movies; combat/gadgets/effects/weather ticks; music; sound; hud.tick/update; engineState fill
}
if (selfTest && selfTest->done()) { report; exitCode; break; }   // ~L3840
if (drawLast && ...) { ++frame; continue; }                        // skip drawing
swapFrom -> backend swap (L3744); outfit; streamed.syncParts; rebuild+upload scene on version change
poses at clock.alpha() (lara/enemies/bikes/objects/plants/combat/gadgets) -> renderer->updateVertices
render::Camera cam from world->interpolatedCamera(alpha) (+shake, --camera override)  // L3864-3885
F1 overlay lines (vector<string>)                                     // L3904
ui::Canvas canvas(w,h,&*art); backdrop; hud.draw; subtitles; PDA/sonar images; menus.draw(canvas, strings)  // L3962-4040
debug lines (collision/triggers/enemies/tracers/rope) in a double buffer
FrameOptions fo; fo.overlay=lines; fo.debugLines; fo.ui=canvas.vertices (L4066); fo.uiImages={art, movie/screen, extras} (L4073); graphics fields from opt.gfx
effects.frame(cam, aspect, world, fo); bubbles; lights; unitClips
renderer->drawFrame(cam,{w,h},fo);  // L4328
selfTest engine probes; ++frame; --frames end: report, screenshot, running=false
renderer->present();
```

Frame pacing: vsync only (`renderer->setVsync`). There is no sleep in the main loop (only in the loading screen). `FrameClock` caps catch-up at 8 ticks and drops the excess.

### 4. Input path

- `platform::DeviceState::apply(const SDL_Event&)` (Input.hpp:34-43) tracks keys, mouse buttons and the pad in use (hotplug adopt). Other pads are ignored.
- `game::readDevices(Controls, DeviceState)` produces `game::Actions` each tick (game layer; `Controls` is compiled from `config::InputConfig`).
- `handleInput` (main.cpp:3393-3450) handles, in order:
  - recording (`platform::eventLine`)
  - `devices.apply`
  - hard-coded F1 (overlay toggle) and F7 (water debug)
  - mouse motion accumulated into `mouse` only when no menu is open
  - `platform::pressedBy(e)` into `InputRef`, then BUTTON CONFIGURATION capture (`menus.capturing` → `game::rebind`)
  - while a menu is open: `opt.controls.menuNav(*r)` → `nav(ui::Nav)`
  - otherwise the pause binding opens the pause menu
- Mouse: relative mode in play; mouse look is converted into `a.look` per tick (`kMouseSensitivity * controls.mouseScale`).
- Text input: none. No `SDL_StartTextInput` or `SDL_EVENT_TEXT_INPUT` anywhere in the repo, and no clipboard use.
- Replay determinism: live, replayed (`EventLog::next`) and self-test events (`SelfTest::deviceEvents`) all go through the same `handleInput`. In replay/self-test mode, live SDL device events are not fed at all (`if (!replay && !selfTest)`).

### 5. Menus, display settings and HUD drawing

All of it is immediate-mode quads, CPU-built each frame.

- `ui::Canvas` (Ui.hpp:44-77) holds `std::vector<render::TextVertex> vertices`. Methods:
  - `rect(x,y,w,h,color)`
  - `image(img, x,y,w,h,u0,v0,u1,v1,color)`, sampling `uiImages[img]`
  - `sprite(id, cx,cy,w,h,color,flip)`, `spriteRotated`
  - `fontText(x,y,scale,utf8,color,tracking,reveal)` → advance, using the original game font from `ui::Art`; `fontWidth`
  - Virtual 640x480 space: `unit()`, `sx()`, `sy()`
- `render::TextVertex{float x,y,u,v; uint32_t color}` (Renderer.hpp:31-36) is a screen-pixel triangle list. The `u` range selects the source: `u<0` solid; `0..1` the built-in debug glyph atlas; `2..4` `uiImages[0]` (menu art); `4..6` `uiImages[1]` (movie / screen image); `>=6` `uiImages[2]` (extras).
- `RgbaImage` is re-uploaded only when its `version` changes.
- `ui::Menus` (Ui.hpp:272-345) is a screen stack. Methods: `open(Screen)`, `close()`, `screen()`, `mainMenu()`, `tick(seconds)`, `draw(Canvas&, Strings&)`. Input arrives as `Nav` via main's `nav()`; selections come back as `ui::Action` handled by main's `act()`. State fields (volumes, `graphics` = `ui::GraphicsOptions`, capturing, ...) are read and written directly by main.cpp.
- Display / graphics settings: `app::graphicsMenu(GraphicsConfig, Display, desktop)` maps config to `ui::GraphicsOptions`; `app::applyGraphicsMenu(opts, GraphicsConfig&, Display&)` maps back (Graphics.hpp:72,96). main's `applyGraphics` (L2717-2760) then:
  1. resolves the config, then sets vsync / fullscreen / size through SDL
  2. sets `swapFrom` for a backend switch
  3. marks the config dirty
- Draw order inside the backend: scene → `debugLines` → `ui` → `overlay` (GlRenderer.cpp:1297 `drawOverlay(vp, overlay, ui, uiImages)`). There is no scissor or clip rect for UI vertices and no per-batch texture handle; scissor is used only for portal clips.
- The overlay is `FrameOptions::overlay` (`span<const std::string>`): top-left diagnostic text, toggled by F1, built at main.cpp:3904-3960. It shows unit, FPS, tick, renderer description, RT/FSR summary, Lara state/clip/pos, enemies, water and effects counts. A leading `'!'` highlights a line.

### 6. Logging and debug facilities

- Logging is plain `std::fprintf(stderr, "ou-game: tick %llu ...")` throughout. There is no logger class and no level filtering.
- Debug visual flags: `--show-collision` (`collisionLines(world->collision())`), `--show-triggers` (`appendTriggerLines`), `--show-enemies`, F7 water debug view, the F1 overlay, `--report-objects`, `--self-test-trace`, `OU_FRAME_TIMES=file` env var (frame/tick CSV).
- `--frames` end-of-run summary (L4340+): final tick/unit/state/pos, `world->stateHash()`, weather/RT/frame/tick timing.
- There is no console, no in-game command line and no ImGui.

### 7. Self-test (`SelfTest.hpp`, `docs/SELFTEST.md`)

- `SelfTest::load(path)` / `parse(json)` throw on a malformed scenario (exit 2).
- `Entry{level, spawn[4], chapter, levelChapter, load, cinematics, seaSwell, chartState, chartSpawn}` replaces the CLI entry.
- Per-tick hooks called by main:
  - `attach(World&)` (fixtures)
  - `deviceEvents(World&)`: SDL events through `handleInput`
  - `actions(World&, devicesActions)`
  - `observe(World&)` after `world->tick`
  - `paused()` while a menu is up
  - `saved/loaded`
  - `setEngine(const selftest::Engine*)`: renderer/HUD/audio facts copied by main
- Scenario JSON: `{version:1, name, chapter, level|chapter|load, spawn, fixtures[], steps:[{step, input[] (InputScript lines) | plan | events, duration, until{probe,op}, expect[{probe, eq/ne/min/max/near+tol/in/seq/has, over}]}]}`. Unknown keys are errors.
- Asserting: `Condition::holds(Value)`; `Tracker` samples every tick (`Over::End/Max/Min/Any/All`). Probes are named `player.*`, `step.*` (`Measurements`), `engine.*`, `hud.*`, `audio.*`, `save.*`.
- Report: `report()` produces JSON, `summary()` goes to stdout. Exit 0 pass / 1 fail.
- ctest: `game_selftest_<name>` for each `tests/selftests/*.json`, needs `OU_GAME_DIR` and a display.

### 8. config.json (`src/config/Config.hpp`)

- `Config{gameDir, drm, renderer, width, height, fullscreen, fov, vsync, updatesEnabled, updateChannel, updateManifestUrl, graphics: GraphicsConfig, controls: InputConfig, game: GameConfig, ...}`.
- `GraphicsConfig` is string/optional knobs; `resolve()` turns it into `GraphicsSettings` (plain ints/bools, throws on bad values).
- `InputConfig{bindings map action->names, mouseSensitivity, invertX/Y, moveStick, lookStick, vibration}`.
- `GameConfig{volumes, subtitles, reticles, helperButtons, trainingText, language, tailoring[4], traversal}`.
- API:
  - `config::load(path)`: missing file gives defaults; throws on bad JSON
  - `save(path, c)`: atomic, drops unknown keys
  - `saveChanges(path, base, edited)`: writes only the diff onto the file currently on disk, keeps unknown and hand-edited keys
  - `configHome/dataHome/stateHome/defaultConfigPath()`
  - `applyGraphicsFlag`
- Live apply in ou-game: menu fields are compared with `applied*` copies (`appliedGraphics`, `appliedInput`). `apply*` lambdas push changes to `opt.gfx`, `renderer->setVsync`, `SDL_SetWindowFullscreen/Size`, or `swapFrom` (backend swap at L3744: new window + `selectRenderer` + `init` + re-upload, old renderer `shutdown()` first). Write-back goes through `saveChanges` only when `--config` was given.

### 9. Headless and automation modes

- No display: `SdlInit.ok == false` → exit 77. No renderer → 77.
- No true no-window mode exists. Automation runs in a private `kwin_wayland --virtual` session (docs/SELFTEST.md).
- `--draw-last` runs every tick but draws only the final frame (self-test: never). `--render-hz` gives a deterministic dt; `--sync-loads` gives deterministic streaming; `--no-audio` / `--music-wav` avoid a device; `SDL_VIDEODRIVER=dummy` is used by some tests (per memory notes).

### 10. ou-viewer (`src/app/viewer/main.cpp`)

- Its own `Options` (L32-52): `--drm`, `--level`, `--cam X,Y,Z,YAW,PITCH`, `--anim`, `--show-collision`, `--frames`, `--screenshot`, graphics flags, `--config`.
- Window at L327, loop at L402, `SDL_PollEvent` at L404, `drawFrame` at L532. RMB + WASD fly camera.
- No World, physics or scripts. It is a template for a lightweight loop, but it does not use the real game systems the editor must use.

## (b) APIs an editor can reuse

- `ou::platform::SdlInit(SDL_InitFlags)`, `WindowPtr`, `GamepadPtr` (Sdl.hpp).
- `ou::platform::DeviceState::apply(const SDL_Event&) -> bool`, `pressed(InputRef, DeviceState)`, `pressedBy(SDL_Event) -> optional<InputRef>`, `parseInput`/`inputName`, `eventLine`, `EventLog::{parse,load,next}` (Input.hpp).
- `ou::engine::FrameClock(double step, int maxSteps)`: `advance(dt) -> int`, `alpha()`, `ticks()`, `step()`. Pausing the simulation = don't call `world->tick` (the menu path already does this and calls `selfTest->paused()`).
- `ou::render::selectRenderer(name, createBackend, chosen, note, error) -> unique_ptr<Renderer>`.
- `ou::render::Renderer` virtuals:
  - `windowFlags()`, `preWindowSetup(err)`, `init(SDL_Window*, err)`
  - `upload(const SceneData&) -> vector<string>`, `uploadPart(id, shared_ptr<const SceneData>)`, `releasePart(id)`
  - `updateVertices(meshIndex, span<const Vertex>) -> bool`
  - `resize(Viewport)`, `drawFrame(const Camera&, Viewport, const FrameOptions&)`, `readBackbuffer(Viewport) -> Image`, `present()`
  - `setVsync(bool)`, `description()`, `rtStatus()`, `beginInput()`, `shutdown()`
- `ou::render::FrameOptions` fields usable for editor visuals without touching the renderer:
  - `debugLines` (`span<const DebugLine{float a[3], b[3]; uint32_t color}>`, world-space, depth-tested): gizmos, bounds, selection outlines, collision
  - `overlay` (`span<const string>`): text panels
  - `ui` (`span<const TextVertex>`): any screen-space triangles
  - `uiImages[0..2]`: RGBA images with version
- `ou::ui::Canvas(w,h,const Art*)`: `rect`, `image`, `fontText`, `fontWidth`, `vertices`. It can be reused for a simple custom-drawn editor panel set, with no clipping.
- `ou::render::Camera` (`position`, `lookAt(target)`, `up`, `verticalFovDeg`, `nearZ`, `farZ`). The `--camera` override path (main.cpp:3881-3885) shows how to replace the game camera for one frame; a fly camera can be substituted at the same place.
- Existing helpers in main.cpp's anonymous namespace: `collisionLines(world->collision())`, `appendTriggerLines(world->script(), lines)`, `appendEnemyLines(*world, lines)`, `toScreen(cam, fov, w, h, worldPos)` (world→screen projection, used for the reticle), `writePpm`, `quickSave/quickLoad(World&, slot)`, `listSaves()`, `logState(...)`.
- `ou::config::{load, saveChanges, resolve, applyGraphicsFlag, configHome, dataHome}`: an editor settings block can live in config.json; unknown keys survive `saveChanges`. Note that `save()` drops unknown keys.
- `ou::app::SelfTest` plus the scenario JSON: reusable as an automated test harness for editor actions (probe the World after an edit). `SelfTest::probe(World&, name)` gives point queries.
- `app::graphicsMenu`/`applyGraphicsMenu` and the `applyGraphics` lambda: the existing settings apply path, which an editor settings panel should call rather than duplicate.

## (c) Missing for editor inspection and editing

1. **No module boundary in ou-game.** `World`, renderer, scene, streamed meshes, menus, sound and every apply lambda are locals of `main()` (L2257-4444). An editor needs either:
   - code inside `main()` guarded by `opt.editor` (cheapest), or
   - a refactor of the loop body into a struct (`GameApp { World, renderer, scene, ... }`) with `pollEvents/tick/buildFrame/draw` methods (large and risky; touches protected code).
2. **No event interception point.** `SDL_PollEvent` (L3456) feeds `handleInput` directly. An editor UI needs a filter before `handleInput(e)` that can consume the event, plus a way to stop relative mouse mode (L3469 forces it when `menus.screen()==None` in interactive runs).
3. **No text input.** The editor must call `SDL_StartTextInput(window)` and handle `SDL_EVENT_TEXT_INPUT` / `TEXT_EDITING`. The game binds letter keys (WASD, E, F, ...) as actions, so key events must be swallowed while an editor widget has focus.
4. **No ImGui-capable render path.** ImGui needs:
   - a font atlas texture: only 3 fixed `uiImages` slots exist, all used by the game (0 art, 1 movie/screen/PDA, 2 extras); the editor could take slot 2 when EXTRAS isn't shown, or a 4th slot must be added
   - per-draw-command clip rects: not supported, the UI pass has no scissor
   - user textures, e.g. a scene texture preview: not supported
   Two ways to get there: convert ImGui draw lists into `TextVertex` triangles (works without clipping; ImGui's per-command `ClipRect` would be ignored, so scrolling panels break), or add a new `FrameOptions` member (e.g. `span<const UiDrawCmd{clip, image, first, count}>`) implemented in both GlRenderer (`drawOverlay`) and VkRenderer. The second is the clean option. Using imgui's own `imgui_impl_vulkan`/`imgui_impl_opengl3` is not possible without access to the backends' command buffer / context, which `Renderer` does not expose.
5. **No picking.** There is no screen→world ray API and no object hit test. A CPU raycast against `collision` (ou_collision) or Jolt is needed; `toScreen` exists only in the world→screen direction.
6. **No free camera in ou-game.** The camera always comes from `world->interpolatedCamera` or the static `--camera`. An editor fly camera would have to replace `cam` at L3864-3885. The viewer has one (WASD/RMB) to copy.
7. **No sim pause/step control apart from menus.** The world is frozen only while `menus.screen()!=None`, and that branch also pauses world sound and runs menu nav. Editor pause/step needs its own flag that skips `world->tick` but keeps `appTicks` and replay alignment sane (or deliberately disables recording).
8. **No live reload of edited data.** Scene changes upload only when the `World` version counters change (L3790: `unitsVersion`, `enemies().version`, `lightsVersion`, `visibilityVersion`, `bornVersion`, ...). An edit must bump one of these, or set `streamed.version = ~0ull` (the existing force-rebuild idiom, used e.g. in `onCinematic`).
9. **No structured logging or console.** stderr only; an editor log panel would have to capture stderr or add a sink.
10. **No usage or flag for an editor mode** in `parseArgs`, and no CMake option.

### Recommended insertion points

- **Mode flag:** `ou-game --editor` (add `bool editor` to `Options`, L66; parse at L190). Reason: it gets the real World, streaming, renderer, scene build and audio for free. A separate `ou-editor` target would have to duplicate about 2000 lines of `main()` setup, or come after a large refactor. A later step can split the loop into a library, but not in Phase 0. Set `interactive` false-ish for mouse mode (L3366/L3469) when the editor wants the cursor.
- **SDL events to ImGui first:** in the poll loop at L3456-3467:
  ```
  if (editor && editor->processEvent(e)) continue; // after the QUIT / PIXEL_SIZE_CHANGED / GAMEPAD_ADDED switch
  ```
  placed after the switch (so quit and resize still work) and before `handleInput(e)`. Also gate `SDL_SetWindowRelativeMouseMode` at L3469.
- **Simulation gate:** inside the tick loop next to the menu branch (L3518): `if (editorPaused) { ...; continue; }`.
- **Camera override:** after L3885, `if (editor) cam = editor->camera(cam);`.
- **Draw:**
  - Gizmos: append to `frameLines` before L4058 (`fo.debugLines`).
  - UI: append to `canvas.vertices` before `fo.ui = canvas.vertices` (L4066), or set a new `fo.editorUi` member drawn by both backends after `ui`/`overlay`.
- **Settings:** reuse the `applyGraphics`/`applyVolumes` lambdas and `config::saveChanges`.

## (d) Risks and things that must not break

- **Determinism and replays:**
  - `handleInput` records events (`--record-input`) and is the only path for replay and self-test device events.
  - Swallowing or adding events in editor mode must never happen when `replay`/`selfTest`/`script` is active. Live events are already skipped then.
  - `appTicks` and `FrameClock` semantics are checked by `game_render_rate_smoke` and `Game.SimulationIndependentOfRenderRate`. The FrameClock contract (≤ 8 steps per frame, drops excess) is a protected system.
- **Protected systems** (`docs/audit/PROTECTED_SYSTEMS.md`): SDL3 platform layer, FrameClock, the Vulkan RT/AO and water shaders, the self-test system (114 `game_selftest_*` + `game_replay_*`). Do not replace SDL3, Jolt, water shaders or RT AO.
- **Renderer contract:**
  - GL caches line uploads by pointer+size (hence the double `lineBuffers`, L4048). Any new per-frame span must follow the same rule.
  - `uiImages` upload only on a `version` change.
  - Changing `FrameOptions` means both GlRenderer and VkRenderer, plus `ou_vk_tests`/`ou_viewer_tests` fakes.
  - The renderer swap (L3744) recreates the window, so editor state holding `SDL_Window*` or backend resources must re-init on swap.
- **Relative mouse mode / interactive:** forced each frame when no menu is open (L3469); the editor must coordinate with it or the cursor gets captured.
- **User data safety:**
  - ou-game writes saves to `$XDG_DATA_HOME/openunderworld/saves` and config via `saveChanges` when `--config` is set.
  - Editor testing must use absolute scratch `XDG_DATA_HOME`/`XDG_CONFIG_HOME` (a relative XDG value silently falls back to the real user dirs; this has destroyed user saves before).
  - Editor writes must never target the game dir (`/mnt/1st4TB/Tomb Raider Underworld`, read-only).
- **Hotkey collisions:** F1 (overlay), F5/F9 (quicksave/load via bindings), F7 (water debug), Esc (pause binding) and letter keys are game bindings. Pick editor toggle keys outside `config::InputConfig` defaults, or consume events only while the editor has focus.
- **The loading screen runs its own blocking mini-loop** (L3004-3065, `SDL_PeepEvents` + `SDL_Delay`). Editor UI won't draw or receive input during chapter loads unless hooked there too.
- **`--draw-last` and self-test skip drawing entirely** (L3842). Editor code in the draw section must not change simulation state, or headless runs diverge from drawn ones.
- **main.cpp is 4444 lines of tightly coupled lambdas.** Prefer additive `if (opt.editor)` hooks over moving code, to keep the existing tests and replays byte-identical.

I skipped: GlRenderer/VkRenderer UI pass internals (only checked that `drawOverlay(vp, overlay, ui, uiImages)` exists and that scissor is used only for portals), `game::readDevices`/`Controls` internals, launcher details. Risk: the ImGui clip-rect gap is inferred from the `TextVertex`/`FrameOptions` API; confirm by reading `GlRenderer::drawOverlay` and the Vk UI pass before choosing the render route.
