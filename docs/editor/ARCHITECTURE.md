# OpenUnderworld Editor — architecture specification

Status: living document. Progress and milestone state: [PROGRESS.md](PROGRESS.md). Audit inputs (Phase 0) are summarised in
[AUDIT.md](AUDIT.md).

The editor is a development environment for Tomb Raider: Underworld levels built **on the existing engine**: the same
`game::World` (streaming, script runtime, Jolt physics, enemies, player), the same `render::Renderer` backends (OpenGL and
Vulkan, RT, CORTAO / RT AO, Enhanced and Original water), the same SDL3 platform layer. It adds no second renderer, physics
engine, entity system or window layer.

## 1. Executables and modes

| Binary / mode | What it is |
|---|---|
| `ou-game` | The game. Contains no editor code and no Dear ImGui. Behaviour with no editor is byte-identical to before the editor existed (all replays, goldens, self-tests). |
| `ou-editor` | The editor: the game's host loop (`app::gameMain`) with an `app::EditorHooks` implementation (`src/editor`) plugged in. Accepts every `ou-game` flag plus editor flags. |
| `ou-game --editor ...` | Launch mode: execs the `ou-editor` next to `ou-game` (same arguments minus `--editor`). Fails with a clear message when the editor is not installed. |
| Editor mode | Default in `ou-editor`. The world is loaded but does not tick; the render camera is the editor camera; input goes to the editor. |
| Play in Editor (PIE) | The world ticks with game input from the viewport; the editor snapshots world state on Play and restores it on Stop. |
| Simulate | The world ticks (physics, scripts, AI) with no player input; editor camera stays free. |
| Headless test | `ou-editor --self-test editor.json`: scripted editor commands with result assertions (see §9). Needs a display (private kwin), as `ou-game --self-test` does. |

### Why one host loop, compiled once

`src/app/game/main.cpp`'s `main()` owns the World, renderer, streamed scene, audio, effects and menus as locals (~2200
lines). Duplicating that for the editor would create a parallel engine. Instead the body becomes
`int ou::app::gameMain(int argc, char** argv, EditorHooks* hooks)` in an object library (`ou_game_app`) linked by both
executables. `ou-game`'s `main` passes `nullptr`; every hook call site is `if (hooks) ...`, so the game path is unchanged.
The hooks interface (`src/app/game/EditorHooks.hpp`) is pure C++ with no ImGui types.

## 2. Layering

```
ou-game ──► ou_game_app ──► ou_game, ou_save, ou_ui, ou_render_gl/vk, ou_audio, ou_fx, ... (unchanged engine libraries)
ou-editor ─► ou_game_app + ou_editor ──► ou_edit (data model, no UI) + ou_imgui (Dear ImGui docking, SDL3/GL3/Vulkan backends)
```

* `ou_edit` (`src/edit`): editor data model with no UI and no ImGui — instance index, override documents, project files,
  transactions / undo, picking math, validation. Unit-tested with GTest. Linked by `ou_editor`; the runtime part that applies
  an override set to parsed units lives in `ou_formats` (data only, so a project can also be played by `ou-game
  --project`).
* `ou_editor` (`src/editor`): panels, viewport tools, gizmos, the `EditorHooks` implementation. Depends on ImGui.
* `ou_imgui`: vendored Dear ImGui `v1.93.1-docking` (MIT) fetched by CMake `FetchContent` with a pinned SHA-256, built
  only when the editor is built (`OU_EDITOR`, default ON). The game never links it.

### UI framework decision

Dear ImGui (docking branch) was chosen over Qt (already used by `ou-launcher`) because it renders through the engine's own
graphics API and window (SDL3 + the renderer's Vulkan device / GL context), needs no second windowing system, is the
industry standard for in-engine editors, supports docking, persistent layouts (`imgui.ini`) and keyboard navigation. The
system `imgui` package (1.93.0, master branch, no docking, no backends) is not usable. Multi-viewport (OS windows) is off:
the Vulkan backend's present thread (frame generation) owns presentation.

## 3. Renderer integration (src/render)

Additions to `render::Renderer` / `FrameOptions`, all no-ops when unused:

* `Renderer::nativeUi()` — API kind plus the handles a UI library needs (Vulkan instance, physical device, device,
  queue, family, swapchain colour format, image counts). OpenGL: kind only.
* `Renderer::withQueue(fn)` — runs `fn` holding the backend's queue lock (Vulkan texture uploads from the UI library must
  not race the present thread).
* `FrameOptions::nativeUi` — callback that records the app's UI pass last, on top of `ui` and `overlay`, at display
  resolution: Vulkan inside a dynamic rendering of the display image (swapchain format, 1 sample, no depth, load), the
  frame's command buffer passed in; OpenGL with framebuffer 0 bound. Called once per presented image.
* `FrameOptions::sceneRect` — optional sub-rectangle of the window (pixels from the top-left) the 3D scene and its post
  chain draw into, sized to the rectangle (the editor's docked viewport panel). Outside it the frame is cleared; `ui`,
  `overlay` and `nativeUi` still cover the whole window. Unset = the whole window (unchanged behaviour).
* `Renderer::setMeshTransform(meshIndex, mat4)` (M2) — moves an uploaded mesh without re-sending vertices, with the RT
  BLAS/TLAS, bounds, LOD and motion bookkeeping `updateVertices` does.
* Debug views (M5) — `FrameOptions::debugView` (wireframe, normals, depth, AO, albedo, lighting, shadow atlas, material
  ids) as post / pipeline variants that are compiled out of the normal path.

Protected: Original preset output must remain byte-identical; RT AO, CORTAO, water shaders, FSR and frame generation keep
working inside the editor viewport.

## 4. World model for editing (src/edit, src/formats)

### Instance identity

| Thing | Stable key | Source |
|---|---|---|
| Placed instance (intro) | `(unit, uniqueId)` | `formats::Intro::uniqueId` (+0x58) |
| IMF static mesh | `(unit, imfIndex)` + original matrix check | `formats::Unit::imfs` |
| Light | `(unit, lightIndex)` + original values check | `scene::Environment::lights` |
| Portal | `(unit, portalIndex)` | `formats::Unit::portals` |
| Water volume | `(unit, markup uid)` | `collision::Markup` type 10 |
| Editor-created instance | `(unit, uid)` with uid in the editor range (bit `0x10000000`, never retail (<20000) or born (`kBornUidBit`)) | override document |

The **instance index** (`edit::InstanceIndex`) joins the parsed unit records with the runtime stores (script objects,
enemies, breakables, bikes, uber sections, render meshes tagged `@intro <uid>`) so the outliner shows every placed thing,
including scriptless props, markers, dormant and hidden instances, with its type name from `objectlist.txt`.

### Non-destructive data layers

1. Original game data: `BigfileSet` — read only, never written.
2. Project: a directory (git-friendly JSON, one file per unit) chosen by the user, never inside the game directory:
   `project.json` (name, version, game dir, settings), `levels/<unit>.json` (overrides), `assets/` (imported),
   `generated/`, `.cache/`.
3. Overrides (`formats::UnitOverrides`): per intro `{pos, rot, scale, objectId, flags, deleted}`, per IMF / light
   `{matrix | values, original}`, `added: [Intro…]`. Applied right after `formats::parseUnit` by one registry consulted
   by every consumer (`loadUnitData`, `loadLevelScene`, `Runtime::addUnit`, `findWater`, births, enemies), immutable and
   thread-safe (the streamer parses on a worker). An empty registry is the exact original data path.
4. Runtime cache: compiled shaders / pipeline cache (existing `$XDG_CACHE_HOME`).

Edits are stored in the unit frame (intro coordinates), never the world frame (world = unit + `LoadedUnit::offset`).

### Applying an edit live

* Script objects: `script::Runtime::setPlacement(uid, pos, rot)` + a collider-version bump so `World::syncObjects`
  re-runs (hinges keep their angles).
* Render: `Renderer::setMeshTransform` for meshes tagged with the uid (uber sections follow their intro); until then the
  cached unit `SceneData` copy is patched and the streamed scene re-uploaded (keyed meshes are re-placed, not re-sent).
* Create / delete / change type: written into the override document, then the unit is re-entered (`World::enterUnit`
  keeping the editor camera). Delete is a tombstone (`deleted`), never an erase, and warns about script references
  (`script::functionTargets`, `Object::links`).

### Transactions and undo

`edit::History` holds `Transaction{label, vector<Change>}`; a `Change` is a reversible diff of an override document
(before / after JSON for one key). Every editor command (property edit, transform, create, delete, duplicate, rename,
group, asset assignment) produces one transaction; gizmo drags merge into one. Undo / redo re-apply the diff through the
same live-apply path. The history is cleared only on project close; the dirty state is the history position vs the last
save.

### Saving

Atomic writes (temp + fsync + rename, previous file kept as `.bak`), validated before writing (schema version, ids
resolvable, finite numbers, no retail-id collisions). Versioned with migration functions per version. Autosave to
`.autosave/` every N minutes and on PIE start; crash recovery offers the newer autosave on open.

## 5. Editor application (src/editor)

* `EditorApp` implements `app::EditorHooks`; owns ImGui context, `Workspace` (dock layout, panels, preferences), the
  `EditorCamera`, `Selection`, `edit::History`, the open `Project`.
* Panels are classes with `draw()` and a stable id: Viewport, Outliner, Details, Content Browser, Log, Console, World
  Settings, Rendering, Water, Physics, Animation, Audio, Effects, Profiler, Validation, Event Graph. Each panel reads and
  writes engine state only through `ou_edit` services or the engine's public APIs.
* Command registry (`Command{id, label, shortcut, enabled(), run()}`) used by menus, toolbar, shortcuts and the command
  palette, so every control has one implementation.
* Input routing: SDL events go to ImGui first; events ImGui wants are not passed to the game; in PIE the viewport
  forwards game input when it has focus (relative mouse only then).
* Viewport: `FrameOptions::sceneRect` = the viewport panel's rectangle; perspective fly / orbit camera
  (RMB+WASD, Alt+LMB orbit, MMB pan, wheel zoom, F focus, Home frame all), orthographic top / front / side (M2), gizmos
  (translate / rotate / scale, axis and plane constraints, local / world, grid / angle / scale snapping), selection by CPU
  ray cast against collision + render-mesh triangles, bounds / volumes / lights / markers drawn as `debugLines`.

## 6. Play in Editor

Play: `save::capture(world)` (bit-exact, includes Jolt state) and the editor camera are stored; game input is routed
from the viewport; the world ticks with the normal loop (audio, fx, script). Pause stops ticks; Step runs one tick; time
scale scales the `dt` fed to `FrameClock` (never `CombatState`). Stop: `save::apply` of the snapshot (unit reload),
`GameSound::reset/resume`, `fx::System::clear`, editor camera restored; `World::stateHash()` before Play and after Stop
must match (asserted by the editor self-test). Runtime changes are never written to the project unless the user picks
"Keep simulation changes" for supported properties.

## 7. Debugging and profiling

Log panel (captures stderr lines of the process, severity by prefix, search, filter), console (registered commands), CPU
profiler (`World::tickTimes`, frame timings), renderer stats (`RtStatus`, resident counts, upscaler summary), physics
stats (`Scene::bodyCount/activeBodyCount`, Jolt debug lines via a `physics::Scene::debugLines` added inside
`Physics.cpp` so Jolt stays private), fx counts, script events and failures, validation reports.

## 8. Rendering, lighting, water, AO, physics, gameplay, animation, audio, effects tools

Each tool panel edits the real settings / data the engine consumes (`config::GraphicsConfig` through the existing apply
path, `FrameOptions` fields, unit environment overrides, water volume markup overrides, object physics inspection,
script object state, `anim` sampling on copies, `fx::Library` definitions). Where the original format cannot express a
change, the tool says so and stores it as a documented override — never pretends.

Event graph: the original logic is SCMD bytecode; the editor shows the real wiring (instance links, vtable events,
messages) read-only, and authored graphs run in a documented extension layer (`edit::GraphRuntime`) ticked after
`script::Runtime::tick`, acting through `Runtime::call`, `sendMessage`, `World::sendUberCommand`, `birth`, `setHidden`.

## 9. Testing

`ou-editor --self-test FILE.json` runs editor commands (`open-level`, `select`, `set-transform`, `set-property`,
`duplicate`, `create`, `delete`, `undo`, `redo`, `save`, `reload`, `play`, `stop`, ...) and assertions on the resulting
engine state, project files and rendered frames (`expect` probes like the game self-test). ctest `editor_selftest_*`
run with absolute scratch `XDG_DATA_HOME` / `XDG_CONFIG_HOME` and a scratch project directory, never the user's dirs or
the game directory. `ou_edit` has GTest unit tests (overrides round-trip, undo/redo, migration, uid allocation, picking).

## 10. Rules

The absolute development rules of the editor brief apply: no engine replacement, protected systems untouched (SDL3,
Jolt, water shaders, RT AO, CORTAO, lighting, reflections), original files never written, no invented formats, no
decorative controls — a control that cannot work is absent or disabled with the reason in its tooltip.
