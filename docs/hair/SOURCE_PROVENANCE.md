# Hair system source provenance manifest

Date: 2026-12-12 (Phase A plan, §1–§4); "As built" updated 2026-12-13 on `agent/Hair`. Tags: **[O]** observed,
**[I]** inferred, **[U]** unknown. Keep this file current: every hair file that enters the repo gets a row, and its
header must match the row.

## As built (what is in the repository)

The plan in §1 listed more 4.1 code than was needed. Only the simulation, SDF and skinning kernels were ported. All
drawing, shading, shadows, LOD and RT are our own code. [O] = checked against the file headers.

| Repository path | What | Class | Origin |
|---|---|---|---|
| `third_party/tressfx/src/Shaders/TressFXSimulation.hlsl`, `TressFXSDFCollision.hlsl`, `TressFXBoneSkinning.hlsl` | 4.1 HLSL, unmodified, **not compiled**: the reference for the ports below | 1 | Upstream A, MIT (`third_party/tressfx/README.md`, `LICENSE.txt`) [O] |
| `third_party/tressfx/TressFXFileFormat.h` | `.tfx` header struct, unmodified | 1 | Upstream A, MIT [O] |
| `src/render/vk/shaders/hair_common.glsl`, `hair_skin.comp`, `hair_sim.comp`, `hair_follow.comp`, `hair_sdf.comp`; CPU mirror `src/hair/RefSolver.{hpp,cpp}` | hand ports of the 4.1 kernels to GLSL, with our changes. Each shader keeps AMD's MIT header plus a provenance line naming the kernels it ports and listing the changes; `RefSolver` loops the same phases and compiles `hair_common.glsl` (which carries the full notice) as C++. The 5.0-class parts (two-threshold VSP, GPU SDF bounds, 16 influences, water / wetness, substeps, strain limit, SDF sign rule, braid follow offsets) are marked as OpenUnderworld implementations | 2 (modified 4.1) + ours | Upstream A + N [O] (`GPU_SIMULATION.md` §1) |
| `src/hair/Groom.{hpp,cpp}` | groom asset; `.tfx` / `.tfxbone` import and export. The parsing code is ours, the layout follows 4.1 | ours (format compatible) | N [O] |
| `src/hair/Binding.*`, `Controller.*`, `LaraGroom.*`, `LaraBraid.*`, `Legacy.*`, `HairTypes.hpp` | binding, per-frame control, Lara's groom and braid generators, legacy-card handling | ours | N |
| `src/render/vk/VkHair.*`, `VkHairDeep.*`, `VkHairRt.*`; shaders `hair_strands.*`, `hair_prepass.frag`, `hair_shadow.frag`, `hair_motion.frag`, `hair_deep*.frag`, `hair_rt_build.comp`; hair code in `src/render/sun.glsl` | drawing (ribbons, LOD, soft edges), deep opacity shadows (Yuksel & Keyser 2008), hair BLAS | ours ("OpenUnderworld code" in the headers) | N [O] |
| `src/render/vk/shaders/hair_shading.glsl` | Marschner-class fibre BSDF, from papers (`MARSCHNER_SHADING.md`) | ours | N [O] |
| `tools/hair/ou-hair-groom/`, `tools/hair/blender/`, `tools/hair/lara_hair_dump.cpp` | groom CLI, Blender add-on, original-hair dump tool | ours | N |
| `assets/hair/lara_groom.json`, `lara_braid.json` | authored generator parameters, no game data | ours | N |

Not taken: the 4.1 strand rendering (`TressFXStrands.hlsl`), ShortCut and PPLL OIT, `TressFXLighting.hlsl`,
marching cubes, the asset loader, hair object and drivers, the math library, Cauldron, the Maya exporter, and the
Ratboy art (used only as local import-test input, never committed). Nothing from TressFX 5.0 or Unreal Engine (§2).
Open: the TressFX licence is not yet installed with the binaries (`KNOWN_ISSUES.md` T5).

## Phase A plan (2026-12-12)

Classes (from the project spec §6):
1. Directly reusable under a compatible licence (verbatim or with trivial binding edits).
2. Reusable after removing engine-specific dependencies (licence permits).
3. Technical reference only (no code copied).
4. Restricted: independent implementation required, do not read while implementing.

Upstream A = `https://github.com/GPUOpen-Effects/TressFX`, commit `ba0bdacdfb964e38522fda812bf23169bc5fa603`
(tag `v4.1.0`, 2020-01-24), MIT, © 2019/2020 Advanced Micro Devices, Inc. [O: `license.txt`, per-file headers].
Upstream B = `https://github.com/GPUOpenSoftware/UnrealEngine` branches `TressFX5-4.27`, `TressFX5-5.4.4`: Epic-gated, not
seen [O: 404 anonymous, 2026-12-12].

## 1. TressFX 4.1 standalone (Upstream A)

Redistribution for all class-1/2 rows: allowed (MIT: keep notice + licence). UE-derived: no [O: no foreign headers;
`git grep` for Epic/Unreal finds only convention comments, e.g. `TressFXLighting.hlsl:128`].

| Component | Upstream path | Lines | Class | Planned use / required edits |
|---|---|---|---|---|
| Guide simulation kernels | `src/Shaders/TressFXSimulation.hlsl` | 1143 | 1 | Verbatim kernels: `IntegrationAndGlobalShapeConstraints`, `CalculateStrandLevelData`, `VelocityShockPropagation`, `LocalShapeConstraints`, `LengthConstriantsWindAndCollision`, `UpdateFollowHairVertices`, `PrepareFollowHairBeforeTurningIntoGuide`. Edits: descriptor bindings (`[[vk::binding]]`, sets 0-1), bones moved from 32 KiB cbuffer to SSBO, two-threshold VSP ramp (our 5.0-class change, marked). |
| SDF build + collide kernels | `src/Shaders/TressFXSDFCollision.hlsl` | 717 | 1 | Verbatim `Initialize/Construct/FinalizeSignedDistanceField`, `CollideHairVerticesWithSdf(_forward)`. Edit: read grid origin/size from a GPU buffer written by our new AABB kernel instead of the CPU constant. |
| Collision mesh skinning | `src/Shaders/TressFXBoneSkinning.hlsl` | 136 | 1 | `BoneSkinning` kernel; widen to 16 influences (our change). |
| Strand vertex expansion | `src/Shaders/TressFXStrands.hlsl` | 161 | 1 | Quad expansion, coverage AA, strand UV. Edit: bindings, add previous-position output for our motion vectors (TAA). |
| Render parameters/helpers | `src/Shaders/TressFXRendering.hlsl`, `TressFXUtilities.hlsl` | 133+118 | 1 | Include files. |
| ShortCut OIT | `src/Shaders/TressFXShortCut.hlsl` | 280 | 1 | Depth/alpha, depth resolve, colour, resolve passes. Edit: bindings (uses sets 0,2,3,5), shading call swapped for our hair BSDF. Algorithm credited to Eidos-Montréal/Hybrid Transparency [O: 4.x guide p.25]; this code is AMD MIT. |
| PPLL OIT | `src/Shaders/TressFXPPLL.hlsl` | 394 | 1 | Optional high-quality path / deep-shadow layer sampling base. Same edits. |
| Hair shadow-map pass | `src/Shaders/TressFXShadow.hlsl` | 58 | 1 | Depth-only hair into our shadow maps. |
| Hair lighting | `src/Shaders/TressFXLighting.hlsl` | 303 | 2 | Light loop is Cauldron-shaped (10-light array, set 3). Keep `ComputeShadowAttenuation` fibre-count idea; replace Kajiya/Scheuermann lobes with our own Marschner BSDF; feed from our light/shadow system. |
| SDF debug marching cubes | `src/Shaders/TressFXMarchingCubes.hlsl`, `src/MarchingCubesTables.h` | 313+235 | 1 | Editor/debug SDF view only. Tables: Paul Bourke, public domain [O: header lines 3-4]. |
| `.tfx` header | `src/TressFX/TressFXFileFormat.h` | 61 | 1 | Verbatim struct for `.tfx` import/export (tooling + tests). |
| Asset loader / follow-hair generation / tangents / rest lengths / thickness | `src/TressFX/TressFXAsset.cpp/.h` | 480+101 | 2 | Remove `EI_Read/EI_Seek` (use our file API), fix `#include "Math\\Transform.h"`, drop `EI_Scene` bone lookup (we map bones ourselves), widen `TRESSFX_MAX_INFLUENTIAL_BONE_COUNT` 4→16 and add triangle-binding data (our changes). `GenerateFollowHairs`, `ProcessAsset` helpers kept verbatim. |
| Constant-buffer layouts, settings | `src/TressFX/TressFXConstantBuffers.h`, `TressFXSettings.h`, `TressFXCommon.h`, `AMD_Types.h`, `AMD_TressFX.h` | ~900 | 1/2 | Keep layouts that must match the HLSL; strip MSVC `#pragma warning`; add VSP min/max fields. |
| Hair object (buffers, per-frame update, LOD density) | `src/TressFX/TressFXHairObject.cpp/.h` | 602+192 | 2 | Logic reused; all `EI_*` resource calls replaced by our Vulkan resource manager. |
| Dispatch order | `src/TressFX/TressFXSimulation.cpp/.h` | 111+49 | 2 | Same order, our command buffers; driven from the fixed 60 Hz tick. |
| SDF driver | `src/TressFX/TressFXSDFCollision.cpp/.h`, `TressFXSDFInputMeshInterface.h` | ~400 | 2 | Replace CPU `GetBoundingBox` with GPU AABB (our 5.0-class change). |
| Collision mesh skinning driver + `.tfxmesh` text parser | `src/TressFX/TressFXBoneSkinning.cpp/.h` | 520+136 | 2 | DirectXMath `XMMATRIX` (`:409-452`) → our math; parser widened to 16 bones; Lara collision mesh comes from game data, not `.tfxmesh`, so parser is test-only. |
| ShortCut/PPLL drivers, layouts | `src/TressFX/TressFXShortCut.cpp/.h`, `TressFXPPLL.cpp/.h`, `TressFXLayouts.cpp/.h` | ~1500 | 2 | Pass structure and buffer sizes reused; resource creation rewritten for our render graph. |
| Math library | `src/Math/*` | ~1600 | 2 | Prefer our engine math; take only what the loader needs. |
| Engine interface | `src/EngineInterface.h` | 285 | 3 | Design reference for what the core needs from an engine. |
| Cauldron VK/DX12 backends, sample | `src/VK/*`, `src/DX12/*`, `src/TressFXSample.*`, `SceneGLTFImpl.*`, `HairStrands.*`, `SDF.*`, `Simulation.*` | ~6000 | 3 | Not taken. `VKEngineInterfaceImpl.cpp` read for barrier/descriptor ordering only. |
| Maya exporter 4.1 | `tool/Maya/TressFX_Exporter.py` | 2077 | 3 | Not needed (Lara's hair is built from game data). Reference for `.tfx`/`.tfxbone` write order. |
| Ratboy sample art | `bin/Objects/...` | — | 3 | Local test input only; art licence [U]; never committed. |
| Cauldron framework | `GPUOpen-LibrariesAndSDKs/Cauldron` @ `5acc12602c55e469cc1f9181967dbcb122f8e6c7` | — | 3 | Not taken. Shows the VK path compiled HLSL with `glslc --target-env=vulkan1.1` [O: `src/VK/base/ShaderCompilerHelper.cpp:68`]. |

## 2. TressFX 5.0 (Upstream B and public docs)

| Component | Author | Where | Licence | Redistribution | UE-derived? | Class | Our plan |
|---|---|---|---|---|---|---|---|
| `UE544_TressFX_Engine_Patch.patch` (UE 5.4.4) | AMD (on Epic code) | Upstream B, gated | UE EULA [I] | Only under UE EULA; never in our repo | Yes | 4 | Not accessed. |
| `UE4.27.2_TressFX5.0.patch` | AMD (on Epic code) | Upstream B, gated | UE EULA [I] | same | Yes | 4 | Not accessed. |
| `Engine/Plugins/AMD/TressFX` (5.4) / `Plugins/Runtime/TressFX` (4.27) | AMD | Upstream B, gated | [U] (headers unseen) | [U] | Built on UE APIs [O: guide pp.11-12] | 4 | Not accessed. |
| 5.0 Maya exporter (16 bones) | AMD | Upstream B `Tools/Maya2018` [O: guide p.6] | [U] | [U] | No [I] | 4 (until a public copy with licence appears) | Not needed; our own groom builder writes our own format. |
| UE Hair shading model (`HairBsdf`) used by 5.0 Marschner | Epic | UE source | UE EULA | No | Yes | 4 | Own Marschner BSDF from Marschner 2003 / d'Eon 2011 / Karis 2016 notes. |
| Lumen integration (5.4) | AMD + Epic | Upstream B | UE EULA [I] | No | Yes | 4 | Own `VK_KHR_ray_query` hair path. |
| 5.0 Developer Guide (UE 4.27) | AMD | gpuopen.com/download/TressFX5.0_DeveloperGuide.pdf (sha256 `d1b59b58…a869f`) | © AMD, no licence granted [O: p.59] | No (link only) | Describes UE integration | 3 | Feature source. |
| GDC22 slides | AMD | gpuopen.com/download/UE4_TressFX_5_0.pdf (sha256 `66fe14e4…7947`) | © AMD | No | — | 3 | Feature source. |
| UE 5.4 article, UE 4 article, product page | AMD | gpuopen.com/learn/tressfx-5-0-unreal-engine-5-update/, /learn/tressfx5/, /tressfx/ | © AMD | No | — | 3 | Feature source. |
| UE 5.4 Developer Guide | AMD | Upstream B `Doc/UE5.4 TressFX Developer Guide.pdf`, gated | [U] | [U] | — | 4 (unreachable) | Not accessed. |

## 3. Other references

| Source | Licence | Class | Notes |
|---|---|---|---|
| Scthe/TressFX-OpenGL @ `8ccfa0d9bf2f40c8d8f4bd60533bdc921ea29aac` | MIT [O] | 3 | GLSL port of pre-4.1 TressFX; cross-check for our GL fallback. |
| Scthe/Rust-Vulkan-TressFX @ `d7eb02c9d065793569e4ecb7d53040fdb37c7f79` | MIT [O] | 3 | Vulkan/GLSL TressFX; skip its UE4-based colour grading. |
| CaffeineViking/vkhr @ `6d26f5b9633e8d81e9c5440e0a4dd8cdaeff7db9` | MIT [O] | 3 | Hybrid raster/raymarched hair in Vulkan; ponytail asset licence [U]. |
| Papers listed in `UPSTREAM_RESEARCH.md` §8 | publisher © | 3 | Algorithms implemented independently, cited in code comments. |

## 4. How 5.0 features will be labelled in code

Every 5.0-class feature we build is **our implementation**, written from the public description, never "TressFX 5.0 code".
Header line for such files: `// OpenUnderworld implementation of <feature> (described in AMD TressFX 5.0 docs); no AMD/UE 5.0 code.`
Header line for modified 4.1 files: keep AMD's MIT header, then `// Modified for OpenUnderworld: <what>.`
