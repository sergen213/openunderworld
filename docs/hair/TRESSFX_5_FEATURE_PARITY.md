# TressFX 5.0 feature parity matrix

Upstream columns: Phase A research, 2026-12-12. "Ours" column: state of `agent/Hair` on 2026-12-13. Tags in the upstream
columns: **[O]** observed, **[I]** inferred, **[U]** unknown.

Sources: 4.1 = MIT repo `GPUOpen-Effects/TressFX@ba0bdacd` (file:line). 5.0/4.27 = 5.0 Developer Guide (G, physical PDF
page) + GDC22 slides (S). 5.0/5.4 = GPUOpen UE5 article (A5, 2025-08-04); features not listed there are assumed carried
over from 4.27 [I].

How to read the "Ours" column:

- Status, first word:
  - **verified**: built, in the game, and backed by a measurement (a test, a self-test check, a parity run or a capture).
  - **implemented**: built and in the game, with no dedicated measurement of that feature.
  - **partial**: part of the feature is built; the cell says which part is missing.
  - **planned**: not built yet.
  - **—**: not planned; the cell says why.
- Origin, in brackets: **R** = a port of the TressFX 4.1 MIT code; **N** = new code we wrote from public docs and
  papers (5.0-class, independent); **E** = an existing OpenUnderworld system.
- Evidence follows the status: a document, a test or check name, or a commit on `agent/Hair`. "Self-test" means
  `ou-game --self-test-hair` (`TEST_RESULTS.md`). Its 2026-12-13 final run had 30 checks pass and 1 skip (Vulkan
  validation, layer off in that run). "Parity" means `hair_gpu_parity`, the GPU solver against the CPU reference.

## Simulation

| Feature | 4.1 standalone | 5.0 UE 4.27 | 5.0 UE 5.4 | Ours |
|---|---|---|---|---|
| GPU strand simulation (compute) | Yes [O: `TressFXSimulation.cpp:86-105`] | Yes [O: G p.7] | Yes [I] | **verified** (R): GPU = CPU reference within 0.00083 units over 151 substeps (parity, 6231c8a4); self-test `sim.parity` (`GPU_SIMULATION.md`) |
| Guide + follow strands | Yes, follow generated at load [O: `TressFXAsset.h` `GenerateFollowHairs`] | Yes, unchanged since 2.0 [O: G p.9] | Yes [I] | **verified** (R+N): follow strands placed each frame in `hair_follow.comp`, offsets turned by the root frame; up to 31 per guide, 8.4 k–112 k strands (`LARA_GROOM.md` "Strand counts") |
| Global shape constraint (stiffness + effective range) | Yes [O: `IntegrationAndGlobalShapeConstraints`] | Yes, exposed [O: G p.17] | Yes [I] | **verified** (R): per-group stiffness and range in `assets/hair/lara_groom.json`; `HairSolver.*`, parity |
| Local shape constraint | Yes, "simplified" in 4.1 [O: README] | Yes [O: G p.17] | Yes [I] | **verified** (R): iterations per preset or `hair_iterations`; `HairSolver.*`, parity |
| "Improved" shape constraints vs 4.1 | — | Not claimed [O: absent in G/S] | Not claimed [O: absent in A5] | **verified** (N): frame-rate-independent stiffness, local-shape correction clamp, strain limit (`GPU_SIMULATION.md` §1); self-test free stretch ≤ 2.05 % |
| Length constraints (iterations) | Yes [O: `LengthConstriantsWindAndCollision`] | Yes, exposed [O: G p.17] | Yes [I] | **verified** (R+N): inverse-mass distance constraint + strain limit; self-test `sim.length` (free < 3 %) |
| Wind | Yes, 4-cone [O: `TressFXSimulation.hlsl:51-54`] | Yes, direction + magnitude [O: G p.17] | Yes [I] | **verified** (R+N, E): drag toward the medium's velocity, fed by the unit wind (`Bends::wind`); parity with wind 200 units/s (`UNDERWATER_SIMULATION.md`). In-game look not measured |
| Velocity Shock Propagation | Yes, 1 threshold → coeff = 1 [O: `:708-716`] | Yes, coefficient + Min/Max accel thresholds [O: G p.17] | Yes [I] | **verified** (R kernel + N two-threshold ramp): self-test `sim.stability.spin`, `.sprint_stop` |
| Fast-motion stability | VSP + `g_ClampPositionDelta` [O: `TressFXSimulation.hlsl:63`] | VSP [O: G p.9] | [I] same | **verified** (R+N): fixed-rate substeps, per-substep bone interpolation, corrected velocity clamp; self-test spin (4 rev/s), sprint-stop (0 → 8 m/s → stop), teleport |
| Skeleton sync (no 1-frame lag) | Lags in UE 4.22 integration [O: S p.4] | Fixed [O: G p.4; S p.13] | Fixed [I] | **verified** (N): roots skinned with the drawn frame's palette in the same command buffer (`SKELETAL_BINDING.md`); self-test `sim.root_attachment` 0.0001 units |
| SDF collision | Yes [O: `TressFXSDFCollision.hlsl`] | Yes, "improved" [O: G p.4] | Yes [I] | **verified** (R + N fixes): sign by facing, per-strand collide with strain limit (`SDF_COLLISIONS.md` §2, fe5f0370); self-test `sim.collision_sdf` (deepest −0.00003 units); `HairSdf.*` |
| SDF bounding box on GPU | No, CPU from one bone [O: `TressFXSDFCollision.cpp:103-106`, `TressFXBoneSkinning.cpp:439-452`] | Yes, from deformed collision mesh [O: G p.11] | Yes [I] | **verified** (N): atomic min/max in `hair_skin.comp` mode 2; GPU vs CPU SDF max cell difference 0.000055 units (`SDF_COLLISIONS.md` §2) |
| SDF tuning params (cells, grid offset, margin) | Cell size/grid in code [O] | NumSDFCells, NumGridOffset, SDFCollisionMargin [O: G p.18] | [I] same | **partial** (R+N): cells, padding, margin and band are uniforms (32³ in game); not exposed in config or editor |
| Capsule collision | Code present, off [O: `TressFXSimulation.hlsl:46`] | [U] | [U] | **verified** (N): capsules and spheres with margin and friction every substep, all presets; self-test `sim.collision` (deepest −0.00006 units) |
| Configurable sim parameters | Yes, settings struct [O: `TressFXSettings.h`] | Yes, editor panel [O: G p.17] | Yes [I] | **partial** (N, E): sim rate, iterations, collision, wind, wetness in config / CLI / launcher (`TRESSFX_5_INTEGRATION.md`); per-group `SimParams` in the groom JSON; editor panel planned (`KNOWN_ISSUES.md` T3) |
| Stable across variable frame rates | No: wall-clock dt ≤ 50 ms [O: `TressFXSample.cpp:713`] | [U] | [U] | **verified** (N): fixed 60/120/240 Hz substeps on the game clock; self-test `sim.frame_rate_independence` 240/144/60/30 fps, centroid shift GPU 0.022 vs CPU 0.024 |

## Character binding

| Feature | 4.1 standalone | 5.0 UE 4.27 | 5.0 UE 5.4 | Ours |
|---|---|---|---|---|
| Bone influences per strand root | 4 (hard-coded) [O: `TressFXAsset.h:40`; 4.x guide p.30] | 16 [O: G p.4, p.40] | 16 [I] | **implemented** (N): 16 slots, blended into one rigid root frame (`hair_skin.comp`); `HairGroom.SkinningAndRebinding` tests 1 and 2 influences. Lara needs 1 (every root rigid on the head bone) |
| Bone influences per collision-mesh vertex | 4 [O: `TressFXBoneSkinning.cpp:215-234`] | 16 [O: G p.4] | 16 [I] | **partial** (R): 4 influences (`hair_skin.comp` mode 2); Lara's proxy is rigid per capsule half (`SDF_COLLISIONS.md` §3) |
| Bone-based strand skinning | Yes [O] | Yes [O: G p.7] | Yes [I] | **verified** (R): self-test `sim.root_attachment` |
| Triangle-based attachment (BlendShape support) | Kernel compiled out (`USE_MESH_BASED_HAIR_TRANSFORM 0`) [O: `:39`, `:1043`] | Yes, `TressFXBindingAsset` [O: G p.19, p.57] | Yes [I] | **partial** (N): triangle + barycentrics stored in the groom (`bindRootsToTriangles`, Blender `--scalp`; `HairGroom.NearestBoneAndTriangleBinding`); the GPU skin pass does not use them yet. Not needed for Lara (`SKELETAL_BINDING.md`) |
| Collision mesh skinning | GPU, 4 bones [O: `TressFXBoneSkinning.hlsl`] | GPU, 16 bones, visualiser [O: G p.18; S p.10] | [I] same | **partial** (R): GPU, 4 bones; no visualiser (`KNOWN_ISSUES.md` T4) |
| Accurate scalp attachment | Bind-pose export rules [O: 4.x guide] | Same + "export in right keyframe" [O: S p.11] | [I] | **verified** (N): groom built on each outfit's own bind pose; `HairGroomLara.*` (every root pinned and bound to bone 17); self-test roots ≤ 0.007 units |
| Multiple skeletons | Bone lookup by name [O: `TressFXAsset.cpp:430`] | Bone name/index remap on import [O: G p.11] | [I] | **verified** (N): per-outfit binding and `rebind` between skeletons; all 10 outfits generate valid, deterministic grooms (65406e8e); braid on 3 outfits (`test_hair_braid.cpp`) |

## Rendering

| Feature | 4.1 standalone | 5.0 UE 4.27 | 5.0 UE 5.4 | Ours |
|---|---|---|---|---|
| Strand geometry (camera-facing quads, coverage AA) | Yes [O: `TressFXStrands.hlsl`] | Yes, vertex factory [O: G p.12] | Yes [I] | **verified** (N, not the 4.1 code): one triangle strip per strand by vertex pulling, at least 1 px wide with per-strand dithered coverage, soft blended edges and tips (`MARSCHNER_SHADING.md` §5, e28d8cbf); flicker 3.6 % → FSR 1.7 % frame to frame |
| OIT: ShortCut (k=3) | Yes, all 3 layers shaded [O: `TressFXShortCut.hlsl`] | Simplified: shade 1st layer only [O: G p.12; S p.20] | [I] same | **implemented** (variant): opaque core + nearest pass + weighted blended fringe + composite, the ShortCut pass structure with K = 1 and a depth weight (`OIT.md`); `hair_transparency blended`, auto on ultra / cinematic |
| OIT: PPLL (k-buffer 8) | Yes [O: `TressFXPPLL.hlsl:187`] | Used for deep-shadow sampling [O: S p.21] | [I] | **—** for shadows: deep opacity maps replace PPLL sampling (`DEEP_SHADOWS.md`). As an OIT quality mode: covered by the ShortCut row |
| Shading model | Kajiya-Kay + 2 shifted lobes [O: `TressFXLighting.hlsl:135-202`] | Marschner = UE Hair shading model [O: G p.4; S p.19] | [I] same | **verified** (N): own Marschner R / TT / TRT (`hair_shading.glsl`); `HairShading.*` (furnace max 0.9995, reciprocity 1e-4); in-game calibration (`MARSCHNER_SHADING.md`) |
| Strand UV (root UV + along-strand UV) | Yes, albedo only [O: 4.x guide; `TressFXStrands.hlsl:111-119`] | Yes, TexCoord0/1 [O: G p.53] | Yes [I] | **partial** (N): along-strand position drives root darkening and tip lightening; root UVs are stored and `.tfx` round-trips them (`Groom::strandUV`), but no shader samples an albedo texture |
| Anisotropic highlights | Yes (shifted lobes) [O] | Yes (Marschner) [I] | [I] | **verified** (N): Marschner R / TRT; `HairShading.*`; preview and captures (`MARSCHNER_SHADING.md` §6) |
| Transmission (TT) | Approximate (lobe) [O] | Transmittance mask pass [O: G p.12] | [I] | **verified** (N): TT lobe; backlight test TT > 3× side light (`MARSCHNER_SHADING.md` §6) |
| Multiple scattering | No [O] | Via UE hair global scattering, hair count from deep shadow [O: S p.21] | [I] | **verified** (N): dual-scattering-inspired term fed by the deep map's transmittance; furnace test (`MARSCHNER_SHADING.md` §3, §6) |
| Sky / environment light | No [O: S p.4 "No support for SkyLight"] | Yes [O: G p.12] | Yes [I] | **verified** (N, E): the game's irradiance probes as SH (`ouHairIrradianceSH` = tru.exe's formula, tested); yacht deck colour measured (`MARSCHNER_SHADING.md` §5) |
| TAA / velocity | No [O: S p.4] | Velocity buffer [O: G p.12] | Yes [I] | **verified** (N, E): previous render positions → FSR motion vectors (`hair_motion.frag`); flicker measured with FSR balanced (`MARSCHNER_SHADING.md` §5) |
| Hair casts shadows | Hair shadow pass [O: `TressFXShadow.hlsl`] | Yes, deep shadow per light [O: G p.12] | Yes [I] | **verified** (N, E): sun via the deep opacity map (soft, semi-transparent) or the cascades (`map`); PSSM spot tiles; captures `f_face_compare.png` (`DEEP_SHADOWS.md`) |
| Hair receives scene shadows | Shadow map lookup [O: `TressFXLighting.hlsl:76`] | Yes [O: G p.4] | Yes [I] | **implemented** (E): sun cascades sampled in `hair_strands.frag`; local lights: no per-light shadow on the hair (`MARSCHNER_SHADING.md` §7) |
| Self-shadow (deep shadow) | Fibre-count approximation [O: `:189-202`] | DeepShadowMap + DeepOpacityMap, 20-layer PPLL sampling [O: G p.12; S p.21] | "Deep shadow approximation" [O: A5] | **verified** (N): deep opacity maps (Yuksel & Keyser 2008), 4 slabs; transmittance debug views `t7` / `t8` (`DEEP_SHADOWS.md`, 8e6a90ed) |
| Lights | 10-light array [O: `TressFXLighting.hlsl:32`] | Point/spot/directional/sky, ≤32, movable [O: G p.21] | [I] | **partial** (N, E): sun with full Marschner; the game's slot lights as SH plus one key highlight (`MARSCHNER_SHADING.md` §7) |
| Stable transparency | ShortCut/PPLL [O] | ShortCut + TAA [O] | [I] | **verified** (N): per-strand dither (no per-pixel or per-frame noise), soft edge pass; frame-to-frame change 3.6 % (no upscaler), 1.7 % (FSR) (`MARSCHNER_SHADING.md` §5) |
| Pigmentation (melanin) | Colour params [O] | UE hair material [I] | [I] | **verified** (N): melanin / pheomelanin absorption (d'Eon 2011) and a colour mode; `HairShading.*` (monotonic, colour round trip ΔE ≤ 1). Lara uses the colour mode (`MARSCHNER_SHADING.md` §5) |

## Performance

| Feature | 4.1 standalone | 5.0 UE 4.27 | 5.0 UE 5.4 | Ours |
|---|---|---|---|---|
| LOD | Continuous by distance: strand fraction + width [O: `TressFXHairObject.cpp:461-479`] | Discrete: StrandsDecimation per ScreenSize [O: G p.16] | Continuous LOD [O: A5] | **verified** (N): continuous screen-coverage prefix with width compensation and fade; dolly 1 → 15.6× keeps hair brightness within 1 %, no step (`CONTINUOUS_LOD.md`, `PERFORMANCE.md` "LOD transition"); self-test `lod.continuous` |
| Separate shadow LOD | Yes [O: `:467-479`] | [U] | [U] | **verified** (N): same rule in shadow texels; 4–6 k strands over all shadow tiles (`CONTINUOUS_LOD.md` §3) |
| GPU-driven / indirect draw | No, CPU counts [O: `TressFXHairObject.cpp:248-282`] | [U] | IndirectDraw for texture clear [O: A5] | **—**: one character with a CPU-known bound; per-strand compaction would break the LOD prefix (`CONTINUOUS_LOD.md` §7) |
| Indirect texture clear | No (full-screen clears) [O: `TressFXShortCut.cpp`] | [U] | Yes [O: A5] | **implemented** (variant): the blended targets are cleared and resolved only over the hair's screen rectangle (`OIT.md` §2) |
| Resource management | Per object [O] | Rest/Deformed/Strands split [O: S p.18] | [I] same | **verified** (N): per instance and group; self-test `quality.switch_memory` (equal per quality over two cycles), `resources.cleanup` (0 bytes at original), `memory.vram` |
| Dispatch organisation | 6 kernels, per object [O: `TressFXSimulation.cpp`] | SDFGen → GuideSim → StrandsInterp [O: S p.23] | [I] | **verified** (R+N): skin → sim per substep (phases fused) → SDF build + collide → render frames → follow (`GPU_SIMULATION.md` §3); parity |
| Multi-instance | Multiple hair objects [O: `DispatchComputeShader` loops objects] | Group instances via manager [O: G p.11] | [I] | **partial** (N): `VkHair` simulates and draws every `hair::Instance`; the controller, deep map and hair BLAS handle one (`MULTI_CHARACTER_ROADMAP.md`) |

## Ray tracing

| Feature | 4.1 standalone | 5.0 UE 4.27 | 5.0 UE 5.4 | Ours |
|---|---|---|---|---|
| Hardware RT compatibility | No | No [I] | Lumen HW RT [O: A5] | **verified** (N, E): procedural tube BLAS over a strand subset, `VK_KHR_ray_query`; Khronos validation 0 errors (`RAY_TRACING.md`, 8e6a90ed) |
| Software/raster fallback | Raster only | Raster | Lumen SW RT [O: A5] | **verified** (N): the deep opacity map shadows the sun on both the raster and the RT paths (`DEEP_SHADOWS.md`) |
| Hair shadow transmittance in RT | No | No [I] | [U] | **verified** (N): local-light rays take 0.128 per tube crossed, matching the deep map's per-layer opacity; the sun uses the deep map, not rays (`RAY_TRACING.md` "Rays") |
| Hair visible in RT reflections | No | No [I] | [U] (Lumen) | **partial** (N): tubes in `ouRtHit` for water / mirror / glossy surfaces; not yet shown on screen (`KNOWN_ISSUES.md` R2) |
| Indirect lighting / GI on hair | No | SkyLight only [O: G p.12] | Lumen GI [I] | **partial** (E): irradiance-probe SH on the hair; RT AO / GI leave the hair out (`RAY_TRACING.md`) |

## Tools / editor

| Feature | 4.1 standalone | 5.0 UE 4.27 | 5.0 UE 5.4 | Ours |
|---|---|---|---|---|
| Asset editor / sim panel | ImGui sliders in sample [O: `TressFXSample.cpp`] | Asset, Mesh, Blueprint editors [O: G pp.15-20] | [I] | **planned**: Hair & Groom panel in the editor repository (`KNOWN_ISSUES.md` T3) |
| Visualisers (tangents, collision mesh, AABB, SDF) | SDF marching cubes [O: `TressFXMarchingCubes.hlsl`] | Yes, SDF via per-voxel linked list [O: G p.18; S p.14] | [I] | **implemented**: `OU_HAIR_DEBUG=guides|roots|colliders|lod|tangents|sdf` (`hair::Frame::debug`) draws guides, roots, skinned capsules + SDF proxy mesh, LOD, tangents and an SDF slice over the main view (`OIT.md` §7). No AABB view. Offline: `ou-hair-groom preview` (original vs groom images) |
| DCC exporter | Maya 4.1, 4 bones [O: `tool/Maya/TressFX_Exporter.py`] | Maya 2018, 16 bones (gated) [O: G p.6] | Maya 2018 asset [O: A5] | **verified** (N): Blender add-on (import / export, nearest-bone and triangle binding); headless round trip on Blender 5.3.1 (002fba3c, `ASSET_PIPELINE.md`). Lara's groom itself is generated from game data |

## Beyond TressFX (ours only)

| Feature | Ours |
|---|---|
| Groom generated from the game's own hair mesh, per outfit | **verified** (N): `LARA_GROOM.md` "Generated groom"; silhouette within ~3 % (dome) / ~6 % (sides) of the original |
| Braid hairstyle (strands, and the Doppelgänger mesh for original hair) | **verified** (N): `BRAID.md`; `test_hair_braid.cpp`; captures (91a7fd7a) |
| Wet hair and hair under water (buoyancy, drag, clumping) | **verified** (N): `UNDERWATER_SIMULATION.md`; self-test `env.wetness`, `env.underwater` |
| Live switching of outfit, hairstyle and quality (APPEARANCE menu) | **verified** (N): `BRAID.md` §5, §7; self-test `quality.switch` |
| Fallback to the original hair (OpenGL, unsupported device, runtime failure) | **verified** (N): self-test `fallback.original`; `--hair original` byte-identical (`TRESSFX_5_INTEGRATION.md`) |
| Adaptive GPU-time budget | **implemented** (N): `CONTINUOUS_LOD.md` §6; self-test `lod.continuous` checks that it only thins |

## Honest labelling

What it is: "TressFX 4.1 (MIT) simulation and SDF core, plus OpenUnderworld implementations of the TressFX 5.0 feature
set described in AMD's public 5.0 documents". The 4.1 OIT passes (ShortCut, PPLL) are not used. It is not the AMD
TressFX 5.0 SDK and contains no 5.0 or Unreal Engine code.
