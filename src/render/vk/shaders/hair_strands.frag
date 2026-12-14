#version 460
// Strand hair colour (main pass, planar reflection): opaque coverage (hair_strands.glsl dither) writing depth, lit by the
// sun with the scene's cascaded shadow map and screen-space AO (sun.glsl, the frame's shadow set 1). OpenUnderworld code.
#define OU_SHADOW_SET 1
#include "hair_strands.glsl"

layout(location = 0) in vec3 vWorld;
layout(location = 1) in vec3 vTangent;
layout(location = 2) in vec3 vSide;
layout(location = 3) in float vAcross;
layout(location = 4) in float vT;
layout(location = 5) in float vCoverage;
layout(location = 6) flat in uint vStrand;
layout(location = 9) in float vHalfPx;
layout(location = 0) out vec4 oColor;
#ifdef OU_HAIR_OIT // HairOit hook: compiled again as hair_oit_accum (blended fringe; docs/hair/OIT.md)
layout(location = 1) out float oReveal; // HairOit hook
layout(set = 2, binding = 0) uniform sampler2D uOitNearest; // HairOit hook: the pixel's nearest fringe distance (hair_oit_depth)
#endif // HairOit hook
#include "sun.glsl"

#include "hair_shading.glsl"

const float kKeySheen = 0.9;

void main()
{
    // Opaque core (mode 0): the strands the per-strand dither draws, at least 1 px wide, cut where the tip coverage
    // falls under their threshold; writes depth. Soft pass (mode 4, after the core, blended, no depth writes): the same
    // strands 0.5 px wider each side, adding only what the core lacks as alpha: the pixels along its edges by their
    // coverage (box filter), and past the core's cut the rest of the tip fading to 0, so neither the 1 px edges nor the
    // tips show as stair-step pixel blocks (without TAA / FSR).
    float thr = hairDither(gl_FragCoord.xy, vStrand), alpha = 1.0;
    if (pc.eye.w == 4.0) {
        if (vCoverage <= thr) discard; // a strand the dither does not draw
        float tip = clamp(hairCoverage(vCoverage, vT) / max(thr, 1e-3), 0.0, 1.0); // 1 at the core's cut, 0 at the tip
        float edge = clamp(vHalfPx - abs(vAcross) * vHalfPx, 0.0, 1.0);          // core half + 0.5 - distance
        alpha = tip * edge;
        if (alpha >= 0.999 || alpha < 1.0 / 255.0) discard; // the core drew it / nothing to add
    } else if (pc.eye.w >= kHairModeCore) { // HairOit hook: blended core (5: alpha 1) / fringe (6: the rest)
        alpha = hairBlendAlpha(vCoverage, vT, vAcross, vHalfPx); // HairOit hook
        if (pc.eye.w == kHairModeCore ? alpha < kHairCoreAlpha : alpha >= kHairCoreAlpha || alpha < 1.0 / 255.0) discard; // HairOit hook
    } else if (hairCoverage(vCoverage, vT) <= thr) discard;
#ifdef OU_HAIR_OIT // HairOit hook: weight from the distance behind the pixel's nearest fringe fragment; too far behind to show: transmittance only, no shading
    float behind = 1.0 / gl_FragCoord.w - texelFetch(uOitNearest, ivec2(gl_FragCoord.xy), 0).r; // HairOit hook: units
    float w = exp(-max(behind, 0.0) / kHairOitDepthScale); // HairOit hook
    if (w < 1.0 / 256.0) { oColor = vec4(0.0), oReveal = alpha; return; } // HairOit hook
#endif // HairOit hook
    vec3 T = normalize(vTangent);
    vec3 V = normalize(pc.eye.xyz - vWorld);
    // Marschner hair (hair_shading.glsl; linear light) under the light Lara's original hair gets (PS lib 56, hd.light):
    // sun colour c212 x n.l and g_Ambient c15 + IrradianceState(n) (the light slots folded in by VkRenderer), display-encoded irradiances the game multiplies its
    // texture colour by, so linearised here (the material's albedo is that texture colour). n = the fibre normal at this
    // point across the ribbon (as hair_prepass.frag). Without them (generic path) scene.frag's white sun 0.55 and
    // ambient 0.45. The sun is shadowed by the cascades; the ambient takes no screen-space AO: the strands' own pre-pass
    // depth dominated it (the volume went black in its gaps) and the original cards, drawn after the pre-pass, never got
    // it either. Display-encoded out like the scene.
    // Follow layers share a guide. Vary the pigment and cuticle by lock, not by
    // screen pixel: fine independent strand jitter alone averages to a flat sheet.
    uint guide = vStrand % uint(hd.counts.w);
    float lock = 2.0 * fract(float(guide) * 0.754877666) - 1.0;
    float rnd = fract(float(vStrand) * 0.61803398875);
    vec3 pigment = hd.colorRoot.rgb * (1.0 + 0.16 * lock);
    float roughness = hd.shape.w * (0.79 - 0.12 * lock);
    float shift = hd.shade.x + 0.035 * lock + 0.025 * (rnd - 0.5);
    HairShadingParams p = ouHairStrandParams(ouHairParamsFromMaterial(pigment, hd.colorRoot.w, hd.colorTip.x, hd.colorTip.y,
                                                                      hd.colorTip.z, roughness, shift, hd.colorTip.w, vT, hd.shade.y, rnd));
    float vis = ouShadow.sun.w > 0.5 ? ouShadowMapVisibility(vWorld) : 1.0;
    // HairRt: the strands in front toward the sun (deep opacity shadow; 1 without it, the strands then in the cascades).
    float self = ouShadow.sun.w > 0.5 ? ouHairDeepT(vWorld, 0.5) : 1.0;
    vec3 sunE = vec3(0.55), ambE = vec3(0.45), keyE = vec3(0.0), keyL = vec3(0.0, 0.0, 1.0);
    if (hd.light[0].w >= 0.0) {
        // The local lights' highlight: the original adds a white pow(R.V, 1) x light x its strand mask per light; the
        // folded state keeps one key direction, its first SH band (a light E along l adds E l / 2 there), whose white R
        // lobe the strands add (TT / TRT and the body response are in the state already; with them the probe's sky
        // gradient lit the yacht ponytail pink). Colour: the slot lights' sum, weakened when they cancel in the band
        // (lights all round); probes get no highlight, as in the game. Unshadowed. Added in display space, as the game
        // adds its highlight: added linearly it lifted the dark blue channel most and greyed the hair (yacht deck).
        // kKeySheen: the cards' pow(R.V, 1) highlight is broader than the cuticle lobe but masked to ~15 % of the card by
        // the strand texture; fitted to the yacht deck (where the slot light dominates: 0.07 -> 0.11 Y with x1.5) and
        // the cutscene / bedroom crops (MARSCHNER_SHADING.md "Calibration").
        vec3 l1 = 0.3 * hd.light[3].xyz + 0.6 * hd.light[5].xyz + 0.1 * hd.light[7].xyz;
        float sum = dot(hd.light[1].rgb, vec3(0.3, 0.6, 0.1));
        if (dot(l1, l1) > 1e-8 && sum > 1e-4) {
            keyL = normalize(l1);
            keyE = hd.light[1].rgb * min(2.0 * length(l1) / sum, 1.0);
        }
        vec3 n = cross(vSide, T);
        n = dot(n, V) < 0.0 ? -n : n;
        n = normalize(n * sqrt(max(1.0 - vAcross * vAcross, 0.0)) + vSide * vAcross);
        sunE = hd.light[0].w > 0.5 ? hd.light[0].rgb : vec3(0.0);
        ambE = ouHairIrradianceSH(n, hd.light[2], hd.light[3], hd.light[4], hd.light[5], hd.light[6], hd.light[7], hd.light[8],
                                  hd.light[1].w);
    }
    vec3 lin = vis * ouHairShade(T, V, normalize(ouShadow.sun.xyz), 3.14159265 * ouHairDisplayToLinear(sunE), p, self) +
               ouHairAmbient(T, V, ouHairDisplayToLinear(ambE), p, 1.0);
    oColor = vec4(ouHairLinearToDisplay(lin) + kKeySheen * 3.14159265 * keyE * ouHairSingleR(T, V, keyL, p), alpha);
#ifdef OU_HAIR_OIT // HairOit hook: weighted blended sums (premultiplied) and transmittance
    oColor = vec4(oColor.rgb * alpha * w, alpha * w); // HairOit hook
    oReveal = alpha; // HairOit hook
#endif // HairOit hook
}
