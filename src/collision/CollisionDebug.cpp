// Debug line emitters for level collision (CollisionDebug.hpp).
#include "collision/CollisionDebug.hpp"

#include <glm/geometric.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace ou::collision {
namespace {

constexpr int kCircle = 16;
constexpr float kTau = 6.2831853f;

void line(std::vector<DebugLine>& out, vec3 a, vec3 b, uint32_t c) { out.push_back({a, b, c}); }
vec3 place(const glm::mat4& m, vec3 p) { return vec3(m * glm::vec4(p, 1)); }
vec3 perpendicular(vec3 a) { return glm::normalize(glm::cross(a, std::abs(a.x) < 0.9f ? vec3(1, 0, 0) : vec3(0, 1, 0))); }
// Circle of `radius` round `centre` in the plane of unit vectors u, v; `from` .. `to` of a turn (arcs).
void arc(std::vector<DebugLine>& out, vec3 centre, vec3 u, vec3 v, float radius, float from, float to, uint32_t c) {
    const int n = std::max(2, int(std::ceil(kCircle * (to - from))));
    vec3 prev = centre + radius * (std::cos(kTau * from) * u + std::sin(kTau * from) * v);
    for (int i = 1; i <= n; ++i) {
        const float t = kTau * (from + (to - from) * float(i) / float(n));
        const vec3 p = centre + radius * (std::cos(t) * u + std::sin(t) * v);
        line(out, prev, p, c), prev = p;
    }
}
bool full(const std::vector<DebugLine>& out, size_t before, const DebugFilter& f) { return out.size() - before >= f.maxLines; }

} // namespace

uint32_t markupColor(uint8_t type) {
    // by markupTypeName: none, ledgegrab, jumplanding, enemydropdown, pole, vertpole, horizpole, zipline, railslide,
    // ladder, water, rope, cover, perch, balancebeam, pillar
    static constexpr std::array<uint32_t, 16> k{
        rgba(0xB0, 0xB0, 0xB0), rgba(0xFF, 0xE0, 0x20), rgba(0x60, 0xFF, 0x60), rgba(0xFF, 0x50, 0x50),
        rgba(0xFF, 0x90, 0x20), rgba(0xFF, 0xB0, 0x50), rgba(0xFF, 0x70, 0x00), rgba(0x20, 0xFF, 0xFF),
        rgba(0x80, 0xFF, 0xC0), rgba(0xB0, 0x70, 0x30), rgba(0x30, 0x80, 0xFF), rgba(0xE0, 0xC0, 0x90),
        rgba(0x90, 0x60, 0xFF), rgba(0xFF, 0x80, 0xC0), rgba(0xC0, 0xFF, 0x40), rgba(0xFF, 0xFF, 0xFF)};
    if (type < k.size()) return k[type];
    const uint32_t h = uint32_t(type) * 2654435761u;
    const auto ch = [&](int s) { return uint8_t(96u + ((h >> s) & 0x9Fu)); };
    return rgba(ch(8), ch(16), ch(24));
}

bool DebugFilter::near(vec3 p) const {
    if (radius <= 0) return true;
    const vec3 d = p - eye;
    return glm::dot(d, d) <= radius * radius;
}


bool DebugFilter::shows(std::span<const vec3> points) const {
    if (points.empty() || std::ranges::none_of(points, [&](vec3 p) { return near(p); })) return false;
    if (!clip) return true;
    unsigned outside = 0x3F; // bit per plane (-x, +x, -y, +y, -z, +z) all points are beyond
    for (const vec3 p : points) {
        const glm::vec4 c = *clip * glm::vec4(p, 1);
        unsigned out = 0;
        for (int axis = 0; axis < 3; ++axis) out |= (c[axis] < -c.w ? 1u : 0u) << (2 * axis) | (c[axis] > c.w ? 2u : 0u) << (2 * axis);
        if (!(outside &= out)) return true;
    }
    return false;
}

bool DebugFilter::shows(vec3 a, vec3 b, vec3 c) const {
    const vec3 p[3] = {a, b, c};
    return shows(std::span<const vec3>(p));
}
size_t terrainLines(const CollisionMesh& m, std::vector<DebugLine>& out, const DebugFilter& f) {
    const size_t before = out.size();
    for (const Face& face : m.faces) {
        if (full(out, before, f)) break;
        const vec3 a = m.vertices[face.v[0]], b = m.vertices[face.v[1]], c = m.vertices[face.v[2]];
        if (!f.shows(a, b, c)) continue;
        const uint32_t k = !m.terrainGroupIndexEnabled(face.group) ? debug_color::kDisabled
                           : (face.mask & kSolidMask)                ? debug_color::kSolid
                                                                     : debug_color::kPassable;
        line(out, a, b, k), line(out, b, c, k), line(out, c, a, k);
    }
    return out.size() - before;
}

size_t dynamicLines(std::span<const Dynamic> dynamics, std::vector<DebugLine>& out, const DebugFilter& f, uint32_t color) {
    const size_t before = out.size();
    const DebugFilter frustum{.clip = f.clip}; // per face: the shape's origin passed the radius
    for (const Dynamic& d : dynamics) {
        if (!d.shape || !f.near(vec3(d.transform[3]))) continue;
        for (const Face& face : d.shape->faces) {
            if (full(out, before, f)) return out.size() - before;
            vec3 p[3];
            for (int i = 0; i < 3; ++i) p[i] = place(d.transform, d.shape->vertices[face.v[i]]);
            if (f.clip && !frustum.shows(p[0], p[1], p[2])) continue;
            line(out, p[0], p[1], color), line(out, p[1], p[2], color), line(out, p[2], p[0], color);
        }
    }
    return out.size() - before;
}

size_t markupLines(std::span<const Markup> markup, std::vector<DebugLine>& out, const DebugFilter& f, bool boxes) {
    const size_t before = out.size();
    for (const Markup& m : markup) {
        if (full(out, before, f)) break;
        if (!f.shows(m.points)) continue;
        const uint32_t k = markupColor(m.type);
        for (size_t i = 1; i < m.points.size(); ++i) line(out, m.points[i - 1], m.points[i], k);
        crossLines(out, m.points[0], 12, k);
        if (boxes && m.boxMax != m.boxMin) boxLines(out, glm::mat4(1), m.centre + m.boxMin, m.centre + m.boxMax, k);
    }
    return out.size() - before;
}

size_t cameraLines(const CollisionMesh& m, std::vector<DebugLine>& out, const DebugFilter& f) {
    const size_t before = out.size();
    const auto record = [&](const CameraRecord& r) {
        if (r.pos.empty() || std::ranges::none_of(r.pos, [&](vec3 p) { return f.near(p); })) return;
        for (size_t i = 0; i < r.pos.size(); ++i) {
            if (i) line(out, r.pos[i - 1], r.pos[i], debug_color::kCamera);
            if (i < r.tangent.size() && glm::dot(r.tangent[i], r.tangent[i]) > 0)
                line(out, r.pos[i], r.pos[i] + 40.0f * glm::normalize(r.tangent[i]), debug_color::kCamera);
            crossLines(out, r.pos[i], 8, debug_color::kCamera);
        }
    };
    for (const CameraRecord& r : m.cameraRecords) {
        if (full(out, before, f)) return out.size() - before;
        record(r);
    }
    for (const Markup& mk : m.markup) {
        if (full(out, before, f)) return out.size() - before;
        if (!mk.camera || mk.points.empty() || mk.camera->pos.empty() || !f.near(mk.points[0])) continue;
        record(*mk.camera);
        line(out, mk.points[0], mk.camera->pos[0], debug_color::kCamera);
    }
    for (const FocusPoint& p : m.focusPoints) {
        if (full(out, before, f)) break;
        if (!f.near(p.pos)) continue;
        crossLines(out, p.pos, 30, debug_color::kFocus);
        if ((p.flags & 0x02) && p.radius > 0) arc(out, p.pos, vec3(1, 0, 0), vec3(0, 1, 0), p.radius, 0, 1, debug_color::kFocus);
    }
    return out.size() - before;
}

void boxLines(std::vector<DebugLine>& out, const glm::mat4& frame, vec3 lo, vec3 hi, uint32_t color) {
    vec3 c[8];
    for (int i = 0; i < 8; ++i) c[i] = place(frame, vec3(i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z));
    for (int i = 0; i < 8; ++i)
        for (int bit = 1; bit < 8; bit <<= 1)
            if (!(i & bit)) line(out, c[i], c[i | bit], color);
}

void sphereLines(std::vector<DebugLine>& out, vec3 centre, float radius, uint32_t color) {
    const vec3 x(1, 0, 0), y(0, 1, 0), z(0, 0, 1);
    arc(out, centre, x, y, radius, 0, 1, color), arc(out, centre, x, z, radius, 0, 1, color), arc(out, centre, y, z, radius, 0, 1, color);
}

void capsuleLines(std::vector<DebugLine>& out, vec3 a, vec3 b, float radius, uint32_t color) {
    const vec3 d = b - a;
    const vec3 w = glm::dot(d, d) > 0 ? glm::normalize(d) : vec3(0, 0, 1);
    const vec3 u = perpendicular(w), v = glm::cross(w, u);
    for (const vec3 c : {a, b, 0.5f * (a + b)}) arc(out, c, u, v, radius, 0, 1, color);
    for (const vec3 s : {u, v, -u, -v}) line(out, a + radius * s, b + radius * s, color);
    arc(out, b, u, w, radius, 0, 0.5f, color), arc(out, b, v, w, radius, 0, 0.5f, color);   // top cap
    arc(out, a, u, -w, radius, 0, 0.5f, color), arc(out, a, v, -w, radius, 0, 0.5f, color); // bottom cap
}

void crossLines(std::vector<DebugLine>& out, vec3 p, float size, uint32_t color) {
    for (int a = 0; a < 3; ++a) {
        vec3 d(0);
        d[a] = size;
        line(out, p - d, p + d, color);
    }
}

void probeLines(std::vector<DebugLine>& out, vec3 from, vec3 to, const Hit* hit, uint32_t color, uint32_t hitColor) {
    if (!hit) return line(out, from, to, color);
    line(out, from, hit->point, color);
    crossLines(out, hit->point, 10, hitColor);
    line(out, hit->point, hit->point + 40.0f * hit->normal, hitColor);
}

} // namespace ou::collision
