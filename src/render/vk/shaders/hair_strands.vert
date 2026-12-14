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
invariant gl_Position; // HairPerf: the main pass tests against the pre-pass depth without writing (VkHair drawMain)
layout(location = 9) out float vHalfPx;  // soft pass: drawn half width in pixels (the core's + 0.5)

// Soft pass (hair_strands.frag): the drawn strands again, 0.5 px wider each side, blended over the opaque core.
const float kHairModeSoft = 4.0;

const float kAcross[2] = float[](-1.0, 1.0);

void main()
{
    uint pps = uint(hd.counts.x);
    uint segs = pps - 1u;
    // HairPerf: one triangle strip per strand, 2 * pps + 2 vertices: (point i, side -1 / +1) pairs, the first and last
    // vertex repeated so the joins between strands are degenerate (VkHair draw; a third of the list's vertices).
    uint per = 2u * pps + 2u;
    uint strand = uint(gl_VertexIndex) / per;
    uint k = clamp(uint(gl_VertexIndex) % per, 1u, 2u * pps) - 1u;
    uint corner = k & 1u;
    uint i = k >> 1u;
    // Keep guide-first simulation storage, but put the braid's centre lines last in the draw order.
    uint source = strand + uint(hd.counts.z);
    if (source >= uint(hd.counts.y)) source -= uint(hd.counts.y);
    uint v = source * pps + i;
    // HairPerf: continuous LOD. VkHair draws a prefix of the strands (follow-major render layout: any prefix is a uniform
    // subset), fraction pc.viewport.w of hd.counts.y, each strand widened by 1 / fraction (same coverage); the last
    // tenth of the prefix narrows to nothing as the fraction falls, so strands fade in and out instead of popping.
    float lodN = float(hd.counts.y), lodC = pc.viewport.w * lodN;
    float lodBand = max(min(0.1 * lodC, lodN - lodC), 1e-6);
    float lodFade = clamp((lodC - float(strand)) / lodBand, 0.0, 1.0);
    // Below 2 % the pixel width below is measured in rounding noise (a near-zero width blew up into streaks): off.
    float lodWidth = lodFade < 0.02 ? 0.0 : lodFade * lodN / max(lodC - 0.5 * min(0.1 * lodC, lodN - lodC), 1.0);
    vec3 p = renderPos[v].xyz;
    vec3 t = renderTangent[v].xyz;
    float s = float(i) / float(segs);

    vec4 c = pc.viewProj * vec4(p, 1.0);
    vec2 ndc = c.xy / c.w;
    vec3 r0 = vec3(pc.viewProj[0][0], pc.viewProj[1][0], pc.viewProj[2][0]);
    vec3 r1 = vec3(pc.viewProj[0][1], pc.viewProj[1][1], pc.viewProj[2][1]);
    vec3 r3 = vec3(pc.viewProj[0][3], pc.viewProj[1][3], pc.viewProj[2][3]);
    vec3 dx = r0 - ndc.x * r3, dy = r1 - ndc.y * r3;
    vec3 ray = cross(dx, dy);
    vec3 side = cross(t, ray);
    float sl = length(side);
    side = sl > 1e-12 ? side / sl : normalize(cross(t, abs(t.z) < 0.9 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0)));

    // Half width in units, widened to half the minimum pixel width (the dither keeps the real coverage). A fibre keeps its
    // width and thins toward the tip (s^2: the same mean width as a linear taper from a thinner root, so finer roots at
    // the hairline and parting and more coverage over the crown where the scalp strands' outer halves lie).
    float hw = 0.5 * mix(hd.shape.x, hd.shape.y, s * s) * hd.shape.z * lodWidth; // HairPerf: LOD width (same coverage)
    // Project the direction, not the difference of two nearby world positions. At large world
    // coordinates that subtraction can lose the entire width and inflate a ribbon across the view.
    float pixelsPerUnit = length(vec2(dot(dx, side), dot(dy, side)) * (0.5 * pc.viewport.xy));
    float unitsPerPixel = pixelsPerUnit > 0.0 ? max(c.w, 0.0) / pixelsPerUnit : 0.0;
    bool soft = pc.eye.w == kHairModeSoft || pc.eye.w >= kHairModeCore;
    float core = hw > 0.0 ? max(hw, 0.5 * pc.viewport.z * unitsPerPixel) : 0.0;
    float halfWidth = core + (soft && hw > 0.0 ? 0.5 * unitsPerPixel : 0.0);
    vec3 offset = side * (halfWidth * kAcross[corner]);
    vHalfPx = unitsPerPixel > 0.0 ? halfWidth / unitsPerPixel : 0.0;
    vec3 world = p + offset;

    vWorld = world;
    vTangent = t;
    vSide = side;
    vAcross = kAcross[corner];
    vT = s;
    vCoverage = core > 0.0 ? hw / core : 0.0;
    vStrand = strand;
    vCurrent = hd.current * vec4(world, 1.0);
    vPrevious = hd.previous * vec4(prevRenderPos[v].xyz + offset, 1.0);
    gl_Position = pc.viewProj * vec4(world, 1.0);
    if (pc.eye.w == kHairModeLinear) gl_Position.z *= abs(gl_Position.w);
}
