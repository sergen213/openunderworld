#version 460
// Strand hair ribbons by vertex pulling (hair_strands.glsl): no vertex buffers; vertex 6 * (strand * (pps - 1) + segment)
// + corner of a non-indexed triangle list. Each segment is a quad between its two render points, widened along
// tangent x view ray. The view ray comes from the projection rows (r0 - ndc.x r3) x (r1 - ndc.y r3), so the same code
// faces the camera, the sun's orthographic cascades and the perspective spot tiles. OpenUnderworld code.
#include "hair_strands.glsl"

layout(std430, set = 0, binding = 0) readonly buffer RenderPos { vec4 renderPos[]; };
layout(std430, set = 0, binding = 1) readonly buffer RenderTangent { vec4 renderTangent[]; };
layout(std430, set = 0, binding = 2) readonly buffer PrevRenderPos { vec4 prevRenderPos[]; };

layout(location = 0) out vec3 vWorld;
layout(location = 1) out vec3 vTangent;
layout(location = 2) out vec3 vSide;
layout(location = 3) out float vAcross;  // -1 .. 1 across the ribbon
layout(location = 4) out float vT;       // 0 root .. 1 tip
layout(location = 5) out float vCoverage;
layout(location = 6) flat out uint vStrand;
layout(location = 7) out vec4 vCurrent;  // motion: this frame / previous frame clip position (unjittered)
layout(location = 8) out vec4 vPrevious;
layout(location = 9) out float vHalfPx;  // soft pass: drawn half width in pixels (the core's + 0.5)

// Soft pass (hair_strands.frag): the drawn strands again, 0.5 px wider each side, blended over the opaque core.
const float kHairModeSoft = 4.0;

const uint kEnd[6] = uint[](0u, 0u, 1u, 1u, 0u, 1u);
const float kAcross[6] = float[](-1.0, 1.0, -1.0, -1.0, 1.0, 1.0);

void main()
{
    uint pps = uint(hd.counts.x);
    uint segs = pps - 1u;
    uint quad = uint(gl_VertexIndex) / 6u, corner = uint(gl_VertexIndex) % 6u;
    uint strand = quad / segs;
    bool shadow = pc.eye.w == 1.0 || pc.eye.w == 2.0; // modes 1 / 2: the shadow LOD draws every counts.z-th strand
    uint stride = shadow ? uint(max(hd.counts.z, 1)) : 1u;
    strand = min(strand * stride, uint(hd.counts.y) - 1u);
    uint i = quad % segs + kEnd[corner];
    uint v = strand * pps + i;
    vec3 p = renderPos[v].xyz;
    vec3 t = renderTangent[v].xyz;
    float s = float(i) / float(segs);

    vec4 c = pc.viewProj * vec4(p, 1.0);
    vec2 ndc = c.xy / c.w;
    vec3 r0 = vec3(pc.viewProj[0][0], pc.viewProj[1][0], pc.viewProj[2][0]);
    vec3 r1 = vec3(pc.viewProj[0][1], pc.viewProj[1][1], pc.viewProj[2][1]);
    vec3 r3 = vec3(pc.viewProj[0][3], pc.viewProj[1][3], pc.viewProj[2][3]);
    vec3 ray = cross(r0 - ndc.x * r3, r1 - ndc.y * r3);
    vec3 side = cross(t, ray);
    float sl = length(side);
    side = sl > 1e-12 ? side / sl : normalize(cross(t, abs(t.z) < 0.9 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0)));

    // Half width in units, widened to half the minimum pixel width (the dither keeps the real coverage).
    float hw = 0.5 * mix(hd.shape.x, hd.shape.y, s) * hd.shape.z * float(stride); // k times as wide: same coverage
    vec4 cs = pc.viewProj * vec4(p + side * hw, 1.0);
    float px = length((cs.xy / cs.w - ndc) * 0.5 * pc.viewport.xy);
    float grow = c.w > 0.0 && cs.w > 0.0 && px > 1e-6 ? max(1.0, 0.5 * pc.viewport.z / px) : 1.0;
    float margin = pc.eye.w == kHairModeSoft && grow * px > 1e-6 ? 0.5 / px : 0.0; // +0.5 px in units of hw
    vec3 offset = side * (hw * (grow + margin) * kAcross[corner]);
    vHalfPx = px * (grow + margin);
    vec3 world = p + offset;

    vWorld = world;
    vTangent = t;
    vSide = side;
    vAcross = kAcross[corner];
    vT = s;
    vCoverage = 1.0 / grow;
    vStrand = strand;
    vCurrent = hd.current * vec4(world, 1.0);
    vPrevious = hd.previous * vec4(prevRenderPos[v].xyz + offset, 1.0);
    gl_Position = pc.viewProj * vec4(world, 1.0);
    if (pc.eye.w == kHairModeLinear) gl_Position.z *= abs(gl_Position.w);
}
