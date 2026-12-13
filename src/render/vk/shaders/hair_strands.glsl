// Strand hair drawing: what hair_strands.vert and the hair fragment shaders share (VkHair.cpp draws; docs/RENDERING.md
// "Strand hair"). OpenUnderworld code (no TressFX source): camera-facing ribbons pulled from hair_follow.comp's render
// buffer, at least `viewport.z` pixels wide; a ribbon widened to that minimum, and the strand tip, keep their real
// coverage by a stable dither (no frame index: FSR / TAA accumulate the jittered samples into the coverage).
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
    ivec4 counts;    // pointsPerStrand, strands drawn, shadow LOD stride, -
} hd;

// 0..1 threshold of a fragment: interleaved gradient noise of the pixel, decorrelated per strand.
float hairDither(vec2 fragCoord, uint strand)
{
    uint h = strand * 747796405u + 2891336453u;
    h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
    vec2 o = vec2(float(h & 0xffffu), float(h >> 16u)) * (1.0 / 65536.0) * 64.0;
    return fract(52.9829189 * fract(dot(fragCoord + o, vec2(0.06711056, 0.00583715))));
}

// Coverage of a fragment: the ribbon's real width over its drawn width, fading over the last 15 % to the tip.
float hairCoverage(float coverage, float t01) { return coverage * clamp((1.0 - t01) / 0.15, 0.0, 1.0); }
#endif
