// CPU side of the Original Fidelity path shared by both backends (docs/formats/SHADERS.md "Engine inputs"):
// translation of each material's composite-pass programs, and the register files the engine would upload.
#pragma once

#include "render/Camera.hpp"
#include "render/Renderer.hpp"
#include "render/ShaderTranslate.hpp"
#include "scene/Assets.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

namespace ou::render::original {

// D3D-convention view-projection (clip z in [0, w]) of `camera`: the WorldViewProject / ViewProject the shaders expect.
glm::mat4 viewProjD3D(const Camera& camera, float aspect);

// Frame registers: transforms, time, fog, ambient, sun, sun cookie, light table (FrameBlock layout: ShaderTranslate.hpp).
// `flipY`: the backend's screen copies are stored bottom-up (GL), so ScreenExtents maps vPos.y to 1 - v.
// `underwater` with fog: its fog replaces the unit's (FrameOptions::underwater).
// `cookies`: the backend's spot cookie array layers (cookieIds of the uploaded scene).
// `sky` (FrameOptions::sky, time of day): its light-map scale goes to GlobalParams c148 / c149 (else 1). Its sun is the
// backend's to put into `env` (applySky).
void fillFrame(sm3::FrameBlock& f, const Camera& camera, Viewport vp, float timeSeconds, const scene::Environment& env,
               bool flipY = false, const Underwater* underwater = nullptr, std::span<const uint32_t> cookies = {},
               const Fog* fog = nullptr, const Sky* sky = nullptr);
// The point/spot light table (FrameBlock::lights, first kMaxLights of env.lights) at time t (flicker); part of fillFrame.
// `eye`: the camera position, for the lights' distance switch (lightFade); nullptr = every light at full intensity.
void fillLights(sm3::FrameBlock& f, const scene::Environment& env, float timeSeconds, std::span<const uint32_t> cookies = {},
                const glm::vec3* eye = nullptr);
// Intensity scale 0..1 of a light seen from `eye` (tru.exe 0x5CC190 SceneLight_UpdateDistanceSwitch; scene::Light::lit / fade*): 0 = switched off.
float lightFade(const scene::Light& l, glm::vec3 eye);
// FrameOptions::unitLook into the backend's copy of the uploaded environment: fog and water fog sets, far plane,
// ambient, PSSM split fractions (the fields game::blendUnitLook writes). Kept until the next look or upload.
void applyUnitLook(scene::Environment& env, const scene::Environment& look);
// The frame's sun into the backend's copy of the uploaded environment: `sky`'s sun when it has one, else `own` (the
// uploaded unit's sun fields, kept by the backend at upload), so a frame without a time of day shows the scene's sun.
struct SunFields { bool sun = false; float direction[3] = {}, color[3] = {}, axes[2][3] = {}; };
SunFields sunFields(const scene::Environment& env);
void applySky(scene::Environment& env, const SunFields& own, const Sky* sky);

// tru.exe's sun shadows (PSSM, 0x50CCB0 PCRenderLight_RenderPssmShadows; SHADERS.md "PSSM"): kPssmSplits splits, far to near, each an orthographic view
// of the bounding sphere of its camera-frustum slice, rendered into one kPssmTile² tile of a kPssmWidth x kPssmHeight
// depth atlas. The composite programs are slot kPssmVariant (device +0x11484 shadowPsVariant | slot: 6 under Wine/DXVK, the hardware
// PCF variant, 4 compared taps of s14 ShadowMapSampler).
inline constexpr int kPssmSplits = 4, kPssmTile = 1024, kPssmWidth = 4096, kPssmHeight = 3072, kPssmVariant = 6;
// Spot shadow maps of shadow lights (0x5050C0 PCShadowManager_RenderShadowMaps -> 0x50C420 PCRenderLight_RenderSpotShadowMap) share the atlas: one
// square tile per light (DTP +0x1454 texels), at most kMaxLightMaps besides the sun's 4 (0x504F30 ShadowAtlas_AllocateLightTiles: <= 16 tiles).
inline constexpr int kMaxLightMaps = 16 - kPssmSplits;
struct LightMap {
    int light = -1;           // env.lights index
    glm::ivec2 tile{};        // atlas texel origin (rows top-down)
    int size = 0;             // tile edge, texels
    glm::mat4 tileClip{1.0f}; // world -> D3D clip within the tile; z = linear depth + depth bias, which the caster pass multiplies by |w|
    glm::mat4 map{1.0f};      // world -> (u·w, v·w, depth, w) as the receivers sample it (WorldToShadowMap)
    float slopeBias = 0;      // D3DRS_SLOPESCALEDEPTHBIAS (PCRenderLight +0x110)
};
struct Pssm {
    bool active = false;                   // the sun's splits
    float distances[kPssmSplits + 1] = {}; // camera context +0x444 splitDistances: split far view depths, far to near, then the near plane
    glm::ivec2 tile[kPssmSplits] = {};     // atlas texel origin of each split's tile (rows top-down)
    glm::mat4 tileClip[kPssmSplits];       // world -> D3D clip of the split within its tile (y up, z 0..1 + depth bias)
    glm::mat4 map[kPssmSplits];            // world -> atlas (u, v, depth) as the receivers sample it
    float slopeBias = 0;                   // D3DRS_SLOPESCALEDEPTHBIAS (depth bias: in tileClip)
    std::vector<LightMap> lights;          // spot shadow maps
    bool drawn() const { return active || !lights.empty(); }
};
// Splits of the frame (inactive without a sun). `aspect`: viewport width / height. `lightMaps`: also the shadow spot lights' maps
// (FrameOptions::lightShadowMaps).
Pssm pssm(const Camera& camera, float aspect, const scene::Environment& env, bool lightMaps = false);
// The spot shadow map of env.lights[index] in `tile` (tru.exe 0x50B910 PCRenderLight_BuildRegisters + 0x50C420 PCRenderLight_RenderSpotShadowMap).
LightMap spotShadowMap(const scene::Light& l, int index, glm::ivec2 tile, int size);
// PSSM registers (fillFrame leaves them unlit): VS c81-c84 WorldToPSSM0 (split 0's map, w = view depth), PS c80-c85
// PSSMToMap{1,2,3}{Lin,Const}, c96 PSSMDistances, the mapped lights' WorldToShadowMap rows (light table rows 9-12, PS
// c158-c169 of slots 0-2; others keep a lit texel), and frame bools.z = 1 (the translated s14 fetches compare; 0 = they read lit).
void fillPssm(sm3::FrameBlock& f, const Pssm& p, const Camera& camera);
// Material registers: MaterialParams, InstanceParams (zero, as tru.exe's default 0x848F78 kDefaultInstanceParams), AlphaThreshold, opacity.
void fillMaterial(sm3::MaterialBlock& m, const scene::Material& mat, const scene::SubMesh& sub);
// Light set of one object: env.lights indices for PS light slots 0-5, one byte each (0xFF = empty).
struct LightSet { uint32_t packed[2] = {~0u, ~0u}; };
// The lights whose radius reaches the world-space sphere (center, radius), grouped into slots as tru.exe; with `eye`,
// lights switched off for that camera (lightFade) are left out.
LightSet lightSet(const scene::Environment& env, glm::vec3 center, float radius, uint32_t receiver = ~0u,
                  const glm::vec3* eye = nullptr);
// Same for a terrain light group: the lights whose radius reaches one of its mesh-space leaf `boxes` under `model`
// (scene::MeshData::lightBoxes). Lights whose mask misses `receiver` (scene::MeshData::lightMask) are left out.
LightSet lightSet(const scene::Environment& env, std::span<const std::array<float, 6>> boxes, const glm::mat4& model,
                  uint32_t receiver = ~0u, const glm::vec3* eye = nullptr);
// World-space bounding sphere (xyz centre, w radius) of vertices under `model` (lightSet input; skinned meshes
// recompute it in updateVertices).
glm::vec4 boundingSphere(std::span<const scene::Vertex> vertices, const glm::mat4& model);
// Object registers: WorldViewProject (c0-3) and World (c4-7), as matrix columns, the object's light set and opacity.
// PS InstanceParams 0-2 (c132-c134, ObjectBlock::inst) stay zero; reflective draws set them (Reflection::rows).
void fillObject(sm3::ObjectBlock& o, const glm::mat4& viewProjD3D, const glm::mat4& model, LightSet lights = {}, float opacity = 1);
// VS InstanceParams 3-6 (ObjectBlock::waves): the waves of the first waved volume whose xy box the mesh's bounds
// (`center`, `radius`) reach (tru.exe attaches them to the water volume's sea drawable; only the sea programs read
// c60-c63). The bounds, not the centre: l2_cliffclimb's sea is part of one 176000-radius terrain mesh centred outside it.
void fillWaves(sm3::ObjectBlock& o, std::span<const WaterVolume> volumes, glm::vec3 center, float radius);
// AttenuationSampler row of each env.lights entry (distinct falloff curves share rows 0-95).
std::vector<int> falloffRows(const scene::Environment& env);

// IrradianceState (PS c70-c76) of 9 SH coefficients x rgb: tru.exe 0x508570 cdc::PCRenderDevice::SetIrradianceState (Red0/Green0/Blue0 = xy, xz, yz, zz
// terms, Red1/Green1/Blue1 = x, y, z, x²-y² terms, Base = constant).
void irradianceState(const float sh[9][3], float out[7][4]);
// Per-frame IrradianceState slots (FrameBlock::irradiance, ObjectBlock::irradiance). Slot 0: the SH of the ambient alone
// (tru.exe's default state 0x507D60 cdc::PCRenderDevice::BuildIrradianceSH: Base = ambient). A mesh whose programs read c70-c76 gets the state of the scene's
// light probes at its bounding centre (formats::sampleIrradiance; tru.exe samples at each drawn entity's bounding
// centre, 0x55FB60 RenderEntity_SetupLights -> 0x55F530 SceneEntity_SampleIrradiance), recomputed only when the centre moves; scenes without probes leave it on slot 0.
class IrradianceSlots {
public:
    void reset() { cache_.clear(); } // the scene (environment, mesh indices) changed
    // `M`: .center (world), .irradiance (bool: reads c70-c76) and .lightMask (scene::MeshData::lightMask). Call once per frame before fill() / slot().
    // Cutscene actors (a receiver mask of their own, instance ch2; every level and play mesh has 1) take their states first: tru.exe gives every
    // drawn entity its own state, ours holds kIrradianceSlots - 1 and a mesh placed once the table is full stays on slot 0 (ambient only). The
    // actors, added after the level, lost their probe light that way in 080_tha_yacht and 220_mex_exit (161 and 399+ states). Play is unchanged:
    // shortcut: 15 of the 38 self-test levels overflow too (level meshes only); a bigger table or per-entity states would give them theirs.
    template <class M>
    void assign(const scene::Environment& env, const std::vector<M>& meshes) {
        begin(meshes.size());
        for (const bool actors : {true, false})
            for (size_t i = 0; i < meshes.size(); ++i)
                if (meshes[i].irradiance && (meshes[i].lightMask != 1) == actors) slot_[i] = place(env, i, meshes[i].center);
    }
    // Slots 1..: after fillFrame (which writes slot 0). `scale`: rgb factor of every state (Sky::probes = tru.exe 0xAD7CB0, the cutscene rig's var
    // colour); null = 1. 0x52ABF0 Irradiance_ApplyRegionTintScaleOffset multiplies the probe SH by it before adding the region's L00 offset, so the
    // offset's share of Base stays unscaled.
    void fill(sm3::FrameBlock& f, const float* scale = nullptr) const;
    uint32_t slot(size_t mesh) const { return mesh < slot_.size() ? slot_[mesh] : 0; }

private:
    using State = std::array<float, 29>; // the 7 IrradianceState registers, then the region's L00 offset (IrradianceVolume::Region::add)
    struct Cached { glm::vec3 center{NAN}; State state{}; };
    void begin(size_t meshes);
    uint32_t place(const scene::Environment& env, size_t mesh, glm::vec3 center);
    std::vector<Cached> cache_;
    std::vector<uint32_t> slot_;
    std::vector<State> states_; // slots 1..
};

// Engine-owned textures bound to the high samplers when no material entry claims them.
// s11 = sun cookie (Environment::sunCookie, else white); s12/s13 = spot cookies of light slots 0/1 (cookieArray).
inline constexpr int kAttenuationSampler = 15, kShadowMapSampler = 14, kSunCookieSampler = 11;
struct EngineTexture { int width = 0, height = 0; std::vector<uint8_t> rgba; int layers = 1; }; // layers back to back
// AttenuationSampler (s15): 256x128 curve atlas (tru.exe PCLightManager, filled by 0x504A60 PCLightManager_BuildAttenuationAtlas): rows 0-95 light
// falloff curves (R, one per distinct env.lights curve), rows 96+ fog (R fog curve, G height-fog curve);
// v = (row + 0.5) / 128. Per scene: backends rebuild it in upload(), and when FrameOptions::fog's curve changes.
// fog = nullptr: the engine's default identity fog curve.
EngineTexture attenuationLut(const scene::Environment& env = {}, const Fog* fog = nullptr);
// The LUT's fog row alone (256 x 1 RGBA at y = kFogLutRow), for the per-frame update when the fog curve changes.
inline constexpr int kFogLutRow = 96;
std::array<uint8_t, 256 * 4> fogLutRow(const Fog* fog);
// Spot cookies (tru.exe binds a slot 0/1 light's cookie texture to s12 + slot, 0x50A5F0 PCRenderLight_UploadSlot): one RGBA8 2D array of
// kCookieLayers x kCookieSize² holding each distinct env.lights cookie (mip 0, resampled), unused layers white. The
// translated programs read it at the layer in the light table (row 8). Per scene: backends rebuild it in upload().
inline constexpr int kCookieSize = 256, kCookieLayers = 16;
std::vector<uint32_t> cookieIds(const scene::Environment& env); // layer -> texture id: distinct cookies, first 16
EngineTexture cookieArray(std::span<const uint32_t> ids, std::span<const scene::TextureData> textures);

// Translated programs of a scene. `materialProgram`: material id -> programs index (-1 / absent = generic path).
struct Program {
    uint64_t vs = 0, ps = 0;
    sm3::Glsl vsGlsl, psGlsl;
};
struct Prepared {
    std::vector<Program> programs;
    std::unordered_map<uint32_t, int> materialProgram;
    std::unordered_map<uint32_t, const scene::Material*> materials; // points into the SceneData passed to prepare()
    size_t translated = 0, fallback = 0;
    std::vector<std::string> warnings;
    int program(uint32_t materialId) const {
        const auto it = materialProgram.find(materialId);
        return it == materialProgram.end() ? -1 : it->second;
    }
};
Prepared prepare(const scene::SceneData& scene, bool vulkan);
// Vertex motion the bounding sphere of the stored positions misses: culling adds it to the radius. The install's 2248
// materials have two kinds (every other program places v0 by World alone; the bend_* foliage moves on the CPU):
struct VertexMotion {
    // The ten wind programs (58 materials) push a vertex along its normal by cosines of time, at most
    // |c25.x| + |c25.y|, |c25.w| + |c26.x|, |c25.x| + |c25.z| or |c25.x| units: the sum of c25 and c26.x covers them all.
    float wind = 0;     // world units
    bool waves = false; // a sea program: lowers its vertices by the draw's waves (waveReach)
};
VertexMotion vertexMotion(const scene::MeshData& m, const glm::mat4& model, const Prepared& p);
// The farthest the waves a draw with these bounds gets (fillWaves) lower a vertex: 2 sum |c63|; 0 = none.
float waveReach(std::span<const WaterVolume> volumes, glm::vec3 center, float radius);
// Vulkan SPIR-V of a translated source (sm3::compileSpirv), memoised process-wide; thread-safe. VkRenderer compiles
// through it, and warmSpirv fills it ahead with what uploading `scene` will compile (`rays`: the ray-query variants
// too): ou-game's unit streamer calls it on its worker, so a streamed unit's new programs cost the render thread nothing.
std::vector<uint32_t> spirv(const std::string& glsl, bool pixel, std::string& error);
void warmSpirv(const scene::SceneData& scene, bool rays);

// Texture id for sampler register `reg` of a material, with a submesh's per-instance textures
// (SubMesh::instanceTextures) applied; 0 when the material has no entry for `reg`.
uint32_t samplerTexture(const scene::Material& mat, std::span<const uint32_t> instanceTextures, int reg);
// Samplers that read engine render targets: low 16 bits = back buffer (the scene drawn so far), high 16 = depth buffer.
// - Global table entries (texture entry source 1, 0x505A90 PCMaterial_SetTexturesAndPsConstants's per-view table): class 9 = BackBufferTexture,
//   class 10 = DepthBufferTexture [O: CTAB names] (l2_cliffclimb sea, the l1_seatop yacht's glass).
// - Water drawables (PS reads DepthToW c77): instance entries (source 2) the submesh supplies no texture for, class 2 =
//   back buffer, class 3 = depth [I: the l1_seatop sea material 5990 samples them at ScreenExtents coordinates and
//   decodes class 3 with DepthFactors; which drawable passes the targets was not traced].
// Their submeshes are drawn after the opaque scene from single-sample copies.
uint32_t screenSamplers(const scene::Material& mat, std::span<const uint32_t> instanceTextures, bool readsDepth);

// Planar reflection (tru.exe 0x5C5B80 TerrainCallback::RegisterReflection registers a reflecting drawable's plane via 0x5C5890 Reflection_AddPlane, "Multiple reflection planes
// visible at once!"; 0x5CE800 Reflection_RenderMirroredScene renders the scene from the camera mirrored in it, 0x5C5740 Reflection_MirrorCameraMatrix, into the target 0x5CAE70 Reflection_InitTarget
// creates with vfunc 0xCC(50, 50, 25), half the screen; bound as engine texture class 5, device 0x507150 cdc::PCRenderDevice::SetEngineTexture slot 0).
// Samplers reading it: global table entries (source 1) of class 5 (the l1_seatop / l2_cliffclimb sea).
uint32_t reflectionSamplers(const scene::Material& mat);
// The same plus the instance samplers (source 2) whose texture is the monitor view (kMonitorViewTexture, FrameOptions::monitorView).
uint32_t reflectionSamplers(const scene::Material& mat, std::span<const uint32_t> instanceTextures);
// Whether a submesh reads the monitor view.
bool readsMonitorView(const scene::Material& mat, std::span<const uint32_t> instanceTextures);
// World z of the plane of m's reflecting submeshes (their vertices' mean under `model`); NaN when none reflects.
float reflectionPlaneZ(const scene::MeshData& m, const glm::mat4& model,
                       const std::unordered_map<uint32_t, const scene::Material*>& materials);
struct Reflection {
    Camera camera;      // mirrored in z = planeZ, oblique near plane on the water (Camera::clipPlane)
    float rows[3][4];   // PS c132-c134 of the reflecting draws (direction -> target uv, projective)
};
// `flipY`: the target's rows are stored bottom-up (GL).
Reflection reflection(const Camera& camera, float aspect, float planeZ, bool flipY);
// The monitor view's camera (FrameOptions::monitorView): Mirror = `camera` reflected in the mirror plane (tru.exe 0x6D10B0: axes and position
// reflected; ours keeps a rotation, the eye-ray lookup makes it the same picture), clipped at the plane on the camera's side; Camera = its camera.
// Rows as reflection().
Reflection monitorReflection(const Camera& camera, float aspect, const MonitorView& view, bool flipY);
// The mirror surface's InstanceParams 5 / 6 (PS c137 = (opacity, normal), c138 = (point, 0); ObjectBlock::waves[2..3], tru.exe 0x6D0CC0).
void fillMirror(sm3::ObjectBlock& o, const MonitorView& view);

} // namespace ou::render::original
