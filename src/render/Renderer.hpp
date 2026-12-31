// Backend interface. Apps and scene code talk to this; only src/render/<backend> sees the GPU API.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "hair/HairTypes.hpp"
#include "render/Camera.hpp"
#include "scene/Assets.hpp"

struct SDL_Window;

namespace ou::render {

struct Viewport {
    int width = 0, height = 0; // drawable size in pixels
};

// World-space line segment for debug overlays (collision, markup).
struct DebugLine {
    float a[3], b[3];
    uint32_t color = 0xFFFFFFFF; // RGBA8, little-endian (as scene::Vertex::color)
};

// Screen-space quad vertex of the text/UI pass. u < 0: solid quad; 0 <= u <= 1: font atlas (RenderCommon
// kGlyph/kAtlas*), colour alpha-masked by the glyph; 2 <= u < 4: FrameOptions::uiImages[0] at (u - 2, v); 4 <= u < 6:
// uiImages[1] at (u - 4, v); u >= 6: uiImages[2] at (u - 6, v); images are RGBA x colour.
struct TextVertex {
    float x, y, u, v; // pixels from top-left
    uint32_t color;   // RGBA8
};

// Optional hardware ray tracing (Vulkan ray queries, Enhanced only). Full = shadows + water reflections.
enum class RayTracing : uint8_t { Off, Shadows, Full };
// Ray-tracing budget tier (config graphics.rt_profile): Quality 4K / 60 Hz, Balanced 4K / 120 Hz, HighRefresh 4K / 240 Hz.
enum class RtProfile { Quality, Balanced, HighRefresh };
// Temporal upscaler of the Vulkan backend: FSR 3.1, or FSR 4.1 INT8 (FSR 3.1 where the device cannot run it).
enum class Upscaler : uint8_t { Off, Fsr, Fsr4 };
// Global tone mapping of the post pass (docs/RENDERING.md "Tone mapping"). Original = the scene as drawn (FrameOptions::hdr
// adds the ACES fit); Agx = Oklab gamut compression + hue-constant highlight desaturation + AgX-style display curve.
enum class Tonemap : uint8_t { Original, Agx };
// Ambient occlusion (docs/RENDERING.md "Ambient occlusion"). Cortao = CORTAO screen-space ray-traced AO (third_party/cortao,
// MIT; Vulkan + OpenGL compute), Rt = hardware ray-traced AO (Vulkan RT only; falls back to Cortao without RT).
enum class AmbientOcclusion : uint8_t { Off, Cortao, Rt };

// ---- water (docs/RENDERING.md "Water") ----
// Water surface meshes draw with TRU's own shaders (Original) or with our water shading (Enhanced: waves, refraction,
// depth absorption, shore foam, reflections, interactive ripples, caustics). Written from scratch for this project.
enum class WaterQuality : uint8_t { Original, Enhanced };
// Enhanced water's optical type (render/Water.hpp waterOptics; docs/RENDERING.md "Water colour"): Original keeps the
// unit's own colours (tru.exe's water pass material), the rest are NeuralSpecOcean's five water palettes plus a clear
// pool. Same order as config::kWaterColors after its "auto" (index = config value - 1); Auto resolves per chapter.
enum class WaterColor : uint8_t { Original, Emerald, CoralLagoon, PelagicCobalt, MineralJade, SubpolarSlate, Clear, Auto };
// Interactive wave field on the water around Lara (render/WaterField.hpp, docs/RENDERING.md "Interactive waves"): the
// inputs of the GPU simulation, produced by game::WaterSim on the 60 Hz tick (same layouts as game::WaveKick / WaveBody).
// Kick: world x, y, displacement at the centre (TRU units, negative pushes the water down), width sigma (a zero-volume
// Mexican hat; shaders/water_surface.glsl contract C3 OuWaveKick). Body: a floating / wading body's surface pressure
// (Gaussian of width radius, draft = depth of water it pushes away), velocity (units/s) and wall weight 0..1.
struct WaveKick { float x, y, amplitude, sigma; };
struct WaveBody { float x, y, radius, draft; float vx, vy, wall, pad; };
struct WaterField {
    bool active = false;            // a water volume is near Lara (else the field rests and is not drawn)
    float originX = 0, originY = 0; // world corner of cell (0, 0); a whole number of mask cells
    float cellSize = 0;             // world units per cell, waterfield::kN cells per side
    float surfaceZ = 0;             // world z of the rest surface the field rides on
    float depth = 0;                // that water's depth (world units): the waves' dispersion depth
    uint64_t generation = 0;        // a change restarts the field from rest (teleport, another surface)
    std::span<const WaveKick> kicks;  // made since the previous frame (each consumed once)
    std::span<const WaveBody> bodies; // the current pressure bodies
    std::span<const uint8_t> mask;    // maskSize^2 static walls over the window (255 open water, 0 wall), row major
    int maskSize = 0;                 // waterfield::kN / 2: a mask cell is 2 x 2 field cells
    uint64_t maskVersion = 0;         // changes with the mask
};
// Water volume: world AABB, max[2] = surface z (a sea's: lowered by its waves under the camera this frame; game water
// markup, type 10). Underwater post and caustics.
// waves: the sea's VS InstanceParams 3-6 (c60-c63) this frame, tru.exe 0x69DFB0 Water_SetWaveShaderParams (rows: x and y wave numbers, phases,
// heights; the surface is lowered by sum heights x (1 - sin(x c60 + y c61 + c62))); zero = flat (original::fillWaves).
struct WaterVolume { float min[3], max[3]; float waves[4][4] = {}; };
// A splash of Enhanced water's particle fluid (render/Fluid.hpp emits it on the GPU; game::SplashBurst has the meaning of
// each field): kind 0 crown, 1 jet, 2 spray; positions world units, speeds units/s; seed varies the particles.
// surfaceZ: the surface at the impact (pos is measured from it); restZ: the volume's rest surface the waves ride on.
struct FluidBurst {
    float pos[3], surfaceZ, carry[3], radius, speed, up, spread;
    uint32_t kind, count, seed;
    float restZ;
};
// Under-water bubble for the Enhanced particle pass (render/Water.hpp "under-water particles"): world centre, radius
// (world units), opacity 0..1, seed 0..1 (abyssal-garden vsBub b.x: its wobble phase; keep it per bubble so the sway is
// continuous), height risen (m, the demo's h) and wobble amplitude (m, b.w; 0 = no sway: the effects' own motion).
struct Bubble { float pos[3]; float radius; float alpha; float seed; float rise = 0; float wobble = 0; };
// ---- original particle effects (src/fx, docs/formats/EFFECTS.md) ----
// Camera-facing sprite corner; colour bytes R,G,B,A with 0x80 = 1.0 (shaders scale by 2), drawn tex * colour.
// normal / tangent: the sprite's frame as signed bytes x, y, z (127 = 1) for lit material sprites: normal toward the
// viewer, tangent = -d(pos)/du (tru.exe's particle vertices, rendercap10 bedroom); 0 elsewhere.
struct FxVertex { float pos[3]; float uv[2]; uint32_t rgba; uint32_t normal = 0, tangent = 0; };
// `count` vertices (triangle list) from `first`; textureId = SceneData texture id (0 = white); blend:
// 0 alpha (SRCALPHA/INVSRCALPHA), 1 additive (SRCALPHA/ONE), 2 subtract (REVSUBTRACT), 3 multiply (DESTCOLOR/SRCALPHA).
// Material particles (fx::ParticleMaterial): distort > 0 draws the scene copy offset by normalId's xy (lib-21 decode:
// (x, y * a) * 2 - 1) x the texture's alpha x distort screen uv, alpha = texture alpha x colour alpha (blend 0);
// softScale > 0 fades alpha by sat((scene view depth - fragment view depth - (1 - texture alpha) softBias) softScale);
// lit: normalId in the vertex frame, f = sat(-n.z), s = smoothstep(sat((2f - litLow) / (litHigh - litLow))),
// rgb = texture x (mix(light1, light0, s) + the raw vertex colour), alpha = texture alpha x raw colour alpha (byte / 255).
struct FxBatch {
    uint32_t first = 0, count = 0, textureId = 0;
    uint8_t blend = 0;
    uint32_t normalId = 0;
    float distort = 0, softScale = 0, softBias = 0;
    bool lit = false;
    float litLow = 0, litHigh = 1;
    float light0[3] = {0, 0, 0}, light1[3] = {0, 0, 0};
    bool screen() const { return distort > 0 || softScale > 0; } // reads the scene colour / depth copies
};
// Original screen filters (class-5 effects with a 0x31C0 filter resource, docs/formats/EFFECTS.md "Screen filters"),
// summed over the running ones by fx::System::screenFilter. Post pass, on the tonemapped scene:
//   scene = M1(scene) when colourMatrix; scene = mix(scene, M2(blur(scene, blurA)) x tintA, alphaA [x DOF curve]);
//   scene += (MF(c) + c x alphaB x amountC) x amountC, c = blur(scene, blurC), alphaB = the blur's fraction-pass alpha,
//   MF(c) = 0 when no finish curves ran (finishMatrix false: tru.exe's no-curves pixel shader)
//   (filter.glsl; 0x51AEF0 cdc::PCFinishEffect::EffectDrawable::Draw's composite PS, BUGS OU-REN-010);
//   scene = scene x feedbackKeep + blur(scene, feedbackBlur) zoomed / turned about the centre x feedbackColour x
//   feedbackAmount (PCFeedbackEffect); scene += tintAdd; scene = mix(scene, tintMix.rgb, tintMix.a);
//   scene = mix(scene, noiseColour x noise, noiseAlpha) (PCNoiseEffect: 10 x 8 cells of `noiseCells` / 64 of a noise
//   texture at random offsets, `noiseSeed` per frame).
// blur(r): the half-resolution scene at mip level r (trilinear, as tru.exe's ceil(r) down/up chain with the fraction
// blended). M = 3x3 matrix of 256-entry curves: lut row 3k + c, texel x = the curve input channel c's value, RGB = its
// contributions (rows 0-2 M1, 3-5 M2, 6-8 MF, 9 the DOF curve in R over sat(view depth x dofScale + dofBias)).
// A screen filter's material quad (effect filter record +0x1C, 0x5469A0 FX_DrawScreenFilter -> 0x546340 FX_DrawFilterSecondEffect ->
// 0x53EF30 FX_DrawFilterQuad_guess: a full-screen quad through render device vfunc 0x58, after the post filters, over a copy of the
// frame), alpha-blended (material blend 4). The install's filter materials use three pixel programs (shaders/screen_overlay.glsl):
//   Texture   (ps 289, e.g. 4204 camcorder icons): rgba = texture;
//   ScanLines (ps 14, 847): the copy, its R / G / B read at small offsets, blended in by a tiled line texture, + c100.z x line;
//   Grade     (ps 11, 4211 / 863: Lara's and the cinematics' warm grade, adrenaline): the copy (R / G / B offset, optionally
//             refracted by a normal map) pushed toward the vertex colour by 2 c101.w (0.5 - |c - 0.5|), alpha 2 texture.a colour.a.
// colour = the record colour, alpha x the filter's weight (vertex colour, 0x546340); params = MaterialParams c100..c102.
struct ScreenOverlay {
    enum class Kind : uint8_t { Texture, ScanLines, Grade } kind = Kind::Texture;
    uint32_t texture = 0, normal = 0; // texture ids (0: white / flat)
    float colour[4] = {1, 1, 1, 1};
    float params[12] = {};
};
struct ScreenFilter {
    static constexpr int kLutRows = 10;
    bool colourMatrix = false, dof = false, finishMatrix = false;
    float alphaA = 0, blurA = 0;           // ColorDOF overlay 0..1, blur 0..4
    float tintA[3] = {1, 1, 1};
    float dofScale = 0, dofBias = 0;
    float amountC = 0, blurC = 0;          // Finish (bloom): additive 0..1, blur 0..4
    float feedbackKeep = 1, feedbackAmount = 0, feedbackBlur = 0, feedbackZoom[2] = {1, 1}, feedbackAngle = 0;
    float feedbackColour[3] = {1, 1, 1};
    float tintAdd[3] = {0, 0, 0}, tintMix[4] = {0, 0, 0, 0};
    float noiseAlpha = 0, noiseCells = 0, noiseColour[3] = {1, 1, 1}, noiseSeed = 0;
    std::array<uint8_t, 256 * kLutRows * 4> lut{}; // RGBA8, row-major
    std::vector<ScreenOverlay> overlays; // drawn after the post pass, in filter order (not part of active())
    bool feedback() const { return feedbackAmount > 0 || feedbackKeep < 1; }
    bool active() const {
        return colourMatrix || alphaA > 0 || amountC > 0 || feedback() || noiseAlpha > 0 || tintMix[3] > 0 ||
               tintAdd[0] + tintAdd[1] + tintAdd[2] > 0;
    }
};
// ---- atmosphere + weather (docs/RENDERING.md "Atmosphere", "Weather"; Enhanced only, post pass) ----
// Height fog (haze + ground mist) integrated along the view ray up to the scene or the nearest water surface,
// plus screen-space sun shafts from Medium up. Off = the post pass leaves the image untouched.
enum class Atmosphere : uint8_t { Off, Low, Medium, High };
// Enhanced weather in the post pass: rain darkens wet upward-facing surfaces (the drops and flakes themselves are world-
// space effect sprites, fx::Precip).
struct Weather {
    enum class Kind : uint8_t { None, Rain, Snow } kind = Kind::None;
    float intensity = 0; // 0..1, already reduced where the camera is sheltered
    float wind[2] = {0.25f, 0.1f}; // world xy drift per unit of fall
};
// Enhanced snow accumulation (render/Snow.hpp, docs/RENDERING.md "Weather"): the backend renders a top-down depth map of
// the scene around the camera and grows a world-anchored snow mask from it (the top surface of each column collects;
// a column whose top surface changes height starts bare: footprints, moved objects); the scene shaders blend snow in
// by normal . up x mask x being that top surface. Lara's coat is per body region (fx::SnowCoat).
struct SnowLayer {
    float grow = 0;        // mask added per second on open top surfaces (0: not snowing)
    float melt = 0;        // removed per second
    float seed = 0;        // 0..1: the cover a column entering the map starts with (the area's amount so far)
    float dt = 0;          // game seconds since the last frame (0: paused, the mask holds)
    float light[3] = {0.9f, 0.9f, 0.95f}; // lit snow colour (the scene's ambient light)
    float sparkle = 1;
    float lara[4] = {};    // coverage: head + shoulders, arms, torso, legs
    float laraFeet[3] = {};
    float laraHeight = 0;  // 0: no coat
};

// Time of day (render/TimeOfDay.hpp, docs/RENDERING.md "Time of day"): what the frame changes in the uploaded unit's
// lighting besides the look's ambient and fog (FrameOptions::unitLook / fog, which the app tints itself).
struct Sky {
    bool sun = false;                         // sunDirection / sunColor replace the scene's sun (false: keep the scene's)
    float sunDirection[3] = {0, 0, -1};       // as scene::Environment: the direction the light travels
    float sunColor[3] = {};                   // intensity x colour; 0 = unlit (the sun below the horizon, no moon)
    float lightMaps[3] = {1, 1, 1};           // light-map scale: TRU's GlobalParams c148 / c149 (default 1, 0x7731B0 ColourRamp_ResetToWhite)
    float probes[3] = {1, 1, 1};              // light-probe (IrradianceState slot 1..) scale of the dynamic objects
    float backdrop[3] = {1, 1, 1};            // multiplies the exterior terrain (sky domes, panoramas) and the empty sky
    float stars = 0;                          // star field over the backdrop, 0..1
    float moonToward[3] = {0, 0, 1};          // unit vector to the moon disc
    float moon = 0;                           // moon disc brightness, 0..1
    // The backdrop pass (multiply + stars / moon) changes the frame.
    bool backdropPass() const { return stars > 0 || moon > 0 || backdrop[0] != 1 || backdrop[1] != 1 || backdrop[2] != 1; }
};

struct RgbaImage {
    std::span<const uint8_t> rgba; // tightly packed RGBA8, top row first
    int width = 0, height = 0;
    uint64_t version = 0; // backends upload only when this changes
};

// Opacity of one uploaded mesh (SceneData::meshes index) for a frame: instance fades (fx::System::fade, tru.exe instance
// +0x1B4 fade). As tru.exe's translucent pass 0x5066A0 PCDrawable_DrawTranslucent draws a fading instance: opaque materials alpha-blended (mode 4) with
// alpha = opacity [I: the opacity PS variant's alpha], other materials with their own blend and alpha x opacity; all
// without depth writes, after the opaque ones. 0 = not drawn.
struct MeshOpacity { uint32_t mesh = 0; float opacity = 1; };
// Scene meshes [firstMesh, firstMesh + meshCount) of one streamed unit draw only inside `rect` (NDC x0, y0, x1, y1, y up)
// in the camera passes; an empty rect hides them. Neighbour units are seen through their stream portals (RenderCommon
// portalClips). Shadow / ray-traced passes ignore it.
struct UnitClip { uint32_t firstMesh = 0, meshCount = 0; float rect[4] = {-1, -1, 1, 1}; };
// Under water (docs/RENDERING.md "Under water"): the camera unit's look for this frame, filled by the app from
// scene::Environment every frame (Enhanced water tints its surface by `pass`); strength / fog only while the camera is
// below Lara's water surface or less than 600 units above it (tru.exe 0x6D9DA0 Underwater_UpdateState).
struct Underwater {
    float strength = 0;    // full-screen pass alpha scale: 1 below the surface, 1 - height / 600 above; 0 = no pass
    float pass[2][4] = {}; // scene::Environment::waterPass (surface rgb + alpha at the eye, deep rgb + full-fog distance)
    float passFar[4] = {}; // scene::Environment::waterPassFar (far colour rgb, range; w 0 = off)
    bool fog = false;      // below the surface: this fog replaces the unit fog (TRU's shaders, water, atmosphere)
    float fogColor[3] = {}, fogNear = 0, fogFar = 0;
    // Enhanced water's under-water medium light (shaders/uw_medium.glsl; the time of day, render/TimeOfDay.hpp): rgb x
    // its sky light (in-scatter, ambient, side light, the sky seen through Snell's window), w x its sun (sun energy,
    // shafts, glint). 1 = the medium's own daylight.
    float light[4] = {1, 1, 1, 1};
    // tru.exe's under-water light rays (render::UnderwaterRays): 50 x 50 additive image, rows top-down, 255 = 1, added
    // over the screen (bilinear) x rayWeight; 0 = not drawn this frame. Both water qualities.
    float rayWeight = 0;
    std::array<uint8_t, 2500> rays{};
    // tru.exe's interior light shafts this frame (0x6D9660 UnderwaterRays_DrawInterior, render::selectInteriorShafts; only above
    // water): up to kMaxShafts records whose bounds hold the camera, nearest first. Frame axes world; alpha already x
    // the distance fade squared (the PS's c136.w colour x alpha). Each masked grid cell is a column of its own random
    // length (lengthBase .. length) the eye entering it adds the alpha at that depth to; the sum (clamped, the 8-bit
    // target) x shaftTint is added before the screen filters.
    static constexpr int kMaxShafts = 4;
    struct Shaft {
        float origin[3] = {}, axes[3][3] = {}, size[4] = {}, length = 0, lengthBase = 0, alpha[2] = {};
        int grid = 0;
        std::array<uint32_t, 32> mask{}; // bit i = cell i (row-major, x fastest)
    };
    std::array<Shaft, kMaxShafts> shafts{};
    int shaftCount = 0;
    float shaftTint[3] = {}; // the nearest record's colour x its composite material's c100.x
};
// TRU's distance fog for the translated shaders this frame (tru.exe 0x514D90 ViewFog_FillRemainingWeight / 0x514680 PCScene_UploadFogConstants): the running screen filters'
// fog blocks (the unit's own filter is the level's haze), topped up to weight 1 by the camera unit's fog set (under
// water: its water set) with the identity curve. VS c22 = (-near / (far - near), 1 / (far - near), ., far), PS c0 =
// colour, the attenuation LUT's fog row (R) = curve.
struct Fog {
    float color[3] = {}, nearZ = 0, farZ = 1;
    std::array<uint8_t, 256> curve{};
};

// tru.exe's MonitorDrawable (0x6D1C70 Monitor_RenderTargets_guess; docs/formats/CINEMATICS.md "Mirrors and monitors"): one view of the scene
// rendered into a texture this frame and read by the submeshes whose class-n instance texture (SubMesh::instanceTextures) is
// kMonitorViewTexture (translated original shaders only). Mirror: the scene camera reflected in `mirrorPlane`, clipped at it,
// looked up by the reflected eye ray (PS c132-c134 rows, c137 (opacity, normal), c138 (point, 0)). Camera: the scene from `camera`.
inline constexpr uint32_t kMonitorViewTexture = 0xFFFF0002; // above every cdc texture id
struct MonitorView {
    enum class Mode { None, Mirror, Camera } mode = Mode::None;
    glm::vec4 mirrorPlane{0.0f}; // world plane (normal, d) of the glass
    glm::vec3 mirrorPoint{0.0f}; // a point on it (the rig's bone 0)
    float mirrorOpacity = 0.0f;  // the surface's reflection strength (0x6D0CC0's fade by Lara's distance)
    Camera camera;               // Camera mode's view
};

// Camera-pass culling (docs/RENDERING.md "Culling"); all off = every submesh of the draw list is drawn. Shadow maps cull
// against their own volumes and ray tracing keeps the whole scene. All but maxDistance / minPixels are conservative:
// they drop only what leaves no pixel.
struct Culling {
    bool frustum = false;    // bounding spheres against each camera view (main, planar reflection, monitor view)
    float maxDistance = 0;   // world units from the eye to the sphere; 0 = no limit (models' own LOD ranges still apply)
    float minPixels = 0;     // smallest projected sphere diameter drawn, in pixels of the view's target; 0 = no limit
    bool occlusion = false;  // Vulkan: two-pass Hi-Z over the clusters, in frames with a depth pre-pass (AO, RT); OpenGL: occlusion queries
    bool clusters = false;   // GPU: clusters of 64 triangles against the frustum and their normal cones
    bool triangles = false;  // GPU, with `clusters`: back faces, off-screen triangles and those between pixel centres
};
// config::GraphicsSettings::culling / cullDistance / cullPixels: 0 off, 1 basic (frustum and the two limits), 2 full.
inline Culling cullingLevel(int level, float maxDistance, float minPixels) {
    if (level <= 0) return {};
    const bool full = level >= 2;
    return {true, maxDistance, minPixels, full, full, full};
}

struct FrameOptions {
    bool lighting = true;                   // simple lambert vs unlit
    bool cullBackFaces = true;              // front = counter-clockwise (cdc meshes are CCW)
    std::span<const std::string> overlay;   // diagnostic text lines, top-left; leading '!' = highlight
    // Drawn after the scene, depth-tested (biased slightly toward the camera), unlit. Backends may
    // cache the upload while the span's data pointer and size stay the same.
    std::span<const DebugLine> debugLines;
    // Graphics settings (presets: ou::config::resolve). Changing them rebuilds render targets.
    int msaa = 1;          // 1, 2, 4, 8 samples
    bool shadows = false;  // sun shadow map (RenderCommon shadowViewProj), PCF 3x3
    // tru.exe's own sun shadows (original::Pssm: 4 splits in a 4096x3072 atlas, its PCF) for the translated programs
    // (originalShaders; the Original preset). Off: they read lit, leaving the sun to `shadows` / RT.
    bool pssm = false;
    // With `pssm`: the shadow spot lights' maps in the same atlas (original::LightMap, tru.exe 0x50C420 PCRenderLight_RenderSpotShadowMap).
    // Set for cutscenes (their rig lights with ch7); play keeps them lit (tru.exe maps its level shadow spots too: not yet checked).
    bool lightShadowMaps = false;
    bool fxaa = false;     // FXAA on the resolved image
    bool hdr = false;      // RGBA16F scene target + ACES tonemap
    // Materials draw with TRU's own shaders translated from D3D9 SM3 (docs/formats/SHADERS.md) where they translate;
    // others (and lines, overlay, shadow map) use the generic shading. `time` (seconds) feeds TimeVector (wind).
    bool originalShaders = false;
    float time = 0.0f;
    std::span<const TextVertex> ui = {}; // screen-space triangle list (src/ui menus, HUD), drawn before the overlay
    // Sampled by `ui` vertices with u >= 2 (bilinear, clamped): [0] original menu art atlas (ui::Art), [1] menu movie.
    // Backends upload only when an image's version changes (versions start at 1); empty = keep the previous upload.
    std::array<RgbaImage, 3> uiImages;
    // Replaces the sun shadow map when the backend supports it; otherwise the shadow map is used.
    RayTracing rt = RayTracing::Off;
    int rtRays = 2; // sun-cone shadow rays per pixel (then averaged over the 2x2 pixel quad)
    RtProfile rtProfile = RtProfile::Quality; // RT budget tier (config::GraphicsSettings::rtProfile)
    bool rtLights = false; // ray-traced shadows of the point / spot shadow lights (sun.glsl ouLightsBegin; Vulkan RT only)
    bool rtReflections = false; // ray-traced reflections on water (Enhanced: instead of SSR; Original: its water materials)
    bool rtGi = false; // ray-traced one-bounce sun GI (Vulkan RT; RENDERING.md "RT AO / GI")
    // Ambient occlusion of the opaque surfaces' ambient / indirect light (RENDERING.md "Ambient occlusion"); Rt without RT
    // this frame renders Cortao.
    AmbientOcclusion ao = AmbientOcclusion::Off;
    int aoSamples = 12; // CORTAO_SAMPLE_COUNT permutation: 8 low, 12 medium, 16 high, 32 ultra
    float brightness = 1.0f; // display gamma of the post pass: out = in^(1 / brightness); 1 = neutral
    float screenFade = 0.0f; // scripted screen wipe (globaleffect FadeOut/FadeIn, script::Runtime::screenFade): 1 = black
    Tonemap tonemap = Tonemap::Original; // post pass, before FXAA / screen filters / brightness; the UI is never tone-mapped
    WaterQuality water = WaterQuality::Original;  // ou::config presets choose (Enhanced by default)
    WaterColor waterColor = WaterColor::Original;  // Enhanced only: resolved optical type (never Auto; render::waterColorFor)
    WaterField waterField;                         // inactive = calm (no interactive waves)
    std::span<const WaterVolume> waterVolumes;     // loaded units' water volumes
    // Enhanced water: splashes released since the last frame, simulated and drawn as liquid (render/Fluid.hpp).
    std::span<const FluidBurst> fluidBursts;
    // Enhanced water, camera submerged: the under-water particle pass (marine snow + these bubbles; render/Water.hpp).
    std::span<const Bubble> bubbles;
    // Moving lights (the flashlight): replace the first size() entries of the uploaded scene's environment lights for
    // this frame. The app reserves those slots in SceneData::environment (same falloff curves, so the attenuation LUT
    // already has their rows); colour 0 = off.
    std::span<const scene::Light> dynamicLights;
    bool waterDetail = false; // Enhanced water extras: swell, flow, glitter, shadowed sun path, thickness SSR, lamps
    bool oceanFft = true;     // Enhanced water open seas: the FFT ocean (render/Ocean.hpp); false = afl_ext's waves
    int waterDebug = 0;       // Enhanced water debug view (render/Water.hpp kWaterDebugViews); 0 = off
    Atmosphere atmosphere = Atmosphere::Off;
    bool lightShafts = true;  // sun shafts of Atmosphere Medium / High
    Weather weather;
    const SnowLayer* snow = nullptr; // null: no snow layer (no passes, the shaders skip it)
    // AMD FSR (Vulkan only, docs/RENDERING.md "FSR"): the scene renders at the quality mode's resolution with sub-pixel
    // jitter and FSR upscales it (MSAA and FXAA are then off); the UI is drawn after the upscale. frameGeneration also
    // presents one generated frame between real ones. Backends without FSR ignore it (Renderer::upscalerSummary).
    Upscaler upscaler = Upscaler::Off;
    int fsrQuality = 1;           // 0 native AA, 1 quality (1.5x), 2 balanced (1.7x), 3 performance (2x), 4 ultra (3x)
    float sharpness = 0.5f;       // FSR sharpening (RCAS) 0..1, 0 = off
    bool frameGeneration = false;
    // AMD Anti-Lag (VK_AMD_anti_lag, docs/RENDERING.md "Anti-Lag"): the driver delays the CPU so input is sampled as
    // late as possible. Backends without it ignore it (Renderer::antiLagSupported).
    bool antiLag = false;
    // Original effects, drawn after the water surfaces / splashes, depth-tested, no depth writes, batches in order.
    std::span<const FxVertex> fxVertices;
    std::span<const FxBatch> fxBatches;
    const ScreenFilter* screenFilter = nullptr; // original class-5 screen filters (post pass); nullptr / inactive = none
    bool bloom = true; // false: no Finish block of the screen filter, no bloom chain in the Enhanced under-water composite
    std::span<const MeshOpacity> meshOpacity; // unlisted meshes: 1
    MonitorView monitorView; // the cutscene's mirror / monitor (Mode::None: no pass)
    std::span<const UnitClip> unitClips;     // meshes in no range: unclipped
    const Underwater* underwater = nullptr;  // nullptr = above water
    const Fog* fog = nullptr;                // nullptr = the uploaded scene's unit fog, identity curve
    // The camera unit's look blended with its neighbours' (game::unitLook, tru.exe 0x5C7CA0 Unit_BlendNeighbourLooks): its ambient, PSSM split
    // fractions, far plane and fog far replace the uploaded scene's for this frame. nullptr = the uploaded unit's.
    const scene::Environment* unitLook = nullptr;
    // tru.exe draws the exterior terrain (SubMesh::exterior: sky domes, panorama cylinders) with the exterior cell group's
    // view fixed at the level-load spawn: translated by (camera eye - exteriorOrigin), so it follows the camera
    // (game::World::exteriorOrigin; docs/formats/LEVELS.md). nullopt = drawn where it was built (the viewer).
    std::optional<glm::vec3> exteriorOrigin;
    // The FFT ocean's clock, seconds: the sim's sea clock (game ticks + alpha), so the drawn swell is the one floating
    // bodies ride (render::ocean::Swell). < 0 = `time`.
    double oceanTime = -1.0;
    // Time of day in an outdoor unit (render/TimeOfDay.hpp): sun, light-map / light-probe scales, the backdrop pass after
    // the exterior terrain. nullptr = the game's own lighting.
    const Sky* sky = nullptr;
    Culling culling;
    // Strand hair this frame (docs/RENDERING.md "Strand hair"; hair::Controller fills it). nullptr = the original hair
    // cards, no hair work at all. Last field.
    const hair::Frame* hair = nullptr;
};

// Ray-tracing state for diagnostics and tests.
struct RtStatus {
    bool supported = false;   // device + driver can (and may: OU_VK_NO_RT unset) do ray queries
    bool active = false;      // the last frame traced rays
    bool lights = false;      // the last frame traced local-light shadows (FrameOptions::rtLights)
    bool gi = false; // the last frame traced the RT GI (rt_indirect.comp: sun + local lights + probe volume)
    AmbientOcclusion ao = AmbientOcclusion::Off; // the AO the last frame drew (both renderers; Rt only with RT)
    uint32_t waterSurfaces = 0; // the last frame: water surface draws with Enhanced water's own shading (0 with Original),
                                // those culled out of view included
    uint32_t blas = 0, instances = 0, geometries = 0, waterInstances = 0; // current scene
    uint32_t lodHidden = 0; // last frame: TLAS instances masked out by their batch LOD (Vulkan)
    bool reflections = false; // the last frame traced water reflections (FrameOptions::rtReflections)
    uint32_t tlasBuilds = 0, tlasUpdates = 0, blasRefits = 0, blasRebuilds = 0; // since init
    uint32_t blasBuilds = 0; // since init: BLASes built for uploads (new meshes / merged groups; resident ones are kept)
    uint32_t giRays = 0, probeRays = 0; // last frame: GI rays from pixels / from the probe volume (each + its hit's shadow rays)
    uint32_t shadowRays = 0; // last frame: shadow rays of the screen pass (sun + screen shadow lights, upper bound)
    bool shadowMap = false;  // the last frame's opaque surfaces took their ray-traced shadows from the screen pass
    RtProfile profile = RtProfile::Quality; // the profile the last frame ran with
    uint64_t screenBytes = 0, probeBytes = 0; // memory of the screen pass's targets / the GI probe volume
    uint64_t blasBytes = 0, tlasBytes = 0;    // ... of the live bottom-level structures / the top-level one (without scratch)
    // Vulkan GPU culling (Culling::clusters), the main view a few frames ago: triangles tested / left; 0 = did not run.
    uint32_t cullSubmitted = 0, cullDrawn = 0;
    std::string reason; // why unsupported
};
// One overlay line: requested mode, whether it is traced or falls back to the shadow map, scene counts.
std::string rtSummary(const RtStatus& s, RayTracing requested, int rays);

struct Image {
    int width = 0, height = 0;
    std::vector<uint8_t> rgb; // tightly packed RGB8, top row first
};

class Renderer {
public:
    virtual ~Renderer() = default;

    // SDL_WindowFlags the window must be created with (e.g. SDL_WINDOW_OPENGL).
    virtual uint64_t windowFlags() const = 0;
    // Called before window creation (e.g. GL attributes, Vulkan instance + device probe).
    // Returns false + error when the backend is unavailable on this system (apps treat it as skip).
    virtual bool preWindowSetup(std::string& error) = 0;
    virtual bool init(SDL_Window* window, std::string& error) = 0;
    // Replaces the drawn scene. Returns warnings (unsupported formats etc.). Keyed content (MeshData::key /
    // TextureData::key) stays resident: a key the previous upload (or a live part) already sent is reused, not sent
    // again, and a key no upload lists any more is freed once the frames drawing it have retired (no device-wide wait).
    // A mesh updateVertices changed is sent again from `scene` (its GPU copy no longer holds those vertices); a key
    // listed twice in one scene is resident once, the other copies are sent each upload.
    virtual std::vector<std::string> upload(const scene::SceneData& scene) = 0;
    // Streamed units (docs/RENDERING.md "Resident units"): `part`'s keyed meshes and textures upload ahead of the
    // upload() that lists them (Vulkan: staged on a worker thread; OpenGL: spread over the next frames) and stay
    // resident until releasePart(id), listed or not. A later upload() finishes a part still in flight first.
    virtual void uploadPart(uint64_t id, std::shared_ptr<const scene::SceneData> part) { (void)id, (void)part; }
    virtual void releasePart(uint64_t id) { (void)id; }
    // Resident keyed meshes + textures (diagnostics, tests): listed by the last upload or held by a part.
    virtual size_t residentCount() const { return 0; }
    // Replaces the vertices of uploaded mesh `meshIndex` (index into the last upload's SceneData::meshes;
    // same vertex count). Used for CPU skinning. false = no such mesh or vertex count mismatch.
    virtual bool updateVertices(size_t meshIndex, std::span<const scene::Vertex> vertices) = 0;
    virtual void resize(Viewport viewport) = 0;
    virtual void drawFrame(const Camera& camera, Viewport viewport, const FrameOptions& options) = 0;
    virtual Image readBackbuffer(Viewport viewport) = 0; // after drawFrame, before present
    virtual void present() = 0;
    virtual bool setVsync(bool enabled) = 0;
    virtual std::string description() const = 0;  // device / API version for diagnostics
    virtual RtStatus rtStatus() const { return {}; } // backends without ray tracing: unsupported
    // Strand hair state (Vulkan: vkhair::HairRenderer). Backends without strand hair: unsupported, original hair.
    virtual hair::Status hairStatus() const { return {.reason = "OpenGL: original hair"}; }
    // Tests only (never in play): the last simulated strand positions, synchronously read back. false = none.
    virtual bool hairReadback(std::vector<glm::vec4>& positions) { (void)positions; return false; }
    // One overlay line on upscaling: requested / active mode, resolutions, frame generation, or why not.
    virtual std::string upscalerSummary() const { return "FSR: Vulkan only"; }
    // FSR / frame generation can run on this device (after init; Vulkan only). Menus grey the upscaler rows otherwise.
    virtual bool fsrSupported() const { return false; }
    // FSR 4.1 INT8 can run on this device too. Menus leave it out of the choices otherwise.
    virtual bool fsr4Supported() const { return false; }
    // FSR frame generation: generated frames presented so far (the overlay's FPS counts them with the real ones).
    virtual uint64_t generatedFrames() const { return 0; }
    // VK_AMD_anti_lag is enabled on this device (after init). Menus grey the Anti-Lag row otherwise.
    virtual bool antiLagSupported() const { return false; }
    // Call right before the app samples input for the next frame (Anti-Lag INPUT marker; may sleep). The frame's
    // drawFrame + present then follow. No-op without Anti-Lag or with FrameOptions::antiLag off.
    virtual void beginInput() {}
    virtual void shutdown() = 0;
};

std::unique_ptr<Renderer> createGlRenderer();
std::unique_ptr<Renderer> createVulkanRenderer(); // Vulkan 1.3, dynamic rendering
inline std::unique_ptr<Renderer> createBackend(bool vulkan) { return vulkan ? createVulkanRenderer() : createGlRenderer(); }

// Backend by config name: "opengl", "vulkan", or "auto" = Vulkan when its preWindowSetup succeeds, else OpenGL with
// `note` saying why. Explicit names never fall back. Returns a renderer whose preWindowSetup succeeded (`chosen` = its
// name), or null with `error`. `create(vulkan)` makes a backend (createBackend; tests inject fakes).
std::unique_ptr<Renderer> selectRenderer(std::string_view name, const std::function<std::unique_ptr<Renderer>(bool)>& create,
                                         std::string& chosen, std::string& note, std::string& error);

} // namespace ou::render
