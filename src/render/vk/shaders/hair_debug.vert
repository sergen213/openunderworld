#version 460
// Strand hair debug views (hair::Frame::debug, OU_HAIR_DEBUG; VkHair.cpp drawDebug): line lists pulled from this frame's
// hair buffers, drawn over the main view after the hair. OpenUnderworld code. view.z selects what a draw shows:
//   0 guides     the guide strands (render layout strands < guides) root yellow -> tip red
//   1 roots      a 6 px cross at every drawn strand's root (guides cyan, follows white)
//   2 capsules   the collision capsules / spheres skinned to this frame (wireframe: end rings, half arcs, 4 sides)
//   3 proxy      the SDF collision mesh skinned to this frame (collision = sdf), its triangle edges
//   4 lod        the strands the main view draws, coloured by their place in the LOD prefix (green first .. blue last,
//                the fading tenth orange -> red: hair_strands.vert continuous LOD)
//   5 tangents   the guides' render tangents, a short line per point (|t| as rgb)
//   6 sdf        the SDF's middle z slice, a 4 px cross per cell: inside red, within a cell of the surface yellow, out green,
//                no triangle in the narrow band grey
#include "hair_common.glsl"

layout(std430, set = 0, binding = 0) readonly buffer RenderPos { vec4 renderPos[]; };
layout(std430, set = 0, binding = 1) readonly buffer RenderTangent { vec4 renderTangent[]; };
layout(std430, set = 0, binding = 2) readonly buffer Capsules { HairCapsule capsules[]; };
layout(std430, set = 0, binding = 3) readonly buffer CollSkinned { vec4 collSkinned[]; };
layout(std430, set = 0, binding = 4) readonly buffer CollIndices { uint collIndices[]; };
layout(std430, set = 0, binding = 5) readonly buffer Sdf { uint sdf[]; };
layout(std430, set = 0, binding = 6) readonly buffer SdfBounds { uint sdfBounds[8]; };
layout(std140, set = 0, binding = 7) uniform HairSimBlock { HairSimUniforms u; };
// view: target width, height (pixels), kind, the main view's LOD fraction; counts: points per strand, guides, strands
// (all), drawn strands (lod) / -.
layout(push_constant) uniform HairDebugPush { mat4 viewProj; vec4 view; ivec4 counts; } pc;

layout(location = 0) out vec4 vColor;

const float kPi = 3.14159265;

vec4 clipOf(vec3 p) { return pc.viewProj * vec4(p, 1.0); }
// A screen-space cross arm: k 0,1 horizontal, 2,3 vertical, `px` pixels from the centre.
vec4 crossArm(vec3 p, uint k, float px)
{
    vec4 c = clipOf(p);
    vec2 d = (k < 2u ? vec2(1.0, 0.0) : vec2(0.0, 1.0)) * ((k & 1u) == 0u ? -px : px);
    c.xy += d * 2.0 / pc.view.xy * c.w;
    return c;
}

void main()
{
    uint v = uint(gl_VertexIndex);
    uint kind = uint(pc.view.z);
    uint pps = uint(pc.counts.x);
    vec3 col = vec3(1.0);
    vec4 pos = vec4(0.0, 0.0, 2.0, 1.0); // outside the clip volume
    if (kind == 0u || kind == 4u) {
        uint seg = v >> 1u, segs = pps - 1u;
        uint strand = seg / segs, i = seg % segs + (v & 1u);
        pos = clipOf(renderPos[strand * pps + i].xyz);
        float t = float(i) / float(segs);
        if (kind == 0u) col = mix(vec3(1.0, 0.9, 0.1), vec3(1.0, 0.1, 0.05), t);
        else {
            float n = float(pc.counts.z), lodC = pc.view.w * n;
            float band = max(min(0.1 * lodC, n - lodC), 1e-6);
            float fade = clamp((lodC - float(strand)) / band, 0.0, 1.0);
            col = fade < 1.0 ? mix(vec3(1.0, 0.05, 0.05), vec3(1.0, 0.6, 0.0), fade)
                             : mix(vec3(0.1, 1.0, 0.2), vec3(0.15, 0.4, 1.0), float(strand) / max(lodC, 1.0));
            pos.z -= 2e-4 * pos.w; // depth tested against the drawn ribbons (same centre depth): a little in front
        }
    } else if (kind == 1u) {
        uint strand = v >> 2u;
        pos = crossArm(renderPos[strand * pps].xyz, v & 3u, 3.0);
        col = strand < uint(pc.counts.y) ? vec3(0.1, 0.9, 1.0) : vec3(1.0);
    } else if (kind == 2u) {
        HairCapsule c = capsules[v / 200u];
        uint w = v % 200u, seg = w >> 1u, end = w & 1u;
        vec3 ab = c.b.xyz - c.a.xyz;
        float len = length(ab), r = c.a.w;
        vec3 d = len > 1e-4 ? ab / len : vec3(0.0, 0.0, 1.0);
        vec3 bu = normalize(cross(d, abs(d.z) < 0.9 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0))), bv = cross(d, bu);
        vec3 p;
        if (seg < 48u) { // end rings, 24 segments each
            float a = 2.0 * kPi * float(seg % 24u + end) / 24.0;
            p = (seg < 24u ? c.a.xyz : c.b.xyz) + r * (cos(a) * bu + sin(a) * bv);
        } else if (seg < 96u) { // half arcs over each end, two planes, 12 segments each
            uint k = seg - 48u, e = k / 24u, q = (k / 12u) & 1u;
            float a = kPi * float(k % 12u + end) / 12.0;
            p = (e == 0u ? c.a.xyz : c.b.xyz) + r * (cos(a) * (q == 0u ? bu : bv) + sin(a) * (e == 0u ? -d : d));
        } else { // four sides
            float a = 0.5 * kPi * float(seg - 96u);
            p = (end == 0u ? c.a.xyz : c.b.xyz) + r * (cos(a) * bu + sin(a) * bv);
        }
        pos = clipOf(p);
        col = vec3(0.2, 1.0, 0.3);
    } else if (kind == 3u) {
        const uint kEdge[6] = uint[](0u, 1u, 1u, 2u, 2u, 0u);
        uint tri = v / 6u;
        pos = clipOf(collSkinned[collIndices[tri * 3u + kEdge[v % 6u]]].xyz);
        col = vec3(1.0, 0.55, 0.1);
    } else if (kind == 5u) {
        uint point = v >> 1u;
        vec3 p = renderPos[point].xyz, t = renderTangent[point].xyz;
        pos = clipOf(p + ((v & 1u) == 0u ? vec3(0.0) : 1.5 * t));
        col = abs(t);
    } else if (kind == 6u) {
        vec3 bmin = vec3(hairOrderedFloat(sdfBounds[0]), hairOrderedFloat(sdfBounds[1]), hairOrderedFloat(sdfBounds[2]));
        vec3 bmax = vec3(hairOrderedFloat(sdfBounds[4]), hairOrderedFloat(sdfBounds[5]), hairOrderedFloat(sdfBounds[6]));
        vec3 origin;
        float cell;
        hairSdfFrame(bmin, bmax, u, origin, cell);
        uint c = v >> 2u, dx = uint(u.sdfDims.x), dy = uint(u.sdfDims.y);
        uvec3 g = uvec3(c % dx, c / dx, uint(u.sdfDims.z) / 2u);
        float dist = uintBitsToFloat(sdf[(dx * dy) * g.z + dx * g.y + g.x]);
        pos = crossArm(origin + vec3(g) * cell, v & 3u, 2.0);
        col = dist < 0.0 ? vec3(1.0, 0.1, 0.1) : dist < cell ? vec3(1.0, 0.9, 0.1) : vec3(0.1, 0.6, 0.2);
        if (dist >= 0.5 * kHairSdfInitial) col = vec3(0.35); // no triangle near this cell
    }
    vColor = vec4(col, 1.0);
    gl_Position = pos;
}
