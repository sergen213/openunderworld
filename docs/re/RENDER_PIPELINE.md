# Original per-frame render pipeline (tru.exe) and its OpenUnderworld counterparts

This document reconstructs how GOG `tru.exe` 1.1.0.0 (SHA-256 1fdbd345…1011) draws one frame, from the main loop to
`Present`, and compares every pass with the Vulkan and OpenGL renderers in `src/render/`. It is an audit document:
no engine code was changed. It builds on [TIMING.md](TIMING.md), [STARTUP.md](STARTUP.md),
[ENGINE_ARCHITECTURE.md](ENGINE_ARCHITECTURE.md) §18, [../formats/SHADERS.md](../formats/SHADERS.md),
[../formats/MATERIALS.md](../formats/MATERIALS.md) and [../RENDERING.md](../RENDERING.md), and closes the open item
"trace PCScene_Draw 0x5150E0 pass order end to end" from ENGINE_ARCHITECTURE.md.

Snapshot: repo main a80bdb8 (2026-11-16). §13 (2026-11-20, int/batch10) adds a D3D9 call capture of the running game.

## Evidence legend

| Tag | Meaning |
|---|---|
| **A** | Call order or operand checked in `objdump -d -M intel` of tru.exe during this audit. Disassembly: `objdump -d -M intel --no-show-raw-insn tru.exe` (scratch copy in `openunderworld-work/re-baseline/RenderOrder/tru.asm`, not committed) |
| **D** | Read from the Ghidra whole-program decompile (`openunderworld-work/ghidra/exports/decomp_all.c`) during this audit, not re-checked instruction by instruction |
| **C** | Taken from a cited repo document that marks it observed ([O]); not re-verified here |
| **R** | Observed in the D3D9 call capture of the running game under Wine (§13; call numbers into its traces) |
| **[INFERENCE]** | Reasoned from structure; confidence given as high / medium / low |

Confidence (h/m/l) is given per row where it is not obvious from the tag. Function names that do not appear in
`tools/ghidra/names/tru_gog.csv` are descriptive labels of this document, not applied names.

Class names come from RTTI (`openunderworld-work/ghidra/exports/rtti.tsv`, `docs/re/db/rtti.tsv`): `cdc::PCRenderDevice`
(vftable 0x8492CC, 70 slots), `cdc::PCScene` (0x849A28: slot 1 = `PCScene_Draw` 0x5150E0), `cdc::PCModelDrawable`
(0x849754 cdc::PCModelDrawable::vftable: Draw 0x50F4A0 cdc::PCModelDrawable::Draw), `cdc::PCTerrainDrawable` (0x849944 cdc::PCTerrainDrawable::vftable: Draw 0x510DD0 cdc::PCTerrainDrawable::Draw), `cdc::PCPrimitive`, the four
`cdc::PC*Effect::EffectDrawable` screen filters, `cdc::PCShadowMap` (0x849AA8 cdc::PCShadowMap::vftable), `cdc::PCWaterSurface` / `cdc::IRippleMap`
(0x849BA4 cdc::PCWaterSurface::vftable_16/0x849BAC cdc::PCWaterSurface::vftable_4/0x849BC4 cdc::PCWaterSurface::vftable), `cdc::Scene` (0x84DECC cdc::Scene::vftable, the portal scene graph), `UnderWaterRayDrawable` (0x85D5C4 UnderWaterRayDrawable::vftable).

## 1. Architecture in one paragraph

tru.exe does not draw while it traverses. Each frame the game code opens one or more **scenes** on the render device
(`PCRenderDevice` vt 0x20 = BeginScene 0x5081A0, vt 0x34 = EndScene 0x507BF0, vt 0x38 = a scene that must draw *before*
the current one, 0x507060 cdc::PCRenderDevice::BeginPrecedingScene). While a scene is open, the portal scene graph (`cdc::Scene`) and other systems add
**drawables** to it. Each drawable is filed into up to six of the scene's eight **pass lists** by a pass bit mask.
Nothing reaches Direct3D until `PCRenderDevice` vt 0x10 = **EndFrame 0x509630**. EndFrame renders the shadow-map atlas,
then draws every finished scene in order (each through `PCScene_Draw`), copies the feedback frame and presents.

## 2. Frame driver: from the main loop to EndFrame

All rows are **A** (call order read from the disassembly of each function).

```
GAMELOOP_Frame 0x5DFFE0
  0x483810 GAMELOOP_UpdateInputFilters, 0x78BCC0, 0x5D4520 GAMELOOP_UpdateUnitsAndInstances             [not render; omitted from TIMING.md's listing]
  GAMELOOP_Process 0x5DFBE0                simulation
  STREAM_PollLoadQueue 0x5C1DA0
  GAMELOOP_DrawFrame 0x5DA1C0              ── the whole render frame, below
  0x5C1B50 StreamTracker_FindLoadedUnit, 0x5B8FC0 Stream_UpdateStreamingSet                       [not render]
  GAMELOOP_UpdateTime 0x5DA230

GAMELOOP_DrawFrame 0x5DA1C0
  0x69D740 Water_ResetFrameFlags        reset per-frame water flags (0xED00C4 g_WaterRefractionDrawnThisFrame = 0: refraction not drawn yet; 0x8AFD79 g_WaterFrameFlag = 1)
  0x5CF190 GAMELOOP_FlushLightAndStreamUpdate        light-data flush, per-unit stream tracker render updates, Scene vt 0x6C(dt)
  0x5EA390 Camera_IsUnderwater        "camera under water" test (water look, also used below)
  0x5CEBC0 Render_SetupFrameAndMainScene(!underwater)                    ── frame setup + main scene + planar reflection
      0x5BF840 Render_BeginFrame    device vt 0x0C BeginFrame(dt = timeMult/30) 0x506F10: resets the scene stack; vt 0x88(0,0)
      0x5CAFF0 Render_SetupViewFogAmbient    view parameters, fog / ambient / misc globals into the device (vt 0x7C, 0x64, 0x74)
      0x5CB1F0 Render_BeginMainScene    device vt 0x20 BeginScene(main view 0xE496E0 g_MainView, render target or 0 = back buffer);
                  sets view byte +0xCA (0xE497AA g_MainViewClearAlphaFlag) = 1 → the main scene clears alpha and runs the 0x800 pass (§4)
      0x5CE800 Reflection_RenderMirroredScene    PLANAR REFLECTION (only if a plane was registered, see §7): BeginScene(mirror view, reflection
                  target), Scene::Render, EndScene, device vt 0x88(0, reflection texture)
      0x5C04C0 Scene_SetVisibilityMasks    scene visibility masks (Scene vt 0x48..0x54)
  0x5D9F90 GAMELOOP_FillMainScene                                 ── fill the main scene
      0x698880 Render_GetSkipSceneFlag_guess, 0x52E900 Render_UpdatePlayerBoneGlobals_guess, 0x52C470 Render_ClearAE4D74, 0x5C0380 Instance_ClearDrawnFlags, 0x773BF0 ColourRamp_Update (engine globals c140..: player/bone positions)
      0x5D4480 Camera_GetCurrentUnit / 0x5C7CA0 Unit_BlendNeighbourLooks                  camera unit; neighbour-unit look blend (RENDERING.md "Neighbour units")
      0x5462D0 Effects_BeginFrame                             effects begin (FX camera)
      instance loop (0x4D0D50 INSTANCE_HasPhysicsClass component lookups → 0x48FA40 Instance_RenderComponent1F_guess / 0x69B700 Instance_RenderComponent24_guess / 0x69EA30 Instance_RenderComponent2A_guess)
      0x5C0120 Render_SetUnderwater(underwater), 0x5CC6A0       Scene::Render of the main view (Scene vt 0x04 = 0x572320, §3)
      0x6D9DA0 Underwater_UpdateState                             under-water full-screen pass + light rays (§7.4)
      0x6A2C70 Render_AccumulateEffectFilters                             effect / filter accumulation (calls 0x516E50 ColorDOF_SetParams ColorDOF)
      0x548CF0 FX_DrawEffects                             effect draw: FX primitives, then rain 0x5346A0 Weather_DrawRainDrops / snow 0x534DF0 Weather_DrawSnowFlakes if dry
      0x52C4C0 ScreenFilter_FlushQueued                             queued screen filters → device vt 0x5C (0x5074E0 cdc::PCRenderDevice::AddScreenFilter) with weights
      0x696630, 0x454BC0 Cinematic_ApplyDofFilter, 0x489C60 FrameDraw_TickBfxCallbacks, 0x7212D0 HUD_Draw (HUD), 0x5CDF30 ScreenOverlay_DrawSlots (8 screen-overlay slots [INFERENCE m]),
      0x6E4DE0 Menu_DrawIfActive, 0x583E20 Subtitle_DrawAndTick (menu / text), font state reset
  Font_Flush 0x5C5A30  (tail call; the name is a hook label, the function is the frame end)
      0x5BFD60 Render_Draw2DScene    device vt 0x34 EndScene(main); vt 0x20 BeginScene(same view, no target, view +0xB0 clear = 0)
                  = the 2-D scene; 0x5BFA00 Render_Fill2DSceneItems (if 0xDA61C0 g_Draw2DPending) and 0x476D80 Text_DrawKeyHighlight (font flush) fill it; vt 0x34 EndScene
      0x5A4340 Debug_DrawProfiler_guess    [U] (debug/profiler drawing gated by 0xCDC9A0 g_HideUI)
      device vt 0x10 = EndFrame 0x509630    ── everything is drawn here (§5)
      0x5C1990 STREAM_FreeUnitResources    free unit resources scheduled for release
```

So the **submission order** of scenes in a normal frame is: planar reflection (if any) → (nested scenes such as the
water refraction, §7.3) → main 3-D scene → 2-D/text scene. EndScene appends a finished scene to the device's root list
(device +0xFAA8 rootSceneList, **A** 0x507CF2 (in cdc::PCRenderDevice::EndScene)) unless its depth target is shared with a scene still open, in which case it joins that
scene's sub-scene list (+0x1D4 subSceneList, **A** 0x507CB4); sub-scenes are drawn from inside the parent's depth pass (§4 step 3,
[INFERENCE m]). The root list is drawn in this order (§5 step 9).

## 3. Scene traversal, visibility and list building

`cdc::Scene::Render` = Scene vt 0x04 = 0x572320 (**D**; called from 0x5CC6A0 Render_RenderMainScene and 0x5CE800 Reflection_RenderMirroredScene):

| Step | Address | What | Tag |
|---|---|---|---|
| 1 | 0x559B20 RenderView_Copy | set the view (matrices, frustum) | D |
| 2 | 0x566170 SceneView_Setup | view setup: far × 1.05, camera cell lookup (0x55F6B0 OcclusionTree::OcclusionTree), user clip plane (+0x169 userClipPlane: reflection / refraction views) | D |
| 3 | 0x570F70 SceneTraversal_PortalTraverseFromCamera → 0x570960 SceneTraversal_TraverseCellPortals | portal traversal from the camera cell: visible cells and their portal-clipped frusta | D, [INFERENCE h] |
| 4 | 0x56D5C0 SceneTraversal_CollectVisibleLights | visible lights: type-10 entries, the sun (`+0x17C == 2`) picks its PSSM camera (vfunc 0x60 → 0x40) | D |
| 5 | 0x5663A0 SceneTraversal_VisitCellDrawables → 0x5640C0 SceneTraversal_TestCellDrawable | per visible cell: cell drawable callbacks (frustum test, clip boxes) | D |
| 6 | 0x56CBA0 SceneTraversal_VisitCellTerrain → 0x56BBC0 SceneTraversal_BuildTerrainLightMasks / 0x56BAA0 SceneTraversal_SubmitTerrain | per visible cell: terrain (0x56ABF0 Terrain_BuildLeafLightMasks) and per-leaf light masks (SHADERS.md) | D, C |
| 7 | 0x55FB60 RenderEntity_SetupLights | per visible entity: bounding-volume test, light set (≤ 6 slots, device vt 0x70 = 0x5076A0 cdc::PCRenderDevice::SetLights), irradiance (vt 0x68 = 0x508570 cdc::PCRenderDevice::SetIrradianceState), then the entity's drawable (instance +0x6C drawable_6C) | D, C |

Drawables are filed into the **current** scene (device +0xFA50 currentScene) by pass bits. The model list builder is 0x50F7C0 cdc::PCRenderModelInstance::BuildDrawLists (**D**)
and the filing function is 0x50F720 PCScene_FileDrawableByPassBits (**A**, bit → list):

| Pass bit | List (scene offset) | Who sets it | Meaning |
|---|---|---|---|
| 0x0001 | list 0, +0x5F8 list0 | opaque models/terrain (with 0x200), opaque primitives | depth pre-pass |
| 0x0002 | per-light caster lists (0x504EE0 PCRenderDevice_AddShadowCaster) | material +0x44 flags_44 & 0x40000000 and blend < 4, shadow scenes only | shadow caster |
| 0x0200 | list 1, +0x608 list1 | blend mode 0–3 and opacity 1 (models: 0x201) | opaque colour pass after the depth pre-pass |
| 0x0100 | list 2, +0x618 list2 | models whose drawable +0x38 is 0 (no pre-pass), opaque primitives (0x502820 PCPrimitive::PCPrimitive) | opaque without pre-pass [INFERENCE m: +0x38 meaning] |
| 0x0080 | list 3, +0x628 list3 | opacity < 1 or blend mode ≥ 4 (models: 0x80, 0x81 with material flag 0x400) | translucent, sorted |
| 0x0800 | list 4, +0x638 list4 | material flags (+0x40 flags_40) bit 1 (0x2), added to the colour bit | alpha-only mask pass |
| 0x0400 | list 5, +0x648 list5 | material +0x44 bit 1 (0x2): the sea / refracting materials | screen readers (back-buffer copy) |
| 0x1000 | list 6, +0x658 list6 | primitive flag 0x01000000 (0x502FF0 PCNGAPrimitive::PCNGAPrimitive, **A** 0x5032B0); the screen-filter drawables (0x512FA0 PCScene_AddScreenFilters → 0x517DE0 ScreenFilter_InsertDrawables) | full-screen filters |
| 0x2000 | list 7, +0x668 list7 | primitive flag 0x40000 (0x502820 PCPrimitive::PCPrimitive / 0x502FF0 PCNGAPrimitive::PCNGAPrimitive); sets scene +0x678 readsScreen when the primitive reads the screen | after the filters |

Sort keys (**A**, comparators read in the disassembly):

- Lists 0, 1, 2 (`0x4F63E0` DrawableList_SortByState → merge sort 0x4F60C0 DrawList_MergeSortByClass): by drawable class (vtable pointer), then the class's own comparator
  (drawable vt +0x08: model 0x50E800 cdc::PCModelDrawable::Compare, terrain 0x5106E0 cdc::PCTerrainDrawable::Compare) with the pass bit in 0xA14100 g_DrawListSortPassBit. State/material order, not
  depth order.
- Lists 3 to 7 (`0x4F6410` DrawList_SortByDepthDescending → 0x4F6240 DrawList_MergeSortByDepthKey): **descending** float key at drawable +0x08 sortKey, ties by ascending int +0x0C sortTie (**A**
  0x4F6289–0x4F62AF). For primitives +0x08 = view-space z of the centre + a bias (0x502820 PCPrimitive::PCPrimitive, **D**); models fill it the
  same way in 0x50F7C0 cdc::PCRenderModelInstance::BuildDrawLists (**D**). [INFERENCE m] with z growing away from the eye this is back to front.
- Screen-filter drawables use fixed keys (**D**, constructors 0x51B5B0 PCNoiseEffect_CreateDrawable, 0x51AD20 PCFinishEffect_EffectDrawable_Construct, 0x51A390 PCFeedbackEffect_EffectDrawable_Construct, 0x5172B0 PCColorDOFEffect_EffectDrawable_Construct): Noise
  +1e7, Finish +5e6, ColorDOF = effect +0x153C sortKey, Feedback −1e7. With the descending sort, Noise draws first and Feedback
  last.

`cdc::PCModelDrawable::Draw` 0x50F4A0 (**D**) dispatches by pass: 1 → 0x5064F0 PCModelDrawable_DrawDepthPass (depth program, material +0x28 shaderLibs),
2 → 0x505D80 PCMaterial_SetupShadowPass (shadow-caster program, +0x2C shadowCasterPS, per light type), 0x200 → 0x506880 PCMaterial_DrawColorPass opaque (0x506040 PCMaterial_BeginOpaquePass: Z EQUAL, no writes),
0x80 / 0x400 → 0x506880 PCMaterial_DrawColorPass translucent (0x5066A0 PCDrawable_DrawTranslucent: material blend, Z LEQUAL, no writes), 0x800 → 0x505F40 PCShader_SetupPass800. Before the
colour passes it binds the light set (0x5042B0 PCRender_AssignLightSlots) and irradiance (0x5043D0 PCRenderDevice_SetIrradianceState). Composite program selection is in
SHADERS.md (PS slot from opacity and PSSM variant, VS slot from geometry flags). 0x100 has no material call in
0x50F4A0 cdc::PCModelDrawable::Draw, only the geometry call 0x50EE60 PCModelDrawable_DrawGeometry [U: which state it inherits].

## 4. `PCScene_Draw` 0x5150E0 (cdc::PCScene vt slot 1) — **A**

Order verified instruction by instruction (0x515105–0x515415):

| # | Address | Action | D3D9 state / targets |
|---|---|---|---|
| 1 | 0x515115–0x51513B | colour target: scene +0x1C0 renderTarget (own target, 0x5104C0 PCRenderTarget_Bind) or the device default (vt 0xEC → 0x521D30 PCDeviceManager_SetRenderTarget) | SetRenderTarget |
| 2 | 0x51514D–0x51518A | clear flags from view +0xB0 (scene +0xD0 clearFlags): 1 → TARGET, 2 → ZBUFFER\|STENCIL, 3 → all; colour +0x220, alpha forced to 0 when scene +0xEA isMainView (main view) | |
| 3 | 0x51518C (in PCScene_Draw) | 0x514680 PCScene_UploadFogConstants: fog registers (VS c22, PS c0, attenuation LUT fog row) | RENDERING.md "After geometry" |
| 4 | 0x5151F1 | cull for this scene: if the view matrix determinant is negative (mirror), swap CW/CCW (0x8A34FC g_CullModeFront / 0x8A3500 g_CullModeBack = 3/2 or 2/3) | D3DRS_CULLMODE values |
| 5 | 0x51522F / 0x51523D | PS c140 / VS c65 ← 16 registers at scene +0x49C shaderGlobals (engine globals) | SetPixel/VertexShaderConstantF |
| 6 | 0x51526B / 0x51528A | when the scene differs from the last drawn one (+0xFA54 lastScene): colour / depth surfaces from +0x1CC colourSurface / +0x1D0 depthSurface (0x519A50 PCScene_CopyColorSurface / 0x519050 PCScene_CopyDepthSurface), dropping the matching clear bits | |
| 7 | 0x5152AB | 0x521E80 PCDeviceManager_Clear Clear(flags, colour, z = 1.0, stencil +0xE4 clearStencil) | IDirect3DDevice9::Clear (vt 0xAC) |
| 8 | 0x5152B2 | **0x514F50 PCScene_DrawDepthPrepass depth pre-pass**: list 0, pass 1, Z LEQUAL + write (0x526BB0 PCStateManager_SetDepthState(4,1)). When the target needs a depth texture (own target +0x54, or the default target's +0x1D == 0) the pass renders into a colour target (colour writes 0xF, cleared to 0xFFFFFFFF / 1.0 for clear modes 2 and 3) and 0x525000 PCRenderTarget_CopySurface38To2C_guess StretchRects it into the DepthBufferTexture (global class 10); otherwise colour writes 0. Then the sub-scene list (+0x1D4 subSceneList, draw call with pass 0) [INFERENCE m] | ZFUNC 4, ZWRITE 1, COLORWRITEENABLE 0 or 0xF |
| 9 | 0x5152C4–0x5152D0 | **list 1, pass 0x200: opaque colour**, state-sorted, Z EQUAL no writes (0x506040 PCMaterial_BeginOpaquePass) | per material blend (0–3), alpha test |
| 10 | 0x5152E4–0x5152F7 | **list 2, pass 0x100** (if any): opaque without pre-pass | |
| 11 | 0x51530D–0x515319 | **list 3, pass 0x80: translucent**, back to front | Z LEQUAL, no writes, material blend |
| 12 | 0x515338–0x515381 | **list 4, pass 0x800** (only with scene +0xEA isMainView, i.e. the main view): stencil off (D3DRS 0x34 = 0), colour writes = ALPHA only (0x526C40 PCStateManager_SetColorWriteEnable(8)), Z LEQUAL no writes | writes the alpha channel the clear zeroed [U: consumer] |
| 13 | 0x51538E | **0x512F30 PCScene_DrawScreenReaders: list 5, pass 0x400 screen readers**, back to front, only when the scene draws to the device back buffer: 0x524F90 PCRenderTarget_CopyBackBufferTexture StretchRects the back buffer into an A8R8G8B8 texture (BackBufferTexture, global class 9) first, 0x525190 PCRenderTarget_ReleaseBackBufferTexture releases it after | |
| 14 | 0x5153A4–0x5153B0 | **list 6, pass 0x80: full-screen filters** (and 0x1000 primitives), only for scenes without their own target | |
| 15 | 0x5153D6–0x515401 | **list 7, pass 0x80** (0x2000 primitives); with scene +0x678 readsScreen bracketed by the back-buffer copy 0x524F90 PCRenderTarget_CopyBackBufferTexture / 0x525190 PCRenderTarget_ReleaseBackBufferTexture | |
| 16 | 0x515410 (in PCScene_Draw) | 0x510050 PCDeviceManager_PopRenderTargetAndDepth: pop render-target / depth stacks (own target) | |
| 17 | 0x51541F, 0x51544F.. | reset D3DRS 0xC3 (depth bias); free the eight lists (0x512FE0 PCDrawList_Splice) | |

## 5. EndFrame 0x509630 (PCRenderDevice vt 0x10) — **A**

| # | Address | Action |
|---|---|---|
| 1 | 0x509646 (in cdc::PCRenderDevice::EndFrame) | vt 0x88(0,0) |
| 2 | 0x509672 / 0x50967A | resource manager tick (vt 0x18 of +0xFC94 resourceManager), 0x5249B0 PCDynamicResources_Flush (dynamic resource flush) |
| 3 | 0x509699 / 0x5096A2 | SetRenderTarget(default), 0x5228A0 PCDeviceManager_SetInScene(1) |
| 4 | 0x5096B9 | IDirect3DDevice9::BeginScene (vt 0xA4) |
| 5 | 0x509711 / 0x509721 | `TimeVector` PS c53 / VS c23 = (ms mod 10⁶ × 0.001, dt) (SHADERS.md) |
| 6 | 0x50972E | 0x504A60 PCLightManager_BuildAttenuationAtlas: attenuation LUT (light falloff rows, fog row) |
| 7 | 0x509756 | **0x5050C0 PCShadowManager_RenderShadowMaps: shadow maps** (§6) |
| 8 | 0x509766–0x5097E3 | only while a queue at +0x11600 fullscreenQuadQueueCount (count) is non-empty: Z EQUAL, blend 0, full-screen textured quad 0x524DF0 PCRenderDevice_DrawFullscreenQuad [U: loading / transition images] |
| 9 | 0x509816–0x50982E | SetRenderTarget(default); **root scene list (+0xFAA8 rootSceneList)** sorted (pass 1) and drawn: every scene's `PCScene_Draw` in submission order |
| 10 | 0x509847 | 0x519360 PCScreenEffects_CopyFeedback (screen effects object +0xFDD4 fullscreenEffects): 0x51A2E0 PCFeedbackEffect_CopyFrame copies the back buffer, half size, into the Feedback texture (A8R8G8B8, +0x38 feedbackTexture) when a feedback effect ran this frame; with +0x64 secondCopyFlag / +0x6C a second full-size copy after drawing it back with alpha (1 − +0x6C) [U: which effect] |
| 11 | 0x509860 loop | reset sampler state on all 16 stages |
| 12 | 0x509879 | IDirect3DDevice9::EndScene (vt 0xA8) |
| 13 | 0x509888 | 0x5228A0 PCDeviceManager_SetInScene(0) |
| 14 | 0x5098B5 (in cdc::PCRenderDevice::EndFrame) | Present through +0xFC90 swapChain vt 0x18(0,0,0); or, with a capture object at +0xFC8C captureObject, set its "frame ready" byte instead |
| 15 | 0x5098CA.. | light manager end-frame (0x504C50 PCLightManager_EndFrame), transient render targets released (0x507F60 PCRenderDevice_ReleaseTransientTargets), deferred deletes (0x4F3900 PCRender_FlushDeferredDeletes), heap reset (0x47AB90 PCRenderDevice_ResetFrameHeap) |

Because step 9 draws the whole root list before step 10, the feedback copy contains the 2-D/text scene too
([INFERENCE m]: the HUD text is drawn in that scene).

## 6. Shadows

| Item | Evidence |
|---|---|
| 0x5050C0 PCShadowManager_RenderShadowMaps: sampler 14 unbound; every light whose PCRenderLight is shadow-capable is given atlas tiles by 0x504F30 ShadowAtlas_AllocateLightTiles: tile size ≤ 2048, tiles per light = light +0xF4 (4 for the sun's PSSM splits), ≤ 16 tiles in total, at most two 2048² tiles, within a pixel budget (+0x144). The sun (type 2) is placed first. With `EnableShadows` off (device manager +0x184 = 0) only the first light whose DTP byte +0x144D is set still gets a map | D |
| Render: 0x515980 Shadow_BindAtlasTarget (atlas target; colour writes 0 when hardware shadow maps, +0x167C) → 0x504960 Shadow_RenderAllLights → per light 0x50DB20 Shadow_RenderLightMap: type 1 (spot) 0x50C420 PCRenderLight_RenderSpotShadowMap (perspective map), type 2 (sun) 0x50CCB0 PCRenderLight_RenderPssmShadows (PSSM, 4 splits). Each clears (0x521E80 PCDeviceManager_Clear flags 3, z 1.0) and draws pass 2 (0x4F63E0 DrawableList_SortByState/0x4F6080 DrawableList_DrawAll with 2) with depth bias / slope bias D3DRS 0xC3 / 0xAF from the light | A (call sequence of 0x50CCB0 / 0x50C420) |
| After: Z LEQUAL write, colour 0xF; sampler 14 = the atlas, with `GET4` (0x34544547) in D3DSAMP_MIPMAPLODBIAS when Fetch4 is used (+0x167D) | D |
| Atlas layout, split distances, matrices, PS variants (Fetch4 / 4-tap / hardware PCF): SHADERS.md "PSSM" (Wine-read) | C |

Settings bytes of `g_pcDeviceManager` used by the render path, matched against `PCDisplaySettings_LoadFromRegistry`
0x51E120 PCDisplaySettings_LoadFromRegistry (settings block copied at device manager +0x15C deviceSettings; **D**, consistent for every byte below, [INFERENCE h]):

| Device manager byte | Registry value | Used by |
|---|---|---|
| +0x181 | EnableFullscreenEffects | filters (0x51CD90 PCFullscreenFilters_Configure, 0x516E70 PCColorDOFEffect_Accumulate) |
| +0x182 | EnableDepthOfField | ColorDOF (0x516E70 PCColorDOFEffect_Accumulate, RENDERING.md) |
| +0x184 | EnableShadows | 0x5050C0 PCShadowManager_RenderShadowMaps, 0x504CC0 PCRenderLight_BuildSpecialLightSet, 0x506880 PCMaterial_DrawColorPass |
| +0x192 | AlwaysRenderZPassFirst | [U] no reader found by text search |
| +0x198 | EnableReflection | planar reflection 0x5CE800 Reflection_RenderMirroredScene |
| +0x199 | EnableWaterFX | ripple map 0x515FD0 cdc::PCWaterSurface::CreateResource (§7.2) |
| +0x19A | EnableVolumetricFX | under-water light rays 0x6D8C20 Water_DrawUnderwaterPass / 0x6D9660 UnderwaterRays_DrawInterior |

## 7. Water

### 7.1 Surface shading

The sea / pool materials are translated D3D9 programs (SHADERS.md). A material with +0x44 flags_44 bit 1 is a **screen reader**:
it skips the depth pre-pass and the opaque list and draws in list 5 (pass 0x400) after the translucent list, with the
back buffer copied into BackBufferTexture (class 9) and the pre-pass depth in DepthBufferTexture (class 10) (§4 steps
8 and 13, **A**/**D**). It uses the translucent material state (0x5066A0 PCDrawable_DrawTranslucent: blend from the material, Z LEQUAL, no writes).

Per-drawable water parameters come from the water volume's draw hook **0x69DFB0 Water_SetWaveShaderParams** (registered by the volume type
hook 0x6AC720 WaterVolume_TypeHookInit through 0x774230 DrawHook_Register, **D**):

- VS InstanceParams 3–6 (c60–c63): wave numbers, phases, heights of the four sea waves (RENDERING.md "Planar
  reflection", Wine-read values). The program lowers each vertex by Σ h (1 − sin(k·x + phase)) (C; verified in the l2
  sea program, RENDERING.md).
- Gameplay surface: **0x69DA80 Water_GetWaveHeight** returns Σ_{i=0..3} h_i (sin(a_i) − 1) with h at volume +0x110..+0x11C (**D**; four calls
  of 0x813680 CRT_CIsin, sin per GAMEPLAY.md / memory note "SIN not cos", **V** in ENGINE_ARCHITECTURE.md). Callers 0x6ACFD0 WaterVolume_GetWaveOffset,
  0x6AD010 WaterVolume_GetSurfaceZ, 0x6ADA00 Water_UpdateVolumeQueries_guess (volume queries). Render and gameplay use the same four waves.
- Ripple map (§7.2) as instance texture 0, and, with component flag 8, the refraction target's two textures as
  instance textures 1 and 2 (§7.3).

### 7.2 Ripple map (`cdc::PCWaterSurface`, interface `cdc::IRippleMap`) — new finding

- Created by the volume type hook 0x6AC720 WaterVolume_TypeHookInit when the water component flags (+0x7C) have bit 2 (0x4) set, sized to the
  volume box, through device vt 0xBC = 0x507370 cdc::PCRenderDevice::CreateWaterSurface → ctor 0x515ED0 cdc::PCWaterSurface::PCWaterSurface (**D**). The l2_cliffclimb sea's +0x7C = 0xF
  (RENDERING.md, Wine-read), so it has one [INFERENCE h].
- Resource create 0x515FD0 cdc::PCWaterSurface::CreateResource (only with EnableWaterFX): a G16R16 texture (D3DFMT 0x22 checked by 0x5215B0 PCDeviceManager_CheckTextureFormat), one texel
  per 50 world units (extent × 0.02), at most 384 × 384, and three CPU float buffers (**D**).
- Update 0x516490 (IRippleMap vt +0x0C), called from 0x69DFB0 Water_SetWaveShaderParams every time the water drawable is drawn with the list of
  disturbances from 0x5C0480 Water_GetRippleDisturbances; it returns early unless more than 1/30 s passed since the last step (**D**: compare with
  0.033333335). So the ripple simulation runs at most at 30 Hz on the CPU and is uploaded to the texture the water
  program samples.
- This contradicts GAMEPLAY.md "Interactive surface … TRU does not simulate ripples": tru.exe has a render-side ripple
  height map (it does not feed gameplay). Its disturbance sources (0x5C0480 Water_GetRippleDisturbances) and solver are not decoded yet.

### 7.3 Refraction view (water component flag 8)

0x69DBC0 Water_RenderRefractionView (**D**), at most once per frame (flag 0xED00C4 g_WaterRefractionDrawnThisFrame, reset by 0x69D740 Water_ResetFrameFlags at the start of GAMELOOP_DrawFrame), when
at least one such volume is visible (0xED00C0 g_VisibleRefractionWaterCount counts them, 0x6AC720 WaterVolume_TypeHookInit):

- creates a transient target with device vt 0xCC(50, 50, 0x5B). Target flags (0x5103D0 cdc::PCBaseRenderTarget::PCBaseRenderTarget / 0x5101A0 cdc::PCBaseRenderTarget::CreateSurfaces / 0x50FEC0 cdc::PCBaseRenderTarget::GetWidth, **D**):
  0x10 = sizes in percent of the back buffer, 0x01 colour texture (A8R8G8B8), 0x02 depth as a texture, 0x08 transient.
  So a half-resolution colour + depth target.
- renders the scene into it through Scene vt 0x7C with a horizontal clip plane at water height + 30 (camera above
  water, facing down, keeps what is under the surface) or −(height − 30) facing up (camera under water).
- 0x69DFB0 Water_SetWaveShaderParams then binds its textures (vt +0x24 and +0x2C [INFERENCE m: colour and depth]) as instance textures 1 and 2,
  i.e. the material texture classes 2 and 3.

SHADERS.md treats classes 2 / 3 of the l1_seatop sea (5990) as "unsupplied … [I]" and feeds full-resolution copies of
the opaque scene. tru.exe feeds a half-resolution render of only the part of the scene below (or above) the water
plane. Visible consequence in OpenUnderworld Original: objects above the surface (yacht hull, Lara's upper body,
cliffs) can show up in the refraction where tru.exe clipped them away, and the refraction is sharper than tru.exe's
half-resolution target.

### 7.4 Planar reflection

- Plane registration 0x5C5B80 TerrainCallback::RegisterReflection / 0x5C5890 Reflection_AddPlane ("Multiple reflection planes visible at once!") happens while the main scene
  is filled; 0x5CE800 Reflection_RenderMirroredScene consumes the plane at the start of the **next** frame (it runs in 0x5CEBC0 Render_SetupFrameAndMainScene before 0x5D9F90 GAMELOOP_FillMainScene) and
  clears it (0xDA61C4 g_ReflectionPlane = 0 at exit) (**A** for the order in 0x5CEBC0 Render_SetupFrameAndMainScene, **D** for the body). So the reflection lags the
  plane by one frame. Gated by EnableReflection (+0x198).
- Target: 0x5CAE70 Reflection_InitTarget vt 0xCC(50, 50, 25 = 0x19): 50 % × 50 % colour target (C for the call, flags decoded above).
- The mirror view's negative determinant flips the cull mode in PCScene_Draw step 4 (**A**).

### 7.5 Under-water pass and light rays

0x6D9DA0 Underwater_UpdateState → 0x6D8C20 Water_DrawUnderwaterPass / 0x6D9660 UnderwaterRays_DrawInterior (RENDERING.md "Under water", Wine-confirmed). New detail from this pass: the ray target
is created with vt 0xCC(0x32, 0x32, 0x19) and a second one with vt 0xCC(0x19, 0x19, 0x19) (**D**). With flag 0x10 the
sizes are **percent of the back buffer** (50 % and 25 %), not 50 × 50 pixels as RENDERING.md says. The rays need
EnableVolumetricFX (+0x19A). Which pass list the full-screen draw lands in is not decoded [U]; the cdc design (list 7 =
after the filters) fits RENDERING.md's placement after the screen filters [INFERENCE l].

## 8. Lighting limits (summary, details in SHADERS.md)

| Item | Original | Evidence |
|---|---|---|
| Lights per drawable | 6 slots: ≤ 3 special (cookie spots ≤ 2 in slots 0–1, shadow casters) + ≤ 3 plain (slots 3–5), overflow into free special slots; chosen per entity from the lights touching it (entity +0x10C, +0x12C minus the sun, receiver masks) | C (0x55FB60 RenderEntity_SetupLights, 0x504CC0 PCRenderLight_BuildSpecialLightSet, 0x5042B0 PCRender_AssignLightSlots) |
| Terrain | two 64-bit masks per node-tree leaf over the cell's light table | C (0x5128B0 cdc::PCRenderTerrain::DrawNodes → 0x511810 PCRenderTerrain_DrawColourPass, 0x56ABF0 Terrain_BuildLeafLightMasks) |
| Sun | separate registers c208–c212 + b6, cookie c176/c177 | C |
| Ambient / irradiance | dynamic objects: unit light-probe SH sampled at the entity centre per frame (0x55F530 SceneEntity_SampleIrradiance → 0x52A450 IrradianceVolume_SampleProbes), PS c70–c76; static geometry: light maps (class-1 instance textures, texcoord1) and the unit ambient `g_Ambient` c15 | C |
| Shadow maps | sun PSSM 4 splits; spot lights with DTP +0x144C get atlas tiles (≤ 16 tiles total, §6) | C, D |
| Light-map scale | PS c148/c149 GlobalParams | C |

## 9. Comparison with OpenUnderworld

OU frame order (both renderers; GL `GlRenderer::drawFrame` gl/GlRenderer.cpp:1050–1247, Vulkan
`VkRenderer::drawFrame` vk/VkRenderer.cpp:855–1766):

1. unit look / dynamic lights / exterior follow, water field and ocean compute;
2. sun shadow map (`drawShadowMap` / `recordShadowPass`), Original PSSM atlas (`drawPssm` / `recordPssmPass`);
3. planar reflection (`drawReflection` / VkRenderer.cpp:1178–1267, half size);
4. AO / RT pre-pass and CORTAO / RT indirect (when enabled);
5. main pass: exterior then depth clear, opaque in mesh order, blended back to front by mesh centre;
6. screen readers after the main loop from scene copies (`drawScreenReaders` / `screenDraws_` after `recordWaterCopies`);
7. Enhanced water surfaces, splash fluid; FX batches; debug lines; under-water particles;
8. resolve, filter blur chain, shafts; post pass (tone map, FXAA, screen filters, brightness, atmosphere, under-water
   pass and rays, fade); feedback copy; overlay (HUD, menus); present.

Status: **identical** = same algorithm and data; **translated** = the original shader/data path reproduced on modern
APIs; **enhanced replacement** = an OU technique standing in for or added to the original (kept, not proposed for
removal); **reordered** = same pass, different position; **missing** = no equivalent in the Original preset.

| Original pass (§) | OU Vulkan | OU OpenGL | Status | Original preset: visible consequence |
|---|---|---|---|---|
| BeginFrame / scene stack (§2) | `drawFrame` | `drawFrame` | different design (immediate) | none |
| Scene traversal, portal culling (§3) | game-side `unitClips` → `clipTo` scissors, `drawOrder`, LOD (`lodShown`) | `scissorFor`, same helpers | reconstructed | portal clipping is a screen scissor, not a per-cell frustum: geometry can pass where tru.exe culled it (RENDERING.md "Portal clipping") |
| Light set ≤ 6 per drawable, terrain masks, irradiance (§8) | `original::lightSet`, `IrradianceSlots` (OriginalShading.hpp:67, :93) | same | translated | per mesh, not per drawable piece |
| Time / fog / attenuation LUT (§5 steps 5–6, §4 step 3) | `original::fillFrame`, `attenuationLut` | same | translated | none known |
| Shadow atlas: sun PSSM (§6) | `recordPssmPass` (FrameOptions::pssm) | `drawPssm` | translated | matches Wine-read splits (SHADERS.md) |
| Shadow atlas: spot / shadow-casting lights (§6) | RT local-light shadows (`rtLights`) when RT is on; Original cutscenes: the exe's spot maps in the PSSM atlas (`original::LightMap`) | none | enhanced replacement (RT) / **missing** in Original play | in Original without RT, torches and the flashlight light through walls and objects |
| Sun shadow map for generic shading | `recordShadowPass` | `drawShadowMap` | enhanced (OU's own) | n/a |
| Planar reflection (§7.4) | VkRenderer.cpp:1178–1267, same-frame plane, oblique near plane | `drawReflection` | translated, **reordered in time** | OU uses this frame's plane (tru.exe: last frame's); OU picks the nearest reflecting mesh's mean z, tru.exe the drawable's registered plane. No visible lag in OU |
| Refraction view (§7.3) | scene copies (`recordWaterCopies`) bound as classes 2/3 | screen copies in `drawScreenReaders` | **missing** (approximated) | above-water objects can leak into the sea's refraction; full resolution instead of half. Capture (§13.2 row 3): tru.exe renders a 640x360 colour + INTZ depth view with its own clip plane every frame the sea is visible (BUGS OU-WAT-015) |
| Ripple map (§7.2) | none in Original; Enhanced: GPU eWave field (`WaterField`) | same | **missing** in Original / enhanced replacement | Original water shows no ripples around Lara where tru.exe (EnableWaterFX) had a 30 Hz ripple map |
| Clear (§4 step 7) | colour (0.08, 0.09, 0.11), depth 1 | same | different value | only where nothing is drawn; tru.exe clears to a per-unit colour with alpha 0 (l3_main_bedroom (45, 26, 0), l2_cliffclimb (111, 122, 125), §13.3) |
| Depth pre-pass (§4 step 8) | only with AO / RT (`prepassPipelines_`) | AO pre-pass only | reordered (opaque draws LESS + write instead of pre-pass + EQUAL) | none for opaque; see blend 2–3 below |
| DepthBufferTexture (class 10) | depth copy (`recordWaterCopies`) | `opaqueDepthFbo` blit | translated | none known |
| Opaque list, state-sorted, Z EQUAL (§4 step 9) | opaque in mesh order | same | reordered (order irrelevant with depth test) | none |
| Blend modes 2–3 in the opaque list (§3) | drawn in the back-to-front blended part with depth writes (`SubMesh::depthWrite`) | same | **reordered** | tru.exe blends foliage edges over whatever opaque was drawn earlier in state order and lets later geometry behind fail EQUAL; OU blends over the finished opaque scene, so OU edges are cleaner than the original [INFERENCE m] |
| Opaque without pre-pass, list 2 (§4 step 10) | part of opaque | same | equivalent | none |
| Translucent list, back to front by view depth (§4 step 11) | back to front by mesh-centre distance, per mesh | same | translated (coarser key) | sorting differs inside one mesh and when centres cross; FX are not interleaved (below). Capture: instance drawables strictly back to front (§13.4); two-sided blended batches are two draws, back faces then front (OU too since 2026-11-20, BUGS OU-REN-011) |
| FX / particles / weather drops (PCPrimitives in list 3, §2) | FX batches after the water (`fxBatches`; the original rain drops are appended as additive quads, `fx/Weather.hpp`) | `drawFx` after the water | **reordered** | particles behind a translucent mesh draw over it in OU; in tru.exe they sort with translucent meshes (capture: 45 blend-state changes among 260 bedroom translucent draws, §13.4). Fixed-function sprites (glows) are drawn after the filters in tru.exe (§13.2 row 10), before them in OU, so OU's glows are bloomed |
| Alpha-only mask pass 0x800 (§4 step 12) | none | none | **missing** | capture: heat-haze cards write their luminance into the back buffer's alpha; no reader in the captured frames (§13.6 1): none visible |
| Screen readers with back-buffer copy, list 5 (§4 step 13) | `screenDraws_` after `recordWaterCopies` (second pass) | `drawScreenReaders` | translated; the **sea reordered** | copy taken after all blended draws in both (same as tru.exe). The l2_cliffclimb sea is not a list-5 reader in tru.exe: its pieces are depth-sorted in the translucent list and read the refraction / reflection targets (§13.3 b); OU draws it after all blended draws, so a translucent mesh or particle in front of the sea is covered by it [INFERENCE m] |
| Enhanced water, splash fluid, FFT ocean, caustics | `water*` pipelines, `recordFluid`, `recordOcean`, `recordAgWater` | `drawWater`, `drawAgWater`, `runOcean` | enhanced replacement | Enhanced only |
| Screen filters, list 6 (§4 step 14) | post pass `filter.glsl` | same | translated, **reordered** | tru.exe order (descending keys): Noise → Finish → ColorDOF → Feedback. OU `ouScreenFilter`: ColorDOF → Finish → Feedback → tints → Noise. Noise is drawn under the bloom / DOF in tru.exe and on top in OU; whether bloom is drawn before or after DOF also differs [INFERENCE m: key semantics read from the constructors]. Finish composite adds `a · (M(c) + α_b · a · c)` in tru.exe and, since 2026-11-20, in OU (BUGS OU-REN-010) |
| List 7 (0x2000 primitives, §4 step 15) | under-water pass / rays in post after the filters | same | translated [INFERENCE l] | capture: fixed-function sprite primitives and one 1024x256 textured quad after the filters (§13.2 row 10) |
| Under-water full-screen pass + rays (§7.5) | `ouWaterPass` / `ouRays` in post | same | translated; **missing above water** | the ray target is 50 % / 25 % of the screen in tru.exe (capture: 640x360 / 320x180 at 1280x720), OU rasterises 50 × 50 texels (RENDERING.md) → OU's rays are much blurrier at high resolutions [INFERENCE m]. tru.exe also renders the ray volume with the camera above the water (l2_cliffclimb deck, §13.2 row 5) and composites it before the filters; OU only under water. Visible effect above water not established [U] |
| 2-D/text scene (§2) | overlay after post (`drawOverlay`) | `drawOverlay` | translated | none |
| Brightness: D3D gamma ramp (0x5222D0 PCDeviceManager_ApplyGammaRamp, whole display) | post-pass gamma before the overlay | same | translated | in tru.exe the HUD is brightened too; in OU it is not |
| Feedback copy after all scenes (§5 step 10) | copy of the post output before the overlay (VkRenderer.cpp:1610) | before the overlay (GlRenderer.cpp:1240) | translated, **reordered** | tru.exe's copy includes the text/HUD scene [INFERENCE m]; in feedback effects tru.exe shows ghosted HUD trails, OU does not |
| AO (none in tru.exe) | CORTAO / RT AO | CORTAO | enhanced (added) | n/a |
| RT sun shadows, RT reflections, FSR, frame generation, Anti-Lag | VkRenderer | — | enhanced (added) | n/a |
| Present: interval ONE/TWO/IMMEDIATE (TIMING.md) | swapchain present mode | `SDL_GL_SetSwapInterval` | translated | none |

## 10. Corrections to existing documents (found by this trace)

| Document | Statement | Correction | Confidence |
|---|---|---|---|
| TIMING.md "Per-frame order" | GAMELOOP_Frame = Process, poll, DrawFrame, UpdateTime | there are also 0x483810 GAMELOOP_UpdateInputFilters, 0x78BCC0, 0x5D4520 GAMELOOP_UpdateUnitsAndInstances before and 0x5C1B50 StreamTracker_FindLoadedUnit, 0x5B8FC0 Stream_UpdateStreamingSet after DrawFrame (**A** 0x5DFFE1–0x5E003A); none is render code [INFERENCE m] | high (calls) |
| `Font_Flush` 0x5C5A30 (tru_gog.csv, medium) | font flush | it ends the main scene, draws the 2-D scene and calls EndFrame (vt 0x10): the frame end | high |
| GAMEPLAY.md "Interactive surface" | "TRU does not simulate ripples" | tru.exe has a render-side ripple map at ≤ 30 Hz (§7.2) | medium-high |
| RENDERING.md "Under water" light rays | "50 × 50 A8R8G8B8 target" | 50 % × 50 % of the back buffer (target flag 0x10), plus a 25 % target | medium-high |
| SHADERS.md "Screen targets" | sea instance classes 2/3 unsupplied, fed with scene copies | they are the refraction view's colour / depth (§7.3) | medium |

## 11. Open questions

Questions 1, 2, 3, 4, 6, 9 and 11 are answered or narrowed by the D3D9 capture: §13.6.

1. Consumer of the alpha-only pass 0x800 (materials with flags +0x40 flags_40 bit 1) and of the alpha the main scene clears to
   0: Finish (bloom) mask, DOF or something else? Needs the filter shaders' CTAB or a Wine capture of the back-buffer
   alpha.
2. The ripple map: disturbance list 0x5C0480 Water_GetRippleDisturbances, solver in 0x516490 cdc::PCWaterSurface::Update, how the water programs sample the G16R16 texture;
   which shipped volumes set component bit 0x4 and bit 0x8.
3. Refraction view: confirm Scene vt 0x7C's clip-plane use and that vt +0x24 / +0x2C of the target are colour and depth
   (Wine: dump instance textures 1/2 of the l1_seatop sea).
4. Which list the under-water full-screen draw and the rays use (0x1000 or 0x2000), i.e. whether they are filtered.
5. ColorDOF keys (+0x153C) for the two ColorDOF effects (+0x0C and +0x10 of the effects object), to fix the filter
   order relative to Finish.
6. Clear colour of the main view (+0x220) and the clear mode (+0xB0) for the main scene.
7. List 2 (pass 0x100) for models: which drawables have +0x38 = 0, and what state 0x50EE60 PCModelDrawable_DrawGeometry uses without a material call.
8. The queued full-screen image draw in EndFrame (§5 step 8, +0x11600).
9. Sub-scene lists (+0x1D4): which scenes share a depth target with an open scene and where exactly they draw.
10. `AlwaysRenderZPassFirst` (+0x192): no reader found by text search of the decompile; check indirect reads.
11. Does OU's mirrored reflection camera reproduce the cull flip of PCScene_Draw step 4 (both renderers use a fixed
    CCW front face)? Check by rendering a single-sided mesh in the reflection.
12. Second copy in 0x519360 PCScreenEffects_CopyFeedback (+0x64 / +0x6C): which effect uses a full-size frame copy faded by (1 − +0x6C).

## 12. How to reproduce the key reads

- Call order: `objdump -d -M intel --start-address=0x5150e0 --stop-address=0x515470 tru.exe` (PCScene_Draw), the same
  for 0x509630 (EndFrame), 0x50F720 PCScene_FileDrawableByPassBits (pass → list), 0x507BF0 (EndScene), 0x517DE0 ScreenFilter_InsertDrawables (filter insertion), 0x4F6240 DrawList_MergeSortByDepthKey (sort
  direction), 0x5DFFE0 GAMELOOP_Frame / 0x5DA1C0 GAMELOOP_DrawFrame / 0x5CEBC0 Render_SetupFrameAndMainScene / 0x5C5A30 Font_Flush / 0x5BFD60 Render_Draw2DScene / 0x5D9F90 GAMELOOP_FillMainScene (frame driver).
- Bodies: `decomp_all.c` sections `/* ==== 005150e0 ... */` etc.; vtables from `rtti.tsv` (slot lists).

## 13. Runtime capture under Wine (2026-11-20)

**Method.** apitrace 14.0's `d3d9.dll` wrapper (win32 release, `lib/wrappers/d3d9.dll`) placed next to tru.exe in a
private game copy; it forwards to the prefix's DXVK `d3d9.dll` and records every D3D9 call with its arguments and
shader disassembly. Session `tools/wine-ref/sessions/render_capture.sh` (`SCENE=bedroom | cliffclimb | sharks`, each a
new game; the scene is held still for the trace's last seconds), reduction `tools/wine-ref/py/d3d9_frames.py` (`index`,
`frame`, `sort`, `shader`, `lod`) with the Linux apitrace 14 `apitrace dump`. Traces and reductions stay in the work
directory: `/mnt/4TBNVMEXT4/openunderworld-work/rendercap10/{bedroom,cliffclimb,sharks}/` (`tru.trace` 16.9 / 18.1 /
21.6 GB, `frame*.txt`, `sort3.txt`, `shot.png`, `cam.txt` / `rec.txt`). Settings of the capture prefix: 1280x720,
`EnableShadows` 1, `EnableReflection` 1, `EnableWaterFX` 1, `EnableVolumetricFX` 1, `EnableFullscreenEffects` 1,
`EnableDepthOfField` **0**, `AntiAliasing` 0, `DisableHardwareShadowMaps` 0, VSync off. Device: PUREDEVICE + hardware
vertex processing, A8R8G8B8 back buffer, no auto depth surface, `PRESENT_INTERVAL_IMMEDIATE`.

API caveat: capability-dependent branches are DXVK's. DXVK reports `INTZ` and hardware shadow maps, so the main depth
is an INTZ depth *texture* (no colour target + StretchRect of §4 step 8) and the shadow atlas is a D16 depth texture
with a `D3DFMT_NULL` colour target (§6 "hardware shadow maps"). A GPU without them takes the other branch.

### 13.1 l3_main_bedroom, prologue corridor (frame calls 20000495..20004640, 504 draws)

| # | Calls | Target / depth | What (state) | § |
|---|---|---|---|---|
| 1 | 20000501 | — | `BeginScene`: the only D3D scene of the frame (one BeginScene / EndScene per frame) | §5 4, 12 |
| 2 | 20000515..697 | NULL-format 4096x3072 / D16 texture 4096x3072 | shadow atlas, 3 tiles, each `Clear(target \| z, 0xFFFF00, 1)` then LEQUAL + write, colour writes 0, cull none: 39 / 13 / 9 draws | §6 |
| 3 | 20000699..719 | back buffer / INTZ 1280x720 | main view `Clear(target \| z \| stencil, 0x002D1A00)`: rgb (45, 26, 0), alpha 0 | §4 1, 2, 7 |
| 4 | 20000730..916 | same | depth pre-pass: LEQUAL + write, colour writes 0, cull CW or none per material (53 draws) | §4 8 |
| 5 | 20000950..2028 | same | opaque: EQUAL, no write, colour writes RGBA (one run RGB), 84 draws | §4 9 |
| 6 | 20002064..4232 | same | translucent: LEQUAL, no write, SRCALPHA / INVSRCALPHA or ONE, colour writes **RGB** (alpha kept), alpha test on: 226 particle draws, then Lara's two-sided blended batches as CCW + CW pairs, 260 in all | §4 11 |
| 7 | 20004260..447 | same | alpha only (`COLORWRITEENABLE` = A), SRCALPHA / ONE: 42 heat-haze cards whose PS fades by the INTZ depth and writes luminance × c100.x / 3 | §4 12 |
| 8 | 20004448..478 | same | `StretchRect` back buffer → 1280x720 A8R8G8B8 (BackBufferTexture), then the heat-haze screen reader (the copy's rgb at a normal-mapped screen offset; it does not read the copy's alpha) | §4 13 |
| 9 | 20004479..583 | 640x360 targets | Finish: `StretchRect` → 640x360, 4-tap ps_2_0 blur passes (a fraction pass blended at 0.839), composite onto the back buffer SRCALPHA / ONE through three 256-entry curve textures (vertex alpha 0x38) | §4 14 |
| 10 | 20004613 | back buffer | one fixed-function textured quad (a 1024x256 texture made at load, call 1437), z off [U] | §4 15 / 0x5CDF30 ScreenOverlay_DrawSlots |
| 11 | 20004626..640 | same | `Clear(z \| stencil)`: the 2-D scene, no draws (no HUD while idle); `EndScene`, `Present` | §2 |

### 13.2 l2_cliffclimb, yacht deck (frame calls 82812962..82830881, 5204 draws)

| # | Calls | Target / depth | What | § |
|---|---|---|---|---|
| 1 | 82812981..82816127 | shadow atlas | 8 tiles (67 / 131 / 125 / 33 / 247 / 469 / 442 / 87 draws); which tiles are the sun's 4 PSSM splits is not split out [U] | §6 |
| 2 | 82816140..82817874 | 640x360 A8R8G8B8 / 640x360 D24S8 | **planar reflection**: `Clear(all, 0x006F7A7D)`, user clip plane 0 (`SetClipPlane`, clip space), pre-pass cull **CCW** (the main view's CW flipped), opaque EQUAL, translucent with colour writes RGBA, two-sided pairs CW + CCW | §7.4, §4 4 |
| 3 | 82817880..82821058 | 640x360 A8R8G8B8 / 640x360 INTZ texture | **refraction view**: same clear, its own clip plane 0, cull CW, pre-pass / opaque / translucent | §7.3 |
| 4 | 82821059..82823749 | back buffer / INTZ 1280x720 | main view `Clear(all, 0x006F7A7D)`: rgb (111, 122, 125), alpha 0; depth pre-pass | §4 7, 8 |
| 5 | 82823750..82823881 | 640x360 + the reflection's 640x360 D24S8; 320x180 | inside the depth pass: a full-screen quad with depth ALWAYS writing `oDepth` from the INTZ main depth (half-size depth copy), `Clear(target \| stencil)`, a 384-primitive volume mesh drawn additively and depth-tested (VS reads InstanceParams c57–c63), a 9-tap blur to 320x180 and back: the volumetric ray targets (50 % / 25 %) [INFERENCE m: sizes and passes as 0x6D8C20 Water_DrawUnderwaterPass / 0x6D9660 UnderwaterRays_DrawInterior], drawn with the camera **above** the water | §4 8 sub-scene, §7.5 |
| 6 | 82823938..82828042 | back buffer | opaque EQUAL (~1100 draws) | §4 9 |
| 7 | 82828116..82830112 | same | translucent, 403 draws: the sea (material PS of call 13277874: refraction colour + depth of row 3, reflection of row 2, two 1024² normal maps) in pieces among the other translucent draws, Lara's two-sided pairs, FX particles alternating ONE / INVSRCALPHA, fixed-function sprites, and last the ray composite (screen-space, z off, ONE, × c100.x × c132) | §4 11 |
| 8 | 82830113..82830404 | same | `StretchRect` → BackBufferTexture; 22 screen readers (copy + INTZ depth; one of 183 primitives with an environment cube) | §4 13 |
| 9 | 82830405..82830523 | 640x360 → 80x45 → 160x90 → 320x180 → 640x360 | Finish: blur 3 levels down, 4-tap steps back up, composite SRCALPHA / ONE without curves (PS of call 13365863) | §4 14 |
| 10 | 82830539..82830855 | back buffer | after the filters: fixed-function sprite primitives (ONE / INVSRCALPHA, LEQUAL) and the 1024x256 quad: list 7 | §4 15 |
| 11 | 82830868..881 | — | `Clear(z \| stencil)` (2-D scene), `EndScene`, `Present` | §2 |

### 13.3 What the capture confirms, corrects and adds

- **Confirmed** (§2–§7): one D3D scene per frame with the shadow atlas first (EndFrame §5); the root order reflection →
  refraction → main → 2-D (§2); pre-pass LEQUAL + write with colour writes off, opaque EQUAL without writes,
  translucent LEQUAL without writes, alpha-only pass, back-buffer copy then screen readers, filters (§4 8–15); the
  mirror view's cull flip (§4 4, **A**); the refraction view's user clip plane and half-size colour + depth targets
  bound to the sea (§7.3, open question 3); 50 % / 25 % ray targets (§7.5 correction of RENDERING.md); the Finish
  blur "down to level ceil(r), back up by 4-tap steps, the fraction blended" (EFFECTS.md 0x519F20 PCRender_MipBlur); G16R16 ripple
  textures of at most 384² (§7.2: three dynamic 384x384 G16R16 textures for the l2_cliffclimb sea, three 177x129 and
  three 257x285 for other volumes; none of them was bound in the captured frames, so how the sea samples them stays
  open).
- **Corrected**: (a) translucent colour writes are RGB only in the main view (alpha is kept for the alpha-only pass),
  RGBA in the mirror and refraction views; (b) the sea is not a list-5 screen reader in this view: it is drawn in the
  translucent list (pass 0x80) in depth-sorted pieces and reads the refraction / reflection targets, while the list-5
  draws (after the back-buffer copy) are other materials (heat haze, an environment-cube surface); (c) with INTZ the
  depth texture is the depth surface itself, no StretchRect; (d) the main view's clear colour is per unit, not a
  constant: (45, 26, 0) in l3_main_bedroom, (111, 122, 125) in l2_cliffclimb, alpha 0.
- **Added**: (a) two-sided blended batches are drawn twice in a row, back faces (`D3DCULL_CCW`) then front faces
  (`D3DCULL_CW`), the reverse in the mirror view (BUGS OU-REN-011); (b) the volumetric ray pass runs as a sub-scene
  inside the main depth pass even with the camera above water, and its composite is the last translucent draw, before
  the back-buffer copy and the filters (open questions 4, 9); (c) fixed-function sprite primitives are drawn after the
  filters (list 7), so they are not bloomed; (d) the Finish composite is `M(c) + c · c.a · a` with `a` the quad's
  vertex alpha, the blur passes writing their vertex alpha (BUGS OU-REN-010); (e) only `D3DRS_DESTBLEND` changes
  during play (INVSRCALPHA / ONE); `SRCBLEND` is not set at all in the captured frames (its value from start-up was not
  read), and no draw reads the destination alpha.

### 13.4 Transparency sort

The translucent list is not state-sorted: in the bedroom frame its blend state changes 45 times among 260 draws (ONE
fire / INVSRCALPHA smoke particles interleaved). Instance drawables come in strictly decreasing origin view depth (VS
c3.w): l2_cliffclimb 19197.8 → 18279.8 → 17716.4 → 15609.0 → 15539.9 → 955.0 (Lara, 23 draws together) → −1.8 →
−1283.9 (`cliffclimb/sort3.txt`): back to front, as §3's descending key. World-space drawables (terrain pieces, sea
pieces, particles) carry the view-projection translation in c3 (24244.1 / 7541.8 for all of them), so their order
cannot be ranked from the constants; the sea's pieces are spread over the list (34 at its start, the nearest two near
its end), consistent with a per-drawable depth key [INFERENCE h].

### 13.5 Batch LOD switching

Session `SCENE=sharks` (Lara treading at the l2_cliffclimb open-water point, the water camera 3160 above her, three
`shark_blueshark` circling; `sharks/lod600.txt` = `d3d9_frames.py lod tru.trace 600 6867,2610,1472`, the model's
three batch totals [O-data: `ou-asset stats pc-w\shark_blueshark.drm`, ranges [0, 3160.56] / [3160.56, 4740.83] /
[4740.83, ∞), MESHES.md]). Over the last 600 frames (sharks in view in the last 171) every shark instance is drawn
with exactly **one** LOD per pass, the same one in the main pre-pass, the main opaque pass and the refraction view:
the middle LOD (2610 primitives) at origin distances 3934..4751 (107 frames, 493..599), the far LOD (1472) at
4774..5587 (64 instance-frames). The switch lies between 4751 and 4774 units from the camera to the model's origin;
tru.exe measures to the bounding-sphere centre (≈ 148 units from the origin [I: the batch's bounding-box centre]), so
this is the decoded 4740.83 bound within that offset. No shark came nearer than 3934, so the near switch (3160.56) was
not crossed. The shadow atlas draws the same choice: the middle LOD as a caster in exactly those 107 frames, the far
LOD otherwise (also for sharks out of view): the LOD is chosen by the camera's distance in every pass, as OU's
`render::lodShown` does for the colour, sun-shadow and PSSM passes.

### 13.6 Answers to §11

| # | Answer from the capture |
|---|---|
| 1 | No consumer in these frames: the 4-tap blur passes replace the copy's alpha with their vertex alpha, the heat-haze reader uses the copy's rgb only, and no draw reads the destination alpha. The pass draws the heat-haze cards' luminance into alpha; DOF (off in the capture prefix) remains the candidate reader [U] |
| 2 | Partly: ripple textures exist (G16R16, ≤ 384², three per volume); binding and sampling not seen |
| 3 | **Yes**: the refraction view has its own user clip plane and half-size colour + INTZ depth, both read by the sea's PS |
| 4 | The ray composite is a translucent-list draw (z off, ONE, last by its key) before the filters, so it is filtered |
| 6 | Clear mode 3 (target, depth, stencil); colour per unit, alpha 0 (13.3 d) |
| 9 | The ray targets are a sub-scene drawn inside the main depth pass; their depth surface is the reflection view's 640x360 D24S8, refilled from the main depth by a quad writing `oDepth` |
| 5, 7, 8, 10, 12 | Not decided by these frames: DOF was off, no EndFrame image queue and no feedback effect ran |
| 11 | tru.exe flips the cull in the mirror view (reflection pre-pass CCW, two-sided pairs CW + CCW); OU's side is unchecked |
