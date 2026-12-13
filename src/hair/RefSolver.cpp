// CPU reference of the GPU strand hair solver. Each block below mirrors one shader phase in the same order, calling the
// same functions (render/vk/shaders/hair_common.glsl compiled as C++); barriers in the shader separate phases whose
// writes are disjoint, so loop order inside a phase does not change results. Keep in lockstep with:
//   skinSubstep / finishFrame  hair_skin.comp modes 0 / 1      substep        hair_sim.comp
//   renderPositions            hair_follow.comp                RefSdf         hair_skin.comp mode 2 + hair_sdf.comp
#include "hair/RefSolver.hpp"

#include "hair/Groom.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace ou::hair {
namespace {
constexpr float kUnitsPerMeter = 316.056f; // game units per metre (docs/hair/ASSET_PIPELINE.md)
} // namespace

namespace gpu {
#include "render/vk/shaders/hair_common.glsl"
} // namespace gpu

using namespace gpu;

bool RefSolver::init(const Groom& groom, uint32_t group, const Options& options)
{
    if (group >= groom.groups.size()) return false;
    const Group& g = groom.groups[group];
    uint32_t pps = g.pointsPerStrand;
    if (pps < 2 || pps > kHairGroupSize || (pps & (pps - 1)) || g.restPositions.size() % pps) return false;
    uint32_t guides = uint32_t(g.restPositions.size() / pps);
    if (!guides || g.influenceBone.size() != guides * 16u || g.influenceWeight.size() != guides * 16u ||
        g.influenceCount.size() != guides || g.followRootOffsets.size() != size_t(guides) * g.followPerGuide)
        return false;
    opt_ = options;
    guides_ = guides;
    pps_ = pps;
    rest_ = g.restPositions;
    pos_ = rest_;
    prev_ = rest_;
    last_ = rest_;
    follow_ = g.followRootOffsets;
    uint32_t maxBone = 0;
    infl_.assign(guides, HairInfluence{});
    for (uint32_t s = 0; s < guides; ++s)
        for (uint32_t k = 0; k < 16; ++k) {
            bool used = k < g.influenceCount[s];
            infl_[s].bone[k >> 2][k & 3] = used ? g.influenceBone[s * 16 + k] : 0u;
            infl_[s].weight[k >> 2][k & 3] = used ? g.influenceWeight[s * 16 + k] : 0.0f;
            if (used) maxBone = std::max<uint32_t>(maxBone, g.influenceBone[s * 16 + k]);
        }
    colliders_.clear();
    for (const Collider& c : groom.colliders) {
        if (!(c.groupMask >> group & 1u)) continue;
        HairCollider hc;
        hc.p0 = glm::vec4(c.p0, c.radius);
        hc.p1 = glm::vec4(c.p1, 0.0f);
        hc.info = glm::ivec4(c.kind == Collider::Kind::Capsule ? 1 : 0, c.bone, c.bone1, 0);
        maxBone = std::max<uint32_t>(maxBone, uint32_t(std::max(c.bone, c.bone1)));
        colliders_.push_back(hc);
    }
    capsules_.assign(colliders_.size(), HairCapsule{});
    boneCount_ = std::max(groom.skeletonBones, maxBone + 1);
    state_.assign(guides, HairStrandState{});
    for (HairStrandState& s : state_) {
        s.qPrev = s.qCur = s.qRender = glm::vec4(0, 0, 0, 1);
        s.rootVel = glm::vec4(0, 0, 0, 2);
    }
    // hair::SimParams units -> solver units (docs/hair/GPU_SIMULATION.md §2): gravity m/s² -> units/s²; the VSP threshold
    // is TressFX's pseudo-acceleration |x(n+1) - 2 x(n) + x(n-1)| per 1/60 s step -> units/s²; air drag is the fraction of
    // the velocity relative to the air removed per 1/60 s -> exponential rate 1/s.
    const SimParams& p = g.sim;
    const float airRate = -60.0f * std::log(1.0f - std::clamp(p.drag, 0.0f, 0.999f));
    u_ = HairSimUniforms{};
    u_.shape0 = glm::vec4(p.damping, p.localStiffness, p.globalStiffness, p.globalRange);
    u_.shape1 = glm::vec4(p.lengthStiffness, p.gravity * kUnitsPerMeter, p.vspCoeff, p.vspAccelThreshold * 3600.0f);
    u_.shape2 = glm::vec4(p.friction, opt_.waterDrag, p.buoyancy, 1.0f / float(opt_.simRate));
    u_.shape3 = glm::vec4(p.windScale, p.wetScale, p.collisionMargin, opt_.maxSpeed);
    u_.counts0 = glm::ivec4(p.localIterations, p.lengthIterations, int(pps), int(guides));
    u_.counts1 = glm::ivec4(int(boneCount_), int(colliders_.size()), int(std::min(opt_.follow, g.followPerGuide)), 0);
    u_.env = glm::vec4(-1e30f, g.followTipSpread, airRate, opt_.teleportDistance);
    u_.sdfParams = glm::vec4(4.0f, p.collisionMargin, 2.0f, 0.0f);
    u_.counts2 = glm::ivec4(int(g.followPerGuide), 0, 0, 0);
    u_.limits = glm::vec4(opt_.maxStretch, 0.0f, 0.0f, 0.0f);
    if (g.followBraid.x > 0) u_.limits = glm::vec4(opt_.maxStretch, g.followBraid.x, g.followCurl, g.followBraid.y); // HairBraid hook
    bones_.assign(boneCount_ * 2u, glm::mat4(1.0f));
    clock_ = SubstepClock{opt_.simRate, opt_.settleSteps};
    frac_ = 0;
    haveFrame_ = false;
    proxyVerts_.clear(), proxyIdx_.clear();
    if (opt_.sdf) sdfProxy(groom, proxyVerts_, proxyIdx_); // its colliders are this group's too: boneCount_ covers them
    return true;
}

float RefSolver::restLength(uint32_t strand, uint32_t i) const
{
    return glm::length(glm::vec3(rest_[strand * pps_ + i + 1]) - glm::vec3(rest_[strand * pps_ + i]));
}

void RefSolver::setFrame(std::span<const glm::mat4> bones, const SimEnv& env)
{
    size_t n = std::min<size_t>(bones.size(), boneCount_);
    if (haveFrame_) std::copy(bones_.begin() + boneCount_, bones_.end(), bones_.begin());
    for (size_t b = 0; b < n; ++b) {
        bones_[boneCount_ + b] = bones[b];
        if (!haveFrame_) bones_[b] = bones[b];
    }
    haveFrame_ = true;
    u_.wind = glm::vec4(env.wind, env.wetness);
    u_.water = glm::vec4(env.waterFlow, env.submersion);
    u_.env.x = env.waterSurfaceZ;
}

void SubstepClock::plan(float frameDt, std::vector<Substep>& out)
{
    out.clear();
    const float h = 1.0f / float(rate);
    if (pendingReset) { // re-pose at the frame-end pose, then settle there; the reset frame consumes no sim time
        pendingReset = false;
        acc = 0;
        out.push_back({1.0f, true});
        for (int i = 0; i < settleSteps; ++i) out.push_back({1.0f, false});
        return;
    }
    frameDt = std::max(frameDt, 0.0f);
    const float acc0 = acc;
    acc += frameDt;
    int n = int(std::floor(acc * float(rate) + 1e-3f));
    const int cap = (rate + 29) / 30 + 1; // 30 fps keeps full rate; longer spikes drop time (no catch-up)
    if (n > cap) {
        n = cap;
        acc = 0;
    } else {
        acc = std::max(acc - float(n) * h, 0.0f);
    }
    // The frame times are float seconds since the game start: at a few minutes one frame's dt carries ~1e-5 s of rounding,
    // which left that much time over and ended the last substep short of the frame-end pose (0.03 units at a sprint). A
    // leftover within the snap above is that rounding: dropped, so the last substep lands on the frame end (alpha 1).
    float span = frameDt;
    if (n > 0 && acc < 1e-3f * h) span -= acc, acc = 0;
    for (int k = 0; k < n; ++k) out.push_back({std::clamp((float(k + 1) * h - acc0) / span, 0.0f, 1.0f), false});
}

std::span<const RefSolver::Substep> RefSolver::plan(float frameDt)
{
    clock_.plan(frameDt, plan_);
    return plan_;
}

void RefSolver::step(float frameDt, std::span<const glm::mat4> bones, const SimEnv& env)
{
    setFrame(bones, env);
    std::span<const Substep> steps = plan(frameDt);
    for (const Substep& s : steps) substep(s);
    if (opt_.sdf && !steps.empty()) collideSdf();
    finishFrame();
}

// hair_skin.comp mode 2 (the proxy at this frame's pose, its bounds) + hair_sdf.comp mode 1 (build) and mode 3 (collide)
void RefSolver::collideSdf()
{
    if (proxyIdx_.empty()) return;
    std::vector<glm::vec3> world(proxyVerts_.size());
    std::vector<float> parts(proxyVerts_.size());
    for (size_t i = 0; i < proxyVerts_.size(); ++i) {
        const HairCollVertex& v = proxyVerts_[i];
        parts[i] = v.pos.w;
        glm::vec4 p(0.0f);
        float wsum = 0.0f;
        for (int k = 0; k < 4; ++k) {
            if (v.weight[k] <= 0.0f) continue;
            p += v.weight[k] * (bones_[boneCount_ + v.bone[k]] * glm::vec4(glm::vec3(v.pos), 1.0f));
            wsum += v.weight[k];
        }
        world[i] = wsum > 0.0f ? glm::vec3(p) / wsum : glm::vec3(v.pos);
    }
    RefSdf sdf;
    sdf.dims = glm::ivec3(opt_.sdfCells);
    sdf.padding = u_.sdfParams.x, sdf.margin = u_.sdfParams.y, sdf.band = int(u_.sdfParams.z), sdf.friction = u_.shape2.x;
    sdf.build(world, proxyIdx_, parts);
    for (uint32_t s = 0; s < guides_; ++s) { // mode 3: per strand, root to tip: push, strain limit, capsules
        glm::vec4 parent = pos_[s * pps_];
        for (uint32_t j = 1; j < pps_; ++j) {
            const uint32_t i = s * pps_ + j;
            glm::vec4 child = pos_[i];
            if (rest_[i].w > 0.0f) {
                const glm::vec3 x0(child);
                glm::vec3 x = x0, xp(prev_[i]);
                sdf.push(x, xp);
                child = glm::vec4(x, rest_[i].w);
                hairStrainLimit(parent, child, glm::length(glm::vec3(rest_[i]) - glm::vec3(rest_[i - 1])), u_.limits.x);
                x = glm::vec3(child);
                glm::vec3 keep = x; // the group's capsules last, position only (the parent can be inside a collider)
                for (int c = 0; c < u_.counts1.y; ++c) hairCollideCapsule(x, keep, capsules_[c], u_.shape3.z, u_.shape2.x);
                child = glm::vec4(x, rest_[i].w);
                xp += glm::vec3(child) - x0;
                pos_[i] = child;
                prev_[i] = glm::vec4(xp, rest_[i].w);
            }
            parent = child;
        }
    }
}

// A closed low-poly capsule (sphere when p0 = p1) per groom collider every group collides with, circumscribed: every
// face is at least the radius from the axis, so the SDF push leaves the true capsule (an inscribed polygon left the hair
// up to 1.4 units inside the chest). One SDF serves every group, so group-specific colliders (the back for the
// ponytail) stay capsules.
void sdfProxy(const Groom& g, std::vector<HairCollVertex>& verts, std::vector<uint32_t>& idx)
{
    constexpr int kSeg = 12, kRings = 4; // around the axis; latitude rings per hemisphere (pole excluded)
    constexpr float kPi = 3.14159265358979f;
    const uint32_t all = g.groups.size() >= 32 ? ~0u : (1u << g.groups.size()) - 1u;
    float part = 0.0f; // each collider its own closed part (HairCollVertex::pos.w, RefSdf::build parts)
    for (const Collider& c : g.colliders) {
        if ((c.groupMask & all) != all) continue;
        const bool capsule = c.kind == Collider::Kind::Capsule;
        const glm::vec3 a = c.p0, b = capsule ? c.p1 : c.p0;
        const uint32_t boneA = uint32_t(std::max(c.bone, 0)), boneB = capsule && c.bone1 >= 0 ? uint32_t(c.bone1) : boneA;
        glm::vec3 axis = b - a;
        const float len = glm::length(axis);
        axis = len > 1e-4f ? axis / len : glm::vec3(0, 0, 1);
        const glm::vec3 u = glm::normalize(glm::cross(axis, std::abs(axis.z) < 0.9f ? glm::vec3(0, 0, 1) : glm::vec3(1, 0, 0)));
        const glm::vec3 v = glm::cross(axis, u);
        const uint32_t base = uint32_t(verts.size());
        auto vertex = [&](glm::vec3 p, uint32_t bone) {
            HairCollVertex cv{};
            cv.pos = glm::vec4(p, part);
            cv.bone = glm::uvec4(bone, 0, 0, 0);
            cv.weight = glm::vec4(1, 0, 0, 0);
            verts.push_back(cv);
        };
        vertex(a - axis * c.radius, boneA); // south pole
        // rings from the south pole's side of a to the north side of b: latitude -90 < lat <= 0 at a, 0 <= lat < 90 at b
        for (int side = 0; side < 2; ++side)
            for (int r = 0; r < kRings; ++r) {
                const float lat = side == 0 ? -kPi / 2 + kPi / 2 * float(r + 1) / float(kRings) : kPi / 2 * float(r) / float(kRings);
                const glm::vec3 centre = (side == 0 ? a : b) + axis * (c.radius * std::sin(lat));
                for (int s = 0; s < kSeg; ++s) {
                    const float phi = 2 * kPi * float(s) / float(kSeg);
                    vertex(centre + c.radius * std::cos(lat) * (std::cos(phi) * u + std::sin(phi) * v), side == 0 ? boneA : boneB);
                }
            }
        vertex(b + axis * c.radius, boneB); // north pole
        const uint32_t rings = 2 * kRings, south = base, north = uint32_t(verts.size()) - 1;
        auto ring = [&](uint32_t r, int s) { return base + 1 + r * kSeg + uint32_t((s + kSeg) % kSeg); };
        std::vector<glm::uvec3> tris;
        for (int s = 0; s < kSeg; ++s) {
            tris.emplace_back(south, ring(0, s), ring(0, s + 1));
            for (uint32_t r = 0; r + 1 < rings; ++r) {
                tris.emplace_back(ring(r, s), ring(r + 1, s), ring(r + 1, s + 1));
                tris.emplace_back(ring(r, s), ring(r + 1, s + 1), ring(r, s + 1));
            }
            tris.emplace_back(north, ring(rings - 1, s + 1), ring(rings - 1, s));
        }
        // The axis point a face is measured from (a for the south cap, b for the north one, the axis for the band).
        auto axisPoint = [&](const glm::uvec3& t) {
            const glm::vec3 centroid = (glm::vec3(verts[t.x].pos) + glm::vec3(verts[t.y].pos) + glm::vec3(verts[t.z].pos)) / 3.0f;
            return a + axis * glm::clamp(glm::dot(centroid - a, axis), 0.0f, len);
        };
        auto area2 = [&](const glm::uvec3& t) {
            return glm::cross(glm::vec3(verts[t.y].pos) - glm::vec3(verts[t.x].pos), glm::vec3(verts[t.z].pos) - glm::vec3(verts[t.x].pos));
        };
        const float degenerate = 1e-6f * c.radius * c.radius; // a sphere's zero-length band
        float nearest = c.radius;
        for (const glm::uvec3& t : tris)
            if (const glm::vec3 n = area2(t); glm::length(n) > degenerate)
                nearest = std::min(nearest, std::abs(glm::dot(glm::normalize(n), glm::vec3(verts[t.x].pos) - axisPoint(t))));
        const float grow = nearest > 0 ? c.radius / nearest : 1.0f;
        for (uint32_t i = base; i < uint32_t(verts.size()); ++i) { // scale each vertex away from its cap centre
            const glm::vec3 centre = i == south || i < base + 1 + kRings * kSeg ? a : b;
            verts[i].pos = glm::vec4(centre + (glm::vec3(verts[i].pos) - centre) * grow, part);
        }
        for (glm::uvec3 t : tris) {
            const glm::vec3 n = area2(t);
            if (glm::length(n) <= degenerate) continue; // no normal: no sign
            if (glm::dot(n, (glm::vec3(verts[t.x].pos) + glm::vec3(verts[t.y].pos) + glm::vec3(verts[t.z].pos)) / 3.0f - axisPoint(t)) < 0)
                std::swap(t.y, t.z); // outward winding (sign of the SDF)
            idx.insert(idx.end(), {t.x, t.y, t.z});
        }
        part += 1.0f;
    }
}

void RefSolver::boneAt(uint32_t b, float alpha, glm::vec4& q, glm::vec3& t) const
{
    hairBoneAt(bones_[b], bones_[boneCount_ + b], alpha, q, t);
}

void RefSolver::rootFrame(uint32_t s, float alpha, glm::vec4& q, glm::vec3& t) const
{
    glm::vec3 root = glm::vec3(rest_[s * pps_]);
    glm::vec4 qSum(0.0f);
    glm::vec3 pSum(0.0f);
    for (int i = 0; i < 16; ++i) {
        float w = infl_[s].weight[i >> 2][i & 3];
        if (w <= 0.0f) continue;
        glm::vec4 qb;
        glm::vec3 tb;
        boneAt(infl_[s].bone[i >> 2][i & 3], alpha, qb, tb);
        hairAccumInfluence(qSum, pSum, qb, tb, w, root);
    }
    hairFinishInfluence(qSum, pSum, root, q, t);
}

// hair_skin.comp mode 0
void RefSolver::skinSubstep(float alpha, bool reset)
{
    const float h = u_.shape2.w;
    for (uint32_t id = 0; id < guides_; ++id) {
        glm::vec4 q;
        glm::vec3 t;
        rootFrame(id, alpha, q, t);
        HairStrandState s = state_[id];
        glm::vec3 r1 = glm::vec3(rest_[id * pps_ + 1]);
        glm::vec3 p1 = hairQuatRotate(q, r1) + t;
        glm::vec3 p1Prev = hairQuatRotate(s.qCur, r1) + glm::vec3(s.tCur);
        if (reset || s.rootVel.w > 1.5f || !(glm::length(p1 - p1Prev) <= u_.env.w)) {
            s.qPrev = q;
            s.tPrev = glm::vec4(t, 0.0f);
            s.tCur = glm::vec4(t, 0.0f);
            s.rootVel = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        } else {
            glm::vec3 v = (p1 - p1Prev) / h;
            s.qPrev = s.qCur;
            s.tPrev = glm::vec4(glm::vec3(s.tCur), 0.0f);
            s.tCur = glm::vec4(t, glm::length(v - glm::vec3(s.rootVel)) / h);
            s.rootVel = glm::vec4(v, 0.0f);
        }
        s.qCur = q;
        state_[id] = s;
    }
    for (size_t c = 0; c < colliders_.size(); ++c) {
        const HairCollider& col = colliders_[c];
        glm::vec4 q;
        glm::vec3 t;
        boneAt(uint32_t(col.info.y), alpha, q, t);
        glm::vec3 a = hairQuatRotate(q, glm::vec3(col.p0)) + t;
        glm::vec3 b = a;
        if (col.info.x != 0) {
            boneAt(uint32_t(col.info.z >= 0 ? col.info.z : col.info.y), alpha, q, t);
            b = hairQuatRotate(q, glm::vec3(col.p1)) + t;
        }
        capsules_[c].a = glm::vec4(a, col.p0.w);
        capsules_[c].b = glm::vec4(b, 0.0f);
    }
}

// hair_skin.comp mode 1
void RefSolver::finishFrame()
{
    for (uint32_t id = 0; id < guides_; ++id) {
        glm::vec4 q;
        glm::vec3 t;
        rootFrame(id, 1.0f, q, t);
        state_[id].qRender = q;
        state_[id].tRender = glm::vec4(t, 0.0f);
    }
    frac_ = clock_.fraction();
}

// hair_skin.comp mode 0, then hair_sim.comp
void RefSolver::substep(const Substep& sub)
{
    skinSubstep(sub.alpha, sub.reset);
    const uint32_t pps = pps_;
    const float h = u_.shape2.w;
    glm::vec4 sp[kHairGroupSize], stgt[kHairGroupSize];
    glm::vec3 xs[kHairGroupSize], xold[kHairGroupSize], target[kHairGroupSize];
    for (uint32_t strand = 0; strand < guides_; ++strand) {
        const HairStrandState& s = state_[strand];
        for (uint32_t vi = 0; vi < pps; ++vi) {
            uint32_t gv = strand * pps + vi;
            glm::vec4 r = rest_[gv];
            target[vi] = hairQuatRotate(s.qCur, glm::vec3(r)) + glm::vec3(s.tCur);
            xs[vi] = glm::vec3(pos_[gv]);
            xold[vi] = glm::vec3(prev_[gv]);
            if (s.rootVel.w > 0.5f) xs[vi] = xold[vi] = target[vi];
            sp[vi] = glm::vec4(xs[vi], r.w);
            stgt[vi] = glm::vec4(target[vi], 0.0f);
        }
        // 1 integrate + global shape, 2 VSP
        glm::vec3 xn[kHairGroupSize];
        for (uint32_t vi = 0; vi < pps; ++vi) {
            float w = rest_[strand * pps + vi].w;
            glm::vec3 x = xs[vi];
            xn[vi] = target[vi];
            if (w > 0.0f) {
                glm::vec3 tangent = vi > 0u ? hairSafeNormalize(x - glm::vec3(sp[vi - 1u]), glm::vec3(0.0f, 0.0f, -1.0f))
                                            : hairSafeNormalize(glm::vec3(sp[vi + 1u]) - x, glm::vec3(0.0f, 0.0f, -1.0f));
                glm::vec3 n = hairIntegrate(x, xold[vi], tangent, hairSubmersion(x.z, u_), u_);
                if (float(vi) < u_.shape0.w * float(pps)) n += hairStepFraction(u_.shape0.z, h) * (target[vi] - n);
                glm::vec4 qD = hairQuatMul(s.qCur, hairQuatConj(s.qPrev));
                glm::vec3 tD = glm::vec3(s.tCur) - hairQuatRotate(qD, glm::vec3(s.tPrev));
                float c = hairVspCoeff(s.tCur.w, u_);
                xn[vi] = glm::mix(n, hairQuatRotate(qD, n) + tD, c);
                xold[vi] = glm::mix(x, hairQuatRotate(qD, x) + tD, c);
            } else {
                xold[vi] = target[vi];
            }
        }
        for (uint32_t vi = 0; vi < pps; ++vi) sp[vi] = glm::vec4(xn[vi], sp[vi].w);
        // 4 local shape
        float sl = hairLocalStiffness(u_.shape0.y, u_.counts0.x, h);
        for (int it = 0; it < u_.counts0.x; ++it) {
            if (sl <= 0.0f) break;
            for (uint32_t i = 1u; i + 1u < pps; ++i) {
                glm::vec3 del = hairLocalShapeDelta(glm::vec3(sp[i - 1u]), glm::vec3(sp[i]), glm::vec3(sp[i + 1u]),
                                                    glm::vec3(stgt[i]) - glm::vec3(stgt[i - 1u]),
                                                    glm::vec3(stgt[i + 1u]) - glm::vec3(stgt[i]), sl);
                if (sp[i].w > 0.0f) sp[i] -= glm::vec4(del, 0.0f);
                if (sp[i + 1u].w > 0.0f) sp[i + 1u] += glm::vec4(del, 0.0f);
            }
        }
        // 4b capsules, position only
        const float friction = u_.shape2.x;
        for (uint32_t vi = 0; vi < pps; ++vi) {
            if (sp[vi].w <= 0.0f) continue;
            glm::vec3 p = glm::vec3(sp[vi]), keep = xold[vi];
            for (int c = 0; c < u_.counts1.y; ++c) hairCollideCapsule(p, keep, capsules_[c], u_.shape3.z, friction);
            sp[vi] = glm::vec4(p, sp[vi].w);
        }
        // 5 length constraints
        uint32_t a = pps / 2u, b = (pps - 1u) / 2u;
        for (int it = 0; it < u_.counts0.y; ++it) {
            for (uint32_t k = 0; k < a; ++k)
                hairDistanceConstraint(sp[2u * k], sp[2u * k + 1u],
                                       glm::length(glm::vec3(stgt[2u * k + 1u]) - glm::vec3(stgt[2u * k])), u_.shape1.x);
            for (uint32_t k = 0; k < b; ++k)
                hairDistanceConstraint(sp[2u * k + 1u], sp[2u * k + 2u],
                                       glm::length(glm::vec3(stgt[2u * k + 2u]) - glm::vec3(stgt[2u * k + 1u])), u_.shape1.x);
        }
        // 5b strain limit + capsules, root to tip
        for (uint32_t j = 1u; j < pps; ++j) {
            hairStrainLimit(sp[j - 1u], sp[j], glm::length(glm::vec3(stgt[j]) - glm::vec3(stgt[j - 1u])), u_.limits.x);
            if (sp[j].w <= 0.0f) continue;
            glm::vec3 p = glm::vec3(sp[j]), keep = p;
            for (int c = 0; c < u_.counts1.y; ++c) hairCollideCapsule(p, keep, capsules_[c], u_.shape3.z, friction);
            sp[j] = glm::vec4(p, sp[j].w);
        }
        // 6 capsules, 7 finalize
        for (uint32_t vi = 0; vi < pps; ++vi) {
            uint32_t gv = strand * pps + vi;
            float w = rest_[gv].w;
            glm::vec3 x = glm::vec3(sp[vi]);
            if (w > 0.0f) {
                for (int c = 0; c < u_.counts1.y; ++c) hairCollideCapsule(x, xold[vi], capsules_[c], u_.shape3.z, friction);
                hairFinalize(x, xold[vi], target[vi], u_.shape3.w * h);
            }
            last_[gv] = glm::vec4(xs[vi], w);
            pos_[gv] = glm::vec4(x, w);
            prev_[gv] = glm::vec4(xold[vi], w);
        }
    }
}

// hair_follow.comp
std::vector<glm::vec4> RefSolver::renderPositions(std::vector<glm::vec4>* tangents) const
{
    const uint32_t pps = pps_, fpg = uint32_t(u_.counts1.z);
    std::vector<glm::vec4> out(size_t(guides_) * (fpg + 1u) * pps);
    if (tangents) tangents->assign(out.size(), glm::vec4(0.0f));
    glm::vec3 sr[kHairGroupSize];
    for (uint32_t strand = 0; strand < guides_; ++strand) {
        const HairStrandState& s = state_[strand];
        for (uint32_t vi = 0; vi < pps; ++vi)
            sr[vi] = hairRenderPos(glm::vec3(pos_[strand * pps + vi]), glm::vec3(last_[strand * pps + vi]), s, frac_);
        for (uint32_t vi = 0; vi < pps; ++vi) {
            uint32_t ti = vi + 1u < pps ? vi : vi - 1u;
            glm::vec4 tangent = glm::vec4(hairSafeNormalize(sr[ti + 1u] - sr[ti], glm::vec3(0.0f, 0.0f, -1.0f)), 0.0f);
            out[strand * pps + vi] = glm::vec4(sr[vi], 1.0f);
            if (tangents) (*tangents)[strand * pps + vi] = tangent;
            float t01 = float(vi) / float(pps - 1u);
            for (uint32_t f = 0; f < fpg; ++f) {
                glm::vec3 off = hairQuatRotate(s.qRender, glm::vec3(follow_[strand * uint32_t(u_.counts2.x) + f]));
                uint32_t o = ((f + 1u) * guides_ + strand) * pps + vi;
                out[o] = glm::vec4(hairFollowPos(sr[vi], off, t01, u_), 1.0f);
                if (tangents) (*tangents)[o] = tangent;
                if (u_.limits.y > 0.0f) { // HairBraid hook: hair_follow.comp's plait branch
                    glm::vec3 dPdt;
                    glm::vec3 bo = hairBraidOffset(glm::vec3(tangent), hairQuatRotate(s.qRender, glm::vec3(1.0f, 0.0f, 0.0f)),
                                                   follow_[strand * uint32_t(u_.counts2.x) + f], t01,
                                                   glm::vec4(u_.limits.y, u_.limits.z, u_.limits.w, u_.env.y), dPdt);
                    out[o] = glm::vec4(sr[vi] + bo, 1.0f);
                    if (tangents)
                        (*tangents)[o] = glm::vec4(hairSafeNormalize(glm::vec3(tangent) * (glm::length(sr[ti + 1u] - sr[ti]) * float(pps - 1u)) + dPdt,
                                                                     glm::vec3(tangent)), 0.0f);
                }
            }
        }
    }
    return out;
}

glm::vec3 braidOffset(glm::vec3 tangent, glm::vec3 side, glm::vec4 offset, float t01, glm::vec4 braid) // HairBraid hook
{
    glm::vec3 dPdt;
    return hairBraidOffset(tangent, side, offset, t01, braid, dPdt);
}

// hair_skin.comp mode 2 (bounds) + hair_sdf.comp mode 1
void RefSdf::build(std::span<const glm::vec3> vertices, std::span<const uint32_t> indices, std::span<const float> parts)
{
    glm::vec3 bmin(3e38f), bmax(-3e38f);
    for (glm::vec3 v : vertices) {
        bmin = glm::min(bmin, v);
        bmax = glm::max(bmax, v);
    }
    HairSimUniforms u{};
    u.sdfDims = glm::ivec4(dims, int(indices.size() / 3));
    u.sdfParams = glm::vec4(padding, margin, float(band), 0.0f);
    hairSdfFrame(bmin, bmax, u, origin, cellSize);
    // hair_sdf.comp mode 1: per cell the nearest triangle of each part (best), the union the minimum over parts (cells)
    std::vector<glm::vec2> best(size_t(dims.x) * dims.y * dims.z, glm::vec2(kHairSdfInitial, -1.0f));
    cells.assign(best.size(), kHairSdfInitial);
    auto fold = [&] {
        for (size_t i = 0; i < best.size(); ++i) cells[i] = std::min(cells[i], best[i].x), best[i] = glm::vec2(kHairSdfInitial, -1.0f);
    };
    const float tie = 1e-3f * cellSize;
    auto coords = [&](glm::vec3 p) { return glm::ivec3((p - origin) / cellSize); };
    float part = parts.empty() ? 0.0f : -1.0f;
    for (size_t tri = 0; tri + 2 < indices.size(); tri += 3) {
        if (!parts.empty() && parts[indices[tri]] != part) fold(), part = parts[indices[tri]];
        glm::vec3 t0 = vertices[indices[tri]], t1 = vertices[indices[tri + 1]], t2 = vertices[indices[tri + 2]];
        glm::ivec3 b(std::max(int(u.sdfParams.z), 1));
        glm::ivec3 gmin = glm::clamp(coords(glm::min(t0, glm::min(t1, t2)) - glm::vec3(cellSize)) - b, glm::ivec3(0), dims - 1);
        glm::ivec3 gmax = glm::clamp(coords(glm::max(t0, glm::max(t1, t2)) + glm::vec3(cellSize)) + b, glm::ivec3(0), dims - 1);
        for (int z = gmin.z; z <= gmax.z; ++z)
            for (int y = gmin.y; y <= gmax.y; ++y)
                for (int x = gmin.x; x <= gmax.x; ++x) {
                    hairSdfKeep(best[size_t(dims.x * dims.y) * z + size_t(dims.x) * y + x],
                                hairSdfTriangle(glm::vec3(x, y, z) * cellSize + origin, t0, t1, t2), tie);
                }
    }
    fold();
}

float RefSdf::distance(glm::vec3 p) const
{
    glm::ivec3 g = glm::ivec3((p - origin) / cellSize);
    if (glm::any(glm::lessThan(g, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(g, dims - 2))) return kHairSdfInitial;
    size_t i0 = size_t(dims.x * dims.y) * g.z + size_t(dims.x) * g.y + g.x;
    float d[8];
    for (int j = 0; j < 8; ++j) {
        d[j] = cells[i0 + ((j & 1) ? 1 : 0) + ((j & 2) ? dims.x : 0) + ((j & 4) ? dims.x * dims.y : 0)];
        if (d[j] == kHairSdfInitial) return kHairSdfInitial;
    }
    glm::vec3 f = (p - (glm::vec3(g) * cellSize + origin)) / cellSize;
    return hairTrilinear(d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7], f.x, f.y, f.z);
}

// hair_sdf.comp sdfPush
bool RefSdf::push(glm::vec3& x, glm::vec3& xp) const
{
    glm::ivec3 g = glm::ivec3((x - origin) / cellSize);
    if (glm::any(glm::lessThan(g, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(g, dims - 2))) return false;
    size_t i0 = size_t(dims.x * dims.y) * g.z + size_t(dims.x) * g.y + g.x;
    float d[8];
    for (int j = 0; j < 8; ++j) {
        d[j] = cells[i0 + ((j & 1) ? 1 : 0) + ((j & 2) ? dims.x : 0) + ((j & 4) ? dims.x * dims.y : 0)];
        if (d[j] == kHairSdfInitial) return false;
    }
    glm::vec3 f = (x - (glm::vec3(g) * cellSize + origin)) / cellSize;
    float dist = hairTrilinear(d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7], f.x, f.y, f.z);
    if (dist >= margin) return false;
    const float hstep = 0.1f;
    glm::vec3 dir(f.x + hstep < 1.0f ? 1.0f : -1.0f, f.y + hstep < 1.0f ? 1.0f : -1.0f, f.z + hstep < 1.0f ? 1.0f : -1.0f);
    glm::vec3 nd(hairTrilinear(d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7], f.x + hstep * dir.x, f.y, f.z),
                 hairTrilinear(d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7], f.x, f.y + hstep * dir.y, f.z),
                 hairTrilinear(d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7], f.x, f.y, f.z + hstep * dir.z));
    glm::vec3 n = hairSafeNormalize(dir * (nd - glm::vec3(dist)), glm::vec3(0.0f, 0.0f, 1.0f));
    hairContact(x, xp, n, margin - dist, friction);
    return true;
}

bool RefSdf::collide(glm::vec3& x, glm::vec3& xp) const
{
    const glm::vec3 x0 = x;
    if (!push(x, xp)) return false;
    xp += x - x0; // once per frame: a position fix, no velocity (hair_sdf.comp)
    return true;
}
} // namespace ou::hair
