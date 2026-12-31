// Backend-free helpers shared by the GL and Vulkan renderers (no GPU API types here).
#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "render/Renderer.hpp"

namespace ou::render {

// 8x8 glyphs for ASCII 32..126 from SDL3's built-in debug font, in a 16x6-glyph R8 atlas.
constexpr int kGlyph = 8, kAtlasCols = 16, kAtlasRows = 6;
constexpr int kAtlasW = kGlyph * kAtlasCols, kAtlasH = kGlyph * kAtlasRows;
std::vector<uint8_t> buildFontAtlas();

// Triangle list of the text pass: `ui` (FrameOptions::ui) first, then the diagnostics overlay (leading '!' =
// highlighted line) on top.
std::vector<TextVertex> buildOverlayVertices(Viewport vp, std::span<const std::string> lines, std::span<const TextVertex> ui = {});

// Bytes per 4x4 block for BCn formats, 0 for uncompressed 4-byte-per-pixel formats.
size_t blockBytes(scene::PixelFormat format);
// Number of leading mips forming a valid chain (0 = unusable). `problem` describes any defect.
uint32_t usableMips(const scene::TextureData& t, std::string& problem);

// Fallback key light ("sun"), unit vector from the surface toward the light, for scenes whose unit has no sun light.
inline const glm::vec3 kSunDirection = glm::normalize(glm::vec3(-0.4f, -0.5f, 0.75f));
// Toward the unit's sun (Environment::sunDirection is the direction the light travels, c209) or kSunDirection.
glm::vec3 sunToward(const scene::Environment& env);
constexpr int kShadowMapSize = 2048;   // one cascade tile; the atlas is kShadowCascades tiles side by side
constexpr int kShadowCascades = 3;
inline constexpr float kCascadeEnd[kShadowCascades] = {1500.0f, 5000.0f, 16000.0f}; // view distance each cascade covers

struct Bounds {
    glm::vec3 lo{1e30f}, hi{-1e30f};
    bool empty() const { return lo.x > hi.x; }
};
// World-space bounds of every vertex of every mesh (mesh transforms applied).
Bounds sceneBounds(const scene::SceneData& scene);
// Bounds of mesh `m` in world space.
Bounds meshBounds(const scene::MeshData& m);
// RT detail casters (docs/RENDERING.md "Ray tracing"): tru.exe leaves most small props out of its shadow pass (the
// yacht's wheel and throttle levers, shelf clutter; SubMesh::castsShadow false), which reads as flat under ray-traced
// sun shadows. The triangles of `m`'s opaque non-caster submeshes whose connected piece (vertices welded by position)
// is at most `maxSize` units along every axis, as an index list: traced by sun and local-light shadow rays besides the
// original casters. Larger pieces (hulls, walls, ceilings the designers let the key lights shine through) stay out.
constexpr float kDetailCasterSize = 200.0f; // [I]
std::vector<uint32_t> detailCasterIndices(const scene::MeshData& m, float maxSize = kDetailCasterSize);

// Orthographic sun view-projection (GL clip convention, z in [-w, w]) fitted to the camera frustum slice
// [sliceNear, sliceFar], texel-snapped against shimmering; depth spans the whole scene so off-screen casters still cast.
glm::mat4 shadowViewProj(const Camera& camera, float aspect, const Bounds& scene, glm::vec3 toSun, float sliceNear, float sliceFar);
// True when the world-space sphere lies entirely outside x or y of an orthographic view-projection's clip volume
// ([-1, 1]): none of it can rasterise, so skipping its draw leaves the target unchanged (shadow cascades).
bool outsideOrtho(const glm::mat4& viewProj, glm::vec3 center, float radius);
// Same for any D3D clip volume (|x|, |y| <= w, 0 <= z <= w; perspective views: spot shadow maps).
bool outsideClip(const glm::mat4& viewProjD3D, glm::vec3 center, float radius);
// One camera view of a frame for culled(): `height` = its target's pixel rows. A mirrored view passes its own camera.
struct CullView {
    glm::mat4 viewProjD3D{1};
    glm::vec3 eye{0};
    float pixels = 0; // projected pixels of a unit length at distance 1
};
CullView cullView(const glm::mat4& viewProjD3D, const Camera& camera, float height);
// Whether FrameOptions::culling drops a mesh with this world bounding sphere from the view. `exterior`: the backdrop
// (SubMesh::exterior) keeps to the frustum test, its distance and size mean nothing.
bool culled(const Culling& c, const CullView& v, glm::vec3 center, float radius, bool exterior);

// std140 `OuShadow` block of src/render/sun.glsl (keep in step).
struct SunShadowBlock {
    glm::mat4 cascade[kShadowCascades]; // world -> tile uv (xy) + depth (z), [0, 1]
    glm::vec4 rayBase, rayU, rayV;      // fragment world = eye + (rayBase + u rayU + v rayV) / gl_FragCoord.w
    glm::vec4 sun;                      // toward the sun; w 1 = sun shadows on
    glm::vec4 eye;                      // camera position; w = shadow rays per pixel
    glm::vec4 screen;                   // 1 / width, 1 / height, ray tracing mode (0, 1 shadows, 2 full), 0
    // Local-light shadow rays (sun.glsl ouLightsBegin): x / y = shadow-light bits over the light table (env.lights 0-31 /
    // 32-63, scene::Light::shadow), z = rays per light and pixel (0 = off), w unused.
    glm::uvec4 lights{0};
    // For shading ray hits in the fragment programs (sun.glsl ouRtLitTable; the Vulkan renderer fills them): lit x / y =
    // lights of the table that can light a hit, z 1 = the table is this frame's; probes = the GI probe volume's first
    // world cell, w != 0: in use.
    glm::uvec4 lit{0};
    glm::ivec4 probes{0};
    // Enhanced snow layer (render/Snow.hpp, sun.glsl ouSnowApply), zero = off: snowMap = top-down map origin xy, 1 /
    // extent, 1 on; snowZ = map z low, z span, mask texel size, mask texels; snowLight = lit snow rgb, sparkle; laraSnow
    // = Lara's per-region coverage (fx::SnowCoat: head + shoulders, arms, torso, legs); laraBody = her feet xyz, height
    // (0 = no coat); snowFog = the frame's fog colour rgb, near; snowFogFar.x = far (the fog the translated programs use:
    // FrameOptions::fog, else the under-water / unit fog), so snow fogs like the surface it covers in every shader.
    glm::vec4 snowMap{0}, snowZ{0}, snowLight{0}, laraSnow{0}, laraBody{0}, snowFog{0}, snowFogFar{0};
};
static_assert(sizeof(SunShadowBlock) == kShadowCascades * 64 + 16 * 16);
struct SunShadow {
    glm::mat4 lightViewProj[kShadowCascades]; // per cascade tile, GL clip convention (backends remap z as needed)
    SunShadowBlock block;
};
// Cascaded sun shadow of a frame. `vulkanY`: gl_FragCoord.y runs down (Vulkan with the negative-height viewport).
SunShadow sunShadow(const Camera& camera, Viewport vp, const Bounds& scene, glm::vec3 toSun, bool vulkanY, bool shadows,
                    int rtMode, int rays);

// sun.glsl source, and a translated pixel shader (ShaderTranslate) with its OU_SUN hooks wired to it: Vulkan puts
// OuShadow in set 2 and (`rt`) the ray-tracing set in set 3; GL uses UBO binding 3 / texture unit 16.
const char* sunGlsl();
// `prepass`: the depth pre-pass variant (OU_PREPASS, no sun term): writes the octahedral world normal of the screen-space
// AO's normal target at location 0 instead of the colour (render/sun.glsl); pair it with originalPrepassVertex.
std::string originalPixelSource(const std::string& translated, bool vulkan, bool rt, bool prepass = false);
// A translated vertex shader's pre-pass variant (OU_PREPASS): adds the world normal output at location 14.
std::string originalPrepassVertex(const std::string& translated);

// Draw order: exterior submeshes first (SubMesh::exterior; the renderers clear the depth after them), then opaque
// submeshes in mesh order, then blended ones back to front by mesh centre distance from `eye` (the original game sorts
// its translucent pass; per-mesh granularity here); exterior ones are ordered the same way among themselves.
// Shadow-only submeshes (SubMesh::shadowOnly) are left out.
// `opacity`: per mesh (empty = all 1); meshes below 1 draw all their submeshes in the blended part, 0 not at all.
// `cull`: its slot in the Vulkan GPU culler (vkcull::Culler::add) for the view being drawn; kNone = drawn whole.
struct DrawRef { uint32_t mesh, sub, cull = ~0u; };
// The blend a submesh draws with at `opacity` (FrameOptions::meshOpacity): opaque materials alpha-blend while fading.
inline scene::Blend drawBlend(const scene::SubMesh& s, float opacity) {
    return opacity < 1 && s.blend == scene::Blend::Opaque ? scene::Blend::Alpha : s.blend;
}
// Whether a blended submesh writes depth (SubMesh::depthWrite); fading instances go to the translucent pass (0x50F7C0 cdc::PCRenderModelInstance::BuildDrawLists).
inline bool drawDepthWrite(const scene::SubMesh& s, float opacity) { return s.depthWrite && opacity >= 1; }
// Two-sided blended draws go out as two draws in a row, back faces then front faces (rendercap10: every two-sided
// translucent batch is a D3DCULL_CCW + D3DCULL_CW pair, the mirror view's flipped; BUGS OU-REN-011), so a mesh that
// overlaps itself (hair, cloth, foliage cards) blends its far side first. With back-face culling off: one draw.
inline bool drawSidesApart(const scene::SubMesh& s, float opacity, bool cullBackFaces) {
    return cullBackFaces && s.doubleSided && drawBlend(s, opacity) != scene::Blend::Opaque;
}
// FrameOptions::meshOpacity -> one value per mesh (out stays empty when nothing fades).
inline void meshOpacities(std::span<const MeshOpacity> list, size_t meshes, std::vector<float>& out) {
    out.clear();
    if (list.empty()) return;
    out.assign(meshes, 1.0f);
    for (const auto& m : list)
        if (m.mesh < meshes) out[m.mesh] = std::clamp(m.opacity, 0.0f, 1.0f);
}
// Batch LOD (scene::MeshData::lodNear / lodFar, tru.exe 0x50F7C0 cdc::PCRenderModelInstance::BuildDrawLists): GpuMesh .lodNear / .lodFar and .lodOffset = the model
// centre minus .center at upload. Meshes posed on the CPU (updateVertices moves .center) keep the offset, so the point
// follows the pose's translation [I: exact for static meshes; a turned pose drifts by the offset's turn].
template <class GpuMesh>
void setLod(GpuMesh& g, const scene::MeshData& m) {
    g.lodNear = m.lodNear, g.lodFar = m.lodFar;
    g.lodOffset = glm::vec3(g.model * glm::vec4(m.lodCentre[0], m.lodCentre[1], m.lodCentre[2], 1.0f)) - g.center;
}
template <class GpuMesh>
bool lodShown(const GpuMesh& g, glm::vec3 eye) {
    if (g.lodNear <= 0 && g.lodFar >= std::numeric_limits<float>::max()) return true;
    const float d = glm::distance(g.center + g.lodOffset, eye);
    return g.lodNear <= d && d <= g.lodFar;
}
template <class GpuMesh> // needs .center (glm::vec3), .submeshes (scene::SubMesh) and the setLod fields
void drawOrder(const std::vector<GpuMesh>& meshes, glm::vec3 eye, std::vector<DrawRef>& out, std::span<const float> opacity = {}) {
    out.clear();
    auto op = [&](uint32_t m) { return !lodShown(meshes[m], eye) ? 0.0f : m < opacity.size() ? opacity[m] : 1.0f; };
    auto dist = [&](const DrawRef& d) { const glm::vec3 v = meshes[d.mesh].center - eye; return glm::dot(v, v); };
    for (const bool exterior : {true, false}) {
        for (uint32_t m = 0; m < meshes.size(); ++m)
            for (uint32_t s = 0; s < meshes[m].submeshes.size(); ++s)
                if (meshes[m].submeshes[s].exterior == exterior && !meshes[m].submeshes[s].shadowOnly && drawBlend(meshes[m].submeshes[s], op(m)) == scene::Blend::Opaque)
                    out.push_back({m, s});
        const size_t blended = out.size();
        for (uint32_t m = 0; m < meshes.size(); ++m)
            for (uint32_t s = 0; s < meshes[m].submeshes.size(); ++s)
                if (meshes[m].submeshes[s].exterior == exterior && !meshes[m].submeshes[s].shadowOnly && op(m) > 0 &&
                    drawBlend(meshes[m].submeshes[s], op(m)) != scene::Blend::Opaque)
                    out.push_back({m, s});
        std::stable_sort(out.begin() + std::ptrdiff_t(blended), out.end(),
                         [&](const DrawRef& a, const DrawRef& b) { return dist(a) > dist(b); });
    }
}
// Number of exterior draws at the front of a drawOrder list.
template <class GpuMesh>
size_t exteriorCount(const std::vector<GpuMesh>& meshes, std::span<const DrawRef> order) {
    size_t n = 0;
    while (n < order.size() && meshes[order[n].mesh].submeshes[order[n].sub].exterior) ++n;
    return n;
}
// First blended draw among the `exterior` leading refs (drawOrder puts the opaque exterior first): renderers run the
// time of day's backdrop pass there, so the blended exterior (dome cards, clouds) covers its stars; `exterior` = none.
template <class GpuMesh, class Opacity>
size_t exteriorBlendStart(const std::vector<GpuMesh>& meshes, std::span<const DrawRef> order, size_t exterior, Opacity op) {
    size_t n = 0;
    while (n < exterior && drawBlend(meshes[order[n].mesh].submeshes[order[n].sub], op(order[n].mesh)) == scene::Blend::Opaque) ++n;
    return n;
}
// Exterior terrain follows the camera (FrameOptions::exteriorOrigin; tru.exe draws the exterior cell group translated
// by eye - origin, read from its terrain matrices under Wine): moves each exterior mesh's model and centre by the
// change of that shift since the last frame. Sky domes (SubMesh::followEye) shift by the eye itself. GpuMesh needs
// .model, .center, .submeshes and .exteriorShift (glm::vec3, zeroed whenever the model is reset).
template <class GpuMesh>
void followExterior(std::vector<GpuMesh>& meshes, glm::vec3 eye, const std::optional<glm::vec3>& origin) {
    const glm::vec3 terrain = origin ? eye - *origin : glm::vec3(0.0f);
    for (auto& m : meshes) {
        if (m.submeshes.empty() || !m.submeshes[0].exterior) continue;
        const glm::vec3 shift = m.submeshes[0].followEye ? eye : terrain;
        if (m.exteriorShift == shift) continue;
        const glm::vec3 d = shift - m.exteriorShift;
        m.model[3] += glm::vec4(d, 0.0f), m.center += d, m.exteriorShift = shift;
    }
}

// ---- Stream-unit portals (docs/RENDERING.md "Portal clipping") ----
// One loaded unit: its scene meshes and its portals to other loaded units (world space; `normal` points into this unit,
// as the StreamUnitPortal +0xF0 normal normals of l1_seatop, l1_cineseatop, l4_pool and l4_ragnarok_room do).
struct PortalUnit {
    struct Link { size_t to; glm::vec3 quad[4]; glm::vec3 normal; };
    uint32_t firstMesh = 0, meshCount = 0;
    std::vector<Link> links;
    std::vector<uint32_t> exteriorMeshes; // its exterior terrain's scene meshes (SubMesh::exterior: panoramas, sky domes)
};
// tru.exe binds every stream portal (0x5CEC60 STREAM_PreStreamIn / 0x5CF070 STREAM_BindPortal) as a cdc::ScenePortal of the unit's cell group: a neighbour
// is drawn only through its portal. From the camera's unit, depth first through the portals facing the camera, each
// unit gets the union of its portal paths' screen rects (projected quad bounds, intersected along the path). A camera
// in a portal of its own unit, or behind it within 1500 units of the quad, sees that neighbour whole; behind it farther
// away (past the plane only, as l1_seatop's sky portal to l1_cineseatop) the portal is back-facing. Unreached units are
// hidden. Only unit `currentUnit` (the game's current level, GameTracker +0x34 0xE7F0BC) draws its exterior terrain:
// 0x5C5B80 (the cell drawable test) refuses an entry whose terrain group has flag 0x10 unless the entry's level is that
// one, so a neighbour's panorama never shows through a portal. The clips of units 0..n-1 come first, in unit order;
// after them one hidden clip per run of a neighbour's exterior meshes, which clipIndex prefers.
std::vector<UnitClip> portalClips(std::span<const PortalUnit> units, size_t cameraUnit, size_t currentUnit, const Camera& camera,
                                  float aspect);
// Index into `clips` of scene mesh `mesh`, -1 when it is in no clip range; the last clip holding it wins.
int clipIndex(std::span<const UnitClip> clips, size_t mesh);
inline bool clipHidden(const UnitClip& c) { return c.rect[0] >= c.rect[2] || c.rect[1] >= c.rect[3]; }
struct PixelRect { int x = 0, y = 0, width = 0, height = 0; };
// Scissor of a clip on a width x height target, grown by a pixel; `yDown`: y from the top (Vulkan), else bottom (GL).
PixelRect clipPixels(const UnitClip& c, int width, int height, bool yDown);

} // namespace ou::render
