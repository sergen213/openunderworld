#version 460
// Strand hair in the depth pre-pass: the same coverage as hair_strands.frag (identical depth) and the octahedral world
// normal the AO / GI passes read (prepass.frag's target). OpenUnderworld code.
#define OU_SHADOW_SET 1
#include "hair_strands.glsl"

layout(location = 0) in vec3 vWorld;
layout(location = 1) in vec3 vTangent;
layout(location = 2) in vec3 vSide;
layout(location = 3) in float vAcross;
layout(location = 4) in float vT;
layout(location = 5) in float vCoverage;
layout(location = 6) flat in uint vStrand;
layout(location = 9) in float vHalfPx; // HairOit hook
layout(location = 0) out vec2 oNormal;
#include "sun.glsl"

void main()
{
    if (pc.eye.w == kHairModeCore ? hairBlendAlpha(vCoverage, vT, vAcross, vHalfPx) < kHairCoreAlpha // HairOit hook: blended: the core only
                                  : hairCoverage(vCoverage, vT) <= hairDither(gl_FragCoord.xy, vStrand)) discard;
    vec3 T = normalize(vTangent);
    vec3 n = cross(vSide, T);
    n = dot(n, pc.eye.xyz - vWorld) < 0.0 ? -n : n;
    oNormal = ouOctEncode(normalize(n * sqrt(max(1.0 - vAcross * vAcross, 0.0)) + vSide * vAcross));
}
