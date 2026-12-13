// Strand hair blended transparency, composite (docs/hair/OIT.md; VkHair.cpp drawMain): hair_oit_composite.frag (1 sample)
// and hair_oit_composite_ms.frag (OU_HAIR_OIT_MS, multisampled targets) resolve the fringe's weighted blended sums
// (hair_oit_accum = hair_strands.frag -DOU_HAIR_OIT) over the scene, drawn as post.vert's fullscreen triangle scissored to
// the hair. OpenUnderworld code (weighted blended OIT after McGuire & Bavoil 2013, with the strands' opaque core drawn
// first and in the depth).
//
// Set 0: 0 accum (rgb sum of colour x alpha x weight, a sum of alpha x weight), 1 reveal (product of 1 - alpha), both at
// the scene's samples, 2 nearest (single sample: the nearest fringe fragment's clip w, hair_oit_depth.frag). Push: p.x
// samples, p.y mode 0 colour (blend ONE, SRC_ALPHA: the hair over the scene) / 1 depth (writes the nearest fringe depth
// where the fringe covers half the pixel or more: water, fog and the motion pass see it); z.xy depth = z.x + z.y / w.
#ifndef OU_HAIR_OIT_GLSL
#define OU_HAIR_OIT_GLSL

#ifdef OU_HAIR_OIT_MS
layout(set = 0, binding = 0) uniform sampler2DMS uAccum;
layout(set = 0, binding = 1) uniform sampler2DMS uReveal;
#define OIT_FETCH(t, c, s) texelFetch(t, c, s)
#else
layout(set = 0, binding = 0) uniform sampler2D uAccum;
layout(set = 0, binding = 1) uniform sampler2D uReveal;
#define OIT_FETCH(t, c, s) texelFetch(t, c, 0)
#endif
layout(set = 0, binding = 2) uniform sampler2D uNearest;
layout(push_constant) uniform HairOitPush { ivec4 p; vec4 z; } pc;

layout(location = 0) out vec4 oColor;

void main()
{
    ivec2 c = ivec2(gl_FragCoord.xy);
    int n = max(pc.p.x, 1);
    vec4 acc = vec4(0.0);
    float reveal = 0.0;
    for (int s = 0; s < n; ++s) { // the pixel's samples averaged: the composite colours every sample alike
        acc += OIT_FETCH(uAccum, c, s);
        reveal += OIT_FETCH(uReveal, c, s).r;
    }
    acc /= float(n), reveal /= float(n);
    if (reveal > 0.998 || acc.a <= 0.0) discard; // no fringe here
    if (pc.p.y == 1) {
        if (reveal > 0.5) discard;
        gl_FragDepth = clamp(pc.z.x + pc.z.y / texelFetch(uNearest, c, 0).r, 0.0, 1.0);
        oColor = vec4(0.0); // masked off
        return;
    }
    // Average fringe colour (premultiplied sums over their weights) times its total opacity; the scene keeps reveal.
    oColor = vec4(acc.rgb / acc.a * (1.0 - reveal), reveal);
}
#endif
