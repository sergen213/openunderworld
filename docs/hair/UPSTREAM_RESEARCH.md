# TressFX upstream research (Phase A)

Date: 2026-12-12. Tags: **[O]** observed (we read or ran it), **[I]** inferred, **[U]** unknown.
PDF page numbers below are physical pages of the PDF file (the printed footers in the 5.0 guide are inconsistent).
Scratch copies live in `/mnt/1st4TB/Projects/openunderworld-work/hair-research/` (not in this repo).

## 1. Short answer

- The newest **official** TressFX is **5.0 for Unreal Engine 5.4.4** (announced 2025-08-04), shipped only as a UE engine
  patch (`UE544_TressFX_Engine_Patch.patch`) plus `Engine/Plugins/AMD/TressFX`, in the Epic-gated fork
  `GPUOpenSoftware/UnrealEngine`, branch `TressFX5-5.4.4` [O: https://gpuopen.com/learn/tressfx-5-0-unreal-engine-5-update/].
  The article promises UE 5.5+ "in the next update"; no such update was found on GPUOpen, GitHub or the web as of today
  [O: web searches 2026-12-12].
- The newest **public source** is **TressFX 4.1** (standalone, Radeon Cauldron sample, DirectX 12 + Vulkan), MIT licence
  [O: https://github.com/GPUOpen-Effects/TressFX, commit `ba0bdacdfb964e38522fda812bf23169bc5fa603`, 2020-01-24].
  GPUOpen's own TressFX page still says "Download the latest version - v4.1" [O: https://gpuopen.com/tressfx/].
- There is **no standalone TressFX 5.0 SDK**. Every 5.0 feature lives inside Unreal Engine code we cannot see.
- The UE patches are **not publicly reachable**: anonymous HTTP to the fork, both TressFX5 branches and the GitHub API
  returns 404 [O: curl 2026-12-12, see §6]. We did not try to get around this.
- Plan consequence: use the MIT 4.1 code as the base (much of it verbatim), and implement the 5.0 additions ourselves from
  AMD's public documents (5.0 Developer Guide, GDC22 slides, two GPUOpen articles) and published research.

## 2. What we downloaded

| Item | Where (scratch) | Identity |
|---|---|---|
| TressFX standalone repo | `hair-research/TressFX/` | `master` = tag `v4.1.0` = `ba0bdacd…a603` (2020-01-24). Tag `v4.1.0a` = `09ecc780…` (2023-01-26) only edits `.gitmodules` [O: `git show --stat v4.1.0a`]. Branches `3.1.1`, `4.0`, `4.1`. |
| Cauldron (submodule pin) | `hair-research/cauldron/` | `5acc12602c55e469cc1f9181967dbcb122f8e6c7` (2019-12-17), MIT [O]. |
| TressFX 5.0 Developer Guide (UE 4.27) | `hair-research/TressFX5.0_DeveloperGuide.pdf` | https://gpuopen.com/download/TressFX5.0_DeveloperGuide.pdf, sha256 `d1b59b58…a869f`, created 2022-05-10, 59 pp. Text: `tfx5_guide.txt`. |
| GDC22 slides "UE4 TressFX 5.0" (Lisen Wang) | `hair-research/UE4_TressFX_5_0_slides.pdf` | https://gpuopen.com/download/UE4_TressFX_5_0.pdf, sha256 `66fe14e4…7947`, 41 pp. Text: `ue4_slides.txt`. |
| TressFX 4.x Developer Guide | in clone: `doc/TressFX4xDeveloperGuide.pdf` | Text: `hair-research/tfx4_guide.txt`. |
| DXC 1.10.2611 (Linux release) | `hair-research/dxc/` | Only used to test-compile shaders (§5). Not for shipping. |

Not obtainable: the UE 5.4 Developer Guide (`Doc/UE5.4 TressFX Developer Guide.pdf`) and the UE 4.27 guide copy are inside
the gated fork [O: gpuopen.com/tressfx links → github 404].

## 3. Version history (what changed when)

| Version | Date | Form | Key changes |
|---|---|---|---|
| 3.1 | 2016-05 | standalone (DX11) | ShortCut OIT added [O: gpuopen.com/news/tressfx-3-1]. Triangle stream-out skinning. |
| 4.0 | 2017-04 | standalone (DX12/"Sushi") | Bone skinning instead of stream-out, SDF collision, VSP fast-motion handling, engine interface [O: README.md "New in TressFX 4.0"]. |
| 4.1 | 2020-01 | standalone Cauldron (DX12 + Vulkan) + UE 4.22 patch | Faster VSP, simplified local shape constraints, dispatch reorganisation, StrandUV, LOD [O: README.md "New in TressFX 4.1"]. |
| 5.0 (UE 4.26/4.27) | 2022-05 | UE patch only | 16 binding bones, GPU SDF AABB, 1-frame animation lag fix, Marschner (UE Hair shading model), TAA, SkyLight, cast/receive shadows, deep shadow, triangle (BlendShape) skinning, editors [O: 5.0 guide p.4; slides p.24; https://gpuopen.com/learn/tressfx5/]. |
| 5.0 (UE 5.4.4) | 2025-08 | UE patch only | Lumen SW/HW ray tracing, deep shadow approximation, continuous LOD, IndirectDraw optimisation for texture clear [O: UE5 article]. |
| (Unity China HairFX) | — | Unity only | "Based on TressFX" [O: gpuopen.com/news/announcing-unity-china-hairfx]. Not AMD standalone, licence [U]. Not a candidate. |

## 4. TressFX 4.1 standalone: what is actually in it

### 4.1 Layout [O]
- `src/TressFX/` — "platform agnostic" core: asset loader, hair object, simulation/SDF/ShortCut/PPLL drivers. Talks to the
  GPU only through `EI_*` calls declared in `src/EngineInterface.h`.
- `src/Shaders/*.hlsl` — all GPU code (12 files, ~3.9k lines). HLSL with `[[vk::binding(b, set)]]` annotations.
- `src/VK/`, `src/DX12/` — Cauldron implementations of the engine interface. `src/TressFXSample.cpp`, `SceneGLTFImpl.*`,
  `HairStrands.*`, `SDF.*`, `Simulation.*` — sample glue.
- `tool/Maya/TressFX_Exporter.py` — 4.1 Maya exporter (4 bones). `bin/Objects/...` — Ratboy sample assets.

### 4.2 Asset formats (4.1)
- `.tfx` (binary): header `TressFXTFXFileHeader` = `float version; uint numHairStrands; uint numVerticesPerStrand;` then
  byte offsets to positions (float4, `w` = inverse mass), strand UV (float2/strand), per-vertex UV, thickness, colour, plus
  `reserved[32]` [O: `src/TressFX/TressFXFileFormat.h:35-53`]. Sample files carry `version = 4.0` [O: `xxd Ratboy_short.tfx`].
  Loader rejects `version < AMD_TRESSFX_VERSION_MAJOR` [O: `TressFXAsset.cpp:103`].
- Vertices per strand must be a power of two, 4..64, dividing 64 (thread group size); strand count is padded up to a
  multiple of 64 by duplicating the last strand [O: `TressFXAsset.cpp:111-149`].
- All file strands are **guides**. Follow strands are generated at load time (`GenerateFollowHairs`) [O: `TressFXAsset.h`].
- `.tfxbone` (binary, its real layout differs from the unused `TressFXTFXBoneFileHeader` struct): bone count, (index, name
  length, name) list, then per **strand** 4 × (bone index, weight). Skinning is per strand root, max 4 bones
  [O: `TressFXAsset.cpp:401-460`, `TressFXAsset.h:40`; the 4.x guide calls the 4 hard-coded, p.30]. Bone names are
  resolved to engine bone ids by name.
- `.tfxmesh` (text): `numOfBones` + names, `numOfVertices` lines (pos, normal, 4 bone indices, 4 weights),
  `numOfTriangles` [O: `TressFXBoneSkinning.cpp:120-260`, `Ratboy_left_hand.tfxmesh`]. Collision mesh for the SDF.

### 4.3 Simulation (4.1) [O: `TressFXSimulation.cpp:86-105`, `TressFXSimulation.hlsl`]
Per frame, per hair object, in order:
1. `IntegrationAndGlobalShapeConstraints` (vertex level): bone-skin rest pose, Verlet integration, gravity, damping,
   global shape stiffness within an effective range from the root.
2. `CalculateStrandLevelData` (strand level): root rotation/translation for VSP; if pseudo-acceleration exceeds **one**
   threshold, VSP coefficient jumps to 1 [O: `TressFXSimulation.hlsl:708-716`].
3. `VelocityShockPropagation` (vertex level): blends each vertex by root motion × coefficient [O: `:740-771`].
4. `LocalShapeConstraints` (strand level, iterated) [O: `:774`].
5. `LengthConstriantsWindAndCollision` (vertex level): length constraints, 4-cone wind, optional capsules
   (`TRESSFX_COLLISION_CAPSULES 0` by default) [O: `:876`].
6. `UpdateFollowHairVertices` [O: `:979`].
Separately, SDF: `InitializeSignedDistanceField` → `ConstructSignedDistanceField` (per collision triangle, atomic min of a
float-flipped distance) → `FinalizeSignedDistanceField` → `CollideHairVerticesWithSdf_forward`
[O: `TressFXSDFCollision.cpp:95-210`, `TressFXSDFCollision.hlsl:301-717`]. The collision-mesh vertices are skinned on the
GPU by `TressFXBoneSkinning.hlsl:BoneSkinning`.
- **SDF AABB is computed on the CPU**: `GetBoundingBox` transforms the bind-pose box centre by one "follow bone"
  matrix [O: `TressFXSDFCollision.cpp:103-106`, `TressFXBoneSkinning.cpp:439-452`]. 5.0 fixes exactly this.
- Time step: the sample feeds wall-clock `dt` clamped to 0.05 s [O: `TressFXSample.cpp:709-713`]. Not fixed-step.
- Bones: one constant buffer with `AMD_TRESSFX_MAX_NUM_BONES` (512) `row_major float4x4` = 32 KiB
  [O: `TressFXSimulation.hlsl:49-71`, `AMD_TressFX.h:46`]. Dual-quaternion path exists but is "not currently functional"
  [O: `:41-43`].
- A mesh-based (triangle) hair transform kernel `GenerateTransforms` exists but is compiled out
  (`USE_MESH_BASED_HAIR_TRANSFORM 0`) [O: `:39`, `:1043`].

### 4.4 Rendering (4.1)
- Strands are expanded to camera-facing quads in the vertex shader from the simulated position buffer; edge coverage is
  computed analytically for anti-aliasing; strand UV.x is the side of the quad, UV.y the fraction along the strand
  [O: `TressFXStrands.hlsl:100-120`].
- Two OIT paths [O: 4.x guide p.25]:
  - **ShortCut** (k=3): pass 1 writes 3 nearest depths with `InterlockedMin` into an `R32ui` 2D array + accumulates alpha;
    depth resolve; colour pass shades fragments within the 3 nearest; resolve blends [O: `TressFXShortCut.hlsl:99-113`,
    `:216`, `:260`]. The 4.x guide credits the idea to Eidos-Montréal / Hybrid Transparency [O: 4.x guide p.25].
  - **PPLL**: per-pixel linked list (global node pool + atomic counter + `InterlockedExchange` head), resolve keeps the
    nearest `KBUFFER_SIZE` = 8 fragments in a k-buffer and blends the rest [O: `TressFXPPLL.hlsl:116`, `:187-260`, `:392`].
- Shading: Kajiya-Kay diffuse + two shifted specular lobes ("R" and "TRT", Scheuermann style, named after Marschner) — **not
  a physically based Marschner BSDF** [O: `TressFXLighting.hlsl:135-202`, 4.x guide p.15].
- Self shadow: shadow-map depth difference turned into a fibre count, `pow(1-alpha, numFibers)` ("deep approximated
  shadow") [O: `TressFXLighting.hlsl:189-202`]. Hair shadow-map pass `TressFXShadow.hlsl`.
- LOD: distance-based, continuous: fraction of strands drawn + strand width multiplier, separately for shadows
  [O: `TressFXHairObject.cpp:263-265`, `:461-479`].
- No indirect draws; draw counts are set from the CPU [O: `TressFXHairObject.cpp:248-282`].

## 5. TressFX 5.0: what changed (public documents only)

From the 5.0 Developer Guide (UE 4.27) p.4, the GDC22 slides, and the two GPUOpen articles. Code not seen → mostly [I]/[U].

### 5.1 Asset format
- Strand **and** collision-mesh vertices support up to **16** binding bones (was 4) [O: guide p.4, p.40; slides p.24].
- Exact 5.0 `.tfx` / `.tfxbone` / `.tfxmesh` byte layout: **[U]** (the 5.0 exporter lives in the gated branch under
  `Tools/Maya2018`). [I] `.tfxmesh` stays text and `.tfx` keeps the 4.x header (the guide still lists the same three files and
  importer flow); `.tfxbone` must widen its influence records to 16.
- Triangle-based skinning: a separate `TressFXBindingAsset` generated in-editor from the TressFX asset + skeletal mesh, "for
  BlendShape animations support" [O: guide p.19, p.57]. Binding data format [U]. [I] stores, per strand root, a triangle
  id + barycentrics on the render mesh, so roots follow the post-skinned/morphed surface (TressFX 3.x did this via
  stream-out [O: 4.x guide p.8]).
- Export must use the bind pose at the right keyframe, otherwise strands/collision are "skinned twice" [O: slides p.11].

### 5.2 Simulation
- Fixed the one-frame lag between skinned mesh animation and hair simulation [O: guide p.4; slides pp.6,13]. [I] bone
  matrices for hair were taken from the previous frame; fix = simulate after the current pose is final.
- SDF AABB moved to the GPU, computed from the **deformed** collision mesh (`TressFXMeshGroupInstance`) [O: guide p.11].
  [I] a reduction (atomic min/max on float-flipped uints) over skinned collision vertices, written to a buffer the SDF
  kernels read, removing the CPU read-back/approximation.
- "Improved SDF" from developer feedback; SDF visualisation via a per-voxel linked list [O: slides pp.5,14]. New exposed
  params: `NumSDFCells`, `NumGridOffset` (triangle rasterisation margin in cells), `SDFCollisionMargin` [O: guide p.18].
- VSP now has **two** thresholds, `VSPAccelThresholdMin` / `Max`, plus `VSPCoefficient` [O: guide p.17]. [I] the coefficient
  ramps between the thresholds instead of 4.1's hard jump.
- Exposed sim params: Damping, GlobalShapeStiffness, GlobalShapeEffectiveRange, LengthConstraintIterations, Wind
  direction/magnitude, LocalShapeStiffness, EnableSimulation [O: guide p.17]. Same algorithm family as 4.1 [I].
- Guide/follow system unchanged; both get SDF response [O: guide p.9].
- Resource split: GuidesRest (static), GuidesDeformed (simulated), Strands (interpolated + rendered) [O: slides p.18].
  Pipeline: `ProcessSDFGen` → `ProcessGuideSimulation` → `ProcessStrandsInterpolation` [O: slides p.23].
- "Improved local and global shape constraints" and "stable across variable frame rates" are **not** claimed by AMD's 5.0
  documents [O: absence in guide/slides/articles]; they come from the 4.1 notes (local shape simplification) and our own
  requirement.

### 5.3 Rendering (UE 4.27)
- ShortCut **simplified**: K=3 layers, only the 1st layer is shaded [O: guide p.12; slides p.20].
- Writes UE's velocity buffer for **TAA** [O: guide p.12].
- **Marschner** = "Directly use UE4 Hair Shading Model" [O: slides p.19], i.e. Epic's `HairBsdf` in UE shaders (EULA code).
- Deep shadows: per light with `CastDeepShadow`, a DeepShadowMap + DeepOpacityMap in a pre-base pass; "PPLL to randomly
  sample 20 layers to approximate" hair count for UE's hair global scattering [O: guide p.12; slides p.21]. Transmittance
  mask pass; cast + receive shadows on opaque scene [O: guide p.12]. Max 32 lights; shadow lights must be Movable
  [O: guide p.21].
- SkyLight / environment lighting pass; lighting channels [O: guide pp.12,21].
- StrandUV: TexCoord[0] = RootUV, TexCoord[1] = StrandUV in the material [O: guide p.53; slides p.31].
- Discrete LODs: `StrandsDecimation` per `ScreenSize` [O: guide p.16].

### 5.4 UE 5.4 additions [O: UE5 article]
- Lumen software + hardware ray tracing support.
- Deep shadow approximation (a cheaper variant of the 4.27 deep shadow) [I].
- Continuous LOD [I: replaces discrete decimation levels with a continuous strand fraction, close to 4.1's distance LOD].
- "IndirectDraw optimization for texture clear" [I: clears/resolves only hair-covered screen regions using GPU-written
  indirect args instead of full-screen clears of the ShortCut/PPLL targets]. Mechanism [U].
- How hair enters Lumen [U]. Lumen is UE-only, so whatever it is depends on UE scene representations [I].

## 6. Access check for the UE patches (not bypassed)

| URL | HTTP (anonymous, 2026-12-12) |
|---|---|
| https://github.com/GPUOpenSoftware/UnrealEngine/tree/TressFX5-5.4.4 | 404 |
| https://github.com/GPUOpenSoftware/UnrealEngine/tree/TressFX5-4.27 | 404 |
| https://github.com/GPUOpenSoftware/UnrealEngine | 404 |
| https://api.github.com/repos/GPUOpenSoftware/UnrealEngine | 404 |
| https://github.com/EpicGames/UnrealEngine | 404 |
| gpuopen.com/uegithub.php?…/TressFX5.0 DeveloperGuide.pdf | 302 → github (404) |

GPUOpen states: "you must be a registered Unreal Engine developer with access to the Unreal Engine GitHub repository"
[O: https://gpuopen.com/unreal-engine/, https://gpuopen.com/tressfx/]. No public mirror of
`UE544_TressFX_Engine_Patch.patch` or `Engine/Plugins/AMD/TressFX` was found [O: web search]. We stopped there.

## 7. Feasibility findings

- **All 32 shader entry points of 4.1 compile to valid Vulkan 1.1 SPIR-V on Linux**, with both the host `glslc` 2026.4
  (shaderc/glslang HLSL front end, the same compiler Cauldron's Vulkan path used) and DXC 1.10.2611, and pass
  `spirv-val --target-env vulkan1.1` [O: loop in §7.1]. Capabilities used: only `Shader` and `ImageGatherExtended`; one
  `R32ui` storage image (ShortCut depths). No DX12-only feature is needed.
- The core C++ (`src/TressFX`, `src/Math`) has no `windows.h`/D3D includes [O: `git grep`]. Remaining MSVC-isms:
  `#include "Math\\Transform.h"` (backslash), `#pragma warning`, DirectXMath `XMMATRIX` in `TressFXBoneSkinning.cpp:409-452`.
- Details in `LINUX_VULKAN_COMPATIBILITY.md`; reuse plan in `SOURCE_PROVENANCE.md`; licence rules in `LICENSING.md`;
  feature matrix in `TRESSFX_5_FEATURE_PARITY.md`.

### 7.1 Compile check command (reproducible)
```sh
cd hair-research/TressFX/src/Shaders
D="-DAMD_TRESSFX_MAX_NUM_BONES=512 -DAMD_TRESSFX_MAX_HAIR_GROUP_RENDER=16 -DAMD_TRESSFX_VULKAN=1 -DTRESSFX_VULKAN=1"
glslc --target-env=vulkan1.1 -x hlsl -fshader-stage=compute -fentry-point=LocalShapeConstraints TressFXSimulation.hlsl -o x.spv $D
dxc -spirv -fspv-target-env=vulkan1.1 -T cs_6_0 -E LocalShapeConstraints $D TressFXSimulation.hlsl -Fo y.spv
spirv-val --target-env vulkan1.1 x.spv y.spv
```
Entry list = every `CreateComputeShaderPSO`/`CreateGraphicsPSO` call in `src/TressFX/*.cpp` + `TressFXSample.cpp:258`;
outputs in `hair-research/spv/` (62 modules, 0 errors).

## 8. Public research to implement 5.0-class features independently

- Marschner, Jensen, Cammarano, Worley, Hanrahan, "Light Scattering from Human Hair Fibers", SIGGRAPH 2003.
- d'Eon, Francois, Hill, Letteri, Aubry, "An Energy-Conserving Hair Reflectance Model", EGSR 2011.
- Karis, "Physically Based Hair Shading in Unreal", SIGGRAPH 2016 PBR course notes (public paper; implement from the
  equations, never from UE source).
- Zinke, Yuksel, Weber, Keyser, "Dual Scattering Approximation for Fast Multiple Scattering in Hair", SIGGRAPH 2008.
- Yuksel, Keyser, "Deep Opacity Maps", Eurographics 2008; Lokovic, Veach, "Deep Shadow Maps", SIGGRAPH 2000.
- Han, Harada, "Real-time Hair Simulation with Efficient Hair Style Preservation", VRIPHYS 2012 (TressFX sim basis).
- Müller et al., "Position Based Dynamics", 2007; Müller, Kim, Chentanez, "Fast Simulation of Inextensible Hair and Fur"
  (FTL), VRIPHYS 2012.
- Community MIT ports for cross-checking only: Scthe/TressFX-OpenGL `8ccfa0d9`, Scthe/Rust-Vulkan-TressFX `d7eb02c9`,
  CaffeineViking/vkhr `6d26f5b9` (hybrid raster/ray-traced strands, Vulkan) [O: GitHub API licences = MIT].
