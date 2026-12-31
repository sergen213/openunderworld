// Sun visibility shared by the generic scene shaders (GL kSceneFs, vk/shaders/scene.frag) and the translated original
// pixel shaders (ShaderTranslate: SunLight colour c212 * ouSunVis, OU_SUN hooks). docs/RENDERING.md "Sun shadows".
// Embedded into C++ as sun_glsl.inc (CMake) and #included by glslc. Vulkan: define OU_SHADOW_SET (and OU_RT_SET with
// OU_RT, after the ray-query extensions) before this; OpenGL: OuShadow is UBO binding 3, the shadow map texture unit 16,
// the screen-space AO map (ouAoMap) texture unit 17.
#ifdef OU_SHADOW_SET
#define OU_SHADOW_UBO layout(std140, set = OU_SHADOW_SET, binding = 1)
#define OU_SHADOW_TEX layout(set = OU_SHADOW_SET, binding = 0)
#define OU_AO_TEX layout(set = OU_SHADOW_SET, binding = 4)
#define OU_SNOW_TOP layout(set = OU_SHADOW_SET, binding = 5)
#define OU_SNOW_MASK layout(set = OU_SHADOW_SET, binding = 6)
#else
#define OU_SHADOW_UBO layout(std140, binding = 3)
#define OU_SHADOW_TEX layout(binding = 16)
#define OU_AO_TEX layout(binding = 17)
#define OU_SNOW_TOP layout(binding = 19)
#define OU_SNOW_MASK layout(binding = 20)
#endif
// render::SunShadowBlock (RenderCommon.hpp).
OU_SHADOW_UBO uniform OuShadow {
    mat4 cascade[3];  // world -> cascade tile: xy tile uv, z depth, all in [0, 1]
    vec4 rayBase, rayU, rayV; // fragment world = eye + (rayBase + u rayU + v rayV) / gl_FragCoord.w, uv = fragCoord / size
    vec4 sun;         // xyz unit vector toward the sun; w = 1: sun shadows on (map or rays)
    vec4 eye;         // xyz camera position; w = shadow rays per pixel
    vec4 screen;      // 1 / width, 1 / height, ray tracing (0 off, 1 shadows, 2 + water reflections), w = bits: 1 RT AO and
                      // 2 RT sun GI in ouIndirectMap (OU_RT), 4 screen-space AO in ouAoMap (CORTAO, both renderers)
    uvec4 lights;     // local-light shadow rays: x / y shadow-light bits (light table 0-31 / 32-63), z rays per light (0 off)
    uvec4 lit;        // x / y: lights of the table that can light a ray's hit (0-31 / 32-63); z 1 = the table is this frame's
    ivec4 probes;     // GI probe volume: world cell of its first probe; w != 0: in use (ouProbeA / ouProbeB)
    // Enhanced snow layer (render/Snow.hpp; all zero = off): snowMap = top-down map origin xy, 1 / extent, w 1 = on;
    // snowZ = map z low, z span, mask texel size, mask texels; snowLight = lit snow rgb, sparkle; laraSnow = Lara's
    // coverage per region (head + shoulders, arms, torso, legs); laraBody = her feet xyz, height (0 = no coat);
    // snowFog = fog colour rgb, near; snowFogFar.x = fog far (0: none).
    vec4 snowMap, snowZ, snowLight, laraSnow, laraBody, snowFog, snowFogFar;
} ouShadow;
OU_SHADOW_TEX uniform sampler2DShadow ouShadowMap; // atlas: the 3 cascades side by side
// Screen-space ambient occlusion (CORTAO, RENDERING.md "Ambient occlusion"): render-resolution map, same orientation as
// gl_FragCoord; r = visibility of the ambient / indirect light (1 = unoccluded) of the pre-passed opaque surface at that
// pixel, g = its view depth (clip w; 0 = no pre-passed surface). A fragment takes r only where its own view depth matches
// g (2 %): blended, water, exterior and screen-reading draws in front of / behind that surface keep 1, no per-draw flag.
// Read only while screen.w bit 4 is set (the backend bound a valid map this frame); ouAo below.
OU_AO_TEX uniform sampler2D ouAoMap;
// Octahedral encoding of a unit vector (the depth pre-pass's normal target; decoded by the AO passes).
vec2 ouOctEncode(vec3 n) {
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    vec2 e = n.xy;
    if (n.z < 0.0) e = (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    return e;
}

// 3x3 PCF in the finest cascade whose tile holds p.
float ouShadowMapVisibility(vec3 p) {
    for (int c = 0; c < 3; ++c) {
        vec3 q = (ouShadow.cascade[c] * vec4(p, 1.0)).xyz;
        if (any(lessThan(q, vec3(0.002, 0.002, 0.0))) || any(greaterThan(q, vec3(0.998, 0.998, 1.0)))) continue;
        vec2 texel = 1.0 / vec2(textureSize(ouShadowMap, 0));
        vec2 uv = vec2((float(c) + q.x) / 3.0, q.y);
        float s = 0.0;
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) s += texture(ouShadowMap, vec3(uv + vec2(x, y) * texel, q.z));
        return s / 9.0;
    }
    return 1.0;
}

#ifdef OU_RT
layout(set = OU_RT_SET, binding = 0) uniform accelerationStructureEXT ouTlas;
// One record per BLAS geometry (= traced submesh), indexed by instance custom index + geometry index. `transform`: the
// geometry's own model (VkTransformMatrixKHR rows) in the merged static BLASes (VkRenderer::buildRayTracing), else 0.
// `emissive`: the light its material emits by itself (scene::Material::emissive), 10 bits a channel in steps of 8 / 1023,
// bit 30 = times the hit's texture (ouEmissive).
struct OuGeom { uint64_t vertices; uint64_t indices; uint firstIndex; uint texture; float alphaRef; uint skinned; uint64_t transform; uint emissive; uint pad; };
layout(set = OU_RT_SET, binding = 1, std430) readonly buffer OuGeoms { OuGeom ouGeoms[]; };
layout(set = OU_RT_SET, binding = 2) uniform sampler2D ouRtTextures[];
// Light clusters (render/LightGrid.hpp): the lights of the frame's table that can reach each world cell around the camera,
// for the loops over the table at ray hits; the last cell is everywhere outside the grid.
layout(set = OU_SHADOW_SET, binding = 14, std430) readonly buffer OuLightGrid { ivec4 ouLightCell0; uvec2 ouLightCells[]; };
const ivec3 kOuLightGrid = ivec3(16, 16, 8); // render::LightGrid::kDim, kCell
const float kOuLightCell = 800.0;
uvec2 ouLightsNear(vec3 p) {
    ivec3 c = ivec3(floor(p / kOuLightCell)) - ouLightCell0.xyz;
    bool outside = any(lessThan(c, ivec3(0))) || any(greaterThanEqual(c, kOuLightGrid));
    return ouLightCells[outside ? kOuLightGrid.x * kOuLightGrid.y * kOuLightGrid.z : (c.z * kOuLightGrid.y + c.y) * kOuLightGrid.x + c.x];
}
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer OuWords { uint w[]; };
const uint kOuVertexWords = 18u; // scene::Vertex: position 0-2, normal 3-5, uv 6-7, RGBA8 colour 8, original-shader inputs 9-17
// Instance masks (VkRenderer::buildRayTracing): 1 solid (reflection rays: not water, not shadow-only), 2 water (water never
// reflects itself), 4 shadow casters (shadow rays; SubMesh::castsShadow), 8 detail casters (render::detailCasterIndices:
// small props tru.exe left out of its shadow pass; sun and local-light shadow rays, kOuMaskSun), 16 strand hair
// (HairRt: vkhair::HairRt's procedural segment BLAS; local-light rays take its transmittance, reflection rays see it as a
// surface; docs/hair/RAY_TRACING.md).
const uint kOuMaskHair = 16u;
const uint kOuMaskSolid = 1u, kOuMaskShadow = 4u, kOuMaskSun = 12u;
// HairRt: local-light shadow rays also see the strand hair tubes (kOuMaskHair). Sun rays do not: the deep opacity map
// (ouHairDeepT) carries the hair in the sun's shadow on both paths, 8x cheaper than tracing it at 4K (RAY_TRACING.md).
const uint kOuMaskLight = kOuMaskSun | kOuMaskHair;
const float kOuSunTan = 0.012;   // sun disc half-angle (tan) of the soft-shadow cone; the real sun is 0.0047
const float kOuTMax = 1.0e6;

// Colour a hit on g shows with no light on it (`tex` = its texture there): display-encoded, as the raster pass writes it.
vec3 ouEmissive(OuGeom g, vec3 tex) {
    if (g.emissive == 0u) return vec3(0.0);
    vec3 e = vec3(g.emissive & 1023u, (g.emissive >> 10) & 1023u, (g.emissive >> 20) & 1023u) * (8.0 / 1023.0);
    return (g.emissive & (1u << 30)) != 0u ? e * tex : e;
}
struct OuTri { uint v0, v1, v2; };
OuTri ouCorners(OuGeom g, uint prim) {
    OuWords ib = OuWords(g.indices);
    uint i = g.firstIndex + prim * 3u;
    return OuTri(ib.w[i] * kOuVertexWords, ib.w[i + 1u] * kOuVertexWords, ib.w[i + 2u] * kOuVertexWords);
}
vec3 ouBary(vec2 b) { return vec3(1.0 - b.x - b.y, b.x, b.y); }
vec2 ouAttr2(OuWords vb, OuTri t, uint o, vec3 b) {
    return vec2(uintBitsToFloat(vb.w[t.v0 + o]), uintBitsToFloat(vb.w[t.v0 + o + 1u])) * b.x +
           vec2(uintBitsToFloat(vb.w[t.v1 + o]), uintBitsToFloat(vb.w[t.v1 + o + 1u])) * b.y +
           vec2(uintBitsToFloat(vb.w[t.v2 + o]), uintBitsToFloat(vb.w[t.v2 + o + 1u])) * b.z;
}
vec3 ouAttr3(OuWords vb, OuTri t, uint o, vec3 b) {
    return vec3(ouAttr2(vb, t, o, b), uintBitsToFloat(vb.w[t.v0 + o + 2u]) * b.x +
                uintBitsToFloat(vb.w[t.v1 + o + 2u]) * b.y + uintBitsToFloat(vb.w[t.v2 + o + 2u]) * b.z);
}
vec4 ouColorAt(OuWords vb, OuTri t, vec3 b) {
    return unpackUnorm4x8(vb.w[t.v0 + 8u]) * b.x + unpackUnorm4x8(vb.w[t.v1 + 8u]) * b.y + unpackUnorm4x8(vb.w[t.v2 + 8u]) * b.z;
}

// HairRt: strand hair candidates (AABB geometry of the kOuMaskHair instance; docs/hair/RAY_TRACING.md). Its records:
// vertices = vec4 (world xyz, radius) per point of the traced strand subset, firstIndex = points per strand, pad = sRGB
// albedo (RGBA8); primitive = strand * (points - 1) + segment. Each traced tube stands for `stride` drawn strands (its
// radius is that many strands wide), and a ray through it loses kOuHairRtOpacity of its light, as one counted strand
// layer of the deep shadow map (1 - 0.4^0.15: VkHairDeep.cpp kStrandOpacity, kDensity).
const float kOuHairRtOpacity = 0.128;
float ouHairT = 1.0;          // transmittance of the hair along the last ray (ouResolveCandidates)
float ouHairTMax = kOuTMax;   // that ray's tMax (ray queries have no getter)
bool ouHairSurface = false;   // reflection rays: the core of a tube is a surface (closest hit), not a transmittance
void ouHairSegment(OuGeom g, uint prim, out vec4 a, out vec4 b) {
    uint v = (prim + prim / (g.firstIndex - 1u)) * 4u;
    OuWords pb = OuWords(g.vertices);
    a = vec4(uintBitsToFloat(pb.w[v]), uintBitsToFloat(pb.w[v + 1u]), uintBitsToFloat(pb.w[v + 2u]), uintBitsToFloat(pb.w[v + 3u]));
    b = vec4(uintBitsToFloat(pb.w[v + 4u]), uintBitsToFloat(pb.w[v + 5u]), uintBitsToFloat(pb.w[v + 6u]), uintBitsToFloat(pb.w[v + 7u]));
}
void ouHairCandidate(rayQueryEXT rq) {
    OuGeom g = ouGeoms[uint(rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false) + rayQueryGetIntersectionGeometryIndexEXT(rq, false))];
    vec4 a, b;
    ouHairSegment(g, uint(rayQueryGetIntersectionPrimitiveIndexEXT(rq, false)), a, b);
    vec3 o = rayQueryGetIntersectionObjectRayOriginEXT(rq, false), d = rayQueryGetIntersectionObjectRayDirectionEXT(rq, false);
    // Closest approach of the ray o + t d and the segment a + s e.
    vec3 e = b.xyz - a.xyz, r = o - a.xyz;
    float dd = dot(d, d), de = dot(d, e), ee = dot(e, e), denom = dd * ee - de * de;
    float s = denom > 1e-12 ? clamp((dd * dot(e, r) - de * dot(d, r)) / denom, 0.0, 1.0) : 0.0;
    float t = (s * de - dot(d, r)) / dd;
    float rad = mix(a.w, b.w, s);
    vec3 m = r + t * d - s * e;
    float tEnd = rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionNoneEXT ? rayQueryGetIntersectionTEXT(rq, true) : ouHairTMax;
    if (t < rayQueryGetRayTMinEXT(rq) || t > tEnd || dot(m, m) >= rad * rad) return;
    if (ouHairSurface) {
        if (dot(m, m) < 0.36 * rad * rad) rayQueryGenerateIntersectionEXT(rq, t);
        return;
    }
    ouHairT *= 1.0 - kOuHairRtOpacity;
    if (ouHairT < 0.02) rayQueryGenerateIntersectionEXT(rq, t); // opaque enough: the shadow ray ends
}
// The any-hit equivalent: alpha test of a non-opaque candidate. Texture alpha only, as the shadow-map pass
// (shadow.frag); vertex alpha is ignored for casters. Which rays see non-casters and shadow-only geometry is the
// instance mask's business (kOuMask*), not the candidate loop's.
bool ouAlphaPasses(uint record, uint prim, vec2 b2) {
    OuGeom g = ouGeoms[record];
    OuTri t = ouCorners(g, prim);
    return textureLod(ouRtTextures[nonuniformEXT(g.texture)], ouAttr2(OuWords(g.vertices), t, 6u, ouBary(b2)), 0.0).a >= g.alphaRef;
}
// Candidates are the non-opaque geometries: alpha-tested ones and every skinned mesh (VkRenderer buildRayTracing). A
// skinned candidate closer than tSelf is skipped: the receiver's own coarse, smooth-shaded mesh (ouSelfSkip).
void ouResolveCandidates(rayQueryEXT rq, float tSelf) {
    ouHairT = 1.0;
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionAABBEXT) {
            ouHairCandidate(rq);
            continue;
        }
        if (rayQueryGetIntersectionTypeEXT(rq, false) != gl_RayQueryCandidateIntersectionTriangleEXT) continue;
        uint rec = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false) + rayQueryGetIntersectionGeometryIndexEXT(rq, false));
        if (ouGeoms[rec].skinned != 0u && rayQueryGetIntersectionTEXT(rq, false) < tSelf) continue;
        if (ouGeoms[rec].alphaRef == 0.0 || ouAlphaPasses(rec, uint(rayQueryGetIntersectionPrimitiveIndexEXT(rq, false)),
                                                          rayQueryGetIntersectionBarycentricsEXT(rq, false)))
            rayQueryConfirmIntersectionEXT(rq);
    }
}
void ouResolveCandidates(rayQueryEXT rq) { ouResolveCandidates(rq, 0.0); }
// Shadow rays leave a face whose geometric normal makes cosine `ngl` with the light, but the material shades it with
// the smooth vertex normal. Without care that shows the mesh's triangles: faces just past the geometric terminator are
// still lit by the smooth normal (untraced they stayed fully lit inside another object's shadow; traced from the face
// they hit their own mesh), and faces just before it are shadowed by the neighbouring facets of a coarse skinned
// mesh (Lara's eye corner, sleeve). So every lit pixel traces, and x = tMin (any geometry: the chord through the face's
// own bulge behind it, 0 while it faces the light), y = tSelf (skinned geometry only: its own facets. A constant: scaled
// by the facet's angle, concave spots (eye corner, collar) kept facet-shaped shadows 2-8 units away. A character's
// contact shadows closer than kOuSelfSkip units are lost) [I sizes].
const float kOuSelfSkip = 10.0;
vec2 ouSelfSkip(float ngl) {
    float back = max(-ngl, 0.0);
    return vec2(back > 0.0 ? min(2.0 + 60.0 * back, 30.0) : 0.0, kOuSelfSkip);
}
// Unoccluded segment o + d tMin -> o + d tMax (unit d); skip = ouSelfSkip. Local-light rays stop short of the light.
// Strand hair on the way (kOuMaskHair in mask) lets its transmittance through.
float ouVisibleWithin(vec3 o, vec3 d, float tMax, vec2 skip, uint mask) {
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, ouTlas, gl_RayFlagsTerminateOnFirstHitEXT, mask, o, skip.x, d, tMax);
    ouHairTMax = tMax;
    ouResolveCandidates(rq, max(skip.x, skip.y));
    ouHairTMax = kOuTMax;
    return rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT ? ouHairT : 0.0;
}
float ouVisible(vec3 o, vec3 d) { return ouVisibleWithin(o, d, kOuTMax, vec2(0.0), kOuMaskSun); } // a sun ray
// OU_RT_DEBUG (ouShadow.lights.w): the closest sun occluder of this pixel. 1 = its distance (red < 2, yellow < 8, green
// < 40, blue beyond), 2 = a colour per geometry record (skinned: bright), 3 = alpha-tested occluders magenta.
vec3 ouDbgCol = vec3(-1.0);
void ouRtDebug(vec3 o, vec3 d, float tMax, uint mode, vec2 skip, uint mask) {
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, ouTlas, gl_RayFlagsNoneEXT, mask, o, skip.x, d, tMax);
    ouResolveCandidates(rq, max(skip.x, skip.y));
    if (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) return;
    float t = rayQueryGetIntersectionTEXT(rq, true);
    uint rec = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true) + rayQueryGetIntersectionGeometryIndexEXT(rq, true));
    if (mode == 1u) ouDbgCol = t < 2.0 ? vec3(1, 0, 0) : t < 8.0 ? vec3(1, 1, 0) : t < 40.0 ? vec3(0, 1, 0) : vec3(0, 0, 1);
    else if (mode == 2u) ouDbgCol = (ouGeoms[rec].skinned != 0u ? 0.5 : 0.0) + 0.5 * fract(vec3(rec * 7u, rec * 13u, rec * 29u) / 16.0);
    else ouDbgCol = ouGeoms[rec].alphaRef > 0.0 ? vec3(1, 0, 1) : vec3(0, 1, 1);
}
// Local light: a disc of kOuLightSize radius facing p (lamp flame / flashlight lens size [I]); rays stop kOuLightClear
// short of its centre so a fixture's own housing (brazier, lamp glass) around the light does not shadow it [I].
const float kOuLightSize = 15.0, kOuLightClear = 40.0;
// Soft shadow toward the light at lp: `rays` points on its disc (golden-angle spiral, per-pixel rotation as ouRtSun,
// offset by `seed` so the lights of one pixel do not share their pattern).
float ouRtLight(vec3 p, vec3 n, vec3 lp, int rays, float seed) {
    vec3 o = p + n * (2.0 + 2.0e-4 * distance(p, ouShadow.eye.xyz));
    vec3 l = normalize(lp - o);
    vec2 skip = ouSelfSkip(dot(n, l));
    if (skip.x > 0.0) rays = 1; // past the geometric terminator: dim, one ray
    vec3 t1 = normalize(cross(l, abs(l.z) < 0.9 ? vec3(0, 0, 1) : vec3(1, 0, 0))), t2 = cross(l, t1);
    float rot = 6.2831853 * fract(seed + 52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    if (ouShadow.lights.w >= 4u && ouShadow.lights.w <= 6u && distance(lp, o) > kOuLightClear + 1.0) ouRtDebug(o, l, distance(lp, o) - kOuLightClear, ouShadow.lights.w - 3u, skip, kOuMaskLight);
    float v = 0.0;
    for (int i = 0; i < rays; ++i) {
        float r = sqrt((float(i) + 0.5) / float(rays)), a = rot + float(i) * 2.3999632;
        vec3 q = lp + kOuLightSize * r * (cos(a) * t1 + sin(a) * t2) - o;
        float len = length(q);
        v += len > kOuLightClear + 1.0 + skip.x ? ouVisibleWithin(o, q / len, len - kOuLightClear, skip, kOuMaskLight) : 1.0;
    }
    return v / float(rays);
}
// Soft sun shadow: `rays` directions in the sun cone (golden-angle spiral, rotated per pixel by interleaved
// gradient noise so the 2x2 quad average sees 4x as many distinct directions).
float ouRtSun(vec3 p, vec3 n, int rays) {
    vec3 sun = ouShadow.sun.xyz;
    vec3 t1 = normalize(cross(sun, abs(sun.z) < 0.9 ? vec3(0, 0, 1) : vec3(1, 0, 0))), t2 = cross(sun, t1);
    float rot = 6.2831853 * fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    // Normal offset against self-intersection, growing with distance (float precision of far surfaces).
    vec3 o = p + n * (2.0 + 2.0e-4 * distance(p, ouShadow.eye.xyz));
    vec2 skip = ouSelfSkip(dot(n, sun));
    if (skip.x > 0.0) rays = 1; // past the geometric terminator: dim, one ray
    if (ouShadow.lights.w != 0u && ouShadow.lights.w < 4u) ouRtDebug(o, sun, kOuTMax, ouShadow.lights.w, skip, kOuMaskSun);
    float v = 0.0;
    for (int i = 0; i < rays; ++i) {
        float r = sqrt((float(i) + 0.5) / float(rays)), a = rot + float(i) * 2.3999632;
        vec2 d = r * kOuSunTan * vec2(cos(a), sin(a));
        v += ouVisibleWithin(o, normalize(sun + d.x * t1 + d.y * t2), kOuTMax, skip, kOuMaskSun);
    }
    return v / float(rays);
}
// Sum over the 2x2 pixel quad via fine derivatives (helper lanes take part). Uniform control flow only.
float ouQuadSum(float v) {
    bool left = (int(gl_FragCoord.x) & 1) == 0, top = (int(gl_FragCoord.y) & 1) == 0;
    float dx = dFdxFine(v);
    float row = 2.0 * v + (left ? dx : -dx);
    float dy = dFdyFine(row);
    return 2.0 * row + (top ? dy : -dy);
}
// Closest solid hit (water surfaces excluded) along unit r from p, for mirror reflections. Returns the hit distance, < 0
// on a miss (the caller's own sky / surface colour); `col` = texture * vertex colour, `n` = unit world normal facing back
// along r (two-sided, as gl_FrontFacing in the raster pass), 0 where the mesh has none. Shade with ouRtLit.
// ouRtRough: half-angle (rad) of the caller's reflection lobe; the hit's texture is read at the mip of the lobe's
// footprint there (rough water: its averaged colour, not crisp texels). 0 = a mirror.
// ouRtReach: how far the ray looks (a miss beyond it).
// ouRtEmit: what the hit emits by itself (ouEmissive).
float ouRtRough = 0.0, ouRtReach = kOuTMax;
vec3 ouRtEmit = vec3(0.0);
float ouRtHit(vec3 p, vec3 r, out vec3 col, out vec3 n) {
    col = vec3(0.0), n = vec3(0.0), ouRtEmit = vec3(0.0);
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, ouTlas, gl_RayFlagsNoneEXT, kOuMaskSolid | kOuMaskHair, p, 1.0, r, ouRtReach);
    ouHairSurface = true, ouHairTMax = ouRtReach;
    ouResolveCandidates(rq);
    ouHairSurface = false, ouHairTMax = kOuTMax;
    if (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) return -1.0;
    OuGeom g = ouGeoms[uint(rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true) + rayQueryGetIntersectionGeometryIndexEXT(rq, true))];
    if (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionGeneratedEXT) {
        // HairRt: a strand tube. Its albedo, the normal across the strand facing back along r (shaded as a surface).
        vec4 a, b;
        ouHairSegment(g, uint(rayQueryGetIntersectionPrimitiveIndexEXT(rq, true)), a, b);
        vec3 t = normalize(b.xyz - a.xyz);
        n = -r + t * dot(r, t);
        n = dot(n, n) > 1e-12 ? normalize(n) : -r;
        col = unpackUnorm4x8(g.pad).rgb;
        return rayQueryGetIntersectionTEXT(rq, true);
    }
    OuWords vb = OuWords(g.vertices);
    OuTri t = ouCorners(g, uint(rayQueryGetIntersectionPrimitiveIndexEXT(rq, true)));
    vec3 b = ouBary(rayQueryGetIntersectionBarycentricsEXT(rq, true));
    float dist = rayQueryGetIntersectionTEXT(rq, true);
    // ponytail: mip from hit distance (+ the lobe, ouRtRough) only, no ray cones.
    vec4 c = textureLod(ouRtTextures[nonuniformEXT(g.texture)], ouAttr2(vb, t, 6u, b), clamp(log2(dist / 400.0) + log2(1.0 + ouRtRough * 400.0), 0.0, 10.0));
    ouRtEmit = ouEmissive(g, c.rgb);
    c *= ouColorAt(vb, t, b);
    n = ouAttr3(vb, t, 3u, b);
    if (g.transform != uint64_t(0)) {
        OuWords x = OuWords(g.transform);
        n = vec3(dot(vec3(uintBitsToFloat(x.w[0]), uintBitsToFloat(x.w[1]), uintBitsToFloat(x.w[2])), n),
                 dot(vec3(uintBitsToFloat(x.w[4]), uintBitsToFloat(x.w[5]), uintBitsToFloat(x.w[6])), n),
                 dot(vec3(uintBitsToFloat(x.w[8]), uintBitsToFloat(x.w[9]), uintBitsToFloat(x.w[10])), n));
    }
    n = mat3(rayQueryGetIntersectionObjectToWorldEXT(rq, true)) * n;
    col = c.rgb;
    if (dot(n, n) < 1e-12) n = vec3(0.0);
    else n = dot(n, r) > 0.0 ? -normalize(n) : normalize(n);
    return dist;
}
// Generic sun shading of a reflection hit at h (normal n from ouRtHit): scene.frag's 0.45 + 0.55 n.l, times one hard
// shadow ray toward the sun disc centre so shadowed cliffs mirror dark (no cone, no noise: the wave-bent reflection is
// the only variation).
vec3 ouRtLit(vec3 h, vec3 n, vec3 col) {
    if (dot(n, n) < 0.5) return col;
    float ndl = max(dot(n, ouShadow.sun.xyz), 0.0);
    if (ndl > 0.0 && ouShadow.sun.w != 0.0)
        ndl *= ouVisible(h + n * (2.0 + 2.0e-4 * distance(h, ouShadow.eye.xyz)), ouShadow.sun.xyz);
    return col * (0.45 + 0.55 * ndl);
}
// Ray query origins / directions must be finite (Vulkan: OpRayQueryInitializeKHR); RADV hangs the GPU
// on non-finite ones. Translated shaders derive p from 1 / gl_FragCoord.w and n from its derivatives, which are not
// finite on some fragments (l4_ballcourt, l1_kraken_room spawns lost the device on the first RT frame). NaN fails every
// comparison, so it is excluded too.
bool ouRayInputsFinite(vec3 p, vec3 n) {
    return all(lessThan(abs(p), vec3(1.0e30))) && all(lessThan(abs(n), vec3(2.0)));
}
// Water surface colour `c` at p (normal n) with the mirrored scene mixed in by Schlick Fresnel (water F0 = 0.02). Misses
// keep the material's own colour (its shader's sky / environment term) instead of a made-up sky. `gain` scales the hit
// colour toward the shading around it: 1 under the generic shaders, 2 under the translated ones (they read ~2x brighter
// than the generic shading of the same surface: water_rt.frag, VkRenderer waterPass[2].w).
vec4 ouRtWater(vec4 c, vec3 p, vec3 n, bool lit, float gain) {
    if (!ouRayInputsFinite(p, n)) return c;
    vec3 v = normalize(p - ouShadow.eye.xyz);
    float f = 0.02 + 0.98 * pow(1.0 - clamp(dot(-v, n), 0.0, 1.0), 5.0);
    vec3 o = p + n * 2.0, r = reflect(v, n), refl, hn;
    // ponytail: no material roughness decoded (MATERIALS.md), so a perfect mirror; jitter r by roughness when it is.
    float d = ouRtHit(o, r, refl, hn);
    if (d < 0.0) return c;
    if (lit) refl = ouRtLit(o + r * d, hn, refl);
    return vec4(mix(c.rgb, min(refl * gain, vec3(1.0)), f), mix(c.a, 1.0, f));
}
#endif

#ifdef OU_RT
// Half-resolution maps of the ray-traced screen pass (VkRenderer recordIndirect, rt_indirect.comp): the AO / GI composite
// map, its geometry (.w = view depth = clip w, 0 = no surface), and the shadow visibility map (r the sun, gba the
// frame's screen shadow lights, ouShadow.lights.z; valid where ouShadow.screen.w bit 8 / 16 says so).
layout(set = OU_SHADOW_SET, binding = 2) uniform sampler2D ouIndirectMap;
layout(set = OU_SHADOW_SET, binding = 3) uniform sampler2D ouIndirectGeom;
layout(set = OU_SHADOW_SET, binding = 7) uniform sampler2D ouVisMap;
// For shading a ray's hit as the game lights it: the light falloff curves (AttenuationSampler s15, a curve per row) and
// the GI probe volume (rt_indirect.comp uProbeA / uProbeB: mean radiance, luminance x direction).
layout(set = OU_SHADOW_SET, binding = 8) uniform sampler2D ouAttenMap;
layout(set = OU_SHADOW_SET, binding = 9) uniform sampler3D ouProbeA;
layout(set = OU_SHADOW_SET, binding = 10) uniform sampler3D ouProbeB;
const ivec3 kOuProbeGrid = ivec3(32, 32, 16); // VkRenderer kProbeDim
const float kOuProbeCell = 400.0;             // ... kProbeCell
// One definition for the screen pass and the fragment programs, which name their frame block and samplers differently.
// NAME(i, p, n, lp): light `i` of the table FRAME at p (unit normal n), unshadowed, exactly as the translated pixel
// shaders apply it (tru.exe PCRenderLight registers, original::fillLights): colour x falloff curve(d / radius) x spot
// cone x lambert. `lp` = the light's position (R0 is a spot's cone apex).
#define OU_DEFINE_LIGHT_AT(NAME, FRAME, ATTEN) \
vec3 NAME(uint i, vec3 p, vec3 n, out vec3 lp) { \
    vec4 r0 = FRAME.lights[i * 13u], r1 = FRAME.lights[i * 13u + 1u], r2 = FRAME.lights[i * 13u + 2u]; \
    vec4 r3 = FRAME.lights[i * 13u + 3u], r4 = FRAME.lights[i * 13u + 4u]; \
    lp = r0.xyz - r1.xyz * (r2.z / r2.x); \
    vec3 L = r0.xyz - p; \
    float d = length(L), u = d * r2.x + r2.z; \
    if (u >= 1.0 || d < 1.0e-3) return vec3(0.0); /* the curve ends at the radius (texel 255 = 0) */ \
    vec3 l = L / d; \
    float ndl = dot(n, l), cosS = dot(l, -r1.xyz); \
    if (ndl <= 0.0 || cosS * d - r3.z < 0.0) return vec3(0.0); \
    float cone = clamp(cosS * r3.x + r3.y, 0.0, 1.0); \
    if (cone <= 0.0) return vec3(0.0); \
    return r4.rgb * (textureLod(ATTEN, vec2(u, r2.w), 0.0).r * cone * ndl); \
}
// NAME(p, n): light of the probe volume (first cell GRID.xyz, GRID.w != 0: in use; samplers A / B) arriving at p from the
// side of n: the mean radiance, weighted toward n by the first SH band, faded out over the outer cell. No visibility
// test per probe (the volume can leak through a wall thinner than a cell).
#define OU_DEFINE_CACHE_AT(NAME, GRID, A, B) \
vec3 NAME(vec3 p, vec3 n) { \
    if (GRID.w == 0) return vec3(0.0); \
    vec3 s = (p + n * (0.5 * kOuProbeCell)) / kOuProbeCell, r = s - vec3(GRID.xyz); \
    vec3 e = min(r - 0.5, vec3(kOuProbeGrid) - 0.5 - r); \
    float w = clamp(min(e.x, min(e.y, e.z)), 0.0, 1.0); \
    if (w <= 0.0) return vec3(0.0); \
    vec3 uvw = s / vec3(kOuProbeGrid); \
    vec3 a = textureLod(A, uvw, 0.0).rgb; \
    float lum = dot(a, vec3(0.3, 0.6, 0.1)); \
    if (lum <= 1.0e-6) return vec3(0.0); \
    return a * (w * max(1.0 + 2.0 * dot(textureLod(B, uvw, 0.0).xyz, n) / lum, 0.0)); \
}
// Depth-aware 2x2 read of such a map at this fragment. False where none of the four texels is this surface: a
// translucent / not pre-passed surface in front of the one the pass saw (the caller traces its own rays then).
// `flags`: the map's texels carry a flag per channel (value + 2): `flagged` = the flags of the four, values without.
bool ouHalfSample(sampler2D map, bool flags, out vec4 s, out vec4 flagged) {
    flagged = vec4(0.0);
    float z = 1.0 / gl_FragCoord.w;
    vec2 h = (gl_FragCoord.xy - 0.5) * 0.5;
    ivec2 b = ivec2(floor(h)), last = textureSize(map, 0) - 1;
    vec2 t = h - vec2(b);
    vec4 sum = vec4(0.0), best = vec4(0.0);
    float wsum = 0.0, bestErr = 1.0e30;
    for (int i = 0; i < 4; ++i) {
        ivec2 o = ivec2(i & 1, i >> 1), q = clamp(b + o, ivec2(0), last);
        float d = texelFetch(ouIndirectGeom, q, 0).w;
        if (d <= 0.0) continue;
        vec4 v = texelFetch(map, q, 0);
        if (flags) {
            vec4 f = step(1.5, v);
            v -= 2.0 * f;
            flagged = max(flagged, f);
        }
        float err = abs(d - z) / z;
        float w = mix(1.0 - t.x, t.x, float(o.x)) * mix(1.0 - t.y, t.y, float(o.y)) * exp(-50.0 * err);
        sum += w * v;
        wsum += w;
        if (err < bestErr) bestErr = err, best = v;
    }
    s = wsum > 1.0e-4 ? sum / wsum : best;
    return bestErr <= 0.05;
}
// The shadow visibility map at this fragment, read once per fragment (ouVisNow): false = this surface is not in it.
// ouVisEdge: per channel, 1 where the map says a sharp shadow edge crosses here (rt_indirect.comp): half resolution
// cannot hold it, so the fragment traces its own rays there (unless screen.w bit 32: the map alone, High refresh).
int ouVisState = 0;
vec4 ouVisNow = vec4(1.0), ouVisEdge = vec4(0.0);
bool ouVisMapped() {
#ifdef OU_PREPASS
    return false; // the map is built from this pass
#else
    if (ouVisState == 0) {
        ouVisState = (int(ouShadow.screen.w) & 24) != 0 && ouHalfSample(ouVisMap, true, ouVisNow, ouVisEdge) ? 1 : 2;
        if ((int(ouShadow.screen.w) & 32) != 0) ouVisEdge = vec4(0.0);
    }
    return ouVisState == 1;
#endif
}
#endif
// HairRt: strand hair deep opacity shadow (vkhair::HairDeep, docs/hair/DEEP_SHADOWS.md): light-space depth of the first
// strand (ouHairDeepFront, depth 0..1 over params.w units) and the strand layers counted in 4 depth slabs behind it
// (ouHairDeepMap rgba; slab k ends layers[k] units behind the first strand). params.x 1 = valid this frame (else every
// lookup is exactly 1: no hair shadow), z = log2 of one counted strand layer's transmittance, w = depth range (units).
// lightViewProj: world -> map uv (xy) and units from its near plane (z).
#if defined(OU_SHADOW_SET) && !defined(OU_PREPASS)
layout(set = OU_SHADOW_SET, binding = 11) uniform sampler2D ouHairDeepMap;
layout(set = OU_SHADOW_SET, binding = 12) uniform sampler2D ouHairDeepFront;
layout(std140, set = OU_SHADOW_SET, binding = 13) uniform OuHairDeep { mat4 lightViewProj; vec4 params; vec4 layers; } ouHairDeep;
// Fraction of the sun reaching p through the hair; bias (units) pulls p toward the light (a strand's own layer).
float ouHairDeepT(vec3 p, float bias) {
    if (ouHairDeep.params.x < 0.5) return 1.0;
    vec3 q = (ouHairDeep.lightViewProj * vec4(p, 1.0)).xyz;
    if (any(lessThan(q.xy, vec2(0.0))) || any(greaterThan(q.xy, vec2(1.0)))) return 1.0;
    vec2 size = vec2(textureSize(ouHairDeepFront, 0));
    // The first strand: the nearest of the 2x2 texels the opacity's bilinear footprint covers.
    ivec2 b = ivec2(floor(q.xy * size - 0.5)), last = ivec2(size) - 1;
    float zf = 1.0;
    for (int i = 0; i < 4; ++i) zf = min(zf, texelFetch(ouHairDeepFront, clamp(b + ivec2(i & 1, i >> 1), ivec2(0), last), 0).r);
    float d = q.z - bias - zf * ouHairDeep.params.w;
    if (d <= 0.0) return 1.0;
    vec4 ends = ouHairDeep.layers, starts = vec4(0.0, ends.xyz);
    vec4 w = clamp((d - starts) / (ends - starts), 0.0, 1.0);
    // 4 bilinear taps a texel apart: a soft edge (the strands' multiple scattering blurs it too).
    vec2 o = 0.5 / size;
    float n = dot(textureLod(ouHairDeepMap, q.xy + vec2(-o.x, -o.y), 0.0) + textureLod(ouHairDeepMap, q.xy + vec2(o.x, -o.y), 0.0) +
                  textureLod(ouHairDeepMap, q.xy + vec2(-o.x, o.y), 0.0) + textureLod(ouHairDeepMap, q.xy + vec2(o.x, o.y), 0.0), w);
    return exp2(0.25 * n * ouHairDeep.params.z);
}
#else
float ouHairDeepT(vec3 p, float bias) { return 1.0; }
#endif
// Sun visibility at world point p with unit normal n facing the viewer: traced when `rays` (OU_RT builds), else the
// cascaded shadow map. `lit` false = 1 (nothing to shadow). Call in uniform control flow: the traced term is averaged
// over the lanes of the 2x2 quad that trace (quads never span primitives, so nothing bleeds across edges).
// Strand hair: its deep opacity shadow on either result (sun rays do not trace the hair: kOuMaskSun).
float ouSunVisibility(vec3 p, vec3 n, bool lit, bool rays) {
#ifdef OU_RT
    if (rays) {
        // The screen pass traced it for the opaque, pre-passed surfaces (one ray per half-resolution texel and frame,
        // accumulated: rt_indirect.comp "Shadow visibility"); any other surface traces its own rays here.
        bool mapped = (int(ouShadow.screen.w) & 8) != 0 && ouVisMapped() && ouVisEdge.r == 0.0;
        bool traces = lit && !mapped && !gl_HelperInvocation && ouRayInputsFinite(p, n) && ouShadow.lights.w != 10u; // faces turned from the sun too: ouSelfSkip
        float w = ouQuadSum(traces ? 1.0 : 0.0);
        // With the map, the fragments that still trace are its sharp edges and what it does not hold (blended surfaces,
        // silhouettes between its texels): one ray each, the quad averages four.
        float v = ouQuadSum(traces ? ouRtSun(p, n, (int(ouShadow.screen.w) & 8) != 0 ? 1 : int(ouShadow.eye.w)) : 0.0);
        if (ouShadow.lights.w == 9u) ouDbgCol = traces ? vec3(1.0, 0.0, 0.0) : mapped ? vec3(0.0, 1.0, 0.0) : vec3(0.0, 0.0, 1.0); // OU_RT_DEBUG 9
        if (mapped) return lit ? ouVisNow.r * ouHairDeepT(p, 0.0) : 1.0;
        return w > 0.0 ? v / w * ouHairDeepT(p, 0.0) : 1.0;
    }
#endif
    return lit && ouShadow.sun.w != 0.0 ? ouShadowMapVisibility(p) * ouHairDeepT(p, 0.0) : 1.0;
}

#ifdef OU_RT
// Ray-traced AO / sun bounce (VkRenderer recordIndirect, RENDERING.md "RT AO / GI"): half resolution, denoised; map rgb =
// bounce light x the receiver's albedo, a = AO factor; geometry .w = view depth (clip w, 0 = no surface).
// The pass's sample at an opaque, pre-passed fragment (the pass traced from the pre-pass depth): joint-bilateral
// upsampling from the 2x2 half-resolution texels around it, weighted by view-depth agreement (none agrees: the closest
// one in depth, so silhouettes take their own side; none within 5 %: another surface, nothing). rgb bounce, a AO.
// screen.w bits 1 (AO) / 2 (GI) clear = the pass did not run.
vec4 ouIndirectSample() {
    vec4 s, flagged;
    return (int(ouShadow.screen.w) & 3) != 0 && ouHalfSample(ouIndirectMap, false, s, flagged) ? s : vec4(0.0, 0.0, 0.0, 1.0);
}
// c + the sun bounce (its AO darkens the ambient light through ouAo instead, not c as a whole).
vec3 ouIndirect(vec3 c) { return (int(ouShadow.screen.w) & 2) != 0 ? c + c * ouIndirectSample().rgb : c; }
// The ray-traced bounced light arriving at this fragment (rt_indirect.comp), in the direct lights' units (colour x n.l):
// a shader adds it to its ambient light, so its own albedo multiplies it (ShaderTranslate: g_Ambient c15, or the constant
// term c76 of a probe-lit program; scene.frag). 0 without the pass.
vec3 ouGi() { return (int(ouShadow.screen.w) & 2) != 0 ? ouIndirectSample().rgb : vec3(0.0); }
#endif

// Ambient / indirect light visibility at this fragment: the screen-space AO map (bit 4) or the RT AO (bit 1, OU_RT
// builds), 1 without either or off the pre-passed opaque surface.
float ouAo() {
    if ((int(ouShadow.screen.w) & 4) != 0) {
        vec2 s = texelFetch(ouAoMap, ivec2(gl_FragCoord.xy), 0).rg;
        float z = 1.0 / gl_FragCoord.w;
        return s.g > 0.0 && abs(s.g - z) < 0.02 * s.g ? s.r : 1.0;
    }
#ifdef OU_RT
    if ((int(ouShadow.screen.w) & 1) != 0) return ouIndirectSample().a;
#endif
    return 1.0;
}

#if defined(OU_SUN) || defined(OU_SNOW)
// Enhanced snow layer (render/Snow.hpp, FrameOptions::snow), for the translated programs (ouSunEnd) and the generic scene
// shaders (OU_SNOW): snow on the fragment where it is its column's top surface in the top-down depth map (ouSnowTop), by
// the world-anchored mask (ouSnowMask: rgba = top z, snow, world texel xy) and its normal . up; Lara's fragments (inside
// her body capsule, laraBody) take her coat's region coverage instead. Lit like the surface it covers and by the sun
// shadow, fogged with the frame's fog (snowFog, linear as TRU's VS c22), a sparse view-dependent glint. Off (snowMap.w
// 0): c unchanged.
OU_SNOW_TOP uniform sampler2D ouSnowTop;
OU_SNOW_MASK uniform sampler2D ouSnowMask;
float ouSnowHash(vec3 q) {
    uvec3 u = uvec3(ivec3(floor(q)) + 32768);
    uint n = (u.x * 1597334677u) ^ (u.y * 3812015801u) ^ (u.z * 2798796415u);
    n = (n ^ (n >> 15)) * 2246822519u;
    return float(n >> 8) * (1.0 / 16777216.0);
}
float ouSnowMaskAt(vec2 xy) { // bilinear over the mask's world texels (a texel of another world texel counts 0)
    const float texel = ouShadow.snowZ.z;
    const int n = int(ouShadow.snowZ.w);
    vec2 g = xy / texel - 0.5;
    ivec2 b = ivec2(floor(g));
    vec2 f = g - vec2(b);
    float s[4];
    for (int i = 0; i < 4; ++i) {
        ivec2 w = b + ivec2(i & 1, i >> 1);
        vec4 m = texelFetch(ouSnowMask, (w % n + n) % n, 0);
        s[i] = ivec2(m.zw) == w ? max(m.y, 0.0) : 0.0; // y < 0: something stands on the column (shaders/snow_mask.comp)
    }
    return mix(mix(s[0], s[1], f.x), mix(s[2], s[3], f.x), f.y);
}
vec4 ouSnowApply(vec4 c, vec3 p, vec3 n) {
    if (ouShadow.snowMap.w < 0.5) return c;
    float cover = 0.0;
    const vec4 body = ouShadow.laraBody;
    const vec2 fromAxis = p.xy - body.xy;
    const float h = (p.z - body.z) / max(body.w, 1.0);
    if (body.w > 0.0 && dot(fromAxis, fromAxis) < 42.0 * 42.0 && h > 0.05 && h < 1.08) {
        // Lara: head + shoulders above 0.78 of her height, arms away from her axis, torso, legs below 0.46 [I].
        const float r = length(fromAxis);
        const int region = h > 0.78 ? 0 : (h > 0.42 && r > 17.0) ? 1 : h > 0.46 ? 2 : 3;
        cover = ouShadow.laraSnow[region] * smoothstep(0.05, 0.55, n.z);
    } else {
        const vec2 uv = (p.xy - ouShadow.snowMap.xy) * ouShadow.snowMap.z;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return c;
        const float edge = smoothstep(0.0, 0.3, min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y)));
        const float d = textureLod(ouSnowTop, uv, 0.0).r;
        const float top = ouShadow.snowZ.x + (1.0 - d) * ouShadow.snowZ.y;
        const float exposed = d < 1.0 ? smoothstep(-16.0, -5.0, p.z - top) : 0.0; // within a depth texel's slope of the top
        cover = ouSnowMaskAt(p.xy) * exposed * edge * smoothstep(0.45, 0.85, n.z);
    }
    if (cover <= 0.0) return c;
    // Break the edge up with a little world-space noise: thin cover lies in patches.
    const float noise = ouSnowHash(p * 0.07) * 0.6 + ouSnowHash(p * 0.31) * 0.4;
    cover = clamp(cover * 1.35 - noise * 0.35, 0.0, 1.0);
    const float sunVis = ouShadow.sun.w != 0.0 ? ouShadowMapVisibility(p) : 1.0;
    // Lit like the surface it covers: its own brightness stands in for the light it receives (shadows, AO, light maps).
    const float lit = clamp(0.45 + dot(c.rgb, vec3(0.3, 0.59, 0.11)) * 0.9, 0.5, 1.1);
    const float grain = 0.9 + 0.06 * ouSnowHash(p * 0.12) + 0.04 * ouSnowHash(p * 0.6);
    vec3 snow = ouShadow.snowLight.rgb * lit * grain * mix(0.72, 1.0, sunVis) * (0.88 + 0.12 * n.z);
    const vec3 v = normalize(ouShadow.eye.xyz - p);
    const float glint = step(0.985, ouSnowHash(p * 1.7)) * pow(max(dot(reflect(-v, n), ouShadow.sun.xyz), 0.0), 24.0);
    snow += vec3(glint * ouShadow.snowLight.a * 1.5 * sunVis);
    // The frame's distance fog, linear between near and far (the translated VS's c22).
    if (ouShadow.snowFogFar.x > ouShadow.snowFog.w) {
        const float fog = clamp((length(p - ouShadow.eye.xyz) - ouShadow.snowFog.w) / (ouShadow.snowFogFar.x - ouShadow.snowFog.w), 0.0, 1.0);
        snow = mix(snow, ouShadow.snowFog.rgb, fog);
    }
    return vec4(mix(c.rgb, snow, cover), c.a);
}
#endif
#ifdef OU_SUN
// Translated original pixel shaders: position from gl_FragCoord (exact view depth 1 / gl_FragCoord.w along the camera
// ray), face normal from its derivatives, both computed first thing in main() (uniform control flow, before texkill).
vec3 ouP, ouN;
#ifdef OU_PREPASS
// Depth pre-pass variant (ShaderTranslate: the VS adds the world normal at location 14, the program's colour stays
// local): writes the normal target the screen-space AO reads, the octahedral unit world normal facing the viewer
// (interpolated; the face normal ouN where the mesh has none).
layout(location = 14) in vec3 ouPrepassNormal;
layout(location = 0) out vec2 ouPrepassOut;
#endif
float ouSunBegin(bool sunLit) {
    vec2 uv = gl_FragCoord.xy * ouShadow.screen.xy;
    ouP = ouShadow.eye.xyz + (ouShadow.rayBase.xyz + uv.x * ouShadow.rayU.xyz + uv.y * ouShadow.rayV.xyz) / gl_FragCoord.w;
    vec3 n = cross(dFdx(ouP), dFdy(ouP));
    ouN = dot(n, n) > 0.0 ? normalize(n) : vec3(0.0, 0.0, 1.0);
    if (dot(ouN, ouShadow.eye.xyz - ouP) < 0.0) ouN = -ouN;
#if defined(OU_PREPASS)
    return 1.0;
#elif defined(OU_RT)
    return sunLit ? ouSunVisibility(ouP, ouN, true, true) : 1.0;
#else
    return sunLit ? ouSunVisibility(ouP, ouN, true, false) : 1.0;
#endif
}
// Screen-space AO factor of a translated program (ShaderTranslate scales its ambient / indirect registers by it: g_Ambient
// c15, IrradianceState c70-c76, light-map scales c148 / c149; never SunLight or the light slots). ouAo's depth match
// limits it to the pre-passed opaque surfaces.
#ifdef OU_PREPASS
float ouAoBegin() { return 1.0; } // the map is built from this pass
#else
float ouAoBegin() { return ouAo(); }
#endif
// Environment cube lookup of a translated program (ShaderTranslate, Tex on a cube sampler) along r: with RT reflections
// the scene a ray from the surface finds along r, shaded as the water's mirror image (ouRtHit / ouRtLit); the cube where
// the ray leaves the scene (sky), without RT, and for lookups that are no reflection off this surface.
// Glass (the blended draws the backend gives this variant, VkRenderer OrigDraw::glass) mirrors the scene. The opaque
// ones are rough gloss (paint, stone, metal), no mirrors, and their reflection weight is authored for their own cube
// (a co_yacht material weighs it 24.5x; its walls mirrored the cabin's picture frames): they show no image, only
// what close things block of the cube's light (the hit fades into the cube with its distance, kGloss, and is never
// brighter than the cube).
// shortcut: one roughness for all opaque materials; pass each material's fitted Phong exponent and jitter the ray in
// its lobe if polished ones need a real image.
#if defined(OU_RT) && !defined(OU_PREPASS)
OU_DEFINE_LIGHT_AT(ouLightAt, ouFrame, ouAttenMap)
OU_DEFINE_CACHE_AT(ouCacheAt, ouShadow.probes, ouProbeA, ouProbeB)
// What a reflection ray's hit at h shows (normal n and col = texture x vertex colour from ouRtHit), lit as the raster pass
// lights such a surface: the sun (in units with one) with a shadow ray, every light of the table, the strongest of them
// with a shadow ray (the raster pass shadows only its few shadow lights too; no noise in a mirror image), and the
// larger of the unit's ambient colour and the probe volume's light, the two estimates of its indirect light.
// shortcut: no light map at the hit (the ray tracing set holds one texture a surface); bind the light maps if
// baked-lit rooms mirror too dark.
vec3 ouRtLitTable(vec3 h, vec3 n, vec3 col) {
    if (dot(n, n) < 0.5) return col + ouRtEmit;
    vec3 o = h + n * (2.0 + 2.0e-4 * distance(h, ouShadow.eye.xyz)), sum = vec3(0.0), sel = vec3(0.0), selPos = vec3(0.0);
    float ndl = dot(n, ouShadow.sun.xyz);
    if (ndl > 0.0 && (ouFrame.bools.y & 64u) != 0u) sum = ouFrame.ps[212].rgb * (ndl * ouVisible(o, ouShadow.sun.xyz));
    float wSel = 0.0;
    uvec2 lights = ouShadow.lit.xy & ouLightsNear(h);
    for (uint k = 0u; k < 2u; ++k) {
        uint bits = lights[k];
        while (bits != 0u) {
            int b = findLSB(bits);
            bits &= bits - 1u;
            vec3 lp;
            vec3 c = ouLightAt(k * 32u + uint(b), h, n, lp);
            float w = dot(c, vec3(0.3, 0.6, 0.1));
            sum += c;
            if (w > wSel) wSel = w, sel = c, selPos = lp;
        }
    }
    if (wSel > 0.0) {
        vec3 toLight = selPos - o;
        float len = length(toLight);
        if (len > kOuLightClear + 1.0) sum -= sel * (1.0 - ouVisibleWithin(o, toLight / len, len - kOuLightClear, vec2(0.0), kOuMaskSun));
    }
    return col * (sum + max(ouFrame.ps[15].rgb, pow(ouCacheAt(h, n), vec3(1.0 / 2.2)))) + ouRtEmit;
}
#endif
vec4 ouEnvRefl(vec4 cube, vec3 r) {
#if defined(OU_RT) && !defined(OU_PREPASS)
    if (ouShadow.screen.z < 2.0 || gl_HelperInvocation || !ouRayInputsFinite(ouP, ouN) || !(dot(r, r) > 1.0e-8) || !(dot(r, r) < 1.0e30)) return cube;
    vec3 d = normalize(r);
    if (ouShadow.lights.w == 12u) ouDbgCol = vec3(dot(d, reflect(normalize(ouP - ouShadow.eye.xyz), ouN)) * 0.5 + 0.5); // OU_RT_DEBUG 12
    if (dot(d, ouN) < 0.05) return cube; // into the surface (a bumped normal at a grazing view)
    // Contact reflections: surfaces within kReach of the eye show what lies within kRay of them, fading into the cube
    // by exp(-t / kGloss) (these materials cover whole levels with a faint sheen: unbounded rays through foliage cost
    // 10 ms in l4_temple for it).
    const float kReach = 2500.0;
    // Mirror: blended and not additive (OriginalShading fillMaterial: fixedParams.w 8 opaque, 2 additive).
    // OU_RT_DEBUG 13: the mirror image on every material, for A/B.
    bool mirror = (int(ouMat.fixedParams.w) & 10) == 0 || ouShadow.lights.w == 13u;
    float kRay = mirror ? kReach : 240.0, kGloss = mirror ? 1.0e9 : 60.0;
    // Glass mirrors at any distance (few pixels; the yacht's windscreen switched its reflection on as Lara came near).
    float dist = distance(ouP, ouShadow.eye.xyz), eyeDist = mirror ? 0.0 : dist;
    if (eyeDist >= kReach) return cube;
    vec3 o = ouP + ouN * (2.0 + 2.0e-4 * dist), col, hn;
    ouRtReach = kRay;
    ouRtRough = mirror ? 0.0 : 0.15;
    float t = ouRtHit(o, d, col, hn);
    ouRtReach = kOuTMax;
    ouRtRough = 0.0;
    if (t < 0.0) return cube;
    float near = (1.0 - smoothstep(0.75 * kReach, kReach, eyeDist)) * exp(-t / kGloss) * (1.0 - smoothstep(0.75 * kRay, kRay, t));
    // Without this frame's light table: the generic sun shading, x 2 (ouRtWater's gain under these programs).
    vec3 lit = ouShadow.lit.z != 0u ? ouRtLitTable(o + d * t, hn, col) : ouRtLit(o + d * t, hn, col) * 2.0;
    return vec4(mix(cube.rgb, min(lit, mirror ? vec3(1.0) : cube.rgb), near), cube.a);
#else
    return cube;
#endif
}
// Ray-traced bounced light of a translated program: ShaderTranslate adds it to the program's ambient light (g_Ambient
// c15, or the constant term c76 of its probe SH), so the program's own albedo, light-map-free shading and fog apply to it
// as to tru.exe's ambient term. Programs with no ambient register take it in ouSunEnd instead.
bool ouGiTaken = false;
#if defined(OU_RT) && !defined(OU_PREPASS)
vec3 ouGiBegin() { ouGiTaken = true; return ouGi(); }
#else
vec3 ouGiBegin() { return vec3(0.0); }
#endif
// Local-light shadows (OU_RT with ouShadow.lights.z rays): visibility of the object's light slots `slots` (bit s: the
// program reads slot s's colour, which ShaderTranslate scales by vis[s]) from ouP, after ouSunBegin. tru.exe gives its
// shadow lights (DTP +0x144C, scene::Light::shadow) shadow maps in slots 0-2 (0x5042B0); here the first 4 slots of the
// light set (strongest first, original::lightSet) whose light is a shadow light trace, where the light reaches ouP
// (inside its radius, in front of the spot's cone and of the face). Uniform control flow: slot / light tests are per
// draw, the per-pixel ones only gate the traced value.
void ouLightsBegin(uint slots, out float vis[6]) {
    for (int s = 0; s < 6; ++s) vis[s] = 1.0;
#ifdef OU_RT
    const int rays = int(ouShadow.lights.z & 255u);
    if (rays == 0) return;
    // The frame's screen shadow lights (ouShadow.lights.z: 3 table indices of 6 bits from bit 8, their count from bit
    // 26) are in the visibility map for the surfaces it holds; the others trace here.
    bool mapped = (int(ouShadow.screen.w) & 16) != 0 && ouVisMapped();
    uvec3 mapLight = (uvec3(ouShadow.lights.z) >> uvec3(8u, 14u, 20u)) & 63u;
    uint mapCount = mapped ? ouShadow.lights.z >> 26u : 0u;
    for (int s = 0; s < 4; ++s) { // ponytail: 4-light budget (slots 4-5 stay unshadowed); raise with the ray budget
        uint i = OU_LIGHT(s);
        if ((slots >> uint(s) & 1u) == 0u || i > 63u || ((i < 32u ? ouShadow.lights.x >> i : ouShadow.lights.y >> (i - 32u)) & 1u) == 0u)
            continue;
        // Light registers (original::fillLights): R0 the spot apex, R1 direction, R2 (1 / radius, 0, -apex / radius),
        // R3 (cone scale, cone bias, apex plane); the light itself sits apex units ahead of R0.
        vec4 r0 = ouFrame.lights[i * 13u], r1 = ouFrame.lights[i * 13u + 1u], r2 = ouFrame.lights[i * 13u + 2u], r3 = ouFrame.lights[i * 13u + 3u];
        vec3 lp = r0.xyz - r1.xyz * (r2.z / r2.x), fromApex = ouP - r0.xyz;
        float d = length(fromApex);
        int k = mapCount > 0u && i == mapLight.x ? 1 : mapCount > 1u && i == mapLight.y ? 2 : mapCount > 2u && i == mapLight.z ? 3 : 0;
        if (k != 0 && ouVisEdge[k] != 0.0) k = 0; // a sharp edge of this light's shadow: traced here
        bool traces = k == 0 && !gl_HelperInvocation && ouRayInputsFinite(ouP, ouN) && ouRayInputsFinite(lp, vec3(0.0)) && d > 1.0 &&
                      d * r2.x + r2.z < 1.0 && dot(fromApex / d, r1.xyz) * r3.x + r3.y > 0.0; // faces turned from it too: ouSelfSkip
        float w = ouQuadSum(traces ? 1.0 : 0.0);
        float v = ouQuadSum(traces ? ouRtLight(ouP, ouN, lp, (int(ouShadow.screen.w) & 16) != 0 ? 1 : rays, 0.37 * float(s)) : 0.0); // one ray: as the sun's
        vis[s] = k != 0 ? ouVisNow[k] : w > 0.0 ? v / w : 1.0;
    }
#endif
}
// After the program: RT water reflections on materials the backend flags reflective (fixedParams.w bit 2); RT AO /
// sun bounce on the rest (the ray-traced variant draws only opaque, pre-passed submeshes and reflective ones); the
// Enhanced snow layer on the non-reflective ones.
vec4 ouSunEnd(vec4 c) {
#ifdef OU_PREPASS
    vec3 n = dot(ouPrepassNormal, ouPrepassNormal) > 1.0e-6 ? normalize(ouPrepassNormal) : ouN;
    ouPrepassOut = ouOctEncode(dot(n, ouN) < 0.0 ? -n : n); // the side facing the viewer (two-sided meshes)
    return c;
#else
#ifdef OU_RT
    if ((int(ouMat.fixedParams.w) & 4) != 0 && ouShadow.screen.z >= 2.0) return ouRtWater(c, ouP, ouN, true, 2.0);
    // ponytail: a program with no ambient register (light baked into vertex colours / textures) has no light sum to
    // add to; its output stands in for its albedo. Exact once such programs' albedo is separated.
    if ((int(ouMat.fixedParams.w) & 4) == 0 && !ouGiTaken) c.rgb = ouIndirect(c.rgb);
#endif
    if ((int(ouMat.fixedParams.w) & 4) == 0) c = ouSnowApply(c, ouP, ouN);
#ifdef OU_RT
    if (ouDbgCol.x >= 0.0) c.rgb = mix(c.rgb, ouDbgCol, 0.8);
    // OU_RT_DEBUG 7: the ray-traced bounced light arriving at the surface alone (before its albedo); 8: the AO factor.
    if (ouShadow.lights.w == 7u) c.rgb = ouGi();
    if (ouShadow.lights.w == 8u) c.rgb = vec3(ouAo());
#endif
    return c;
#endif
}
#endif
