# Editor Phase 0 audit — index and conclusions

Audited tree: `main` at `12632a1` (0.62.2), tagged `baseline/pre-editor`. Detailed reports (file:line references, APIs,
gaps, risks) per area:

| Area | Report |
|---|---|
| App lifecycle, SDL3, input, menus/UI, config, self-test | [audit/app.md](audit/app.md) |
| Renderer (GL/Vulkan, FrameOptions, RT, AO, water, post, capture) | [audit/render.md](audit/render.md) |
| Levels, instances, resources, transforms, saves | [audit/world.md](audit/world.md) |
| Physics (Jolt), animation, player, camera, script, AI, audio, fx, cinematics, snapshots | [audit/systems.md](audit/systems.md) |
| Build, tests, tooling, dependencies | [audit/build.md](audit/build.md) |

## Answers to the first-assignment questions

* **Scenes and levels.** A unit DRM is parsed four times into four unit-frame copies: `formats::Unit` (records),
  `game::UnitData` (gameplay lists), `scene::SceneData` (render) and `collision::CollisionMesh`. `game::World` streams
  several units at once; world position = unit position + `LoadedUnit::offset`.
* **Objects.** A placed instance is a `formats::Intro` (0x90 bytes) keyed by `uniqueId`; type = `objectId`
  (objectlist.txt). Runtime state is spread over `script::Runtime::objects()` (only triggers, switches, doors, scripted,
  spline and receptacle intros), `ai::Enemies`, breakables, bikes, pickups, grapples, uber sections and render meshes
  tagged `@intro <uid>`. Plain props have no runtime object.
* **Resources.** No asset manager: each consumer reads `pc-w\<name>.drm` from the `BigfileSet`; meshes/textures carry
  process-unique keys for GPU residency; textures/materials are deduplicated by cdc section id.
* **Transforms.** Intro: Euler XYZ radians (`R = Rx·Ry·Rz`), position, rarely-used scale. Three independent copies at
  runtime (script `Object.pos/rot`, collider cache, baked `MeshData::transform`), none synchronised after load.
* **Materials/shaders.** `scene::Material` + original D3D9 SM3 shaders translated to GLSL/SPIR-V at load
  (`ShaderTranslate`); Enhanced water / AO / sky are our own GLSL compiled at build time (Vulkan) or runtime (GL).
* **Physics ↔ objects.** Jolt is private to `Physics.cpp`; bodies are keyed by intro uid and rebuilt from keyed lists
  every tick; Lara is not a Jolt body (custom capsule on `CollisionMesh`). No Jolt debug renderer.
* **Serialization.** Saves are versioned JSON of runtime state per uid; placement always comes from the DRM. Nothing
  serialises authored level data — the override layer is new.
* **Decoding.** `cdc::BigfileSet` / `parseDrm` / `formats::*` decode everything; DRM writers exist (round-trip tested)
  but game files are never written.
* **Editor viewport.** One renderer interface for both backends; needs a native UI pass, a scene sub-rectangle and a
  per-mesh transform update (see ARCHITECTURE.md §3).
* **Missing for inspection/editing.** A unified instance index, an edit path for transforms (script, collision, render),
  create/delete with a reserved uid range, an override registry applied at parse time, picking, an ImGui-capable render
  pass, an editor camera, event interception, text input, a log sink, Jolt debug drawing.
* **Suitable existing APIs.** `Renderer` (upload / updateVertices / drawFrame / debugLines / meshOpacity / readBackbuffer),
  `World` accessors and `stateHash`, `save::capture/apply`, `CollisionMesh::raycast`, `physics::Scene` read-only mirrors
  and `SegmentCaster`, `script::Runtime` objects / events / debugLines / onCall, `anim` sampling, `fx` counts,
  `config` apply paths, the self-test harness.
* **Must not break.** Replays (~70), goldens, `stateHash`/save bit-identity, determinism (no wall time or editor camera in
  a tick), Original preset byte-identical output, RT/TLAS bookkeeping, FSR history, the present thread, user saves/config
  (absolute scratch XDG dirs in every test), read-only game data.
