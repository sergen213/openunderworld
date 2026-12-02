# Audit: rendering subsystem: editor hook points

Repo `/mnt/1st4TB/Projects/openunderworld`, main. Paths relative to the repo. [I] = inference.

---

## (a) How it works now

### A1. Layering
- `docs/RENDERING.md` "Layers": formats → `scene::SceneData` (CPU only, `src/scene/Assets.hpp`) → `render::Renderer` (`src/render/Renderer.hpp`) → `gl/GlRenderer.cpp` (OpenGL 4.6 core, DSA, libepoxy) | `vk/VkRenderer.cpp` (Vulkan 1.3, dynamic rendering, sync2; ~6.9k lines).
- Backend-free helpers: `src/render/RenderCommon.{hpp,cpp}` (font atlas, overlay quads, draw order, sun shadow math, portal clips).
- Shared feature modules: `Water.*`, `Ocean.*`, `WaterField.*`, `Fluid.*`, `Cortao.hpp`, `TimeOfDay.*`, `Snow.*`, `OriginalShading.*` (TRU register files), `ShaderTranslate.*` (D3D9 SM3 → GLSL/SPIR-V).
- Backend chosen at start-up: `selectRenderer(name, create, chosen, note, error)` (Renderer.hpp:394); `auto` = Vulkan if `preWindowSetup` succeeds, else GL. A runtime swap means new window + new renderer + re-upload (game main.cpp ~3750).
- Concrete classes are in anonymous namespaces (`VkRenderer.cpp:48-49`; `createVulkanRenderer()` :6894). Apps only see the interface.

### A2. `Renderer` interface (Renderer.hpp:342-389)
```cpp
class Renderer {
  virtual uint64_t windowFlags() const = 0;
  virtual bool preWindowSetup(std::string& error) = 0;
  virtual bool init(SDL_Window* window, std::string& error) = 0;
  virtual std::vector<std::string> upload(const scene::SceneData& scene) = 0;
  virtual void uploadPart(uint64_t id, std::shared_ptr<const scene::SceneData> part);
  virtual void releasePart(uint64_t id);
  virtual size_t residentCount() const;
  virtual bool updateVertices(size_t meshIndex, std::span<const scene::Vertex> vertices) = 0; // same count
  virtual void resize(Viewport viewport) = 0;
  virtual void drawFrame(const Camera& camera, Viewport viewport, const FrameOptions& options) = 0;
  virtual Image readBackbuffer(Viewport viewport) = 0;  // after drawFrame, before present; RGB8
  virtual void present() = 0;
  virtual bool setVsync(bool enabled) = 0;
  virtual std::string description() const = 0;
  virtual RtStatus rtStatus() const;
  virtual std::string upscalerSummary() const; virtual bool fsrSupported() const;
  virtual uint64_t generatedFrames() const; virtual bool antiLagSupported() const;
  virtual void beginInput();
  virtual void shutdown() = 0;
};
```
App loop: `beginInput()` → SDL events (`SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED` → `resize`) → world update → `updateVertices` for posed meshes → fill `FrameOptions` → `drawFrame` → optional `readBackbuffer` → `present`.

### A3. `FrameOptions` (Renderer.hpp:231-318): all fields
Basic / debug:
- `bool lighting = true`, `bool cullBackFaces = true`
- `std::span<const std::string> overlay` (top-left text; leading `!` highlights)
- `std::span<const DebugLine> debugLines` (`DebugLine{float a[3], b[3]; uint32_t color}` :26; depth-tested, biased, unlit)
- `std::span<const TextVertex> ui` (`TextVertex{float x,y,u,v; uint32_t color}` :34; u<0 solid, 0..1 font, 2..4 uiImages[0], 4..6 [1], ≥6 [2])
- `std::array<RgbaImage,3> uiImages` (RGBA8 + `version`, uploaded on version change)

Settings (samples/HDR/RT changes → `applySettings` → `waitIdle` + rebuild, VkRenderer.cpp:2426):
- `int msaa`, `bool shadows`, `bool pssm`, `bool fxaa`, `bool hdr`
- `bool originalShaders`, `float time`
- `RayTracing rt {Off, Shadows, Full}`, `int rtRays = 2`, `bool rtLights`, `bool rtReflections`, `bool rtGi`
- `AmbientOcclusion ao {Off, Cortao, Rt}` (Rt without RT → Cortao), `int aoSamples = 12` (8/12/16/32)
- `float brightness`, `float screenFade`, `Tonemap tonemap {Original, Agx}`
- `WaterQuality water {Original, Enhanced}`, `WaterColor waterColor {Original, Emerald, CoralLagoon, PelagicCobalt, MineralJade, SubpolarSlate, Clear, Auto}`
- `bool waterDetail`, `bool oceanFft = true`, `int waterDebug` (Water.hpp:77 `kWaterDebugViews=7`: 1 normals, 2 water depth, 3 reflection hits, 4 sun glint, 5 fresnel, 6 wave field)
- `Atmosphere atmosphere {Off, Low, Medium, High}`, `bool lightShafts`, `Weather weather`, `const SnowLayer* snow`
- `Upscaler upscaler {Off, Fsr}`, `int fsrQuality`, `float sharpness`, `bool frameGeneration`, `bool antiLag`

Per-frame world inputs:
- `WaterField waterField`, `span<const WaterVolume> waterVolumes`, `span<const FluidBurst> fluidBursts`, `span<const Bubble> bubbles`
- `span<const scene::Light> dynamicLights` (overwrite the first N env lights)
- `span<const FxVertex> fxVertices`, `span<const FxBatch> fxBatches`, `const ScreenFilter* screenFilter`
- `span<const MeshOpacity> meshOpacity` (`{mesh, opacity}`; 0 = not drawn), `span<const UnitClip> unitClips`
- `const Underwater* underwater`, `const Fog* fog`, `const scene::Environment* unitLook`, `std::optional<glm::vec3> exteriorOrigin`, `double oceanTime`, `const Sky* sky` (time of day)

Config → FrameOptions: `config::GraphicsConfig` with presets `original|enhanced` (`config::resolve`, `applyGraphicsFlag` Config.cpp:113). Game fills `fo` at `src/app/game/main.cpp:4075+`, viewer at `viewer/main.cpp:513-528`; menu → config in `app/game/Graphics.hpp:96 applyGraphicsMenu`.

`RtStatus` (:320): supported, active, lights, gi, ao (drawn), waterSurfaces, blas/instances/geometries/waterInstances, lodHidden, reflections, TLAS/BLAS counters, reason. `rtSummary()` gives the overlay line.

### A4. Camera (Camera.hpp)
`struct Camera { vec3 position; float yaw, pitch; float verticalFovDeg=60; float nearZ=1, farZ=100000; vec3 up{0,0,1}; vec2 jitter; vec4 clipPlane; }`, Z-up. `view()` is rotation then translate (precision at 40k units). `projection(aspect)` is GL clip, Hor+. VK multiplies by `zRemap` and uses a negative-height viewport. Perspective only; no ortho.

### A5. Scene data, upload, handles
- `scene::Vertex` (Assets.hpp:31, 72 B): position, normal, uv, color, uv1, color0, tangent, binormal.
- `SubMesh` (:48): firstIndex/indexCount, textureId, `Blend {Opaque, Alpha, Additive, Average}`, alphaRef, depthWrite, doubleSided, materialId, instanceTextures[4], drawGroup, castsShadow, shadowOnly, exterior, followEye, lightGroup.
- `MeshData` (:249): vertices, indices, submeshes, **`float transform[16]`** (column-major), `origin` (provenance, e.g. `" @intro <uid>"`), skin/skeleton, lightMask, bend, lightBoxes, LOD fields, **`uint64_t key`**.
- `SceneData` (:297): meshes, textures (`TextureData{id, mips, key, ...}`), skeletons, materials, shaders, environment, warnings. `assignKeys()`.
- **No handles.** A mesh = its index in the last `upload()`'s `SceneData::meshes` (VK `meshSlot_` index → slot, SIZE_MAX = skipped; :6654). Textures by `TextureData::id` (first wins). Materials by `materialId`.
- VK `upload()` (:627-726): keyed meshes/textures reused from `pool`/`resident_`; a resident mesh with a new transform is re-placed by `place()` (:6036). New ones go through `createMesh` (:6000-6033, `g.model = glm::make_mat4(m.transform)`). Then `uploadOriginals` (libshaderc, ≤16 threads). AS built on the first RT frame.
- Memory: `LinearAllocator` bump arenas (64 MiB), freed per `Generation` after the frames using them retire.

### A6. Per-object transforms per frame
- `GpuMesh::model` (:446) is static per upload and pushed per draw as `ScenePush{mat4 viewProj, model; int lighting; float alphaRef; int rt; float opacity}` (144 B, :279) at :1365/:1392 (scene), :2514 (shadow), :2568 (snow), :2706 (PSSM); translated programs use the object-block push constants.
- No per-frame transform API. Moving things are CPU-posed into world space + `updateVertices`: Lara `LaraMeshes::pose` (game main.cpp:356-385, `anim::skinVertices(mesh, palette, scratch, m)`), bikes (:337-350), scripted objects `ScriptedMeshes` (:387+), guns (:818), cinematics (Cinematic.cpp:240/332).
- VK `updateVertices` (:758-805): count check, per-frame staging copy, recorded by `recordVertexUploads` at the next frame start (+FSR prev copy), skinned BLAS refit / rigid rebuild, eviction from the merged static BLAS (`rtEvicted_`, `movers_`). Updates the sphere (`center/radius`), not `bounds`.
- Draw list: `drawOrder(meshes_, eye, order_, opacity_)` (RenderCommon.hpp:131) → `vector<DrawRef{mesh, sub}>`: opaque first, blended back to front, LOD, exterior first; unit clips erase (:993-999).
- Visibility levers: `meshOpacity`, `unitClips`, `scene::hideDrawGroups`, batch LOD.

### A7. Vulkan frame recording (VkRenderer.cpp:866-1781)
1. `applySettings`, fence wait, retire, `pumpParts`, `followExterior`, swapchain recreate, acquire (+ a generated image), reset pool, begin.
2. `recordPending`, `buildRayTracing`, `recordVertexUploads`, FSR jitter.
3. Ocean, water field, water UBO, draw order, RT LOD/TLAS update.
4. Shadows (`recordShadowPass` :2478, `recordPssmPass` :2671), `recordSnow` :2537.
5. Main rendering at `extent_`: exterior+sky → depth clear → prepass (RT or AO) → `recordCortao` (:3454) / `recordIndirect` (:2732) → opaque/blended `drawMain` (:1342-1373) → screen readers → water/fluid → fx → **debug lines** (:1588-1607, same rendering, `linePipeline_`, per-frame `f.lines`, push = viewProj) → end.
6. Underwater particles, FSR masks, shafts.
7. **Post** (:1630-1690): `postTarget = fsrOn ? fsrInput_ : swapchain`; fullscreen triangle `postPipeline_` (or uw grade); feedback copy.
8. **Overlay/UI** (:1693-1720): `buildOverlayVertices` → `f.text` (max `kMaxTextVertices=6*8192`) → `textPipeline_` (swapchain format, 1 sample, no depth), flipped viewport, push {screen}, 4 sets (font + uiImages). Non-FSR: inside the post rendering on the swapchain image. FSR: inside the `recordFsrOutput` callback, one rendering per output view (LOAD, display size; :1722-1740).
9. Barrier to PRESENT_SRC, end, `vkQueueSubmit2` under `queueMutex_` (:1777). `present()` (:1829) direct or via the present thread (frame gen).

### A8. Swapchain / device
- `recreateSwapchain` (:6278): `waitIdle`; UNORM, SRGB_NONLINEAR (gamma space on purpose); usage COLOR_ATTACHMENT | TRANSFER_SRC/DST if supported; min+1 images (min+2 with frame gen); FIFO / MAILBOX→IMMEDIATE; `display_` vs `extent_` (FSR); `swapViews_`, `presentReady_` per image.
- Scene targets: `sceneFormat_` RGBA8 or RGBA16F, `samples_`, `depthFormat_`, `kPrepassNormalFormat`.
- Device (:3609-3700): one graphics+present queue (`queueFamily_`, `queue_`); dynamicRendering, sync2, demote; optional BC, aniso, tessellation, RT (accel/ray query/BDA/indexing), FSR (compute derivatives, independentBlend), AMD Anti-Lag. `OU_VK_VALIDATION`. Pipeline cache `$XDG_CACHE_HOME/openunderworld/vk_pipeline_cache.bin`.
- Descriptor pools: many feature-local pools (:2322, :2647, :2818, :4596, ...) + one per Generation; no shared general pool.

### A9. OpenGL frame
- 4.6 core, depth 24, double buffer, debug flag (:678-694).
- `drawFrame` (:1089-1298): `ensureTargets`, offscreen scene FBOs, `drawLines` (:1233, impl :2679, VBO cached by span pointer+size), MSAA blit, post → **FB 0** (or uwHdr), `drawOverlay` (:1297, impl :2707) last.
- `readBackbuffer` (:1319) `glReadPixels(GL_BACK)` + flip; `present()` (:1330) `SDL_GL_SwapWindow`. No RT, no FSR.

### A10. Screenshot / capture / stats
- `--screenshot x.ppm` (game main.cpp:4429, viewer :538) → `readBackbuffer` → `writePpm`.
- VK `readSwapImage` (:1789): temporary allocator, one-shot copy, BGRA→RGB; stalls.
- `OU_VK_CAPTURE_DIR` → `NNNNNN-real.ppm` / `-gen.ppm` each present (`capturePresented` :1940).
- `OU_VK_PRESENT_STATS` (GPU marks per pass), `OU_VK_NO_RT=1`, `OU_VK_NO_FSR`, `OU_WATER_NO_TESS`.

### A11. Shaders
- VK built-ins (`vk/shaders/*`, shared `render/shaders/*`, `sun.glsl`): glslc at build → `build/vk_shaders/*.inc` (CMakeLists.txt:111-245, variants `-DOU_RT`, `-DOU_TESS`), embedded `uint32_t[]`.
- GL: raw strings in GlRenderer.cpp + shared GLSL embedded via `file(CONFIGURE ... R"...")` (CMakeLists.txt:71-108), compiled by the driver at runtime (`compileShader`/`linkProgram` :417-440).
- Translated TRU programs: `ShaderTranslate` → GLSL; VK `compileSpirv(glsl, pixel, vulkan, error)` (ShaderTranslate.hpp:104, libshaderc) at upload; `warmOriginalPipelines` (:2169) on workers.
- Hot reload: none today.

### A12. Debug / visualization modes that exist
- `waterDebug` 1-6; `lighting=false`; `originalShaders` toggle; `cullBackFaces`; ao/rt/shadows/pssm toggles; `debugLines`; `overlay` lines (`rtSummary`, `upscalerSummary`); `--camera`/`--spawn`/`--frames`.
- **Absent**: wireframe (no `fillModeNonSolid`/`glPolygonMode` in src/render), G-buffer/normal/depth/AO views, object-ID buffer, bounds display. `aoMap_`, `prepassNormal_` and the shadow atlas exist but are never shown.

---

## (b) Existing APIs an editor can reuse

| Need | Reuse | Where |
|---|---|---|
| Render the real level | `upload(SceneData)` + `drawFrame(Camera, Viewport, FrameOptions)` | Renderer.hpp:357/369 |
| Streaming | `uploadPart/releasePart` (keyed) | :362-364 |
| Move/animate a mesh now | `updateVertices(meshIndex, worldVerts)`: CPU transform like `anim::skinVertices(mesh, palette, out, m)` | game main.cpp:347-381 |
| Commit a static transform | edit `MeshData::transform`, `upload()` again; keyed meshes re-placed (`place()`) without re-sending vertices | VkRenderer.cpp:6036 |
| Hide/ghost | `meshOpacity` | :200,297 |
| Isolate unit | `unitClips` | :204,298 |
| Gizmos/bounds/grid/collision | `debugLines` | :26,237 |
| 2-D UI without ImGui | `ui` TextVertex + `uiImages[0..2]` + `overlay` (8×8 font) | :34,248-251 |
| Look presets | FrameOptions settings; `config::resolve`, `applyGraphicsFlag` | Config.cpp:113 |
| Time of day | `FrameOptions::sky`, `applyTimeOfDay/timeOfDayApplies` | TimeOfDay.hpp |
| Water debug | `waterDebug` | Water.hpp:77 |
| Camera | `render::Camera` | Camera.hpp |
| Screenshot/thumbnail | `readBackbuffer` → `Image{w,h,rgb}` | :371 |
| Bounds/frustum math | `Bounds`, `outsideOrtho`, `portalClips`, `original::boundingSphere` | RenderCommon.hpp |
| Status | `rtStatus()`, `rtSummary()`, `upscalerSummary()`, `description()`, `residentCount()` | :320-382 |
| Runtime shader compile | `compileSpirv` | ShaderTranslate.hpp:104 |
| Outliner provenance | `MeshData::origin` tags (`@intro <uid>`, `@section`, `@model`), materialId, textureId | Assets.hpp; game main.cpp:387 |

Zero-change GL path: `drawFrame` → `ImGui_ImplOpenGL3_RenderDrawData` (FB 0 bound after `drawOverlay`) → `present`.

---

## (c) Missing for editor inspection / editing

### c1. Per-mesh transform API
Missing `virtual void setMeshTransform(size_t meshIndex, const glm::mat4&)`. VK must update `GpuMesh::model`, `center/radius`, `bounds`, scene `bounds_` (shadow fit), `setLod`, water fields (`reflectZ`, `waterRestZ`, `sea_`) [I], the TLAS instance transform + `tlasDirty_`, eviction of `rtStatic` members (as `updateVertices` does) and FSR motion (`movedFrame`). Apply it at the frame boundary. GL: `r.meshes[slot].model` + bounds. Interim: CPU-transform + `updateVertices` (correct for RT/FSR, costs copy + BLAS rebuild) or re-`upload()`.

### c2. Vulkan UI hook for ImGui
`drawFrame` records and submits internally; the app has no `VkCommandBuffer`, device or format. Add (1) `nativeHandles()` (instance, gpu, device, queueFamily, queue, `surfaceFormat_.format`, image count) and (2) a type-erased `FrameOptions` UI callback called at both `drawOverlay()` sites: non-FSR (~:1720; reset the viewport to upright first, since overlay uses `screenFlipped`) and the FSR lambda (~:1736; with frame generation it runs once per output image). ImGui Vulkan: `UseDynamicRendering = true`, `PipelineRenderingCreateInfo` with the swapchain format, 1 sample, no depth, own pool with FREE_DESCRIPTOR_SET. Texture uploads must go through `queueMutex_` or the frame command buffer. GL: callback after `drawOverlay` at :1297 (or in the app).

### c3. Viewport sub-rect / render-to-texture
Scene always fills the window (aspect from `extent_`, post writes the full target). Options: (A) full window + ImGui dock with a passthrough central node: no change. (B) `FrameOptions::viewportRect` driving the post viewport and camera aspect, with scene targets sized to the rect: touches `recreateSwapchain` sizing and FSR `renderExtent`. (C) post into a sampled image shown via `ImGui::Image`; `postTarget` is already switchable (`fsrInput_` vs swapchain, :1636), but FSR blits into the swapchain. Start with A [I].

### c4. Picking / selection
No ID buffer; readback is swapchain RGB only. Use a CPU ray cast on `SceneData` triangles × `transform`, or Jolt raycasts. A GPU ID attachment would need a variant of every pipeline (translated programs too). Highlight: `debugLines` boxes, `meshOpacity` ghosting; no tint or outline.

### c5. Debug views
Wireframe needs `fillModeNonSolid` + polygonMode in `createPipeline` / `glPolygonMode` (or `debugLines` edges). Buffer views (depth, `prepassNormal_`, `aoMap_`, `ind_.final`, shadow atlas) need a `FrameOptions::debugView` branch in post.frag (embedded SPIR-V → rebuild) and in GL kPostFs. Lighting-only / albedo-only views: easy in generic `scene.frag`, hard in translated programs.

### c6. Resource introspection
Only `residentCount`, `RtStatus`, `description`. A stats panel needs a struct (meshes_.size, textures_.size, arena bytes, draws per pass, GPU ms from the stats timestamps). Texture preview: VK `GpuImage{image, view, set}` per texture id (combined image sampler); a `textureHandle(id)` accessor could feed `ImGui::Image`.

### c7. Shader hot reload
GL: read files instead of embedded strings behind an env var. VK built-ins: read the source, `compileSpirv(..., true)` with an includer (CMake uses `-I src/render`), then `waitIdle` + `destroyScenePipelines()/createScenePipelines()` (the pattern from `applySettings`). Translated programs are already rebuilt per upload/settings.

### c8. Editor camera
No ortho or orbit. `projection()` feeds the RT ray basis (`sunShadow` OuShadow rayBase/U/V), FSR camera info, CORTAO params and `waterBlock`. Keep the editor perspective-only at first [I].

---

## (d) Risks / must not break
1. **Original preset fidelity**: Original / RT-off output must stay byte-identical (RENDERING.md); new shader branches must be no-ops when off (flag pattern, no target change). See `docs/audit/PROTECTED_SYSTEMS.md` (SDL3, Jolt, water shaders, RT AO).
2. **RT bookkeeping**: moving a mesh without BLAS/TLAS updates gives wrong shadows and reflections; a merged-static member must be evicted (`rtStatic`, `rtMerged`, `movers_`). RADV hangs on non-finite ray inputs: no NaN or huge-scale transforms.
3. **Temporal histories**: CORTAO, RT AO/GI and FSR reproject with the previous view-proj; moved meshes without motion data smear; camera cuts (>500 units or >45°) reset FSR; `applySettings` resets on look changes.
4. **2 frames in flight**: per-frame buffers (`f.text`, `f.lines`, staging, UBOs) are reused after the fence; editor per-frame GPU data must be per-frame too. `updateVertices` can block on the fence.
5. **Present thread** (frame gen): presents off-thread under `queueMutex_`; ImGui multi-viewport must be off on VK or routed through the renderer.
6. **Stalls**: `upload()` retires the scene; settings changes and swapchain recreation call `waitIdle()`. Debounce editor sliders for msaa/hdr/rt.
7. **Overlay limits**: `kMaxTextVertices = 49152`, no scissor; do not push ImGui through `TextVertex`.
8. **Dynamic state**: the scene uses a negative-height viewport; injected passes must set viewport, scissor and cull mode (`vkCmdSetCullMode`).
9. **Index stability**: mesh indices refer to the last upload and shift on every streaming `upload()`; store `MeshData::key` or the origin uid for selection (game `streamed.unitMeshes` maps units to ranges).
10. **User data**: ou-game reads config only with `--config`, but saves/profile go through XDG_DATA_HOME; harnesses need absolute scratch XDG dirs.
11. **Camera precision**: keep the `Camera::view()` form (no `lookAt(position, position+forward)`).
12. **GL is draw-call bound** (~2.5-4 ms in l4_ballcourt); keep extra GL passes cheap.

---

## Minimal integration plan [I]
1. `FrameOptions` UI callback + `Renderer::nativeHandles()`; call it at both VK overlay sites and after the GL overlay; vendor Dear ImGui (SDL3 + OpenGL3 + Vulkan backends) in `third_party/`.
2. `src/app/editor` modelled on ou-viewer's loop, reusing game World/streaming for live levels.
3. Gizmos/bounds via `debugLines`; CPU ray-cast picking; hide/ghost via `meshOpacity`.
4. `setMeshTransform` with the RT/FSR bookkeeping; `updateVertices` meanwhile.
5. `FrameOptions::debugView` (post blits) and VK `fillModeNonSolid` wireframe.
