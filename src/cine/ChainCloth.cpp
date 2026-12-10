// tru.exe's chain cloth solver (0x45D680 ChainCloth_Update, 0x45FAB0 Cloth_SolveSubstep, 0x45AB00 ChainCloth_ApplyToBones, 0x45C850 the
// scheduler), ported for the cutscene actors. Decoding and evidence: docs/formats/CINEMATICS.md "Characters: tru.exe's chain cloth solver".
// Matrices: tru.exe's row-vector rows are glm's columns (exe m[r][c] == glm m[r][c]); its quaternions are glm's (Hamilton, w last in memory).
#include "cine/Cine.hpp"
#include "formats/Formats.hpp"
#include "physics/Physics.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <array>
#include <map>
#include <unordered_map>

namespace ou::cine {

using cdc::FormatError;

namespace {

glm::vec3 transformPoint(const glm::mat4& m, glm::vec3 p) { return glm::vec3(m * glm::vec4(p, 1.0f)); } // 0x49BA20 MATH_TransformPointByMatrix

glm::quat normalized(glm::quat q) { // 0x49D130 Quat_Normalize: 1 / sqrt(x^2 + y^2 + z^2 + w^2)
    const float inv = 1.0f / std::sqrt(q.x * q.x + (q.y * q.y + (q.z * q.z + q.w * q.w)));
    return {q.w * inv, q.x * inv, q.y * inv, q.z * inv};
}

glm::quat quatFromMatrix(const glm::mat4& m) { // 0x49D720 Quat_FromMatrix: the trace branch first, else the largest diagonal
    const float trace = m[0][0] + m[1][1] + m[2][2];
    if (trace > 0) return normalized({trace + 1.0f, m[1][2] - m[2][1], m[2][0] - m[0][2], m[0][1] - m[1][0]});
    int big = m[0][0] < m[1][1] ? 1 : 0;
    if ((big ? m[1][1] : m[0][0]) < m[2][2]) big = 2;
    if (big == 0) return normalized({m[1][2] - m[2][1], m[0][0] + 1.0f - m[1][1] - m[2][2], m[1][0] + m[0][1], m[2][0] + m[0][2]});
    if (big == 1) return normalized({m[2][0] - m[0][2], m[1][0] + m[0][1], 1.0f - m[0][0] + m[1][1] - m[2][2], m[2][1] + m[1][2]});
    return normalized({m[0][1] - m[1][0], m[2][0] + m[0][2], m[2][1] + m[1][2], 1.0f - m[0][0] - m[1][1] + m[2][2]});
}

glm::quat fromVectorToVector(glm::vec3 a, glm::vec3 b) { // 0x49DA10 Quat_FromVectorToVector
    if (glm::dot(a, a) <= 0 || glm::dot(b, b) <= 0) return glm::quat(1, 0, 0, 0);
    a *= 1.0f / std::sqrt(a.x * a.x + (a.y * a.y + a.z * a.z)); // 0x49D270 Vector4_Normalize: the xyz length
    b *= 1.0f / std::sqrt(b.x * b.x + (b.y * b.y + b.z * b.z));
    const glm::vec3 h = (a + b) * 0.5f;
    glm::quat q(glm::dot(a, h), glm::cross(a, h));
    if (q.x == 0 && q.y == 0 && q.z == 0 && q.w == 0) { // opposite directions: a half turn about an axis normal to a
        if (a.z == 0) q = glm::quat(0, 0, 0, 1); // [I] sin of the constant at 0x49DA10's CRT_CIsin call: taken as a quarter turn (1)
        else if (std::fabs(a.z) > 0.5f) q = glm::quat(0, a.z, 0, -a.x);
        else q = glm::quat(0, a.y, -a.x, 0);
    }
    return normalized(q);
}

glm::mat4 fromQuatAndTranslation(const glm::quat& q, glm::vec3 t) { // 0x49D100 Matrix_FromQuatAndTranslation (0x49CF90: row 3 = t, w 1)
    glm::mat4 m = glm::mat4_cast(q);
    m[3] = glm::vec4(t, 1.0f);
    return m;
}

void setTranslation(glm::mat4& m, glm::vec3 t) { m[3] = glm::vec4(t, m[3].w); } // 0x43B760 Matrix_SetTranslation keeps w

// ---- collision (shapes of kind 0 sphere / 1 capsule; kinds 2 / 3, planes, are in no cloth object [O: survey]) ----

// 0x45E600 ClothCollision_ApplySphereImpulse: the particle's velocity relative to the shape's no slower outward than (r - dist) * k.
void sphereImpulse(ChainCloth::Particle& p, glm::vec3 centre, glm::vec3 shapeVel, float r, float k) {
    const glm::vec3 d = p.pos - centre;
    const float dist = std::sqrt(glm::dot(d, d));
    if (dist == 0) return;
    const float target = (r - dist) * k;
    const glm::vec3 n = d / dist;
    const float vn = glm::dot(p.vel - shapeVel, n);
    if (vn < target) p.vel += (target - vn) * n;
}

// 0x45E4F0: both ends of a link get the whole correction (no mass or t weighting).
void edgeImpulse(ChainCloth::Particle& a, ChainCloth::Particle& b, float t, glm::vec3 dir, float dist, glm::vec3 shapeVel, float r, float k) {
    if (!(glm::dot(dir, dir) > FLT_MIN)) return; // Vec3_IsNonZero
    const glm::vec3 n = dir / std::sqrt(glm::dot(dir, dir));
    const float target = (r - dist) * k;
    const float vn = glm::dot((1 - t) * a.vel + t * b.vel - shapeVel, n);
    if (vn < target) {
        const glm::vec3 dv = (target - vn) * n;
        a.vel += dv, b.vel += dv;
    }
}

// The capsule's closest axis point (and the shape velocity there) to p, as 0x45ED20 / 0x45E7F0 weigh it: the two end distances along the axis.
void capsulePoint(const ChainCloth::Shape& s, glm::vec3 p, glm::vec3& point, glm::vec3& vel, bool projection) {
    const glm::vec3 axis = s.posB - s.posA;
    const float tA = glm::dot(p - s.posA, axis);
    if (tA < 0) {
        point = s.posA, vel = s.velA;
        return;
    }
    const float tB = glm::dot(s.posB - p, axis);
    if (tB < 0) {
        point = s.posB, vel = s.velB;
        return;
    }
    if (projection) { // 0x45E7F0: a zero weight sum gives the point 0
        point = tA + tB != 0 ? (s.posA * tB + s.posB * tA) / (tA + tB) : glm::vec3(0);
        return;
    }
    const float inv = 1.0f / (tB + tA); // 0x45ED20 divides unchecked
    point = (s.posA * tB + s.posB * tA) * inv, vel = (s.velA * tB + s.velB * tA) * inv;
}

// 0x45ED20 ClothCollision_ApplyParticleImpulses: free particles in depth order, within (r + 2) of the shape.
void particleImpulses(ChainCloth::Group& g, const ChainCloth::Shape& s, float k) {
    const float margin = (s.radius + 2.0f) * (s.radius + 2.0f);
    for (const uint16_t i : g.order) {
        auto& p = g.particles[i];
        if (!(p.invMass > 0)) continue;
        glm::vec3 centre = s.posA, vel = s.velA;
        if (s.kind == 1) capsulePoint(s, p.pos, centre, vel, false);
        const glm::vec3 d = p.pos - centre;
        if (glm::dot(d, d) < margin) sphereImpulse(p, centre, vel, s.radius, k);
    }
}

// 0x45E3B0 Vec4_ClosestPointOnSegment: t on a -> b clamped to 0..1 (a when the link is shorter than sqrt(0.001)).
float closestOnSegment(glm::vec3 p, glm::vec3 a, glm::vec3 b, glm::vec3& point) {
    const glm::vec3 ab = b - a;
    const float len2 = glm::dot(ab, ab);
    if (!(len2 >= 0.001f)) {
        point = a;
        return 0;
    }
    float t = glm::dot(p - a, ab) / len2;
    if (t > 1) t = 1;
    if (t <= 0) t = 0;
    point = a + t * ab;
    return t;
}

float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; } // Math_ClampFloat(v, 0, 1)

// 0x45F230 Segment_ClosestPointsBetweenSegments: s on a0 -> a1, t on b0 -> b1.
void closestBetweenSegments(glm::vec3 a0, glm::vec3 a1, glm::vec3 b0, glm::vec3 b1, float& s, float& t) {
    const glm::vec3 d1 = a1 - a0, d2 = b1 - b0, r = a0 - b0;
    const float a = glm::dot(d1, d1), e = glm::dot(d2, d2), f = glm::dot(r, d2);
    s = t = 0;
    if (a < 0.001f && e < 0.001f) return;
    if (!(a >= 0.001f)) {
        const float v = f / e;
        t = v >= 1 ? 1 : v >= 0 ? v : 0;
        return;
    }
    const float c = glm::dot(r, d1);
    if (e >= 0.001f) {
        const float b = glm::dot(d2, d1), denom = a * e - b * b;
        s = denom <= 0.001f ? 0 : clamp01((b * f - c * e) / denom);
        t = (b * s + f) / e;
        if (t >= 0) {
            if (t > 1) s = clamp01((b - c) / a), t = 1;
            return;
        }
    }
    s = clamp01(-c / a), t = 0;
}

// 0x45F600 ClothCollision_ApplyEdgeImpulses: links whose ends are both free.
void edgeImpulses(ChainCloth::Group& g, const ChainCloth::Shape& s, float k) {
    const float margin = (s.radius + 2.0f) * (s.radius + 2.0f);
    for (const auto& l : g.links) {
        auto &a = g.particles[l.a], &b = g.particles[l.b];
        if (a.invMass == 0 || b.invMass == 0) continue;
        if (s.kind == 0) {
            glm::vec3 point;
            const float t = closestOnSegment(s.posA, a.pos, b.pos, point);
            const glm::vec3 dir = point - s.posA;
            const float d2 = glm::dot(dir, dir);
            if (d2 < margin) edgeImpulse(a, b, t, dir, std::sqrt(d2), s.velA, s.radius, k);
        } else {
            float se, tc;
            closestBetweenSegments(a.pos, b.pos, s.posA, s.posB, se, tc);
            const glm::vec3 dir = (a.pos + se * (b.pos - a.pos)) - (s.posA + tc * (s.posB - s.posA));
            const float d2 = glm::dot(dir, dir);
            if (d2 < margin) edgeImpulse(a, b, se, dir, std::sqrt(d2), s.velA + tc * (s.velB - s.velA), s.radius, k);
        }
    }
}

// 0x45E320 Vec4_PushOutOfSphere
void pushOut(glm::vec3& p, glm::vec3 centre, float r) {
    const glm::vec3 d = p - centre;
    const float dist = std::sqrt(glm::dot(d, d));
    if (dist <= r && dist != 0) p = centre + d / dist * r;
}

// 0x45E7F0 ClothCollision_ProjectParticles
void project(ChainCloth::Group& g, const ChainCloth::Shape& s) {
    for (const uint16_t i : g.order) {
        auto& p = g.particles[i];
        if (!(p.invMass > 0)) continue;
        glm::vec3 centre = s.posA, unused;
        if (s.kind == 1) capsulePoint(s, p.pos, centre, unused, true);
        const glm::vec3 d = p.pos - centre;
        if (glm::dot(d, d) < s.radius * s.radius) pushOut(p.pos, centre, s.radius);
    }
}

// 0x45FAB0 Cloth_SolveSubstep, one substep of s frames.
void solveSubstep(ChainCloth::Group& g, float s) {
    const float damp = float(std::pow(double(1 - g.damping), double(s)));            // CRT pow 0x8159F0 (x87), stored as float
    const float k = (1.0f - float(std::pow(double(1 - 0.1f), double(s)))) / s;        // group +0x2C = 0.1 (0x4591C0)
    auto& P = g.particles;
    for (auto& p : P) // damping, gravity on z (wind: 0 under every stream [O Wine 270: 26 398 Wind_GetAtPoint answers], not added)
        if (p.invMass > 0) p.vel *= damp, p.vel.z += g.gravity * s;
    for (auto& l : g.links) { // the link constraints: which bound is near, its bias, warm start
        auto &a = P[l.a], &b = P[l.b];
        const glm::vec3 d = b.pos - a.pos;
        float dist = std::sqrt(glm::dot(d, d));
        const glm::vec3 n = dist == 0 ? glm::vec3(0, 0, 1) : d / dist;
        l.lower = l.upper = 0;
        constexpr float kMin = 0, kBand = 0.2f; // constraint [5] min length 0 (0x459660), the band 0.2 (double 0x8415E0)
        float limit;
        if (double(dist) < double(kMin) + 0.2) limit = kMin, l.upper = 1e12f;
        else if (l.rest >= 0 && double(dist) > double(l.rest) - double(kBand)) limit = l.rest, l.lower = -1e12f;
        else continue; // neither bound near: the link keeps its last normal and bias
        l.normal = n, l.bias = -(dist - limit) * k;
        if (a.invMass > 0 || b.invMass > 0) {
            const float imp = l.mass * l.impulse;
            a.vel -= a.invMass * imp * n, b.vel += b.invMass * imp * n;
        }
    }
    if (g.drive > 0)
        for (auto& p : P)
            if (p.invMass > 0) p.vel += (p.target - p.pos) * g.drive * k;
    for (int it = 0; it < g.velocityIterations; ++it) {
        for (auto& l : g.links) {
            auto &a = P[l.a], &b = P[l.b];
            float lambda = l.bias - glm::dot(b.vel - a.vel, l.normal);
            lambda = std::min(std::max(lambda, l.lower - l.impulse), l.upper - l.impulse);
            l.impulse += lambda;
            if (a.invMass > 0 || b.invMass > 0) {
                const glm::vec3 j = l.mass * lambda * l.normal;
                a.vel -= a.invMass * j, b.vel += b.invMass * j;
            }
        }
        for (const auto& shape : g.shapes) shape.impulse == 0 ? particleImpulses(g, shape, k) : edgeImpulses(g, shape, k);
    }
    for (auto& p : P) p.pos += p.vel * s; // pinned too (they travel from the last frame's pose to this one)
    for (int it = 0; it < g.positionIterations; ++it) {
        for (const auto& l : g.links) { // stretch only
            auto &a = P[l.a], &b = P[l.b];
            if (!(a.invMass > 0 || b.invMass > 0)) continue;
            const glm::vec3 d = b.pos - a.pos;
            const float dist = float(std::sqrt(double(glm::dot(d, d))));
            if (!(l.rest < dist)) continue;
            const float c = l.rest - dist;
            const glm::vec3 u = d / dist;
            a.pos -= a.invMass * c * l.mass * u, b.pos += c * l.mass * b.invMass * u;
        }
        for (const auto& shape : g.shapes) project(g, shape);
    }
}

glm::vec3 shapeEnd(const ChainCloth::ShapeEnd& e, std::span<const glm::mat4> bones) { return transformPoint(bones[e.bone], e.offset); }

} // namespace

ChainCloth::ChainCloth(std::vector<Group> groups, std::vector<std::pair<int32_t, glm::vec3>> rigid) : groups_(std::move(groups)), rigid_(std::move(rigid)) {}

// 0x45D680 ChainCloth_Update past the scheduler check: targets, shapes, then 0x4601C0's multiplier x [5] substeps of h / n per active group.
void ChainCloth::update(std::span<const glm::mat4> cur, float h, int multiplier) {
    for (auto& g : groups_) {
        if (!g.active) continue;
        if (g.drive > 0) // the drive's pull points: every particle's bone where the stream's rigid pose has it (parent * pivot)
            for (auto& p : g.particles) p.target = transformPoint(cur[size_t(rigid_[p.bone].first)], rigid_[p.bone].second);
        for (auto& p : g.particles) { // 0x458AF0 ChainCloth_ComputeGroupTargets: pinned particles from the last frame's pose, moving to this one
            if (!p.pinned) continue;
            p.pos = p.vel = glm::vec3(0);
            for (const auto& in : p.influences) {
                const glm::vec3 now = transformPoint(cur[in.bone], -in.offset), was = transformPoint(prev_[in.bone], -in.offset);
                p.pos += in.weight * was, p.vel += (now - was) / h * in.weight;
            }
        }
        for (auto& s : g.shapes) { // 0x458DB0 ChainCloth_UpdateCollisionShapes: this frame's ends, velocity from the last frame's
            s.posA = shapeEnd(s.a, cur), s.velA = (s.posA - shapeEnd(s.a, prev_)) / h;
            if (s.kind == 1) s.posB = shapeEnd(s.b, cur), s.velB = (s.posB - shapeEnd(s.b, prev_)) / h;
        }
        const int n = multiplier * g.substeps;
        for (int i = 0; i < n; ++i) solveSubstep(g, h / float(n));
    }
}

void ChainCloth::apply(std::span<glm::mat4> bones) const {
    for (const auto& g : groups_) {
        if (!g.active) return; // 0x45AB00 stops at the first inactive group
        const glm::quat attach = quatFromMatrix(bones[g.attach]), toAttach = glm::conjugate(attach);
        const auto& P = g.particles;
        if (g.boneMode == 0) { // the summed link swings against the bind shape, in the attach frame
            std::vector<glm::quat> q(P.size(), glm::quat(1, 0, 0, 0));
            for (const auto& l : g.links) {
                const glm::quat swing = fromVectorToVector(P[l.b].bind - P[l.a].bind, toAttach * (P[l.b].pos - P[l.a].pos));
                q[l.a] = q[l.a] + swing, q[l.b] = q[l.b] + swing;
            }
            for (size_t i = 0; i < P.size(); ++i) {
                if (P[i].pinned) continue;
                const float len2 = q[i].x * q[i].x + q[i].y * q[i].y + q[i].z * q[i].z + q[i].w * q[i].w;
                const glm::quat r = std::isfinite(len2) && len2 > FLT_MIN ? normalized(q[i]) : glm::quat(1, 0, 0, 0); // 0x435550
                bones[P[i].bone] = fromQuatAndTranslation(attach * r, P[i].pos);
            }
        } else if (g.boneMode == 1) { // the rotation taking the bind directions of its links (and their crosses) to the current ones
            for (size_t i = 0; i < P.size(); ++i) {
                const auto& p = P[i];
                if (p.pinned) continue;
                const size_t half = p.neighbours.size() / 2;
                std::array<glm::vec3, 8> now{};
                for (size_t u = 0; u < half && u < 4; ++u) {
                    const auto& l = g.links[size_t(int32_t(p.neighbours[u].w))]; // ftol
                    glm::vec3 dir = l.a == i ? P[l.b].pos - P[l.a].pos : P[l.a].pos - P[l.b].pos;
                    const bool zero = std::fabs(dir.x) <= 6.1035156e-5f && std::fabs(dir.y) <= 6.1035156e-5f && std::fabs(dir.z) <= 6.1035156e-5f;
                    if (!zero) dir *= 1.0f / std::sqrt(dir.x * dir.x + (dir.y * dir.y + dir.z * dir.z));
                    now[u] = toAttach * dir;
                }
                for (size_t u = 0; u < half && u < 4; ++u) now[half + u] = glm::cross(now[u], now[(u + 1) % half]);
                glm::mat4 m(0.0f); // 0x49B650 B0 * A0 + B1 * A1: m[r][c] = sum over neighbours of bind[r] * now[c]
                for (size_t u = 0; u < p.neighbours.size() && u < 8; ++u)
                    for (int r = 0; r < 3; ++r)
                        for (int c = 0; c < 3; ++c) m[r][c] += p.neighbours[u][r] * now[u][c];
                bones[p.bone] = fromQuatAndTranslation(attach * quatFromMatrix(m), p.pos);
            }
        } else if (g.boneMode == 2) { // pinned bones from their influences; each free particle swings its predecessor's bone onto the link
            for (const uint16_t i : g.order) {
                const auto& p = P[i];
                if (p.pinned) {
                    glm::mat4 m(0.0f);
                    for (const auto& in : p.influences) m += bones[in.bone] * in.weight;
                    setTranslation(m, p.pos), bones[p.bone] = m;
                    continue;
                }
                if (p.pred < 0) continue;
                const auto& j = P[size_t(p.pred)];
                if (!j.pinned) {
                    if (j.pred < 0) continue;
                    const auto& kk = P[size_t(j.pred)];
                    const glm::quat swing = fromVectorToVector(j.pos - kk.pos, p.pos - j.pos);
                    glm::mat4 m = glm::mat4_cast(swing * quatFromMatrix(bones[kk.bone]));
                    setTranslation(m, j.pos), bones[j.bone] = m;
                    if (p.depth == g.strand - 1) { // a tip: its predecessor's rotation
                        bones[p.bone] = bones[j.bone];
                        setTranslation(bones[p.bone], p.pos);
                    }
                } else {
                    const glm::vec3 base(bones[j.bone][3]);
                    const glm::quat swing = fromVectorToVector(glm::vec3(bones[p.bone][3]) - base, p.pos - base);
                    glm::mat4 m = glm::mat4_cast(swing * quatFromMatrix(bones[j.bone]));
                    setTranslation(m, j.pos), bones[j.bone] = m;
                }
            }
        }
    }
}

void ChainCloth::frame(std::span<glm::mat4> bones, bool reset) {
    constexpr float kStep = 0.5f; // a 60 Hz game frame in 30 Hz frames (Wine: 0.5 every update)
    if (empty() || bones.size() < rigid_.size()) return;
    if (reset || prev_.size() != bones.size()) {
        prev_.assign(bones.begin(), bones.end()); // 0x454BD0 copies the matrices over the last frame's first
        for (auto& g : groups_) { // 0x45BAA0 ChainCloth_ResetGroupToAnimPose (pinned particles: overwritten by 0x458AF0 before use)
            if (!g.active) continue;
            for (auto& p : g.particles) p.vel = glm::vec3(0), p.pos = transformPoint(bones[size_t(rigid_[p.bone].first)], rigid_[p.bone].second);
        }
        // 0x45CA90 ChainCloth_SimulateImmediate: 0x45D680 with h 1, x15 (+0x3E): 15 frames of [5] substeps each, then its 0x45AB00 (into the
        // matrices that become the last frame's: only body bones are read from those). The frame's own update follows: the stream's actors carry
        // instance bit 0x200000 (0x4561C0), which 0x45D680 lets past the +0x3C the settle cleared.
        update(bones, 15.0f, 15);
    }
    update(bones, kStep, 1);
    apply(bones);
    prev_.assign(bones.begin(), bones.end());
}

ChainCloth actorCloth(const cdc::Drm& object, const scene::Skeleton& skeleton) {
    const auto base = formats::objectBaseSection(object);
    if (!base) return {};
    std::map<uint32_t, std::unordered_map<uint32_t, cdc::Pointer>> pointers; // per section
    auto follow = [&](cdc::Pointer at) -> std::optional<cdc::Pointer> {
        const auto& m = pointers.try_emplace(at.section, cdc::sectionPointers(object, at.section)).first->second;
        const auto p = m.find(at.offset);
        return p == m.end() ? std::nullopt : std::optional(p->second);
    };
    auto bytesAt = [&](cdc::Pointer at, uint32_t size) {
        const auto& d = object.sections.at(at.section).data;
        if (size_t(at.offset) + size > d.size()) throw FormatError("cloth data out of range");
        return d.data() + at.offset;
    };
    auto u32 = [&](cdc::Pointer at) { uint32_t v; std::memcpy(&v, bytesAt(at, 4), 4); return v; };
    auto u16 = [&](cdc::Pointer at) { uint16_t v; std::memcpy(&v, bytesAt(at, 2), 2); return v; };
    auto f32 = [&](cdc::Pointer at) { float v; std::memcpy(&v, bytesAt(at, 4), 4); return v; };
    auto vec = [&](cdc::Pointer at) { return glm::vec4(f32(at), f32({at.section, at.offset + 4}), f32({at.section, at.offset + 8}), f32({at.section, at.offset + 12})); };
    auto plus = [](cdc::Pointer p, uint32_t o) { return cdc::Pointer{p.section, p.offset + o}; };
    const auto cloth = follow({*base, 0x94});
    if (!cloth) return {};
    const auto modes = follow(plus(*cloth, 0xC)), sets = follow(plus(*cloth, 0x14)), shapeLists = follow(plus(*cloth, 0x1C));
    const uint32_t mode = u32(*cloth);
    if (!modes || !sets || mode >= u32(plus(*cloth, 0x10))) return {};

    // The render model's chain groups (0x45D0D0 ChainCloth_Construct, 0x4594C0 ChainClothGroup_Init): render model resource +12 -> {groups, count},
    // 0x14-byte groups {particles, links, u32 attach segment, u16 count, u16 link count, u16 L}, 0x30-byte particles {vec4 position, influences
    // (0x20: vec4 offset, f32 weight, u16 bone), u16 count, neighbour block {u32 count, vec4[count] at +0x10}, u16 flags, u16 bone, u16 depth},
    // links {f32 rest, u16 a, u16 b}.
    constexpr uint32_t kResourceModel = 26;
    const cdc::Section* rm = nullptr;
    uint32_t rmIndex = 0;
    for (uint32_t i = 0; i < object.sections.size(); ++i)
        if (object.sections[i].type == cdc::SectionType::RenderResource && object.sections[i].resourceType() == kResourceModel &&
            object.sections[i].id == skeleton.renderModelId)
            rm = &object.sections[i], rmIndex = i;
    if (!rm) return {};
    const auto head = cdc::internalPointer(*rm, 12);
    if (!head) return {};
    const cdc::Pointer h{rmIndex, *head};
    const auto groupList = follow(h);
    std::vector<ChainCloth::Group> groups(groupList ? u32(plus(h, 4)) : 0);
    if (groups.size() > 64) throw FormatError("chain group count out of range");
    for (uint32_t gi = 0; gi < groups.size(); ++gi) {
        auto& g = groups[gi];
        const auto G = plus(*groupList, 0x14 * gi);
        const auto particles = follow(G), links = follow(plus(G, 4));
        g.attach = u32(plus(G, 8)), g.strand = u16(plus(G, 0x10));
        const uint16_t count = u16(plus(G, 0xC)), linkCount = u16(plus(G, 0xE));
        if (g.attach >= skeleton.bones.size() || (count && !particles) || (linkCount && !links)) throw FormatError("chain group out of range");
        g.particles.resize(count);
        for (uint16_t i = 0; i < count; ++i) {
            auto& p = g.particles[i];
            const auto S = plus(*particles, 0x30 * i);
            p.bind = glm::vec3(vec(S)), p.pos = p.bind;
            p.pinned = u16(plus(S, 0x1C)) == 1, p.bone = u16(plus(S, 0x1E)), p.depth = u16(plus(S, 0x20));
            if (p.bone >= skeleton.bones.size()) throw FormatError("chain particle bone out of range");
            if (const auto inf = follow(plus(S, 0x10)))
                for (uint16_t k = 0; k < u16(plus(S, 0x14)); ++k) {
                    const auto I = plus(*inf, 0x20 * k);
                    p.influences.push_back({glm::vec3(vec(I)), f32(plus(I, 0x10)), u16(plus(I, 0x14))});
                    if (p.influences.back().bone >= skeleton.bones.size()) throw FormatError("chain influence bone out of range");
                }
            if (const auto nb = follow(plus(S, 0x18)); nb && !p.pinned)
                for (uint32_t k = 0; k < std::min(u32(*nb), 8u); ++k) p.neighbours.push_back(vec(plus(*nb, 0x10 + 0x10 * k)));
            p.invMass = p.pinned ? 0 : 1.0f / (1.0f - float(p.depth) / (float(g.strand) + float(g.strand)));
        }
        for (uint16_t k = 0; k < linkCount; ++k) {
            const auto L = plus(*links, 8 * k);
            ChainCloth::Link l{u16(plus(L, 4)), u16(plus(L, 6)), f32(L)};
            if (l.a >= count || l.b >= count) throw FormatError("chain link out of range");
            const float w = g.particles[l.a].invMass + g.particles[l.b].invMass; // 0x459660
            l.mass = w <= 0 ? 1.0f : 1.0f / w;
            g.links.push_back(l);
        }
        for (const auto& p : g.particles) // bone mode 1 reads the first half's link indices
            for (size_t u = 0; u < p.neighbours.size() / 2; ++u)
                if (!(p.neighbours[u].w >= 0 && size_t(p.neighbours[u].w) < g.links.size())) throw FormatError("chain neighbour link out of range");
        for (uint16_t i = 0; i < count; ++i) { // the predecessor: the first link to a particle one level up
            auto& p = g.particles[i];
            if (p.pinned) continue;
            for (const auto& l : g.links) {
                if (l.a == i && g.particles[l.b].depth + 1 == p.depth) { p.pred = int32_t(l.b); break; }
                if (l.b == i && g.particles[l.a].depth + 1 == p.depth) { p.pred = int32_t(l.a); break; }
            }
        }
        for (uint16_t depth = 0; depth < g.strand; ++depth) // 0x457BA0
            for (uint16_t i = 0; i < count; ++i)
                if (g.particles[i].depth == depth) g.order.push_back(i);
    }

    // The default mode's parameter sets (0x45CAE0 ChainCloth_SetMode): each set's groups take its parameters and its shape lists' shapes.
    const auto markers = physics::loadObjectPhysics(object).hmarkers;
    auto end = [&](uint8_t kind, uint16_t id) -> std::optional<ChainCloth::ShapeEnd> {
        if (kind != 2) return id < skeleton.bones.size() ? std::optional(ChainCloth::ShapeEnd{id, glm::vec3(0)}) : std::nullopt;
        // 0x458DB0 -> 0x46D7D0 Model_FindHInfoMarkerById: by its +6 id, in its segment's frame. shortcut: markers of model 0 only (every cloth
        // object's actor model in the survey).
        for (const auto& m : markers)
            if (m.birthId == id && m.segment >= 0 && size_t(m.segment) < skeleton.bones.size()) return ChainCloth::ShapeEnd{uint32_t(m.segment), m.pos};
        return std::nullopt;
    };
    const uint32_t setCount = u32(plus(*modes, 8 * mode));
    const auto setList = follow(plus(*modes, 8 * mode + 4));
    bool any = false;
    for (uint32_t i = 0; setList && i < setCount; ++i) {
        const uint32_t index = u32(plus(*setList, 4 * i));
        if (index >= u32(plus(*cloth, 0x18))) continue;
        const auto set = plus(*sets, 0x34 * index);
        std::vector<ChainCloth::Shape> shapes;
        const auto lists = follow(plus(set, 0x30));
        for (uint32_t k = 0; lists && k < u32(plus(set, 0x2C)); ++k) {
            const uint32_t l = u32(plus(*lists, 4 * k));
            if (!shapeLists || l >= u32(plus(*cloth, 0x20))) continue;
            const auto list = follow(plus(*shapeLists, 8 * l + 4));
            for (uint32_t s = 0; list && s < u32(plus(*shapeLists, 8 * l)); ++s) {
                const uint8_t* b = bytesAt(plus(*list, 0x14 * s), 0x14);
                uint16_t idA, idB;
                std::memcpy(&idA, b + 0xA, 2), std::memcpy(&idB, b + 0xE, 2);
                // shortcut: kinds 2 / 3 (planes) are in no cloth object (survey); dropped, as is a shape whose end cannot be found.
                const auto a = end(b[8], idA), c = end(b[0xC], idB);
                if (b[0] > 1 || !a || (b[0] == 1 && !c)) continue;
                shapes.push_back({b[0], b[4], *a, c.value_or(*a), f32(plus(*list, 0x14 * s + 0x10))});
            }
        }
        const auto groupBytes = follow(plus(set, 0x28));
        for (uint32_t k = 0; groupBytes && k < u32(plus(set, 0x24)); ++k) {
            const uint8_t gi = *bytesAt(plus(*groupBytes, k), 1);
            if (gi >= groups.size()) continue;
            auto& g = groups[gi];
            g.active = any = true;
            g.gravity = float(((-double(f32(set)) * 100.0 * 3.1605) / 30.0) / 30.0);
            g.damping = f32(plus(set, 4)), g.drive = f32(plus(set, 0x1C));
            g.velocityIterations = int(u32(plus(set, 8))), g.positionIterations = int(u32(plus(set, 0xC))), g.substeps = int(u32(plus(set, 0x14)));
            g.boneMode = int(u32(plus(set, 0x20)));
            g.shapes = shapes;
        }
    }
    if (!any) return {};
    std::vector<std::pair<int32_t, glm::vec3>> rigid;
    for (const auto& b : skeleton.bones) rigid.emplace_back(std::max(b.parent, 0), glm::vec3(b.pivot[0], b.pivot[1], b.pivot[2]));
    return ChainCloth(std::move(groups), std::move(rigid));
}

} // namespace ou::cine
