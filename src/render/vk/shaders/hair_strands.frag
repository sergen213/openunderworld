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

// shortcut: placeholder Kajiya-Kay strand lighting until HairShade's hair_shading.glsl (ouHairShade) replaces this
// function with its include. T unit tangent, N unit normal (round across the ribbon), L unit toward the sun, V unit
// toward the eye; base = albedo; vis = sun visibility; ao = ambient visibility.
vec3 hairShadePlaceholder(vec3 T, vec3 N, vec3 L, vec3 V, vec3 base, float vis, float ao)
{
    float tl = dot(T, L);
    float diffuse = sqrt(max(1.0 - tl * tl, 0.0)) * clamp(0.5 + 0.5 * dot(N, L), 0.0, 1.0);
    vec3 Ts = normalize(T + hd.shade.x * N); // cuticle tilt shifts the primary highlight along the strand
    vec3 H = normalize(L + V);
    float th = dot(Ts, H);
    float exponent = mix(256.0, 16.0, clamp(hd.shape.w, 0.0, 1.0));
    float spec = pow(sqrt(max(1.0 - th * th, 0.0)), exponent) * step(0.0, dot(N, L));
    // 2.2: the cards' texture is ~2.2x the groom's base colour under the same sun / ambient split (scene.frag's 0.45 / 0.55).
    return 2.2 * base * (0.45 * ao + 0.55 * diffuse * vis) + 0.25 * spec * vis * mix(vec3(1.0), base, 0.5);
}

void main()
{
    if (hairCoverage(vCoverage, vT) <= hairDither(gl_FragCoord.xy, vStrand)) discard;
    vec3 T = normalize(vTangent);
    vec3 V = normalize(pc.eye.xyz - vWorld);
    vec3 n = cross(vSide, T);
    n = dot(n, V) < 0.0 ? -n : n;
    vec3 N = normalize(n * sqrt(max(1.0 - vAcross * vAcross, 0.0)) + vSide * vAcross);
    // Root darkening to tip lightening, a little per-strand variation.
    float var = 0.9 + 0.2 * fract(float(vStrand) * 0.61803398875);
    vec3 base = mix(hd.colorRoot.rgb * (1.0 - hd.colorRoot.w), hd.colorTip.rgb, smoothstep(0.0, 0.6, vT)) * var;
    base *= 1.0 - hd.colorTip.w; // wet hair is darker
    float vis = ouShadow.sun.w > 0.5 ? ouShadowMapVisibility(vWorld) : 1.0;
    oColor = vec4(hairShadePlaceholder(T, N, ouShadow.sun.xyz, V, base, vis, ouAo()), 1.0);
}
