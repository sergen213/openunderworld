# TressFX 5.0 feature parity matrix

Date: 2026-12-12 (Phase A; "Ours" = planned, nothing built yet). Tags: **[O]** observed, **[I]** inferred, **[U]** unknown.

Sources: 4.1 = MIT repo `GPUOpen-Effects/TressFX@ba0bdacd` (file:line). 5.0/4.27 = 5.0 Developer Guide (G, physical PDF
page) + GDC22 slides (S). 5.0/5.4 = GPUOpen UE5 article (A5, 2025-08-04); features not listed there are assumed carried
over from 4.27 [I]. "Ours" column: **R** = reuse 4.1 MIT code (class 1/2), **N** = new code written by us from public
docs/papers (5.0-class, independent), **E** = existing OpenUnderworld system, **—** = not planned.

## Simulation

| Feature | 4.1 standalone | 5.0 UE 4.27 | 5.0 UE 5.4 | Ours (planned) |
|---|---|---|---|---|
| GPU strand simulation (compute) | Yes [O: `TressFXSimulation.cpp:86-105`] | Yes [O: G p.7] | Yes [I] | **R** 4.1 kernels |
| Guide + follow strands | Yes, follow generated at load [O: `TressFXAsset.h` `GenerateFollowHairs`] | Yes, unchanged since 2.0 [O: G p.9] | Yes [I] | **R** |
| Global shape constraint (stiffness + effective range) | Yes [O: `IntegrationAndGlobalShapeConstraints`] | Yes, exposed [O: G p.17] | Yes [I] | **R** |
| Local shape constraint | Yes, "simplified" in 4.1 [O: README] | Yes [O: G p.17] | Yes [I] | **R** |
| "Improved" shape constraints vs 4.1 | — | Not claimed [O: absent in G/S] | Not claimed [O: absent in A5] | **N** only if Lara tests need it (tuning, iteration counts) |
| Length constraints (iterations) | Yes [O: `LengthConstriantsWindAndCollision`] | Yes, exposed [O: G p.17] | Yes [I] | **R** |
| Wind | Yes, 4-cone [O: `TressFXSimulation.hlsl:51-54`] | Yes, direction + magnitude [O: G p.17] | Yes [I] | **R**, driven by our weather/level wind **E** |
| Velocity Shock Propagation | Yes, 1 threshold → coeff = 1 [O: `:708-716`] | Yes, coefficient + Min/Max accel thresholds [O: G p.17] | Yes [I] | **R** kernel + **N** two-threshold ramp |
| Fast-motion stability | VSP + `g_ClampPositionDelta` [O: `TressFXSimulation.hlsl:63`] | VSP [O: G p.9] | [I] same | **R** + fixed-tick substeps if needed **N** |
| Skeleton sync (no 1-frame lag) | Lags in UE 4.22 integration [O: S p.4] | Fixed [O: G p.4; S p.13] | Fixed [I] | **N**: dispatch after final pose of the same tick |
| SDF collision | Yes [O: `TressFXSDFCollision.hlsl`] | Yes, "improved" [O: G p.4] | Yes [I] | **R** kernels |
| SDF bounding box on GPU | No, CPU from one bone [O: `TressFXSDFCollision.cpp:103-106`, `TressFXBoneSkinning.cpp:439-452`] | Yes, from deformed collision mesh [O: G p.11] | Yes [I] | **N** GPU min/max reduction |
| SDF tuning params (cells, grid offset, margin) | Cell size/grid in code [O] | NumSDFCells, NumGridOffset, SDFCollisionMargin [O: G p.18] | [I] same | **R** + exposed in editor **N** |
| Capsule collision | Code present, off [O: `TressFXSimulation.hlsl:46`] | [U] | [U] | **R** optional (cheap body capsules from our Jolt/character data **E**) |
| Configurable sim parameters | Yes, settings struct [O: `TressFXSettings.h`] | Yes, editor panel [O: G p.17] | Yes [I] | **R** + our editor panel **N** |
| Stable across variable frame rates | No: wall-clock dt ≤ 50 ms [O: `TressFXSample.cpp:713`] | [U] | [U] | **N**: fixed 60 Hz tick (FrameClock **E**), render interpolation |

## Character binding

| Feature | 4.1 standalone | 5.0 UE 4.27 | 5.0 UE 5.4 | Ours (planned) |
|---|---|---|---|---|
| Bone influences per strand root | 4 (hard-coded) [O: `TressFXAsset.h:40`; 4.x guide p.30] | 16 [O: G p.4, p.40] | 16 [I] | **N** 16 (widen 4.1 structs) |
| Bone influences per collision-mesh vertex | 4 [O: `TressFXBoneSkinning.cpp:215-234`] | 16 [O: G p.4] | 16 [I] | **N** 16 (Lara collision mesh from game skin data) |
| Bone-based strand skinning | Yes [O] | Yes [O: G p.7] | Yes [I] | **R** |
| Triangle-based attachment (BlendShape support) | Kernel compiled out (`USE_MESH_BASED_HAIR_TRANSFORM 0`) [O: `:39`, `:1043`] | Yes, `TressFXBindingAsset` [O: G p.19, p.57] | Yes [I] | **N** root = triangle + barycentrics on Lara's skinned head mesh |
| Collision mesh skinning | GPU, 4 bones [O: `TressFXBoneSkinning.hlsl`] | GPU, 16 bones, visualiser [O: G p.18; S p.10] | [I] same | **R** + **N** 16 bones |
| Accurate scalp attachment | Bind-pose export rules [O: 4.x guide] | Same + "export in right keyframe" [O: S p.11] | [I] | **N** from game bind pose (per-outfit pivots differ) |
| Multiple skeletons | Bone lookup by name [O: `TressFXAsset.cpp:430`] | Bone name/index remap on import [O: G p.11] | [I] | **N** per-outfit bone map (Lara outfits) |

## Rendering

| Feature | 4.1 standalone | 5.0 UE 4.27 | 5.0 UE 5.4 | Ours (planned) |
|---|---|---|---|---|
| Strand geometry (camera-facing quads, coverage AA) | Yes [O: `TressFXStrands.hlsl`] | Yes, vertex factory [O: G p.12] | Yes [I] | **R** |
| OIT: ShortCut (k=3) | Yes, all 3 layers shaded [O: `TressFXShortCut.hlsl`] | Simplified: shade 1st layer only [O: G p.12; S p.20] | [I] same | **R** + **N** 1st-layer-only option |
| OIT: PPLL (k-buffer 8) | Yes [O: `TressFXPPLL.hlsl:187`] | Used for deep-shadow sampling [O: S p.21] | [I] | **R** (quality mode / shadow sampling) |
| Shading model | Kajiya-Kay + 2 shifted lobes [O: `TressFXLighting.hlsl:135-202`] | Marschner = UE Hair shading model [O: G p.4; S p.19] | [I] same | **N** own Marschner (R, TT, TRT) from papers |
| Strand UV (root UV + along-strand UV) | Yes, albedo only [O: 4.x guide; `TressFXStrands.hlsl:111-119`] | Yes, TexCoord0/1 [O: G p.53] | Yes [I] | **R** |
| Anisotropic highlights | Yes (shifted lobes) [O] | Yes (Marschner) [I] | [I] | **N** (Marschner R/TRT) |
| Transmission (TT) | Approximate (lobe) [O] | Transmittance mask pass [O: G p.12] | [I] | **N** |
| Multiple scattering | No [O] | Via UE hair global scattering, hair count from deep shadow [O: S p.21] | [I] | **N** dual-scattering approximation (Zinke 2008) |
| Sky / environment light | No [O: S p.4 "No support for SkyLight"] | Yes [O: G p.12] | Yes [I] | **N** sample our sky/GI probes **E** |
| TAA / velocity | No [O: S p.4] | Velocity buffer [O: G p.12] | Yes [I] | **N** previous positions → our motion vectors (FSR/TAA **E**) |
| Hair casts shadows | Hair shadow pass [O: `TressFXShadow.hlsl`] | Yes, deep shadow per light [O: G p.12] | Yes [I] | **R** pass + **N** into our shadow maps **E** |
| Hair receives scene shadows | Shadow map lookup [O: `TressFXLighting.hlsl:76`] | Yes [O: G p.4] | Yes [I] | **N** sample our shadow maps **E** |
| Self-shadow (deep shadow) | Fibre-count approximation [O: `:189-202`] | DeepShadowMap + DeepOpacityMap, 20-layer PPLL sampling [O: G p.12; S p.21] | "Deep shadow approximation" [O: A5] | **N** deep opacity maps (Yuksel 2008) + 4.1 fibre-count fallback **R** |
| Lights | 10-light array [O: `TressFXLighting.hlsl:32`] | Point/spot/directional/sky, ≤32, movable [O: G p.21] | [I] | **N** our light list **E** |
| Stable transparency | ShortCut/PPLL [O] | ShortCut + TAA [O] | [I] | **R** + **N** TAA |
| Pigmentation (melanin) | Colour params [O] | UE hair material [I] | [I] | **N** melanin/pheomelanin → absorption (d'Eon 2011) |

## Performance

| Feature | 4.1 standalone | 5.0 UE 4.27 | 5.0 UE 5.4 | Ours (planned) |
|---|---|---|---|---|
| LOD | Continuous by distance: strand fraction + width [O: `TressFXHairObject.cpp:461-479`] | Discrete: StrandsDecimation per ScreenSize [O: G p.16] | Continuous LOD [O: A5] | **R** 4.1 distance LOD + **N** screen-size metric |
| Separate shadow LOD | Yes [O: `:467-479`] | [U] | [U] | **R** |
| GPU-driven / indirect draw | No, CPU counts [O: `TressFXHairObject.cpp:248-282`] | [U] | IndirectDraw for texture clear [O: A5] | **N** GPU-written indirect args |
| Indirect texture clear | No (full-screen clears) [O: `TressFXShortCut.cpp`] | [U] | Yes [O: A5] | **N** clear/resolve only hair-covered tiles |
| Resource management | Per object [O] | Rest/Deformed/Strands split [O: S p.18] | [I] same | **N** same split in our resource manager |
| Dispatch organisation | 6 kernels, per object [O: `TressFXSimulation.cpp`] | SDFGen → GuideSim → StrandsInterp [O: S p.23] | [I] | **R** + batch objects per dispatch **N** |
| Multi-instance | Multiple hair objects [O: `DispatchComputeShader` loops objects] | Group instances via manager [O: G p.11] | [I] | **R** (Lara only in phase 1) |

## Ray tracing

| Feature | 4.1 standalone | 5.0 UE 4.27 | 5.0 UE 5.4 | Ours (planned) |
|---|---|---|---|---|
| Hardware RT compatibility | No | No [I] | Lumen HW RT [O: A5] | **N** `VK_KHR_ray_query` (our RT **E**) |
| Software/raster fallback | Raster only | Raster | Lumen SW RT [O: A5] | **N** density volume / deep opacity map |
| Hair shadow transmittance in RT | No | No [I] | [U] | **N** density-volume lookup along shadow rays |
| Hair visible in RT reflections | No | No [I] | [U] (Lumen) | **N** low-LOD guide ribbons in BLAS |
| Indirect lighting / GI on hair | No | SkyLight only [O: G p.12] | Lumen GI [I] | **N** sample our GI **E** |

## Tools / editor

| Feature | 4.1 standalone | 5.0 UE 4.27 | 5.0 UE 5.4 | Ours (planned) |
|---|---|---|---|---|
| Asset editor / sim panel | ImGui sliders in sample [O: `TressFXSample.cpp`] | Asset, Mesh, Blueprint editors [O: G pp.15-20] | [I] | **N** panel in our editor **E** |
| Visualisers (tangents, collision mesh, AABB, SDF) | SDF marching cubes [O: `TressFXMarchingCubes.hlsl`] | Yes, SDF via per-voxel linked list [O: G p.18; S p.14] | [I] | **R** marching cubes + **N** others |
| DCC exporter | Maya 4.1, 4 bones [O: `tool/Maya/TressFX_Exporter.py`] | Maya 2018, 16 bones (gated) [O: G p.6] | Maya 2018 asset [O: A5] | **—** (groom built from game data) |

## Honest labelling

When complete, ours is: "TressFX 4.1 (MIT) simulation and OIT core, plus OpenUnderworld implementations of the
TressFX 5.0 feature set described in AMD's public 5.0 documents". It is not the AMD TressFX 5.0 SDK and contains no
5.0 or Unreal Engine code.
