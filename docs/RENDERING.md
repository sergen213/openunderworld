# Rendering architecture

Status labels: **observed** (run and checked on the dev machine), **inferred** (reasoned, not
measured), **unknown** (not yet researched).

## Layers

```
formats (src/formats)  ->  scene::SceneData (src/scene/Assets.hpp, CPU only)
                                   |
app (src/app/viewer)   ->  render::Renderer (src/render/Renderer.hpp)
                             |- gl/GlRenderer.cpp   OpenGL 4.6 core, DSA, libepoxy
                             '- vk/VkRenderer.cpp   Vulkan 1.3, dynamic rendering
render/RenderCommon.*  ->  backend-free helpers shared by both (font atlas, overlay
                           quads, mip-chain validation, BCn block sizes)
```

- Format parsers and scene code never include a GPU header. `scene::SceneData` is the only
  contract; fields are added, never repurposed.
- Apps pick a backend at start-up (`ou-viewer --renderer opengl|vulkan`). There is no runtime
  switch; `preWindowSetup()` failing means "backend unavailable here" and the viewer exits 77
  (ctest skip).
- Both backends draw the same thing: offscreen scene target (clear 0.08, 0.09, 0.11), CCW front
  faces, one lambert sun `normalize(-0.4, -0.5, 0.75)` (`RenderCommon kSunDirection`) with 0.45
  ambient and two-sided normals, per-submesh material state (alpha test, blend mode, cull; see
  docs/formats/MATERIALS.md): opaque first (LESS + depth writes), then blended submeshes back to
  front per mesh (LEQUAL, no writes; blend modes 2-3 write depth, `SubMesh::depthWrite`), debug lines, then a fullscreen post pass to the back buffer
  and the overlay. Gamma-space (UNORM) textures and targets, as tru.exe (see "Colour space" below).

## Graphics presets (`ou::config::GraphicsConfig`, `FrameOptions::{msaa, shadows, fxaa, hdr, rt, brightness, water}`)

Defaults (no config, no flags): renderer `auto` = Vulkan when a Vulkan 1.3 device is usable, else OpenGL with the reason
logged (`render::selectRenderer`, test `RendererSelect.AutoFallsBackToOpenGl`); preset `enhanced`; `rt auto` = sun
shadows by ray query on capable Vulkan devices (the shadow map elsewhere); the original TRU shaders in both presets.

| Setting | Original Fidelity (purist) | Enhanced (default) | Flag / config key |
|---|---|---|---|
| MSAA | 1x | 4x (GL: MS renderbuffers + blit resolve; VK: dynamic-rendering resolve) | `--msaa 1/2/4/8`, `graphics.msaa` |
| Sun shadows | off | cascaded shadow map ("Sun shadows" below), or rays (`rt`) | `--shadows on/off`, `graphics.shadows` |
| FXAA | off | off (optional) | `--fxaa on/off`, `graphics.fxaa` |
| HDR | off | off: the original shaders write LDR gamma-space colour; the ACES tonemap (RGBA16F target) only compresses it | `--hdr on/off`, `graphics.hdr` |
| Ray tracing (Vulkan) | off (not allowed) | `auto` = shadows when supported | `--rt auto/off/shadows/full`, `--rt-quality low/medium/high`, `--rt-gi on/off` (unset = on with `full`), `graphics.rt`, `graphics.rt_quality`, `graphics.rt_gi` |
| Ambient occlusion | off | `auto` = CORTAO ("Ambient occlusion" below) | `--ao auto/off/cortao/rt`, `--ao-quality low/medium/high/ultra`, `graphics.ao`, `graphics.ao_quality` |
| Tone mapping | original | original (optional `agx`, "Tone mapping" below) | `--tonemap original/agx`, `graphics.tonemap` |
| Water | TRU's own water shaders | enhanced water ("Water" below): waves, refraction, SSR, ripples, splashes, caustics under water (the under-water look itself is in both) | `--water original/enhanced`, `graphics.water` |
| Brightness | 1.0 | 1.0 | `--brightness 0.5-2.0`, `graphics.brightness` |
| Bloom | on | on (off = no Finish block of the screen filters, no bloom chain in the Enhanced under-water composite; the glow sprites belong to the effects below) | `--bloom on/off`, `graphics.bloom` |
| Original effects (`src/fx`) | on | on (ou-game only; off = no particles / ribbons / lightning / glows / effect lights / screen filters; frame times in docs/formats/EFFECTS.md "Performance") | `--fx on/off`, `graphics.effects` |

`--preset original|enhanced` / `graphics.preset` picks the defaults; explicit settings override
(`Config.GraphicsPresets`). Anisotropic filtering (max supported: 16x on RADV) is on in both. [I] The original
game also renders sun shadows (its vertex shaders output `WorldToPSSM0` coordinates, MATERIALS.md),
so `--preset original --shadows on` is allowed, but our shadow map is not a reproduction of its PSSM.

The original's screen filters (class-5 effects: ColorDOF overlay / scene matrix, Finish bloom, Feedback, Noise and tints, docs/formats/EFFECTS.md
"Screen filters") are applied in the post pass before the brightness gamma (`shaders/filter.glsl`, both renderers): blur
levels are mips of a half-size copy of the resolved scene, taken only while a filter runs. Feedback samples the
previous frame as tru.exe does (0x509630 -> 0x51A2E0): at the end of each frame it runs, the post output (before the
HUD) is copied to a persistent half-size texture with mips; the next frame draws scene x keep + that copy blurred,
zoomed / turned x colour x amount, and nothing on the first frame (no copy yet). Resizes and renderer swaps drop the copy.

Brightness is a display gamma in the post pass (`out = in^(1 / brightness)`, after tonemap/FXAA), as the original's
Brightness option: tru.exe's gamma ramp `in^(1 − 8(b − 0.05))`, b = registry `Brightness` / 1000 in [0, 0.1] (0x51E3xx,
0x5222D0 [O]; "After geometry" under Original shaders).

Colour space [O]: tru.exe's sampler-state manager only sets address/filter/anisotropy states (5-8, 10, 1-3; decomp
around 0x5274xx) and never `D3DSAMP_SRGBTEXTURE` (11) or `D3DRS_SRGBWRITEENABLE` (194): the original samples, shades and
writes in gamma space. Both backends match that: UNORM textures, UNORM scene targets and swapchain (SRGB_NONLINEAR
colour space, no sRGB view), no conversion anywhere. Washed-out/dark differences are lighting, not gamma. (The optional
`agx` tone mapping below converts to linear and back inside the post pass only.)

## Tone mapping (GL + Vulkan; `graphics.tonemap original|agx`, `--tonemap`, AUDIO/VISUAL > GRAPHICS > QUALITY > TONE MAPPING)

`original` (default) leaves the post pass as it was: the scene as drawn, or the ACES fit with `hdr` (output byte-identical
to before the option existed). `agx` replaces that step (`src/render/shaders/tonemap.glsl`, `ouTonemapAgx`, included by
both post shaders) with NeuralSpecOcean's Oklab-AgX display mapping (RESEARCH 8.10), its constants unchanged:
- per channel: sRGB decode, x 1.372 [I] (pre-exposure that keeps linear mid-grey 0.18 at 0.18, solved numerically, since
  TRU's shaders write display-referred colour, not scene light), x 1.04 (the demo's exposure);
- AgX-style inset matrix (pulls saturated channels toward the others before the curve so they do not clip one by one),
  the rational filmic sigmoid (toe + shoulder; white 1.0 ends at ~0.89 after encoding, shadows deepen), the outset matrix;
- Oklab (Ottosson 2020) inset gamut compression at constant hue: the curve's chroma, 78 % along the hue of the input, so a
  saturated highlight goes toward white without the hue skew of per-channel curves (ACES' cyan -> purple); highlight
  desaturation 1 / (1 + 0.24 (peak − 1.25)) above input peak 1.25 (the hdr target and bright effects), mid-tone vibrance
  +14 % for low-chroma colours, a ±2.2 % Oklab lightness S-curve; sRGB encode.
Order: scene resolve → tone map (per FXAA tap) → FXAA → screen filters → brightness gamma → atmosphere → underwater → fade.
With FSR the post pass (and so the tone map) writes `fsrInput_` at the render resolution before the upscale: FSR still
gets 0..1 display-referred colour, as without the option (no FFX HDR flag), and frame generation interpolates the
presented, already tone-mapped images. The HUD, menus and overlay are drawn after the post pass and are never tone-mapped.
A push constant (Vulkan) / uniform 4 (GL): switching is live, no target or pipeline rebuild.

## Sun shadows (`render/sun.glsl`, `RenderCommon sunShadow`)

One GLSL library serves the generic scene shaders (GL `kSceneFs`, `vk/shaders/scene.frag`, `#include`d by glslc) and
the translated original pixel shaders (embedded as `sun_glsl.inc` and appended by `originalPixelSource`):

- Sun direction: the unit's sun (`Environment::sunDirection`, c209, negated) when it has one, else `kSunDirection`;
  the generic lambert uses the same direction, so shading and shadows agree.
- Cascaded shadow map: 3 cascades over the view distances [near, 1500], [1500, 5000], [5000, 16000], each a 2048²
  tile of one 6144×2048 depth atlas; per cascade an ortho fitted to the slice's bounding sphere with texel snapping,
  depth spanning the whole scene; slope-scaled bias (2, 2); opaque + alpha-blended (cut at 50 %) casters. Lookup: the
  finest cascade whose tile holds the point, 3x3 hardware-PCF taps.
- Per-frame `OuShadow` UBO (cascade matrices, sun, eye, camera ray basis, RT mode): GL binding 3 + texture unit 16;
  Vulkan set 1 (generic) / set 2 (translated), one set + host-coherent buffer per frame in flight.
- Translated shaders (`ShaderTranslate`): reads of the SunLight colour c212 become `c212 * ouSunVis`, so the shadow
  scales the sun's diffuse and specular only (light maps, ambient, point lights untouched). `ouSunVis` is computed first
  thing in `main()` (uniform control flow) from the fragment's world position — camera ray × view depth
  `1 / gl_FragCoord.w`, exact to float precision — and the face normal from its derivatives. `ouSunEnd` mixes in RT
  water reflections. Programs without c212 call nothing.


**Observed** GL vs Vulkan parity (`ou-imgdiff`, 1792x1008, RADV/radeonsi, 2026-10-18):

| Scene | Preset | mean \|Δ\| /255 | PSNR |
|---|---|---|---|
| placeholder | original | 0.041 | 56.2 dB |
| placeholder | enhanced | 0.088 | 50.1 dB |
| placeholder | enhanced + 8x MSAA + FXAA + HDR | 0.062 | 54.7 dB |
| l4_ballcourt `player` start (`--cam 26971,23597,3000,-100,-5`) | original | 0.029 | 54.5 dB |
| same | enhanced | 0.087 | 52.4 dB |
| l4_ballcourt court (`--cam -3000,26000,9000,-100,-35`) | original | 0.045 | 48.9 dB |
| same | enhanced | 0.253 | 43.9 dB |

Viewed screenshots [O]: at the `player` start the ground plants and palms that rendered black/opaque
before now show alpha-cut, textured leaves (GL and Vulkan); in the court view Enhanced shows palm
and statue shadows on the rock and stairs, and canopy shadow on the path.

**Observed** frame times (`ou-viewer --no-vsync --no-overlay --frames 600`, Release build, 1792x1008,
RX 7900 XTX, average after 11 warm-up frames, l4_ballcourt `--level`, 4380 meshes):

| Camera | GL original | GL enhanced | VK original | VK enhanced |
|---|---|---|---|---|
| `player` start | 2.56 ms | 4.11 ms | 0.92 ms | 1.74 ms |
| court | 2.54 ms | 4.07 ms | 0.91 ms | 1.66 ms |

Shadows dominate the Enhanced cost (a second pass over every mesh; `original --shadows on`: GL 4.14,
VK 1.66 ms); FXAA + HDR add ≤ 0.07 ms. GL is CPU/draw-call bound (one draw per submesh).

## Ambient occlusion (`FrameOptions::ao`, `aoSamples`; CORTAO, `third_party/cortao`, MIT)

Shared by both renderers: `render/Cortao.hpp` (configuration, pass parameters), the `sun.glsl` hook `ouAo()` (map
`ouAoMap`: r = AO, g = view depth; used only where g matches the fragment's own view depth within 2 %, so blended,
water, exterior and other surfaces that were not pre-passed keep 1) and the ambient-only composite: generic shading
`c *= 0.45 * ouAo() + 0.55 * ndl * vis`, translated programs scale g_Ambient c15, IrradianceState c70-c76 and the
light-map scales c148 / c149 (ShaderTranslate). Sun, local lights and emissive terms are never occluded.

### OpenGL (`GlRenderer::runAmbientOcclusion`, `src/render/gl/shaders/cortao_*.comp`)

| Piece | Choice |
|---|---|
| Modes | `Cortao`; `Rt` renders CORTAO too (no ray tracing on GL). `aoSamples` -> 8 / 12 / 16 / 32 samples, 16 rays (32 rays at 32 samples), each main-pass permutation compiled on first use. |
| Pre-pass | Own depth + normal + motion pass at full render resolution, single sample, after the planar reflection and before the scene: every submesh that writes depth in the main pass (opaque and depth-writing alpha-tested ones, alpha test as the scene; not the exterior or Enhanced water), generic vertex shader (the scene's vertices are final on the CPU, so it matches the translated programs' depth), per-pixel interpolated vertex normal in view space (octahedral RG16F), turned to face the eye, and the motion to last frame (RGBA16F: uv offset, last / this view depth) from last frame's view-projection and the vertex's previous position: meshes `updateVertices` moved for this frame keep their previous vertices in `GpuMesh::prevVbo` (copied while AO runs; vertex binding 1, attribute 8), so Lara and posed loose bodies such as the bobbing yacht carry their history. |
| Passes | CORTAO prepass (R32UI packed depth + 12-bit normal, `cortao::mipCount` mips), main pass (R8, occluder lookup table), 13-tap symmetric filter (R8), then our temporal pass into an RGBA16F ping-pong (r AO, g view depth, b age) = `ouAoMap` on texture unit 17; `OuShadow.screen.w = 4` for the main scene pass only. Shader sources: the vendored headers embedded unmodified, `#include`s resolved by `cortaoSource`; 32-bit maths (no explicit 16-bit types in GL GLSL); UBO binding 6 instead of push constants. |
| Temporal | GL has no TAA / FSR, so a fresh CORTAO seed every frame is accumulated: the history is fetched at the pixel's last-frame position (pre-pass motion), taps whose stored view depth disagrees with the surface's last-frame depth by more than 3 % + 2x the local relative depth slope are dropped (disocclusion), the history is clamped to this frame's filtered 3x3 neighbourhood (mean ± 1.5 σ + 0.01) and blended by max(1 / age, 0.06), age ≤ 40; pixels younger than 8 frames blend towards a depth-aware 9x9 average of this frame. History drops with a new scene, a sample-count change, a viewport change or a frame without AO. Without per-pixel motion the bobbing yacht rejected its history every frame (about a third of the boat at age < 2) and left grainy halos along every depth edge; a constant seed + filter alone leaves grain on every surface. |
| Strength | Physically based, no strength knob. Measured at the cliffclimb boat spawn (forcing the map to 0 vs AO off): the ambient / indirect terms AO scales carry 40 % of the boat's brightness with the translated shaders (55 % generic); the map averages 0.86 there, so AO darkens the boat by 5.7 % (8.7 % generic), concentrated in creases and contact (bench base, boots). 94 % of the boat's pixels pass the 2 % depth match. |
| MSAA | The map is built from the single-sample pre-pass; MSAA fragments take it where their own view depth matches (pixel-centre surface), so silhouettes do not bleed. |
| Cost | 1920x1080, l2_cliffclimb boat spawn, no vsync, Mesa (this machine): frame time 6.87 ms without AO, 7.33 / 7.51 / 7.53 ms at 12 / 16 / 32 samples (pre-pass + four compute passes). |

## Vulkan backend (`src/render/vk/VkRenderer.cpp`)

| Piece | Choice |
|---|---|
| Loading | link `libvulkan` (loader) and call core entry points directly; extension functions (`vkCreateDebugUtilsMessengerEXT`) via `vkGetInstanceProcAddr`. No volk. |
| Instance | API 1.3; SDL3's required surface extensions; `VK_EXT_debug_utils` when present; `VK_LAYER_KHRONOS_validation` when installed (Debug default on, `OU_VK_VALIDATION=0/1` overrides). |
| Device | first Vulkan ≥ 1.3 device with a graphics queue that can present to the SDL surface and has `VK_KHR_swapchain`; discrete GPUs preferred. Features: `dynamicRendering`, `synchronization2`, plus `textureCompressionBC` / `samplerAnisotropy` when supported. |
| Swapchain | UNORM BGRA/RGBA, SRGB_NONLINEAR colour space; FIFO with vsync, MAILBOX → IMMEDIATE without. Recreated (with `oldSwapchain`) when the SDL pixel size changes (`resize()`), on `VK_ERROR_OUT_OF_DATE_KHR` / `VK_SUBOPTIMAL_KHR`, on a vsync toggle, or when the drawFrame viewport differs from the last request. Zero-size (minimised) frames are skipped. |
| Rendering | `vkCmdBeginRendering` (no render passes / framebuffers). Negative-height viewport so GL clip space and CCW winding carry over; GL projection z remapped to [0, w] by one matrix. Cull mode is dynamic state. |
| Frames in flight | 2. Per frame: command pool + buffer, fence (signalled at creation), acquire semaphore, 640 KiB host-coherent overlay vertex buffer. One present semaphore per swapchain image (safe reuse). Fence reset only after a successful acquire. Depth image shared between frames, ordered by a depth-write barrier. |
| Memory | `LinearAllocator`: bump allocation inside 64 MiB `VkDeviceMemory` blocks per memory type, aligned to `max(alignment, bufferImageGranularity)`, host-visible blocks persistently mapped. Arenas: static (font, white, overlay buffers), scene (released on every `upload()`), and exact-size single-resource arenas for depth, staging, readback and the per-frame debug-line buffers. No per-object free. |
| Uploads | one staging buffer per batch sized to the sum of all regions (16-byte aligned for BCn), one command buffer with sync2 barriers, waited on a fence. |
| Textures | `VK_FORMAT_BC1_RGBA_UNORM_BLOCK` (DXT1 with 1-bit alpha, as D3D9), `BC2_UNORM`, `BC3_UNORM`, `R8G8B8A8_UNORM`, `B8G8R8A8_UNORM`; full validated mip chains (`usableMips`). One combined-image-sampler descriptor set per texture from a per-scene pool; one repeat/linear/trilinear sampler with max anisotropy (with FSR a second one with negative mip bias, "FSR … Texture mip bias"). |
| Shaders | GLSL in `src/render/vk/shaders/`, compiled by `glslc --target-env=vulkan1.3 -O -mfmt=num` at build time into `build/vk_shaders/*.inc`, `#include`d as `uint32_t[]`; `scene.vert/frag` a second time with `-DOU_RT` (`scene_rt.*.inc`). Push constants: scene/shadow `{mat4 viewProj, model; int lighting; float alphaRef; int rt, pad}` (144 B, checked against `maxPushConstantsSize`; sun/eye/rays live in the `OuShadow` UBO), overlay `{vec2 screen}`, post `{int fxaa, hdr; float brightness}`. Pipelines: one per `scene::Blend` + lines (rebuilt with the MSAA count / HDR format / RT on-off), shadow (depth only, depth bias), RT depth pre-pass, post and overlay (swapchain format). `shaderDemoteToHelperInvocation` enabled for `discard`. |
| Pipeline cache | loaded from / saved to `$XDG_CACHE_HOME/openunderworld/vk_pipeline_cache.bin` (fallback `~/.cache/...`); drivers ignore incompatible blobs. |
| Screenshot | after `drawFrame`, a one-shot copy PRESENT_SRC → TRANSFER_SRC → buffer → PRESENT_SRC, BGRA swizzled to RGB. |
| CPU skinning | `updateVertices(meshIndex, vertices)`: scene-mesh → GPU-slot map, vertex count checked, copied into the current frame-in-flight's host-visible staging buffer (grown on demand; repeated updates before a draw overwrite their slot). `drawFrame` records the staged copies at the start of its command buffer behind one write-after-read barrier (no queue round-trip; the old per-call fence wait serialised CPU and GPU). See "FSR … Performance" for the l4_ballcourt profile. |
| Debug lines | `FrameOptions::debugLines`: expanded to `{vec3, unorm4}` vertices in a per-frame host-coherent buffer (grown to the next power of two), `LINE_LIST` pipeline after the scene, depth test LEQUAL without depth writes, `z -= 0.5e-4·w` (the GL backend's `1e-4·w` in GL's [-w, w] clip range), unlit. |
| Ray tracing | optional, see "Ray tracing" below: `VK_KHR_acceleration_structure` + `VK_KHR_ray_query` (+ `deferred_host_operations`), `bufferDeviceAddress`, descriptor indexing, `shaderInt64` enabled when all are present. `VK_KHR_ray_tracing_pipeline` is not used. |

Known limits (deliberate):
- `upload()` and swapchain recreation call `vkDeviceWaitIdle`; fine for a viewer, not for streaming.
- Readback stalls the queue; it is a debugging/testing path.
- No sRGB, as tru.exe ("Colour space" above). Light maps, fog, wind and material tints come from the original shaders (SHADERS.md).

## Ray tracing (Vulkan, Enhanced, optional)

`--rt shadows` traces the sun shadow; `--rt full` also traces water reflections (`--rt-reflections on|off`,
`graphics.rt_reflections`; `FrameOptions::rtReflections`), local-light shadows (`--rt-lights`) and ray-traced AO and sun
bounce ("RT AO / GI" below; `--ao rt`, `--rt-gi on|off`). Each override wins over the mode, also with `shadows`. Needs `--preset
enhanced` (`config::resolve` rejects RT with `original`); default `auto` = shadows. Works inside the original
translated shaders ("Sun shadows": the traced visibility scales c212) and the generic ones alike. `--rt-quality low|medium|high`
= 1 / 2 / 4 shadow rays per pixel. The overlay line `RT ...` shows the mode, whether rays are
traced, BLAS / geometry / instance counts (water instances), TLAS builds / updates and BLAS builds (for uploads) /
refits / rebuilds (`Renderer::rtStatus()`, `rtSummary`).

| Piece | Choice |
|---|---|
| Support | `probeRayTracing()`: the extensions + features above and ≥ 4098 sampled images per stage. Anything missing (or `OU_VK_NO_RT=1`, the simulated-unsupported switch) leaves the device without RT: `rtStatus().supported = false` with the reason, and a requested RT mode renders with the shadow map (`--rt` never fails). The GL backend reports unsupported. |
| Acceleration structures | Built by the first frame that asks for RT after `upload()` (nothing is built while RT is off). One BLAS per mesh with one triangle geometry per submesh that casts in the shadow map too (`Blend::Opaque` + `Blend::Alpha`; Additive / Average neither cast nor reflect), vertex/index buffers used in place via buffer device addresses. Static BLASes `PREFER_FAST_TRACE`; skinned meshes (`MeshData::skin`) `ALLOW_UPDATE + PREFER_FAST_BUILD`. One TLAS instance per BLAS with the mesh's model matrix (static: `GpuMesh::model` never changes), both faces (`TRIANGLE_FACING_CULL_DISABLE`), custom index = first geometry record; mask 2 for water, 1 otherwise. TLAS `ALLOW_UPDATE + PREFER_FAST_TRACE`. BLASes live with their mesh (resident meshes keep them across uploads, see "Resident units"); an upload builds only new meshes' BLASes and changed merged BLASes, batched into ≤ 64 MiB of shared scratch, then the TLAS. Not compacted. |
| Dynamic meshes | The frame's recorded vertex copies are followed by the BLAS work: refit (mode UPDATE) for skinned meshes (Lara, enemies), full in-place rebuild for others (pistols in ou-game are rigid and rebuilt), once per frame however often the mesh was updated, batched into as few build calls as the shared scratch holds. The TLAS is then updated in place once (not rebuilt). Choice [I]: refits keep the bind-pose BVH topology, so traversal degrades with large poses but stays correct. |
| Geometry records | storage buffer, one `{vertex address, index address, first index, texture slot, alpha ref, skinned}` per geometry, indexed by `instanceCustomIndex + geometryIndex` in the shader. |
| Alpha test (any-hit equivalent) | Non-opaque geometries (alpha ref ≠ 0: `Blend::Alpha` cut at 50 % as the shadow map, or an alpha-tested opaque material) are tested in the `rayQueryProceedEXT` loop: barycentric UV from the index/vertex buffers, `textureLod(..., 0)` of the bindless texture array (set 2, 4096 slots, partially bound), texture alpha only (as `shadow.frag`); candidates that pass are confirmed. |
| Shadows | `scene_rt.frag`: N rays per pixel toward the sun inside a cone of tan 0.012 (golden-angle spiral rotated per pixel by interleaved gradient noise), `TerminateOnFirstHit`, origin offset along the normal by 2 + 2e-4 · distance units. Spatial denoise: the visibility is averaged over the lanes of the 2x2 pixel quad that trace (fine derivatives; quads never span primitives, so no bleeding across edges); helper lanes and alpha-discarded lanes trace nothing; lanes facing away from the sun trace too ("Self-shadowing" row). No temporal accumulation (no history buffer / TAA yet): the per-pixel noise is fixed, so still frames are stable. |
| Overdraw | RT adds a depth pre-pass over opaque submeshes (`prepass.vert/frag`: same alpha test, `invariant gl_Position` as `scene_rt.vert`; translated programs pre-pass with their own invariant VS and the plain PS, i.e. their own alpha test and no sun term); the opaque colour pass then tests LEQUAL without writes, so each visible opaque pixel traces once. Blended submeshes (no depth writes, drawn layer over layer) keep sampling the shadow map, which is still rendered in RT mode: tracing them cost ~10 of 15 ms in the ballcourt foliage (measured). |
| Reflections (`rtReflections`) | Draws of water meshes trace one mirror ray (`sun.glsl ouRtHit`, mask 1: water never reflects itself) with closest hit, alpha-tested like shadows, shaded by `ouRtLit`: texture × vertex colour × the raster lambert × one hard shadow ray from the hit toward the sun disc centre (shadowed cliffs mirror dark; no cone, so no noise). Mixed in by Schlick Fresnel with F0 = 0.02 (alpha raised by the same factor); misses keep the material's own colour. Water = meshes whose origin names a `*watersurface*` object [I] (l4_pool: `ca_goo_pool_watersurface`, the surface intro of the pool's `watervolume`, GAMEPLAY.md "Water") plus the planar-reflection (sea) submeshes (`GpuMesh::reflective`), all in mask 2: l2_cliffclimb's sea is no `*watersurface*`, and in mask 1 every reflection ray hit the sea itself within ~2000 units [O]. Translated-shader draws scale the hit by 2 (below). No roughness: TRU's material blobs give none we decode [U], so water is a perfect mirror; no glossy reflections on other surfaces (wet rock, marble): no material flag we decode marks them (MATERIALS.md, `fixedParams.w` has only the planar-reflection bit) [U]. |
| Enhanced water reflections | `water_rt.frag` (= `water.frag -DOU_RT`, set 2 = the RT set; pipeline `waterRtPipeline_`) replaces the SSR march above the surface with the same mirror ray, bent by the wave normal (`rs`). A hit that projects on screen and is the visible surface there (depth within 20 + 1 % of its eye distance) takes the rasterised colour averaged over the reflection lobe's footprint at the hit (half-angle [I] 0.08 rad on seas, × 1–3 with the FFT slope, 0.02 on calm water, + 0.04 with the normals' distance fade; × hit distance, projected to the screen, 12 golden-spiral taps up to 48 px) and fades at the screen border (`ouEdgeFade` 0.08) like SSR: one sharp ray per pixel mirrored crisp, high-contrast shards of the l2_cliffclimb cliff texture into the choppy FFT sea (RT-off SSR read right because it fades); other hits (off screen, behind Lara or foreground objects, the cliff tops above the frame) are `ouRtLit`-shaded with texels darker than 0.35 lifted to it by adding grey ([O] the generic shading picks one layer of the translated multi-layer materials: the cliff rock's texture averages 0.16, texels to 0.06, where the raster rock reads 0.5, so steep wave faces mirroring the cliff above the frame showed near black; [I] 0.35 × lambert 0.45–1 × 2 spans the raster rock's 0.3–0.7), × `WaterBlock::waterPass[2].w` (2 with the translated shaders, else 1: [O] raster / generic-RT luminance of on-screen hits at the l2_cliffclimb deck, median 2.2 over 226k pixels; one global gain, a ponytail), fogged by their eye distance like the scene; both fade to the sky beyond 48–80 m of ray length (SSR: 24–40 m; rays see further); misses keep the SSR sky. From below (Snell's window, total internal reflection) SSR stays. GL, `rt off/shadows` and `--rt-reflections off` keep SSR. Debug view 3 shows hits green. |
| Reflection cost [O] | RX 7900 XTX, RADV, 1080p FSR quality, Debug build: l2_cliffclimb deck spawn water pass 0.26 → 0.50 ms; low over the sea facing the cliff (`--camera -35312,-14147,40,-36400,-13050,60`, water fills the frame) 0.48 → 1.25 ms, 0.46 ms of it the alpha test of the cliff foliage (opaque rays: 0.79 ms). Alpha-testing reflection candidates at the shading mip instead of level 0 was slower (1.97 ms: thinned leaves let rays travel further). |
| Non-finite inputs | Ray-query origins / directions must be finite (Vulkan spec); RADV hangs the GPU on others. [O] l4_ballcourt (`--spawn -20066,14150,3540,0`) and (reported by a sibling run) l1_kraken_room spawns lost the device (`ring gfx timeout`, SQC GPUVM fault) on the first RT frame, already at c3c69f2 (v0.9.0+2), only with the translated shaders' rays variant (generic shaders, `--rt off`, and the shadow-map variant in its place were fine; `RADV_DEBUG=syncshaders` and GPU-assisted validation still hung); skipping rays whose point or normal is not finite (`ouRayInputsFinite`, sun.glsl: shadow term from the quad's other lanes, no reflection) ends it, 6 × 2000 frames clean. [I] The culprits are fragments where the translated point (1 / `gl_FragCoord.w`) or its derivative normal is not finite; none reach the final image. ctest `game_vulkan_rt_smoke` runs both spawns. |
| Local-light shadows (`full`, or `--rt-lights on\|off`, `graphics.rt_lights`; `FrameOptions::rtLights`) | Before this, point / spot lights (lamps, torches, `g_personal_light`'s spot; effect lights) were applied per pixel by the translated shaders (light table `ouFrame.lights`, per-object slots 0-5 from `original::lightSet`) but never occluded. tru.exe gives lights whose DTP +0x144C is set (`scene::Light::shadow`; 271 of 560 unit lights, the flashlight's spot but not its omni, `GadgetsReal.TuningLightsAndSpotUnits`) a shadow-map slot (0-2, 0x5042B0, 0x50A080) [O]; we trace instead. ShaderTranslate scales every light-colour read (slot register 4) by `ouLightVis[slot]`, filled by `ouLightsBegin` (sun.glsl) after `ouSunBegin`: for the first 4 slots whose light is a shadow light with non-zero colour (mask `OuShadow.lights.xy`, VkRenderer per frame), pixels inside its radius, in front of its cone and facing it trace `max(1, rays / 2)` rays (`OuShadow.lights.z`; high = 2) to points on a 15-unit disc around the light (spots: R0 + apex · R1), stopping 40 units short (fixture housings) [I sizes], golden-angle spiral rotated per pixel and offset per slot, averaged over the 2x2 quad as the sun. Only that light's term darkens. Translated shaders only (the generic shaders have no local lights); GL and RT off: `ouLightVis` = 1 (× 1.0, output unchanged). [O] l3_main_bedroom `--spawn -4263,1800,87,-90`: the corridor lamp casts Lara's long soft shadow toward the camera and the pillars' shadows on the walls; Debug, 1920x1080 FSR quality, RT full high: scene pass 1.04 → 1.41 ms. Not traced: slots 4-5, the flashlight's omni (no +0x144C), the muzzle / impact lights (ou-game's reserved effect slots carry no shadow flag; whether tru.exe shadows effect lights is [U]). |
| Self-shadowing (`sun.glsl ouSelfSkip`) | The translated shaders shade with the smooth vertex normal but rays leave the flat (derivative) face. [O] 030_med_yacht close-ups: facets just past the geometric terminator were not traced and stayed fully lit inside the roof's shadow (triangles on Lara's sleeve and torso); facets in concave spots (eye corner, collar, under the nose) hit their own coarse skinned mesh 2-8 units away (triangle-shaped shadows). Now every lit pixel traces, sun and local lights alike: a face turned away from the light starts its ray 2 + 60 · -cos units out (≤ 30, one ray), and skinned geometries are non-opaque so the candidate loop skips their hits closer than `kOuSelfSkip` = 10 units [I sizes]. Cost: a character's contact shadows closer than 10 units are gone. |
| Detail casters (`render::detailCasterIndices`, mask 8) | tru.exe's caster flag (`SubMesh::castsShadow`) leaves out most small props (the yacht's wheel, throttle levers and instrument hood; shelf clutter), and the designers rely on the large non-casters (hull, walls, roof: the cutscene key lights shine through them), so non-casters cannot simply all cast. Per mesh at upload: the triangles of opaque, non-alpha-tested non-caster submeshes whose connected piece (vertices welded at 1/8 unit) spans ≤ 200 units on every axis [I], as an extra index buffer and one extra geometry in a mask-8 BLAS. Sun and local-light shadow rays trace mask 12 (`kOuMaskSun`); AO / GI and reflections are unchanged (mask 1 already holds the geometry). [O] 030_med_yacht frame 200: wheel, levers and hood shadow the panel (lit by the cutscene light rig, not the sun); faces at 1507 / 2010 unchanged. Scene pass, native 2560x1440, RT full high: l3_main_hall 4.48 → 4.50 ms, l4_ballcourt 14.86 → 15.20, l2_cliffclimb 7.06 → 7.62. `OU_RT_DETAIL=0` = the authored caster set only. |
| Debug view (`OU_RT_DEBUG=1..6`) | Tints each traced pixel by its closest shadow occluder: 1 distance (red < 2, yellow < 8, green < 40 units, blue beyond), 2 a colour per geometry record (skinned bright), 3 alpha-tested magenta / opaque cyan; 4-6 the same for the last traced local light. |
| Not done | Temporal denoise of the sun shadows; ray cones for reflection mip selection (mip from hit distance only). Merged static BLASes and per-mask instances: "Performance pass". AO / GI: "RT AO / GI" below. |

Verification [O] (RX 7900 XTX, RADV Mesa 26.2.4, 2026-10-18):
- Validation layer clean (`OU_VK_VALIDATION=1`): `ou_vk_tests`, `ou-viewer --level` l4_ballcourt / l4_pool with `--rt shadows/full`, and `ou-game` l4_pool `--rt full` for 60 frames (Lara skinned: 638 BLAS refits, 116 rigid rebuilds, 57 TLAS updates, 2 TLAS builds across a unit stream-in).
- Screenshots viewed: l4_ballcourt court (`--cam -3000,26000,9000,-100,-35`): the crenellated court wall, platforms and statues cast soft shadows on the court floor and stairs that the shadow map misses (it ends 8000 units from the camera); `player` start: same plants/shadows as the map. l4_pool (`--cam -700,-1400,2950,90,-8`): the pool mirrors the rocks, the yellow posts, the red markers and the cyan slab, strongest at grazing angles (Fresnel); RT off shows only the water texture.
- RT off is the previous Enhanced output: l4_ballcourt Enhanced + FXAA + HDR byte-identical to the pre-RT build; l4_pool identical to one of the pre-RT build's own run-to-run variants (that build is not deterministic there either).
- `OU_VK_NO_RT=1 --rt full` renders the shadow-map image (`VulkanRenderer.RayTracingFallsBackToShadowMap`).

**Observed** frame times (`ou-viewer --level --renderer vulkan --preset enhanced --no-vsync --no-overlay
--frames 600`, Release, 1792x1008, RX 7900 XTX / RADV, average after 11 warm-up frames, 2026-10-18):

| Scene (`--cam`) | shadow map | `--rt shadows` low | medium | high | `--rt full` medium | `OU_VK_NO_RT=1 --rt full` |
|---|---|---|---|---|---|---|
| l4_ballcourt `player` start | 1.87 ms | 6.17 ms | 9.86 ms | 17.12 ms | 9.87 ms | 1.88 ms |
| l4_ballcourt court | 1.81 ms | 5.71 ms | 8.83 ms | 14.95 ms | 8.83 ms | 1.79 ms |
| l4_pool water (`-700,-1400,2950,90,-8`) | 0.27 ms | 0.51 ms | 0.78 ms | 1.29 ms | 1.04 ms | 0.25 ms |

Cost scales with rays per pixel; in the jungle it is dominated by alpha-tested casters (measured on
the `player` start at 1 ray: 6.2 ms, 3.4 ms with the alpha test forced to pass). Before the depth
pre-pass and the shadow-map fallback for blended receivers the same view took 22 ms at 1 ray.

### RT screen pass, 2026-12 (`shaders/rt_indirect.comp`, `VkRenderer::recordIndirect`)

This section describes the pass as it is now; where the table under "RT AO / GI" below disagrees, this section holds.
Background and measurements: `docs/audit/RT_GI_ASSESSMENT_2026-12.md`.

One half-resolution compute pass between the depth pre-pass and the opaque draws, whenever RT is on. It writes three
things the fragment shaders read (`sun.glsl`): the shadow visibility map, the AO factor, the bounced light.

| Part | What it does |
|---|---|
| Shadow visibility map | One ray per texel, frame and light toward a random point of the light's disc: the sun (where the shading has one) and the 3 shadow lights nearest the camera. The ray starts from one of the texel's four pixels in turn. Accumulated over ~10 frames with a 5x5 clamp against this frame's rays, then one 3x3 edge-stopping filter. Opaque draws read it (`ouVisMapped`) instead of tracing 4 rays per pixel. A texel whose neighbours differ by more than half the range is flagged; fragments there trace one ray of their own (Quality profile). Surfaces the map does not hold (blended foliage, hair, anything not pre-passed) trace one ray per fragment. |
| Hit lighting | A GI ray's hit is lit by the sun (only in units with a sun record under the translated programs) and by one light of the frame's light table, picked by weighted reservoir over up to 64 lights with the game's own falloff curve (attenuation LUT), cone and lambert, each with a shadow ray. No gain factor. |
| Probe volume | 32 x 32 x 16 probes, 400 units apart, centred on the camera, toroidal addressing, two RGBA16F volumes (0.25 MiB). 8 rays per probe and frame; hits are lit as above plus the volume's own light there, so each update adds a bounce. Pixel rays add the volume's light at their hits too. No per-probe visibility test: light can leak through a wall thinner than a cell, second bounce onward only. |
| Sky | A ray that leaves the scene sees the fog colour in units with a sun record, nothing in the others. |
| Colour space | Rays gather linear radiance (`toLinear`, hits clamped to the displayable range); the composite encodes the result again, so the raster product albedo x light is right for an indirectly lit surface. |
| Composite | The traced light and the baked fill (g_Ambient c15, the probe SH, light map x c148 / c149) are two estimates of the same indirect light and are never summed: the program's constant ambient term rises to the traced light where that is larger, and a light-map term gives up what was added (`ShaderTranslate` `ouLmTerm`). `scene.frag` takes `max(ambient, traced)`. Programs with no ambient register keep the old post-add. |
| Reflections on cube materials | A translated program's environment-cube lookup returns the ray-traced scene along the lookup vector where a ray finds geometry, the cube otherwise (`ouEnvRefl`), for surfaces within 2500 units of the eye. Glass (alpha-blended submeshes with a cube sampler, not on characters = meshes skinned to bone 16 or above, `OrigDraw::glass`: drawn with the rays variant, from both sides, after the Enhanced water (which drew the sea over a pane in front of it), and left out of the reflection rays' geometry) mirrors what lies within 2500 units of it, at any distance from the eye. Outside the Original preset (Enhanced water), the cutscene yacht (`co_yacht`, which tru.exe draws with open window holes) gets the window panes of its gameplay twin `ms_uo_yacht` (`cine::actorScene`). A character's alpha-blended parts (hair cards) write depth in frames with a depth-reading pass: the Enhanced water and the atmosphere drew over Lara's ponytail (030_med_yacht frame 251). Opaque materials are rough gloss whose weight is authored for their own cube (one yacht material weighs it 24.5x), so they show no image: a hit within 240 units fades into the cube by exp(-distance / 60) and is never brighter than the cube, which leaves only the darkening by close things. One roughness for all opaque materials. The program's own weight, masks and tint apply. `OU_RT_DEBUG=13` shows the mirror image on every material for A/B. A hit is lit as the raster pass lights such a surface (`ouRtLitTable`): the sun with a shadow ray, every light of the table, the strongest with a shadow ray, and the larger of the unit's ambient colour and the probe volume's light. No light map at the hit. |
| Shared hit lighting | `sun.glsl` defines the light-table and probe-volume evaluation once (`OU_DEFINE_LIGHT_AT`, `OU_DEFINE_CACHE_AT`) for the screen pass and the fragment programs. The fragment programs get the light bits and probe origin in `OuShadow` (`lit`, `probes`) and the falloff curves and probe volumes in the shadow set (bindings 8 - 10). |
| Emissive materials | `scene::Material::emissive` (CPU evaluation of the material's pixel program with every light off, `formats/ShaderEval.cpp`) is carried per traced geometry (`OuGeom::emissive`, `ouEmissive`) and added at GI and reflection hits, for materials whose emission is a constant or albedo x constant (`scene::EmissiveSource`; 46 opaque materials in the game). Not for emission that another texture masks (a hit has the albedo texel only; unmasked, l1_ship_sinking_hall floods with light), nor for emission that depends on time or the camera (bakes to 0: animated glows such as pulsing lights are not light sources). |
| MSAA | The depth read is sample 0; rays are built through that sample's position, not the pixel centre. |

RT profiles (`graphics.rt_profile`, `--rt-profile`):

| Profile | Shadows | AO / GI rays | Probes |
|---|---|---|---|
| `quality` | map + one ray per fragment at flagged edges | every texel, every frame | all, every frame |
| `balanced` | map only | every 2nd texel a frame (checkerboard) | every 2nd probe a frame |
| `high_refresh` | map only | every 4th texel a frame | every 4th probe a frame |

Debug views (`OU_RT_DEBUG`): 7 traced bounced light alone, 8 AO factor, 9 where sun shadows come from (green map, red
own rays, blue unlit), 10 surfaces outside the map read lit, 11 map off (per-fragment rays, for A/B), 12 agreement of a
cube lookup with the geometric reflection. `OU_VK_PRESENT_STATS=1` prints GPU ms per RT pass (BLAS, TLAS, screen pass,
probes, trace, filter), ray counts and RT memory.

Not done: masked and animated emissive surfaces as light sources (see the table), roughness-dependent reflection blur,
reflections on materials with a specular lobe but no cube, light maps at reflection hits.

### RT AO / GI (`graphics.ao rt`, `graphics.rt_gi`; `shaders/rt_indirect.comp`, `VkRenderer::recordIndirect`)

Ray-traced ambient occlusion and one bounce of sun light, sharing the rays. Only where the RT depth pre-pass ran (opaque,
non-exterior submeshes); the pass sits between the pre-pass and the opaque colour draws (the rendering is split there,
the second half loads colour and depth, MSAA resolves only at its end), at the render resolution before FSR (nothing
marked reactive).

| Piece | Choice |
|---|---|
| Resolution | Half: texel q traces from full-resolution pixel 2q of the pre-pass depth (`sampler2DMS` sample 0 with MSAA: `rt_indirect_ms`). |
| Surface | Position = eye + camera ray (OuShadow `rayBase/U/V`, jittered as drawn) × view depth from the depth (`w = P[3][2] / (d + P[2][2])` of the remapped projection), pulled toward the eye by the largest rounding error of w (`surfaceAt`: (2e-7 × distance of the eye to the origin + 1.2e-7 w) × w / near; up to ~14 units at 8000 on l2_cliffclimb). [O] Without it whole cliff faces there lay behind themselves in some frames and went black while the camera turned (their history gone, nothing averaged it away). A primary ray within 1 % of that depth (mask 1) gives the receiver's albedo (texture rgb) and its vertex normal, used where it agrees with the depth normal (one-sided differences with the smaller step) within cos 0.3. One shadow ray toward the sun gives its direct-sun factor (ndl × visibility). |
| Rays | 1 cosine-weighted hemisphere ray per half-res pixel (2 with `rt_quality high` and GI), its two random numbers interleaved gradient noise of q and of q with x / y swapped (two independent linear forms: IGN of q and of q + an offset are functions of one scalar, their points lay on two diagonal lines of the unit square, and the per-frame shift moved those lines over the hemisphere, so the whole screen's AO / bounce swung ~3 % with a 5.5-frame period), shifted along R2 per frame, masks 1 + 4 (solid or casting; water, including the planar-reflection sea, is mask 2: l2_cliffclimb's sea plane lies ~30 units above the yacht deck and hid every ray). AO: occlusion 1 − (t / 250)² for hits within 250 units. GI (rays to 2000 units): the hit's texture × vertex colour × sun colour (c212) × lambert × its sun visibility (one more shadow ray) — its baked light is not bounced again; escaping rays add 0.15 × fog colour; both × 1.5 (`kGiStrength`). |
| Denoise | Temporal: reprojection through the previous frame's jittered view-projection (eye-relative, composed in double), bilinear over the history taps whose view depth (5 %) and normal (cos 0.8) agree, AO history clipped to the 3×3 raw AO mean ± (2σ + 0.5) (only an occluder that moved away; a tight box — Kabus 22 `rt_filter.comp`'s 2σ — collapsed wherever the nine 1-ray values agreed, biased the AO bright and made surfaces that lost their history pop dark while moving; the bounce is not clipped), blend max(1 / (n + 1), 0.06 GI / 0.08 AO), n ≤ 32 frames; reset on a camera cut (500 units) or after a frame without the pass. The direct-sun factor of the composite is accumulated the same way (history length image `.g`, clamped to its 3×3 min / max): its single hard ray toggled along shadow edges with the FSR jitter. Spatial: 3 à-trous B3 5×5 iterations (strides 1, 2, 4) with plane-distance (1 % of the depth) and normal (cos¹⁶) stopping. |
| Composite | The last iteration writes rgb = bounce × receiver albedo, a = AO factor = mix(1, mix(ao², 1, 0.4 × direct sun), 0.85) (AO darkens the ambient / baked part much more than what the sun lights; 0.85 = `kAoStrength`), both faded out between 6000 and 12000 units of depth. The opaque ray-traced draws (generic `scene.frag` with `rt` bit 0, translated programs in `ouSunEnd` unless reflective) take a as their ambient / indirect light factor (sun.glsl `ouAo`, as the CORTAO map: generic `0.45 × a + 0.55 × ndl × vis`, translated programs through the ambient registers, "Ambient occlusion" below; before CORTAO it multiplied the whole colour) and add rgb (`ouIndirect`), joint-bilaterally upsampled from the 2×2 half-res texels by view-depth agreement. `OuShadow.screen.w` bits 1 / 2 say whether the pass ran. AO alone skips the primary ray (depth normal, no albedo) and traces 1 ray at every quality. |
| Moving meshes | With FSR on, their history moves with them: `recordMovedMotion` draws the moved meshes' motion (the FSR motion pipeline, into `motion_`) right after the pre-pass, and the temporal stage reprojects those texels by it (depth test 10 %). [O] Following the camera alone, a running Lara lost her history or took another limb's, and her arms and legs showed the raw rays of the frame as crawling blotches, worst with `high_refresh` (a quarter of the rays a frame): l2_cliffclimb cabin, share of her area whose AO / GI changed by over 5 % from one frame to the next 6.6 % → 0.7 %, deck run 1.1 % → 0.2 % (1129x635 → 1080p). |
| Not done | Motion of moving meshes without FSR (camera only; the depth test catches Lara); the contact shadow a mover leaves on what stands still (the loose AO clip drops it once it moved well away, else it fades over ~12 frames); blended / depth-writing foliage receives nothing (not pre-passed); translated screen readers (drawn after the copies, not pre-passed) take the AO of the surface behind; receiver albedo at half resolution; temporal filtering of the full-resolution sun / local-light shadow rays (fixed per-pixel rotation; a per-frame rotation measured slightly worse under FSR). |

Verification [O] (RX 7900 XTX / RADV, Debug build with validation, 2026-10-31; ou-game l2_cliffclimb `--spawn
-34749.2,-14716.0,71.3,134.7`, `--camera -33950,-15500,850,-34749,-14716,60` (deck) and `-34850,-15150,230,-35150,-15950,40`
(under the canopy), 30 frames, the user's config at 1920×1080: `rt full`, `rt_quality high`): contact shadows under the
bench seat, in the deck / wall and bench corners, behind the diving tanks, round Lara's feet and between her legs; warm
bounce on the bench front facing the sunlit deck. Three consecutive frames of an orbiting camera and of Lara running
show no noise crawl or trails; validation clean (only the FSR SDK's known storage-format warnings); MSAA 4x path
(`--upscaler off --msaa 4`) renders the same. GPU "scene" segment (`OU_VK_PRESENT_STATS`, includes the pass):

| Render resolution | RT AO / GI off | AO only | AO + GI |
|---|---|---|---|
| 1920×1080 native (`--upscaler off`), deck | 8.43 ms | 9.36 ms (+0.93) | 11.21 ms (+2.78) |
| 1280×720 (FSR quality), deck | 5.87 ms | — | 7.32 ms (+1.45) |
| 1280×720 (FSR quality), under the canopy | 5.28 ms | — | 7.08 ms (+1.80) |

Temporal stability [O] (2026-11-06, Release, l2_cliffclimb spawn above, the user's config with `rt_quality low`, FSR
native, 1920×1080, frames 150-209 captured with `OU_VK_CAPTURE_DIR`; scripts `openunderworld-work/rtflicker`): "pump" =
frame-to-frame second difference of the luma averaged over 96×96 tiles (large-area brightness swings; texture motion
averages out), RT off as the floor. Still: 0.526 → 0.041 (RT off 0.032); camera orbiting: 0.909 → 0.403 (0.366); Lara
walking: 0.716 → 0.169 (0.158). With `rt_quality high`: still 0.122 → 0.054 (0.043), orbiting 0.668 → 0.390. The
fixes: decorrelated ray noise, the loose AO-only history clip and the filtered direct-sun term above. Cost at 3840×2160:
+0.1-0.2 ms in the "scene" segment (6.85 → ~7.0 ms).

## Ambient occlusion (GL + Vulkan; `graphics.ao auto|off|cortao|rt`, `graphics.ao_quality`, `--ao`, `--ao-quality`, QUALITY > AMBIENT OCCLUSION)

Default (`auto` with the enhanced preset): **CORTAO** (Circular Occluder Ray-Traced AO, Daniel Isheden, MIT, vendored
unmodified in `third_party/cortao`, v1.0.3 @`420b168`): screen-space ray tracing against circular occluders built from
the depth / normal buffer, at full render resolution (FSR: its render resolution, never upsampled). `rt` keeps the
hardware ray-traced AO of "RT AO / GI" on Vulkan RT devices; without RT that frame (GL, no RT support, `--rt off`) it
renders CORTAO. The original preset's `auto` = off. RT sun GI is independent of the AO choice. `ao_quality` low /
medium / high / ultra = `CORTAO_SAMPLE_COUNT` 8 / 12 / 16 / 32 (16 rays, 32 rays at ultra; separate main-pass
permutations, switched live). The overlay's RT line starts with the AO actually drawn (`AO off | AO CORTAO | AO ray
traced`, `RtStatus::ao`).

| Piece | Choice (Vulkan: `VkRenderer::recordCortao`, `vk/shaders/cortao_*.comp`; shared: `render/Cortao.hpp`) |
|---|---|
| Inputs | A depth pre-pass whenever AO or RT is on (`prepassPipelines_`): the inside's opaque submeshes (alpha-tested foliage included, its alpha test as drawn) write depth and the octahedral **interpolated world normal** (RG16F, `ouOctEncode`; generic `prepass.frag`, translated programs' `OU_PREPASS` variant: their VS adds `model × normal` at location 14, the PS keeps its alpha test and writes the normal instead of the colour), facing the viewer as the face does, the derivative face normal only where a mesh has none. MSAA: the targets are multisampled, the AO reads sample 0 (the sample the depth resolve keeps). The exterior backdrop draws first with depth writes and gets no AO (the depth clear removes it). |
| Passes | CORTAO prepass (linear depth + 12-bit packed view normal, mips down to ~64 px), main pass (16×16 groups, Morton order, occluder lookup table `24x24x16x{16,32}` R16/R32_UINT 3D texture, occlusion only), filter (13-tap, symmetric, depth 512 / normal 128 sensitivity), then our temporal pass. Parameters: radius 300 units (~0.95 m), screen cap 0.2 × height, mip bias −4, slope compensation 4, backface threshold 0.5 / boost 0 (CORTAO defaults), the frame's jittered GL projection, `flipY` on Vulkan. |
| Temporal | CORTAO's seed changes every frame; `cortao_temporal.comp` reprojects through the previous frame's jittered view-projection (current view space → previous clip, composed in double), bilinear over the history taps whose view depth agrees within 3 %, history clamped to the 3×3 filtered mean ± 1.25σ, blend 0.1; reset on a camera cut (500 units), settings change or a frame without the pass. Same with and without FSR (FSR then sees a converged AO). The map: aoMap_[frame] RG16F, r = AO, g = view depth (0 = no surface). |
| Composite | `sun.glsl ouAo()`: `OuShadow.screen.w` bit 4 set and the fragment's view depth (1 / gl_FragCoord.w) within 2 % of the map's g → r, else 1 (blended, water, exterior, screen readers keep 1, no per-draw flag). Ambient / indirect light only: generic shading `0.45 × ao + 0.55 × ndl × vis`; translated programs scale g_Ambient c15, IrradianceState c70-c76 and the light-map scales c148 / c149 (ShaderTranslate `ouAoVis = ouAoBegin()`), never SunLight c212 or the light slots; unlit / emissive draws are untouched. [I] TRU's light maps are baked static light (the sun and dynamic lights are not in them). |
| Cost [O] | RX 7900 XTX / RADV, Release, l2_cliffclimb spawn, 1920×1052, 4x MSAA, `rt shadows`, medium (12 samples): the four AO passes 0.41 ms (`OU_VK_PRESENT_STATS`: "screen-space AO"); "scene" segment 2.88 → 3.43 ms with AO on (the pre-pass ran in both: RT). FSR quality (1280×701 render), 1x MSAA, RT off: 0.20 ms. Stability: frame-to-frame second difference of the luma over the bobbing yacht's bench / deck (10 frames, l2_cliffclimb spawn) 18.4 / 41.6 with AO off, 17.6 / 41.1 with CORTAO: the camera-only reprojection with depth validation adds no visible grain on moving decks (their motion is a few units per frame, inside the 3 % tolerance). |
| GL | `GlRenderer` (same shaders' logic, hook: texture unit 17 / `screen.w` bit 4; see its own notes). |

## Original shaders (`--shaders original|generic`, `graphics.original_shaders`; default original)

Materials draw with TRU's own D3D9 SM3 programs translated to GLSL (`render/ShaderTranslate`; GL compiles the GLSL,
Vulkan compiles it to SPIR-V with libshaderc at `upload()`) fed with the engine's register files (`render/OriginalShading`,
shared): frame UBO, material UBO + 16 samplers, object block (GL UBO range / Vulkan push constants). Programs that read
irradiance-volume lighting (IrradianceState c70-c76, dynamic objects) get it per mesh from the unit's light probes
(`original::IrradianceSlots`, OriginalShading.cpp `irradianceState`; SHADERS.md "IrradianceState"); materials without
composite programs keep the generic shading below.
With RT: depth pre-pass, then opaque draws use the ray-traced pixel-shader variant (water: + reflections), blended ones
the shadow-map variant. Details, survey and evidence: docs/formats/SHADERS.md.
Vulkan: one pipeline per (program, pixel-shader variant plain / shadow map / rays, blend), the ones the current RT / shadow
settings select created on worker threads before the first frame that can draw them (after upload or a settings change); all
variants' SPIR-V is compiled at upload on up to 16 threads (compiling them on first draw cost ~30 % of l4_ballcourt's
frames as materials came into view; rays only on RT-capable devices), one descriptor set per distinct (program, material,
instance textures, alpha ref), only consumed vertex attributes declared (validation-clean).

**Observed** GL vs Vulkan (`ou-imgdiff`, 1792x1008, original shaders, 2026-10-18): l4_ballcourt `player` start 0.025/255
(58.7 dB), court 0.085 (51.5 dB), l4_pool (`--cam -700,-1400,2950,90,-8`) 1.34 (40.1 dB), l3_main_bedroom ou-game start
1.56 (HUD/overlay included).

**Observed** frame times (`ou-viewer --no-vsync --no-overlay --frames 600`, Release, 1792x1008, RX 7900 XTX, l4_ballcourt
court camera): GL 2.69 ms generic → 4.32 ms original; Vulkan 1.18 → 1.97 ms (the original pixel shaders average 270
instructions vs our 20-line lambert).

Viewed: ballcourt path/court show light-mapped multi-layer terrain, sun-lit court, foliage with wind; l4_pool water uses
the original swirl shader; the l3_main_bedroom corridor is light-map + ambient only (its torch lights are not fed) and so
much darker than the generic lambert; the 060_med_natla cutscene keeps Lara/actors on generic shading.

### After geometry: the unit filter, fog, bloom, brightness (tru.exe, decoded 2026-11-06 under Wine)

- **Unit filter** [O]: every unit's render settings (Level+0x70) +0x0C point at {u32 filter DTP, f32 [U], u8 enable}
  (used when +0x08 != 0; `scene::Environment::filter`). 0x5D2310 starts it on load through 0x5C2170 (4 slots at
  0xE498D0, 0x30 bytes: start position, base / current weight, radius −1 = forever, DTP id); 0x5C78A0 adds it every frame
  (0x52C480 → device vfunc 0x5C = 0x5074E0) at weight 1 (× 0xAE3C94 = 1), and, while Lara's water look is active with a
  non-zero filter range, at 1 − w against the surface filter's w (under water: 0). Read live at the l2_junglehub start:
  slot 0 = DTP 10643, weight 1. Ours: `EffectsView::water` passes it with the water filters to `fx::System::screenFilter`.
- **Fog** [O]: 0x5074E0 sums every filter's +0x2FA4 fog block into the view (0x512D60: weight +0x224, colour +0x230,
  near +0x234, far +0x238, curve +0x23C, bytes saturating); 0x514D90 fills the weight left below 1 with the unit's fog set
  (0x5C1F50, under water its water set) and the identity curve; 0x514680 clamps far to the set's far, uploads VS c22 =
  (−n/(f−n), 1/(f−n), ., f), PS c0 = colour, and 0x514ED0 writes the curve into the attenuation LUT's fog row (R; G the
  height-fog curve). That block is the levels' haze: junglehub (0.643, 0.675, 0.706) from 0 to 56 890 with a curve
  rising to 99/255 (the unit set itself, 790k..1.1M, is invisible). Ours: `fx::FogSum` → `render::Fog`
  (`FrameOptions::fog`), used by `original::fillFrame`; both backends rewrite the LUT when the curve changes (GL the row,
  Vulkan the image staged after `upload()`'s). Test `FxReal.UnitFilterFogMatchesOriginal` (the Wine-read registers).
- **ColorDOF** [O]: 0x516E70 accumulates any queued resource's ColorDOF block only with device manager +0x182 = the
  `EnableDepthOfField` display setting and +0x181 = `EnableFullscreenEffects` (registry `Graphics\EnableDepthOfField`,
  missing = off (0x51CAA0, 0x51E120); setup dialog checkbox 0x40A, enabled only with Enable Fullscreen Effects and adapter
  caps +0x650 bit 3 (0x51EBF0); no in-game option). Off in the Wine reference; Wine with it on blurs the Natla room (door
  region gradient 2.29 -> 2.08). So the unit's own, deep / surface water, effect filters and the stream grades draw no
  ColorDOF: `fx::System::colorDofEnabled` (false). Enhanced's cutscene depth of field (`direct` span) is ours and not gated.
- **Finish / bloom** [O]: with `EnableFullscreenEffects` (device +0xFDD4 object byte 0) the unit filter's Finish block
  draws (junglehub: blur 4, amount 0.2); ours through the existing post-pass filter (`--fx on`).
- **Brightness** [O]: 0x5222D0 sets a D3D gamma ramp `(k/255)^(1 − 8(b − 0.05))`, b = registry `Brightness` / 1000 in
  [0, 0.1] (default 50 → identity). Ours `brightness` = 1 / that exponent (1 = the default).
- **Neighbour units** [O]: every frame 0x5C7CA0 blends the camera unit's look with its loaded neighbours' (stream tracker
  state 2, +6 & 8): for each of the unit's portals whose box grown by its radius (record +0x88, 2500) holds the camera's
  focus instance (camera vfunc 0x48, else Lara; its +0x20), w = (r − d) / r, d = the distance to the portal plane, or
  to the quad's nearest edge when the point projects outside the quad (two triangles on the normal's dominant plane,
  0x5C7690 / 0x4A03B0); the unit itself weighs 1. Each unit's fog set (0x5C1F50: rgb, near, far, the far plane +0x38;
  under water the water set; near ≥ far → far − 1), ambient (+0x1E4 × +0x1E8), PSSM fractions (+0x28..+0x34) and
  +0x1E0 / +0x78 / +0x7C / +0x80 [U] are summed by weight and divided by 1 + Σw; the trackers keep w / (1 + Σw) at
  +0xA4. The far plane is the view's far (view +0x3C) and the PSSM far. Read under Wine at the l4_ballcourt start
  (Lara 1445 units from the l4_trailtube portal): trackers 0.7033 / 0.2967, view far 113 569.9 (the unit's 94 817),
  fog near 9376.6, colour 63.3 / 71.7 / 78.1, g_Ambient 14.47 / 16.75 / 20.89 (/ 255); l2_junglehub start: 0.6815 /
  0.3185 (l2_cliffhall_b), far 105 585.4. Ours: `game::portalBlendWeight` / `blendUnitLook` / `unitLook` at Lara →
  `EffectsView::look` → the fog set (`fogBase`), `FrameOptions::unitLook` (both backends copy its ambient, PSSM
  fractions, far plane and fog sets into their environment, `original::applyUnitLook`) and, with the Original preset,
  the camera's far plane. Tests `Game.NeighbourUnitBlendWeights`, `GameReal.NeighbourUnitBlendMatchesOriginal`. The
  under-water far plane (+0x44) and +0x1E0 / +0x78..+0x80 are not used [U].
- **Cutscenes** [O filter fog, I which filters]: cinematics take the same fog: the unit's own filter (weight 1) and,
  while the camera has its DOF flag, globalaniminfo's DOF filter (0x4547D0) sum their fog blocks, topped up by the
  unit look's set; the camera's far plane is the look's (Original).

Compared at the original's camera (`ou-game --camera eye,target,up,fov,near` from tru.exe's view +0x38..+0x8C read under
Wine, moved into our frame by Level+0x80; openunderworld-work/postfx: camarg.sh, ourargs.py, cmp.py, `*_pair.png` = VK,
GL, original). Mean |Δ| of the 4×3 region mean colours (0–255): l2_junglehub start 15.0 → 3.2 (luma −15.0 → −0.3)
with the unit filter's fog, 3.2 with neighbour blending; l4_ballcourt start 12.5 → 7.7 (−11.7 → −4.7) → 8.8 (−6.4: the
l4_trailtube blend darkens the ambient as the original's g_Ambient, read above; the original's frame has a foreground
plant and rain haze ours lacks); l3_main_bedroom start 1.6 → 2.1 → 1.8 (+0.3; the original's corridor fire and smoke
differ). GL and Vulkan match. The junglehub sky: tru.exe draws the exterior terrain translated by eye − (the level-load spawn) (docs/formats/LEVELS.md
"Exterior terrain follows the camera", read from its matrices under Wine); ours does the same (`FrameOptions::exteriorOrigin`,
`render::followExterior`). Same-camera sky band (top 240 rows, region mean |Δ| of the 4 region means) at three Wine
cameras (start, Lara moved 600 / 780 units): 5.2 / 5.7 / 4.7 → 3.8 / 3.4 / 3.4; whole frame 2.8 / 2.9 / 2.7 → 2.3 / 2.1 / 2.2.
l5_startsnow start (2026-11-06; snowlight/ in the work dir): 53.0 VK / 48.6 GL (luma +53) → 4.2 / 4.2 (+1.7). Not the
lighting: with every PS register read under Wine (a shadow of 0x526920's SetPixelShaderConstantF) equal to ours and
the sun / ambient / light-map shares matching (each zeroed in both games), the extra light was a lightning flash
filter (rainfx event 0x30: Finish amount 1.1 with curves, ColorDOF 0.41) and rain from l3_mansion_exterior_afterburn's
unit script, which ran at every game start (LEVELS.md "Unit script"); and the sun cookie's projection origin
(SHADERS.md c176). l4_ballcourt 8.2 / 8.3 → 8.0 / 8.0, l2_junglehub 3.2 / 2.5 → 2.7 / 2.7 (the flashes made the VK
frame brighter), l3_main_bedroom 1.7 / 1.6 → 1.7 / 1.5.

### Instance opacity (`FrameOptions::meshOpacity`, GL + Vulkan)

Fading instances (class-7 instance fades, docs/formats/EFFECTS.md "Instance fades") pass `{mesh index, opacity}`; as
tru.exe's translucent pass (0x5066A0) their submeshes all draw after the opaque ones, back to front, without depth
writes (`drawOrder` with per-mesh opacity); opaque materials switch to alpha blending (`drawBlend`, mode 4) with
alpha = opacity, others keep their blend with alpha × opacity; opacity 0 is not drawn. Translated shaders read it from
the object block (`ObjectBlock::opacity` after the alpha test; material flag value 8 = opaque material), the generic
shaders from `uFade` (GL) / the scene push constant (Vulkan). Shadow casting, RT instances and FSR masks ignore it.

### Planar reflection (GL + Vulkan, Original shaders; `original::reflection`)

tru.exe renders a planar reflection for drawables whose material samples the global class-5 texture (the l1_seatop /
l2_cliffclimb sea): 0x5C5B80 registers the plane (0x5C5890, one plane per frame, "Multiple reflection planes visible at
once!"), 0x5CE800 renders the scene from the camera mirrored in it (0x5C5740) into a half-size target (0x5CAE70,
vfunc 0xCC(50, 50, 25)), bound as class 5, and puts the lookup into PS c132–c134 (InstanceParams 0–2: q = R.x c132 +
R.y c133 + R.z c134 of the reflected eye ray, uv = q.xy / q.z) [O: decomp]. Ours: the plane is the mean world z of the
reflecting submeshes of the nearest drawn reflecting mesh (`reflectionPlaneZ`); the mirrored camera gets an oblique near
plane on the water (`Camera::clipPlane`, Lengyel) so nothing under it reflects; the pass draws the scene without the
water / screen-reading / reflecting draws and without portal clips into a half-size target (Vulkan: at the scene's MSAA
count, resolved; its own frame block per frame in flight) before the main pass; reflecting draws get the rows in
`ObjectBlock::inst` (GL: a second half of the object buffer). Viewed (2026-10-29): the ch2 start's cliffs reflect in
the sea in GL Original and Vulkan Original / Enhanced.

The same pass draws a cutscene's mirror or monitor (`FrameOptions::monitorView`, tru.exe's MonitorDrawable 0x6D1C70;
docs/formats/CINEMATICS.md "Mirrors and monitors") when a submesh whose instance texture is `kMonitorViewTexture` is drawn:
Mirror = the camera reflected in the glass plane (`original::monitorReflection`, clip plane on the glass, the eye-ray rows
as above, PS c137 (opacity, normal) / c138 (point, 0) in `ObjectBlock::waves` for the draws whose material block has flag 32);
Camera = the scene from a unit camera record (the yacht laptop). The view has its own target, 75 % of the screen as
tru.exe's (GL `Targets::monitor`, Vulkan `monColor_`); GL copies a camera view upright into `Targets::monitorView` (its
screen's uvs read top row first). It is a second pass after the water's in the same frame (the yacht cutscenes show the
sea and the laptop together).

Sea waves (VS InstanceParams 3–6 = c60–c63, `ObjectBlock::waves`): tru.exe's water volume hook 0x69DFB0 sets the
sea program's x / y wave numbers, phases (speed × game seconds mod 200π) and heights each frame; the program lowers each
vertex by Σ height (1 − sin(kx x + ky y + phase)) (GAMEPLAY.md "Water"; the l2 sea program reduces a = kx x + ky y + phase
to u = fract(a / 2π + 0.25) · 2π − π = a − π/2 and evaluates cos u − 1 by its Taylor polynomial, i.e. sin a − 1; ours used
cos until 0.49.1, so the Original sea and the gameplay waves the yacht floats on were a quarter wave apart). The game passes them per water volume
(`WaterVolume::waves`, `game::waveRegisters` on the sim clock) and `original::fillWaves` gives them to every draw whose
bounds centre lies in the volume (only the sea programs read c60–c63). The reflection plane stays at the sea mesh
(0x5C5B80 takes the drawable's plane, not the waves). Read in tru.exe under Wine at l2_cliffclimb (2026-10-29): water
component +0x7C = 0xF, +0xC8 = 250, c60 (1, 5, −14, −16)·10⁻⁴, c61 (3, 0, −14, 2)·10⁻⁴, c63 (100, 75, 50, 25), c62 =
(0.7, 1, 0.7, 0.3) × the 0xED00C8 clock. Viewed GL / Vulkan Original next to the original at the yacht's bow
(openunderworld-work screens/chapters/side_ch2_waves.png): the water sits below the deck rim in all three; the ch1
start deck is dry too.

## Water (Enhanced, GL + Vulkan; `graphics.water`, `--water original|enhanced`)

Original (`water = 0`) draws water-surface meshes with TRU's own translated shaders, as before.
Enhanced (`water = 1`, the enhanced-preset default) replaces them with our own water shading
(`src/render/shaders/water.{vert,frag}`, shared by both backends; `src/render/Water.{hpp,cpp}`).
Water surfaces are meshes whose object name contains `watersurface` [I], e.g.
`ca_goo_pool_watersurface` in l4_pool (`render::isWaterSurface`), and TRU's planar-reflection water: the submeshes
with `original::reflectionSamplers` of a mesh whose reflection plane lies in a water volume (`render::reflectsWater`;
l2_cliffclimb's sea is such a submesh of one terrain mesh). `water.vert` lowers those by the sea's waves exactly as
their original vertex shader (`render::waterWaves`, columns c60-c63), so the yacht deck stays above the drawn sea.
It first clamps the mesh to its rest height (`render::waterRestZ`: the most common mesh-local z of the reflective
submeshes' vertices; a push constant / uniform per draw), with the clamped vertices' normals straight up: TRU's
l2_cliffclimb sea (z 108) curls up into a rim to z 5062 from ~98 000 units out, which under the Enhanced shading stood
over the horizon as a flat fog-coloured band in front of the sky dome's islands. Flat seas are unchanged.

Technique (`water.frag` header lists the sources; credits in docs/RESEARCH.md §8.8). Lengths in metres × `kM` = 290
TRU units (Lara ≈ 1.75 m ≈ 512 units). Shaded in linear light (the gamma scene copy goes to linear and back).
- Base: smallcableboi's Godot shader "Realistic Water with Traced and Simple Reflection and Refraction V2" (CC0),
  translated: Schlick Fresnel (IOR 1.0 / 1.33, F0 0.02), two scrolling normal + height layers (its noise textures; here
  procedural 4-octave value-noise fbm, 2 m and 1.4 m features, 0.2 m/s, crossing), absorption
  `pow(absorption colour, metres)` along the refracted path, refraction Traced with Simple fallback, traced SSR with
  a screen-edge fade, edge foam where the edge noise exceeds depth / edge size, Snell's window from below.
  Fixed: the Fresnel took `cos()` of a dot product and divided by it; the march loops shadowed `lastdepth1` (never
  updated) and read an uninitialised depth; refraction was not bounded by the screen; 512 fixed steps.
- Improved: both marches (`ouTrace`) are 14 quadratic steps + 5 binary refinements, bounded by the screen, and fail
  when the crossing lies far behind the surface found (a foreground object in front of the ray); a traced refraction
  that fails, leaves the screen or lands above the water falls back to Simple (normal offset × (bed − surface) /
  bed distance; straight through when that lands on the shore). Absorption and in-scattering follow the unit's own
  water (`scene::Environment::waterPass`, tru.exe's under-water pass material, handed over every frame, not only under
  water): extinction per unit `(1 − 0.85 × surface colour) × 30 / full-fog distance` (Coastal Thailand: red 1/e at
  ~13 m, green ~23 m, the reef ~10 m down shows through a light teal; the North Sea ~5 m), in-scatter of the deep
  colour (one colour, not keyed on the depth buffer, so a shark or hull nearer than the bed is no flat pale cutout),
  and downwelling: what is seen under the surface also dims by its
  depth below it, so submerged hulls and rocks darken as in the original (units without the material use
  l2_cliffclimb's look); octaves finer than ~4 pixels fade to their mean and all slopes fade with
  distance (60 m), the GGX glint widening instead (α 0.04 → 0.10); sun glint occluded screen-space and nearby lamps
  glint (water detail); soft waterline (the bed shows through the last 6 units); lacy foam (edge noise squared).
  Foam, the reflection fade and the soft waterline only act at contact lines: the bed's screen-derivative slope
  gives the horizontal distance to the contact (depth / slope), and flat surfaces just under the water (a hull
  bottom, a shark, Lara's body) or object outlines over a deeper bed count as a metre deeper, so they keep the
  normal reflection instead of showing as pale cutouts.
  From below (camera submerged): abyssal-garden's `W_SURF` `fs` literally (MIT, Noniv; RESEARCH §8.11), in ag space
  (`shaders/uw_medium.glsl`): slope s = the `uAgWater` slopes (ba) at wp.xz / 13 + wp.zx / 4.7 + .2 (× .7) + wp.xz / 37
  + .6 (× .8), × ss(260 m, 60 m, d); n = normalize(−.8 s.x, −1, −.8 s.y) (facing down); Snell's window k = 1 − 1.769
  (1 − ci²), win = ss(0, .22, k); sky = (.30, .78, 1) × 1.3 × clamp(1 + 3.8 (.6 s.x − .8 s.y), .25, 3) + (1, .95, .85)
  × (pow(sd, 60) × 1.3 + pow(sd, 500) × 12), × (1 − fr), fr = (1 − √k)⁵, sd = the refracted ray · the sun; outside the
  window the reflection fogIn(wp, R, 300 m) × 1.15. Only the demo's slope bends it (1:1: our FFT / afl / Godot /
  wave-field normals do not; the mesh keeps their displacement), no shadow on the glint (none in the demo). Ours (the
  demo has nothing above its surface): inside the window what stands above the water (the
  yacht hull, the shore, Lara) replaces the demo's sky term: the refracted ray traced through the opaque scene (14
  quadratic steps + 5 refinements, 60 m, hits above the surface only), else the scene at the slope-offset pixel (uv +
  .03 s) within 100 m; faded in at the screen border and from 60 m; same (1 − fr), glint on top, misses keep the demo's
  sky (debug view 2: green = traced). Sun: the demo has one `g.sun` for both the glint (sd, the
  ray in the air) and fogIn; here fogIn takes `agSun` (the level sun refracted, as everywhere under water) and the glint
  `agSunAir` (the same sun unrefracted, its air side), so the disc sits where agSun points from under water; no level
  sun: the demo's SUN for both. The demo's `fog(c, wp)` is the post pass's (`ouUwFog`, below: rays through the surface
  fog up to it), so the far surface fades into the fog at 185–230 m. Outside the window (k ≤ 0) the surface shows the
  total internal reflection of the water below (ours). The demo itself renders it black (measured in the live demo,
  Chrome WebGPU, this RADV box: its sky term is NaN/Inf wherever k < 0, `mix(refl, sky, 0)` keeps the NaN and `fin()`
  clamps it to 0), which was copied until 0.49.1 and read as a black ceiling over every under-water view (user report,
  l2_cliffclimb; not ray tracing: the from-below branch has no RT path, RT on and off rendered the same black). Real
  water mirrors itself there, so the reflected ray R carries the medium: the demo's own refl, fogIn(wp, R, 300 m) ×
  1.15, and with the post's medium on the scene where R meets it on screen (the same 14 + 5 step march, 60 m, hits more
  than 0.5 m under the surface), TRU's colour through `agUnpost` and `agRelight` (normal from the hit's depth
  neighbours, the caustics' mean), × e^(−sg L) + fogIn over its length L, faded in at the screen border and from 40 m.
  Across Snell's angle c = mix(refl, sky + refl × fr, win): the reflection at k ≤ 0, sky × (1 − fr) + reflection × fr
  inside the window, continuous at k = 0 (fr = 1, win = 0), no dark ring. The post fogs eye → wp over it like the
  window, so far away it meets the 240 m background without a horizon. All of it is
  HDR (sky 0.4–3.9, glint ~13) and the scene target is 8-bit with `graphics.hdr` off: written as c / (1 + c)
  (`agSurfEncode`), decoded by the post for rays leaving through the surface (before: clipped at 1, the bright gaps
  turned white). TRU's colours traced inside the window go through `agUnpost` (below) first. Vulkan draws the surface
  with culling off (the translated screen-reader draws before it used to leave back-face culling set, and the sea was
  missing when seen from below).
- Open seas (meshes with TRU's sea waves bound, `vSea`; l2_cliffclimb, l1 seas, Thailand): the FFT ocean below
  (default); with `--ocean procedural` afl_ext's "Very fast procedural ocean" (MIT) wave function instead: sums of
  `exp(sin − 1)` directional waves, each warping the next by its derivative (drag 0.38), 1 afl unit = 1 m. Fragment
  normals by differences of 36 / 24 / 12 iterations (< 25 m, < 80 m, beyond), the step at least a pixel, smoothed
  toward flat with distance as afl does. Either way: afl's height-proportional subsurface term brightens crests; its
  sharp sun disc (pow 720 × 210) in the reflection; the miss sky brightens toward the horizon as afl's (fog colour ×
  (0.6 + 0.6 (1 − up)³)). Look cues from Shadertoy "Seascape" (TDM, CC BY-NC-SA; no code used). Pools and still water
  keep only the calmer Godot layers.
- FFT ocean (`graphics.ocean` `fft` | `procedural`, `--ocean`, WATER & SKY > OCEAN WAVES; live; `render/Ocean.{hpp,cpp}`,
  `shaders/ocean.comp`; after NeuralSpecOcean, MIT, RESEARCH §8.8): Tessendorf's spectral ocean in three cascades,
  NeuralSpecOcean's set — swell 240 m tile (its 'long' Mitsuyasu-spread wind spectrum, wind 16 m/s, seed 84),
  gravity 28 m (its 'short', wind 11, seed 601), chop 11.3 m (its Mitsuyasu–Donelan–Banner 'chop' spectrum, wind
  12.5, seed 1907, calibrated to RMS slope 0.205); same seeded LCG + Box–Muller draws, geometry-spacing filter,
  amplitude 0.64 and choppiness min(2.24, 0.80 / (A · Parseval 3.15 σ bound)) (its `syncBound`; l1_seatop: 2.24,
  height RMS 0.47 m swell / 0.026 m gravity); the chop band (slopes only there) here also gets choppiness 0.5 [I] so
  its crests sharpen and fold into whitecap flecks. The spectra h0 are
  built once on the CPU (both grids); every frame with a waved volume the GPU (Vulkan compute, GL 4.3 compute: one
  shared `ocean.comp`) evolves h(k, t) = h0 e^{iωt} + conj(h0(−k)) e^{−iωt} with the gravity–capillary dispersion
  ω² = (g k + σ/ρ k³) tanh(k · 100 m) quantised to multiples of 2π / 512 s (game time `FrameOptions::time` wraps
  exactly: the same time is the same sea), packs the 8 real fields two per complex value, runs radix-2 Stockham inverse
  DFTs over rows then columns (shared memory, one workgroup per line) and assembles into one RGBA16F array texture
  `uOcean` (per cascade: (Dx, Dy, h, ∂Dx/∂y), (∂h/∂x, ∂h/∂y, ∂Dx/∂x, ∂Dy/∂y), (foam, J); metres). Grid 128² with
  water detail high (mip 0), 64² on standard (mip 1, also doubled bilinearly into mip 0); then every mip below the
  grid's is the 2×2 mean of the one above (8 levels, 128² … 1²; passes Up / Mip of the same shader). `waves.glsl`
  samples it for all three users: `water.vert` adds the swell + gravity height (vertical only, lowered by half its RMS,
  still clamped to the rest plane) and the caustics read the grid's own level; `water.frag` builds the normal of the
  choppy surface x + D(x) from the summed slopes and displacement gradients (tangents (1 + Jxx, Jxy, ∂h/∂x),
  (Jxy, 1 + Jyy, ∂h/∂y)), every lookup filtered through the mips by the pixel's world-space derivatives
  (`textureGrad`, anisotropic sampler capped at 8×, `ocean::kMaxAniso`), plus the chop tile again 31° rotated and 1.618× larger
  against tiling and NeuralSpecOcean's finer copies of it (Offshore.js bands 3 and 4: 3.42 / 5.53 m and 1.04 / 1.68 m,
  rotated −23° / 49° / 31° / −61°, weights 0.53 / 0.48 / 0.42 / 0.42 of the 11.3 m tile, faded out from 4 to 16 of
  their texels per anisotropically filtered pixel as its bands are); the Godot layers and afl's waves are off on such
  seas. In 0.40.0 each cascade faded out from 1 to 4 texels per pixel along the pixel's longest axis and nothing
  was finer than the 11.3 m tile's texels (8.8 cm at 128², 17.7 cm at 64²), magnified 5–35× near the camera at
  1080p: the near sea showed bilinear blobs and the mid distance (grazing, where that axis is ~20× the other) went
  smooth from ~25 m (chop) and ~40 m (gravity). Whitecaps: the Jacobian J = (1 + Jxx)(1 + Jyy) − Jxy² of each cascade
  feeds a persisted foam (source max(0, 0.92 − J) × 4.8 gated to crests, decay e^(−dt/3 s): NeuralSpecOcean's
  FoamField / `evalOffshoreFoamCell`; a time step back, a jump over 1 s or a grid change restarts it, a repeated time
  holds it); the foam layers (foam, J) read through a cubic B-spline where magnified. Drawn: a density = max(instant
  fold of the summed surface smoothstep(0.9, 0.5, J), 0.7 × persisted foam), broken up by the fine folds of the chop
  tile and its 3.42 / 1.04 m copies (compression (0.9 − min J) / 0.3), foam where that pattern beats 1 − density
  (plus a fill at the freshest cores and the edge noise fraying the outline), cut at a pixel-wide edge (fwidth),
  thickening inward from a 35 % rim, lit by ambient + sun on the wave normal (× sun visibility) at albedo 0.7–0.95,
  aged foam at 55 % opacity [I thresholds]. In 0.40.0 the whitecaps were smoothstep(0.2, 0.7, density × (0.4 + 1.2 ×
  edge noise)) mixed toward flat `light` × 0.9: the instant fold term fired over metre-wide areas of the summed J and
  drew them as solid soft plates (debug capture, l1_seatop swimming view, 2 s: whitecap mask > 0.2 on 9.6 % of the
  sea; now 1.8 %, 0.4 % after 15 s; the persisted foam alone stays below 0.5 almost everywhere). Caustics follow the
  same surface:
  `ouCausticSlope` adds the cascades' slopes (weights 0.3 swell / 1 gravity / 0.75 chop [I]), `ouCausticHessian`
  differentiates each cascade over at least one of its texels (linear filtering would give flat cells otherwise).
  Visual only: gameplay (buoyancy, the yacht, swimming) keeps tru.exe's c60–c63 waves (`game::waveRegisters`); no CPU
  code samples the drawn sea. The yachts float on those waves (GAMEPLAY.md "Floating objects"), so their hulls meet
  the drawn surface, which is centred on them, as in the original [renders of the floating yacht not yet checked].
  A driver that cannot build `ocean.comp` keeps afl's waves (`WaterBlock::ocean[0].x` 0).
  Bindings: `uOcean` water set 0 binding 4 / post set 1 binding 5 (Vulkan, GENERAL layout), texture unit 12 (GL).
  Log line `ou: FFT ocean: N^2 grid, ...` on the first sea frame and every grid change. [I]: the tuned weights, fades,
  foam gate, depth 100 m and loop length.
  Measured (2026-11-08, Release, Vulkan, 1280x720, `--rt off`, `OU_VK_PRESENT_STATS=1`, l1_seatop yacht view, 238
  frames): the four ocean dispatches 0.02 ms (grid 128²), the water pass 0.09 ms with the FFT vs 0.14 ms with afl's
  waves (36-iteration loops replaced by 9-12 texture fetches). With the mips, the fine copies and the anisotropic
  filtering (1920x1080, `--rt off`, l1_seatop swimming at -15000,-3775 looking out to sea, 398 frames): the water
  pass with the ocean dispatches 0.36 → 0.61 ms (8× anisotropy; without the whitecap pattern 0.56, no anisotropy 0.46, 16× 0.64).
- Vertex displacement (`water.vert`): the original sea waves (`render::waterWaves`, which the gameplay surface
  follows), then the Godot height layers (± 0.06 m; not on FFT seas) and on seas the FFT ocean's swell + gravity
  height (above, zero-mean: the gameplay surface is this one and tru.exe's sea mean is its waves' alone, OU-WAT-006) or
  afl's waves (12 iterations, 0.45 m) centred on that
  surface but clamped to the rest plane — the original's own crest bound — so shores and decks never sit under the
  drawn sea's crests; then the wave field's height (`ouBaseHeight` + `ouFieldHeight`, shaders/water_surface.glsl). TRU's meshes are
  coarse (l1_seatop's sea: a regular grid of ~3.5 m quads [measured: triangle-ID debug view over a 1 m grid]), so
  inside the wave field's window the surface is tessellated ("Interactive waves" below, "Geometry"); elsewhere the
  mesh's own vertices are displaced and the relief is the per-pixel normals'.
- Interactive waves (ours, "Interactive waves" below): the field's slopes bend the normals at full weight, its height
  displaces real geometry (tessellated) and lights crests through (seas), crests catch light / troughs darken in proportion to the
  curvature, its whitewater foams (collapsing craters, breaking crests, drops falling back, strokes) and its caustics light the
  bed. Every effect reads the summed surface through `shaders/water_surface.glsl`.
- Splash fluid (ours; "Splash fluid" below): the game's splash bursts are particles of a small GPU fluid, drawn as
  refracting liquid by the screen-space fluid passes; particles falling back kick the interactive waves.
- Underwater: the original's under-water look ("Under water" below) in both qualities.
- Caustics (ours, Enhanced only; tru.exe draws none [O: no caustic pass or texture; its UnderWaterRayDrawable is
  the full-screen pass, the light rays and the flashlight beam, 0x6D8C20; the original captures show none]):
  physically formed caustics (`agCausLod`, shaders/uw_medium.glsl, on the g channel of the animated water texture
  `uAgWater`, "Under water" below): sunlight refracted by a wavy surface and forward-mapped onto a plane 4 m below it
  (Evan Wallace's caustic mesh, `shaders/uw_caustics.vert`): a 256² grid over one 6.6 m tile (+ a 32-cell border: the
  surface is periodic, so the border delivers the wrapped contributions) is displaced by 4 m · (1 − 1/1.333) · ∇h and
  each triangle adds source area ÷ landed area into g (blend ONE + ONE, colour mask G; gain capped at 64 at folds).
  Light is conserved: g's mean is 1 (measured 0.990–0.993 on the GPU, the cap and fp16 lose < 1 %), bright filaments
  over cells at ~0.3–0.5× (median 0.54, 45 % of texels < 0.5). h = 32 travelling waves on the tile's integer wave
  vectors (wavelengths 0.26–1.09 m, slope amplitude ~ k^−1.6, rms slope 0.12, deep-water dispersion ω = √(g k));
  `agCausSlope` is the splat's only height source. Sampled projected along the refracted sun (`cuv`), three taps 6 /
  4 mm apart (dispersion fringe), explicit levels from the pixel footprint; with the depth h under the surface the
  contrast ramps up from 0 to full by 3 m, the pattern blurs an extra level per doubling of h past 2 m (the sun's disc)
  and fades to the mean between 10 and 35 m, and to the mean 35–100 m from the eye; scaled by `kAgCausMean` = 3.3 (the
  old texture's near-surface mean that the W_SOLID balance was tuned at), applied by the W_SOLID light (`agRelight`).
  Under water: the post pass (`ouUwFog`). From above: `water.frag` relights the refracted bed sample (at `ruv`, ag y =
  its depth under this pixel's surface) before `ouAbsorb`, only with a level sun; Vulkan binds the sun shadow set as
  the water layout's set 1. GPU cost of the splat: ~0.07 ms (GL timer query, RX 7900 XTX). History: our
  refraction-Hessian caustics (a fine crumpled-foil network of constant scale over every submerged face) gave way on
  2026-11-15 to abyssal-garden's texture caustics (`caus()` in r, ×5 pow 2.3 clamped at 4, 0.33 far away), which left
  ~57 % of a lit floor on a flat white plateau with dark blobs (user report: "weird, not natural"); those gave way to
  the mesh above (`agCaus` / `agCaus2` deleted; r is now read only by the sun shafts' pattern).
- Debug views (`--water-debug`): 1 normals, 2 refraction (green traced / magenta simple, bluer with path length),
  3 SSR hit vs sky, 4 sun glint (blue = occluded), 5 Fresnel, 6 the interactive wave field (red height ±15 cm,
  green / blue slope × 2).

Data flow: `game::WaterSim` (docs/GAMEPLAY.md "Water") produces the wave field's inputs (window, wall mask, kicks,
pressure bodies), the splash bursts and the water volumes; ou-game fills `FrameOptions::{waterField, waterVolumes,
fluidBursts}` every frame. `render::WaterBlock` (UBO: camera, inverse view-projection, sun, ambient, fog, wave
field transform) feeds the water, splash fluid and post shaders.

Backend plumbing: GL blits the scene colour/depth into `opaqueColor/opaqueDepth` after the scene
pass (MSAA resolve included), then draws water + splashes into the same framebuffer. Vulkan
splits dynamic rendering into two passes: pass 1 ends with a colour resolve and, with MSAA, a
`SAMPLE_ZERO` depth resolve; without MSAA the depth is copied. Descriptors: water set 0 =
UBO + 3 textures, post set 1 = UBO + depth. The wave field's texture (`uRipples`) is written on the GPU each frame
("Interactive waves").

Measured (2026-10-30, ou-game Debug build, Vulkan, 1920x1080, `--preset enhanced`, `OU_VK_PRESENT_STATS=1`, GPU
"scene" segment incl. the water pass, 370 frames): l2_cliffclimb by the yacht looking down at the sea (water ~80 % of
the screen) `--water original` 10.06 ms, Enhanced 10.73 ms (+0.67 ms); the horizon view 9.58 → 9.81 ms. Viewed
screenshots (GL and Vulkan alike, openunderworld-work/screens/godotwater): ch2 yacht — clear teal water over the
visible reef, afl wave streaks and glints, Lara's wake rings, the hull refracted below the waterline; horizon — waves
fading into the scene fog; l4_pool — Lara treading with rings, refracted pillars, thin edge-foam lines on the rocks;
under the pool — Snell's window showing the cave above, blue total internal reflection around it. l4_pool has no
wadeable shallows at the spawns tried (Lara treads everywhere).

Limits [I]: SSR misses off-screen geometry (fog fallback; Vulkan RT reflections trace it, "Ray tracing"), the wave field covers a 40 m window
around Lara (absorbed and faded out at its edge), shore walls are sampled once per cell from the collision at the
volume's rest surface (a sea's waves move the real shoreline), no water flow/buoyancy, no waves in
ou-viewer (it has no simulation).

### Interactive waves

Enhanced water's waves around Lara: `render/WaterField.{hpp,cpp}`, `shaders/water_field.comp` (both backends, after
the FFT ocean each frame), inputs from `game::WaterSim` (docs/GAMEPLAY.md "Water"). Ours, written from the papers
(docs/RESEARCH.md "Interactive waves").

- Method: Tessendorf's eWave (2014). The state is the surface height h and vertical velocity v on 512² cells of
  7.8 cm (a 40 m window that scrolls with Lara in whole 2-cell steps). Each frame h + i v goes through one complex
  FFT, every wave number k advances by the exact solution of its damped oscillator with the gravity-capillary
  dispersion relation of finite depth, ω² = (g k + σ/ρ k³) tanh(k d) (the FFT ocean's constants; d = the water
  volume's depth, uniform over the window), and comes back. Exact per mode, so it is stable for any frame time and
  every wavelength runs at its own speed: a splash spreads as the Cauchy–Poisson ring train (long waves leading, ever
  shorter rings behind), a moving body trails a Kelvin wake whose arms narrow at high Froude numbers, shallow water
  slows long waves to √(g d). iWave (Tessendorf 2004) approximates the same operator with a truncated convolution
  kernel (wrong long-wave speeds at a usable radius, ~170 taps a cell); Jeschke & Wojtan's dispersive shallow-water
  split (2023) and Water Surface Wavelets (2018) also carry currents and per-cell depth, at several times the cost and
  complexity; eWave is exact for the linear surface waves we draw at ~0.07 ms.
- Seven compute dispatches a frame (`waterfield::Pass`): prep (16² tiles: scroll the state, add the frame's kicks
  culled per tile, subtract the bodies' dips), forward FFT rows / columns (radix-2 Stockham, one workgroup of 256 per
  512-point line in shared memory), propagate (each ±k pair: unpack the two real fields, rotate by ω dt, damp, drop
  the mean), inverse FFT rows / columns, finalize (walls, sponge, rough-sea damping, steepness limit, whitewater;
  write the state (h, v, w per cell; prep hands finalize the scrolled whitewater in the spare 4th slot) and
  `uRipples`).
- Bodies as moving equilibria: a floating body's surface pressure p holds the water at h = −p/(ρg) (at every k, so in
  any depth). The waves are u = h − dip(bodies): a body that moves shifts its dip, the water oscillates toward the new
  equilibrium and radiates. Slow wading bodies' cores (and static walls: game::WaveWindow's mask) zero u: reflection;
  a swimmer floats (she heaves with the surface: no core).
- Impacts (docs/GAMEPLAY.md "Water"): a crater kick, a zero-volume Mexican hat (the hole holds the water the impactor
  pushed aside, the rim the same volume) pushed in over 0.08 s; the field alone collapses it, throws the rebound crest
  and radiates the rings. Measured (GPU readback of the state; Lara's 13 m/s plunge into l2_cliffclimb's sea and her
  10 m/s plunge into l4_pool, which pull the same crater): crater 48–54 cm deep, ~0.55 m wide at half depth, 0.07 s
  after the impact; rebound crest at the centre +23 cm (sea) / +13.5 cm (pool) 0.27–0.33 s after; rings within the
  first second 0.5–1.5 m out −10 / +6 cm, still 3–6 cm at 1–3 m after 1 s. The drawn geometry follows the field
  (debug readback of the tessellated vertices' field displacement against the per-pixel field: ratio 1.08–1.16, the
  difference the 8-bit encoding and the splash particles over it). Through 0.50.0 an impact was a pressure body held
  open 0.15 s and released on a ramp over 0.12–0.34 s: the surface lagged the pressure, the ramp returned none of the
  crater's energy, and the swimmer's reflecting core pinned the crater's centre (u = 0 there: the rebound never rose,
  the core deleted the displaced water); with the slope limit on troughs as well, a kicked crater lost its rebound
  (14 → 2.5 cm in the linear model). Readback then: an 87 cm pit pinned to the dip, no rebound (the centre stayed at
  the swimmer's −7 cm), rings 2–4 cm in the first second; the pit drawn under a solid white disk (whitewater inside any
  dip deeper than 0.25–0.5 m) for its 0.3 s.
- Damping (amplitude rates): 0.08/s + 2·3×10⁻⁴ m²/s·k² (short ripples die first, as surface films make them) + 6/s at
  the grid scale (k⁸); an absorbing sponge over the window's outer 32 cells (up to 8/s); where the FFT ocean is steep,
  up to 0.25/s more (its mean square slope s²: 0.25/s × s²/(s² + 0.01); short waves riding a rough sea break up); a
  slope limit of 0.577, Stokes' limiting wave (a 120° crest: a steeper crest breaks and loses the excess), so no input
  makes the field explode, applied to crests (u > 0) only — a trough or a crater wall steeper than 30° just falls back
  under gravity, the collapse and rebound the field computes — and to the drawn surface's slope (u + the dips: while a
  body's dip forms, u carries the displaced water as a bump right under it, which must radiate, not break); the dips
  themselves are not limited. Its waves use the ocean's
  gravity and dispersion and add to its surface as a perturbation. (Until 2026-11-15: 0.3/s, 1/s and a 0.35 limit,
  which clipped a splash's crater to half its depth on the frame it was made and damped its rings away within ~2 s
  and ~1 m: the user saw the particles splash on a water body that did not react.)
- Whitewater (state w, uRipples alpha): the foam the waves make, 0..1, e-folding over 1.5 s [I]: made where a crest
  breaks (3 × the share the slope limit takes), where the water moves vertically faster than 1–2 m/s (a
  collapsing crater's surge) and by sharp kicks (narrower than 3 cells: drops falling back, strokes; 8 cm of summed
  crater depth makes a cell white; an impactor's broad crater and a body's bob do not churn: the open crater stays
  clear water). It scrolls with the window and stays where it formed.
- Inputs: kicks in the C3 layout (`uint count; uint pad[3]; vec4 kicks[4096]`, k = world x, y, centre displacement
  in TRU units (negative pushes down), sigma), one CPU-filled buffer per frame plus one optional external GPU buffer
  of the same layout (`setExternalWaveKicks` in each renderer; the field resets its count after consuming it), the
  bodies (≤ 64) and the 256² wall mask.
- Output (`shaders/water_surface.glsl` contract C1): `uRipples`, rgba16f, h (TRU units above the rest surface, dips
  included), dh/dx, dh/dy, whitewater (0..1); `WaterBlock::ripple` = window corner, cell size, rest surface z;
  `rippleInfo` = (512, 1 while the field runs). Contract C2: `ouSurfaceHeight(p)` / `ouSurfaceSlope(p)` sum tru.exe's
  sea waves, the FFT ocean (or afl's waves / Godot's layers) and the field; water.vert / water.tese displace with the
  same `ouBaseHeight` + `ouFieldHeight`, water.frag reads `ouFieldSample` (its FFT normals stay the filtered
  `ouOceanSurface`).
- Geometry (`shaders/water.tesc` / `water.tese`; GL 4.0 / Vulkan `tessellationShader`, else per vertex): water
  meshes whose bounding sphere reaches into the window (`waterfield::touches`) draw as patches of 3 control points,
  subdivided until an edge is 1.5 field cells (11.7 cm) near the camera or 12 pixels farther away (fractional odd
  spacing, ≤ 63 per edge), fading to the mesh's own edges over the window's outer 2–10 %; the 12-pixel rule alone
  bounds the far cost (through 0.50.0 the subdivision also faded out from 12 to 20 m, flattening a crater's rings 2–3 m
  past Lara when the camera was 13 m off); triangles outside the view (with a 4 m margin for the
  displacement) are dropped. Every generated vertex is displaced as water.vert displaces the mesh's own, so the crater,
  its rebound, the ring trains and the wakes stand in the geometry (silhouettes, depth against the bed, refraction /
  reflection rays from the displaced surface), and inside the window the FFT ocean's swell gets the same detail. An
  edge's level depends only on its two end points (symmetric), and the position math is `precise`, so the triangles
  sharing an edge split it identically: no cracks. `OU_WATER_NO_TESS=1` draws per vertex, for comparisons.
- Shading (water.frag): the field's slope adds to the other waves' at full weight (heights add, so slopes do; until
  2026-11-15 it was compressed by 1.2 / (1 + 4 |slope|)), faded out where a pixel spans 1.5–6 field cells (the
  texture has no mips); the RT reflection lobe widens only with the filtered waves' slope (the field is resolved, not
  roughness); on seas its height joins the crest height of afl's subsurface term (thin crests lit through); its
  whitewater is a lace that fills in as the density rises (white where the edge noise beats 1 − density); its
  caustics (`ouFieldCaustic`) multiply the bed's caustic light from above (water.frag) and from below (underwater.glsl
  `ouUwFog`): for its small slopes the refracted sun lands displaced by D (1 − 1/n) ∇h, so the light changes by
  1 / |1 + D (1 − 1/n) ∇²h| (capped at 4 at the folds), read where the refracted sun ray through the bed point crossed
  the surface, faded from 10 to 35 m deep and by the bed pixel's footprint. Debug view 6 (`--water-debug 6`) shows
  the field: red its height (±15 cm), green / blue its slope (×2). The slick: where the field has waves (its RMS slope
  over ~half a metre, 1 at 0.04) or whitewater, the short wind chop is damped by up to 85 % (`ouFieldSlick`; the FFT
  ocean's fine copies fully, the 11.3 m tile and its rotated copy by 70 % of that, Godot's layers and afl's waves
  fully) — a splash's and a stroke's turbulence smooths the chop as behind a boat or a swimmer (a whale's
  "footprint") — so the rings and wakes read on a rough sea instead of drowning in its finer slopes.
- Cost (1920×1080, RX 7900 XTX / RADV, `OU_VK_PRESENT_STATS=1`, which also brackets the field): 0.069–0.077 ms a
  frame on Vulkan (l4_pool, l1_seatop, l2_cliffclimb), 0.09–0.10 ms on GL (`GL_TIME_ELAPSED`). The tessellated surface
  adds 0.36–0.39 ms on Vulkan (the water pass segment) and 0.23–0.33 ms on GL (`water surface`) at l2_cliffclimb's sea
  entry, against `OU_WATER_NO_TESS=1`; the slick costs nothing measurable.
- Original water runs none of it (`waterfield::wanted`).

### Splash fluid

Enhanced water's splashes: the game's splash bursts (`game::SplashBurst`, docs/GAMEPLAY.md "Water": crowns, Worthington
jets, spray) become particles of a small GPU fluid near the camera, drawn as liquid by screen-space fluid rendering.
`render/Fluid.{hpp,cpp}` (constants, GPU structs, ring slots, fixed-step clock), `shaders/fluid.comp` + `fluid.glsl`
(simulation), `splash.vert`, `splash_splat.frag`, `splash_blur.frag`, `splash_composite.frag` (drawing); both backends.
Ours, from the papers (docs/RESEARCH.md "Splash fluid"); the drawing passes adapt talvinckb/OpenGL-Water-Simulation (MIT).

- Simulation: Position Based Fluids (Macklin & Müller 2013) over a 32768-particle ring pool (new bursts overwrite the
  oldest slots; ≤ 64 bursts and 16384 particles emitted a frame, bursts beyond 9000 units skipped, thinned to a quarter
  toward that range). Particle spacing 7 units (2.4 cm), kernel support h = 14 (poly6 density, spiky gradient), fixed
  1/120 s steps (≤ 3 a frame; time beyond is dropped), 2 density iterations, unilateral density constraint (a free
  surface does not pull), tensile s_corr against clumping, XSPH viscosity, Akinci cohesion (sheets bead into drops),
  air drag by density (sheets 0.1/s, lone drops 1.4/s). Neighbours: a hashed linked-list grid of 65536 buckets of h,
  rebuilt every step. Per frame: Emit (the bursts into their slots), then per step clear grid, Predict, 2 × (Lambda,
  Delta), Finalize: one 128-thread dispatch each, barriers between. Dead slots exit at once, and with no live particles
  every pass is skipped: an idle frame costs 0.
- Surfaces: a particle is emitted on, and dies falling back into, the one summed water surface every Enhanced effect
  draws (`shaders/water_surface.glsl` `ouSurfaceHeight`: tru.exe's sea waves, the FFT ocean, the interactive wave field)
  over its volume's rest z (`SplashBurst::restZ`, the box top; the burst's own surface z only places it). Finalize keeps
  the surface z under each particle in `p.w` for the drawing. The scene collides through the opaque depth copy (a
  particle that was in front of the visible surface and is now less than 1.5 h behind it is pushed out along its normal,
  restitution 0.1, friction 0.3).
- Kicks (contract C3, `uint count; uint pad[3]; vec4 kicks[4096]`, k = world x, y, centre displacement, sigma in TRU
  units): each particle falling back faster than 50 units/s writes a crater of −2.5 × (speed / 1000, 0.15–2) units,
  sigma 24 (from the energy: ~10 % of a 2.4 cm parcel's kinetic energy as the crater's potential energy, ρ g A² π σ² / 2
  [I: the 10 %]; until 2026-11-15 −0.8). The renderers hand this buffer (`fluidKickBuffer()`) to the wave field as its external kick buffer at
  creation (`setExternalWaveKicks`); the next frame's field consumes it (count clamped to 4096, reset to 0).
- Drawing (after the water surfaces, colour copy refreshed so the liquid refracts them): (1) splat: one camera-facing
  quad per particle slot (vertex pulling, dead slots collapse) into an RGBA32F target cleared to (−1e20, 0, 0, 0) with
  MAX blending: r = −(distance to the sphere's front), g = thickness through it, b = whiteness, a = 1 (covered); spheres
  of 1.3 × spacing (lone drops half), faded over their last 0.3 s, rejected behind the opaque depth and below the
  surface under the particle. (2) a separable bilateral blur, twice, of 2 particle radii in the world (2–24 px), range
  1.5 radii: covered pixels average over covered taps (a drop keeps its thickness), empty ones grow a tapering fringe
  that bridges near particles. (3) composite: normals from the blurred depth (one-sided differences on the same
  surface), refraction of the scene by the thickness along the refracted ray (Pope & Fry absorption), Fresnel
  reflection of the scene a short way along the reflected ray (screen space; else the sky / fog), sun specular, a rim
  light at grazing normals, distance fog; coverage from the thickness relative to one particle. Premultiplied over the
  scene (ONE, ONE_MINUS_SRC_ALPHA). Under water the splash shows only through Snell's window ("Under water").
- Whiteness (`fluid.glsl` `ouFluidFoam`, from the density ratio ρ/ρ0; a lone particle's own weight is 0.19): lone drops
  and pairs (< 0.32) are spray, sheets (0.45–0.85) a quarter, the bulk clear; the composite mixes 4 % + 16 % × that of
  white lit by the scene into the liquid. A crown launched as a two-particle sheet stretches into drops within ~0.1 s
  at this particle count, so most of a splash draws as clear, rim-lit drops with a light spray haze.
- Bindings: Vulkan compute set (createFluid) 0 UBO, 1 particles, 2 grid, 3 kicks, 4 this frame's bursts (host
  visible, per frame in flight), 5 opaque depth, 6 `uRipples`, 7 `uOcean`; splash sets 0 UBO, 1 depth / splat target,
  2 particles (splash.vert), 3 colour copy (composite). GL: SSBOs 0 particles, 1 grid, 2 kicks, 3 bursts; units 6
  depth, 7 `uRipples`, 12 `uOcean`, 10 splat target, 5 colour copy; UBO 4. FSR: the splash's reactivity is drawn
  fullscreen over the blurred splat target (`fsr_splash.frag`, 0.9 × coverage).
- Cost (1920×1080, RX 7900 XTX / RADV, `OU_VK_PRESENT_STATS=1`, which brackets the simulation and the drawing;
  averaged over the frames that draw a splash): l4_pool plunge from 3500 (~3500 particles) Vulkan 0.73–0.85 ms
  (simulation 0.44–0.53, drawing 0.28–0.33), GL 0.49–0.70 ms; l2_cliffclimb sea entry from 1500 (~4300 particles)
  Vulkan 0.75 ms. Idle: 0.
- Original water runs none of it.

### Water colour (Enhanced, GL + Vulkan; `graphics.water_color`, `--water-color`, WATER & SKY > WATER COLOUR)

Optical water types after NeuralSpecOcean (MIT, RESEARCH §8.8), applied live (`FrameOptions::waterColor` each frame):

| `water_color` | Source palette | absorption a (1/m, R G B) | scatter colour b (1/m) |
|---|---|---|---|
| `emerald` | Classic Emerald Coast | 0.68 0.148 0.068 | 0.012 0.192 0.228 |
| `coral_lagoon` | Coral Lagoon (maldives) | 0.54 0.092 0.040 | 0.018 0.268 0.305 |
| `pelagic_cobalt` | Deep Pacific Cobalt | 0.86 0.215 0.046 | 0.005 0.096 0.225 |
| `mineral_jade` | Mineral Jade Coast | 0.66 0.118 0.112 | 0.019 0.228 0.162 |
| `subpolar_slate` | Nordic Slate Sea | 0.82 0.245 0.158 | 0.010 0.108 0.142 |
| `clear` | ours: pure water, Pope & Fry 1997 at 650/550/450 nm | 0.34 0.0565 0.0092 | 0.020 0.220 0.300 [I] |

`render::waterOptics` turns a palette into `WaterBlock::optics`: view extinction σ = 1.16 · a (NeuralSpecOcean's
surface transmittance), downwelling Kd = a · (0.22, 0.34, 0.48) (its `syncKdAttenuation`), both per unit (290 / m)
and divided by `kWaterClarity` = 4 [I: the real-ocean values put red's 1/e at ~1.5 m and green's at ~6 m, which would
hide the ch2 reef ~10 m down; ×4 keeps every chapter at least as clear as TRU's own water in green — Coastal Thailand
green 1/e ~37 m vs TRU's ~23 m, the open issue of its water reading less transparent than the original — while red
still goes first]; in-scatter hue b / (a + b) at luminance 1.

How it combines with TRU's per-unit water (`waterPass`, tru.exe's under-water pass material) [I decision]: the preset
replaces the extinction (σ) and the in-scatter / under-water fog hue; the unit's colour keeps the brightness (its
luminance), so a dim cave pool stays dim and a sunlit sea bright, and the pass still runs only where the unit has one
(its strength and the eye's base haze kept). Surface (`water.frag` `ouWaterLook`: absorption, in-scatter, the deep
colour of total internal reflection), under water (`underwater.glsl` `ouWaterPass`: fog 1 − (1 − haze) e^(−σ ·
view depth) per channel at the preset hue) and caustics (Kd) all switch together.
`original` = the unit's colours exactly as before (optics all zero); Original water never reads `optics` (it is only
filled with Enhanced water), so it stays byte-identical.

`auto` (default) picks per chapter (`render::chapterWaterColor`, ou-game passes `World::chapter`, which a level end
changes and `--level` sets from the unit's `l<N>_` prefix): prologue and Croft Manor `clear`, Mediterranean Sea
`pelagic_cobalt`, Coastal Thailand `coral_lagoon` (clear shallow reef), Southern Mexico `mineral_jade` (limestone
cenotes), Jan Mayen Island `subpolar_slate`, Andaman Sea `pelagic_cobalt` (the ship in open water), Arctic Sea and the
epilogue `subpolar_slate` [I choices by setting]. ou-viewer has no chapter: `auto` there keeps the unit's colours.
ou-game logs each change: `ou-game: water colour coral_lagoon (setting auto, chapter 2): extinction/m ...`.

### Under water (GL + Vulkan, both water qualities; `FrameOptions::underwater`)

tru.exe's look while Lara is in a water volume (decoded; confirmed live in tru.exe under Wine, l1_seatop /
l1_seafloor: ret-patching 0x6D8C20 removes all the blue, and with filter 5292's fog forced white the scene goes white
without the pass but stays blue with it, alpha 0.56 at Lara):
- Full-screen pass [O]: 0x5D4AB0 → 0x6DA130 registers the unit data `+0x160` count / `+0x164` 0x100-byte records
  (UnderWaterRayDrawable). Each frame 0x6D9DA0 sets "under water" (0x5EA200: camera below Lara's water surface; also
  less than 600 units above it while the camera looks down into the water, acos(camera matrix row 2 z) > 2.0 rad
  (0x5EA200 → 0x431CA0 = acos), strength 1 − h / 600; before 0.58.0 ours skipped the view test, so a level view while
  treading was tinted; [U] the third gate 0x69E270, water +0x2D0 → +0x2EC flags +0x7C bit 1) and draws the camera
  unit's records with `+0x84` bit 0 through
  0x6D8C20: the `+0x74` material (l1 5767, l7 19575; PS lib 410 slot 0) over the screen, alpha-blended. Its
  MaterialParams c100 = surface colour + alpha at the eye (l1 0.235 / 0.455 / 0.608, 0.6), c101 = deep colour + full-fog
  distance (l1 0.031 / 0.118 / 0.157, 45000; l7 0.216 / 0.408 / 0.663, 0.5 and 0 / 0.059 / 0.176, 60000). Colour =
  mix(deep, surface, 0.5 + 0.5 · view-dir z), alpha = sat(mix(eye alpha, 1, view depth / distance) + k) · strength.
  Far colour [O]: with record byte `+0xDC` set, InstanceParams c132 = `+0xE0` ARGB colour (0x474BD0 Color_FromARGB32)
  and c133.y = `+0xE4` range; k = sat(view depth / range), the colour leans toward c132 by k and k adds to the alpha
  (l2_cliffclimb: 0x00417A7C, 71426.9; k = 0 where the byte is clear). Wine, l2_cliffclimb under-water camera
  (2026-12-11): without it ours was 3–9 levels darker, far rocks the most; with it the 16-px block mean difference
  drops from 6.3 to 2.4. `scene::Environment::waterPass` / `waterPassFar`, `ouWaterPass` (shaders/underwater.glsl,
  post pass, after the screen filters).
  Left out [U]: the material's noise texture (s0 = texture 1207, 256² grey, mean 0.71, sd 0.37): t += 0.05 · noise(10 ·
  uv) and colour += 0.004 · noise(2 · uv + sin(2π · ray clock 0xEDB570) · (0.02, 0.04)). Its mean lifts the colour by
  ~0.036 of (surface − deep) + 0.003, about 1.8 levels after the alpha: the ~1.5-level rest of that frame. Not drawn:
  the post pass has no material-texture binding (VK post layout set, GL unit) and the quad's uv origin from 0x773540 is
  unread. The scripted murk (InstanceParams c134.y, underwaterray native 0x776C70, 0 by default), the attenuation-LUT
  max() term (the fog curve, identity under water, never above the mix).
- Light rays [O]: the same record's grid of light columns (`scene::Environment::WaterRays`, `render::UnderwaterRays`).
  Mesh (0x6D6640, built once): the `+0xC8` DTP's N × N vertices (DTP +0, N = 32 in every sea; x, y = −1 + 2 i / N) at
  z = 1 and again at z = 0, and for every cell whose DTP byte (+0x12 + 4 · (row · N + column), rows and columns
  swapped against the vertices) is set, the 8 triangles of its four side walls; back faces culled (material +0x68 has
  no cull-none flag). VS lib 403 slot 32 (params 0x6D75C0): xy = v.xy · `+0x8C` + origin.xy, top z = `+0x40`.z +
  100 (sin a0 − 1) + 75 (sin a1 − 1) with a = x c57 + y c58 + c59 = the water volume's sea waves (its c60 / c61 / c62,
  0x69DFB0); the z = 0 end moves along refract(normalize(point − sun marker `+0x88`), wave normal, 0.8) × `+0x50`.
  Brightness per vertex (texcoord0.x → PS lib 402: white × it, additive, no fog): envelope (life t = (time − u) /
  (v − u): 4t up to ¼, 2 − 4t down to ½, then 0) × clamp(1 + camera forward z) × depth fade (camera z from marker
  `+0xD0` z to `+0xD4` z) × sat(horizontal distance / ((murk / 0.7 + 1e-5) · 8000)) × extinction (top: e^(−distance
  · c25.x · `+0xAC`), bottom: e^(−(surface z − camera z + distance) · c25.x · `+0xA8`); material 5379 c25.x 2.11e-5)
  × (tilt + scatter) · 0.07, tilt = (1 − normal z)² · 0.99 + 0.01, scatter (top only) = min(2 sat(0.0796 ((1 +
  cos(view, toward sun)) · 0.4)^5 · 4.5 + 0.8)), 1). Corner clocks (0x6D7CB0, 100 top corners per update, the bottom
  ends share them): a corner whose life ended and that is not in a dark spell starts a new life now lasting `+0x90` +
  rand · rand · `+0x94` s (l1 3 + up to 10), after a dark spell of rand · `+0xA0` s when that exceeds `+0xA4` (l1 50 /
  10: four lives in five); at load every corner starts dark for rand · 20 s with texcoord (rand, 0). 0x6D8C20 draws
  the mesh into a target of 50 % × 50 % of the back buffer (A8R8G8B8; vt 0xCC(0x32, 0x32, 0x19), target flag 0x10 =
  sizes in percent: docs/re/RENDER_PIPELINE.md §7.5) only with the camera fully under water (strength 1) and the depth fade > 0
  (record byte `+0xB8` = 0), then after the full-screen pass the `+0x6C` material (5380, PS lib 405, additive) adds it
  bilinearly over the screen × (1 − murk / 0.7). Ours rasterises the mesh on the CPU every frame (perspective
  correct, near-plane clipped, pixel centres; [I] the generator) and packs 50 × 50 bytes into the water block
  (`rays`; fixed texels, so ours is blurrier than tru.exe's screen-relative target at high resolutions [I]); `ouRays`
  adds them after `ouWaterPass`. [I]: c63.x is taken as the camera forward z (tru.exe passes the
  camera matrix's row 2 z); tru.exe's unit offset (0xEDBFA0) is ours (`LoadedUnit::offset`); origin [O]: with record
  byte `+0xF0` set (every shipped record) 0x6D8C20 centres the grid on Lara (xy of the player's +0x90 matrix +0x70,
  z = `+0x40`.z + offset; 0x6D8D44..0x6D8DA3, passed as 0x6D75C0's origin), else at `+0x40` + offset
  (`WaterRays::follow`; before 2026-10-30 we used `+0x40` always, so the columns hung 13000+ units away: l1_seatop's
  grid centre −36756, 100 with half size 11000 vs the stern at −12500, −2300; rays only as far streaks).
  Compared live (tru.exe, l1_seatop 5000 units down, ray draw on / off by patching `jne` 0x6D9272 → `jmp`): soft
  broad pale streaks over the upper half, the same spread as ours at the converted camera since the fix; a corner's first life
  starts with a negative envelope, which we clamp per vertex (tru.exe clamps the blended pixels). Records: l1_seatop,
  l1_seafloor, l1_cine_ship_sinking, l1_kraken_entrance, l1_ship_exterior, l1_norse_hallway_a, l2_cliffclimb, l2_maproom,
  l2_flushtunnel, l7_arctic_sea (grid DTP 19967), l7_thin_ice, l7_helheim01 / hall01 / hall02.
- Flashlight beam [O, not drawn]: with the post effects on and Lara's personal light lit (player +0x500 attached object
  type 6, its data +0x54 bit 14), 0x6D8C20 also draws two cone meshes (0x6D6DE0: radius 5 → 3000 and 5 → 600 over
  7000 units, 20 × 20) from the light's matrix with material `+0x80` into a target of 25 % × 25 % of the back buffer
  (vt 0xCC(0x19, 0x19, 0x19), RENDER_PIPELINE.md §7.5), blurs it twice at that size with `+0x70` (5381, 9 taps), and
  the `+0x6C` composite adds it too (InstanceParams c132 = depth fade,
  1 − murk / 0.7, beam drawn, rays drawn: out = rays · c132.w · c132.y + beam · c132.z).
- Interior light shafts: the records with `+0x84` bit 0 clear (l1 ship halls, l2 Norse halls / puzzle room / map room,
  l4 ballcourt / trap rooms) [O]. 0x6D9DA0 calls 0x6D9660 UnderwaterRays_DrawInterior while the camera is above water:
  every record whose bounds (0x6D7030) hold the camera, faded by its distance to the shaft centre (`+0xBC` / `+0xC0`,
  squared: colour and alpha). Each masked cell of the `+0xC8` grid is a column (0x6D83C0) from the window rectangle
  (`+0x54` / `+0x58`) toward the far one (`+0x5C` / `+0x60`), of its own random length `+0x50` + r · `+0x98` · 1000; its
  alpha runs from `+0x50` at the window to `+0xB4` · −1000 at its end, both / (`+0xB0` · 10⁵) (VS lib 624 slot 32, PS
  lib 623). tru.exe draws them additively, depth-tested, into the 50 % target, blurs it (`+0x70`, 5381) and adds it × the
  `+0xC4` colour × `+0x6C`'s c100.x (6502) before the screen filters. Wine A/B: 195_mex_lords f375 with 0x6D9660
  patched to `ret` loses the shafts and the haze (mean 88 → 49, ours without them 47) [O]. Ours (`ouInteriorShafts`,
  underwater.glsl, in the post pass before `ouScreenFilter`; Original and Enhanced; cinematics too): the view ray is
  walked to the scene depth inside each shaft (at most 4, nearest first; tint of the nearest); each grid line it crosses
  into a masked cell adds the alpha there averaged over the random lengths; the sum is clamped (the 8-bit target) [I:
  the grid spread at the mean length, linear fog, no blur; the follow instance `+0x00` only when it is an intro].
- Enhanced scene light and fog (ours, camera submerged: the water block's submerged flag, Enhanced only; Original keeps
  the full-screen pass above): `ouUwFog` (underwater.glsl, called by `ouWaterPass`) is abyssal-garden's `W_SOLID` light
  and `S_B` fog ported literally (Noniv, MIT; RESEARCH 8.11), the `ag` section of `shaders/uw_medium.glsl`: the demo's
  space ("ag": metres, y up, the eye's water surface at y = 0), its constants (SIG, KD, WCOL, KDZ, PCOL, SUNC, KDF, zone
  0) and functions (`agFogIn`, `agFog`, `agSunE`, `agAmb`, `agSide`; the caustics, `agCausLod`, are ours). Its density volume (`vol()`) does not
  exist here: openness 1, no volume AO; `shadow9` = the sun shadow map (`ouSunShadowVisibility`). An opaque point inside
  a volume below its surface is relit by `agRelight`: TRU's lit colour × L(p) / L_ref + the rock specular (gloss 0.1) ×
  the albedo estimate's luminance, L = `agSolidLight` (W_SOLID fs: E · ndl · (0.10 + mix(M, ca, ss(.1, .45, n·L)) ·
  2.5) + amb + side, E = sunE · shadow; M = `kAgCausMean`, ours: the demo's 0.33 there darkened faces turned from the
  sun to a tenth) and L_ref the same normal and visibility at the surface under the mean caustic `kAgCausMean` = 3.3
  (the old texture caustic's measured near-surface mean, kept as the scale of the new mean-1 map). So
  TRU's colour stands for an average caustic-lit point just under the surface (its own shading and shadows stay; the
  demo's N.L and shadow cancel instead of applying twice, and the flat reconstructed normal leaves no facets) and the
  demo's depth falloff (red first), caustic contrast (filaments and dim cells around the mean; the mean far and deep), ambient
  and side light are imposed, HDR (the composite's exposure + ACES compress the peaks). A black TRU colour stays black:
  the black palm kelp of l1 / l2_cliffclimb (2026-11-15 user report, the same with RT off, in GL and with Original
  water, i.e. not RT or the relight) was its light map read without coordinates (SHADERS.md "Light maps without
  coordinates"). TRU's colour is display-referred
  (≤ 1, its lighting already squeezed into that range) and the demo's chain scene-referred, so every TRU pixel goes
  through `agUnpost` first: the inverse of the grade's exposure (EXPO × 0.6, the near-surface value) + ACES fit, white
  clamped at 0.98 (→ ~12, the demo's own range for a lit pale top). Fed in as is (until 2026-11-15) TRU's scene was
  exposed and tone mapped a second time, 2–4× darker (0.5 → 0.25 displayed, 0.05 → 0.012) under a fog sized for the
  demo: objects sank into a flat, pale haze. Caustics: `agCausLod` on
  `uAgWater` (below) with explicit levels from the pixel footprint (distance × pixel angle ÷ 6.6 m per 512
  texels): p comes from the depth buffer, whose implicit derivatives spike at silhouettes; no level sun = the mean.
  Then `agFog(c, p)` = c e^(−sg d) ss(230 m, 185 m, d) + fogIn; rays leaving through the surface (looking up from under
  it) fog up to it and keep what water.frag drew there (W_SURF's `fog(c, wp)`: the Snell's window, decoded, also over
  sky pixels; the reflection outside the window likewise; where the opaque point lies within 3 m under the flat surface
  and the displaced mesh covers it, the encoded surface is relit as an opaque point instead) [I: rare, near the
  waterline]; other sky pixels are the demo's background (`vsB` / `fsB`): fog(0, eye + dir · 240 m).
  Everything × the pass strength. The frame then goes through the under-water composite ("Under water: marine snow,
  bubbles and the composite" below) instead of the post pass's tone map. With Enhanced water submerged this medium is
  the whole look: ou-game draws neither TRU's deep / surface water filters (l1 5292's ColorDOF blur at alpha 0.89 and
  bloom blurred the frame into soft white blotches) nor TRU's light rays (pale streaks over the fogged frame); the unit's
  fog set still reaches TRU's shaders (its ranges, 632 m+, lie past agFog's 230 m cut), and what flies above the surface
  (the splash fluid, `splash_composite.frag`; effect particles and glows, `fx::System::spritesBelowZ` = the eye's wave
  surface) is drawn only where the eye sees it through Snell's window, with the limits of water.frag's restore of the
  scene above: the view ray within 48.6° of vertical and 60 m, faded over 45–48.6° and 50–60 m. Fire, splashes near Lara
  and the like show through the window; the rest printed over the reflection outside it as flat pale discs (l1_seatop: a
  texture-160 smoke sprite ~72 m up, ~190 m away; tru.exe veils such sprites with its full-screen pass). The older
  tuned medium is gone.
- Animated water texture `uAgWater` (ours, Enhanced only; r and ba abyssal-garden's `W_WATER` literally,
  `shaders/uw_water.frag`): r = its caustic (`caus()`: five warped sine iterations; read by the sun shafts' pattern),
  ba = surface slope (the WK sum of 10 travelling waves), g = our floor caustics (written 0 by uw_water.frag, then the
  caustic mesh of `shaders/uw_caustics.vert` / `.frag` is added into it in the same pass: `render::kAgCausVertices`
  from the vertex index, no buffers, same push / uniform), time = the eye's seconds; 512² RGBA16F, 5 mips box-filtered
  down (the demo's `fsMip`: VK linear blits, GL `glGenerateTextureMipmap`), repeat, trilinear, anisotropic 8;
  regenerated every frame Enhanced water is drawn (camera above or below), before the scene (VK `recordAgWater`: own
  pipeline layout, push float at offset 0 for both stages) / before the water (GL `drawAgWater`). Bound as VK post set
  1 binding 10 and water set 0 binding 5; GL unit 18 (post, water, shafts, particles).
- Sun shafts (Enhanced only; Noniv's abyssal-garden, MIT, RESEARCH §8.11: `W_RAYS`, `W_RBLUR` and `W_POST`'s
  upsample literally, in ag space): two half-resolution RGBA16F passes before the post pass (`render::underwaterShaftsActive`
  = `ouShaftsOn`: Enhanced water, camera below the nearest surface, sun above the horizon; recorded only with
  `light_shafts` on and the under-water composite on), drawn with the post layout / units; `underwater.glsl` `agRays` /
  `agRaysBlur`, passes `shaders/uw_shafts.frag` / `uw_shafts_blur.frag`. Slots: VK post set 1 binding 6 (march output =
  the blur's input), 7 (blurred = the grade's, read through `uwGradeLayout_` set 2 = the post-water set; binding 8 is
  gone), GL units 13 / 14 (14 bound for the grade program).
  1. March (`W_RAYS` fs): the ray from the eye through the half-res pixel (our inverse view-projection), rl = 1 / its
     forward component, zl = the scene's linear view depth (metres; sky 6·10⁴, the demo's 10⁵ clamped under half
     float), tm = min(zl · rl, 120 m), cut at the surface (ag y = 0) for rising rays; RAYN = 34 steps jittered by `ign`;
     per step the sun shadow map (one compare tap, `ouSunTapVisibility`, our bias for its −0.0006), the streak pattern
     ss(.3, .7, uAgWater(q / 27) lod 2.5) · ss(.15, .6, uAgWater(q.yx / 11 + .3) lod 2), q = p.xz − sun.xz · p.y / sun.y,
     acc += e^(−sg t + kd p.y / sun.y) · vis · (.012 + 6 pat). Out min(acc · dt · sg · wc · SUNC · ph · 0.54, 20), zl;
     ph = .2 + 2 μ³, wc = WCOL + (.04, .07, .05) (zone 0), 0.54 = main.js `RAYS` (g.mis.y). The demo's mist term
     (1 + 1.2 mist², from its density volume's openness: 0 in open water, rising only beside its rock) has no volume
     here: mist = 0. The sun is `agSun` (refracted level sun); the shadow map is the sun's in air, looked up at
     `agShadowPoint`: the point on the air line through where the refracted ray from p meets the surface, at p's depth,
     so a hull's shadow volume follows the shafts (before: p itself; the hull's shadow ran along the low air sun, off the
     shafts, and its silhouette stayed veiled).
  2. Blur (`W_RBLUR`): depth-aware 3×3, weights 1 / (0.03 + |Δz| / z).
  3. Composite (`W_POST`, in `uw_grade.frag`): the post pass stores zl in its linear frame's alpha (`agViewDepth`); the
     grade adds the 4-tap upsample (bilinear weight + 0.02 over 0.02 + |Δz| / z) to the frame before the bloom mix,
     i.e. after the bloom chain read the frame, as main.js orders scene → rays → blur → bloom → post (push / uniform
     x = 1 when the passes ran).
  Replaced (2026-11-15) our tile of the drawn waves' Hessian focus, the tuned medium's sun light and the soft clamp.
  Views: l7_arctic_sea default spawn; l1_seatop `--spawn -16000,-3000,700,-40 --camera
  -16500,-3000,-600,-14500,-3000,1800` (toward the sun).
- Fog [O]: below the surface the render settings' water fog set (`+0x1C` colour, `+0x4C` near, `+0x48` far, 0 = the far
  plane, 0x5C1F50) replaces the unit fog, and the filters' fog blocks (`+0x2FA4`: enable, colour, near, far) take over
  as far as their weights go (0x512D60 / 0x514D90). l1: filter 5292 (near = far = 379267, black); l7: 859 (63211).
  `FrameOptions::underwater` fog → FogColor c0 / fog vs c22 (`original::fillFrame`) and the water block. The fog
  blocks' curves and height fog are not used [U].
- Screen filters [O]: render settings `+0x84` deep / `+0x88` surface filter DTPs, `+0x90` / `+0x8C` fade ranges below /
  above (0x5C78A0): w = 1 − min(|camera z − surface|, range) / range; below: surface × w + deep × (1 − w); above:
  surface × w. Summed into the running filters (`fx::System::screenFilter` `extra`): l1's deep filter 5292 is a ColorDOF
  blur (alpha 0.89, DOF; drawn only with `EnableDepthOfField`, "ColorDOF" above, so not by default) + bloom, the surface
  filter 5557 a blur + feedback.
- Enter / leave lists [O]: render settings `+0x68` / `+0x6C` event lists (l1 / l7: 4455 = GenericFXObject 845's
  motes and soft blobs, 835) run on Lara when the camera goes under / comes out (0x5C7CA0 → 0x535EB0); leaving stops
  the enter list's effects (player prims 0x402, 0x52F4D0). `fx::parseEffectList`, `Library::effectList`; the effects
  follow Lara (`System::moveOwner`).

ou-game (`EffectsView::water`) fills `FrameOptions::underwater` and the filter weights from the current unit and logs
`camera under / out of water`. Test: `FxReal.UnderwaterSettings`.

Stacked seas (`render::eyeUnderWater`, `render::waterColumnTop`). The l1 sea is two boxes in two units:
- l1_seatop spans z −7177..1400; l1_seafloor spans −48412..−6295, below it.
- Lara keeps the seatop box as her water while she dives.

What 0x5EA200 compares, and what we add:
- 0x5EA200 compares the camera with her water's surface only. It has no bottom test.
- Our test: the eye is under water when it is below that surface and either inside her box or inside any water box. A room or cave under a water box (no water holds the eye) stays dry.
- The surface is the whole column's: it is raised through boxes stacked over the eye.

The water block takes the same surface:
- Slot 0 of `volumes` is the eye's volume: the highest of the boxes holding the eye.
- Its top `volumes[1].z` (= `ouUwSurfaceZ`, the medium's surface) is raised the same way.
- So the depth, exposure, sun falloff and shaft / snow plane change smoothly through the boxes' overlap.

Before 2026-11-15 (0.48.0 included), the camera passing −7177 (about 30 m down) turned the whole look off down to the bed, in both qualities. Taking the nearest box's top would also have snapped the medium's depth from 30 m to 3 m.

Test: `WaterColumn.StackedSeaBoxesStayOneSea`.

Light depth below the demo's range (`agLightY`, [I], ours):
- The demo's deepest floor is about 56 m down. The l1 bed lies about 139 m under the sea's surface, where the literal exp(kd y) leaves the play area nearly black (the sun at about 0.03 in green).
- The depth the light terms see is literal down to 20 m, then follows a soft knee toward 56 m: −(20 + 36 (1 − e^(−(d − 20) / 36))), slope 1 at the knee. 61 m reads as 44.5 m and 139 m as 54.7 m.
- Used by: `agSunE`, `agAmb`, `agSide`, `agFogIn`'s e^(k ro.y), the shaft march's e^(k p.y / sun.y), and `uwGrade`'s exposure depth.
- Positions stay literal: `agCuv`, the surface plane, fog distance and snow.

### Under water: marine snow, bubbles and the composite (Enhanced, GL + Vulkan; camera submerged)

A literal port of Noniv/abyssal-garden's `vsSnow` / `fsSnow`, `vsBub` / `fsBub`, `W_BLIT` bloom and `W_POST` (MIT,
RESEARCH §8.11; none of its content), in its "ag space" (metres, y up, the surface of the eye's water volume at y = 0;
`uw_medium.glsl` `agPos`, `uw_particles.glsl` `uwAg` / `uwWorld`) with the shared medium (`agSunE`, `agAmb`, `agFogIn`;
the demo's `shadow1` = our sun shadow map). Original water never runs any of it and its post output is unchanged.

- Particle pass (`render/Water.hpp` `UwParticlePush`; Vulkan `recordUwParticles`, GL `drawUwParticles`; Enhanced water,
  `render::uwParticlesOn`): after the scene's effects, into a render-size RGBA16F target cleared to 0, blend ONE /
  ONE_MINUS_SRC_ALPHA, no depth attachment: the fragment shaders test the opaque depth copy (`uwOccluded`) and keep
  only points inside a water volume (`uwSurfaceAt`: TRU's water is bounded volumes, the demo's one open sea). The post
  pass composites it after `ouUnderwater` in linear light, c = c (1 − a) + rgb (Vulkan post set 1 binding 9 + push
  `uw` bit 0, GL unit 17 + uniform 5 bit 0).
- Marine snow (`uw_snow.vert` / `.frag`): 9000 specks (a = hash of the instance index ∈ [0, 1)⁴) in a 44 m box around
  the eye wrapped with `fract`, drift (0.22, 0.05, 0.13) m/s + 0.5 m wobble, size 0.012 + 0.045 a.w³ m but at least
  d · 0.0011; fade ss(22, 14.1, d) · ss(0.6, 2.5, d) · min(1, size / (d · 0.0011)) · ss(−0.3, −1.5, y); twinkle
  0.6 + 0.4 sin(t (1 + 2 a.w) + 100 a.x); colour (sunE · shadow · 0.8 + amb(up) · 0.3) · mix(1, (0.7, 1, 0.9), a.w) ·
  ss(1, 0.2, r)² · e^(−0.0235 d), at most 8, additive (alpha 0).
- Bubbles (`uw_bubble.vert` / `.frag`, one `render::Bubble` per instance, `FrameOptions::bubbles`): the demo's sway
  wob = b.w (0.3 + 0.035 h) on sines of time, seed and height risen h plus 2 b.w slow drift, size × ss(0, −1.2, y);
  outline wobble on big ones (ss(0.04, 0.22, size)), rim ss(0.55, 0.98, r), two highlights; body mix(fogIn down,
  1.5 fogIn up over 80 m, ss(−0.5, 0.8, uv.y + 0.4 rim)) (0.5 + 1.2 rim) + sunE (0.25 + 0.75 shadow) · hl · 1.6; alpha
  disc · sat(0.03 + 0.9 rim³ + hl); own fog T = e^(−0.0235 d) ss(1.2, 3, d): c T + fogIn(eye → bubble) (1 − T), alpha ×
  mix(0.35, 1, T); premultiplied. Sources: (1) the effects' under-water-only bubble particles (`ParticleDef::water` 1
  drawn with bubble textures only, `ParticleDef::bubble` / `fx::isBubbleTexture`: 147-149, 164, 1103-1105, plus the dot
  145 beside them; weapon and grenade bubble trails, Lara's 193 / 194, fx_*bubbles* vents, the current effects' rising
  bubbles) leave their sprites and come here with their own path and size and no sway (`Bubble::wobble` 0); the other
  water-1 defs keep their sprites (`fx::System::build`'s `bubbles`, Enhanced water only); (2) Lara's breath
  (`fx::Breath`; no breath-bubble emitter of tru.exe is decoded [U]): while her head is under water, a puff every
  3.2 s (2.4 s in the wetsuit) of 5–8 (8–12) bubbles 50 ms apart from the head bone [I], each with the demo's
  attributes — size rr(0.025, 0.08) m (its small branch: the 24 % of 0.1–0.3 m vent bubbles would be wider than her
  head), speed rr(1.1, 2.4) (0.6 + 3 size) m/s, wobble rr(0.05, 0.16) m — rising straight up to 0.2 m under the
  surface, size × (0.55 + 0.7 life) ss(0, 0.03, life); hashes of the game time, so a replay draws the same bubbles.
- Composite (`render::uwGrade`: Enhanced water, pass strength > 0, the eye under the surface of its volume; Vulkan
  `recordUwComposite` + `uwGradeLayout_`, GL `drawUwComposite`): the post pass writes the linear frame (no tone map,
  push / uniform `uw` bit 1; alpha = linear view depth in metres) into a render-size RGBA16F target; `uw_bloom.frag` builds main.js's 6-level chain
  (W >> (i + 1): `fsDown0` Karis-weighted 4 taps clamped to 24, `fsDown` ×5, `fsUp` ×5 added back to level 0);
  `uw_grade.frag` writes the display frame: c = frame + the sun shafts' depth-aware upsample (above), then
  c = mix(c, bl, 0.06) + 0.03 bl, × exposure 0.62 (0.6 + 0.4 sat((depth − 8)
  / 26)) (main.js `m[56]`), vignette 1 − 0.55 |uv − 0.5|², `tmap` (the ACES fit), luminance S-curve (55 % toward
  smoothstep), highlight (10 % above 0.55) and 7 % desaturation + (0.008, 0.002, 0), gamma 1 / 2.2, IGN dither ±1/255,
  mixed over the plain encoding by the pass strength, then the screen fade. Vulkan: sets 0 / 1 = one image each
  (`setLayout_`, from `staticPool_`), set 2 = the post-water set (the blurred shafts, binding 7), push vec4 (bloom mode
  | shafts on, exposure, fade, strength); GL: units 0 / 1 / 14, uniform 0. As in the demo the shafts are not in the
  bloom's source.
- Tests: `FxReal.EnhancedWaterBubblesLeaveTheSprites`, `FxBreath.DeterministicRisingAndGoneAtTheSurface`.

### Water detail, debug views (`graphics.water_detail`, `--water-detail`, `--water-debug`, F7)

`water_detail = high` (the enhanced-preset default with Enhanced water; `FrameOptions::waterDetail`,
`WaterBlock::detail`) adds, in the same shaders: a swell layer (two broad value-noise layers with
analytic gradients drifting apart) and a flow layer domain-warped by the swell and counter-rotated
against a second layer, faded where it would alias (`fwidth`); a geometry swell in `water.vert`
(±10 units, only where the mesh has interior vertices); a sun glint made of a broad sheen, a sharp
sparkle modulated by the wave noise and a broken "glitter path", hidden where an 8-step march toward
the sun through the opaque depth hits an occluder; thickness-tested SSR (24 steps, hit only when the
ray passes behind the depth buffer by less than 40 + 0.1·t units, 4 bisection steps, confidence
faded at the screen border and with distance) blended into an environment colour (fog colour, a
brighter sky term and a sun lobe) instead of a hard fog fallback; open water with no floor in the
depth buffer is treated as deep instead of refracting the sky; reflections of the four lamps
nearest the camera (unit point/spot lights, Schlick-weighted specular); crest foam from the wave
noise. `standard` is the v0.5 water unchanged.

Debug views (`--water-debug N` in ou-game / ou-viewer, F7 cycles in ou-game; `WaterBlock::detail.y`):
1 wave normals, 2 water mask (magenta, shallow) to depth (blue, deep), 3 SSR hit (green) vs
environment fallback (red), 4 sun glint (white) and its sun occlusion (blue), 5 Fresnel term, 6 the interactive
wave field (red its height ±15 cm, green / blue its slope × 2).

Water surface for the atmosphere: the Enhanced water pass does not write depth, so the post pass
intersects the view ray with the tops of the eight nearest `WaterVolume`s (`WaterBlock::volumes`,
surface = max.z) and ends the fog / shaft medium there, not at the sea bed.

## Atmosphere (Enhanced, GL + Vulkan; `graphics.atmosphere`, `--atmosphere`, `graphics.light_shafts`, `--shafts`)

Post pass (`src/render/shaders/atmosphere.glsl`, included after `underwater.glsl`; applied after tonemap /
brightness, before the underwater effect, which owns the submerged view). `off` returns the input unchanged.
- `low`: height fog along the view ray up to the scene, the water surface (above) or 60000 units:
  a haze layer (1/60000 per unit, falloff 1/2200) and a ground mist (1/30000, falloff 1/300) based
  at the nearest water surface or 250 units below the camera, constant below their base so pits stay
  finite (closed-form integral, no marching). Rays that hit nothing on their way down (the sea past its water volume's
  box: the Enhanced sea writes no depth, the exterior's depth is cleared) end at that water surface too, not under the
  sea in the dense mist (a flat beige band below the horizon at l2_cliffclimb). In-scattering = the unit's fog colour
  plus Henyey-Greenstein (g 0.6) forward scattering of the unit's sun.
- `medium` (enhanced default): + sun shafts for units with a sun: 24 taps from the pixel toward the
  sun's screen position (jittered), open where the depth is beyond 0.6 of the medium range (sky),
  weighted by a 0.965 decay, HG (g 0.8) and the air in front of the pixel; fades as the sun leaves
  the screen. `high`: 48 taps. `light_shafts = false` keeps the fog only.
Values are ours [I]. Screen-space shafts miss off-screen occluders.

## Weather (Enhanced, GL + Vulkan; `graphics.weather`, `--weather auto|off|rain|snow`)

`auto` (enhanced default) shows the precipitation the original places in the unit: survey of all
units (`GameReal.UnitWeatherSurvey`, `game::unitWeather`): snow where there are `fx_snow_blizzard_*`
/ `fx_snow_white_out` (l5_startsnow, l7_thin_ice, l7_himalaya_end; intensity 1) or
`fx_snow_falling_*` (l5_valaskjalf, l5_valgrind, l7_monastery; 0.55); rain where `rainfx` is placed
(l6_ship_exterior; 0.8; `rainfx_mex` is in no unit). Rain sheets / gutters (water pouring through
openings, Kraken rooms, Mexico temples) and cinematic-only effects are local effects, not weather.
The original's own particle effects, glows and effect lights run separately (`src/fx`, docs/formats/EFFECTS.md;
drawn in every preset; effect lights use 4 reserved environment-light slots after the gadget lights, linear
falloff, and endless effect lights born with placed objects join the scene lights; material particles read a
single-sample copy of the scene colour / depth taken once before the effects — GL `drawFx`, Vulkan the second pass's
`recordWaterCopies` — for refraction and soft depth fades, FxBatch::screen). tru.exe has no unit-wide weather: the snow /
rain objects are particle emitters, so `auto` shows a source's weather only inside its column (`game::weatherCoverage`):
within the definitions' spawn radius + horizontal drift (velocity × life) of the intro, from that radius above it down
to the fall depth (radius + downward velocity × life) below, easing out over the outer fifth (l5_valaskjalf: eight
`fx_snow_falling_valask_*` columns of radius 3161 under the broken roof, depth 8861; the rest of the hall stays dry).
Script rain / snow (the prologue's rain, globaleffect 8) drive the same Enhanced weather; the original's camera-relative
pools (below) are then not drawn.

**World-space drops and flakes** (`fx::Precip`, ours, both renderers as effect sprites). Why the original looks tied to
the camera: tru.exe keeps its drops (0x5346A0) and flakes (0x539EF0 / 0x534DF0) in a 512-slot pool spawned inside the
view frustum each frame from screen positions (0x539C00) and culled when they leave it, and its rain streaks stretch with
the camera's own motion (DAT_00B04680); our old Enhanced layer drew four camera-centred cylinders. Both move and turn with
the view. Now every particle belongs to a fixed world cell (rain: 500 × 500 units × a 1000-unit layer, 320 per cell at
intensity 1, 900 ± 120 units/s; snow: 400 × 400 × 800, 240 per cell, 75 ± 25 units/s with a two-sine sway): its offset,
phase, speed and size are hashes of the cell and of its fall cycle, and its position is a closed form of the game time
(drifting with the unit's wind, wrapped inside its tile). The camera only selects the cells within the draw radius (rain
1800, snow 1300; faded over the outer third and inside 30 units), so moving and turning show true parallax and nothing is
simulated per particle (`FxPrecip.WorldAnchoredNotViewLocked`). Rain drops are velocity-aligned quads of speed × 1/111 s
(~16 units, 16 cm), at least 0.35 units or 0.7 px wide (alpha scaled down when widened), with a procedural texture: a
darker core and bright rims along the drop. Flakes are soft discs of 1.2-3 units (at least 0.7 px).

**Cover and splashes**: a world-anchored grid (32-unit cells, 192 × 192 around the camera) of each column's top surface,
filled nearest first by batched downward segments (from 6000 above the eye to 4000 below; Jolt's narrow phase through
`physics::Scene::castSegments`, 2048 a frame, refreshed when the eye moved 1500 units in height) plus the water volumes'
surfaces (no collision of their own). Particles below their column's top are hidden, so it does not rain under roofs
while it keeps falling outside a door as seen from inside; columns not queried yet show nothing. A drop that passed its
column's top within the last 0.28 s draws a splash there, from the same closed form: an additive ring growing to ~8
units and two droplets thrown up and out (`FxPrecip.DropsCoverAndSplashes`). The post pass keeps only the wet look:
upward-facing surfaces darken by 14 % × intensity within 2500 units (normals from depth derivatives; water from the
volumes), eased out while collision lies within 3000 units above the camera (one Jolt segment). Removed: the four
view-anchored layers, the procedural splash rings and the FSR weather reactivity pass (the drops are fx sprites, which
the FSR fx reactive pass already covers).

**Off the main thread** (`fx::PrecipWorker`): the cover queries and the particle build run on one worker thread, one
frame behind and double-buffered — each frame collects the job the previous frame submitted (drawn this frame) and
submits its own, so rendering never waits for this frame's build; Lara's coat reads her column's cover from the
collected job. The worker never touches the live physics: the main thread hands it `physics::Scene::segmentCaster()`,
a frozen copy of the castSegments query shapes (reference-counted, immutable Jolt mesh shapes, separate from the
bodies; their frames and per-face queryable flags) plus a copy of the water volumes, so `PhysicsSystem::Update` and
body adds / removes on the main thread cannot race it. Deterministic: the grid and the quads depend only on the jobs,
in submit order (`FxPrecip.WorkerMatchesDirectBuildOneFrameBehind`, `Physics.SegmentQueriesStopUnderCover`). The main
thread keeps the snapshot (a few dozen shape references and the water markups), the collect and the append of the
quads into the frame's fx vertices.

**Snow accumulation** (`graphics.snow_accumulation`, `--snow-accumulation on|off`, GRAPHICS > SNOW BUILD-UP; live;
`render::SnowLayer`, render/Snow.hpp, shaders/snow_mask.comp, sun.glsl `ouSnowApply`): each frame with snow on, the
backend renders the opaque / alpha-tested casters into a top-down orthographic depth map (2048² over 6144 units, centred
0.3 × 6144 ahead of the camera along its horizontal view, z from the eye − 4000 to + 6000) with the shadow pipeline, then
a compute pass updates a world-anchored 512² mask (12-unit texels addressed by world texel mod 512, rgba32f = top-surface
z, snow, world texel): a texel that entered the map starts at the area's built-up amount; when something comes onto a
column (Lara, a moved object: its top rises by more than 24 units) the column's snow waits under it (stored negated:
not drawn, not growing), and when it leaves (the top drops back) half remains, once — a trodden trail behind Lara
through deep snow, which then fills in again [I: objects that stay keep their column covered]; the rest grow
(intensity / 60 per s while snowing) or melt (1 / 240 per s once it stops). The scene shaders — the translated programs
at `ouSunEnd` and the generic scene shaders — blend snow where the fragment is its column's top surface (within
−16..−5 units of the depth map's top), by its face normal (smoothstep 0.45..0.85 of n.z) × the mask (bilinear) × a fade
over the map's outer 30 %, broken up by world-space
noise at partial cover; lit like the surface it covers (its luminance), darker in the sun shadow, a sparse view-dependent
glint, fogged with the frame's fog (block `snowFog`). Covered columns (roofs, caves) never collect; walls and overhang
undersides do not either. Nothing changes in the Original preset (no SnowLayer: no passes, the shaders return their
colour unchanged).

**Snow on Lara** (`fx::SnowCoat`): four regions (head + shoulders, arms, torso, legs) collect while she stands in
snowfall with open sky above her (the cover grid): about a minute to full on the head and shoulders, less on the arms
and legs, less while moving. Walking fades it over about half a minute, out of the snow it melts in about two. Running
(> 330 units/s), being airborne, climbing / hanging / swimming, hard acceleration and landings (> 250 units/s down) shed
it as clumps (one per ~4 % lost): soft sprites thrown from the region's height with her velocity, falling under gravity
with drag and settling on the ground found below them by a Jolt segment, then melting away (`FxSnowCoat.BuildsFadesAndSheds`).
The scene shaders give fragments inside her body capsule (42 units around her root, 0.05-1.08 of her height) her
region's coverage instead of the ground mask [I: a capsule, not a per-draw flag; walls she touches share it].

The original weather itself (drawn in every preset, docs/formats/EFFECTS.md "Weather"): script rain as tru.exe's
camera-relative streak sheets (0x545950 / 0x5346A0), stopped by the units' precipitation height map (Level+0x54,
0x5C32C0) [O]; its splash segment (0x4935F0) goes to Jolt (`physics::Scene::castSegments`, the same faces and query
mask as the level collision) [O: where; I: Jolt as the backend]; script snow as tru.exe's flake pool (0x539EF0 /
0x539CD0 / 0x534DF0), which ignores roofs as tru.exe does (it calls the height map and drops the result) [O]; placed
snow / rain emitters are GenericFX particles with no level collision in tru.exe (0x54C300 clips only at a water surface
found at birth) [O]. Original and Enhanced share this behaviour; Enhanced adds the layer above.

Gap list against modern-wow-renderer (read for techniques only, no code; RESEARCH.md §8.6):

| Technique there | Before (v0.5 Enhanced water) | Now |
|---|---|---|
| Noise swell, warped/counter-rotated flow normals | four sine waves + ripple field | water detail: swell + flow layers |
| Geometry waves | none | water detail: vertex swell (coarse meshes show little) |
| Sun glint: broad + sparkle, glitter variation, sun path | one specular lobe | water detail |
| Glint occluded by depth-buffer march toward the sun | none | water detail (8 steps) |
| Thickness-tested SSR, border fade, environment fallback | radial hit test, fog fallback | water detail (24 steps + bisection) |
| Open water without floor = deep | sky colour refracted | water detail |
| Fresnel, depth colour, shore / crest foam | yes | + noise crest foam |
| Local light reflections on water | none | water detail: 4 nearest lamps |
| Water mask + surface depth for the atmosphere | none | water volume tops intersected in the post pass |
| Water diagnostics / highlight views | none | `--water-debug`, F7: 6 views |
| Two-layer analytic height fog, HG lobe, rolling noise | none | atmosphere low+ (no noise layer) |
| Sun shafts (screen-space radial there) | none | shadow-map ray march, medium/high (handles off-screen occluders) |
| Low-res atmosphere + temporal reprojection, local fog field, contact shadows | none | skipped (full-res single pass is cheap enough; no temporal history) |
| Depth-tested rain / snow layers, roof occlusion | none | weather: world-space drops / flakes (fx::Precip), Jolt cover grid, splashes, snow build-up |
| Surface splashes, wetness | none | drop splashes (ring + droplets) + darkening |
| Lens droplets, sandstorm, weather audio | none | skipped (TRU has no sandstorm; lens/audio not requested by data) |

Cost (2026-10-28, RX 7900 XTX, 1280x720, ou-viewer frame-time average over 289 frames in an invisible KWin):
l4_pool water view 4.98 ms standard water, 4.82 ms water detail, 4.83 ms detail + rain; l4_ballcourt foliage
view 124 / 112 / 114 / 111 ms for atmosphere off / low / medium / high (that view is CPU-bound; differences are
run-to-run noise). No cost is measurable above the noise of these runs; GPU timestamps were not taken.

Techniques credited in docs/RESEARCH.md §8.6 (modern-wow-renderer: inspiration only, no code).

## Time of day (GL + Vulkan, both presets; `graphics.time_of_day default|day|night|cycle`, `graphics.day_length`, `--time-of-day`, `--day-length`, WATER & SKY > TIME OF DAY / DAY LENGTH)

Ours; tru.exe has no time of day. `default` is the game's own lighting (nothing changes). Code:
`render/TimeOfDay.{hpp,cpp}` (the model), ou-game `EffectsView::timeOfDayLook` (per frame), `FrameOptions::sky`
(`render::Sky`), the backdrop pass `shaders/sky.{vert,frag}`. Test `TimeOfDay.ConfigUnitsAndLight`.

- Where: the camera unit is under open sky (`timeOfDayApplies`: a sun record, exterior terrain or rain-map cells) and
  is not Croft Manor (`l3_*`: the prologue's burning manor and the chapter 3 manor keep their scripted storm and fire).
  Caves, tombs, Helheim, Valhalla, the ship interiors have none of the three and keep their own lighting; walking from
  a night jungle into one switches to its lighting (their light is artificial anyway).
- Sun arc (`sunArc`): elevation `max(own elevation, 50 deg) x sin(2 pi (h - 6) / 24)` (sunrise 6:00, sunset 18:00),
  azimuth turning 15 deg per hour and passing the unit's own sun direction at its native hour (6..12), so the cycle
  starts (at the first outdoor unit's native hour) with the default lighting. `day` = 12:00, `night` = 21:00 (the
  moon about 35 deg up, in view, long shadows). The cycle runs on game time (paused with the game), `day_length` real
  minutes per 24 hours (1..240, default 24; menu 12 / 24 / 48 / 96).
- Sun and moon: the frame's sun replaces the unit record's (`original::applySky` into the backend's environment, record
  rows 0 / 1 turned with it: PSSM light space and sun cookie), so TRU's shaders, PSSM, the shadow map, RT shadows / GI,
  Enhanced water, atmosphere shafts all follow. Sunrise / sunset tint the sun golden (1, 0.62, 0.38); once it is down
  the moon takes the slot opposite it: moonlight (0.24, 0.30, 0.48), casting shadows. Units without a sun record get no
  sun or moon.
- Light the art baked for daylight, scaled from day to night (`smoothstep(-8, 6 deg)` of the sun elevation): ambient
  and light probes x (0.20, 0.24, 0.38), light maps (GlobalParams c148 / c149, which scripts use to fade them) and
  programs reading no light register at all (`FrameBlock::unlit`: foliage lit by vertex colour / texture; not additive
  or exterior) x (0.32, 0.35, 0.48), every fog colour (unit / water fog sets, the filters' fog blocks, TRU's water
  pass) and the backdrop x (0.10, 0.12, 0.20). Sunless outdoor units (lamp-lit) keep more: ambient 0.6, light maps 0.7.
  Local lights (torches, lamps, the flashlight) are untouched. A dark own look (fog luminance below 0.32, e.g.
  l6_ship_exterior's storm) is lifted by day toward it, at most x 2.2.
- Under water: the fog / water fog sets and TRU's water pass take the fog scale above; Enhanced water's medium
  (`shaders/uw_medium.glsl`, abyssal-garden's daylight constants) takes `TimeOfDayLight::medium` through
  `Underwater::light` / `WaterBlock::medium`, applied only to light the medium adds on its own: rgb (the fog scale
  without the day lift) x its in-scatter (agFogIn), the marine snow's ambient and the sky seen through Snell's window;
  w (the sun alone: its height and golden tint, 0 once it has set, so the moon draws no shafts; the day factor in
  sunless units) x the shafts (skipped at 0), the caustic pattern's contrast, the particles' sun highlights, the glint
  and tru.exe's light rays (Original water). agRelight keeps the medium's daylight terms (it takes their ratio), so
  TRU's own night-lit colour stays.
- Backdrop pass: a full-screen triangle multiplies the frame so far (the opaque exterior: sky panoramas, the clear
  colour) by the backdrop tint, then the blended exterior (dome clouds, cards, glows) draws tinted in its shader
  (`FrameBlock::backdrop`), then a star field (3D cell hash, one cell in 30, ~1.2 px stars, twinkle, fading at the
  horizon) and the moon disc (1 deg) with a glow are added under a coverage mask in the scene's alpha: the opaque
  exterior writes it from its own colour (clear blue sky lets stars through; painted islands, mountains and clouds,
  blue no stronger than red / green, hide them), the tint keeps it (cleared without exterior), blended exterior adds to
  it (stars x (1 - dst alpha)). Then the exterior's depth clear; without exterior the pass runs first. Same in the
  planar reflection. Stars and moon only under a clear sky (no Enhanced weather, no unit rain object).
- Far plane: Enhanced uses 200 000 units but never less than the unit look's (Original takes the look's): a nearer far
  plane cut l1_seatop's 240 000-unit sky dome and showed the clear colour through a round hole mid-view.

Limits: the cycle clock is not saved (it restarts at the native hour each session); generic-shaded fallback draws keep
their fixed lambert.

## Original Fidelity vs Enhanced (plan)

Two render modes share the scene graph and simulation; only the backend's frame graph differs.

**Original Fidelity** (`--preset original`; the purist reference for screenshots and regression comparisons. The
default preset is Enhanced: `GraphicsConfig::preset = "enhanced"`, src/config/Config.hpp:21-26)
- Reproduce TRU's Direct3D 9 output: the game's own shader programs (`shaderlib` sections in
  DRMs — 59 in `lara.drm`, **observed**) translated to SPIR-V/GLSL ("Original shaders" above; on by default in both
  presets), its material and blend states, fog, light rig and post effects, in gamma space unless research
  shows sRGB states [unknown: TRU's D3D9 sampler/render states not yet verified].
- Native resolution and aspect (Hor+ already, **observed**), high refresh rate decoupled from the
  simulation tick, anisotropic filtering. Nothing else changes the image.
- Verification: frame captures from the original game under the same camera, compared with
  `ou-imgdiff`-style metrics plus side-by-side review.

**Enhanced** (the default preset; every feature switchable, GL + Vulkan)
- Linear-space lighting, higher-precision shadows, MSAA/TAA, SSAO, HDR output.
- Enhanced water (both backends): waves, refraction, depth absorption, SSR reflections, foam,
  caustics, interactive ripples and splashes, underwater fog ("Water" above).
- Optional ray tracing on hardware exposing `VK_KHR_ray_query` + `VK_KHR_acceleration_structure`:
  RT sun shadows and water reflections via ray queries in the raster pipeline, shadow map as
  fallback (implemented, "Ray tracing" above); RT AO + one-bounce sun GI ("RT AO / GI").
- Any enhancement must be switchable per feature so a difference can be traced back to it.

The OpenGL backend stays the portability/reference path for Original Fidelity; Enhanced
features land in Vulkan first.

## FSR upscaling + frame generation (Vulkan only; `graphics.upscaler off|fsr|fsr4`, `--upscaler`)

AMD FSR SDK **2.4.0** (ffx-api) built from source (`third_party/fidelityfx-sdk/README.md`): FSR 3.1.6 upscaler and
FSR 3.1.6 frame generation, Vulkan backend, providers linked statically. OpenGL ignores it ("FSR: Vulkan only" in F1).
The open part has no build system, no shader permutation headers / generator and HLSL-only shaders; we build it with our
CMake and DXC (`tools/ffx_shaders.py`). The Vulkan frame-generation swapchain is Win32-bound, so presentation is ours.

- **FSR 4.1.2 INT8** (`fsr4`): AMD's machine-learning upscaler, its full INT8 network (`FSR4-i8`, AMD's choice for RDNA 3).
  AMD ships it for Vulkan only as a Windows DLL; `third_party/fsr4up-vk` records the same passes natively over the shaders
  and weights the build takes from that DLL. It is a second provider of the ffx-api, chosen by version id, with the same
  inputs, jitter and output as FSR 3.1 except that no reactive mask is drawn or read. Its extra sRGB colour flag is left
  off: [O] with it the still l2_cliffclimb deck was further from native (16x16 block error, native AA 0.62 against 0.38,
  balanced 0.91 against 0.69 of 255), equally sharp and stable, and no better in motion. Frame
  generation stays FSR 3.1.6. It needs FP16, INT8, integer dot products, 32-wide compute subgroups and extended storage
  image formats (`vkfsr::probeFsr4`) and an even output size. Where it cannot run, or a dispatch fails, FSR 3.1 runs
  instead, the saved setting stays, and F1 and stderr say why. `OU_VK_NO_FSR4=1` disables it. Cost [O] (2026-12-21,
  RX 7900 XTX, RADV, l2_cliffclimb deck, 960×526 → 1920×1052, "FSR/end" GPU time): 1.89 ms against FSR 3.1's 0.38 ms.
  Validation reports the same harmless `OpImageWrite` texel-size message for its shaders as for FSR 3.1's.
- **Settings**: `graphics.fsr_quality` / `--fsr-quality native|quality|balanced|performance|ultra_performance` (render
  scale 1, 1/1.5, 1/1.7, 1/2, 1/3), `graphics.sharpness` / `--sharpness 0..1` (RCAS, default 0.5),
  `graphics.frame_generation` / `--frame-generation on|off` (needs FSR). Launcher: Graphics page. With FSR on, MSAA and
  FXAA are off (FSR anti-aliases). `OU_VK_NO_FSR=1` disables it.
- **Frame**: the scene (all passes incl. water, fx, post: fog, underwater, tonemap, brightness) renders at the render
  resolution with FSR's Halton jitter (`Camera::jitter`, applied to the generic and the translated programs'
  projections). Then a mask pass (`fsr_camera.frag`, `fsr_mask.*`) writes motion vectors (UV, previous − current,
  unjittered; RG16F): camera motion of every pixel from depth (previous view-projection × inverse of this frame's
  jittered one, multiplied in double: in float the world translation left up to a pixel of error in the distance that
  changed with each jitter phase, so a still camera's scenery shook in FSR's output), overwritten for meshes moved by `updateVertices`
  (CPU-skinned characters, animated objects; opaque and depth-writing submeshes; the pose the last frame drew is copied GPU-side into the mesh's
  `prevVertices` at the start of the frame, before the new upload lands — no CPU copy, no re-upload) — and
  reactivity (R8, max-blended): blended submeshes that do not write depth 0.9 × alpha (depth writers — blend modes 2-3,
  foliage — have valid history; marked reactive, the cliff plants of l2_cliffclimb shimmered), Enhanced water 0.6, original fx sprites
  (`fsr_fx.frag`: alpha blend → alpha, additive / subtract → max(rgb · a), multiply → |rgb + a − 1|) and the splash fluid
  (`fsr_splash.frag`) 0.9 × their coverage, rain / snow 0.9 × the post pass's precipitation coverage
  (`fsr_weather.frag`, `atmosphere.glsl` `ouPrecipitation`). The reactive draws are skipped when the provider does not
  consume a reactive mask (ffx resource-requirements query; FSR 3.1 takes it as optional input). The upscaler context
  carries `ffxCreateContextDescUpscaleVersion` (SDK 2.1+ contract). The post pass writes `fsrInput_` (LDR,
  display-referred), FSR upscales into an RGBA8
  image, which is blitted into the swapchain; the UI / HUD / overlay is drawn after the upscale at display resolution.
  Depth is standard (0 near, 1 far, finite far plane). Exposure 1 (input already tonemapped). Camera cuts
  (> 500 units or > 45°) reset the history.
- **Frame generation**: per frame, FSR FG prepares from depth + motion and interpolates between the previous and this
  frame's HUD-less upscaled image; the UI is drawn on both. A present thread (started with the first generated frame;
  afterwards every present goes through it, in order) presents the generated image no earlier than half an interval after
  the previous real one, then the real one half an interval later, so the render thread goes straight on with the next
  frame. Interval = 0.9/0.1 moving average of the render thread's frame time without its waits for swapchain images
  (counting those would lock the pacing at any interval it once had). While further frames are queued the thread presents
  without waiting. Queue submits / presents and swapchain acquires share one mutex (Vulkan external synchronisation);
  acquires poll with timeout 0 under it, so the render thread never blocks inside the driver on an image only the present
  thread can free; device-idle waits drain the present queue first. The swapchain gets minImageCount + 2 images. Each
  frame shows the previous real frame's successor half a frame late (latency +½ frame).
- **Performance** (`tests/replays/ballcourt_door_lever.txt` in l4_ballcourt, 400 frames, `OU_VK_PRESENT_STATS=1`, no vsync, RT on, RX 7900 XTX):
  `perf` showed the game CPU-bound at 21.7 fps (1440p native) on three things, all fixed: CPU skinning of every
  enemy every frame (32 % of the main thread; now enemies outside the view cone beyond 1500 units keep their pose, and
  single-bone vertices reuse one world × palette matrix per bone, bit-identical), compiling the translated programs'
  shadow-map / ray-traced variants on first draw (29 %; now at upload, in parallel), and `updateVertices`' per-call
  fence wait (now recorded into the frame). That made it GPU-bound; per-pass GPU timestamps (`OU_VK_PRESENT_STATS`) then
  showed, at 1440p native: scene 11.0 ms (8 of them ray-traced sun shadows), shadow map 3.4 ms, uploads + BLAS refits
  1.7 ms. Second round, all output-identical:
  - shadow cascades skip meshes whose bounding sphere misses the cascade's x/y clip range (`outsideOrtho`; GL too):
    3.4 → 1.0 ms;
  - per-frame BLAS refits / rebuilds batched into as few `vkCmdBuildAccelerationStructuresKHR` calls as the shared
    scratch holds (was one build + two barriers per mesh): 51 → 58 fps;
  - the visible enemies' meshes skin on worker threads, uploads stay in order on the render thread (GL 51 → 65 fps);
  - translated pipelines for the current RT / shadow settings are created on worker threads before the first frame
    that can draw them (after upload or a settings change), not on first draw: with cold driver and pipeline caches the
    p99 present interval drops 25.8 → 19.3 ms; the original light set is computed once per mesh and frame, not per
    draw, by insertion instead of `std::sort`;
  - level load: resource relocations are scanned linearly instead of building a map per lookup (l4_ballcourt load
    19 → 13 s).
  Host-visible VRAM staging for the vertex uploads was tried and rejected (GPU copies 1.7 → 0.4 ms, but the CPU writes
  dropped 58 → 39 fps). Presented frames per second over the 400 frames, before (58c5aeb) → after:

  | Scene / output | Native | FSR Quality | FSR Performance | Quality + FG (presented; real = half) |
  |---|---|---|---|---|
  | l4_ballcourt 2560×1440 | 49.9 → 67.2 | 59.1 → 83.2 | 65.1 → 93.8 | 110.8 → 151.0 |
  | l4_ballcourt 3840×2160 | 35.8 → 44.0 | 46.9 → 61.8 | 55.4 → 76.5 | 84.2 → 104.2 |
  | l4_pool 2560×1440 | 269 → 445 | 258 → 411 | 269 → 445 | 395 → 576 |
  | l4_pool 3840×2160 | 222 → 328 | 211 → 309 | 231 → 346 | 271 → 354 |

  (l4_pool: `--spawn -6045,-6100,2844,-90` + `tests/replays/pool_gadgets.txt`; ~2 ms of GPU work, CPU-bound, so FSR
  only adds its own cost there.) Frame generation costs about 1 ms of real frame time (l4_ballcourt 1440p: 83.2 real
  fps without, 75.5 with) and doubles presented frames. Original preset with FSR off, and the Enhanced defaults on
  Vulkan, are byte-identical before / after (ou-imgdiff, frame 240 of both replays, GL and Vulkan: mean 0.000).
- **Texture mip bias**: with FSR active the scene's texture and material sets sample with a second sampler biased by
  log2(render / display width) − 1 (AMD's FSR guidance: −1.58 Quality, −2 Performance), so upscaled textures keep
  display-resolution detail; recreated with the swapchain, native rendering keeps the unbiased sampler (and so do the
  RT alpha tests).
- **Diagnostics**: F1 line `FSR 3.1.6 quality 1280x720 -> 1920x1080 | frame generation on, FG 3.1.6 (N generated)`.
  The overlay's FPS counts presented frames, generated ones included, with the real rate after it
  (`398.4 FPS (199.2 rendered)`); FG costs ~1.9 ms GPU per real frame at 2160p (l2_cliffclimb, FSR balanced, RT full:
  122 real fps without, 94 real / 188 presented with).
  `OU_VK_PRESENT_STATS=1` prints presented images/s, present spacing (mean / median / sd / p99, alternating intervals)
  and the render thread's per-frame fence / acquire waits and `vkQueuePresentKHR` time at exit, and the GPU time per
  frame of vertex uploads + BLAS refits, TLAS update, shadow map, scene, FSR masks + post and FSR / FG (timestamp
  queries); with OpenGL it prints presented frames per second. `OU_VK_CAPTURE_DIR=dir`
  writes every presented image (`NNNNNN-real.ppm`, `NNNNNN-gen.ppm`).
- **Known gaps**: translated vertex animation (wind) has no motion vectors; ray-traced sun shadows remain the largest
  GPU cost (~8 ms of l4_ballcourt's 1440p frame). Khronos validation reports upstream SDK issues only: the FG pass writes a
  3-component texel to the RGBA8 output (`VUID-vkCmdDispatch-OpImageWrite-08795`, harmless on RADV), and the upscaler's
  storage images declare `Rg32f` / `R32f` formats over our R16G16 / R16 float images (warnings, once per pass at start); SDK patch 6 (8
  queued frames) fixed FG destroying image views still in flight. Unsupported devices (no formatless storage images, compute derivatives, independent blend,
  subgroup ops) or a build without DXC fall back to native rendering with the reason in F1.

## Anti-Lag (Vulkan only; `graphics.anti_lag`, `--anti-lag on|off`, default off)
AMD Anti-Lag through `VK_AMD_anti_lag`: the driver delays the CPU at the start of a frame so input is sampled closer to
when the GPU gets to it, instead of the frame waiting in the queue. Launcher: Graphics page checkbox; in game: DISPLAY
SETTINGS > UPSCALING > AMD ANTI-LAG (dim without the extension); F1 shows `Anti-Lag on|off|unavailable` in the renderer
line. The extension is enabled at device creation whenever available (`ou: AMD Anti-Lag available` on stderr), so the
setting switches live; off, nothing calls `vkAntiLagUpdateAMD` after one OFF update.
- **Is this Anti-Lag 2?** Yes. Anti-Lag 1 is driver-side and needs no game code; Anti-Lag 2 is the game-integrated
  API, and `VK_AMD_anti_lag` *is* its Vulkan form: the game calls `vkAntiLagUpdateAMD` with an INPUT marker before it
  samples input and a PRESENT marker when the frame's work is queued, with a frame index. That is what the renderer
  does (`AntiLagMarkers`), so the driver can sleep the CPU exactly where input is read.
- **Where the extension comes from** (checked on Mesa 26.3.1 / RADV, RX 7900 XTX): RADV exposes `VK_AMD_anti_lag`
  natively (`radv_AntiLagUpdateAMD`, built on the shared `vk_frame_pacer`). Mesa 26.2 and older provided it through the
  implicit layer `VK_LAYER_MESA_anti_lag` (needs `ENABLE_LAYER_MESA_ANTI_LAG=1`); that layer no longer exists in 26.3,
  and `createInstance` still requests it by name when a loader lists it. AMD's proprietary driver exposes the extension
  itself.
- **How the driver counts**: by `vkQueuePresentKHR`, not by our markers. RADV 26.3: each present opens a frame
  (8-slot ring), the submits until the next present belong to it, finished frames are evaluated at each INPUT (frame
  time + queuing delay -> sleep deadline); when the ring is full it just stops timing (no crash). It ignores the
  PRESENT stage and `frameIndex`. The 26.2 layer took a ring slot per present, freed only by INPUT, and wrote through
  NULL when presents outran INPUTs (SIGSEGV in `anti_lag_QueuePresentKHR`).
- **Markers**: `Renderer::beginInput()` (INPUT stage) runs in ou-game's loop right before `SDL_PollEvent`, so the wait
  comes before input is read. PRESENT is sent in `present()` on the render thread after the frame's submits. Sequencing
  lives in `src/render/vk/AntiLag.hpp` (`AntiLagMarkers`, tested by `ou_anti_lag_tests` against a model of the 26.2
  layer's ring, the strictest accounting).
- **One INPUT per present loop turn**: present loops nested in one main-loop iteration (in-engine cinematics, the
  loading screen) never call `beginInput()`, so `present()` sends an INPUT of its own for any present that has none;
  every present is covered by an INPUT.
- **Frame generation**: stays ON with Anti-Lag. The frame's INPUT/PRESENT pair covers both of its presents (generated
  image, then the real one), so a driver sees at most two presents per INPUT: within the ring on every driver. With
  RADV 26.3 the generated present opens a frame with no submits; it measures no frame time (ignored) and only pulls the
  queuing-delay estimate toward zero, i.e. slightly earlier sleeps, never a crash. The present thread presents behind the render
  thread's next submits, so a driver frame can mix two renderer frames; the pacer averages them out.
- The mode follows the previous `drawFrame`'s `FrameOptions::antiLag` (one frame behind a menu toggle). `maxFPS` = 0.

## Strand hair (Vulkan only; `graphics.hair original|low|medium|high|ultra|cinematic|adaptive`, `--hair`, QUALITY > HAIR QUALITY)
Simulated strand hair for Lara in the style of AMD TressFX. Start at `docs/hair/TRESSFX_5_INTEGRATION.md` (how to try
it, settings, build and hardware needs, links to every hair document). Status per feature:
`docs/hair/TRESSFX_5_FEATURE_PARITY.md`; open items: `docs/hair/KNOWN_ISSUES.md`. Design and naming:
`docs/hair/ENGINE_ARCHITECTURE.md`; Lara's original hair: `docs/hair/LARA_GROOM.md`. Lara's groom is generated per outfit
at the level load (`hair::Controller::useOutfit`, cached per outfit; `--hair-groom FILE` loads a groom file instead),
simulated on the GPU every frame and drawn as camera-facing ribbons in play and in cutscenes.
- **Default `original`**: the game's own hair cards and no hair work at all (`FrameOptions::hair == nullptr`). OpenGL,
  a Vulkan device without support (`OU_VK_NO_HAIR=1` simulates one) or a runtime failure always fall back to it; F1 /
  `Renderer::hairStatus()` give the reason.
- **Hair style** (`graphics.hair_style ponytail|braid`, `--hair-style`, launcher "Hair style", in game pause > AUDIO/VISUAL >
  APPEARANCE): the braid instead of the ponytail, as strands or, with `original`, the Doppelgänger's braid mesh on Lara
  (`docs/hair/BRAID.md`). Outfit, hair style and hair quality switch live from APPEARANCE.
- **Settings** (`graphics` keys, CLI flags, launcher Graphics page rows): `hair`; overrides of the preset
  `hair_sim_rate` (60 / 120 / 240 Hz), `hair_iterations` (1–20), `hair_thickness` (0.25–4), `hair_collision`
  (`capsules` / `sdf`), `hair_transparency` (`opaque` / `blended`), `hair_shadows` (`off` / `map` / `deep`),
  `hair_wind`, `hair_wetness`, `hair_rt` (needs ray tracing on), `hair_budget_ms` (adaptive's GPU time target). 0 /
  `auto` / unset = the preset's value (`config::resolve`).
- **Per frame** (`hair::Controller`, `src/hair`): Lara's skin palette and world matrix of the frame being drawn (the
  ones the CPU skinning uses, play and cutscenes), her head wetness, the water surface over her head, the unit wind,
  and a reset on a level load, respawn, scene rebuild, outfit change, cutscene cut or a jump of more than 600 units.
  Nothing feeds back into the simulation: saves, replays and `stateHash` are unchanged, the original hair chain keeps
  running underneath.
- **Original hair cards** (`hair::stripLegacyHair`): the alpha-blended card submeshes (material 2406 in every outfit,
  found as the alpha materials skinned to the hair bones 113–152) leave the colour passes at the scene build while
  strand hair is active (`SubMesh::shadowOnly`). They leave every pass, RT included (Hidden), whenever `hair_shadows` is
  not `off`: the strands then cast the sun shadow themselves (cascades, PSSM tiles or the deep map, which RT sun shadows
  use too) and RT local-light rays and reflections see the hair BLAS. Switching back rebuilds the scene with the cards.
- **Vulkan passes** (`src/render/vk/VkHair.cpp`, `vkhair::HairRenderer`; `docs/hair/GPU_SIMULATION.md` §3): after the
  CPU-skinned uploads, per substep `hair_skin` → `hair_sim`, then (collision `sdf`) the SDF of a closed capsule proxy
  (`docs/hair/SDF_COLLISIONS.md` §3), then `hair_skin` render frames → `hair_follow`. The strands (guides + follow
  strands) draw as camera-facing ribbons pulled from the render buffers (`hair_strands.vert`, one triangle strip per
  strand). Each ribbon is at least one pixel wide with its coverage scaled down to match, decided once per strand (a
  stable dither), and the tip fades out. The number of strands drawn per view follows the hair's size on screen
  (`docs/hair/CONTINUOUS_LOD.md`); `adaptive` also scales it to `hair_budget_ms`. Passes: the sun cascades and PSSM
  spot tiles (`hair_shadow.frag`; with the deep shadow only the PSSM tiles), the depth pre-pass (`hair_prepass.frag`),
  the main pass and the planar reflection (`hair_strands.frag`: Marschner shading from `hair_shading.glsl` with the
  game's light rig and irradiance probes, no screen-space AO on the hair), then a soft pass that blends the strands'
  edges and tips over them without depth writes, and the FSR motion / reactive masks (`hair_motion.frag`). With
  `hair_transparency blended` (auto on ultra / cinematic) the main view instead draws the fully covered core opaque and
  the rest as an order-independent weighted blended fringe between two halves of the main pass (`docs/hair/OIT.md`).
  `OU_HAIR_DEBUG=guides|roots|colliders|lod|tangents|sdf` draws debug views over the hair (`hair_debug.vert`).
- **Deep opacity shadow** (`VkHairDeep`, `docs/hair/DEEP_SHADOWS.md`; `hair_shadows deep`, and `map` under RT sun
  shadows): a sun-aligned map around the head with 4 depth slabs. It gives the hair its self-shadow and casts a soft,
  semi-transparent hair shadow on Lara and the scene (`ouHairDeepT` in `sun.glsl`'s sun visibility), on the raster and
  RT paths alike.
- **Ray tracing** (`VkHairRt`, `docs/hair/RAY_TRACING.md`; `hair_rt`, on by default from high when RT is on): a
  procedural BLAS of tubes over a fixed strand subset, TLAS mask 16. Local-light shadow rays and reflection rays see it.
  Sun rays and RT AO / GI do not (the deep map covers the sun). The Enhanced ocean traces no reflection rays, so the sea
  does not show the hair.
- **GPU times**: VkHair times its own passes every frame (`hair::Status`, the adaptive preset's input);
  `OU_VK_PRESENT_STATS=1` or `OU_HAIR_PROFILE=1` print per-pass means at shutdown (`docs/hair/PERFORMANCE.md`). Shaders
  `src/render/vk/shaders/hair_*` (glslc, CMake `OU_VK_HAIR_SPV`).
- **Tests**: `ou_hair_tests` (CPU solver, groom, shading), `ou_hair_gpu_parity` (GPU solver vs `hair::RefSolver`);
  `ou-game --self-test-hair REPORT.json` / `--benchmark-hair REPORT.json` (ctest `game_hair_selftest`, label `hair`;
  `game_hair_benchmark`, label `perf`; `docs/hair/TEST_RESULTS.md`).

## Portal clipping (GL + Vulkan; `FrameOptions::unitClips`, RenderCommon `portalClips`)

tru.exe binds every stream portal (0x5CEC60 / 0x5CF070) as a `cdc::ScenePortal` of its unit's cell group, so a
neighbour unit is only ever seen through its portal. ou-game streams neighbours in and relocates them (docs/formats/
LEVELS.md "Streaming"), and draws them the same way:

- `StreamedScene` records each loaded unit's scene mesh range; `app::unitClips` turns the units' `StreamUnitPortal`
  quads (+0xB0, offset by the unit's relocation) and normals (+0xF0, pointing into the owning unit) into
  `render::PortalUnit` links, for ou-game frames and cinematics alike.
- `portalClips` walks depth first from the camera's unit through the portals that face the camera; each unit gets the
  union of its paths' screen rects (the quad clipped to the near plane, projected, intersected along the path).
  Units no path reaches get an empty rect and are not drawn. A camera inside a portal's box (2 × near plane), or
  behind one of its own unit's portals within 1500 units of the quad [I: the third-person camera trails Lara by a few
  hundred units while she crosses], sees that neighbour whole; behind it farther away the portal is back-facing
  (l1_seatop's sky portal to l1_cineseatop).
- Both renderers drop hidden units' draws and set the clip as the scissor (grown by a pixel) for the scene, depth
  pre-pass, screen-reader (TRU water), Enhanced water and FSR reactive-mask draws. Shadow maps and ray tracing still see
  every loaded unit (off-screen casters), and meshes outside the ranges (Lara, guns, effects) are unclipped.
- Effect [O]: ch1's start no longer draws l1_cineseatop (relocated by (−166366, 0, −2); its glass dome and yacht hung
  in the western sky over the sea). The l4_pool ↔ l4_ragnarok_room doorway and l2_junglehub render as before.
- Cost [O] (`--chapter N --width 2560 --height 1440 --no-vsync --no-overlay --render-hz 60 --frames 600`, mean ms
  before → after, same host load; other agents were running, so absolute times are above the sweep's): ch1 Vulkan
  6.34 → 6.09, GL 7.19 → 6.75; ch2 Vulkan 17.6 → 16.5, GL 9.18 → 7.77; ch4 Vulkan 15.6 → 15.3, GL 6.92 → 7.18. The
  walk and per-mesh clip lookup are within noise; hidden neighbours save their draws.
- Neighbour exteriors [O static + Wine]: a unit's exterior terrain groups (cell group +0x14, byte 0 bit 0x10) are drawn only
  for the current level. The cell drawable culler (scene +0x7C; in cutscenes 0x8B3BB0 forwarding to the game's 0x8AA884,
  slot 1 0x5C5B80) returns false at 0x5C5D46 when an exterior group's unit (+0x34) is not GameTracker +0x34 (0xE7F0BC); it
  also skips groups with bit 4 and stream units with +5 set (unit table 0xDBAB40, 0xD8 bytes each). Wine 030_med_yacht
  frame 251 (detour on 0x568580, the per-cell draw): in the sea-top exterior cell, l1_seatop's exterior entry is
  submitted, l1_cineseatop's is not. `portalClips` takes the current unit (`World::currentUnit`, the unit Lara is in) and
  appends a hidden clip for every other unit's `PortalUnit::exteriorMeshes` (from `SubMesh::exterior`); `clipIndex` takes
  the last clip that holds a mesh. Effect [O]: the blue sky rectangle over the horizon in 030 frame 251 (l1_cineseatop's
  exterior, section 7996 vb 1) is gone; gameplay frames (l2_cliffclimb VK + GL, l3_main_bedroom) unchanged. Test
  `PortalClips.OnlyTheCurrentUnitDrawsItsExterior`.

## Culling (GL + Vulkan; `graphics.culling off|basic|full`, `cull_distance`, `cull_pixels`, `--culling`, `--cull-distance`, `--cull-pixels`)

`FrameOptions::culling`; the camera passes only: shadow maps cull against their own volumes and ray tracing keeps the whole
scene. Default `basic`.

- **basic**: each camera view (main, AO pre-pass, water, planar reflection, monitor view) tests mesh bounding spheres with its
  own camera and target height (`render::culled`): frustum, `cull_distance` (0 = no limit) and `cull_pixels`, the smallest
  projected diameter (unset: 1 with Enhanced, 0 with Original). The sphere grows by what the vertex programs add
  (`original::vertexMotion`, `waveReach`): wind, the sum of c25 and c26.x times the mesh scale; sea waves, 2 x the sum of
  c63; Enhanced water surfaces 5 m [I]. The reflection plane is chosen from all meshes, culled or not.
- **full, Vulkan** (`vk/VkCull.cpp`, `shaders/cull.comp`): submeshes are cut into clusters of 64 consecutive triangles
  (`render/Clusters.hpp`: box, sphere, normal cone). Compute passes test the clusters (frustum, cone, depth pyramid), then
  their triangles (back faces, off screen, between pixel centres), and write the surviving indices in the original order
  plus one `vkCmdDrawIndexedIndirect` per submesh: every draw has its own push constants and textures, so they cannot share
  one. Only draws whose vertex program is proven to be WorldViewProject x position take part (`sm3::plainPosition` runs
  it on the CPU); meshes moved by `updateVertices` skip the cluster bounds.
- **Occlusion, Vulkan**: two passes in the depth pre-pass (AO or RT on). Early draws the clusters visible last frame, the
  pyramid (farthest depth, sides rounded up to powers of two) is built from it, late retests everything and draws what
  came into view, in the same frame. What the early pass drew is always shaded, even if the pyramid now hides it: its depth
  is already in the target. Without a pre-pass it stays off: colour drawn in two passes reorders coplanar surfaces.
  In the pre-pass that order still picks the AO normal where surfaces coincide (at most 8 pixels of 960 x 540).
- **full, OpenGL**: occlusion queries only (no clusters, no indirect draws), in frames with the AO pre-pass: depth of up to 16
  large solid occluders, a conservative query on the box of every other interior mesh of 1500+ indices, then the main pass from
  a clear depth buffer in its original order with conditional rendering.
- `OU_CULL_STAGES` (Vulkan, a sum of 1 frustum, 2 clusters, 4 triangles, 8 occlusion) replaces the setting's stages, `OU_VK_NO_CULL=1`
  disables the GPU part, `OU_VK_PRESENT_STATS=1` prints the triangles tested and drawn.

Mean frame time in ms [O], RX 7900 XTX, 1080p, Enhanced, RT full, turning camera, 300 frames, mean of two runs:

| Spot | off | basic | + clusters, triangles | full (+ occlusion) |
|---|---|---|---|---|
| l3_main_bedroom | 2.89 | 2.86 | 2.86 | 3.07 |
| l2_junglehub | 8.07 | 7.38 | 7.42 | 7.71 |
| l4_ballcourt | 7.66 | 7.09 | 7.16 | 7.46 |
| l2_cliffclimb deck | 7.68 | 7.29 | 7.26 | 7.44 |
| l4_trailstart | 6.86 | 6.56 | 6.57 | 6.79 |

`full` draws 190k of junglehub's 526k submitted triangles, but triangles are not what these frames wait for: the
second pre-pass and the pyramid cost more than the hidden triangles did. It may pay on slower geometry hardware [I].

OpenGL [O], Enhanced, 1080p, level start, median of 5 runs, off / basic / full: l2_junglehub 7.34 / 6.38 / 6.49 ms, l4_ballcourt
6.34 / 5.54 / 5.60, l3_main_bedroom 3.01 / 2.84 / 2.88, l2_hubhall 9.73 / 9.18 / 9.04.

**Light clusters**: the loops over the whole light table run only at ray hits (GI, probe volume, reflections), on or off the
screen. So the clusters are world cells: 16 x 16 x 8 of 800 units around the camera, plus one for everywhere outside, each
with a 64-bit mask of the lights whose sphere and cone reach it (`render/LightGrid.hpp`). The CPU rebuilds them when a light
moves or the camera enters another cell. Same picture; 37 -> 3.9 lights per GI hit in l3_main_bedroom, 0.005-0.07 ms a
frame. `OU_VK_NO_LIGHT_CLUSTERS=1` turns it off.

## Visual sweep (2026-10-29)

Captures [O]: `ou-game` Release (HEAD 1550709 + the fixes below), 1920×1080, 120 frames, every `--chapter 0-8` start plus
l3_main_bedroom, l1_seafloor, l1_kraken_room, l2_junglehub, l2_norsehall, l2_puzzleroom, l3_chapel, l4_ballcourt, l4_pool,
l4_temple, l5_valaskjalf, l5_valgrind, l6_ship_engine_hall, l7_arctic_sea, l7_helheim01, l7_yggdrasil_end (spawns from
docs/GAMEPLAY.md and tests/replays, else the unit's first intro); Vulkan default Enhanced under the Khronos validation layer
and OpenGL `--preset original`; invisible kwin_wayland sessions; screenshots viewed, kept privately
(openunderworld-work/vs/out). Compared with screens/chapters/orig_ch*.

| Unit | Issue | Severity | Cause | Status |
|---|---|---|---|---|
| l4_pool (Vulkan) | device lost / crash on entry | critical | Enhanced water ripple texture lived in `sceneMemory_`, which `destroySceneResources` reset without destroying the image; the next scene reused it on freed memory | fixed |
| l1_seatop, l1_seafloor, l7_arctic_sea (Vulkan) | validation errors every frame (VUID-VkImageMemoryBarrier2-image-01932, vkCmdCopyBufferToImage-dstImage-07966) | high | same as above | fixed; all 25 Vulkan runs validation-clean (only the host's unrelated lsfg loader-layer messages remain) |
| l1_seatop, l2_cliffclimb (OpenGL) | no sea: grey/beige fogged seabed to the horizon | high | 94ed091 removed 9cb8444's misplaced `drawScreenReaders` call but never re-added it, so GL skipped every back/depth-buffer reading submesh (TRU's water) | fixed; also `fillFrame(…, flipY = true)` for GL's bottom-up screen copies (ScreenExtents c51 sampled them upside down) |
| l1_seatop (both) | l1_cineseatop's glass dome and yacht hanging in the western sky; its sea plane (z 1671, 2 units under l1_seatop's 1673) z-fighting with l1_seatop's west of x −65052 | high | l1_cineseatop is a portal neighbour relocated by (−166366, 0, −2) whose portal is a 6300² quad in the sky at x −71582; tru.exe draws neighbours only through their portals, we drew every loaded unit whole | fixed: "Portal clipping" above (far-west views at x −60000 / −100000 [O]: dome, yacht and its sea gone, GL and Vulkan) |
| l1_seatop (both) | patches on the sea around the yacht; light streaks | high | Translated shaders read D3D9 `vFace` inverted: every cdc two-sided shader negates its normal for vFace ≥ 0 (`cmp r, vFace, -v, v`, 23 sites surveyed, none the other way), so vFace ≥ 0 is the side away from the cdc front; the sea (normals +z, CCW up) therefore ran its underside branch from above: refraction of the full back buffer within c117.zw 300..6300 of the camera, showing l1_seafloor's backdrop terrain 5621 (grey), its seabed (teal) and the clear colour (streaks). From above tru.exe takes the lit branch, whose refraction is limited to 600 units of scene depth under the surface (c123.xy) × 0.4, so the seabed 39 000 units down never shows. One root cause, no backdrop / portal rule needed (the portal to l1_seafloor stays bound) [O: stern captured live, `o_s1`; ours with vFace flipped dark and uniform, GL + Vulkan, Original + Enhanced water, viewed] | fixed: `ShaderTranslate` vFace = gl_FrontFacing ? −1 : 1 |
| l2_junglehub start (Enhanced) | whole ledge in sun shadow, map and RT alike | high | tru.exe queues a drawable for its shadow pass (pass 2, 0x505D80) only when its material blob +0x44 has 0x40000000 and blend mode +0x38 < 4; terrain groups also need group +0x0C bit 2 clear (models 0x50F7C0, terrain 0x511E20) [O decompile]. The casters over Lara were l2_junglehub's backdrop cards 10539-10542 (+0x44 0x10000000), the additive light card 10641 and l2_cliffhall_b's tree IMFs (trunk 8269 0x90000000, leaves 8268): none cast in tru.exe. Original with `EnableShadows` 0 vs 1 at the start [O]: ledge lit, a few cast shadows | fixed: `SubMesh::castsShadow` (GL + Vulkan shadow maps skip non-casters, RT shadow rays pass through them, reflections still see them); ledge lit as the original (GL + Vulkan RT, viewed). Separate gap [O]: the temple behind the start pillars is missing in ours (ours shows the backdrop card 10540 there) — open |
| l7_arctic_sea / ch7 start | Enhanced: flat teal, ruins invisible at the start frame; Original (GL): no underwater tint at all vs the blue orig_ch7 | medium | the original's full-screen water pass, water fog and screen filters were missing; our Enhanced absorption replaced them | fixed: "Under water" above (ch7 start blue in GL Original and Vulkan Enhanced, viewed beside orig_ch7) |
| l1_seafloor | very bright saturated cyan in both presets | medium | the same missing water pass | colour fixed ("Under water"; at tru.exe's camera −44357, −14000, 3792: original 27 / 58 / 76, GL 27 / 61 / 73, Vulkan 26 / 58 / 71 at the screen centre). The "missing reef rock" was a coordinate mismatch, not missing geometry [O]: after `goto l1_seafloor` tru.exe's instances sit at DRM + (−28128, −13274, −6200) (183 l1_seafloor intros matched by uid, `wmem inst`), so tru.exe's camera (−44357, −14000, 3792) is ours (−16229, −726, 9992); there our scene shows the same pillar, mound and right-hand reef as `caps3/o_e1.png` (GL + Vulkan, viewed). Remaining difference (still open, 2026-10-29 SeaShadowFix): the mound's dense vegetation (IMF anemone / caulerpa / seaweed groups, opaque-texture `bend_kelp_*` objects, mode 3) is sparse and washed out in ours; writing depth for blend modes 2-3 (tru.exe puts modes < 4 into its depth lists) did not change it. The kelp was invisible: the bend_* foliage VS reads SkinMatrices bone 0 (c85-c88) statically and we uploaded zeros, collapsing it to a point; fixed with identity rows and a zero bend vector (rest pose, no sway) — kelp columns now stand on the mound (GL + Vulkan, viewed beside `caps3/o_e1.png`); the original's kelp sways [I] |
| l2_junglehub start, l2_norsehub, l2_cliffhall_b, l3_main_hall, l4_traprooms | temple / rooms hidden behind painted backdrop cards (junglehub: card 10540) | high | the cards are the units' exterior terrain (cell group +0x14), which tru.exe draws in the far 2 % of the depth range (PCRenderTerrain +0xC8 → 0x51D0A0; +0xC8 read from tru.exe memory at the junglehub start [O]); we drew them in place, and junglehub's is a 3072-unit cylinder round the start | fixed: exterior submeshes drawn first, then a depth clear (GL + Vulkan, not ray-traced); junglehub start viewed beside the original (`screens/seashadow/oj2_start.png`): temple, trees as the original. Survey of the 18 units with exterior terrain: these five changed, l1_seatop / ship / arctic sea unchanged. l2_hubhall's default spawn renders empty before and after (portal clip, open) |
| l2_junglehub canopy (both) | grey speckled rock sheets hanging among the trees above the hub | medium | they are shadow-only terrain groups (group +0x0C bit 1, material 10914): tru.exe's colour pass 0x511810 skips them, its shadow pass 0x511E20 keeps them [O decompile] | fixed: `SubMesh::shadowOnly` not drawn, still a caster (shadow map, RT shadow rays); viewed GL before/after and Vulkan (validation clean) |
| l2_hubhall default spawn (both) | empty frame (only a far character) from tick ~62 | high | an uber object's 1 s timer (before the joint simulation) fired the shiva-scales reveal: l2_puzzleroom camera spline 4, 30000 units away inside l2_puzzleroom; the portal walk started from Lara's unit (hubhall), whose portals clip the puzzleroom away from there | fixed: portal walk from the spline's unit (`World::cameraUnit`); the reveal (forced at tick 30) shows the puzzleroom statue in GL and Vulkan (validation clean). The timer no longer fires it (joint range watches) |
| exterior units with planar reflections (both) | exterior terrain drawn in place in the reflection pass, able to occlude reflected geometry | low | the reflection pass (0x5CE800 in tru.exe) reused the draw order without the main pass's depth clear after the exterior draws | fixed: same exterior-then-depth-clear in the GL and Vulkan reflection passes; A/B over the 18 exterior units' default spawns plus l1_seatop / l2_cliffclimb / l7_arctic_sea: no visible change at those views (the only exterior + reflecting-water unit, l1_seatop, has a sky dome enclosing the scene) |
| l2_norsehall, l2_puzzleroom (Enhanced) | much darker than Original (statues in shadow) | low | same caster rule as l2_junglehub [I] | caster rule applied, not re-viewed |
| l5_valaskjalf (Enhanced) | snow falls inside the hall | low | weather `auto` covered the whole unit; the original's snow is only its `fx_snow_falling_*` emitters | fixed: snow only inside the emitters' columns ("Weather"). The sweep spawn (6981, −91555, −11378) lies 3000 units from column 6907 (z −6578, under the broken roof), so it still snows there, more sparsely toward the edge [I: no original capture of this spot] |
| others (ch0, ch3–ch6, ch8, bedroom, kraken, chapel, ballcourt, temple, engine hall, helheim, yggdrasil, valgrind) | none obvious; GL Original and Vulkan Enhanced agree | — | — | — |

Frame times [O] (`--chapter N --width 2560 --height 1440 --no-vsync --no-overlay --render-hz 60 --frames 600`, Release,
RX 7900 XTX / RADV + radeonsi, mean (p95) ms, fps = 1000 / mean; Vulkan default Enhanced with RT, OpenGL default
settings):

| Chapter start | Vulkan Enhanced | fps | OpenGL | fps |
|---|---|---|---|---|
| 0 l3_main_bedroom | 2.24 (2.39) | 446 | 1.86 (2.09) | 537 |
| 1 l1_seatop | 5.84 (4.88) | 171 | 4.15 (4.10) | 241 |
| 2 l2_cliffclimb | 8.93 (9.51) | 112 | 4.80 (5.02) | 208 |
| 3 l3_caverns_start | 3.50 (3.75) | 286 | 2.68 (2.77) | 373 |
| 4 l4_trailstart | 10.60 (11.58) | 94 | 4.13 (4.78) | 242 |
| 5 l5_startsnow | 8.30 (3.04) | 120 | 4.84 (2.84) | 207 |
| 6 l6_ship_exterior | 6.74 (14.92) | 148 | 4.52 (4.61) | 221 |
| 7 l7_thin_ice | 3.85 (4.09) | 260 | 3.48 (3.95) | 287 |
| 8 l7_himalaya_end | 2.37 (2.50) | 422 | 2.29 (2.39) | 437 |

The first 600 frames include each start's cutscene / fade-in and streaming hitches (mean above p95 in ch1/ch5).

## Performance pass (2026-10-30)

Measured [O] with Release builds, the user's config (Vulkan, Enhanced, 3840×2160, vsync off, RT full / medium =
2 rays/px, FSR balanced, Enhanced water high, atmosphere high, shafts, effects, shadows), invisible
`kwin_wayland --virtual` at 3840×2160, `--render-hz 60 --no-overlay`, `OU_VK_PRESENT_STATS=1`; RX 7900 XTX, RADV Mesa
26.2.5. "Frame" = ou-game's `frame time mean / p95` (wall time per frame after 30 warm-up frames, ticks + draw); GPU
segments = the last 500 timed frames (the stats line now prints the whole run and the last 500; the scene is split into
planar reflection, scene draws, copies, water, fx; FSR masks are timed apart from the post pass). Chapter starts:
`--chapter N --frames 600` (gameplay after the start cinematic); spots: `--frames 400`.

| Spot | before: frame mean / p95 ms (fps) | after | GPU scene ms before → after | other GPU after (uploads+BLAS / TLAS / post / FSR) |
|---|---|---|---|---|
| ch0 l3_main_bedroom | 2.55 / 2.88 (392) | 2.52 / 2.94 (397) | 0.79 → 0.70 | 0.55 / 0.13 / 0.09 / 0.75 |
| ch1 l1_seatop | 9.58 / 10.10 (104) | 6.81 / 7.41 (147) | 4.25 → 1.61 | 1.04 / 0.19 / 0.57 / 0.73 |
| ch2 l2_cliffclimb deck (cliff) | 12.29 / 14.01 (81) | 5.88 / 7.47 (170) | 9.14 → 2.84 (+0.36 water) | 0.68 / 0.16 / 0.54 / 0.76 |
| ch2 yacht cinematic (whole run, GPU) | — | — | 18.24 → 5.27 | |
| ch2 deck facing the sea (`--camera`) | 8.00 / 9.37 (125) | 5.11 / 6.56 (196) | 3.59 → 1.71 | 1.08 / 0.17 / 0.58 / 0.72 |
| ch2 reef, looking up to the sun | 17.24 / 19.06 (58) | 6.73 / 8.02 (149) | 13.03 → 3.21 | 1.07 / 0.17 / 0.90 / 0.74 |
| ch2 reef, looking down | 11.29 / 12.93 (89) | 6.83 / 8.12 (146) | 6.75 → 2.72 | 1.09 / 0.18 / 1.42 / 0.78 |
| ch3 l3_caverns_start | 4.00 / 5.58 (250) | 3.55 / 5.15 (282) | 1.77 → 1.30 | 0.80 / 0.18 / 0.11 / 0.78 |
| ch4 l4_trailstart (motorcycle) | 35.07 / 35.66 (29) | 5.90 / 7.57 (169) | 22.05 → 3.50 | 0.68 / 0.15 / 0.33 / 0.78 |
| ch5 l5_valgrind_tunnel (motorcycle) | 40.20 / 36.05 (25) | 8.60 / 4.97 (116) | 2.44 → 0.87 | 0.76 / 0.22 / 0.34 / 0.79 |
| ch6 l6_ship_exterior | 5.88 / 7.51 (170) | 4.99 / 6.21 (200) | 1.60 → 1.18 | 1.28 / 0.24 / 0.27 / 0.74 |
| ch7 l7_arctic_sea | 7.96 / 9.43 (126) | 6.00 / 7.41 (167) | 3.60 → 1.63 | 1.51 / 0.17 / 1.39 / 0.74 |
| ch8 l7_himalaya_end | 3.38 / 4.99 (296) | 3.08 / 4.68 (325) | 1.20 → 0.70 | 0.66 / 0.14 / 0.46 / 0.72 |
| l1_seafloor | 6.12 / 5.84 (163) | 6.16 / 5.80 (162) | 1.21 → 1.19 | 1.01 / 0.20 / 0.66 / 0.76 |
| l4_ballcourt (`--spawn 17520,10383,2650,180`) | 30.92 / 33.65 (32) | 11.00 / 12.49 (91) | 22.72 → 5.49 | 2.09 / 0.18 / 1.45 / 0.81 |
| l2_junglehub | 109.76 / 118.22 (9) | 12.35 / 13.69 (81) | 101.58 → 7.93 | 1.64 / 0.18 / 0.71 / 0.79 |
| l6_ship_engine_hall | 3.69 / 5.09 (271) | 3.64 / 5.07 (275) | 1.02 → 0.97 | 1.16 / 0.18 / 0.13 / 0.75 |
| l1_kraken_room | 3.20 / 4.83 (313) | 3.57 / 5.19 (280) | 0.98 → 1.39 | 0.63 / 0.15 / 0.11 / 0.77 |

Root causes and fixes:
- **Non-casters in shadow rays** (the big one). Shadow rays rejected non-caster submeshes (`SubMesh::castsShadow`
  false: 1786 of l4_trailstart's 2996 traced submeshes, most foliage) one candidate at a time in the shader, so every
  ray walked through all of them. `buildRayTracing` now gives each mesh one BLAS / instance per ray mask (sun.glsl
  `kOuMask*`: 1 reflection rays, 2 water, 4 shadow casters); shadow rays use mask 4, and geometry is opaque whenever it
  needs no alpha test. l4_trailstart scene 17 → 6 ms, l2_junglehub 102 → 12.6 ms. Byte-identical where checked
  (l4_trailstart).
- **Overlapping per-mesh instances**: thousands of instances made rays descend into dozens of BLASes. Meshes never moved
  by `updateVertices` are traced through merged BLASes, one per mask and renderer part (`RtGroup`; keyed meshes outside
  parts and unkeyed meshes form one group each; mesh models as geometry transforms; records carry the transform for
  reflection normals). Their own BLASes are created but first built when a mesh moves (`evictStatic`: its merged
  geometries rebuilt with 0 triangles so record indices stay, TLAS rebuilt with the new instance list, sized for all
  instances up front; the group is rebuilt without it by the next upload, and its key stays out of merged BLASes).
  l2_junglehub 12.6 → 7.9 ms, l4_trailstart 6.2 → 3.5. Differs from per-mesh instances in ≤ 0.001 % of pixels
  (triangle intersection precision). l1_kraken_room's scene got 0.4 ms slower.
- **Batch LODs in the TLAS**: every LOD of a model was traced at once (enemies' three overlapping LODs: doubled
  shadows / AO). Static meshes at one LOD point with several ranges get one merged group per LOD; the groups and the
  moving meshes' instances get mask 0 while their LOD is out of range (`updateRtLods`, the raster passes' `lodShown`
  test from the same eye). A changed LOD rewrites the instance list and rebuilds the TLAS, never a BLAS. A lone LOD (a
  far cut-off: l4_ballcourt's plants) stays merged and traced past its range [I], as one instance per plant cost more
  scene time than it saved. l4_ballcourt 1080p RT full: 572 → 2843 instances (1853 masked), 18787 → 18284 geometries,
  scene 5.56 → 5.80 ms, frame 8.16 → 7.44 ms mean (uploads + BLAS 1.62 → 0.84 ms).
- **Motorcycle sound bank re-read every tick** (CPU 35 ms a frame in ch4 / ch5): `PlexBank::find` cached the miss for the
  engine DTP 13589 asked for before motorcycle.drm was added, so GameSound re-parsed and re-decoded the DRM every tick
  and the engine never sounded. `PlexBank::add` now drops cached misses for the ids it adds
  (test `AudioReal.BankFindsDtpAddedAfterMiss`).
- **Unchanged re-uploads**: bend plants re-deformed and uploaded every tick (l4_ballcourt: 333 meshes, 173k vertices;
  each a CPU deform, bounding sphere, GPU copy and BLAS refit) now upload only when their bend vectors changed, deforming
  on worker threads; scripted objects re-skinned every frame now only when their palette changed. l4_ballcourt BLAS
  refits 530 → 137 a frame, frame 12.6 → 11.0 ms. Plants at rest now get FSR's camera motion instead of their own
  (identical) vertex motion, which shifts FSR's output on them slightly.
- **Planar reflection pass in Enhanced**: the half-size scene redraw for reflecting materials ran although Enhanced water
  draws those submeshes itself (0.6–0.7 ms in ch2); skipped when no drawn reader remains.

Original preset (GL path untouched; Vulkan `--preset original --rt off --water original`, ch2 frame 300) is
byte-identical before / after. Not changed: the remaining RT cost is alpha-tested casters and traversal (l2_junglehub:
RT off 1.9 ms scene vs 7.9 with RT); FSR upscale ~0.75 ms at 4K; post 1.4 ms under water / in l4_ballcourt and ch7;
uploads + refits 1–2 ms with many animated meshes (draws were not culled yet: see "Culling");
ch5 / l1_seafloor streaming hitches (mean above p95). A depth-EQUAL main pass (no rays from transparent texels of
pre-passed foliage) was measured and gave nothing.

## Resident units

`Renderer::upload` keeps keyed content (`MeshData::key`, `TextureData::key`, `scene::assignKeys`) resident: an upload
creates only what is not resident yet and sends again unkeyed meshes and meshes moved by `updateVertices` since they
were sent; a resident mesh listed under a new transform is moved. Renderer parts (`uploadPart`) create a scene's keyed
content ahead, over frames, and own it until `releasePart`; content neither listed by the last upload nor owned by a
live part is freed. `residentCount()` counts it.

- OpenGL: textures, mesh buffers and linked original programs (by source) are kept; GL orders deletes itself.
- Vulkan: each upload and each part allocates from its own `Generation` (memory blocks + texture descriptor pool),
  freed with its last resource. Nothing waits for the device: dropped objects go to a graveyard destroyed
  `kFramesInFlight` frames later, new data is staged in host memory and copied at the start of the next frame's
  command buffer, and the RT structures are built in that command buffer too. BLASes stay with their mesh (freed with
  it) and merged BLASes with their part while members and models are unchanged (`RtGroup::members` = mesh serials):
  the upload builds only new meshes' BLASes and changed groups, then the TLAS. pool_to_ragnarok `--rt full` join frame
  (RX 7900 XTX, 1280x720, GPU uploads + AS span): 10.0 → 4.4 ms; `buildRayTracing` CPU 0.30 → 0.19 ms (35 mesh BLASes
  of moved / skinned / unkeyed meshes and 1 new group remain). Test `VulkanRenderer.ResidentMeshesKeepBlases`.

## Testing (render regression ctests; `tests/golden/`)

Real-data checks, run by `tests/golden/render_check.sh` with `ou-game --screenshot` (both backends read back their
own backbuffer) and the test tool `ou-golden` (`tests/golden/ou_golden.cpp`: PPM / PNG compare, AO darkening bounds,
PNG re-bless; zlib only). Every frame is deterministic: `--render-hz 60` (fixed virtual frame time, so ticks, AO
seeds and water time are fixed), `--sync-loads`, 120 frames from the level's own start checkpoint, empty config
(XDG dirs under `build/render/`), 640x360. **Observed** reruns on one machine are bit-identical (mean 0.000), GL and
Vulkan included. They need `OU_GAME_DIR` and a display (77 = skipped otherwise); Vulkan runs skip without a device.

| ctest | Checks (bounds measured on RX 7900 XTX / Mesa 26.2.6, 2026-11-16) |
|---|---|
| `render_ao_opengl`, `render_ao_vulkan` | l3_main_bedroom, enhanced, `--rt off`: `--ao off` vs `--ao cortao`; the whole-frame luminance drop (measured 0.289 / 0.286 /255) must lie in 0.20..0.45 /255 and the darkened pixels must outweigh the brightened 4:1 (AO only removes ambient light). |
| `render_ao_rt_vulkan` | Same with `--rt shadows`, `--ao off` vs `--ao rt` (measured 0.541; bounds 0.38..0.85); skipped without ray queries (`--ao rt` then draws CORTAO). |
| `render_ao_parity` | GL vs Vulkan frames of the two `render_ao_*` runs with CORTAO on (ctest fixtures): mean ≤ 0.15 /255, PSNR ≥ 48 dB (measured 0.072, 53.6 dB; AO off 0.045; one backend without AO 0.31). |
| `render_golden_<name>` | Fresh frame vs `tests/golden/<name>.png`: mean ≤ 0.12 /255, PSNR ≥ 48 dB. `bedroom_original_gl` (`--preset original --ao off`), `bedroom_enhanced_vk_ao_off` / `_ao_on` (enhanced, `--rt off`), `cliff_water_original_vk`, `cliff_water_enhanced_vk`, `cliff_water_enhanced_gl` (l2_cliffclimb yacht start). Preset, AO, water and RT are passed explicitly; RT is off so the goldens hold on devices without ray queries. |

Regression proof (2026-11-16): a build with `ouAo()` at half strength (`mix(ao, 1, 0.5)` in sun.glsl, local
worktree only) fails `render_ao_opengl` (drop 0.145), `render_ao_vulkan` (0.143) and
`render_golden_bedroom_enhanced_vk_ao_on` (mean 0.142) while the AO-off goldens still pass; `--water original`
against the enhanced-water golden differs by 29 /255 (15.7 dB); an RT-AO frame equal to its AO-off frame fails the
RT bound. Same-scene differences for scale: water original vs enhanced at the yacht 29 /255, GL vs Vulkan enhanced
water 2.0 /255 (hence one golden per backend).

Re-bless after an intended visual change (review the new PNGs before committing; keep `tests/golden/` < 4 MB, the six
images are 1.8 MB):

```sh
OU_GOLDEN_BLESS=1 ctest --test-dir build -R render_golden_
```

The goldens and bounds are tied to the reference GPU / driver; on another GPU a mismatch near the limits is driver
drift — re-bless locally rather than widen the limits.
