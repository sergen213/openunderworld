// D3D9 shader-model-3 bytecode (formats/Shader.hpp) -> GLSL 4.50 for the Original Fidelity path of both
// backends (docs/formats/SHADERS.md "Translation"). One source compiles for OpenGL (glCompileShader) and,
// with `#define OU_VULKAN`, for Vulkan (shaderc). Backend-free: no GPU API types.
#pragma once

#include "formats/Shader.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ou::render::sm3 {

// Register files the backends provide (std140 blocks; see kGlslInterface in the .cpp, mirrored here):
//   frame   (VK set 0 binding 0, GL UBO binding 0): vec4 vs[256]; vec4 ps[224]; ivec4 vsI[16]; ivec4 psI[16];
//                                                  uvec4 bools (x = vs b0-15, y = ps b0-15); vec4 screen (w, h, 1/w, 1/h);
//                                                  vec4 lights[64 * 13]: the scene's point/spot light table, per light
//                                                  rows 0-4 = its Shadow/NonShadowLights registers, 5-7 = its cookie
//                                                  projection (WorldToModulationMapSpot x, y, w rows), 8 = (cookie
//                                                  layer in the s12/s13 texture array, < 0 none; 0, 0, 0), 9-12 = its
//                                                  WorldToShadowMap (shadow map projection in the s14 atlas);
//                                                  vec4 irradiance[128 * 7]: IrradianceState slots (PS c70-c76)
//   material (VK set 1 binding 0, GL UBO binding 1): vec4 vs[40] = c25..c64; vec4 ps[40] = c100..c139;
//                                                  vec4 fixed = (c2 AlphaThreshold, c98 MaterialOpacity, alphaRef,
//                                                  flags: 1 = fogged (VS c22 live), 2 = additive (PS c0 FogColor = 0),
//                                                  4 = RT water (sun.glsl), 8 = opaque material (PS alpha is no opacity),
//                                                  16 = exterior terrain, 32 = monitor view reader (PS c135-c138 per draw))
//   object  (VK push constant, GL UBO binding 2): vec4 v[8] = vs c0..c7 (WorldViewProject, World columns);
//                                                  uvec2 lightSet: the object's light set (tru.exe 0x5042B0 PCRender_AssignLightSlots), one byte
//                                                  per PS light slot 0-5 (x: slots 0-3, y: 4-5), 0xFF = empty;
//                                                  float opacity: instance fade (< 1: final alpha = (flags & 8 ? 1 :
//                                                  alpha) x opacity, FrameOptions::meshOpacity);
//                                                  uint irradiance: the object's IrradianceState slot (0 = the
//                                                  scene's ambient state; original::IrradianceSlots)
//                                                  vec4 inst[3] = PS c132..c134 (InstanceParams 0-2: the planar
//                                                  reflection's matrix on reflecting draws, else 0);
//                                                  vec4 waves[4] = VS c60..c63 (InstanceParams 3-6: the water
//                                                  volume's sea waves, original::fillWaves; else 0), and PS c135..c138
//                                                  of monitor view readers (the mirror's, original::fillMirror);
//   samplers s0..s15: VK set 1 binding 1 + n, GL texture unit n. s12/s13 of programs naming them ModulationMapSamplers
//   are sampler2DArray (Glsl::samplerType kSamplerCookies): the scene's spot cookies, one layer each. s14
//   ShadowMapSampler of the PSSM programs is sampler2DShadow (kSamplerShadow): the original::Pssm depth atlas, compare
//   LESS_OR_EQUAL, bilinear; frame bools.z = 1 while it holds this frame's splits (else its fetches read 1).
// Register -> block: VS c0-7 object, c60-63 object.waves, c25-64 material (MaterialParams + InstanceParams c57), else frame; PS c2/c98 material.fixed, c132-134 object.inst, c135-138 object.waves on monitor view readers (material flag 32), c100-139 material (MaterialParams + InstanceParams c135),
// PS c178-c207 (Shadow/NonShadowLights, 5 per slot) frame.lights[lightSet slot] rows 0-4, c170-c175 (WorldToModulationMapSpot,
// slots 0/1) rows 5-7, c158-c169 (WorldToShadowMap, slots 0-2) rows 9-12, b0-b5 = slot used, c70-c76
// frame.irradiance[object slot], else frame.
// `def` constants shadow every block (D3D9 semantics).
inline constexpr int kFrameVs = 256, kFramePs = 224, kMaterialVsBase = 25, kMaterialVs = 40, kMaterialPsBase = 100,
                     kMaterialPs = 40, kObjectVs = 8, kMaxLights = 64, kLightRegs = 13, kSlotRegs = 5, kLightSlots = 6,
                     kLightSlotBase = 178, kCookieRowsBase = 170, kShadowRowsBase = 158, kCookieSampler = 12, kSamplerCookies = 5, kSamplerShadow = 6,
                     kIrradianceSlots = 128, kIrradianceRegs = 7, kIrradianceBase = 70;
// Light-set byte 6 (SunLightEnabled b6's slot): kSunMissed when the sun's mask misses the object's receiver mask (original::lightSet), any other
// value leaves b6 to the frame's sun.
inline constexpr int kSunSlot = 6;
inline constexpr unsigned kSunMissed = 254;
struct FrameBlock {
    float vs[kFrameVs][4];
    float ps[kFramePs][4];
    int32_t vsI[16][4];
    int32_t psI[16][4];
    uint32_t bools[4];
    float screen[4];
    float lights[kMaxLights * kLightRegs][4];
    float irradiance[kIrradianceSlots * kIrradianceRegs][4];
    // Ours: rgb x the colour of programs that read no light register (their light is baked into vertex colours or
    // textures: foliage), so the time of day reaches them; 1 otherwise (original::fillFrame, Sky::lightMaps).
    float unlit[4];
    // Ours: rgb x the colour of blended exterior draws (sky dome cards, clouds, glows), which renderers draw after the
    // time of day's backdrop pass so they cover its stars; the pass tints the opaque exterior (Sky::backdrop; 1 otherwise).
    float backdrop[4];
};
struct MaterialBlock {
    float vs[kMaterialVs][4];
    float ps[kMaterialPs][4];
    float fixed[4]; // AlphaThreshold (c2), MaterialOpacity (c98), fixed-function alpha ref (<0 = off), flags (see above)
};
struct ObjectBlock {
    float v[kObjectVs][4];
    uint32_t lightSet[2] = {~0u, ~0u};
    float opacity = 1;
    uint32_t irradiance = 0;
    float inst[3][4] = {};
    float waves[4][4] = {};
};
static_assert(sizeof(FrameBlock) ==
              (kFrameVs + kFramePs + 16 + 16 + 1 + 1 + kMaxLights * kLightRegs + kIrradianceSlots * kIrradianceRegs + 2) * 16);
static_assert(sizeof(MaterialBlock) == (kMaterialVs + kMaterialPs + 1) * 16);

// Vertex attribute locations of translated vertex shaders (by D3DDECLUSAGE); unlisted inputs read (0, 0, 0, 1).
enum Attr : int { kAttrPosition = 0, kAttrNormal = 1, kAttrTexcoord0 = 2, kAttrColor0 = 4, kAttrTexcoord1 = 5,
                  kAttrTangent = 6, kAttrBinormal = 7 };

struct Glsl {
    std::string source;  // empty on failure
    std::string error;
    uint16_t samplers = 0;       // bit n: s<n> is sampled
    uint8_t samplerType[16] = {}; // D3DSAMPLER_TEXTURE_TYPE >> 27 (2 = 2D, 3 = cube, 4 = volume), kSamplerCookies, kSamplerShadow
    uint8_t attributes = 0;      // bit n: location n read (VS)
    bool sunLit = false;         // PS reads the SunLight colour c212 (scaled by ouSunVis, render/sun.glsl)
    bool readsDepth = false;     // PS reads DepthToW c77 (decodes the depth buffer; original::screenSamplers)
    bool readsIrradiance = false; // PS reads IrradianceState c70-c76 (the object gets a slot: original::IrradianceSlots)
    bool plainPosition = false;   // VS position = WorldViewProject x vertex (plainPosition()): culling knows where it draws
    bool readsTime = false;      // VS reads TimeVector c23 (wind; original::vertexMotion)
    bool readsWaves = false;     // VS reads InstanceParams 3-6 c60-c63 (sea waves; original::vertexMotion)
    bool kills = false;          // PS has a texkill: not every fragment writes depth
};

// Whether a vertex program's position output is just WorldViewProject (c0-c3) x POSITION0: no wind, waves or other
// displacement. Decided by running it on the CPU with every other input undefined; false when it uses flow control.
bool plainPosition(const formats::d3d9::Program& p);

// `vulkan` only selects the #define in the prelude; the body is identical. `colorFromVertex` (VS, scene::Material::
// skinParams): the COLOR0 output is the vertex's color0 attribute instead of what the program writes.
Glsl translate(const formats::d3d9::Program& p, bool vulkan, bool colorFromVertex = false);

// GLSL -> SPIR-V with libshaderc (target Vulkan 1.3, or OpenGL 4.5 to validate the GL flavour offline).
// Empty result + `error` on failure. Thread-safe.
std::vector<uint32_t> compileSpirv(const std::string& glsl, bool pixel, bool vulkan, std::string& error);

} // namespace ou::render::sm3
