// Original particle effects (cdc GenericFXObject): parser, deterministic 60 Hz simulation, camera-facing sprites.
// Layouts, evidence labels and what is still missing: docs/formats/EFFECTS.md. Renderer-neutral.
#pragma once

#include "cdc/Cdc.hpp"
#include "render/Renderer.hpp"
#include "fx/Weather.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>

#include <glm/glm.hpp>

namespace ou::fx {

inline constexpr int16_t kNoSegment = -127; // "none" in every segment field
inline constexpr size_t kParticleDefSize = 0x17C;
// One colour/size key of a particle definition (emitter +0x148 colourKeys + 12 * k, tru.exe 0x543F70 FX_StartParticleEmitter).
struct Key {
    uint32_t rgba = 0;    // bytes R,G,B,A; 0x80 = 1.0; 0 on a middle key = interpolated from its neighbours
    float size = -1;      // sprite half-width in world units; < 0 = no size key (interpolated)
    int16_t sizeVar = 0;  // +- random per particle
    float time = 0;       // fraction of the particle's life, 0..1
    uint8_t blend = 0;    // def +0x11C keyBlend + k, low 3 bits (fx::Blend mapping in blendFor)
    float yScale = 1;     // def +0xE0 keyYScale + 4k: height / width
};

// Material particle (def +0x168 material or +0x16C materialList list {u32 n, materials[n]}: 0x543F70 FX_StartParticleEmitter takes the material path when
// either is set, the material's shaders then draw the sprite). Reduced to what the composite pixel shaders do (EFFECTS.md
// "Material particles"): a colour texture times the vertex colour, a soft depth fade, a screen-space refraction, or a
// sprite lit from below by its effect's light record.
struct ParticleMaterial {
    uint32_t id = 0;
    uint32_t texture = 0;     // first material texture that is not a normal map (category != 3); 0 = white
    uint32_t normal = 0;      // category-3 texture: refraction offsets / the lit sprite's normal map
    bool additive = false;    // material blend mode 5 (SRCALPHA/ONE); else 2-4 SRCALPHA/INVSRCALPHA
    bool distort = false;     // samples BackBufferTexture (global class 9): drawn as refraction of the scene
    float distortScale = 0;   // screen-uv offset per unit of (normal.xy * mask alpha)
    float softScale = 0, softBias = 0; // DepthBufferTexture (class 10): alpha *= sat((scene - z - (1 - a) bias) * scale)
    // Lit sprite (the pixel shader reads InstanceParams c133 / c135 = ParticleDef::lights, e.g. smoke 6946): the normal
    // map's facing down, windowed by MaterialParams c100.x / c100.y, blends light 1 to light 0 (EFFECTS.md).
    bool lit = false;
    // The pixel program declares the vertex colour (dcl_color): texture x colour. Without it (e.g. ShaderLib 286, the explosion
    // atlas material 4188 of fx_cine055_bullet_hits) the sprite is its texture alone, alpha = texture alpha x MaterialOpacity.
    bool vertexColour = true;
    float litLow = 0, litHigh = 1;
};

// 0x17C-byte particle emitter definition (GenericFXObject +0x10 particleEmitters array).
struct Event;
struct ParticleDef {
    float size0 = 0;
    uint8_t flags4 = 0, flags5 = 0;
    int8_t mode = 0;                       // +0x06: 0 free particles, 1 attached, 2 one persistent particle
    int8_t id = 0;                         // +0x72: prim id for stop commands (0x544893)
    uint8_t stopTicks = 0;                 // +0x08: remaining emitter lifetime on fade (0x544B8D, 0x52F58E)
    bool flat = false;                     // drawn lying on the world XY plane, not facing the camera (parseParticleDef)
    bool facesVelocity = false;            // drawn as a world quad square to its velocity, not facing the camera (parseParticleDef)
    int16_t segment = 0, segment2 = kNoSegment;
    float radiusMax = 0, radiusMin = 0;    // +0x10 / +0x6C spawn shell radius
    glm::vec3 velocity{0}, velocityRandom{0}, accel{0}, offset{0}; // +0x14 / +0x20 / +0x2C / +0x4C, per 30 Hz frame
    uint32_t colour0 = 0, colourLast = 0;  // +0x38 / +0x3C
    int16_t duration = -1;                 // +0x44 emitter life in 60 Hz ticks (0x538640); -1 forever, 0 one burst
    uint16_t life = 1;                     // +0x46 particle life in 30 Hz frames
    uint8_t lifeVar = 0;                   // +0x7C
    float rate = 0;                        // +0x48 particles per 30 Hz frame (< 0: one per -rate frames)
    uint16_t fadeFar = 0, fadeNear = 0;    // +0x5A / +0x5C camera-distance fade-in band
    float screenFadeStart = 0, screenFadeEnd = 0; // +0x60 / +0x64 on-screen size fade (NDC half-size / 2)
    uint8_t shape = 0;                     // +0x68 spawn shape
    // +0x88 flags88 >> 5 & 3 (0x543F70 FX_StartParticleEmitter -> emitter +0x3D >> 4, particle +0xA7): 1 only while the camera is under water
    // (bubbles), 2 only while it is not (flashes, smoke): spawned (0x540B80 Fx_UpdateEmitters) and drawn (0x54AEC0 FX_DrawParticleSprites / 0x549C00 FX_DrawParticleWaterGated) only then.
    uint8_t water = 0;
    bool relativeSizes = false;            // +0x88 & 8: key sizes after the first add to the previous one (Particle spawn, 0x540B80)
    // +0x89 >> 2 & 3 draw-sort group mode (0x543F70 FX_StartParticleEmitter -> emitter +0x54 -> particle +0x0C, the high half of the
    // 0x52B000 draw sort key): 0 a new group per emitter, 1 one group per owner instance (instance +0x1C8), 2 the shared group 0.
    uint8_t sortGroupMode = 0;
    float maxDistance = 0, minDistance = 0; // +0x74 spawnRangeNear / +0x78 spawnRangeFar emit only while the camera is in range (0 = off)
    int16_t radialSegment = kNoSegment, velocitySegment = kNoSegment, offsetSegment = kNoSegment; // +0x94/+0x96/+0xAA
    // +0xA8 attachSegment (emitter +0xFC): a particle born while it is set lives in that segment's frame (0x540B80 Fx_UpdateEmitters spawn at
    // 0x541E37: particle +0x2C |= 0x1008000, +0x10C the instance, +0xD0 the tracked segment slot 0x52D550, +0x80 its local position); every
    // update re-derives the world position as the segment's current matrix x that local position (0x54C952, 0x435220) [O].
    int16_t attachSegment = kNoSegment;
    uint8_t animRate = 0;                  // +0xB1 texture frame rate (0 random frame per particle)
    int8_t animStart = 0;                  // +0x91
    std::vector<Key> keys;                 // 2..4, times ascending
    float rot0 = 0, rotRange = 0, spin = 0, spinRange = 0; // degrees, degrees per 30 Hz frame
    uint32_t texture = 0;                  // +0x110 texture section id, 0 = none
    int16_t depthBias = 0;                 // +0x15E view-depth offset (< 0 = toward the camera)
    int16_t rateLength = 0;                // +0x164: rate x |segment2 - segment| / this (0x543F70 FX_StartParticleEmitter -> 0x5386F0 FX_EmitterLineRateScale); 0 = off
    std::vector<uint32_t> textures;        // +0x114 textureList -> {u32 n, ids[n]} (wins over +0x110)
    uint8_t atlasCols = 0, atlasRows = 0, atlasFrames = 0, atlasFirst = 0; // +0x174..+0x177
    std::vector<ParticleMaterial> materials; // +0x168 material / +0x16C materialList (wins over the textures)
    // +0x170 -> the effect's light record (three 0x18-byte lights {u8 rgba, ...}; 0x543F70 FX_StartParticleEmitter -> 0x52D4D0 FxLight_AcquireSlot gives the emitter a
    // slot, 0x53E320 FxEmitter_UpdateLightParams fills its InstanceParams each frame): colours of lights 0 and 1 (c133 / c135 of lit materials).
    glm::vec3 lights[2]{glm::vec3(0), glm::vec3(0)};
    // Particle event lists (EFFECTS.md "Prologue effect inventory"): def +0x150 birth / +0x154 death event-list DTPs (0x543F70 -> emitter
    // +0x130 / +0x132 -> particle +0xEC / +0xEE), run as a one-shot event sequence on an instance at the particle (0x537E90
    // Fx_SpawnEmitterInstance -> 0x535EB0 Fx_StartEventSequence). +0x14A eventModes: bits 0-2 the birth list's mode, bits 7-9 the
    // death list's (-> particle +0xF2 bits 10-12 / 4-6): 1 when the particle is born (0x540B80), 7 when it dies (0x543B00) [O];
    // 2 / 4 (periodic, particle flag 0x40000) not run [U: what sets the flag].
    uint16_t eventModes = 0;
    std::vector<Event> birthEvents, deathEvents;
    // +0x148 birth / +0x149 death animation-list index (0x543F70 -> emitter +0x136 / +0x137 -> particle +0xF0 / +0xF1): with no event list
    // (list id 0), 0x537E90 Fx_SpawnEmitterInstance plays that animation (0xFF: the first) on the instance it creates at the particle
    // (0x5C5260), so the owner object's clip events run there: fx_seabird's carrier (anim 1 "spawn") starts the gulls [O].
    uint8_t birthAnim = 0xFF, deathAnim = 0xFF;
    int birthMode() const { return eventModes & 7; }
    int deathMode() const { return (eventModes >> 7) & 7; }
    bool model() const { return flags4 & 0x80; } // model particles (casings, debris): drawn as small sprites [I]
    // Drawn with bubble textures only (fx::isBubbleTexture; Enhanced water hands these to the bubble pass).
    bool bubble() const;
};
// The game's bubble sprite textures (147-149 the bubble sheet, 164 two small bubbles, 1103-1105 bubble blobs; 145, the
// one-pixel dot the vent and current materials pair with them, counts only beside one of those) [O: texture survey of
// every ParticleDef with water 1, 2026-11-15].
bool isBubbleTexture(uint32_t id);

// Class 2 glow (GenericFXObject +0x1C glowCount / +0x20 glows, 0x58 bytes): creator tru.exe 0x536B70 FX_CreateGlow -> 0x536070 FX_CreateGlowPrim, update 0x535FA0,
// draw 0x536280 FX_DrawGlow (prim type 0x82, drawn from the 0xAE4D04 g_FxPrimList list by 0x548BF0 FX_DrawPrimList). Times in 30 Hz frames.
struct GlowDef {
    uint8_t flags = 0;               // +0x00: 1 birth-enabled, 2 rotation jitter, 4 ignores instance fade,
                                     // 0x10 random colour phase, 0x20 fixed at its start position; >> 6 == 1: alpha
    int8_t kind = 1;                 // +0x01: 1 one sprite at `segment` (every record); >= 2 beams (0x5361E0 FX_CreateBeam): not drawn
    int16_t segment = 0, segment2 = 0; // +0x02 / +0x04 (-126 = the instance origin)
    std::vector<uint32_t> colours;   // +0x08 -> {u32 n, rgba[n]}; none = 0x80808080
    uint8_t id = 0;                  // +0x0C prim id (stop commands 0x15 / 0x1A / 0x18 / 0x1B)
    uint8_t lifeVar = 0;             // +0x0F +- period
    int16_t period = 30;             // +0x10 colour cycle period (colours >= 2)
    float facing = 1;                // +0x12 / 180: drawn while dot(axis, to camera) > 1 - facing
    float width = 0, height = 0;     // +0x14 / +0x16 start half-size [I: world units]
    float endWidth = -1, endHeight = -1; // +0x18 / +0x1A size at the end of `life` (< 0 = constant)
    int32_t life = -1;               // +0x1C; <= 0 forever (until stopped)
    uint16_t fadeIn = 0, fadeOut = 0; // +0x20 / +0x22
    int16_t depthBias = 0;           // +0x24 view-depth offset (z >= 20 after it)
    int8_t facingMode = 0;           // +0x26 low nibble, signed: +-1/2/3 = local +-X/Y/Z of axisSegment (or the
                                     // axisSegment -> axisSegment2 vector when they differ), 4 distance [U], 0 none
    int16_t axisSegment = 0, axisSegment2 = 0; // +0x28 / +0x2A
    float rot0 = 0, rotRange = 0, spin = 0, spinRange = 0; // +0x2C.. degrees, degrees per 30 Hz frame [I]
    uint8_t texRate = 0;             // +0x3C texture-list frames per step (0 = one random frame)
    uint8_t condition = 0;           // +0x3D: 1 / 2 draw only when / unless 0x5EA390 Camera_IsUnderwater (a camera mode [U]) is set
    uint32_t texture = 0;            // +0x40; 0 = kGlowTexture
    std::vector<uint32_t> textures;  // +0x44 -> {u32 n, ids[n]}
    glm::vec3 offset{0};             // +0x48 s16 x3 in the segment's frame
    uint16_t fadeFar = 0, fadeNear = 0; // +0x4E / +0x50 camera-distance fade band
    bool alphaBlend() const { return (flags >> 6) == 1; } // draw mode 2 (alpha fades); else 1 (RGB fades: additive) [I]
};
// Glows without a texture draw particle.drm model 0's animated texture frame 3 (0x52B0B0 FX_GetAnimatedTextureFrame(0x8AA77C g_ParticleModel, 0, 3); list 127..133).
inline constexpr uint32_t kGlowTexture = 130;
// Ribbons and lightning without a texture draw particle.drm model 0's frame 4 (0x52B0B0 FX_GetAnimatedTextureFrame(0x8AA77C g_ParticleModel, 0, 4)).
inline constexpr uint32_t kRibbonTexture = 131;

// Class 1 ribbon (GenericFXObject +0x14 class1Count / +0x18 class1Defs, 0x2C bytes; command 5 / 0x16; tru.exe 0x545810 FX_CreateRibbon_545810 -> 0x545570 FX_CreateRibbon, update
// 0x539500 Ribbon_Update, faces 0x52DBC0 Ribbon_AddFaceQuad): every frame one quad between the last and the current positions of two segments; each
// quad fades from `startFade` to clear over `faceLife`. Times in 30 Hz frames.
struct RibbonDef {
    uint8_t id = 0;                  // +0x00 prim id (stop commands)
    bool birth = false;              // +0x01 flags & 1
    bool alphaBlend = false;         // +0x01 >> 6 == 1 (face prim +0x30 mode 1); default 2 = additive [I]
    std::optional<ParticleMaterial> material; // +0x04 material (face +0xC0), else `texture`
    int16_t segment = 0, segment2 = 0; // +0x08 / +0x0A (command a2 / a3 win)
    uint8_t kind = 0;                // +0x0C: 1 = a chain of segments [U, no data]
    int16_t life = -1;               // +0x0E ribbon life, -1 until its owner goes
    int16_t faceLife = 1;            // +0x10
    float startFade = 0;             // +0x12 x 2 / 0x2000: fade of a new quad (0 = opaque)
    uint32_t rgba = 0, rgba2 = 0;    // +0x14 / +0x18 bytes R,G,B,A (0x80 = 1): new -> old quad colour [I]
    uint32_t texture = 0;            // +0x20 (0 = kRibbonTexture)
    uint8_t fadeIn = 0, fadeOut = 0; // +0x25 / +0x26 ribbon fade in / out (frames)
};

// Class 3 lightning / beam (GenericFXObject +0x24 class3Count / +0x28 class3Defs, 0xB8 bytes; command 9 / 0x19; tru.exe 0x537230 FX_StartLightning, update
// 0x5370C0 Lightning_Update, draw 0x53F8C0 Lightning_Draw -> 0x531770 Lightning_DrawStrip, prim type 0x84). A strip of `segments` steps from the start segment to the
// end segment, two camera-facing bands (core and glow), jittered across the view every frame.
struct LightningDef {
    uint8_t id = 0;                  // +0x4D prim id (stop commands)
    uint8_t kind = 0;                // +0x00: 0 bolt (constant colours), 2 colours along, 3 beam (colours + widths along)
    bool birth = false;              // +0x4C flags & 1
    bool alphaBlend = false;         // +0x4C flags >> 6 == 1 (blend 2), else additive
    int16_t life = 1;                // +0x02 frames
    int16_t segment = 0, segment2 = 0; // +0x16 / +0x20 endSegment (command a2 / a3 win); -100: the shot's end [I]
    glm::vec3 offset{0}, offset2{0}; // +0x10 / +0x18 endOffset s16 x3 in the segments' frames
    float spread = 0, spread2 = 0;   // +0x6C randomEndOffsetA / +0x6E randomEndOffsetB random end offsets (+-)
    int segments = 1;                // +0x22
    float vStep = 1;                 // +0x4E signed tiling: repeats per segment, negative = segments per repeat
    float width = 0, width2 = 0;     // +0x24 coreWidthStart / +0x52 coreWidthEnd core width at start / end
    float glow = 0, glow2 = 0;       // +0x26 glowWidthStart / +0x54 glowWidthEnd glow width
    float wave = 0, jag = 0;         // +0x28 waveAmplitude / +0x2A jagAmplitude amplitudes
    uint32_t core = 0, core2 = 0, outer = 0, outer2 = 0; // +0x2C colours / +0x30 / +0x34 / +0x38 rgba, start / end
    int16_t fadeIn = 0, fadeOut = 0; // +0x56 / +0x58
    float speed = 0, length = 0;     // +0xA8 movingSpeed / +0xAA movingLength moving section (tracers): head speed per frame, length
    uint32_t texture = 0, texture2 = 0; // +0x64 coreTexture core / +0x68 glowTexture glow (0 = kRibbonTexture)
    // The instance the end (segment2) sits on (0x537230 FX_StartLightning -> prim +0x7C, read by 0x53F8C0 Lightning_Draw every frame):
    // +0x5C endTargetMode 0 = the instance with uid +0x5A endTargetUid (0x5B3950 INSTANCE_Find, then 0x5BEE10; 0 or not found: the owner),
    // 1 = the player (0xE7F094), 2 / 3 = the owner.
    int8_t endTargetMode = 0;
    uint16_t endTargetUid = 0;
};

// Class 6 effect light (GenericFXObject +0x3C lightCount / +0x40 lights_40, 0x24 bytes; tru.exe 0x546710 FX_CreateEffectLight -> 0x5C35D0 LIGHT_CreateDynamic).
struct LightDef {
    uint8_t kind = 0;                // +0x00 (1 = timed light prim)
    int16_t life = 0;                // +0x02 timed prim life (0 = the +0x16 duration applies)
    int16_t segment = 0;             // +0x06
    glm::vec3 colour{0}, colour2{0}; // +0x0A / +0x0E rgb / 255; colour2 = end colour [I]
    bool birth = false;              // +0x11 flags & 1
    float radius = 0, radius2 = 0;   // +0x12 / +0x14 (radius2 0 = constant) [I]
    int16_t duration = -1;           // +0x16, -1 forever
    int16_t fadeIn = 0, fadeOut = 0; // +0x18 / +0x1A [I]
    std::optional<scene::Light> dtp; // +0x20 light DTP: type, cone, falloff curve, flicker
};

// Class 7 instance fade (GenericFXObject +0x44 fadeDef / +0x48 fadeDef2, 0x0C bytes; command 0x22 / effect map class 7, tru.exe
// 0x52C920 FX_StartInstanceFade; per frame 0x5B55D0 INSTANCE_UpdateFade). The instance fade is instance +0x1B4 (0 drawn, 1 gone; 4096 = 1 in the record): set to
// `from`, then moved to `to` over `frames` 30 Hz frames (0: `to` at once).
struct FadeDef {
    float from = 0, to = 0;  // +0x00 / +0x02 s16 / 4096
    int16_t frames = 0;      // +0x04
    int16_t model = 0;       // +0x06 model index (flags & 0x80)
    uint8_t flags = 0;       // +0x0B: 0x80 = crossfade of draw group `model` (instance +0x238, 0x5B3EC0 INSTANCE_SetDrawGroupVisible): Lara's 17
                             // records, which no data reaches (EFFECTS.md "Model crossfades"); skipped
};

// 0x31C0-byte screen filter resource (DTP rtype 16; EFFECTS.md "Screen filters"): the parts drawn. Curves are 9 tables
// of 256 bytes, a 3x3 matrix: tables 3c..3c+2 = what input channel c adds to R, G, B.
struct FilterResource {
    using Matrix = std::array<uint8_t, 256 * 9>;
    // PCColorDOFEffect block (+0x0000, accumulated by tru.exe 0x516E70 PCColorDOFEffect_Accumulate, drawn by 0x5177E0 cdc::PCColorDOFEffect::EffectDrawable::EffectDrawable)
    bool colorDof = false, dof = false, matrix1 = false; // +0x130E enable, +0x130C depth curve, +0x130D scene matrix
    float blur = 0, alpha = 0;                           // +0x1300 (sum <= 4), +0x1304 (sum <= 1)
    uint32_t tint = 0xFFFFFF;                            // +0x1308 bytes R, G, B
    float dofNear = 0, dofFar = 0;                       // +0x1310 / +0x1314
    Matrix m1{}, m2{};                                   // +0x0000 scene matrix, +0x0900 overlay matrix
    std::array<uint8_t, 256> dofCurve{};                 // +0x1200 overlay alpha over the depth range
    // PCFinishEffect block (+0x2640 finishEffect, 0x51AAB0 PCFinishEffect_Accumulate / 0x51AEF0 cdc::PCFinishEffect::EffectDrawable::Draw): the blurred scene added on top (bloom)
    bool finish = false, finishCurves = false, finishFull = false; // +0x909 enable, +0x90A useCurves, +0x908 allTables (all 9 tables, else diagonal)
    float finishBlur = 0, finishAmount = 0;              // +0x900 blur (sum <= 4), +0x904 amount (sum <= 2; drawn x 0.5)
    Matrix mf{};                                         // +0x2640
    // PCFeedbackEffect block (+0x2F74 feedbackEffect, sum 0x51A190 PCFeedbackEffect_Accumulate, draw 0x51A530 cdc::PCFeedbackEffect::EffectDrawable::EffectDrawable): floats keep (<= 1), amount (<= 1), blur (<= 4),
    // zoom x / y (<= 4), angles (+-1), colour, `+0x20` enable
    bool feedback = false;
    float fbKeep = 0, fbAmount = 0, fbBlur = 0, fbZoomX = 0, fbZoomY = 0, fbAngle = 0, fbAngle2 = 0;
    uint32_t fbColour = 0;                               // +0x1C colour bytes R, G, B
    // PCNoiseEffect block (+0x2F60 noiseEffect, sum 0x51B110 PCNoiseEffect_Accumulate, draw 0x51B1D0 cdc::PCNoiseEffect::EffectDrawable::EffectDrawable): colour, alpha (<= 255), cells (<= 255), +0x0C unknownC [U]
    bool noise = false;                                  // +0x10
    uint32_t noiseColour = 0;
    float noiseAlpha = 0, noiseCells = 0;
    // Fog block (+0x2FA4, 0x512D60 ViewFog_AddFogBlock into the view's fog): +0 enable, +4 colour bytes R, G, B, +8 near, +0xC fogFar_C far,
    // +0x10 fogCurve_10 the fog curve (256 bytes: fog amount over the fog coordinate, the attenuation LUT's fog row, R).
    // Its +0x110 heightFogNear / +0x114 heightFogFar / +0x118 heightFogCurve height fog (near, far, curve: LUT G, PS HeightFogParams c54.xy) is not used: no
    // pixel shader of l1_seatop, l2_junglehub, l3_main_bedroom, l4_ballcourt, l7_arctic_sea reads c54.xy.
    bool fog = false;
    uint32_t fogColour = 0;
    float fogNear = 0, fogFar = 0;
    std::array<uint8_t, 256> fogCurve{};
};
// Fog blocks summed as tru.exe 0x512D60 ViewFog_AddFogBlock sums them into the view (+0x224 fogWeight weight, +0x230 fogColour colour, +0x234 fogNear near,
// +0x238 fogFar far, +0x23C fogCurve curve): bytes and curve + round(value x weight) saturating at 255 (0x512B80 Fog_AddScaledColor / 0x512C80 Fog_AddScaledCurve).
struct FogSum {
    float weight = 0, nearZ = 0, farZ = 0;
    std::array<uint8_t, 3> colour{};
    std::array<uint8_t, 256> curve{};
    void add(const FilterResource& r, float w); // no-op unless r.fog
    void add(const FogSum& o);
    // The view's fog (0x514D90 ViewFog_FillRemainingWeight / 0x514680 PCScene_UploadFogConstants): what the weights leave below 1 filled with `set` (the unit's fog set, under
    // water its water set) and the identity curve; far at most set.farZ, far - near >= 1.
    render::Fog resolve(const render::Fog& set) const;
};
FilterResource parseFilterResource(std::span<const uint8_t> data); // data.size() >= 0x31C0
// The filter resource DTP `id` of `drm` (null when absent or too small).
std::shared_ptr<const FilterResource> loadFilterResource(const cdc::Drm& drm, uint32_t id);

// Class 5 screen filter (GenericFXObject +0x34 screenFilterCount / +0x38 screenFilters, 0x28 bytes; command 0xB, creator tru.exe 0x535CC0 FX_StartScreenFilter, per-frame
// weight 0x5469A0 FX_DrawScreenFilter). Times in 30 Hz frames.
// The material a screen filter draws as a full-screen quad (record +0x1C, render::ScreenOverlay), reduced to its pixel program's kind
// (by the material's samplers: no back-buffer copy = Texture; a copy with a normal map = Grade, without = ScanLines), its first colour
// texture, its normal map and MaterialParams c100..c102.
struct FilterMaterial {
    uint32_t id = 0;
    render::ScreenOverlay::Kind kind = render::ScreenOverlay::Kind::Texture;
    uint32_t texture = 0, normal = 0;
    float params[12] = {};
};
std::optional<FilterMaterial> filterMaterial(const cdc::Drm& drm, uint32_t id); // nullopt: no such material section

struct FilterDef {
    bool birth = false;              // +0x01 & 1
    int16_t fadeIn = 0;              // +0x02
    uint32_t rgba = 0;               // +0x04 tint colour (filters without a resource: not drawn)
    uint8_t id = 0;                  // +0x09 (stop commands)
    int16_t fadeOut = 0, hold = -1;  // +0x0A / +0x0C (-1 forever)
    float intensity = 0;             // +0x0E / 128
    float radius = 0;                // +0x10: weight x (1 - d^2 / r^2), 0 = everywhere
    float playerMix = 0;             // +0x12 / 4096: d measured from mix(camera, player, playerMix) to the owner
    float screen = 0;                // +0x18 screen-centre term (sun glares) [not drawn]
    uint32_t other = 0;              // +0x1C material drawn as a full-screen quad (0x546340 FX_DrawFilterSecondEffect); no tint when set
    std::shared_ptr<const FilterMaterial> material; // `other` resolved in the object's DRM (null: none / not there)
    std::shared_ptr<const FilterResource> resource; // +0x14 resourceId DTP id
};

// Effect command (8 bytes at +8 of an event record, tru.exe 0x547B40 FX_RunEffectCommand): u16 type, then 3 u16 arguments. Type 0xD
// (padshock by name, 0x481B50 Padshock_StartByName) is 16 bytes: u16 0xD, u16 player-only, char* name, f32 rate, f32 scale.
struct Command {
    uint16_t type = 0, a1 = 0, a2 = 0, a3 = 0;
    std::string padshock;
    float rate = 1, scale = 1;
};
// Object / animation event record {u16 info, u16 frame, u8 event, ...; command}, 8 + (info >> 12) * 4 bytes
// (tru.exe 0x5BA000 ObjectEvents_RunMatching). info & 3 kind (1 effect callback), & 4 disabled, & 0x3F0 surface-material filter (0 any,
// else the instance material, tru.exe 0x5BBFD0 AnimEvent_RunEffectRecords / instance +0x186 material_186), & 0xC00 variant (matched against 0).
// Sound record payload (info & 3 == 0: tru.exe 0x5B99C0 AnimEvent_PlaySound, == 3: 0x5B2820 AnimEvent_PlayWeightedSound; AUDIO.md §9.7).
struct SoundCall {
    uint8_t kind = 0xFF;       // 0 SoundPlex in the list's DRM (`plex`), 1 SoundPlex DTP `dtp[0]`, 3 weighted pick of dtp[0..2]
    bool follow = false;       // kind 0 flags bit 0: the sound follows its segment [I: 0x582EA0 SoundCall_SetFollow stores it]
    int16_t segment = 0;       // >0 segment, <0 HInfo marker, 0 the instance position (0x5875A0 Sound_GetSegmentPosition)
    cdc::Pointer plex{~0u, 0}; // kind 0
    uint32_t dtp[3] = {};
    uint8_t weight[3] = {};    // kind 3 rand() % sum picks
    // kind 1 (0x5B99C0 AnimEvent_PlaySound -> 0x5953E0 Sound_StartAnimEventSound): u8 volume +6 ± u8 +7 (0..127, /127: sound instance +0x14), f32 semitones +0xC
    // ± +0x10 semitonesVar (clamped ±60: instance +0x18), f32 delay s +0x14 ± +0x18 (clamped >= 0). Each value ± variance per play.
    float volume = 1, volumeVar = 0, semitones = 0, semitonesVar = 0, delay = 0, delayVar = 0;
};
struct Event {
    uint16_t info = 0, frame = 0; // frame: 30 Hz animation frame (anim lists)
    uint8_t event = 0;
    Command cmd;
    SoundCall sound;              // kind 0xFF unless this is a sound record
    bool effect() const { return (info & 3) == 1 && !(info & 4); } // effect callback, not disabled
    bool isSound() const { return sound.kind != 0xFF && !(info & 4); }
    uint8_t material() const { return uint8_t((info & 0x3F0) >> 4); }
    int variant() const { return (info >> 10) & 3; }
    bool matches(uint8_t mat) const { return !(info & 0xC00) && (!material() || material() == mat); }
    // Anim-list record that runs on an instance standing on / hit at `material`.
    bool runsOn(uint8_t mat) const { return effect() && matches(mat); }
    bool soundOn(uint8_t mat) const { return isSound() && matches(mat); }
    // An effect record tru.exe 0x5BBFD0 AnimEvent_RunEffectRecords skips on an instance of material `mat`: event byte 0x2C needs the snow amount
    // (never set, System::runEvents), 0x2D is dry only (not on material 2 / 3, in water: bullet_hit's dust and sparks).
    bool suppressed(uint8_t mat) const { return event == 0x2C || (event == 0x2D && (mat == 2 || mat == 3)); }
    // Kind 2 command 0x60 (tru.exe 0x5B69C0 AnimEvent_RunCameraPadCommand -> 0x593D50): the instance's SoundComponent slot a2 & 0xFF, action a2 >> 8
    // (0 stop = release, 1 start unless it plays, else restart); a1 & 0xFF == 0xFF or slot 0xFF: nothing.
    bool slotSound() const { return (info & 3) == 2 && !(info & 4) && cmd.type == 0x60 && (cmd.a1 & 0xFF) != 0xFF && (cmd.a2 & 0xFF) != 0xFF; }
};

struct ObjectFx {
    struct Marker { int segment = 0; glm::mat4 local{1}; }; // HInfo marker in its segment's frame
    std::vector<ParticleDef> particles;
    std::vector<GlowDef> glows;          // class 2
    std::vector<LightDef> lights;        // class 6
    std::vector<FilterDef> filters;      // class 5
    std::vector<RibbonDef> ribbons;      // class 1
    std::vector<LightningDef> bolts;     // class 3
    std::vector<FadeDef> fades;          // class 7
    struct MapEntry { uint8_t id = 0; int8_t cls = -1; uint8_t index = 0; };
    std::vector<MapEntry> effectMap;     // +0x04 effectMapCount / +0x08 (commands 0x1C / 0x2F look effects up by id)
    std::vector<Event> events;           // object section +4 list
    std::string name;                    // object name (Library::get)
    std::shared_ptr<const cdc::Drm> drm; // the object DRM (sound records' SoundPlex graphs); set by Library::get
    // SoundComponent slots (ObjectBase +0xA8 soundSlotCount n, +0xAC soundSlots {Plex*, i16 segment, i16}[n]; 0x58D6A0): looping object sounds
    // (waterfalls, fires, gears, switches) started / stopped by `slotSound` events.
    struct SoundSlot { cdc::Pointer plex{~0u, 0}; int16_t segment = 0; };
    std::vector<SoundSlot> soundSlots;
    // Animation list (ObjectBase +0x54 animCount / +0x58 animList_58 {i16 anim, i16, u32 event-list DTP, char* name}) -> that clip's
    // event list (DTP rtype 19: u32 header, then records as `events`). Only clips with an event list.
    std::map<std::string, std::vector<Event>> clips;
    std::vector<std::string> animNames; // the whole animation list's names in list order (an index -> `clips`; ParticleDef::birthAnim)
    std::vector<glm::mat4> segments;     // bind frames of model 0's segments, object frame
    std::map<int, Marker> markers;       // HInfo marker id -> marker
    std::vector<uint32_t> textureIds() const; // every texture a drawn particle or glow references (kGlowTexture apart)
    bool usesGlowTexture() const;             // a glow without a texture of its own
    // Object-frame transform of a definition's segment field: >= 0 a segment, -id an HInfo marker (tru.exe 0x46DA20 Instance_GetHInfoMarkerMatrix);
    // unknown ones are the root (as 0x46DA20 Instance_GetHInfoMarkerMatrix's fallback). `bones` = posed segment frames (object frame); empty = bind.
    glm::mat4 frame(int16_t segment, std::span<const glm::mat4> bones = {}) const;
    const std::vector<Event>* clip(const std::string& name) const {
        const auto it = clips.find(name);
        return it == clips.end() ? nullptr : &it->second;
    }
};
// Object section +4 (event list) and +8 (GenericFXObject). nullopt when the DRM has neither.
std::optional<ObjectFx> parseObjectFx(const cdc::Drm& object, std::vector<std::string>* warnings = nullptr);
// Decodes one particle definition from raw bytes (texture list resolved by the caller); for tests.
ParticleDef parseParticleDef(std::span<const uint8_t> def);

// Unit FX point sets (unit data +0x120 fxPointSets_120 count, +0x124 fxPointSets_124 -> 0x70-byte records; EFFECTS.md "FX point sets"): fires, heat
// haze, smoke placed in the level without an object. Each runs an event list (DTP rtype 34: u32 GenericFXObject DTP id,
// then event records) at birth with its two points as segments 1 and 2 (line emitters run between them).
struct PointSet {
    int32_t id = 0;                     // record +0x44
    std::string name;                   // +0x40, e.g. "FXPointSet50069", "fx_heat_haze50001"
    std::shared_ptr<const ObjectFx> fx; // the list's GenericFXObject (bundled in the unit DRM)
    std::vector<Event> events;          // +0x58 list
    std::vector<glm::mat4> segments;    // 0 = the points' mean (0x53F430 FX_StartPointSets), then the +0x64 points (0x50 bytes, matrix first)
    float distance = 0;                 // +0x5C [U: cull distance]
    int32_t owner = 0;                  // Library's instance handle: +0x44 ids repeat across and even within units
};
std::vector<PointSet> parsePointSets(const cdc::Drm& unit, std::vector<std::string>* warnings = nullptr);
// An event list placed without points (DTP: u32 GenericFXObject DTP id, then event records; the unit's under-water
// enter / leave lists): nullopt when the list or its GenericFXObject is not in `unit`.
std::optional<PointSet> parseEffectList(const cdc::Drm& unit, uint32_t listId, std::vector<std::string>* warnings = nullptr);
// A cutscene's effect events: section 0 of pc-w\cinstream\<name>.drm (tru.exe 0x58AA40 loads it with the .mul into MultiplexStream
// +0x79C), records with 12-byte headers (parseEvents) whose commands run on the scene instance `targets[i]` (intro uid; 1 the player,
// as globalaniminfo's id) when the stream passes their frame (variant 0), starts (1) or is released (2). docs/formats/CINEMATICS.md
// "Stream effect events".
struct StreamEvents {
    std::vector<Event> events;
    std::vector<int32_t> targets; // per event
};
StreamEvents parseStreamEvents(const cdc::Drm& cinstream);

enum class Blend : uint8_t { Alpha, Additive, Subtract, Multiply };
Blend blendFor(uint8_t keyBlend); // tru.exe 0x52AE60 FX_BlendModeFromKey: 1 -> mode 4, 2 -> 5, 3 -> 0, 4 -> 6, 5 -> 7, else 5

// The frame windows [a, z) of a clip's records one tick fires (System::runEvents), 30 Hz frames: tru.exe 0x43CC10 AnimLayer_AdvanceAndFireEvents ->
// 0x5B26C0 AnimEvent_FireRecordsInWindow fires the records of frames in [time before, time after) of each advance (times in frames x 0.01) [O]. A clip
// (re)started this tick counts from `start` (its time at the start; a request's lead before frame 0, negative, holds
// none); `sameClip` without `start`: from `prevT`; else a new clip counts from before frame 0 (standing at 0: nothing
// until its first advance). Looping clips (unbounded time) wrap; a window reaching the end takes the last frame.
std::vector<std::pair<float, float>> clipEventSpans(double prevT, double t, double duration, bool sameClip, std::optional<double> start);

class System {
public:
    explicit System(uint32_t seed = 0x3039) : seed_(seed) {}
    // Starts particle definition `def` of `fx` at `world` (object matrix). `owner` groups emitters (intro uid).
    // `bones`: posed segment frames in the object frame (empty = bind pose). Returns false for out-of-range defs.
    bool start(std::shared_ptr<const ObjectFx> fx, int def, const glm::mat4& world, int32_t owner,
               int16_t segment = 0, int16_t segment2 = 0, std::span<const glm::mat4> bones = {});
    // Runs an instance's birth effects: enabled event-0 records of fx->events (tru.exe 0x5BA480 INSTANCE_InitModelBirthEffects -> 0x5BA000 ObjectEvents_RunMatching), slot sounds
    // included; `commands` false: only the slot sounds (instances born before `slotSound` was set).
    int startBirth(const std::shared_ptr<const ObjectFx>& fx, const glm::mat4& world, int32_t owner, bool commands = true);
    // A unit FX point set's birth records (as startBirth) with its points as the segments; `world` = the unit offset.
    int startPointSet(const PointSet& set, const glm::mat4& world, int32_t owner);
    // `birth`: run from the birth list, where glows / lights also need their record's birth bit.
    bool runCommand(const std::shared_ptr<const ObjectFx>& fx, const Command& c, const glm::mat4& world, int32_t owner,
                    std::span<const glm::mat4> bones = {}, bool birth = false);
    // Animation events: the records of `events` (an fx->clips list) at 30 Hz frames in [from, to) that run on
    // `material` (Event::runsOn). Returns the commands that started something. Sound records in the range that run on
    // `material` (Event::soundOn) go to `sound` at their segment's world position.
    int runEvents(const std::shared_ptr<const ObjectFx>& fx, const std::vector<Event>& events, const glm::mat4& world,
                  int32_t owner, uint8_t material, float from, float to, std::span<const glm::mat4> bones = {});
    // The records of `events` of event variant `variant` (info >> 10 & 3, >= 1) at once whatever their frame (tru.exe
    // 0x5B26C0 AnimEvent_FireRecordsInWindow with a variant: no frame window): effects, sounds and slot sounds. 0x43C9C0 AnimInstance_StartClip runs them when an animated
    // instance's clip changes: the new clip's variant 1 ("start"), the clip it leaves variant 2. Rewards' "pickup"
    // lists keep their fade-out there (0x2401).
    int runVariant(const std::shared_ptr<const ObjectFx>& fx, const std::vector<Event>& events, const glm::mat4& world,
                   int32_t owner, int variant, uint8_t material = 0, std::span<const glm::mat4> bones = {});
    // An object list's records of event byte `event` (tru.exe 0x5BA000 ObjectEvents_RunMatching: not disabled, material filter), effects and
    // sounds at once: the weather's splashes (0x2E / 0x2F) and lightning (0x30) on fx->events.
    int runEvent(const std::shared_ptr<const ObjectFx>& fx, uint8_t event, const glm::mat4& world, int32_t owner,
                 uint8_t material = 0);
    // A one-shot instance playing `events` from frame 0 at a fixed `world` as the game ticks (bullet hits, weapon
    // fire: tru.exe births the hit object, whose clip events filter on its material, 0x6B7030 Weapon_SpawnHitObject).
    // `target`: the shot's end, the position of segment -100 (lightning tracers: wp_* `fire` class 3 records) [I].
    void play(std::shared_ptr<const ObjectFx> fx, const std::vector<Event>& events, const glm::mat4& world, int32_t owner,
              uint8_t material, std::optional<glm::vec3> target = std::nullopt);
    // Current pose of an animated owner (Lara, enemies, script objects) for this tick: emitters, attached particles,
    // glows, ribbons and lightning follow its segments. Poses are dropped after tick(); a ribbon whose owner is not tracked
    // stops adding quads (its quads fade on).
    void track(int32_t owner, const glm::mat4& world, std::span<const glm::mat4> bones);
    std::function<void(const ObjectFx&, const Event&, glm::vec3 position, uint8_t material)> sound;
    // Event::slotSound records (anim clips and birth lists): slot, action, owner, the slot segment's world position.
    std::function<void(const ObjectFx&, uint8_t slot, uint8_t action, int32_t owner, glm::vec3 position, uint8_t material)> slotSound;
    std::function<void(int32_t owner)> ownerStopped; // stopOwner: the instance is gone (its slot sounds end)
    // Pad rumble commands 0xD..0x10 (0x547B40 FX_RunEffectCommand): owner and its position (0x10 scales by the distance to it).
    std::function<void(const Command&, int32_t owner, glm::vec3 position)> rumble;
    // The instance a lightning bolt's end sits on (LightningDef::endTargetMode / endTargetUid; 0x537230 FX_StartLightning -> prim +0x7C): its owner id
    // (whose track() pose the end follows from then on, 0x53F8C0 Lightning_Draw), its effects object (the end segment's markers) and its pose now.
    // Unset, or no such instance: the bolt's own owner, as 0x537230 falls back when 0x5B3950 INSTANCE_Find / 0x5BEE10 find nothing.
    struct BoltEndInstance {
        int32_t owner = 0;
        std::shared_ptr<const ObjectFx> fx;
        glm::mat4 world{1};
        std::vector<glm::mat4> bones;
    };
    std::function<std::optional<BoltEndInstance>(int8_t mode, uint16_t uid)> boltEndInstance;
    // The tick's camera view-projection (ou-game sets it before tick; none in tests and tools: no gate). 0x540B80 Fx_UpdateEmitters
    // emits nothing for an owner instance it does not see; ours applies that to the instances particle lists are tied to (System::spawn).
    std::optional<glm::mat4> view;
    bool visuals = true; // false (ou-game --fx off): commands start nothing but instance fades; sequences run for `sound`
    bool cameraUnderwater = false; // tru.exe 0x5EA390 Camera_IsUnderwater (0xAD7DBC g_CameraUnderwater, view +0xEC): gates ParticleDef::water
    // Ours (Enhanced water, camera submerged; ou-game sets the eye's water surface z, else +inf): sprites (particles,
    // glows) above it are built only where the eye sees them through Snell's window, the limits water.frag's restore of
    // the scene above the water uses: the view ray within 48.6 deg of vertical (its refracted ray reaches the air) and
    // within 60 m, faded out over 45..48.6 deg and 50..60 m (windowVisibility). The rest lie behind the surface: tru.exe
    // veils them with its full-screen water pass (0x6D8C20 Water_DrawUnderwaterPass, >= 0.6 of the water colour); Enhanced draws that surface black
    // outside the window (water.frag), and a sprite over it showed as a flat pale disc (l1_seatop: a texture-160 smoke
    // sprite 72 m up, ~190 m away).
    float spritesBelowZ = 1e30f;
    // tru.exe's EnableDepthOfField display setting (setup dialog checkbox 0x40A, only enabled with Enable Fullscreen Effects 0x3F8 on and
    // adapter caps +0x650 bit 3 (0x51EBF0); registry Graphics\EnableDepthOfField -> display settings 0x8A2CB6 -> device manager 0xAD75E4
    // +0x182, beside +0x181 EnableFullscreenEffects; 0x522A10 PCDeviceManager_ResetDevice): 0x516E70 PCColorDOFEffect_Accumulate skips every
    // queued resource's ColorDOF block unless both are on (units' own and water filters, effects' filters, stream grades). Off when the
    // value is absent (0x51CAA0 zeroes it, 0x51E120 PCDisplaySettings_LoadFromRegistry) and in the Wine reference; Wine with it on
    // blurs the Natla room (unit filter 6975) [O]. screenFilter's `direct` span (Enhanced cutscene DOF) is not gated.
    bool colorDofEnabled = false;
    void stopOwner(int32_t owner);  // emitters stop, live particles finish, glows fade out, lights end
    void moveOwner(int32_t owner, const glm::vec3& delta); // its emitters' origins and glows (effects carried by a moving instance)
    bool hasOwner(int32_t owner) const;
    void clear();
    // Instance fade of `owner` (class 7 / command 0x21, instance +0x1B4): 0 drawn .. 1 gone; 0 without one.
    float fade(int32_t owner) const;
    bool fading(int32_t owner) const; // a fade still moving toward its target
    // Owners with a fade > 0 (renderers draw their instances with opacity 1 - fade).
    void fadedOwners(std::vector<std::pair<int32_t, float>>& out) const;
    void tick(const glm::vec3& camera); // one 60 Hz game tick
    // Camera-facing sprites (particles and glows), back to front, batched by texture and blend. With `bubbles` (Enhanced
    // water), the under-water-only bubble particles (ParticleDef::water 1 drawn with bubble textures only,
    // ParticleDef::bubble; EFFECTS.md) go there instead, for the under-water particle pass (render/Water.hpp
    // UwParticlePush); the other under-water-only effects (silt and smoke clouds, flashes, debris, weed) and Original
    // water keep their sprites.
    void build(const render::Camera& camera, float aspect, std::vector<render::FxVertex>& vertices,
               std::vector<render::FxBatch>& batches, std::vector<render::Bubble>* bubbles = nullptr) const;
    // Debug: the next build writes its drawn particles there (as OU_FX_SPRITES), then clears it (ou-game OU_CINE_FX_SPRITES).
    mutable std::string spriteDumpPath;
    // Live effect lights at their current colour / radius.
    struct LiveLight {
        glm::vec3 pos{0}, dir{0}, colour{0}; // colour: rgb x fades, 1 = full
        float radius = 0;
        const scene::Light* dtp = nullptr;   // the record's light DTP (type, cone, falloff, flicker) when it has one
        int32_t owner = 0;
        bool forever = false;                // no duration: a fixture (birth lights of placed objects)
    };
    void lights(std::vector<LiveLight>& out) const; // replaces out's contents
    // The running screen filters at the camera / player, summed as tru.exe's PCColorDOF / PCFinish / PCFeedback /
    // PCNoise accumulators plus the tints. `viewProj` + `visible` (owner point not occluded): screen-centre filters
    // (sun glares, record +0x18 screenCentre); without them those filters are skipped.
    // `extra`: resources added at a weight without a filter record (the unit's default and water filters, 0x5C78A0 Unit_ApplyOwnScreenFilter), queued
    // ahead of the running filters; only the first five non-zero weights of the frame count (0x52C480 ScreenFilter_QueueResource).
    // `fog`: also sums the queued running filters' fog blocks (not the extras') into it.
    // `direct`: resources the device takes outside that queue (0x4547D0 Cinematic_ApplyDofFilter's DOF filter).
    // Filters with a material (record +0x1C) add a quad to out.overlays at their weight without the intensity (0x546340), queue cap or not.
    void screenFilter(const glm::vec3& camera, const glm::vec3& player, render::ScreenFilter& out,
                      const glm::mat4* viewProj = nullptr, const std::function<bool(const glm::vec3&)>& visible = {},
                      std::span<const std::pair<const FilterResource*, float>> extra = {}, FogSum* fog = nullptr,
                      std::span<const std::pair<const FilterResource*, float>> direct = {}) const;
    size_t ribbonCount() const { return ribbons_.size(); }
    size_t faceCount() const { return faces_.size(); }
    size_t boltCount() const { return bolts_.size(); }
    size_t filterCount() const { return filters_.size(); }
    // Command 0x34's weight of the units' own screen filters (tru.exe 0xAE3C94 g_ScreenFilterUnitWeight, read by 0x5C78A0
    // Unit_ApplyOwnScreenFilter): every cutscene's start records set 0, its end records 1 (CINEMATICS.md "Stream effect events").
    float unitFilterWeight() const { return unitFilterWeight_; }
    size_t emitterCount() const { return emitters_.size(); }
    size_t particleCount() const { return particles_.size(); }
    size_t glowCount() const { return glows_.size(); }
    uint64_t checksum() const; // positions + ages, for determinism tests
    // Live effects by owner and object / def (one line each: "owner object kind index count"), for comparing a scene
    // with tru.exe's particle pool (ou-game OU_FX_STATS).
    std::string inventory() const;

private:
    struct Glow {
        std::shared_ptr<const ObjectFx> fx;
        const GlowDef* def = nullptr;
        glm::vec3 pos{0};
        glm::vec3 axisFrom{0}, axis{0};      // facing test (facingMode != 0)
        int32_t owner = 0, age = 0, left = -1; // ticks; left -1 forever
        int32_t fadeOut = -1;                // ticks left of a stop fade (-1 not stopping)
        float scaleW = 1, scaleH = 1, growW = 0, growH = 0, rot = 0, spin = 0;
        int16_t period = 30, segment = 0;
        uint16_t phase = 0, frame = 0;
    };
    struct FxLight {
        std::shared_ptr<const ObjectFx> fx;
        const LightDef* def = nullptr;
        glm::vec3 pos{0}, dir{0, 1, 0};
        int32_t owner = 0, age = 0, life = -1; // ticks, -1 forever
        int32_t fadeOut = -1;
    };
    static void placeGlow(Glow& g, const glm::mat4& world, std::span<const glm::mat4> bones);
    bool startGlow(const std::shared_ptr<const ObjectFx>& fx, int def, const glm::mat4& world, int32_t owner,
                   int16_t segment, std::span<const glm::mat4> bones);
    bool startLight(const std::shared_ptr<const ObjectFx>& fx, int def, const glm::mat4& world, int32_t owner,
                    int16_t segment, std::span<const glm::mat4> bones);
    enum class Stop { Fade, Remove, Unload };
    void stopId(int32_t owner, int id, Stop mode); // id < 0 all
    struct Filter {
        std::shared_ptr<const ObjectFx> fx;
        const FilterDef* def = nullptr;
        glm::vec3 pos{0};
        int32_t owner = 0, age = 0;  // ticks
        int32_t holdEnd = -1;        // ticks; -1 forever (until stopped)
        mutable float hidden = 0;    // screen-centre filters: occlusion fade 0..1 (0x5469A0 FX_DrawScreenFilter prim +0x48, 0.25 / frame)
    };
    bool startFilter(const std::shared_ptr<const ObjectFx>& fx, int def, const glm::mat4& world, int32_t owner,
                     int16_t segment, std::span<const glm::mat4> bones);
    struct Emitter {
        std::shared_ptr<const ObjectFx> fx;
        const ParticleDef* def = nullptr;
        int16_t segment = 0, segment2 = kNoSegment; // resolved (command or def); re-read every tick from a tracked pose
        glm::vec3 origin{0}, origin2{0};
        glm::mat3 velocityFrame{1}, offsetFrame{1}; // def +0x96 velFrameSegment / +0xAA offsetFrameSegment frames (identity when "none")
        glm::mat4 attachFrame{1};                   // world frame of ParticleDef::attachSegment (when set)
        int32_t owner = 0;
        int32_t ticksLeft = -1; // -1 forever
        float accum = 0;
        uint16_t sortGroup = 0; // emitter +0x54 (ParticleDef::sortGroupMode)
        float rateScale = 1; // def +0x164: |origin2 - origin| / +0x164 (0x5386F0 FX_EmitterLineRateScale)
        bool burst = false, stopped = false;
        uint32_t persistent = 0; // mode 2: id + 1 of its particle
        bool gated = false;      // owned by a tied list instance: emits only while that instance is in view
    };
    void place(Emitter& e, const glm::mat4& world, std::span<const glm::mat4> bones) const;
    bool waterShows(const ParticleDef& d) const { return d.water == 1 ? cameraUnderwater : d.water == 2 ? !cameraUnderwater : true; }
    struct Particle {
        const ParticleDef* def = nullptr;
        std::shared_ptr<const ObjectFx> fx; // keeps def alive
        glm::vec3 pos{0}, vel{0}, acc{0};
        float sizes[4] = {};
        int32_t age = 0, life = 1; // ticks
        float rot = 0, spin = 0;   // radians, radians per tick
        uint16_t frame = 0;
        uint32_t id = 0, emitter = 0;
        uint16_t sortGroup = 0; // particle +0x0C = its emitter's +0x54 (0x540B80): draw-sort group
        int32_t owner = 0; // the emitter's (its event lists run as that owner)
        int32_t attached = 0; // owner id of the list instance tied to it (0x537E90 mode 2: particle +0x2C & 2, +0xF4), 0 none
        bool animationInstance = false; // that instance plays the def's birth animation (no event list, ParticleDef::birthAnim)
        // Lives in its owner's segment (ParticleDef::attachSegment, particle +0x2C & 0x1008000): pos = attachFrame x attachLocal, the frame
        // re-read from the owner's tracked pose every tick (0x54C952); velocity and acceleration move attachLocal.
        int16_t attachSegment = kNoSegment;
        glm::vec3 attachLocal{0};
        glm::mat4 attachFrame{1};
    };
    struct Sequence {
        std::shared_ptr<const ObjectFx> fx;
        const std::vector<Event>* events = nullptr; // inside *fx
        glm::mat4 world{1};
        int32_t owner = 0, age = 0; // ticks
        uint8_t material = 0;
        std::optional<glm::vec3> target;
    };
    struct Pose { glm::mat4 world{1}; std::vector<glm::mat4> bones; };
    // World frame of `segment` of `fx` on a tracked owner, else at `world` / `bones` (segment -100: target_).
    glm::mat4 segmentFrame(const ObjectFx& fx, int16_t segment, const glm::mat4& world, std::span<const glm::mat4> bones) const;
    struct Ribbon {
        std::shared_ptr<const ObjectFx> fx;
        const RibbonDef* def = nullptr;
        int32_t owner = 0, age = 0, left = -1; // ticks; left -1 until the owner goes
        int16_t segment = 0, segment2 = 0;
        bool havePrev = false;
        glm::vec3 prev[2]{};
        float prevFade = 0;                   // fade of the last quad's newer edge (0 opaque .. 1 clear)
    };
    struct Face { // one ribbon quad (0x52DBC0 Ribbon_AddFaceQuad: a type-3 particle with 4 corners)
        std::shared_ptr<const ObjectFx> fx;
        const RibbonDef* def = nullptr;
        glm::vec3 p[4]{};                     // old a, old b, new b, new a
        float fadeOld = 0, fadeNew = 0, step = 0; // fades of both edges, + step per tick
        int32_t age = 0, life = 1;
    };
    struct Bolt {
        std::shared_ptr<const ObjectFx> fx;
        const LightningDef* def = nullptr;
        int32_t owner = 0, age = 0, left = 1, fadeOut = -1;
        int16_t segment = 0, segment2 = 0;
        glm::vec3 a{0}, b{0}, jitterA{0}, jitterB{0};
        uint32_t id = 0;
        std::optional<int32_t> endOwner;       // the end's instance (BoltEndInstance::owner); none: the bolt's owner
        std::shared_ptr<const ObjectFx> endFx; // its effects object (segment2's markers)
    };
    bool startRibbon(const std::shared_ptr<const ObjectFx>& fx, int def, int32_t owner, int16_t s1, int16_t s2);
    bool startBolt(const std::shared_ptr<const ObjectFx>& fx, int def, const glm::mat4& world, int32_t owner, int16_t s1,
                   int16_t s2, std::span<const glm::mat4> bones);
    uint32_t rand15(); // tru.exe LCG 0x41C64E6D / 0x3039, bits 16..30
    float rand01() { return float(rand15()) / 32768.0f; }
    float randSigned() { return float(int(rand15() & 0x1FFF) - 0xFFF) / 4096.0f; }
    void spawn(Emitter& e, const glm::vec3& camera);
    void startParticleList(Particle& p, const std::vector<Event>& events, int attach);
    // What a particle's birth / death instance runs (0x537E90 Fx_SpawnEmitterInstance): its event list, else (list id 0) the clip events of
    // the def's animation (ParticleDef::birthAnim / deathAnim) on its object; null when that clip has none.
    static const std::vector<Event>* particleList(const ObjectFx& fx, const ParticleDef& d, bool birth);
    uint32_t seed_;
    uint32_t nextId_ = 1;
    uint16_t nextSortGroup_ = 1;                            // 0x8A37F0, skips 0 on wrap (0x543F70)
    std::unordered_map<int32_t, uint16_t> ownerSortGroup_; // owner -> its group (instance +0x1C8, mode 1)
    std::vector<Emitter> emitters_;
    std::vector<Particle> particles_;
    std::vector<Sequence> sequences_;
    // Particle event lists due this tick (ParticleDef::birthEvents / deathEvents), started after the emitter and particle passes.
    struct ParticleEvents { std::shared_ptr<const ObjectFx> fx; const std::vector<Event>* events = nullptr; glm::vec3 pos{0}; int32_t owner = 0; };
    std::vector<ParticleEvents> particleEvents_;
    std::vector<Glow> glows_;
    std::vector<FxLight> lights_;
    std::vector<Filter> filters_;
    std::vector<Ribbon> ribbons_;
    std::vector<Face> faces_;
    std::vector<Bolt> bolts_;
    std::unordered_map<int32_t, Pose> poses_;
    struct Fade { float value = 0, target = 0, step = 0; }; // instance +0x1B4 / +0x1B8 fadeTarget / +0x1BC fadeRate (step per 30 Hz frame)
    std::unordered_map<int32_t, Fade> fades_;
    void setFade(int32_t owner, float from, float to, int frames); // from < 0: from the current value (0x52C890 INSTANCE_SetFadeOverFrames)
    std::optional<glm::vec3> target_; // segment -100 while a sequence with a target runs its events
    float unitFilterWeight_ = 1; // command 0x34
};

// Object DRM effects by object name, loaded once, with the decoded textures their particles use.
class Library {
public:
    explicit Library(const cdc::BigfileSet& bigfile) : bigfile_(bigfile) {}
    // nullptr when pc-w\<name>.drm is missing or has neither an event list nor a GenericFXObject.
    std::shared_ptr<const ObjectFx> get(const std::string& objectName, std::vector<std::string>* warnings = nullptr);
    // ObjectBase oflags (0 before get()); birth effects are skipped for bit 0x01000000 (tru.exe 0x5BA480 INSTANCE_InitModelBirthEffects).
    uint32_t flags(const std::string& objectName) const;
    // u16 at `off` of the object data block (ObjectBase +0xC8), 0 when absent (loads the object like get()).
    uint16_t dataU16(const std::string& objectName, uint32_t off);
    // The weather data block of a weather object (fx::parseWeatherDef on the +0xC8 block) with its sheet textures
    // loaded; null when the object or its block is missing.
    const WeatherDef* weather(const std::string& objectName, std::vector<std::string>* warnings = nullptr);
    // A unit's FX point sets (parsed once per unit name) with their textures loaded from the unit DRM.
    const std::vector<PointSet>& pointSets(const cdc::Drm& unit, const std::string& unitName,
                                           std::vector<std::string>* warnings = nullptr);
    // A unit's event list placed without points (parseEffectList), parsed once with its textures; null when absent.
    const PointSet* effectList(const cdc::Drm& unit, const std::string& unitName, uint32_t listId,
                               std::vector<std::string>* warnings = nullptr);
    const std::vector<scene::TextureData>& textures() const { return textures_; }
    // Adds a texture the effects draw that no DRM holds (fx::precipTextures); ignored when the id is already present.
    void addTexture(scene::TextureData t) {
        if (textureIds_.insert(t.id).second) textures_.push_back(std::move(t));
    }

private:
    struct Entry { std::shared_ptr<const ObjectFx> fx; uint32_t flags = 0; std::vector<uint8_t> data; std::optional<WeatherDef> weather; bool weatherRead = false; };
    void loadTextures(const cdc::Drm& drm, const std::string& name, const std::vector<uint32_t>& ids,
                      std::vector<std::string>* warnings);
    const cdc::BigfileSet& bigfile_;
    std::map<std::string, Entry> objects_;
    std::map<std::string, std::vector<PointSet>> pointSets_;
    int32_t nextPointOwner_ = 0x40000000; // separate from intro ids and particle instances (0x60000000)
    std::map<std::pair<std::string, uint32_t>, std::optional<PointSet>> lists_;
    std::vector<scene::TextureData> textures_;
    std::set<uint32_t> textureIds_;
};
inline constexpr uint32_t kObjectNoBirthEffects = 0x01000000;

} // namespace ou::fx
