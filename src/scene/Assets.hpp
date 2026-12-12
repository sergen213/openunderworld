// Renderer-neutral CPU asset data. Format parsers (src/formats) produce these;
// renderers (src/render/*) upload them. No GPU or file-format types here.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace ou::scene {

enum class PixelFormat : uint8_t { RGBA8, BGRA8, BC1, BC2, BC3 };

struct TextureMip {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> data; // tightly packed (BCn: 4x4 blocks)
};

struct TextureData {
    uint32_t id = 0;           // cdc texture section id
    PixelFormat format = PixelFormat::RGBA8;
    std::vector<TextureMip> mips; // mip 0 first
    std::string origin;        // e.g. "pc-w\\lara.drm#section 10", or "placeholder:checker"
    // Cube map: each mip's data holds the 6 faces back to back in D3D order +X -X +Y -Y +Z -Z (TEXTURES.md).
    bool cube = false;
    uint64_t key = 0; // content identity across uploads (assignKeys; Renderer::upload), 0 = none
};

struct Vertex {
    float position[3];
    float normal[3];
    float uv[2];
    uint32_t color = 0xFFFFFFFF; // RGBA8, little-endian
    // Inputs of the original shaders (Original Fidelity path, docs/formats/SHADERS.md); zero when absent.
    float uv1[2] = {};           // second texcoord (cdc 0x8E54B6F3: light-map UV), scaled like uv
    uint32_t color0 = 0;         // cdc COLOR0 (0x7E7DD623) as D3D feeds it: RGBA8 bytes R,G,B,A
    float tangent[3] = {};       // cdc 0xF1ED11C3, [-1, 1]
    float binormal[3] = {};      // cdc 0x64A86F01, [-1, 1]
};

// Pass/blend state of a cdc material (blob +0x38, see docs/formats/MATERIALS.md). Alpha covers cdc
// modes 2-4 (SRCALPHA/INVSRCALPHA), Additive mode 5 (SRCALPHA/ONE), Average mode 8 (0.5/0.5 blend
// factor). Blended submeshes are drawn after opaque ones without depth writes.
enum class Blend : uint8_t { Opaque, Alpha, Additive, Average };

struct SubMesh {
    uint32_t firstIndex = 0, indexCount = 0;
    uint32_t textureId = 0;    // TextureData::id; 0 = untextured
    Blend blend = Blend::Opaque;
    uint8_t alphaRef = 0;      // alpha test: keep texels with alpha >= alphaRef / 255; 0 = off
    // Blend modes 2-3 (alpha-blended, alpha test ref 1): tru.exe sorts them into its opaque pass, not the translucent one
    // (models 0x50F7C0 cdc::PCRenderModelInstance::BuildDrawLists: modes <= 3 at full opacity; terrain 0x511810 PCRenderTerrain_DrawColourPass: modes < 4), so they write depth: seaweed, coral,
    // foliage occlude later draws and the post passes reading the depth see them. Still alpha-blended.
    bool depthWrite = false;
    bool doubleSided = false;  // draw back faces too
    uint32_t materialId = 0;   // cdc material section id (SceneData::materials[].id); 0 = none
    // Per-instance textures of material classes 1-4 (light map, "Setup" blend masks; SHADERS.md): terrain group
    // +0x10 instanceTextures, model primgroup +0x2C instanceTextures, overridden by IMF placements (+0x4C). 0 = the material's own texture.
    uint32_t instanceTextures[4] = {};
    // Model primgroup +0x20 drawGroup draw group: 0 = always drawn, n = hidden while bit n-1 of the instance's hidden-group
    // mask is set (tru.exe 0x4F50F0 cdc::CommonRenderModelInstance::SetDrawGroupHidden / 0x5B4150 RenderModel_HideDrawGroupsByMask; Lara's Thor gear: 10, 11 gauntlets, 12 belt).
    uint8_t drawGroup = 0;
    // Sun-shadow caster (shadow map + RT shadow rays): tru.exe queues a drawable for its shadow pass only when the
    // material blob +0x44 flags_44 has 0x40000000 and blend mode +0x38 < 4, terrain groups also need +0x0C flags bit 2 clear
    // (models 0x50F7C0 cdc::PCRenderModelInstance::BuildDrawLists / terrain 0x511E20 PCRenderTerrain_DrawShadowPass; docs/formats/MATERIALS.md). True for non-cdc meshes.
    bool castsShadow = true;
    // Left out of tru.exe's shadow-light caster lists although castsShadow (0x50F7C0 cdc::PCRenderModelInstance::BuildDrawLists: Mesh
    // +0x04 flags 0x80 / 0x02, primgroup +0x1C bit 1): the baked IMF trees, whose shadows are in the light maps. Only the Original
    // preset's tru.exe shadow atlas (original::Pssm) honours it; Enhanced sun shadows and RT keep them as casters.
    bool bakedNoCast = false;
    // Shadow-only terrain group (+0x0C bit 1): tru.exe's colour pass 0x511810 PCRenderTerrain_DrawColourPass skips it, the shadow pass 0x511E20 PCRenderTerrain_DrawShadowPass keeps
    // it (caster rule above). Not in drawOrder; RT colour rays pass through it, shadow rays hit it.
    bool shadowOnly = false;
    // Exterior terrain (Unit::exteriorTerrains: panorama cylinders, sky domes): tru.exe draws it in the far 2 % of the
    // depth range ([0.98, 1], the rest in [0, 0.98]; PCRenderTerrain +0xC8 exteriorDraw -> 0x51D0A0 PCRenderTerrain_SetExteriorViewport), so it lies behind all other
    // geometry wherever it is placed. Renderers draw exterior submeshes first and then clear the depth. It follows the
    // camera (FrameOptions::exteriorOrigin, render::followExterior) and casts no shadows (0x511E20 PCRenderTerrain_DrawShadowPass skips +0xC8 terrain).
    bool exterior = false;
    // Exterior that follows the eye itself rather than eye - exteriorOrigin: the unit's sky dome object (Unit::skyObject),
    // which tru.exe moves to the camera + (0, 0, offset) every frame (0x6D4560 SkyDome_FollowCamera); its mesh is built at (0, 0, offset).
    bool followEye = false;
    // Terrain light group (MeshData::lightBoxes index; 0xFFFF = none, lights picked by the mesh's bounding sphere).
    uint16_t lightGroup = 0xFFFF;
};

// What Material::emissive depends on, found by setting each of the material's textures black in turn
// (formats::d3d9::materialEmissive; normal maps, cubes, light maps and screen samplers excluded).
enum class EmissiveSource : uint8_t {
    Constant, // no texture: `emissive` is the colour everywhere on the surface
    Albedo,   // category-1 textures only, as albedo x constant: `emissive` x the albedo texel at the hit
    AlbedoAlpha, // category-1 textures only, as albedo rgb x albedo alpha x constant: `emissive` x texel.rgb x texel.a
    Masked,   // another texture (glow mask, specular map, blend mask...) or albedo plus a constant: not reproducible
              // from `emissive` and the albedo texel alone (`emissive` is the value with every texture white)
};

// One D3D9 SM3 program of a TRU ShaderLib (formats/Shader.hpp parses it).
struct ShaderCode {
    uint64_t hash = 0;         // ShaderLib entry hash
    bool pixel = false;
    std::vector<uint8_t> bytecode;
};

// Material texture bound to sampler register `reg` (blob +0x54 textureEntries entries, PCMaterial 0x505A90 PCMaterial_SetTexturesAndPsConstants). `source` 1:
// engine-global table slot `cls` (9 back buffer, 10 depth buffer; textureId is the fallback); 2: per-instance
// texture SubMesh::instanceTextures[cls - 1] (light maps), textureId when the instance has none.
struct MaterialSampler {
    uint8_t reg = 0, source = 0, cls = 0;
    uint16_t filter = 0;  // cdc sampler/filter word (entry +0x0E) [U]
    uint32_t textureId = 0;
    uint32_t category = 0; // entry +0x08: 3 = normal map (distortion particles) [I], 0 / 1 colour
};

// Sampler bound to an engine render target (source 1: cls 9 back buffer, 10 depth buffer): the renderers bind the
// screen copy (render::original::screenSamplers), never textureId, so no texture section is needed for it.
constexpr bool readsRenderTarget(const MaterialSampler& s) { return s.source == 1 && (s.cls == 9 || s.cls == 10); }

// cdc material (section type 10) for the translated original shaders: composite-pass programs and
// the constants PCMaterial uploads (docs/formats/MATERIALS.md, SHADERS.md).
struct Material {
    uint32_t id = 0;
    uint64_t vertexShader = 0, pixelShader = 0; // ShaderCode::hash in SceneData::shaders; 0 = none (generic path)
    std::vector<float> vsParams;  // 4 floats per register from c25 (MaterialParams)
    std::vector<float> psParams;  // 4 floats per register from c100 (MaterialParams)
    std::vector<MaterialSampler> samplers;
    uint8_t blendMode = 0;        // cdc blend mode (blob +0x38)
    uint8_t alphaThreshold = 0;   // blob +0x4C
    uint32_t flags = 0;           // blob +0x40 flags_40 (0x04 = fogged: the VS gets fogScaleAndOffset)
    // The skinned VS variant (slot 0x21) outputs COLOR0 = the weighted 4th skin-palette rows (c88 + 4 bone: per-bone
    // wetness / dirt, tru.exe 0x5B60F0 ModelInstance_SetBoneParamRows); our unskinned slot writes 0 there. Set: the translated VS takes COLOR0 from
    // the vertex's color0 instead, which CPU skinning fills (docs/GAMEPLAY.md "Wetness").
    bool skinParams = false;
    // Light the surface emits by itself, linear rgb in raster-output units (1 = full white, before tone mapping): the
    // composite pixel program's output with every light, ambient, light-map and probe term at zero, COLOR0 = 0 and the
    // material's textures white (formats::d3d9::materialEmissive). 0 = not emissive, or the program was not evaluable.
    // emissiveSource: how a ray hit gets the emission from `emissive` (see EmissiveSource).
    float emissive[3] = {0, 0, 0};
    EmissiveSource emissiveSource = EmissiveSource::Constant;
};

// Point / spot light of a unit (0xE0-byte record + light DTP, tru.exe 0x5C6530 Light_ApplyRecordOverrides / PCRenderLight 0x50B910 PCRenderLight_BuildRegisters).
struct Light {
    uint8_t type = 0;            // 0 point, 1 spot
    bool shadow = false;         // DTP +0x144C: the engine binds it to a shadow-light slot (0-2)
    // DTP +0x1454: the shadow map's size in texels (tru.exe 0x50B5F0 PCRenderLight_ComputeShadowMapSize, <= 2048 in the atlas).
    uint32_t shadowMapSize = 0;
    float position[3] = {};      // record row 3
    float direction[3] = {};     // record row 2: the way a spot points
    float axes[2][3] = {};       // record rows 0 / 1 (light-space X, Y: spot cookie orientation); 0 = unknown
    float color[3] = {};         // colour x intensity (record overrides +0x51 / +0x4C, else DTP +0x18 / +0x08)
    float radius = 0;            // record +0x58 radius_58 when +0x5C radiusOverride, else DTP +0x04
    float coneInner = 0, coneOuter = 0; // spot: full cone angles, radians (DTP +0x0C spotInnerAngle / +0x10 spotOuterAngle)
    float nearWidth = 0;         // spot: DTP +0x14 spotWidth, cone radius at the light position (apex moved back)
    std::vector<uint8_t> falloff; // 256 AttenuationSampler texels (R) over d / radius: DTP +0x1C floats x 255, last 0
    float flickerRate = 0;     // DTP +0x420 cycles per second when DTP +0x41C flickerFlag is set, else 0 (steady)
    // Light mask (SceneLight +0x154): the light reaches receivers with (mask & MeshData::lightMask) != 0 (tru.exe
    // 0x55FB60 RenderEntity_SetupLights entities, 0x56ABF0 Terrain_BuildLeafLightMasks terrain). Unit lights: all in play (their recordMask is applied
    // to cutscene actors only, app/game/Cinematic.cpp: the level objects' own receiver masks are not decoded); cinematic rigs: ch6.
    uint32_t mask = ~0u;
    // Unit lights: the record's light mask (0x5C6530 Light_ApplyRecordOverrides from bytes +0x8C..+0xA3, 0x8300000F in most units); ~0 otherwise.
    uint32_t recordMask = ~0u;
    std::vector<float> flicker;  // DTP +0x424 flickerCurve: 256 intensity multipliers over one period
    // Spot cookie (DTP +0x824 cookieEnabled flag, +0x828 cookieTexture texture; LEVELS.md "Lights"): projected texture id (0 = none), scale
    // (+0x82C cookieScale), rotation deg/s (+0x830 cookieRotation), uv scroll per second (+0x834 cookieScrollU / +0x838 cookieScrollV).
    uint32_t cookie = 0;
    float cookieScale = 1, cookieRotation = 0, cookieScroll[2] = {};
    // Visibility (tru.exe 0x5CC190 SceneLight_UpdateDistanceSwitch, every frame per unit light; LEVELS.md "Lights"): record +0x8A alwaysOn clear = never lit;
    // record +0x80 distanceFade set = lit only while the camera is near: fadeDistance (+0x7C), fadeRange (+0x84), measured from
    // `fadeRadius` (DTP +0x04) for points (render::original::lightFade). fadeRange 0 = no fade.
    bool lit = true;
    bool litInCinematic = true; // record +0x8B: the switch 0x5CC190 reads while a cinematic plays (app/game/Cinematic.cpp)
    float fadeDistance = 0, fadeRange = 0, fadeRadius = 0;
};

// Light probes of a unit (docs/formats/LEVELS.md "Irradiance volume"): the DTP of cell group +0x1C. Dynamic objects
// sample them for their spherical-harmonic lighting (formats::sampleIrradiance), which the render device turns into the
// shaders' IrradianceState c70-c76 (render::original::irradianceState, tru.exe 0x508570 cdc::PCRenderDevice::SetIrradianceState).
struct IrradianceVolume {
    struct Probe {
        float pos[3] = {};                // unit frame (or the scene's world frame once merged)
        float sh[9][3] = {};              // L00, L1-1, L10, L11, L2-2, L2-1, L20, L21, L22 x rgb
        std::vector<uint32_t> neighbours; // probe indices
        uint32_t region = 0;
    };
    // Region settings (region +0x18 -> record): +0x4A..+0x4C tint bytes / 255, +0x50 shScale SH scale, +0x54 l00Add added to L00.
    struct Region {
        float color[3] = {1, 1, 1};
        float scale = 1, add = 0;
    };
    std::vector<Probe> probes;
    std::vector<Region> regions;
};

// Per-unit render settings (unit DTP at Level+0x70 renderSettings; SHADERS.md "Engine inputs"). valid = false: none loaded.
struct Environment {
    bool valid = false;
    float fogColor[3] = {};   // 0..1 (U+0x18 bytes)
    float fogNear = 0, fogFar = 0; // U+0x40, U+0x3C (0 -> U+0x38 farPlane)
    float ambient[3] = {};    // g_Ambient: U+0x1E4 ambientColor bytes x U+0x1E8 ambientScale / 255
    // Sun: the unit's directional (type 2) light record (unit data +0x04 list; SHADERS.md, LEVELS.md "Lights").
    bool sun = false;
    // The sun record's light mask (as Light::recordMask, 0x5C6530 Light_ApplyRecordOverrides) and the receivers it reaches (as Light::mask: an
    // object whose MeshData::lightMask misses it draws without the sun, b6 off; original::lightSet). Cutscenes test the actors' bits only.
    uint32_t sunRecordMask = ~0u, sunMask = ~0u;
    float sunDirection[3] = {}; // record matrix row 2: the direction light travels (PS SunLight c209)
    float sunColor[3] = {};     // intensity x colour (c212)
    // Sun cookie ("modulation map", s11 via WorldToModulationMapSun c176/c177): texture id (0 = none), projected
    // along the sun's record rows 0/1 (sunAxes) from sunOrigin = Level+0x80, the origin of tru.exe's frame (Wine,
    // l5_startsnow: c176 / c177 w = 0.5 + scroll x TimeVector there, no record-position term); DTP +0x82C scale,
    // +0x830 rotation (deg/s), +0x834/+0x838 scroll (1/s).
    uint32_t sunCookie = 0;
    float sunAxes[2][3] = {}, sunOrigin[3] = {};
    float cookieScale = 1, cookieRotation = 0, cookieScroll[2] = {};
    // Sun shadows (tru.exe PSSM, render::original::pssm): split far distances as fractions of the far plane, nearest
    // first (render settings +0x28..+0x34 -> device vfunc 0x80 = 0x508350 cdc::PCRenderDevice::SetPssmSplits; engine default 1/64, 1/16, 1/4, 1), and the
    // sun record's depth bias / slope bias (+0x60 / +0x64 when +0x5D, else 2^-16 / 2.2: PCRenderLight +0x10C depthBias / +0x110 slopeBias).
    float pssmSplits[4] = {0.015625f, 0.0625f, 0.25f, 1.0f};
    float farPlane = 0; // render settings +0x38: the camera context's far plane (0x513BE0 cdc::PCScene::PCScene param_1[0xF]), 0 = unknown
    float shadowBias[2] = {1.52587891e-5f, 2.2f};
    // Under water (docs/RENDERING.md "Under water"). Render settings +0x1C waterFogColour fog colour u8[3], +0x4C waterFogNear near, +0x48 waterFogFar far
    // (0 -> +0x38): the fog while the camera is below Lara's water surface (tru.exe 0x5C1F50 Unit_GetFogSet).
    float waterFogColor[3] = {};
    float waterFogNear = 0, waterFogFar = 0;
    // +0x84 deepFilterDtp deep / +0x88 surfaceFilterDtp surface screen-filter DTPs, faded over +0x90 filterFadeBelow units below / +0x8C filterFadeAbove above the surface (0x5C78A0 Unit_ApplyOwnScreenFilter);
    // +0x68 enterWaterEvents / +0x6C leaveWaterEvents event lists run on Lara when the camera goes under / comes out (0x5C7CA0 Unit_BlendNeighbourLooks). 0 = none.
    uint32_t waterFilter[2] = {}, waterList[2] = {};
    // The unit's own screen filter (render settings +0x0C screenFilter -> {u32 DTP id, f32 [U], u8 enable}, used when +0x08 filterUsed != 0):
    // started forever at weight 1 when the unit loads (tru.exe 0x5D2310 STREAM_OnLevelUnitLoaded -> 0x5C2170 ScreenFilter_StartSlot slot list, summed by 0x5C78A0 Unit_ApplyOwnScreenFilter).
    // Every shipped unit has one: its fog block is the level's haze, its Finish block the bloom. 0 = none.
    uint32_t filter = 0;
    float waterFilterRange[2] = {}; // [0] below, [1] above
    // Full-screen water pass: the unit data +0x160 waterRecords / +0x164 underwaterRecords record with +0x84 bit 0, drawn by 0x6D8C20 Water_DrawUnderwaterPass with its
    // +0x74 material; that material's PS MaterialParams c100 = surface colour + alpha at the eye, c101 = deep colour +
    // full-fog distance. waterPass[1].w = 0: none.
    float waterPass[2][4] = {};
    // That record's far colour (PS InstanceParams c132 / c133, set by 0x6D8C20 Water_DrawUnderwaterPass): +0xE0 ARGB colour
    // (0x474BD0 Color_FromARGB32) rgb and +0xE4 range in w, used when the +0xDC byte is set. The pass leans its colour
    // toward this colour and adds to its alpha by viewZ / range (both saturated). w = 0: off.
    float waterPassFar[4] = {};
    // Under-water light rays of that record (0x6D8C20 Water_DrawUnderwaterPass -> 0x6D75C0 UnderwaterRays_SetShaderParams / VS lib 403; RENDERING.md "Under water"): a grid of
    // light columns hanging from the waved surface along the refracted sun. grid = 0: none.
    struct WaterRays {
        int grid = 0;              // +0xC8 gridDtp DTP +0x00: vertices per side
        std::vector<uint8_t> mask; // DTP +0x10 + 4 i, byte 2: column i drawn (index row-major as tru.exe reads it)
        float origin[3] = {};      // +0x40: grid centre xy, surface z
        bool follow = false;       // +0xF0: the grid centre xy follows Lara (0x6D8C20 Water_DrawUnderwaterPass; set in every shipped record)
        float halfSize = 0;        // +0x8C: grid half extent
        float length = 0;          // +0x50: column length along the refracted sun
        float sun[3] = {};         // marker +0x88 position: where the sun rays come from
        float depthZ[2] = {};      // markers +0xD0 fadeStartMarker / +0xD4 fadeEndMarker z: the rays fade in from the first to the second
        float life[2] = {};        // +0x90 lifeBase base, +0x94 lifeRandom random column life (s)
        float dark[2] = {};        // +0xA0 darkRandom random dark spell (s), +0xA4 darkMaxLit longest spell kept lit
        float extinction[2] = {};  // +0xA8 extinctionBottom bottom, +0xAC extinctionTop top vertices, x the material's VS c25.x
        float vsExtinction = 0;    // +0x68 vsConstCount material VS MaterialParams c25.x
    } waterRays;
    // Interior light shafts: the records with +0x84 bit 0 clear (window light through a roof or a canopy; RENDERING.md
    // "Interior light shafts"). 0x6D83C0 UnderwaterRays_BuildInteriorMesh builds a closed column per masked cell of the
    // +0xC8 DTP grid (x, y in [-1, 1], z 0 at the window, 1 at the far end); VS lib 624 slot 32 (params 0x6D75C0
    // UnderwaterRays_SetShaderParams) spreads it from the window rectangle at the origin along the shaft axis.
    struct InteriorRays {
        int32_t follow = 0;        // +0x00 (u16): the instance whose position the window takes when it exists (0x6D7510 UnderwaterRays_GetRecordPosition)
        bool ownUnitOnly = false;  // +0xB9: drawn only while the camera is in the record's own unit
        float origin[3] = {};      // +0x40: the window centre, unit frame
        float axes[3][3] = {};     // +0x10 / +0x20 / +0x30 rows: grid x, grid y, shaft direction (c57 / c58 / c59)
        float size[4] = {};        // +0x54 / +0x58 window width x / y, +0x5C / +0x60 far-end width x / y (c60)
        // Each column's own length: random r (0x597780, per cell at load) x +0x98 x 1000 + +0x50 (VS: z x c59.w + c63.z);
        // the longest bounds the shaft (0x6D7030 UnderwaterRays_ComputeLightBoxBounds)
        float length = 0, lengthBase = 0; // +0x98 x 1000 + +0x50, +0x50
        float alpha[2] = {};       // vertex alpha at the window (+0x50) and a column's far end (+0xB4 x -1000), both / (+0xB0 x 100000) (c63.z, c58.w, c57.w)
        float fade[2] = {};        // +0xBC / +0xC0: full brightness within, none beyond this distance from the shaft's centre
        float colour[3] = {};      // +0xC4 ARGB (0x474BD0 Color_FromARGB32) x the +0x6C material's c100.x: the composite's tint
        int grid = 0;              // +0xC8 DTP +0x00: cells per side
        std::vector<uint8_t> mask; // DTP +0x12 + 4 i: cell i (row-major, x fastest) drawn
    };
    std::vector<InteriorRays> interiorRays;
    std::vector<Light> lights; // point and spot lights (type 0/1 records), unit frame
    IrradianceVolume irradiance; // unit frame
};

// Optional skinning. Up to 4 influences per vertex; `bone` indexes Skeleton::bones.
struct SkinInfluence {
    uint16_t bone[4] = {};
    uint8_t weight[4] = {};    // sum 255; 0 = unused slot
};

// Bind pose has no rotations: a bone's bind position is the sum of the pivots up its chain.
struct Bone {
    int32_t parent = -1;       // index into Skeleton::bones, -1 = root
    float pivot[3] = {};       // bind offset from the parent
};

struct Skeleton {
    std::vector<Bone> bones;   // parents come before children
    uint32_t renderModelId = 0; // cdc render-model section the skeleton deforms
    std::string origin;
    // The model's mirror table (DTP +0x4C mirrorTable -> {u8 a, u8 b, u8 count} records, count 0 ends it): a mirrored pose swaps
    // segments a.. and b.. (count each) after reflecting every segment (tru.exe 0x433540 AnimPose_ApplyMirror). Empty: the model has none.
    std::vector<std::array<uint8_t, 3>> mirrorSwaps;
};

struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices; // triangle list
    std::vector<SubMesh> submeshes;
    float transform[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; // column-major model matrix
    std::string origin;        // provenance, as for TextureData::origin
    std::vector<SkinInfluence> skin; // empty, or one per vertex (vertices are the bind pose)
    // A placed level instance's birth pose (formats::birthAnimation: its default animation at frame 0, column-major model-space skin
    // palette), drawn while nothing else poses it; empty = the bind pose.
    std::vector<std::array<float, 16>> birthPalette;
    int32_t skeleton = -1;     // SceneData::skeletons index when skinned
    // Receiver light mask (entity +0xE4 lightReceiverMask, terrain cell data +0x08 lightMask = 1 in l3_main_bedroom) tested against Light::mask.
    // [I] 1 for everything but cinematic actors (their instance channel 2).
    uint32_t lightMask = 1;
    // bend_* plants: per-vertex bend basis (cdc TEXCOORD3-5, FLOAT4 each), empty otherwise. The bend VS moves a vertex by
    // t3 s.x + t4 s.x² + t5 s.y + (t3.w, t4.w, t5.w) s.y² with s = bendA * v.xy + bendB of its bone (game/Bend.hpp).
    std::vector<std::array<float, 12>> bend;
    // Render terrain (tru.exe 0x511810 PCRenderTerrain_DrawColourPass): a draw takes the lights whose sphere reaches the bounding box of the node tree
    // leaf it draws, not of the whole terrain. SubMesh::lightGroup indexes this: mesh-space leaf boxes {min xyz, max xyz}
    // of the submeshes in that group (leaves sharing their unit's light set; formats::decodeRenderResources).
    std::vector<std::vector<std::array<float, 6>>> lightBoxes;
    // Batch LOD (render model batch +0x00 lodNear / +0x04 lodFar; tru.exe model list builder 0x50F7C0 cdc::PCRenderModelInstance::BuildDrawLists): the batch draws, in every pass,
    // while lodNear <= d <= lodFar, d = the camera's distance to its model's bounding-sphere centre (Mesh header +0x10 boundingSphereCenter,
    // model space, transformed by the instance matrix; no scale factor). Most batches: 0 .. FLT_MAX.
    float lodNear = 0, lodFar = std::numeric_limits<float>::max();
    float lodCentre[3] = {0, 0, 0};
    // Content identity across uploads (assignKeys): meshes with one key hold the same vertices, indices and submeshes
    // (any transform), so backends keep one GPU copy while uploads list it (Renderer::upload). 0 = none.
    uint64_t key = 0;
};

// The render terrain section id a terrain mesh came from ("<drm>#section 12029 terrain vb 0"), 0 for any other mesh.
inline uint32_t terrainSection(const MeshData& m) {
    const auto at = m.origin.find("#section ");
    if (at == std::string::npos) return 0;
    char* end = nullptr;
    const auto id = std::strtoul(m.origin.c_str() + at + 9, &end, 10);
    return std::strncmp(end, " terrain", 8) == 0 ? uint32_t(id) : 0;
}

// A light's sphere reaches a box {min xyz, max xyz} (terrain leaf light test, MeshData::lightBoxes).
inline bool sphereTouchesBox(const float c[3], float r, const std::array<float, 6>& b) {
    float d2 = 0;
    for (int k = 0; k < 3; ++k) {
        const float e = c[k] < b[size_t(k)] ? b[size_t(k)] - c[k] : c[k] > b[size_t(k) + 3] ? c[k] - b[size_t(k) + 3] : 0.0f;
        d2 += e * e;
    }
    return d2 < r * r;
}

// Drops m's primgroups of the draw groups whose bit (group - 1) is set in `hidden` (SubMesh::drawGroup). Returns false
// when that left nothing of a mesh that had primgroups: drop the mesh then, as renderers draw a mesh without submeshes
// whole and untextured (lara_jungle_heavy's group-11 gauntlet is a mesh of its own: a white hand).
inline bool hideDrawGroups(MeshData& m, uint32_t hidden) {
    if (m.submeshes.empty()) return true;
    std::erase_if(m.submeshes, [&](const SubMesh& s) { return s.drawGroup && (hidden >> ((s.drawGroup - 1) & 31) & 1); });
    return !m.submeshes.empty();
}

// A loaded set ready for rendering. `placeholder` = true when any content is synthetic.
struct SceneData {
    std::vector<MeshData> meshes;
    std::vector<TextureData> textures;
    std::vector<Skeleton> skeletons;
    std::vector<Material> materials; // referenced by SubMesh::materialId
    std::vector<ShaderCode> shaders; // referenced by Material::{vertex,pixel}Shader (hash), unique
    Environment environment;         // of the (first) level unit
    bool placeholder = false;
    std::vector<std::string> warnings; // unsupported / failed resources, shown in diagnostics
};

// Gives every mesh and texture of `s` without a key a process-unique one (thread-safe: the unit streamer's worker keys
// the scenes it decodes). Copies keep their key, so a scene composed from keyed parts reuses their GPU copies.
inline void assignKeys(SceneData& s) {
    static std::atomic<uint64_t> next{1};
    for (auto& m : s.meshes)
        if (!m.key) m.key = next++;
    for (auto& t : s.textures)
        if (!t.key) t.key = next++;
}

} // namespace ou::scene
