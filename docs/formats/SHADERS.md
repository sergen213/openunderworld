# TRU shaders: ShaderLib sections (type 9), D3D9 SM3 bytecode, translation

Code: `src/formats/Shader.{hpp,cpp}` (container + bytecode parser/disassembler, our own implementation of the public
D3D9 token format), `src/render/ShaderTranslate.*` (SM3 → GLSL 4.50, libshaderc → SPIR-V), `src/render/OriginalShading.*`
(engine register files shared by both backends). Tools: `ou-asset shaders <gameDir> all|<drm>` (survey),
`ou-asset shader-dis <gameDir> <drm> <libId> [slot]`. Tests: `tests/test_shaders.cpp`.

Labels: **[O]** observed (data, tru.exe decompile/disassembly, our renders), **[I]** inferred, **[U]** unknown. VAs: GOG tru.exe 1.1.0.0.
Engine RE notes behind the tables below were collected in the private work dir (decomp_all.c + objdump).

**Endianness:** little-endian: ShaderLib headers and every D3D9 token are LE u32 DWORDs [O].

## ShaderLib section [O]

| off | type | meaning |
|---|---|---|
| +0x00 | u32 | kind: 0 vertex (`PCVertexShaderTable` 0x5263A0), 1 pixel (`PCPixelShaderTable` 0x526440); PCShaderLib fill 0x515530 cdc::PCShaderLib::Fill |
| +0x04 | u32 | table header bytes; slot count = value / 4 |
| +0x08 | u32 | [U] |
| +0x0C | u32[slots] | entry offset relative to +0x04, `~0` = empty slot |

Entry: `{u32 libHash, u16 size (including this 16-byte header), u16 flags (0 or 2, [U]), u64 shaderHash, bytecode}`.
Identical programs are shared across libs and DRMs by `shaderHash` (0 hash collisions with different bytecode in the install).
The pixel table XORs bit 0 of each entry's first dword with the slot parity at load (0x526440 PCPixelShaderTable::PCPixelShaderTable) — that touches `libHash`, not the bytecode.

Material blob (MATERIALS.md) → libs: +0x28 shaderLibs depth-pass PS (4 slots), +0x2C shadowCasterPS shadow-caster PS (2), **+0x30 compositePS composite PS (8)**,
**+0x34 vertexShaders VS (256)**. Composite pass 0x506980: PS slot = (opacity < 1 && blend < 4 && flags & 1 ? 1 : 0) | device+0x11484
(bits 1–2: PSSM variants [I]); VS slot = geometry flags | 0x20 | (0x80 when the decl's normal is FLOAT3 [I]).
VS slot bits [O by comparing variants]: 0–1 skinning (0 none, 1 weighted `SkinMatrices`, 2 rigid index), 3 depth output,
5 composite (fog, `WorldToPSSM0`, world position), 6 material colour inputs, 7 no `NormalScaleOffset`.
We use VS slot 0x20 (unskinned: CPU skinning feeds bind-pose-free vertices) else 0xA0, and PS slot 0 (no PSSM receive).
Where the weighted-skin slot (0x21 / 0xA1) writes COLOR0 from the palette's 4th rows (`c[a0 + 88]`: per-bone wetness and
dirt, GAMEPLAY.md "Wetness") the unskinned slot writes 0; such materials (`Material::skinParams`) are translated with
COLOR0 = the vertex's color0, which ou-game's CPU skinning fills with the same weighted sum.

## Survey of the install (`ou-asset shaders <gameDir> all`, 2026-10-18) [O]

| | count |
|---|---|
| DRMs (every bigfile/patch record probed for CDRM/DRM v19) | 1060 |
| ShaderLib sections / entries | 16 882 / 327 336 |
| distinct programs | **5 594** = 1 064 `vs_3_0` + 4 530 `ps_3_0` (no SM1/SM2) |
| VS instructions min / avg / max | 4 / 39.6 / 183; ≤ 8 temps |
| PS instructions min / avg / max | 1 / 270.0 / 462; ≤ 17 temps |
| relative addressing | 698 VS (`c[a0.x + 85]` = `SkinMatrices` only), 0 PS |
| flow control | 21 VS (`ifc`), 3 674 PS (`if b#` light toggles); no predication, no loops/calls |
| opcodes outside the translator | none |

Common inputs: VS position/normal/texcoord0 (all), color0 647, texcoord1 330, tangent + binormal 174, blend weights/indices 698.
PS samplers: 49 933 2D + 1 205 cube declarations. Full opcode / declaration / CTAB tables: run the tool.

## Translation (`render/ShaderTranslate`) [O]

- Every D3D register is a `vec4` local, every instruction one masked assignment (`r0.xy = (expr).xy`); source swizzles,
  negate/abs/bias/bx2/comp/x2 modifiers and `_sat` map 1:1. Scalar ops use the replicate component. Semantics:
  `rsq`/`log` take `abs`, `nrm` of a zero vector = 0, `cmp` = `mix(c, b, a >= 0)`, `lrp` = `mix(s2, s1, s0)`,
  `texkill` tests the dst mask components, `mova` rounds, `texldp/b/l/d` = `textureProj/bias/Lod/Grad`, `def`
  constants shadow the uploaded registers (D3D9 rule).
- Interface: VS inputs by usage at fixed locations (position 0, normal 1, texcoord0 2, color0 4, texcoord1 5, tangent 6,
  binormal 7; others read (0,0,0,1)); varyings texcoord n → location n, color n → 8 + n; `vPos` from `gl_FragCoord`
  (−0.5, y flipped in GL), `vFace` = ±1 from `gl_FrontFacing`, `dsy` sign-corrected per API.
- Clip space: shaders get D3D-convention matrices (z ∈ [0, w], `perspectiveRH_ZO`); GL remaps z, Vulkan keeps it and
  flips y with the existing negative-height viewport. Fixed-function alpha test (`ALPHAREF`, GREATEREQUAL) is appended.
- Register files (std140): **frame** (`vs[256]`, `ps[224]`, int/bool registers, screen, `lights[64 × 5]` = the scene's
  point/spot light registers), **material** (VS c25–c64, PS c100–c139, `fixed` = c2 `AlphaThreshold`, c98
  `MaterialOpacity`, alpha ref, flags), **object** (VS c0–c7 = `WorldViewProject`, `World`, `uvec4 lightSet` = one
  light-table index per PS light slot 0–5, 0xFF empty; GL UBO, Vulkan push constants). PS c178–c207 (5 registers per
  slot) read `frame.lights[lightSet slot]` and b0–b5 test the slot, so each object gets its own light set as tru.exe
  binds one per drawable (0x5042B0 PCRender_AssignLightSlots). VS c22 is read only for fogged materials (flags 0x04, 0x5068E6), PS c0
  `FogColor` is 0 for blend modes 5/6 (0x5066A0 PCDrawable_DrawTranslucent).
- Gated test `Sm3Real.EveryInstallShaderTranslates`: all 5 594 programs parse, translate and compile to SPIR-V for both
  Vulkan 1.3 and OpenGL 4.5 (libshaderc), 0 failures [O].

## Engine inputs (`render/OriginalShading`)

| register | value we feed | evidence |
|---|---|---|
| VS c0 / c4 / c12 | WVP, World, ViewProject (matrix columns) | VS code `x*c0 + y*c1 + z*c2 + c3` [O] |
| VS c21 `NormalScaleOffset` | (1, 0): our normals/tangents are decoded to [−1, 1] (engine: (2, −1) for D3DCOLOR, (1, 0) for FLOAT3, 0x529020 PCStreamDecl_CreateFromVertexDecl) | [O] |
| VS c254 `TexcoordScales` | (1, 1): the loader applies 1/2048 to SHORT texcoords (engine: per decl, 0x52924B) | [O] |
| VS c23 / PS c53 `TimeVector` | (seconds mod 1000, 1/30) (engine 0x509630 cdc::PCRenderDevice::EndFrame: (ms % 10⁶ · 0.001, dt)) | [O] |
| VS c22 `fogScaleAndOffset` | (−n/(f−n), 1/(f−n), 0, f) of the frame's fog (`render::Fog`: the filters' +0x2FA4 fog blocks, the unit's own filter included, topped up by the unit's fog set; RENDERING.md "After geometry") | 0x514680 PCScene_UploadFogConstants, 0x514D90 ViewFog_FillRemainingWeight [O] |
| PS c0 `FogColor`, c15 `g_Ambient` | the frame's fog colour (as c22); unit render settings ambient rgb +0x1E4 ambientColor × +0x1E8 ambientScale / 255 (the unit fog set: rgb +0x18, near +0x40, far +0x3C/+0x38), both blended with the loaded neighbours' by portal distance (`FrameOptions::unitLook`; RENDERING.md "Neighbour units") | 0x5C7CA0 Unit_BlendNeighbourLooks, 0x5CAFF0 Render_SetupViewFogAmbient [O] |
| PS c54 `HeightFogParams` | (0, 0, (96 + 0.5)/128, 0): no fog volumes | 0x514680 PCScene_UploadFogConstants [O] |
| s15 `AttenuationSampler` | 256×128, rebuilt per scene: rows 0–95 = the distinct light falloff curves (light DTP +0x1C, texel k = curve[k]·255 in R, texel 255 = 0; LEVELS.md "Lights"), row 96 = the frame's fog curve in R (the filters' fog-block curves + the identity for the weight left, 0x514ED0 Fog_WriteAttenuationFogRow; junglehub 0..99/255), identity height-fog ramp in G | 0x504A60 PCLightManager_BuildAttenuationAtlas, 0x50AFB0 cdc::PCLightResource::Init, 0x512CF0 Fog_AddLinearRamp [O] |
| PS c148/c149 `GlobalParams` light-map scales | (1, 1, 1, 1) (engine default; scripts fade them) | 0x7731B0 ColourRamp_ResetToWhite [O] |
| PS c140–c146 player/bone positions | far away (no foliage interaction) | 0x773A70 Render_SetPlayerBoneShaderConsts [O] / ours [I] |
| PS c208–c212 `SunLight`, b6 | the unit's type-2 light record (unit data +0x04 lights list, record row 2 = direction, DTP +0x08 intensity, +0x18 colour); 23 units have one, e.g. l4_ballcourt dir (−0.544, −0.351, −0.762), colour (0.82, 0.96, 1.20) | 0x5C6530 Light_ApplyRecordOverrides, 0x50B910 PCRenderLight_BuildRegisters [O] |
| PS c176/c177 `WorldToModulationMapSun`, s11 | sun cookie (DTP +0x828 texture, 11 units): uv = (record row 0 / row 1 · (p − Level+0x80)) · 0.5 / (scale · 1000) + 0.5 + scroll·t, axes rotated by rotation·t deg; white without a cookie | 0x50B910 PCRenderLight_BuildRegisters type 2 [O]; Wine l5_startsnow (2026-11-06): c176 / c177 w = 0.5 + scroll × TimeVector c53 in tru.exe's frame (no record-position term; scroll 0.0002 / 0.009 per s as read), so ours projects from Level+0x80 [O]; rotation sign [I] |
| PS c178–c207 `ShadowLights` / `NonShadowLights`, b0–b5 | per light (0x50B910 PCRenderLight_BuildRegisters → 0x50A5F0 PCRenderLight_UploadSlot `c178 + 5·slot`): R0 position (spots: moved back to the cone apex by width / tan(outer/2)), R1 direction, R2 (1/radius, 0, −apex/radius, (falloff row + 0.5)/128), R3 (cone scale, cone bias, apex plane, 0) — points (0, 1, −radius − 1), R4 colour × intensity × flicker (w = 0.3r + 0.6g + 0.1b). PS: attenuation = LUT((d − apex)/radius) · sat(cos·scale + bias), zero behind the apex plane | [O] register fill and PS math; spot cone scale/bias from 0x50A280 cdc::PCRenderLight::SetSpotAngles with [I] half angles |
| light set per object (slots 0–5) | tru.exe [O]: per drawn entity 0x55FB60 RenderEntity_SetupLights passes the lights touching it (entity +0x10C touchingLights, then +0x12C touchingLights2 filtered by light +0x17C isSun != sun and receiver mask entity +0xE4 lightReceiverMask & light +0x2CC receiverMask_2CC) to SetLights (device vfunc 0x70 = 0x5076A0 → 0x505530 PCRenderDevice_SetLightSet); 0x504CC0 PCRenderLight_BuildSpecialLightSet keeps, in list order, ≤ 3 special lights (cookie spots ≤ 2, shadow casters DTP +0x144C) and ≤ 3 plain ones (overflow into free special places); 0x5042B0 PCRender_AssignLightSlots: cookie spots slots 0, 1, other special next, plain 3–5. Terrain (0x5128B0 cdc::PCRenderTerrain::DrawNodes → 0x511810 PCRenderTerrain_DrawColourPass) instead takes two 64-bit light masks per node-tree leaf over its cell instance's light table (0x56ABF0 Terrain_BuildLeafLightMasks → 0x55DC20 TerrainTree_MarkLeafLightMask: bit k = cell light k whose volume reaches the leaf's box, precomputed per light by 0x562420 → 0x55D830 Terrain_MarkLightInNodeMasks when it joins the cell; a cell lists the lights whose volume reaches its bounds, SceneLight +0x178 1 = several cells, 2 = its home cell +0x1F0 only), then 0x504CC0 per leaf. Ours: objects — lights whose sphere reaches the object's bounding sphere; terrain — lights whose sphere reaches one of the leaf boxes of the draw's light group (`MeshData::lightBoxes`, MESHES.md "Render terrain"); both in env.lights order, grouped as above. Wine (l3_main_bedroom start, 2026-11-06, openunderworld-work/tlp/bedroom_dump3.txt): Lara = torch spot slot 0 + two corridor points 3/4, as ours (`OriginalShading.BedroomLightSetMatchesOriginal`); per-leaf terrain sets as ours (`OriginalShading.TerrainLeafLightsMatchOriginal`; the cell-1 torch spot 7 no longer reaches the corridor). [I] not done: receiver masks (lights 0x8300000F, cell terrain data +0x08 = 1 there), spot cones (spheres), the per-frame light visibility (SceneLight +0x2CA: lights whose volume is not seen through the portals are dropped, which only frees slots) | 0x55FB60, 0x504CC0, 0x5042B0, 0x511810 [O] |
| PS c70–c76 `IrradianceState` (dynamic objects) | Per drawn entity: tru.exe 0x55FB60 RenderEntity_SetupLights samples the unit's light probes (LEVELS.md "Irradiance volume") at the entity's bounding centre (0x55F530 SceneEntity_SampleIrradiance → 0x55D360 SceneCellGroup_SampleIrradiance → 0x52A450 IrradianceVolume_SampleProbes, cached per entity at +0x13C irradianceCache), tints them (0x52ABF0 Irradiance_ApplyRegionTintScaleOffset: SH × region colour × scale, L00 + offset), sets them on the device (vtable 26 = 0x508570 cdc::PCRenderDevice::SetIrradianceState → device +0xFC88) and every model drawable whose material has flag bit 0 takes that pointer (0x50E690 PCModelDrawable::PCModelDrawable) and uploads it (0x5043D0 PCRenderDevice_SetIrradianceState). 0x508570: Red0/Green0/Blue0 = xy, xz, yz, zz; Red1.. = x, y, z, x²−y²; Base = 0.886·L00 − 0.248·L20. Ours: `formats::sampleIrradiance` per mesh at its bounding centre, `original::IrradianceSlots` → `FrameBlock::irradiance[128 × 7]`, slot in `ObjectBlock::irradiance`; slot 0 = the ambient-only default (Base = g_Ambient, 0x507D60 cdc::PCRenderDevice::BuildIrradianceSH). Matches tru.exe's caches for head 751 / plate 752 to 2e-5 (test KrakenHeadIrradianceMatchesOriginal) | 0x55F530, 0x52A450, 0x529D40 Irradiance_BlendProbeNeighbours, 0x52ABF0, 0x508570 [O] |
| PS c170–c175 `WorldToModulationMapSpot`, s12/s13 | spot cookies (DTP +0x824/+0x828, scale +0x82C, rotation +0x830, scroll +0x834/+0x838) of slots 0/1 (0x50A5F0 PCRenderLight_UploadSlot): light table rows 5–7 per light, 0x50B910 PCRenderLight_BuildRegisters spot branch: light space about the apex (record rows X, Y, direction), x = s·qx + (su + 0.5)/r·qz, y alike, w = qz/r, s = 0.5 / (tan(outer/2)·(r + apex)·scale); all cookies of the scene in one 16-layer 256² RGBA array bound to s12/s13 (translated as sampler2DArray, layer = light table row 8) | [O] decomp; rotation sign / scroll time base [I]; no bedroom light has a cookie, not yet compared in game |
| instance textures (classes 1–4) | terrain group +0x10..+0x1C / model primgroup +0x2C..+0x38 indices into the resource texture list; IMF +0x4C..+0x58 overrides. Class 1 = light map (sampled at texcoord1), class 3 = "Setup" blend masks | 0x510780 cdc::PCRenderTerrain::Construct, 0x50EB30 PCRenderModel_Finalize, 0x5B5160 IMFObjectDrawable_ctor [O] |
| cube samplers | cube maps decoded (TEXTURES.md); missing ones read black | [O] |

Light maps without coordinates (deviation, `formats::loadLevelScene` / `loadDrmScene` → `meanLightMaps`, test
`RealData.LightMapsWithoutCoordinatesReadTheMean`): some IMF meshes' vertex declarations have no TEXCOORD1 although
their material reads a class-1 light map there (l1_seafloor palm kelp / fan coral, l2_flushtunnel sea fans and
seaweed, jungle grass; all of l2_cliffclimb's reused l1 kelp placements carry no IMF light map, so the primgroup's l1
atlas is read). tru.exe then reads an undeclared vertex input (undefined in D3D9, zero under DXVK [I]): uv (0, 0), the
blend of the map's four corner texels for the whole mesh. On palm kelp's atlas 1340 that is the black padding, so the
plant drew black (`ouUwFog` keeps TRU's colour as the albedo × light estimate and could not lift it). Where a corner
texel is pure black and the map has lit texels, the submesh reads a 1×1 map of the mean of the lit texels instead (id
= source | 0x40000000); maps with lit corners (flushtunnel / grass gradients, fan coral) keep the corner read.

Not fed yet [U/I]: light shadow maps in play (slots 0–2; cutscenes: CINEMATICS.md "Cutscene lighting"), receiver masks, directional
SH terms of IrradianceState, lights of object intros and cinematic light rigs, PSSM shadows, per-instance params (zero)
except the planar reflection (global class 5 + PS InstanceParams 0–2, RENDERING.md "Planar reflection") and the sea
waves (VS InstanceParams 3–6). Opacity fades: MaterialOpacity c98 stays 1;
the instance opacity multiplies the output alpha instead (RENDERING.md "Instance opacity") [I: the composite slot-1
opacity variant is not used].

Screen targets (`original::screenSamplers`, 2026-10-29): global class 9 `BackBufferTexture` / class 10
`DepthBufferTexture` [O: CTAB names], and for water shaders reading `DepthToW` the instance classes 2 / 3 (l1_seatop
sea 5990) get single-sample copies of the scene drawn so far. In tru.exe those classes are the colour / depth of the
refraction view (water component flag 8: a half-resolution render of only the part of the scene below / above the
water plane, docs/re/RENDER_PIPELINE.md §7.3, medium confidence), so ours shows above-water objects and a sharper image in
the refraction where tru.exe clipped them [I]. Those submeshes draw after the opaque and
blended scene (GL: after the main loop; Vulkan: in the second pass after `recordWaterCopies`). Frame registers: c51
`ScreenExtents` (0.5/w, 0.5/h, 1/w, 1/h; GL flips v) [I], c3 `DepthFactors` (0, 1, 0, 0), c77 `DepthToW`
(−(f−n)/(fn), 1/n), c97 `CameraDirection`. Viewed: the sea at l1_seatop / l2_cliffclimb (was white) shows refraction,
reflections and depth fade in GL and Vulkan.

## Fidelity (2026-10-18, viewed screenshots) [O]

- Static, light-mapped level geometry (terrain, IMFs, foliage) renders with the original multi-layer blend shaders, light
  maps, unit ambient and fog: noticeably darker and moodier than the generic lambert, with the original's layer blending
  (ballcourt path sand/rock/moss), water swirl shading in l4_pool and wind on foliage. The ballcourt court is lit by the
  unit sun (bluish).
- Point/spot lights (2026-10-18, viewed l3_main_bedroom): the torch lights reach the walls around their holders as an
  orange, flickering falloff; dynamic objects (Lara, enemies, cutscene actors) now use their own translated programs
  (IrradianceState ambient + their light set + sun) with CPU-skinned normals/tangents.
- PSSM (Wine, l2_junglehub start 2026-11-06, openunderworld-work/tlp/hook4.py; tru.exe 0x50CCB0 PCRenderLight_RenderPssmShadows) [O]: sun SceneLight
  +0xF4 splitCount = 4 splits; one 4096×3072 atlas, 1024² tiles at (2048,1024) split 0 (farthest), (2048,0), (1024,1024),
  (1024,0) split 3 (nearest); split far distances (camera ctx +0x444 pssmSplitFar) c96 = (105585, 17098, 7684, 2986) — the PS picks
  split 0 (VS `WorldToPSSM0` c81–c84, stored as matrix columns with the 4th column replaced by the camera-forward depth
  plane) and maps to splits 1–3 by `PSSMToMap{n}Lin/Const` (c80/c81 … c84/c85: per-split xyz scale and offset of
  split 0's coordinates, there (6.18, 2.00), (13.7, 3.15), (34.9, 3.34)); no shadow beyond c96.x. Per split: frustum
  slice bounding sphere (0x50AC40 Pssm_ComputeFrustumSliceCorners/0x50CB40 Pssm_FrustumSliceBoundingSphere), ortho ±512 × 512/radius, light-space xy snapped with floor (0x815520 ceil),
  depth range from 0x849684 kPssmDepthNear (−120000, −90000, −60000, −60000), depth bias / slope bias from the sun record +0x60 depthBias / +0x64
  (1.53e-5 / 2.2, D3DRS 0xC3 / 0xAF). PS variants: slot | 2 = Fetch4 gathers (ATI), | 4 = 4 point taps with manual
  bilinear compare (plain float depth), | 6 = hardware PCF (`texldl` 4 taps averaged); selected by device +0x11484
  when shadows are enabled (devmgr +0x184; Wine/DXVK: +0x11484 = 6, +0x184 = 1). Light-space xy translation is rounded
  up (0x815520 = ceil), ortho z from 0x849684[k] to the slice radius, split far depths = min(far plane, fog far) x the
  render settings +0x28..+0x34 fractions (device vfunc 0x80 = 0x508350 cdc::PCRenderDevice::SetPssmSplits; far plane, fog far and fractions blended over the
  loaded units by 0x5C7CA0 Unit_BlendNeighbourLooks, RENDERING.md "Neighbour units"); PSSMToMap = per-axis ratio of split n's and split 0's coefficient sums. Implemented
  (`original::pssm` / `fillPssm`, GL + Vulkan, FrameOptions::pssm = the Original preset's shadows): PS slot 6 with s14 as
  sampler2DShadow (LESS_OR_EQUAL, bilinear), the atlas rendered with the shadow-map casters, depth bias in the split
  matrix, slope bias as polygon offset. The ShadowLights' WorldToShadowMap c158–c169 come from the light table (rows 9–12):
  in cutscenes (`FrameOptions::lightShadowMaps`) the shadow spots' maps (`original::LightMap`, 0x50C420, linear depth), else a lit texel. `OriginalShading.PssmSplitsMatchOriginal` matches the Wine-read registers.
- Missing vs the original: light shadow maps in play (PS slots 0–2 sample `WorldToShadowMap` c158–c169 in the shared atlas s14; play points them at a lit texel and uses our shadow map / rays as `ouLightVis` outside the Original preset; cutscenes draw them), directional SH terms on characters.
- PSSM on the l2_cliffclimb yacht deck (2026-11-18) [O]: the deck receives. In the atlas dump, split 3's tile holds
  the yacht. Most of `co_yacht`'s 40 materials lack `+0x44` flags_44 0x40000000 and do not cast, but the hull, cabin and
  arch materials that do cast are enough. tru.exe's collector 0x50F7C0 cdc::PCRenderModelInstance::BuildDrawLists uses the same per-primgroup rule (primgroup
  `+0x1C` flags bit 2 clear, material 0x40000000, blend < 4, then 0x504EE0 PCRenderDevice_AddShadowCaster into every shadow-casting light, the sun
  included), so the caster set matches. Receivers on the deck read split 3, and their compare depth matches
  `Pssm::map[3]`. The cabin and Lara cast onto the deck in GL and Vulkan alike. In full shadow the deck equals a render
  with the atlas cleared to 0, so the sun term (c212 × s11 cookie × PCF) is removed completely.
  Inputs at the deck draw (material 6179, teak 1601; Wine 2026-11-18, `tools/wine-ref/py/regcap.py`, Lara at ours
  (−34816.2, −14651.9, 211.4)) [O]: c15 (0.148, 0.15, 0.125), c76 (0.22, 0.34, 0.37) and the other SH rows within 0.01
  of ours, c96 and c100–c104 equal (c104.x = 1 picks c149), c148 = c149 = (1, 1, 1, 1), c176/c177 = 0, c209/c212 equal.
  Bools 0x48 (b3 + b6): one non-shadow light, c193–c197 = unit light 9 (white, radius 8000, AttenuationSampler row 2),
  register for register as ours. Bound textures: s1 = instance light map 1586, s2 = 1587, s0 / s4 / s5 = the
  material's maps (texture objects matched by DRM order and size). Ours binds the same.
  Contrast (red channel, camera matched to `openunderworld-work/w2/WineMeasure/s1/deck-idle.png`: eye
  (−34097.7, −14044.1, 470.4), target (−34821.3, −14651.1, 420), FOV 45): lit planks 190–215 for us and 194–215 for
  tru.exe. Shadowed / lit is 0.60–0.62 for us (the same pixel with the atlas cleared to 1 and to 0) and ~0.56–0.61 for
  tru.exe (neighbouring planks across its cabin-shadow edge). An earlier 0.43–0.47 compared unmatched planks, some also
  in the bench's shade. So the deck shadow is as strong as tru.exe's, and no register or light-set change is called
  for. Still different: tru.exe draws thin sun stripes on the port aft deck (a thin caster, probably the ladder) that
  ours lacks, and its sky is lit [U: caster not identified].
- Original-game screenshots exist for l2_cliffclimb's yacht deck only (above). Other views have no tru.exe capture:
  PCGamingWiki's TRU page only has settings-menu images, so those comparisons are against our previous renders.

## Validation

| Data | Loader rejects (`cdc::FormatError`) | Enforced by |
|---|---|---|
| ShaderLib (`parseShaderLib`) | header past the section; kind > 1; an entry < 16 bytes or past the section | `Sm3Parser.ShaderLibContainer` (truncated last entry) |
| D3D9 bytecode (`parse`) | size not a multiple of 4; empty; version token not 0xFFFE/0xFFFF (vs/ps); shader model < 2; a comment, CTAB or instruction past the end; a missing end token; operand count mismatching the opcode | `Sm3Parser.RejectsMalformed` (no end token, overlong instruction, SM1, odd size), `Sm3Parser.SyntheticVertexShader` |
| whole install | — | `Sm3Real.EveryInstallShaderTranslates` (all 5 594 programs parse, translate, compile for Vulkan and OpenGL) |
| engine inputs | — | `OriginalShading.*` (light table / sets, cookies, irradiance, PSSM; [LIGHTING.md](LIGHTING.md)) |

Unreadable shader libs inside a DRM are caught per library (`Shader.cpp` scan) and reported, not fatal.
