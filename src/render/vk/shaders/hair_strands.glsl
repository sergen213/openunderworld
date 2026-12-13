// Strand hair drawing: what hair_strands.vert and the hair fragment shaders share (VkHair.cpp draws; docs/RENDERING.md
// "Strand hair"). OpenUnderworld code (no TressFX source): camera-facing ribbons pulled from hair_follow.comp's render
// buffer, at least `viewport.z` pixels wide; a ribbon widened to that minimum, and the strand tip, keep their real
// coverage as the fraction of such strands drawn (hairDither: one threshold per strand, nothing per pixel or frame).
//
// Draw set 0: 0 renderPos (this frame), 1 renderTangent, 2 renderPos of the previous drawn frame (motion; this frame's
// when it has none), 3 HairDrawUniforms. Push constants: HairDrawPush (96 bytes).
#ifndef OU_HAIR_STRANDS_GLSL
#define OU_HAIR_STRANDS_GLSL

// eye.xyz camera position (main / prepass: specular), eye.w mode; viewport = target width, height (pixels), minimum
// ribbon width (pixels), -.
layout(push_constant) uniform HairDrawPush { mat4 viewProj; vec4 eye; vec4 viewport; } pc;
const float kHairModeColor = 0.0;   // main pass / planar reflection / depth pre-pass
const float kHairModeShadow = 1.0;  // sun cascade or PSSM split tile
const float kHairModeLinear = 2.0;  // PSSM spot tile: z stores the linear depth (shadow.vert lighting 2)
const float kHairModeMotion = 3.0;  // FSR motion vectors

layout(std140, set = 0, binding = 3) uniform HairDrawBlock {
    mat4 current;    // unjittered view-projection of this frame (motion)
    mat4 previous;   // unjittered view-projection of the previous frame (motion)
    vec4 colorRoot;  // hair::Material: rgb baseColorSrgb, w melanin (< 0: colour mode)
    vec4 colorTip;   // redness, rootDarken, tipLighten, wetDarken
    vec4 shape;      // thicknessRoot, thicknessTip (units), thickness setting, roughnessR
    vec4 shade;      // cuticle shift (radians), wetness 0..1, -, -
    ivec4 counts;    // pointsPerStrand, strands (all; the LOD draws a prefix, push viewport.w), -, -
    vec4 light[9];   // colour pass: Lara's original hair light (vkhair::View::light), display-encoded: [0] sun colour c212,
                     // w 1 on / 0 off / < 0 none (generic light); [1] her light slots' summed colour at the head, w the SH
                     // clamp; [2..8] IrradianceState c70-c76 + g_Ambient c15 (Base) + the slot lights as SH lobes
} hd;

// 0..1 coverage threshold of a fragment: one value per strand (a hash of its id), so a strand thinner than the minimum
// ribbon is drawn whole or not at all (the fraction drawn is its coverage) and a narrowing / fading strand ends at one
// place. Nothing depends on the pixel: moving or sub-pixel strands do not sparkle with or without TAA / FSR (a per-pixel
// noise flipped as strands crossed pixels), and the shadow, pre-pass and main passes cut the same strands.
float hairDither(vec2 fragCoord, uint strand)
{
    uint h = strand * 747796405u + 2891336453u;
    h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
    return float((h ^ (h >> 16u)) & 0xffffu) * (1.0 / 65536.0);
}

// Coverage of a fragment: the ribbon's real width over its drawn width, fading over the last 15 % to the tip.
float hairCoverage(float coverage, float t01) { return coverage * clamp((1.0 - t01) / 0.15, 0.0, 1.0); }

// HairOit hook: hair_transparency blended (docs/hair/OIT.md). The ribbon is drawn 0.5 px wider each side, as the soft
// pass (hair_strands.vert), and a fragment's alpha is its real coverage, no dither: the strand's width over the drawn
// width, the tip fade and the box-filtered edge. Mode 5 draws the fragments of alpha 1 opaque (the core: depth, pre-pass),
// mode 6 the others into the order-independent buffers (hair_oit_accum), mode 7 their FSR motion vectors.
const float kHairModeCore = 5.0, kHairModeFringe = 6.0, kHairModeMotionBlended = 7.0; // HairOit hook
const float kHairCoreAlpha = 0.999; // HairOit hook
// HairOit hook: a fringe fragment's blend weight falls by e every this many units behind the pixel's nearest fringe
// fragment (hair_oit_depth), so the front layers dominate as they would sorted; below 1/256 a fragment adds only its
// transmittance, unshaded (docs/hair/OIT.md "Weights").
const float kHairOitDepthScale = 0.75;
float hairBlendAlpha(float coverage, float t01, float across, float halfPx) // HairOit hook
{
    return hairCoverage(coverage, t01) * clamp(halfPx - abs(across) * halfPx, 0.0, 1.0);
}
#endif
