#include "render/RenderCommon.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>

#include <algorithm>
#include <cmath>
#include <string_view>

#include <SDL3/SDL.h>
#include <glm/gtc/matrix_access.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

namespace ou::render {

std::vector<uint8_t> buildFontAtlas() {
    std::vector<uint8_t> out(kAtlasW * kAtlasH, 0);
    SDL_Surface* surf = SDL_CreateSurface(kAtlasW, kAtlasH, SDL_PIXELFORMAT_RGBA32);
    if (!surf) return out;
    if (SDL_Renderer* r = SDL_CreateSoftwareRenderer(surf)) {
        SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
        SDL_RenderClear(r);
        SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
        for (int c = 32; c < 127; ++c) {
            const char s[2] = {static_cast<char>(c), 0};
            int i = c - 32;
            SDL_RenderDebugText(r, float(i % kAtlasCols * kGlyph), float(i / kAtlasCols * kGlyph), s);
        }
        SDL_RenderPresent(r);
        const auto* px = static_cast<const uint8_t*>(surf->pixels);
        for (int y = 0; y < kAtlasH; ++y)
            for (int x = 0; x < kAtlasW; ++x) out[y * kAtlasW + x] = px[y * surf->pitch + x * 4];
        SDL_DestroyRenderer(r);
    }
    SDL_DestroySurface(surf);
    return out;
}

std::vector<TextVertex> buildOverlayVertices(Viewport vp, std::span<const std::string> lines, std::span<const TextVertex> ui) {
    const float scale = float(std::max(1, vp.height / 800)); // 2x glyphs on 1440p+ / 4K
    const float g = kGlyph * scale, lineH = g + 2 * scale, pad = 4 * scale;
    std::vector<TextVertex> v(ui.begin(), ui.end());
    auto quad = [&](float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, uint32_t c) {
        v.insert(v.end(), {{x0, y0, u0, v0, c}, {x1, y0, u1, v0, c}, {x1, y1, u1, v1, c},
                           {x0, y0, u0, v0, c}, {x1, y1, u1, v1, c}, {x0, y1, u0, v1, c}});
    };
    float y = pad;
    for (const auto& raw : lines) {
        bool hi = !raw.empty() && raw[0] == '!';
        std::string_view s = hi ? std::string_view(raw).substr(1) : std::string_view(raw);
        uint32_t color = hi ? 0xFF40C0FFu : 0xFFFFFFFFu; // 0xAABBGGRR: amber / white
        quad(pad - 2 * scale, y - scale, pad + s.size() * g + 2 * scale, y + g + scale, -1, -1, -1, -1, 0xA0000000u);
        float x = pad;
        for (char ch : s) {
            int i = (ch >= 32 && ch < 127) ? ch - 32 : '?' - 32;
            float u0 = float(i % kAtlasCols * kGlyph) / kAtlasW, v0 = float(i / kAtlasCols * kGlyph) / kAtlasH;
            quad(x, y, x + g, y + g, u0, v0, u0 + float(kGlyph) / kAtlasW, v0 + float(kGlyph) / kAtlasH, color);
            x += g;
        }
        y += lineH;
    }
    return v;
}

size_t blockBytes(scene::PixelFormat format) {
    switch (format) {
    case scene::PixelFormat::BC1: return 8;
    case scene::PixelFormat::BC2:
    case scene::PixelFormat::BC3: return 16;
    default: return 0;
    }
}

uint32_t usableMips(const scene::TextureData& t, std::string& problem) {
    if (t.mips.empty() || t.mips[0].width == 0 || t.mips[0].height == 0) { problem = "no mip 0"; return 0; }
    const size_t block = blockBytes(t.format);
    const uint32_t w0 = t.mips[0].width, h0 = t.mips[0].height;
    uint32_t levels = 0;
    for (const auto& m : t.mips) {
        uint32_t w = std::max(1u, w0 >> levels), h = std::max(1u, h0 >> levels);
        size_t expect = (block ? size_t((w + 3) / 4) * ((h + 3) / 4) * block : size_t(w) * h * 4) * (t.cube ? 6 : 1);
        if (m.width != w || m.height != h || m.data.size() != expect) break;
        ++levels;
    }
    if (levels == 0) problem = "mip 0 size does not match its dimensions";
    else if (levels < t.mips.size())
        problem = "using " + std::to_string(levels) + " of " + std::to_string(t.mips.size()) + " mips (bad chain)";
    return levels;
}

Bounds meshBounds(const scene::MeshData& m) {
    const glm::mat4 t = glm::make_mat4(m.transform);
    Bounds b;
    for (const auto& v : m.vertices) {
        const glm::vec3 p(t * glm::vec4(v.position[0], v.position[1], v.position[2], 1.0f));
        b.lo = glm::min(b.lo, p);
        b.hi = glm::max(b.hi, p);
    }
    return b;
}

std::vector<uint32_t> detailCasterIndices(const scene::MeshData& m, float maxSize) {
    std::vector<uint32_t> out, parent;
    std::unordered_map<uint64_t, uint32_t> welded; // quantised position -> vertex set
    const auto find = [&](uint32_t i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    for (const scene::SubMesh& s : m.submeshes) {
        if (s.castsShadow || s.blend != scene::Blend::Opaque || s.alphaRef != 0 || s.exterior || s.shadowOnly || s.indexCount < 3 ||
            uint64_t(s.firstIndex) + s.indexCount > m.indices.size())
            continue;
        const std::span<const uint32_t> idx(m.indices.data() + s.firstIndex, s.indexCount / 3 * 3);
        parent.clear(), welded.clear();
        std::vector<uint32_t> set(idx.size()); // per corner: its welded vertex
        std::vector<Bounds> bounds;
        for (size_t i = 0; i < idx.size(); ++i) {
            if (idx[i] >= m.vertices.size()) return {};
            const float* p = m.vertices[idx[i]].position;
            const auto q = [](float x) { return uint64_t(int64_t(std::lround(x * 8.0f)) & 0x1FFFFF); }; // 1/8 unit
            const auto [it, added] = welded.try_emplace(q(p[0]) | q(p[1]) << 21 | q(p[2]) << 42, uint32_t(parent.size()));
            if (added) parent.push_back(it->second);
            set[i] = it->second;
        }
        for (size_t t = 0; t < idx.size(); t += 3) {
            const uint32_t a = find(set[t]);
            parent[find(set[t + 1])] = a, parent[find(set[t + 2])] = a;
        }
        bounds.assign(parent.size(), {});
        for (size_t i = 0; i < idx.size(); ++i) {
            Bounds& b = bounds[find(set[i])];
            const glm::vec3 p(m.vertices[idx[i]].position[0], m.vertices[idx[i]].position[1], m.vertices[idx[i]].position[2]);
            b.lo = glm::min(b.lo, p), b.hi = glm::max(b.hi, p);
        }
        for (size_t t = 0; t < idx.size(); t += 3) {
            const glm::vec3 size = bounds[find(set[t])].hi - bounds[find(set[t])].lo;
            if (std::max({size.x, size.y, size.z}) <= maxSize) out.insert(out.end(), {idx[t], idx[t + 1], idx[t + 2]});
        }
    }
    return out;
}

Bounds sceneBounds(const scene::SceneData& scene) {
    Bounds b;
    for (const auto& m : scene.meshes) {
        const Bounds mb = meshBounds(m);
        b.lo = glm::min(b.lo, mb.lo);
        b.hi = glm::max(b.hi, mb.hi);
    }
    return b;
}

glm::vec3 sunToward(const scene::Environment& env) {
    const glm::vec3 d(env.sunDirection[0], env.sunDirection[1], env.sunDirection[2]);
    return env.valid && env.sun && glm::dot(d, d) > 1e-12f ? -glm::normalize(d) : kSunDirection;
}

bool outsideOrtho(const glm::mat4& viewProj, glm::vec3 center, float radius) {
    for (int i = 0; i < 2; ++i) {
        const glm::vec3 row(viewProj[0][i], viewProj[1][i], viewProj[2][i]);
        const float d = glm::dot(row, center) + viewProj[3][i], e = radius * glm::length(row) + 1e-3f;
        if (d - e > 1.0f || d + e < -1.0f) return true;
    }
    return false;
}

bool outsideClip(const glm::mat4& m, glm::vec3 center, float radius) {
    const glm::vec4 x = glm::row(m, 0), y = glm::row(m, 1), z = glm::row(m, 2), w = glm::row(m, 3);
    for (const glm::vec4& plane : {w + x, w - x, w + y, w - y, z, w - z})
        if (glm::dot(glm::vec3(plane), center) + plane.w < -radius * glm::length(glm::vec3(plane))) return true;
    return false;
}

CullView cullView(const glm::mat4& viewProjD3D, const Camera& camera, float height) {
    return {viewProjD3D, camera.position, 0.5f * height / std::tan(glm::radians(camera.verticalFovDeg) * 0.5f)};
}

bool culled(const Culling& c, const CullView& v, glm::vec3 center, float radius, bool exterior) {
    // The spheres are rounded floats at world coordinates up to 1e5: a tenth of a unit covers it.
    if (c.frustum && outsideClip(v.viewProjD3D, center, radius * 1.001f + 0.1f)) return true;
    if (exterior || (c.maxDistance <= 0 && c.minPixels <= 0)) return false;
    const float d = glm::distance(center, v.eye);
    if (c.maxDistance > 0 && d - radius > c.maxDistance) return true;
    return c.minPixels > 0 && d > radius && 2.0f * radius * v.pixels < c.minPixels * d;
}

glm::mat4 shadowViewProj(const Camera& camera, float aspect, const Bounds& scene, glm::vec3 toSun, float sliceNear, float sliceFar) {
    // Bounding sphere of the view frustum slice; a sphere keeps the box size fixed while the camera
    // turns, which together with texel snapping keeps shadow edges stable.
    const glm::mat4 proj = camera.projection(aspect);
    const glm::mat4 invViewProj = glm::inverse(proj * camera.view());
    auto ndcZ = [&](float d) { // perspective depth of view distance d
        const glm::vec4 c = proj * glm::vec4(0, 0, -std::clamp(d, camera.nearZ, camera.farZ), 1);
        return c.z / c.w;
    };
    const float z0 = ndcZ(sliceNear), z1 = ndcZ(sliceFar);
    glm::vec3 corners[8];
    glm::vec3 center(0.0f);
    for (int i = 0; i < 8; ++i) {
        const glm::vec4 p = invViewProj * glm::vec4(i & 1 ? 1 : -1, i & 2 ? 1 : -1, i & 4 ? z1 : z0, 1);
        corners[i] = glm::vec3(p) / p.w;
        center += corners[i] / 8.0f;
    }
    float radius = 0;
    for (const auto& c : corners) radius = std::max(radius, glm::length(c - center));
    radius = std::ceil(radius);

    const glm::vec3 up = std::abs(toSun.z) > 0.99f ? glm::vec3(1, 0, 0) : glm::vec3(0, 0, 1);
    const glm::mat4 lightView = glm::lookAt(glm::vec3(0), -toSun, up);
    glm::vec3 c = glm::vec3(lightView * glm::vec4(center, 1));
    const float texel = 2 * radius / float(kShadowMapSize);
    c.x = std::floor(c.x / texel) * texel;
    c.y = std::floor(c.y / texel) * texel;
    // Depth range: the whole scene along the light, plus the slice itself.
    float zMin = c.z - radius, zMax = c.z + radius;
    if (!scene.empty())
        for (int i = 0; i < 8; ++i) {
            const glm::vec3 p(i & 1 ? scene.hi.x : scene.lo.x, i & 2 ? scene.hi.y : scene.lo.y, i & 4 ? scene.hi.z : scene.lo.z);
            const float z = (lightView * glm::vec4(p, 1)).z;
            zMin = std::min(zMin, z), zMax = std::max(zMax, z);
        }
    // View space looks down -z: near = -zMax, far = -zMin.
    return glm::ortho(c.x - radius, c.x + radius, c.y - radius, c.y + radius, -zMax - 1.0f, -zMin + 1.0f) * lightView;
}

SunShadow sunShadow(const Camera& camera, Viewport vp, const Bounds& scene, glm::vec3 toSun, bool vulkanY, bool shadows,
                    int rtMode, int rays) {
    SunShadow s;
    const float aspect = vp.height > 0 ? float(vp.width) / float(vp.height) : 1.0f;
    // GL clip -> [0, 1]^3: tile uv (both APIs render the map with an upright viewport) and depth.
    const glm::mat4 bias = glm::translate(glm::mat4(1), glm::vec3(0.5f)) * glm::scale(glm::mat4(1), glm::vec3(0.5f));
    for (int c = 0; c < kShadowCascades; ++c) {
        s.lightViewProj[c] = shadowViewProj(camera, aspect, scene, toSun, c ? kCascadeEnd[c - 1] : camera.nearZ, kCascadeEnd[c]);
        s.block.cascade[c] = bias * s.lightViewProj[c];
    }
    // Camera ray through window uv: view depth w (= 1 / gl_FragCoord.w) times right/up/forward offsets.
    const glm::mat4 invView = glm::inverse(camera.view());
    const glm::vec3 right(invView[0]), up(invView[1]), forward = -glm::vec3(invView[2]);
    const float tanY = std::tan(glm::radians(camera.verticalFovDeg) * 0.5f), tanX = tanY * aspect, sy = vulkanY ? -1.0f : 1.0f;
    // ndc x = 2u - 1, ndc y = sy (2v - 1), minus the FSR jitter the projection adds (Camera::jittered): without it the
    // reconstructed point leaves the surface by the jitter times the slope, and grazing faces shadowed themselves
    // in some jitter phases only (whole triangles flickering on the l2_cliffclimb cliffs).
    s.block.rayBase = glm::vec4(forward - (1 + camera.jitter.x) * tanX * right - (sy + camera.jitter.y) * tanY * up, 0);
    s.block.rayU = glm::vec4(2 * tanX * right, 0);
    s.block.rayV = glm::vec4(2 * sy * tanY * up, 0);
    s.block.sun = glm::vec4(toSun, shadows ? 1.0f : 0.0f);
    s.block.eye = glm::vec4(camera.position, float(rays));
    s.block.screen = glm::vec4(vp.width ? 1.0f / float(vp.width) : 0.0f, vp.height ? 1.0f / float(vp.height) : 0.0f, float(rtMode), 0);
    return s;
}

const char* sunGlsl() {
    return
#include "sun_glsl.inc"
        ;
}

std::string originalPixelSource(const std::string& translated, bool vulkan, bool rt, bool prepass) {
    std::string head = "#define OU_SUN 1\n";
    if (vulkan) head += "#define OU_SHADOW_SET 2\n";
    if (prepass) head += "#define OU_PREPASS 1\n";
    if (rt)
        head += "#extension GL_EXT_ray_query : require\n#extension GL_EXT_buffer_reference : require\n"
                "#extension GL_EXT_nonuniform_qualifier : require\n"
                "#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require\n#define OU_RT 1\n#define OU_RT_SET 3\n";
    std::string s = translated;
    if (rt && s.starts_with("#version 450")) s.replace(9, 3, "460"); // GL_EXT_ray_query needs GLSL 4.60
    s.insert(s.find('\n') + 1, head); // after #version
    return s + sunGlsl();
}

std::string originalPrepassVertex(const std::string& translated) {
    std::string s = translated;
    s.insert(s.find('\n') + 1, "#define OU_PREPASS 1\n"); // after #version
    return s;
}

std::string rtSummary(const RtStatus& s, RayTracing requested, int rays) {
    static constexpr const char* kModes[] = {"off", "shadows", "full (shadows + water reflections)"};
    static constexpr const char* kAo[] = {"AO off", "AO CORTAO", "AO ray traced"};
    std::string line = std::string(kAo[size_t(s.ao)]) + " | RT " + kModes[size_t(requested)];
    if (!s.supported)
        return line + " | unsupported" + (s.reason.empty() ? "" : " (" + s.reason + ")") +
               (requested != RayTracing::Off ? " -> shadow map" : "");
    if (requested != RayTracing::Off)
        line += " | " + std::to_string(rays) + " ray(s)/px" + (s.reflections ? " | reflections" : "") + (s.active ? "" : " | NOT ACTIVE");
    if (s.gi) line += " | sun GI";
    line += " | " + std::to_string(s.blas) + " BLAS, " + std::to_string(s.geometries) + " geometries, " +
           std::to_string(s.instances) + " instances (" + std::to_string(s.waterInstances) + " water, " +
           std::to_string(s.lodHidden) + " LOD-masked) | TLAS builds " +
           std::to_string(s.tlasBuilds) + " updates " + std::to_string(s.tlasUpdates) + " | BLAS builds " +
           std::to_string(s.blasBuilds) + " refits " + std::to_string(s.blasRefits) + " rebuilds " +
           std::to_string(s.blasRebuilds) + (s.lights ? " | local-light shadows" : "");
    static constexpr const char* kProfiles[] = {"quality", "balanced", "high_refresh"};
    if (s.active) line += std::string(" | profile ") + kProfiles[size_t(s.profile)]; // last: game_vulkan_rt_smoke greps the prefix
    return line;
}

std::unique_ptr<Renderer> selectRenderer(std::string_view name, const std::function<std::unique_ptr<Renderer>(bool)>& create,
                                         std::string& chosen, std::string& note, std::string& error) {
    if (name != "auto" && name != "opengl" && name != "vulkan") {
        error = "renderer must be auto, opengl or vulkan, got " + std::string(name);
        return nullptr;
    }
    if (name != "opengl") {
        auto r = create(true);
        if (r && r->preWindowSetup(error)) {
            chosen = "vulkan";
            return r;
        }
        if (name == "vulkan") return nullptr;
        note = "Vulkan unavailable (" + error + "), falling back to OpenGL";
        error.clear();
    }
    auto r = create(false);
    if (!r || !r->preWindowSetup(error)) return nullptr;
    chosen = "opengl";
    return r;
}

namespace {
using Rect = glm::vec4; // NDC x0, y0, x1, y1
constexpr Rect kNoRect{1, 1, -1, -1}, kScreen{-1, -1, 1, 1};
bool emptyRect(Rect r) { return r.x >= r.z || r.y >= r.w; }
Rect intersect(Rect a, Rect b) { return {std::max(a.x, b.x), std::max(a.y, b.y), std::min(a.z, b.z), std::min(a.w, b.w)}; }
Rect unite(Rect a, Rect b) {
    if (emptyRect(a)) return b;
    if (emptyRect(b)) return a;
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.z, b.z), std::max(a.w, b.w)};
}
// Screen bounds of a world-space quad: the polygon clipped to the near plane (z >= -w), projected, kept on screen.
Rect projectQuad(const glm::mat4& viewProj, const glm::vec3 (&quad)[4]) {
    glm::vec4 c[4];
    for (int i = 0; i < 4; ++i) c[i] = viewProj * glm::vec4(quad[i], 1.0f);
    glm::vec2 lo(1e30f), hi(-1e30f); // stays inverted (empty) when the whole quad is behind the near plane
    auto add = [&](glm::vec4 p) { lo = glm::min(lo, glm::vec2(p) / p.w), hi = glm::max(hi, glm::vec2(p) / p.w); };
    for (int i = 0; i < 4; ++i) {
        const glm::vec4 a = c[i], b = c[(i + 1) % 4];
        const float da = a.z + a.w, db = b.z + b.w;
        if (da >= 0) add(a);
        if ((da >= 0) != (db >= 0)) add(a + (b - a) * (da / (da - db)));
    }
    return intersect(Rect(lo, hi), kScreen);
}
} // namespace

std::vector<UnitClip> portalClips(std::span<const PortalUnit> units, size_t cameraUnit, size_t currentUnit, const Camera& camera,
                                  float aspect) {
    if (cameraUnit >= units.size()) return {};
    const glm::mat4 viewProj = camera.projection(aspect) * camera.view();
    const glm::vec3 eye = camera.position;
    const float inside = 2.0f * camera.nearZ; // closer to a portal than this, its quad may lie behind the near plane
    // [I] A camera behind one of its unit's portals and this close to the quad has gone through it (the third-person
    // camera trails Lara by a few hundred units); farther away it is only past the portal's plane, still in its unit.
    constexpr float kThrough = 1500.0f;
    auto near = [&](const glm::vec3& lo, const glm::vec3& hi, float d) {
        return glm::all(glm::greaterThanEqual(eye, lo - d)) && glm::all(glm::lessThanEqual(eye, hi + d));
    };
    std::vector<Rect> seen(units.size(), kNoRect);
    auto walk = [&](auto& self, size_t u, Rect rect, size_t depth) -> void {
        seen[u] = unite(seen[u], rect);
        if (depth >= units.size()) return;
        for (const auto& l : units[u].links) {
            if (l.to >= units.size()) continue;
            const float side = glm::dot(eye - l.quad[0], l.normal);
            glm::vec3 lo = l.quad[0], hi = l.quad[0];
            for (const auto& q : l.quad) lo = glm::min(lo, q), hi = glm::max(hi, q);
            Rect next;
            if (depth == 0 && (near(lo, hi, inside) || (side <= 0 && near(lo, hi, kThrough)))) next = kScreen; // in that unit
            else if (side <= 0) continue; // seen from behind
            else next = intersect(rect, projectQuad(viewProj, l.quad));
            if (!emptyRect(next)) self(self, l.to, next, depth + 1);
        }
    };
    walk(walk, cameraUnit, kScreen, 0);
    std::vector<UnitClip> out;
    out.reserve(units.size());
    for (size_t i = 0; i < units.size(); ++i)
        out.push_back({units[i].firstMesh, units[i].meshCount, {seen[i].x, seen[i].y, seen[i].z, seen[i].w}});
    // 0x5C5D46: an exterior terrain (group flag 0x10) draws only when its level is GameTracker +0x34 (0xE7F0BC, the current level).
    for (size_t i = 0; i < units.size(); ++i) {
        if (i == currentUnit) continue;
        const auto& ext = units[i].exteriorMeshes;
        for (size_t k = 0; k < ext.size();) {
            size_t n = 1;
            while (k + n < ext.size() && ext[k + n] == ext[k] + n) ++n;
            out.push_back({ext[k], uint32_t(n), {kNoRect.x, kNoRect.y, kNoRect.z, kNoRect.w}});
            k += n;
        }
    }
    return out;
}

int clipIndex(std::span<const UnitClip> clips, size_t mesh) {
    for (size_t i = clips.size(); i-- > 0;)
        if (mesh >= clips[i].firstMesh && mesh - clips[i].firstMesh < clips[i].meshCount) return int(i);
    return -1;
}

PixelRect clipPixels(const UnitClip& c, int width, int height, bool yDown) {
    const int x0 = std::max(0, int(std::floor((c.rect[0] + 1) * 0.5f * float(width))) - 1);
    const int x1 = std::min(width, int(std::ceil((c.rect[2] + 1) * 0.5f * float(width))) + 1);
    int y0 = std::max(0, int(std::floor((c.rect[1] + 1) * 0.5f * float(height))) - 1);
    int y1 = std::min(height, int(std::ceil((c.rect[3] + 1) * 0.5f * float(height))) + 1);
    if (yDown) { const int top = height - y1; y1 = height - y0; y0 = top; }
    if (clipHidden(c) || x1 <= x0 || y1 <= y0) return {};
    return {x0, y0, x1 - x0, y1 - y0};
}

} // namespace ou::render
