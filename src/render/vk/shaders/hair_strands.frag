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
layout(location = 0) out vec4 oColor;
#include "sun.glsl"

#include "hair_shading.glsl"

void main()
{
    if (hairCoverage(vCoverage, vT) <= hairDither(gl_FragCoord.xy, vStrand)) discard;
    vec3 T = normalize(vTangent);
    vec3 V = normalize(pc.eye.xyz - vWorld);
    // Marschner hair (hair_shading.glsl; linear light): the scene's white sun 0.55 n.l and ambient 0.45 (scene.frag),
    // the sun shadowed by the cascades, the ambient by the AO; display-encoded out like the scene's colours.
    float rnd = fract(float(vStrand) * 0.61803398875);
    HairShadingParams p = ouHairParamsFromMaterial(hd.colorRoot.rgb, hd.colorRoot.w, hd.colorTip.x, hd.colorTip.y, hd.colorTip.z,
                                                   hd.shape.w, hd.shade.x, hd.colorTip.w, vT, hd.shade.y, rnd);
    float vis = ouShadow.sun.w > 0.5 ? ouShadowMapVisibility(vWorld) : 1.0;
    // HairRt: the strands in front toward the sun (deep opacity shadow; 1 without it, the strands then in the cascades).
    float self = ouShadow.sun.w > 0.5 ? ouHairDeepT(vWorld, 0.5) : 1.0;
    vec3 sun = 3.14159265 * ouHairSrgbToLinear(vec3(0.55));
    vec3 lin = vis * ouHairShade(T, V, normalize(ouShadow.sun.xyz), sun, p, self) +
               ouHairAmbient(T, V, ouHairSrgbToLinear(vec3(0.45)), p, ouAo());
    oColor = vec4(ouHairLinearToSrgb(lin), 1.0);
}
