# TressFX on Linux / Vulkan: compatibility findings

Date: 2026-12-12. Tags: **[O]** observed (we ran/read it), **[I]** inferred, **[U]** unknown.
Host: CachyOS, kernel 7.3.8, shaderc `glslc` 2026.4, DXC 1.10.2611 (scratch download), `spirv-val` (SPIRV-Tools).

## 1. Answers to the spec §5 questions

| Question | Answer |
|---|---|
| Can the UE 5.4 TressFX plugin compile under Linux? | **[U]** — source is Epic-gated (404). AMD documents only Windows steps (`GenerateProjectFiles.bat`, `UE5.sln`) [O: UE5 article "Integration"; 5.0 guide p.6]. Requirements list "Windows 10 required for DirectX 12" [O: gpuopen.com/tressfx "Requirements"]; the 4.22 patch was stated to "compile and run under DirectX 11 and DirectX 12" [O: 4.1 README]. Linux was never claimed. We did not build UE (not required by the spec, and access is gated). |
| Do its shaders support Vulkan/SPIR-V? | 5.0 UE shaders: **[U]** (unseen; UE's own cross-compiler would apply). 4.1 standalone shaders: **yes** — all 32 entry points compile to valid Vulkan SPIR-V [O: §2]. |
| Anything exclusively DirectX 12? | In 4.1: **no**. The Vulkan sample shares every shader with DX12 [O: README; `src/VK/VKEngineInterfaceImpl.cpp`]. SPIR-V uses only `Shader` + `ImageGatherExtended` capabilities [O: `spirv-dis`]. |
| Windows-only APIs? | Core (`src/TressFX`, `src/Math`, shaders): none [O: `git grep windows.h|d3d12|HRESULT|__declspec` → only `src/DX12`, `src/VK/*.h`, `SceneGLTFImpl.h`, `CMakeLists.txt`]. Leftovers: `#include "Math\\Transform.h"` (`TressFXAsset.h`), MSVC `#pragma warning` (`TressFXCommon.h`, `Vector3D.h`, `Quaternion.h`), DirectXMath types in `TressFXBoneSkinning.cpp:409-452` (comes via Cauldron's scene). |
| Is the simulation code portable? | Yes: plain HLSL compute + C++ drivers over `EI_*` calls [O]. |
| Is the rendering code portable? | Shaders yes [O]. Pass setup is Cauldron-bound and is rewritten for our renderer anyway [O: `TressFXShortCut.cpp`, `TressFXPPLL.cpp` call `EI_*`]. |
| Are collision algorithms engine-independent? | Yes: SDF build/collide are self-contained compute kernels fed by a skinned triangle mesh [O: `TressFXSDFCollision.hlsl`]. Capsule path also present (off) [O: `TressFXSimulation.hlsl:46`]. |
| Did the asset format change since 4.1? | Yes in 5.0: 16 bone influences for strands and collision meshes; new triangle binding asset [O: 5.0 guide p.4, p.19]. Byte layout **[U]**. We do not depend on it (see §5). |
| New GPU feature requirements in 5.0? | **[U]** for UE code. Publicly described features (GPU AABB reduction, deep-shadow layer sampling, indirect clears) need only atomics, SSBOs and indirect draw/dispatch — core Vulkan 1.1 [I]. |
| Does 5.0 ray tracing rely on UE representations? | Yes [I]: it is "Lumen software/hardware ray tracing" support [O: UE5 article]; Lumen exists only in UE. Not portable; we build our own RT path (§6). |

## 2. Shader compile test (4.1 standalone, commit `ba0bdacd`)

Defines as Cauldron passes them: `AMD_TRESSFX_MAX_NUM_BONES=512`, `AMD_TRESSFX_MAX_HAIR_GROUP_RENDER=16`,
`AMD_TRESSFX_VULKAN=1` (compute), `TRESSFX_VULKAN=1` (graphics) [O: `VKEngineInterfaceImpl.cpp:853-895`].

| Compiler | Target | Entry points | Errors | `spirv-val` |
|---|---|---|---|---|
| `glslc -x hlsl` (glslang HLSL front end) | vulkan1.1 | 32 | 0 | 32 pass |
| `dxc -spirv` (cs/vs/ps_6_0) | vulkan1.1 | 32 | 0 | 32 pass |
| `glslc -x hlsl -O -mfmt=num` (**our build's exact flags**) | vulkan1.3 | 6 heaviest (sim, SDF, ShortCut, PPLL) | 0 | — (1 harmless warning: loop attribute ignored, `TressFXPPLL.hlsl:287`) |
| `glslc -x hlsl` | opengl4.5 | 2 samples (`LocalShapeConstraints`, `DepthsAlphaPS`) | 0 | pass (`--target-env opengl4.5`) |

[O] Cauldron's Vulkan path itself compiled these HLSL files with `glslc --target-env=vulkan1.1`
(`cauldron/src/VK/base/ShaderCompilerHelper.cpp:68`), so glslang is the compiler AMD tested on Vulkan.
Entry list and command: `UPSTREAM_RESEARCH.md` §7.1. Outputs: `hair-research/spv/`.
Runtime execution of these modules was **not** tested yet (no Vulkan harness in Phase A).

## 3. Toolchain fit with OpenUnderworld

- Our Vulkan 1.3 backend compiles GLSL with `glslc --target-env=vulkan1.3 -O -mfmt=num` into embedded `.inc` files
  [O: `CMakeLists.txt:111-125`] and links `libshaderc` for load-time compiles [O: `CMakeLists.txt:64-65`]. The same `glslc`
  accepts `-x hlsl -fentry-point=...` → TressFX HLSL can be built by **adding entries to the existing CMake loop, no new
  tool**. [O: §2 row 3]
- The repo already has a DXC path for AMD HLSL (`tools/ffx_shaders.py`, pinned DXC download) for FidelityFX
  [O: `third_party/fidelityfx-sdk/README.md`]. Either compiler works; glslc keeps the build lighter.
- Recommendation: build TressFX HLSL with our glslc loop. Keep HLSL as the source of truth for verbatim MIT files (so
  diffs against upstream stay readable); write our new 5.0-class shaders in GLSL like the rest of the renderer.
- **As built (2026-12-13):** not followed. The kernels were hand-ported to GLSL (`ENGINE_ARCHITECTURE.md` §2.1;
  `SOURCE_PROVENANCE.md` "As built"). The HLSL in `third_party/tressfx/` is reference only and is not compiled. All
  hair shaders build with the existing `glslc --target-env=vulkan1.3` loop (`TRESSFX_5_INTEGRATION.md` "Shader
  compilation"). This sidesteps items 1–3 of §4: bindings are our own, bones live in an SSBO, matrices are GLSL.

## 4. Vulkan adaptation list (confirmed issues)

1. **Descriptor sets**: shaders hard-code `[[vk::binding(b, set)]]`, using sets 0-5 (ShortCut: 0,2,3,5; PPLL: 0-3)
   [O: grep per file]. Vulkan only guarantees `maxBoundDescriptorSets ≥ 4`. Desktop drivers expose ≥ 8 [I], but we
   remap bindings to our layout anyway (edit the attributes or use `glslc -fresource-set-binding`).
2. **Bone matrices in a 32 KiB uniform buffer** (`tressfxSimParameters`, 512 × float4x4) [O: `TressFXSimulation.hlsl:49-71`].
   Spec minimum `maxUniformBufferRange` is 16 KiB. Fix: move bones to an SSBO (or cap at 256 bones; Lara's skeleton is
   ~150 bones incl. hair chains 116-152 [O: assignment context]).
3. **Matrix layout**: `row_major float4x4` in HLSL becomes column-major decoration in SPIR-V under both compilers [I];
   the CPU upload must match. Verify with a unit test that skins one known vertex.
4. **Atomics**: ShortCut uses `InterlockedMin` on an `R32ui` `RWTexture2DArray`; SDF uses `InterlockedMin` on a uint SSBO
   (float-flip trick); PPLL uses an atomic counter + `InterlockedExchange` on an `R32ui` head image [O:
   `TressFXShortCut.hlsl:99-113`, `TressFXSDFCollision.hlsl`, `TressFXPPLL.hlsl`]. Needs `fragmentStoresAndAtomics`
   (universally supported on desktop) and `R32ui` storage-image atomics (required by spec).
5. **`[earlydepthstencil]`** → `EarlyFragmentTests` execution mode [I]. Fine; keep depth test against the scene depth.
6. **No wave/subgroup ops, no 16-bit types, no ray tracing** in 4.1 shaders [O: capability list]. Nothing vendor-specific.
7. **Time step**: 4.1 sample feeds wall-clock dt clamped to 50 ms [O: `TressFXSample.cpp:709-713`]. We run the hair
   simulation from our fixed 60 Hz tick with dt = 1/60 and interpolate render positions between ticks [I: matches
   FrameClock]. Hair must not feed back into gameplay state, so replays and `stateHash` are unaffected (GPU float order is
   not bit-repeatable across drivers) [I].
8. **One-frame animation lag** (fixed in 5.0): dispatch hair after the final skeleton pose of the same tick is uploaded [I].
9. **CPU SDF bounds** (replaced in 5.0): add a GPU min/max reduction over the skinned collision vertices before
   `InitializeSignedDistanceField`; read origin/cell count from that buffer [I].

## 5. Asset format plan

- The 5.0 `.tfx`/`.tfxbone` layout is unknown [U] and comes from a gated Maya exporter. Lara's hair will be generated from
  game data (see `HairLaraAsset` work), so we do not need to read 5.0 files.
- Keep the 4.1 `.tfx` header (`TressFXFileFormat.h`, MIT) for interchange/tests; store our 16-influence + triangle binding
  data in our own sidecar/groom format [I]. Document it in our docs, not as "TressFX 5.0 format".

## 6. Ray tracing (5.4 Lumen) → our `VK_KHR_ray_query` RT/GI

UE 5.4's RT support is Lumen-specific [I]; nothing to port. Engine-side options (to be decided in the RT phase):
1. Hair density/opacity volume around the head (voxelised from strand segments each tick) for RT shadow transmittance and
   GI occlusion — no BLAS, cheap [I].
2. Low-LOD guide-strand ribbons (2 triangles/segment) in a per-frame refit BLAS for reflections/visibility [I].
3. Procedural AABB primitives + manual curve intersection in the ray-query loop (`rayQueryGenerateIntersectionEXT`)
   [I]. `VK_NV_ray_tracing_linear_swept_spheres` is NVIDIA-only and not available on RADV [I] — not a baseline option.

## 7. OpenGL fallback

Our GL backend is GL 4.6 with compute shaders [O: `#version 460` shaders, `glDispatchCompute` in
`src/render/gl/GlRenderer.cpp`]. SPIR-V shaders are core in GL 4.6, and the HLSL compiles for `opengl4.5` [O: §2 row 4],
but GL has no descriptor sets, so bindings must be flattened [I]; not runtime-tested. Options, cheapest first:
(a) GL keeps today's mesh hair; (b) load the same SPIR-V via `glSpecializeShader` with remapped bindings; (c) hand-port to
GLSL (Scthe/TressFX-OpenGL as cross-check). Decision belongs to the engine-integration phase.

Decided: (a). OpenGL keeps the original hair cards (`ENGINE_ARCHITECTURE.md` §2.7).
