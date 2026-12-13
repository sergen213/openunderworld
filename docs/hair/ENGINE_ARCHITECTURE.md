# Strand hair: engine audit and integration design (Phase A)

Scope: where a TressFX-5.0-class strand hair system for Lara plugs into OpenUnderworld, and the contract the
implementers (Phase B onwards) build against. Audited at worktree `agent/Hair`, HEAD `298f39d9` ("Release 0.75.0").
Tags: **[O]** observed in code/docs (file:line), **[I]** inferred, **[U]** unknown. Paths are relative to the repo root.
Companion documents: `UPSTREAM_RESEARCH.md` (TressFX 4.1/5.0 facts), `LARA_GROOM.md` / `ASSET_PIPELINE.md` (Lara's
original hair and the groom), `LICENSING.md` / `SOURCE_PROVENANCE.md`.

---

## 1. Audit findings

### 1.1 Today's hair: two CPU chain solvers driving the hair bones

| Fact | Evidence |
|---|---|
| Lara's skeleton = 116 model segments + 37 hair-chain "virtual" bones (116..152). Hair attach points 113..115 hang under the head segment 17; ponytail chain from 113 (7 segments), front strands from 114 / 115 (15 each). | [O] `docs/formats/ANIMATION.md:54`, `:58-72`; `docs/ROADMAP.md:31` |
| Every outfit has the 37-particle rig, but hair pivots differ per outfit (up to 13.4 units). | [O] `docs/GAMEPLAY.md:364` |
| **Gameplay** hair = `anim::HairSim`, a position-based Verlet chain (gravity, damping, `follow` carry, distance links, 2 body capsules), stepped once per 60 Hz tick in `World::updatePose`, then `apply()` rewrites the hair bones of the model-space pose. | [O] `src/anim/Hair.cpp:34-145`, `src/anim/Anim.hpp:198-250`, `src/game/World.cpp:2035-2105` (step at `:2100-2102`) |
| Lara's hair parameters (`laraHair`: capsules spine 14→16 and head 17, gravity 12 m/s², per-group damping, 16 iterations, follow 0.8). | [O] `src/game/World.cpp:293-308` |
| **Cutscene** hair = `cine::ChainCloth`, a port of tru.exe's chain cloth solver (0x45D680 / 0x45FAB0 / 0x45AB00), per actor, on world-space stream bones; reset on cut frames (`Player::clothResetFrame`). | [O] `src/cine/ChainCloth.cpp:1-375`, `src/cine/Cine.hpp:250-331`, `:188`; caller `src/app/game/Cinematic.cpp:429-436`, `:822` |
| The legacy hair state is **saved**: `runtime.hair` = HairSim particles (current, previous, target), plus the posed `bones`. | [O] `src/game/Camera.cpp:306-307`, `:486`; `docs/SAVES.md:76` |
| [I] An older memory note says gameplay uses the ChainCloth solver too; the code says otherwise (World owns `anim::HairSim hair_`, `src/game/Game.hpp:2216`). Trust the code. | [O] code above |

Consequence: the strand system must **not** replace or stop `HairSim` — saves, replays and the camera read the
pose it writes. Strand hair is a pure render-side consumer of the body pose.

### 1.2 Pose pipeline and timing (60 Hz tick vs. render)

| Fact | Evidence |
|---|---|
| Fixed 60 Hz sim, variable render rate; `alpha()` = fraction of the next tick; >8 due ticks drop time. | [O] `src/engine/FrameClock.hpp:11-49` |
| Per tick: `World::tick` → `updatePose` builds `bones_` (model space, root held at bind; root motion is in the player position) and keeps `prevBones_`. | [O] `src/game/World.cpp:2035-2105`, `src/game/Game.hpp:2217`; main loop `src/app/game/main.cpp:4076`, `:4172` |
| Per render frame: `World::pose(alpha)` slerps `prevBones_`→`bones_`; `interpolated(alpha)` gives the player transform. | [O] `src/game/World.cpp:2012-2021`, `:2234-2237` |
| Lara is **CPU-skinned** every frame: `LaraMeshes::pose` computes `skinPalette(skeleton, pose(alpha))`, the world matrix `m = modelMatrix(s.pos, yaw, pitch, roll)`, skins to world space, writes COLOR0 = per-bone wetness, and calls `Renderer::updateVertices`. | [O] `src/app/game/main.cpp:385-417`, called at `:4448-4450` (before `drawFrame` at `:4771`) |
| Cutscenes skin actors the same way from world-space stream bones (`palette` + identity world); a Lara-less stream poses Lara from `World::pose(alpha)`. | [O] `src/app/game/Cinematic.cpp:815-849`, `:860-876` |

Consequence: the final pose for a frame exists **on the CPU, at render time, already interpolated**, as a model-space
skin palette plus one world matrix. Feeding exactly that palette to the GPU hair (same frame, same alpha) removes the
one-frame lag by construction [I].

### 1.3 Vulkan renderer (`src/render/vk/VkRenderer.cpp`, 7 349 lines, one class)

| Topic | Facts | Evidence |
|---|---|---|
| Structure | One `VkRenderer` class in an anonymous namespace; Vulkan 1.3, dynamic rendering, sync2; **one graphics queue** (no async compute); `kFramesInFlight = 2`. FSR lives in its own file/class (`vkfsr::Context`) — the pattern to copy. | `:283`, `:615`, `:3867-3990` (`:3903-3905` features); `src/render/vk/VkFsr.hpp:9-61` |
| Memory | `LinearAllocator` bump allocator over 64 MiB blocks (no free list); `createBuffer(mem, size, usage, props)`; per-upload `Generation` memory; deferred destruction via `bury()` / `retire()`. | `:340-404`, `:4999`, `:6325`, `:6479-6516` |
| Descriptors / pipelines | Per-feature pools + layouts + push constants (splash fluid: `createFluid` / `recordFluid` is a complete compute template); shared `pipelineCache_` saved on shutdown. | `:3082-3170`, `:4788`, `:2122-2135` |
| Device features | bufferDeviceAddress / descriptor indexing only enabled with RT; subgroup basics are core 1.1; no float atomics enabled. | `:3886-3905` |
| Frame order | acquire → `recordPending` → first-RT `buildRayTracing` → `recordVertexUploads` (CPU-skinned meshes + their BLAS refits) → ocean / wave field / water textures → TLAS update → sun shadow atlas → PSSM → planar reflection / monitor view → main pass (exterior, depth pre-pass + RT AO/GI + CORTAO, opaque then blended `inside` draws) → water copies + second pass (Enhanced water, splash fluid, fx) → under-water particles → FSR masks → shafts → post → overlay → FSR / frame generation. | `:943-947`, `:1034`, `:1096`, `:1348`, `:1491-1548`, `:1555-1600`, `:1716`; GPU marks `:7194-7199` |
| Character draws | `GpuMesh::character` = skinned to bone ≥ 16; blended (`Blend::Alpha`) character submeshes write depth when a later pass reads depth (`needDepth`) and opacity ≥ 1 — the 0.75.0 see-through-ponytail fix. | `:483-485`, `:1020`, `:1267-1270`, `:6382-6385` |
| Draw order | `drawOrder`: exterior, then opaque in mesh order, then blended back-to-front by mesh centre; **`SubMesh::shadowOnly` submeshes are skipped in colour passes** (both backends). | `src/render/RenderCommon.hpp:103-165` |
| Sun shadows | Cascaded atlas; opaque + Alpha (alpha-tested at 50 %) casters with `castsShadow`; one generic shadow pipeline; meshes culled per cascade. | `:2605-2659` |
| RT | BLAS per moving mesh (skinned: PREFER_FAST_BUILD + refit), merged static BLASes, TLAS update in place. Ray masks: 1 solid, 2 water, 4 shadow caster, 8 detail; shadow-only submeshes get mask 4 only. Geometry records (`RtGeometry`, 48 B) let shaders fetch `scene::Vertex` (72 B) by device address; skinned hits closer than 10 units are skipped (`ouSelfSkip`). | `:305-313`, `:5874-5990` (`:5890` masks), `:6216-6229`, `:6290-6300`; `src/render/sun.glsl:80`, `:118-151` |
| RT indirect | `rt_indirect.comp` (AO, sun bounce, probe volume) traced from the opaque pre-pass depth/normals. | `:2861-3006`, call at `:1535-1538` |
| FSR | Jitter on every scene projection; motion = camera reprojection + per-mesh pass for meshes moved by `updateVertices` (GPU `prevVertices` copy at frame start, `movedFrame`); reactive mask for blended/fx. | `:4402-4720` (`:4650-4670`), `:822-850` |
| Settings → pipelines | `applySettings` recreates scene pipelines (sample count, HDR format, RT, pre-pass) with a `waitIdle`. | `:2555-2589` |
| Timing | `OU_VK_PRESENT_STATS` timestamp pool: 15 frame marks + fluid (3) + AO (2) + RT passes; printed at shutdown. | `:7194-7262` |
| Shaders | Engine GLSL compiled **at build time by glslc** (`find_package(Vulkan REQUIRED COMPONENTS glslc)`) into `.inc` SPIR-V arrays included by `VkRenderer.cpp`; libshaderc only compiles the translated TRU shaders at load; **DXC is optional** (fetched for FSR; without it FSR is left out). | `CMakeLists.txt:57-66`, `:111-190`; `src/render/vk/VkRenderer.cpp:200-245`; `third_party/fidelityfx-sdk/CMakeLists.txt:2-21`; `tools/ffx_shaders.py` |

### 1.4 OpenGL renderer

`src/render/gl/GlRenderer.cpp` (2 918 lines): GLSL 4.60 sources as raw strings, own shadow and AO pre-pass, same
`drawOrder` (so `shadowOnly` is honoured), no RT, no FSR [O `:89-450`, `:1110`, `:1133`]. Decision: **OpenGL keeps the
original hair** (spec §29); it gets no hair code at all.

### 1.5 Scene data hooks

| Fact | Evidence |
|---|---|
| `SubMesh` flags usable for hiding: `drawGroup` (+ `hideDrawGroups`, used for Lara's Thor gear), `castsShadow`, `shadowOnly`. | [O] `src/scene/Assets.hpp:50-90`, `:354-362` |
| Lara's meshes are the last block of the streamed scene; `hideDrawGroups` already filters them in `StreamedScene::build`; `laraMeshes.meshIndices` lists them (cutscenes reuse it). | [O] `src/app/game/main.cpp:1219-1231`; `src/app/game/Cinematic.cpp:276`, `:305` |
| Scene rebuild trigger (units, enemies, lights, born, `laraHiddenGroups`, fixtures). | [O] `src/app/game/main.cpp:4389-4394` |
| Keyed mesh reuse keeps the old `GpuMesh` submeshes, but Lara's meshes are dirty every frame (`updateVertices`) and are therefore re-created on every upload, so a submesh flag change takes effect on rebuild. | [O] `src/render/vk/VkRenderer.cpp:666`, `:718-736`, `:6420-6428` |

### 1.6 Settings, launcher, menu

A graphics setting crosses seven places [O, traced with `rt_profile`]: `GraphicsConfig` (string/optional, JSON-facing)
`src/config/Config.hpp:27-78`; `GraphicsSettings` (resolved; **new fields at the END**, positional initialisers in tests)
`:79-113`; `resolve` / `load` / `save` / `applyGraphicsFlag` `src/config/Config.cpp:45-47`, `:85`, `:120-134`, `:261-263`,
`:344-357`; in-game menu model `src/app/game/Graphics.hpp:28-123` + `ui::GraphicsOptions` `src/ui/Ui.hpp:228-243` +
rows `src/ui/Ui.cpp:668-686`; launcher Graphics page `src/launcher/main.cpp:338`, `:474-505`, `:623`, `:1052`, `:1135`;
and the one copy into `FrameOptions`, `applyGraphicsSettings` `src/app/game/main.cpp:3777-3787` (play and cutscenes).

### 1.7 Self-test and ctest

- `ou-game --self-test FILE.json [--self-test-report OUT.json]`: scenario steps at fixed 60 Hz, World probes, JSON
  report; `selftest::Engine` carries renderer facts (`engine.rt_*`, `engine.ao_*`) [O `src/app/game/main.cpp:83-85`,
  `:239-240`, `:2526-2552`, `:3963-3972`; `src/app/game/SelfTest.hpp:100-130`; `docs/SELFTEST.md:349-363`].
- ctest: `ou_self_test()` globs `tests/selftests/*.json` (OpenGL, 160×120, `SKIP_RETURN_CODE 77`), separate drawn
  `game_selftest_engine`, golden frames `render_golden_*`, gtest binaries per library (`ou_anim_tests`, `ou_vk_tests`, …)
  [O `CMakeLists.txt:326-348`, `:635-665`, `:1161-1165`].
- Frame-time stats exist: `--frames N` + `--no-vsync --render-hz` print mean / p95 / max [O `main.cpp:4072`, `:4844-4870`].

### 1.8 Environment inputs (water, wetness, wind)

| Input | Where | Evidence |
|---|---|---|
| Swimming | `PlayerState::water` (markup index, −1 = not swimming); `World::surfaceZ()`; `World::submerged()` = head under water this tick | [O] `src/game/Game.hpp:487`, `:1119`, `:1879` |
| Wetness | `World::wetness()`: 7 regions + 160 per-bone values (tru.exe drying 0.0002 / 30 Hz frame); already fed to the skin shader as COLOR0 | [O] `src/game/Game.hpp:1350-1360`, `:1891`; `main.cpp:398-407` |
| Water volumes for per-strand tests | `FrameOptions::waterVolumes` (AABB, max z = surface incl. sea waves) | [O] `src/render/Renderer.hpp:80-84`, `:320` |
| Wind | `Bends::wind(unit, pos)` = the unit wind (tru.exe Wind_GetAtPoint); rain drift `Weather::wind`; streams answer 0 wind | [O] `src/game/Bend.hpp:80-81`, `src/game/Game.hpp:1892`; `src/render/Renderer.hpp:171-175`; `src/cine/ChainCloth.cpp:207` |
| Units | Z up, 316.056 units = 1 m | [O] `docs/GAMEPLAY.md:4074` |

No `World` change is needed for hair inputs [I].

### 1.9 Editor

The editor (`openunderworld-editor`) builds the engine as submodule `engine` pinned to `int/editor` [O
`openunderworld-editor/CMakeLists.txt:18`]. `int/editor` is **not** an ancestor of `agent/Hair` (65 commits apart) and
its `Renderer.hpp` already adds `DebugView` / `FrameOptions::debugView` [O `git grep debugView int/editor`]. The editor
drives frames through `FrameOptions` (`src/editor/RenderSettings.cpp:206`) and poses skeletons with `anim::skinPalette`
(`src/editor/AnimWorkbench.cpp:183`).

---

## 2. Integration design

### 2.1 Principles

1. **Render-side only.** Hair reads the pose and environment; nothing in `ou_game` reads hair back. Saves, replays,
   `stateHash`, Jolt and gameplay are untouched; `HairSim` / `ChainCloth` keep running (saves + fallback).
2. **One input struct per frame** (`hair::Frame`) filled by the app from what `LaraMeshes::pose` / the cutscene loop
   already compute; passed by pointer in `FrameOptions`. `nullptr` = original hair, zero GPU work.
3. **Vulkan only**, in its own file (`VkHair.cpp`) like `VkFsr.cpp`; `VkRenderer.cpp` gets call sites only.
4. **GLSL + glslc** (required already) for all hair shaders: TressFX 4.1 HLSL (MIT) is ported by hand with
   provenance comments, not compiled with the optional DXC [I: keeps hair available on every Vulkan build; DXC-only would
   make it vanish like FSR without DXC].
5. **Legacy hair is hidden by submesh flags at scene build**, never by deleting data, so switching back is a rebuild.

### 2.2 Module layout

```
src/hair/                      ou_hair (static lib: glm, ou_formats headers, scene/anim headers; no GPU API)
  HairTypes.hpp                renderer contract: hair::Quality, hair::Frame, hair::Instance, hair::Status (header-only PODs)
  Groom.hpp / Groom.cpp        hair::Groom asset (groups, guide strands, follow params, material, ≤16-bone binding), load/validate,
                               TressFX .tfx/.tfxbone import; embedded default grooms (CMake file(READ HEX) → gen/hair/*.inc)
  Binding.hpp / Binding.cpp    bind a Groom to an outfit skeleton (per-outfit pivots), scalp triangle attach;
                               legacy hair identification + hiding (hair::stripLegacyHair)
  Controller.hpp / .cpp        per-frame orchestration: preset table, LOD + adaptive budget, environment
                               (wetness, submersion, wind), discontinuity resets; fills hair::Frame
  RefSolver.hpp / .cpp         CPU reference of the GPU solver (unit tests, self-test tolerance checks)
src/render/vk/VkHair.hpp/.cpp  vkhair::HairRenderer: GPU resources, pipelines, simulate / draw / shadow / motion / BLAS
src/render/vk/shaders/hair_common.glsl, hair_skin.comp, hair_sim.comp, hair_follow.comp,
                      hair_strands.vert, hair_strands.frag, hair_shadow.frag, hair_resolve.frag (Phase D)
src/app/game/HairTest.hpp/.cpp --self-test-hair / --benchmark-hair runners
tests/test_hair.cpp            ou_hair_tests (CPU only)
```

Spec name → engine name: `TressFXSystem` → `hair::Controller`; `HairAsset`/`HairGroom`/`HairMaterial` → `hair::Groom`
(+ `Groom::Group`, `Groom::Material`); `HairInstance` → `hair::Instance` (CPU) / `vkhair::Instance` (GPU);
`HairSkinning` → `hair::Binding` + `hair_skin.comp`; `HairSimulation` → `hair_sim.comp` + `hair::RefSolver`;
`HairRenderer`/`HairShadowSystem`/`HairRayTracingSystem`/`HairResourceManager`/`HairSDFGenerator` → `vkhair::HairRenderer`
methods; `HairCollisionSystem` → `hair::Groom::colliders` (capsules) + SDF passes in `hair_sim.comp`;
`HairLODController` + `HairEnvironmentState` → `hair::Controller` + fields of `hair::Instance`.

### 2.3 The renderer contract (`src/hair/HairTypes.hpp`)

```cpp
namespace ou::hair {
enum class Quality : uint8_t { Original, Low, Medium, High, Ultra, Cinematic, Adaptive };
struct Instance {                                  // one character (Phase 1: Lara only)
    const Groom* groom = nullptr; uint64_t groomVersion = 0;   // backend uploads when the version changes
    std::span<const glm::mat4> palette;            // anim::skinPalette output (model space), this frame's alpha
    glm::mat4 toWorld{1};                          // LaraMeshes::pose `m`; identity in cutscenes (world-space bones)
    bool reset = false;                            // discontinuity: load, respawn, level change, cine cut, teleport
    float wetness = 0, submersion = 0;             // 0..1 (World::wetness head bones; head under water)
    float waterSurfaceZ = -1e30f;                  // per-strand submersion test
    glm::vec3 wind{0}, waterFlow{0};               // world units/s
};
struct Frame {
    Quality quality = Quality::Original;           // resolved preset fields below
    int simRate = 120, iterations = 2, strandsPerGuide = 4;  // simRate Hz, local-shape iterations
    float thickness = 1, budgetMs = 0, lodScale = 1;
    uint8_t collision = 0, transparency = 0, shadows = 1;    // 0 capsules/1 sdf; 0 opaque/1 blended; 0 off/1 map/2 deep
    bool wind = true, wetness = true, rt = false;
    float gameTime = 0;                            // FrameOptions::time (pause holds it): the sim clock
    std::span<const Instance> instances;
    uint8_t debug = 0;                             // 0 off, 1 guides, 2 roots, 3 colliders, 4 LOD, 5 tangents, 6 SDF slice (editor / OU_HAIR_DEBUG)
};
struct Status {
    bool supported = false, active = false;        // device can; last frame simulated + drew strands
    std::string reason;                            // why not ("OpenGL: original hair", "OU_VK_NO_HAIR", shader / OOM error)
    uint32_t guides = 0, strands = 0, vertices = 0;
    uint64_t bytes = 0;                            // GPU memory held by hair
    float simMs = 0, drawMs = 0, shadowMs = 0;     // last timed frame (OU_VK_PRESENT_STATS or a hair test)
};
}
```

`FrameOptions` gets one field, `const hair::Frame* hair = nullptr;` (placed last). `Renderer` gets
`virtual hair::Status hairStatus() const { return {}; }` and, for tests only,
`virtual bool hairReadback(std::vector<glm::vec4>& positions) { return false; }` (synchronous; never called in play).

### 2.4 Data flow per frame (play)

```
tick(s) 60 Hz:  World::updatePose → bones_ (+ legacy HairSim, unchanged)
render frame:   LaraMeshes::pose  → palette = skinPalette(pose(alpha)), m          (existing, main.cpp:394-395)
                hair::Controller::frame(world, palette, m, events) → hair::Frame   (new, same call site)
                fo.hair = &hairFrame → Renderer::drawFrame
GPU (VkHair):   palette → per-frame host-visible SSBO (frame in flight; ~10 KB)
                hair_skin.comp   roots + rest frames, lerped prev→cur palette per substep (≤16 influences / root)
                hair_sim.comp    n = floor(acc / (1/simRate)) substeps, capped at 4 (excess dropped, like FrameClock):
                                 integrate (gravity, wind, drag/buoyancy) → VSP → global shape → local shape × iterations
                                 → length → collision (capsules; SDF later) → finalize (keep prev for interpolation)
                hair_follow.comp follow strands + tangents + LOD count → render buffer (pos/tangent, + previous frame)
                shadow / pre-pass / main / FSR motion draws read that buffer (vertex pulling, ribbons built in the VS)
```

- **No CPU readback, no extra queue sync**: everything is recorded into the frame's one command buffer.
- **Sim clock** = `FrameOptions::time` deltas (game time: pause → 0 substeps → frozen hair). Render interpolates
  `prev → cur` simulated positions by `acc · simRate`, so 60/120 Hz sims look smooth at 240 Hz [I].
- **Resets**: app sets `Instance::reset` on load, respawn (`World::respawns()` change), scene rebuild of Lara, cine cut
  (`Player::clothResetFrame`), outfit change; `hair_sim.comp` also resets when the root jumps > 600 units in one frame
  (same threshold as `selftest::Measurements::kTeleport`, `SelfTest.hpp:70`) [I]. A reset re-poses strands to the bind
  shape and runs a short settle (e.g. 30 substeps) inside that frame.
- **Cutscenes**: `Cinematic.cpp` fills one `Instance` for the actor with `inst->intro == -1` (bones are world space:
  `toWorld = I`, palette from `a.skeleton`; `:815-849`) or from `World::pose(alpha)` when the stream has no Lara track
  (`:860-876`), and sets `v.frame.hair`.

### 2.5 Where each pass slots into `VkRenderer::drawFrame`

| # | Hair call | Insert at | Notes |
|---|---|---|---|
| 1 | `hair_.simulate(cmd, frame)` | after `recordVertexUploads(cmd)` (`:947`), before the TLAS update (`:1034`) | compute; barrier to vertex/compute reads |
| 2 | `hairRt_.build(cmd, hair_, …)` (`VkHairRt.cpp`, wave 3) | same block; geometry records via `vkCmdUpdateBuffer`, `writeInstances` on instance change | procedural-AABB tube BLAS over a fixed strand subset, refit each frame (rebuild every 8); instance appended in `tlasInstances()` with mask **16** (`kOuMaskHair`); see `RAY_TRACING.md` |
| 3 | `hair_.drawShadow(cmd, viewProj[c])` / `hairDeep_.record(cmd, …)` | inside `recordShadowPass` per cascade; the deep pass right after it | with `hair_shadows = deep` the strands leave the cascades and the deep opacity map (`VkHairDeep.cpp`, `DEEP_SHADOWS.md`) carries the hair's sun shadow |
| 4 | `hair_.drawPrepass(cmd)` | after `prepass(inside)` (`:1533`), same rendering | depth + normal so RT AO/GI, the visibility map and CORTAO see hair |
| 5 | `hair_.drawMain(cmd, camera)` | in the `inside` loop (`:1548`) at the first non-opaque draw | opaque-coverage strands (alpha-to-coverage with MSAA, dither + FSR otherwise) **before** blended scenery (yacht panes in front of Lara). Writes depth → water / atmosphere respect it (the 0.75.0 lesson, `:1267-1270`). Phase D ShortCut: end rendering here, run the K=3 passes, resume (the splash-fluid end/resume pattern, `:1590-1600`) |
| 6 | `hair_.drawMain(cmd, mirroredCamera)` | planar reflection / monitor view pass (`:1348`) | else hair vanishes from mirrors once legacy hair is hidden |
| 7 | `hair_.drawMotion(cmd)` + reactive | `recordFsrMasks` (`:4650-4670`) | current vs previous render positions |
| 8 | pipeline (re)create | `applySettings` → `createScenePipelines` / `destroyScenePipelines` (`:2555-2593`) | sample count / format / pre-pass follow the scene |
| 9 | timestamps | `gpuBegin` (`:7221`): `kHairMarks = 4` after the RT queries | sim, shadow, draw, resolve |

### 2.6 Legacy hair: hide / restore

`hair::LegacyMode { Visible, ShadowOnly, Hidden }` and `bool hair::stripLegacyHair(scene::MeshData&, LegacyMode)`:

- Applied in `StreamedScene::build` right after the `hideDrawGroups` loop (`main.cpp:1225-1231`) to Lara's meshes; the
  cutscene reuses those meshes, so one call site covers both.
- A submesh is legacy hair when its triangles' vertices are weighted to the hair chain/attach bones (113..152) and it is
  `Blend::Alpha` [I; exact rule and per-outfit bone list from `LARA_GROOM.md`]. If hair and scalp share a submesh, the
  function reorders that submesh's index range so hair triangles become a trailing submesh of their own (scalp kept).
  The modified mesh gets `key = 0` (sent each upload) so no stale GPU copy is reused.
- `ShadowOnly` (Phase B–C, before hair shadows exist): `shadowOnly = true` → skipped by `drawOrder` in every colour pass,
  still in the shadow atlas and RT mask 4. `Hidden`: submesh removed — chosen when hair shadows are on and either RT
  shadows are off or the hair BLAS stands in for the cards (`main.cpp` `hairLegacyMode`).
- Rebuild trigger: add `hairLegacyMode != streamed.hairLegacyMode` to the condition at `main.cpp:4390-4394`. The mode is
  `Visible` whenever `fo.hair == nullptr`, the renderer reports `!hairStatus().supported`, or `hairStatus().reason`
  becomes non-empty at runtime (OOM, pipeline failure) — the next frame rebuilds with the original hair: the game stays
  playable (spec §29).
- Skinning keeps all vertices (shadow, snow-coat bounds `main.cpp:388-389` unchanged).

### 2.7 OpenGL and unsupported devices

OpenGL: `hairStatus()` default (`supported = false`, reason "OpenGL: original hair"); the app sends `fo.hair = nullptr`
and `LegacyMode::Visible`. Vulkan: `OU_VK_NO_HAIR=1` simulates unsupported (as `OU_VK_NO_RT` / `OU_VK_NO_FSR`). Hair
`rt` silently degrades to the shadow map when RT is off.

### 2.8 Settings and presets

Resolved by `config::resolve` into `GraphicsSettings`; copied to `hair::Frame` in `applyGraphicsSettings`
(`main.cpp:3777`). Initial preset table (Phase F tunes it by measurement; strand counts from spec §27):

| Quality | Strands (target) | sim Hz | iterations | collision | transparency | shadows | rt |
|---|---|---|---|---|---|---|---|
| original | — legacy hair, no hair work — | | | | | | |
| low | 5–10 k | 60 | 1 | capsules | opaque | map | off |
| medium | 15–25 k | 120 | 2 | sdf | opaque | map | off |
| high | 30–50 k | 120 | 3 | sdf | blended | deep | with RT on |
| ultra | 60–100 k | 120 | 4 | sdf | blended | deep | with RT on |
| cinematic | 100–150 k | 240 | 5 | sdf | blended | deep | with RT on |
| adaptive | high's settings, strand count scaled each frame so hair GPU time ≈ `hair_budget_ms` | | | | | | |

Default `hair = "original"` until Phase G validation flips the enhanced default.

As built (2026-12-13; `src/config/Config.cpp` `kHairPresets`): the table holds, except that transparency is `opaque`
on high and adaptive too (blended costs 0.4–2.2 ms more at 4K: `OIT.md` §5); ultra and cinematic draw `blended`. Shadows
`map` switch to the deep map under RT sun shadows (`DEEP_SHADOWS.md`). The resolved strand counts are in
`TRESSFX_5_INTEGRATION.md`.

### 2.9 Test hooks

- `ou_hair_tests` (gtest, CPU only, no game data): `RefSolver` invariants (finite positions/velocities, length
  preservation tolerance, frame-rate independence across 30/60/144/240 Hz frame sequences, reset after teleport),
  groom validation (counts, offsets, bone indices, normalised weights), `stripLegacyHair` on a synthetic mesh.
- `ou-game --self-test-hair REPORT.json [--level L] [--renderer vulkan]`: brings up the level, forces a hair quality,
  drives scripted root motion (spin, sprint stop, teleport, swim in/out by overriding `Instance` env, frame-rate sweep,
  quality switch to original and back), reads strands back through `hairReadback` (test only), checks root attachment,
  finite values, stretch, capsule penetration against the CPU-skinned body, legacy-hide state, `Status` and Vulkan
  validation message count; writes the JSON of spec §33 (test id, expected, actual, pass, GPU/driver, settings, timings,
  memory). Exit 0 / 1 / 77 (skip: no `OU_GAME_DIR`, no display, no Vulkan).
- `ou-game --benchmark-hair REPORT.json [--level L --camera ... --frames N]`: same scene twice (hair original, then the
  configured quality), `--no-vsync`, hair timestamps (`kHairMarks`) + frame-time mean / p95 / p99 / 1 % / 0.1 % lows
  (reuse `main.cpp:4844-4870`), hair bytes; never claims FG frames as native.
- ctest: `ou_hair_tests` (gtest_discover_tests), `game_hair_selftest` (Vulkan, private KWin per project rules,
  `SKIP_RETURN_CODE 77`, label `hair`); benchmark registered with label `perf` only (not in the default sweep).
- Scenario probes for existing self-tests: `engine.hair_requested`, `engine.hair_active`, `engine.hair_reason`,
  `engine.hair_strands` in `selftest::Engine`.

### 2.10 Saves, checkpoints, editor

- **Saves**: no new fields. `runtime.hair` stays the legacy `HairSim` state; strand state is reset on every load /
  respawn / level change. Switching quality never touches the World [O hair state path above; I: design].
- **Editor hooks** (editor repo, later): it must fill `hair::Frame` in its own frame build (PIE / `GameWindow`, previews)
  or hair stays original there; groom edits as project override JSON loaded through `hair::Controller::setGroom(path)`
  (same as dev flag `--hair-groom`); `hair::Frame::debug` maps onto the editor's `DebugView` once `int/editor` and this
  branch meet; a Hair & Groom panel registers through the editor's `Panel.hpp` factory / `EditorApp.cpp` chain / CMake
  list (editor-side conflict points).

---

## 3. Naming contract (one source of truth)

```
Config JSON (object "graphics")         GraphicsConfig field (Config.hpp)         CLI flag (applyGraphicsFlag)
  "hair"              "original"|"low"|"medium"|"high"|"ultra"|"cinematic"|"adaptive"
                                         std::string hair = "original"            --hair <same values>
  "hair_sim_rate"     0 (preset) | 60 | 120 | 240
                                         int hairSimRate = 0                      --hair-sim-rate N
  "hair_iterations"   0 (preset) | 1..20 int hairIterations = 0                   --hair-iterations N
  "hair_thickness"    0.25..4.0 (1)      float hairThickness = 1.0f               --hair-thickness X
  "hair_collision"    "auto"|"capsules"|"sdf"
                                         std::string hairCollision = "auto"       --hair-collision V
  "hair_transparency" "auto"|"opaque"|"blended"
                                         std::string hairTransparency = "auto"    --hair-transparency V
  "hair_shadows"      "auto"|"off"|"map"|"deep"
                                         std::string hairShadows = "auto"         --hair-shadows V
  "hair_wind"         bool (unset = on)  std::optional<bool> hairWind             --hair-wind on|off
  "hair_wetness"      bool (unset = on)  std::optional<bool> hairWetness          --hair-wetness on|off
  "hair_rt"           bool (unset = preset, needs rt on)
                                         std::optional<bool> hairRt               --hair-rt on|off
  "hair_budget_ms"    0 (preset) | 0.1..5.0 (adaptive target)
                                         float hairBudgetMs = 0                   --hair-budget MS

GraphicsSettings (resolved; appended AFTER `int rtProfile`, in this order):
  int hair = 0;               // hair::Quality: 0 original 1 low 2 medium 3 high 4 ultra 5 cinematic 6 adaptive
  int hairSimRate = 120;      // Hz
  int hairIterations = 2;
  float hairThickness = 1;
  int hairCollision = 0;      // 0 capsules, 1 sdf
  int hairTransparency = 0;   // 0 opaque, 1 blended
  int hairShadows = 1;        // 0 off, 1 map, 2 deep
  bool hairWind = true, hairWetness = true, hairRt = false;
  float hairBudgetMs = 0.8f;
resolve() throws on unknown values / out-of-range numbers, like the other fields.

Render contract:   src/hair/HairTypes.hpp  namespace ou::hair { Quality, Instance, Frame, Status }
                   render::FrameOptions::hair   (const hair::Frame*, nullptr = original hair)  — last field
                   render::Renderer::hairStatus() const;  Renderer::hairReadback(...) (tests only)
Legacy:            hair::LegacyMode { Visible, ShadowOnly, Hidden };  hair::stripLegacyHair(scene::MeshData&, LegacyMode)
Vulkan:            src/render/vk/VkHair.{hpp,cpp}  namespace ou::render::vkhair { class HairRenderer; }
                   member VkRenderer::hair_ ; GPU marks kHairMarks = 4 (sim, shadow, draw, resolve)
                   RT ray mask kOuMaskHair = 16u (sun.glsl)
Shaders:           src/render/vk/shaders/hair_{common.glsl,skin.comp,sim.comp,follow.comp,strands.vert,strands.frag,
                   shadow.frag,resolve.frag}; CMake list OU_VK_HAIR_SPV (own foreach block)
Library / tests:   ou_hair (src/hair/*.cpp), ou_hair_tests (tests/test_hair.cpp, suites Hair*)
ou-game flags:     --self-test-hair REPORT.json   --benchmark-hair REPORT.json   --hair-groom FILE.json (dev)
Environment:       OU_VK_NO_HAIR=1 (simulate unsupported)   OU_HAIR_DEBUG=guides|roots|colliders|lod
ctest:             ou_hair_tests (gtest)   game_hair_selftest (label hair)   game_hair_benchmark (label perf)
Self-test probes:  engine.hair_requested  engine.hair_active  engine.hair_reason  engine.hair_strands
Launcher / menu:   Graphics page row "Hair quality" (+ advanced rows); in-game AUDIO/VISUAL > GRAPHICS "HAIR QUALITY"
Docs:              docs/RENDERING.md section "Strand hair"; docs/hair/*.md
```

---

## 4. Shared registration points (conflict list for parallel implementers)

Give each of these one owner per wave; everything else above is new files.

1. `CMakeLists.txt` — `ou_hair` library, `VkHair.cpp` into `ou_render_vk` (`:285`), the `OU_VK_HAIR_SPV` shader block
   (`:111-190` area), `ou_hair_tests`, `game_hair_selftest` / benchmark, `ou-game` sources + link line (`:565-566`).
2. `src/render/Renderer.hpp` — `FrameOptions::hair`, `Renderer::hairStatus` / `hairReadback`. Also edited on
   `int/editor` (`DebugView`): merge by hand.
3. `src/render/vk/VkRenderer.cpp` — the call sites of §2.5 (`:947`, `:1034`, `:1348`, `:1533`, `:1548`, `:2632`, `:4650`,
   `:2555-2593`, `:6216`, `:7221`), device-feature probe (`:3886-3905`), `shutdown` / `destroySceneResources`.
4. `src/render/sun.glsl` — `kOuMaskHair`, hair transmittance in shadow rays (Phase D).
5. `src/config/Config.hpp` / `Config.cpp` — fields (GraphicsSettings END), `resolve`, JSON load/save, flags; plus
   `tests/` that brace-initialise `GraphicsSettings`.
6. `src/app/game/Graphics.hpp`, `src/ui/Ui.hpp` / `Ui.cpp`, `src/launcher/main.cpp` — menu + launcher rows.
7. `src/app/game/main.cpp` — `Options` + parse (`:70-311`), `applyGraphicsSettings` (`:3777`), `StreamedScene::build`
   (`:1225-1231`), rebuild condition (`:4390-4394`), `LaraMeshes::pose` / `lara.pose` (`:394`, `:4450`), self-test /
   benchmark entry, `selftest::Engine` fill.
8. `src/app/game/Cinematic.cpp` — Lara actor `hair::Instance` (`:815-876`).
9. `src/app/game/SelfTest.hpp` / `.cpp`, `docs/SELFTEST.md` — `engine.hair_*` probes.
10. `docs/RENDERING.md`, `docs/ROADMAP.md`, `docs/LIMITATIONS.md`, `CHANGELOG.md`.

Not touched by design: `src/game/*` (World, saves, HairSim), `src/cine/ChainCloth.cpp`, `src/render/gl/*`.

## 5. Open items

- [U] Exact legacy-hair submesh rule and per-outfit bone/pivot table (owner: `LARA_GROOM.md`).
- Settled: blended hair runs on the 4× MSAA target: core and fringe at the scene's samples, the composite averages a
  pixel's samples (`OIT.md` §4).
- Settled: the hair is its own TLAS mask 16, seen by local-light shadow rays and reflection rays, and left out of
  sun rays and RT AO / GI (`RAY_TRACING.md`).
- [I] Gravity: `laraHair` uses 12 m/s² (×316.056 u/m), the game's `Tuning::gravity` is 5.72443 × 900 = 5 152 u/s² (`src/game/Game.hpp:278`); pick by look.
