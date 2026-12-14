// hair::RefSolver (the CPU mirror of the GPU hair solver) invariants on a synthetic groom; no game data.
// Tolerances are documented in docs/hair/GPU_SIMULATION.md "Tolerances".
#include "hair/RefSolver.hpp"
#include "hair_groom_fixture.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>
#include <gtest/gtest.h>
#include <glm/gtc/matrix_transform.hpp>

using namespace ou::hair;

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr float kMeter = 316.056f;

using Motion = std::function<glm::mat4(float)>; // world transform of the character at time t (both bones)

glm::mat4 pose(glm::vec3 p, float yaw) { return glm::rotate(glm::translate(glm::mat4(1), p), yaw, glm::vec3(0, 0, 1)); }

RefSolver make(const Groom& g, int rate = 120, SimParams* override = nullptr, float maxStretch = 0.02f)
{
    Groom copy = g;
    if (override) copy.groups[0].sim = *override;
    RefSolver s;
    RefSolver::Options o;
    o.simRate = rate;
    o.maxStretch = maxStretch;
    EXPECT_TRUE(s.init(copy, 0, o));
    return s;
}

void frame(RefSolver& s, float dt, glm::mat4 m, const SimEnv& env = {})
{
    glm::mat4 bones[2] = {m, m};
    s.step(dt, bones, env);
}

// Runs [t0, t1) at a fixed render rate; calls check after every frame.
void run(RefSolver& s, const Motion& motion, float t0, float t1, float fps, const SimEnv& env = {},
         const std::function<void(float)>& check = {})
{
    int frames = int(std::lround((t1 - t0) * fps));
    for (int f = 1; f <= frames; ++f) {
        float t = t0 + float(f) / fps;
        frame(s, 1.0f / fps, motion(t), env);
        if (check) check(t);
    }
}

bool allFinite(const RefSolver& s)
{
    for (glm::vec4 p : s.positions())
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
    for (glm::vec4 p : s.prevPositions())
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
    return true;
}

// Largest length / rest - 1 over the segments with a movable end (extension only: compression is bending).
float maxStretch(const RefSolver& s)
{
    float worst = 0;
    auto p = s.positions();
    uint32_t n = s.pointsPerStrand();
    for (uint32_t g = 0; g < s.guides(); ++g)
        for (uint32_t i = 0; i + 1 < n; ++i) {
            if (p[g * n + i].w <= 0 && p[g * n + i + 1].w <= 0) continue;
            float l = glm::length(glm::vec3(p[g * n + i + 1]) - glm::vec3(p[g * n + i]));
            worst = std::max(worst, l / s.restLength(g, i) - 1.0f);
        }
    return worst;
}

float maxSpeed(const RefSolver& s, float h)
{
    float v = 0;
    for (size_t i = 0; i < s.positions().size(); ++i)
        v = std::max(v, glm::length(glm::vec3(s.positions()[i]) - glm::vec3(s.prevPositions()[i])) / h);
    return v;
}

float maxDiff(std::span<const glm::vec4> a, std::span<const glm::vec4> b)
{
    float d = 0;
    for (size_t i = 0; i < a.size(); ++i) d = std::max(d, glm::length(glm::vec3(a[i]) - glm::vec3(b[i])));
    return d;
}

float meanTipZ(const RefSolver& s)
{
    float z = 0;
    uint32_t n = s.pointsPerStrand();
    for (uint32_t g = 0; g < s.guides(); ++g) z += s.positions()[g * n + n - 1].z;
    return z / float(s.guides());
}

const Motion kStill = [](float) { return glm::mat4(1); };
} // namespace

TEST(HairSolver, RejectsBadGroups)
{
    Groom g = test::makeTestGroom(8);
    RefSolver s;
    g.groups[0].pointsPerStrand = 12;
    EXPECT_FALSE(s.init(g, 0, {}));
    g = test::makeTestGroom(8);
    g.groups[0].influenceWeight.pop_back();
    EXPECT_FALSE(s.init(g, 0, {}));
    EXPECT_FALSE(s.init(test::makeTestGroom(8), 1, {}));
}

// Spin at 4 rev/s, a 50 g stop from 8 m/s, a 3000 unit teleport: finite, bounded speed and stretch, re-posed after the
// teleport.
TEST(HairSolver, ExtremeMotionStaysFinite)
{
    Groom g = test::makeTestGroom();
    RefSolver s = make(g);
    const float h = 1.0f / 120.0f;
    float worstStretch = 0;
    auto check = [&](float) {
        ASSERT_TRUE(allFinite(s));
        EXPECT_LE(maxSpeed(s, h), 4740.0f * 1.001f);
        worstStretch = std::max(worstStretch, maxStretch(s));
    };
    Motion spin = [](float t) { return pose(glm::vec3(0), 4.0f * 2.0f * kPi * t); };
    run(s, spin, 0, 2, 60, {}, check);
    float v = 8 * kMeter;
    Motion sprint = [&](float t) { return pose(glm::vec3(0, -v * (t - 2.0f), 0), 0); }; // 8 m/s
    run(s, sprint, 2, 3, 60, {}, check);
    glm::vec3 stopAt(0, -v * 1.0f, 0);
    // 8 m/s to 0 within one 60 Hz frame = 480 m/s^2 ~ 49 g
    run(s, [&](float) { return pose(stopAt, 0); }, 3, 4, 60, {}, check);
    EXPECT_LT(worstStretch, 0.05f) << "worst stretch " << worstStretch;
    glm::vec3 far = stopAt + glm::vec3(3000, 0, 0);
    frame(s, 1.0f / 60.0f, pose(far, 0));
    ASSERT_TRUE(allFinite(s));
    // re-posed at the new place: every point within a strand length of its skinned bind position
    for (size_t i = 0; i < s.positions().size(); ++i)
        EXPECT_LT(glm::length(glm::vec3(s.positions()[i]) - (glm::vec3(s.rest()[i]) + far)), 64.0f);
    std::printf("[ hair ] extreme motion worst stretch %.4f\n", worstStretch);
}

// Walking-like sway: segments stretch at most 3 % (strain limit 2 % + the final contact push).
TEST(HairSolver, LengthPreserved)
{
    RefSolver s = make(test::makeTestGroom());
    Motion walk = [](float t) {
        return pose(glm::vec3(8.0f * std::sin(2 * kPi * 1.8f * t), -1.5f * kMeter * t, 4.0f * std::sin(2 * kPi * 3.6f * t)),
                    0.3f * std::sin(2 * kPi * 0.9f * t));
    };
    float worst = 0;
    run(s, walk, 0, 3, 60, {}, [&](float) { worst = std::max(worst, maxStretch(s)); });
    EXPECT_LT(worst, 0.03f) << worst;
    std::printf("[ hair ] walk worst stretch %.4f\n", worst);
}

// The same second of root motion rendered at 30 / 60 / 144 / 240 fps lands on the same simulated state, per sim rate;
// 60 Hz and 120 Hz agree within the looser sim-rate tolerance. Run with and without the colliders (the contact response
// is continuous in depth, so grazing contacts do not amplify the small root-interpolation differences).
TEST(HairSolver, FrameRateIndependent)
{
    Motion m = [](float t) {
        return pose(glm::vec3(30.0f * std::sin(2 * kPi * 0.7f * t), -kMeter * t * t, 0), 0.8f * std::sin(2 * kPi * 0.5f * t));
    };
    for (bool collide : {false, true}) {
        Groom g = test::makeTestGroom(32);
        if (!collide) g.colliders.clear();
        std::vector<glm::vec4> ref[2];
        int rates[2] = {60, 120};
        for (int r = 0; r < 2; ++r) {
            for (float fps : {240.0f, 144.0f, 60.0f, 30.0f}) {
                RefSolver s = make(g, rates[r]);
                frame(s, 1.0f / fps, m(0)); // reset frame at t = 0
                run(s, m, 0, 1, fps);
                std::vector<glm::vec4> p(s.positions().begin(), s.positions().end());
                if (ref[r].empty()) {
                    ref[r] = p;
                    continue;
                }
                float d = maxDiff(p, ref[r]);
                std::printf("[ hair ] colliders %d, sim %d Hz, render %.0f fps: max diff vs 240 fps %.4f units\n", collide,
                            rates[r], fps, d);
                EXPECT_LT(d, 0.1f) << rates[r] << " Hz at " << fps << " fps";
            }
        }
        float d = maxDiff(ref[0], ref[1]);
        std::printf("[ hair ] colliders %d, 60 Hz vs 120 Hz sim: max diff %.4f units\n", collide, d);
        EXPECT_LT(d, 3.0f);
    }
}

// The character swings back and forth so the hair hits the body capsule: after every step no movable point is inside
// a collider beyond the margin.
TEST(HairSolver, CapsuleCollision)
{
    RefSolver s = make(test::makeTestGroom());
    Motion swing = [](float t) { return pose(glm::vec3(0, -90.0f * std::sin(2 * kPi * 1.5f * t), 0), 0); };
    float margin = s.uniforms().shape3.z;
    int contacts = 0;
    float deepest = 0;
    run(s, swing, 0, 3, 60, {}, [&](float) {
        for (glm::vec4 p : s.positions()) {
            if (p.w <= 0) continue;
            for (const gpu::HairCapsule& c : s.capsules()) {
                glm::vec3 a(c.a), b(c.b), x(p);
                glm::vec3 seg = b - a;
                float len2 = glm::dot(seg, seg);
                float t = len2 > 0 ? glm::clamp(glm::dot(x - a, seg) / len2, 0.0f, 1.0f) : 0.0f;
                float d = glm::length(x - (a + t * seg)) - c.a.w;
                if (d < margin + 0.5f) ++contacts;
                deepest = std::min(deepest, d - margin);
            }
        }
    });
    EXPECT_GT(contacts, 0) << "the motion never reached a collider";
    EXPECT_GT(deepest, -1e-3f) << "penetration beyond the margin " << deepest;
    std::printf("[ hair ] capsule contacts %d, deepest below margin %.5f\n", contacts, deepest);
}

// Strands start horizontal; in water (drag + buoyancy) they fall slower and rest higher than in air.
TEST(HairSolver, UnderwaterSettlesSlowerAndHigher)
{
    Groom g = test::makeTestGroom(16, 0, true);
    SimParams p = g.groups[0].sim;
    p.globalStiffness = 0;
    p.localStiffness = 0.3f;
    RefSolver air = make(g, 120, &p), water = make(g, 120, &p);
    SimEnv wet;
    wet.submersion = 1;
    wet.waterSurfaceZ = 10000;
    float start = 0;
    for (uint32_t s = 0; s < air.guides(); ++s) start += air.rest()[s * 16 + 15].z / float(air.guides());
    frame(air, 1.0f / 60, glm::mat4(1));
    frame(water, 1.0f / 60, glm::mat4(1), wet);
    run(air, kStill, 0, 0.3f, 60);
    run(water, kStill, 0, 0.3f, 60, wet);
    float airEarly = meanTipZ(air), waterEarly = meanTipZ(water);
    float vAir = maxSpeed(air, 1.0f / 120), vWater = maxSpeed(water, 1.0f / 120);
    run(air, kStill, 0.3f, 4, 60);
    run(water, kStill, 0.3f, 4, 60, wet);
    std::printf("[ hair ] tip z start %.1f; 0.3 s air %.1f water %.1f; 4 s air %.1f water %.1f; speed 0.3 s air %.0f water %.0f\n",
                start, airEarly, waterEarly, meanTipZ(air), meanTipZ(water), vAir, vWater);
    EXPECT_GT(waterEarly, airEarly + 5.0f);
    EXPECT_LT(vWater, vAir);
    EXPECT_GT(meanTipZ(water), meanTipZ(air) + 2.0f);
    EXPECT_LT(meanTipZ(water), start + 1.0f) << "buoyancy below 1 must not float the hair up";
}

// A sudden start (0 -> 6 m/s in one frame): VSP keeps the strands from stretching (mean over segments, strain limit
// off so the solver's own stretch shows) and from trailing as far behind their bind shape as without it.
TEST(HairSolver, VspReducesStretch)
{
    Groom g = test::makeTestGroom(32);
    SimParams off = g.groups[0].sim;
    off.vspCoeff = 0;
    off.vspAccelThreshold = 1e30f;
    float stretch[2] = {0, 0}, trail[2] = {0, 0};
    for (int k = 0; k < 2; ++k) {
        RefSolver s = k == 0 ? make(g, 120, nullptr, 1e9f) : make(g, 120, &off, 1e9f);
        run(s, kStill, 0, 1, 60);
        float v = 6.0f * kMeter;
        Motion dash = [v](float t) { return pose(glm::vec3(0, -v * (t - 1.0f), 0), 0); };
        run(s, dash, 1, 1.25f, 60, {}, [&](float t) {
            auto p = s.positions();
            uint32_t n = s.pointsPerStrand();
            float sum = 0;
            int count = 0;
            for (uint32_t gi = 0; gi < s.guides(); ++gi) {
                for (uint32_t i = 1; i + 1 < n; ++i, ++count)
                    sum += std::max(glm::length(glm::vec3(p[gi * n + i + 1]) - glm::vec3(p[gi * n + i])) / s.restLength(gi, i) - 1.0f, 0.0f);
                glm::vec3 bind = glm::vec3(s.rest()[gi * n + n - 1]) + glm::vec3(0, -v * (t - 1.0f), 0);
                trail[k] = std::max(trail[k], glm::length(glm::vec3(p[gi * n + n - 1]) - bind));
            }
            stretch[k] = std::max(stretch[k], sum / float(count));
        });
    }
    std::printf("[ hair ] sudden start: mean stretch VSP %.5f / off %.5f, tip trail VSP %.1f / off %.1f units\n",
                stretch[0], stretch[1], trail[0], trail[1]);
    EXPECT_LT(stretch[0], stretch[1]);
    EXPECT_LT(trail[0], trail[1]);
}

// hair::SimParams defaults (Lara-like, m/s² gravity): horizontal strands drop well below their start within a second
// (12 m/s² must reach the solver as ~3800 units/s²) and stay within the strain limit.
TEST(HairSolver, GroomDefaultUnitsFall)
{
    Groom g = test::makeTestGroom(16, 0, true);
    g.colliders.clear();
    SimParams defaults;
    RefSolver s = make(g, 120, &defaults);
    float start = 0;
    for (uint32_t i = 0; i < s.guides(); ++i) start += s.rest()[i * 16 + 15].z / float(s.guides());
    float worst = 0;
    run(s, kStill, 0, 1, 60, {}, [&](float) { worst = std::max(worst, maxStretch(s)); });
    std::printf("[ hair ] groom defaults: tip z start %.1f, after 1 s %.1f, worst stretch %.4f\n", start, meanTipZ(s), worst);
    EXPECT_LT(meanTipZ(s), start - 20.0f);
    EXPECT_LT(worst, 0.03f);
}

// No substep this frame (240 fps on a 120 Hz sim): the drawn roots still sit on this frame's skinned roots.
TEST(HairSolver, RenderFollowsRootBetweenSubsteps)
{
    RefSolver s = make(test::makeTestGroom(8));
    frame(s, 1.0f / 240, glm::mat4(1));
    frame(s, 1.0f / 240, glm::mat4(1));
    glm::mat4 m = pose(glm::vec3(5, -3, 1), 0.2f);
    frame(s, 1.0f / 240, m);
    std::vector<glm::vec4> r = s.renderPositions();
    uint32_t n = s.pointsPerStrand(); // follow-major render layout: guide g is strand g
    for (uint32_t g = 0; g < s.guides(); ++g)
        EXPECT_LT(glm::length(glm::vec3(r[g * n]) - glm::vec3(m * glm::vec4(glm::vec3(s.rest()[g * n]), 1))), 1e-3f);
}

TEST(HairSolver, RenderedFollowersKeepAuthoredCurlAndIndependentTangents)
{
    auto groom = test::makeTestGroom(1, 1, true);
    groom.colliders.clear();
    auto& group = groom.groups.front();
    group.sim.gravity = 0;
    group.followCurl = 0.22f;
    auto solver = make(groom);
    frame(solver, 0, glm::mat4(1));
    std::vector<glm::vec3> authored;
    followStrand(group, 0, 0, authored);
    std::vector<glm::vec4> tangents;
    const auto points = solver.renderPositions(&tangents);
    const auto n = group.pointsPerStrand;
    ASSERT_EQ(points.size(), 2 * n);
    for (unsigned i = 0; i < n; ++i)
        EXPECT_LT(glm::distance(glm::vec3(points[n + i]), authored[i]), 0.001f);
    EXPECT_GT(glm::distance(tangents.back(), tangents[n - 1]), 0.04f);
}

// Wet follow strands hug their guide.
TEST(HairSolver, WetFollowStrandsClump)
{
    auto spread = [](float wetness) {
        RefSolver s = make(test::makeTestGroom(8));
        SimEnv env;
        env.wetness = wetness;
        frame(s, 1.0f / 60, glm::mat4(1), env);
        std::vector<glm::vec4> r = s.renderPositions();
        uint32_t n = s.pointsPerStrand(), f = uint32_t(s.uniforms().counts1.z), gs = s.guides();
        float d = 0;
        for (uint32_t g = 0; g < gs; ++g)
            for (uint32_t k = 1; k <= f; ++k)
                d += glm::length(glm::vec3(r[(k * gs + g) * n + n - 1]) - glm::vec3(r[g * n + n - 1]));
        return d;
    };
    EXPECT_LT(spread(1), 0.5f * spread(0));
}

// SDF of a closed box (outward triangles): inside points are pushed out to the margin.
TEST(HairSdf, PushesPointsOutOfClosedMesh)
{
    std::vector<glm::vec3> v;
    for (int i = 0; i < 8; ++i) v.push_back(glm::vec3(i & 1 ? 20 : -20, i & 2 ? 20 : -20, i & 4 ? 20 : -20));
    const uint32_t quads[6][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
    std::vector<uint32_t> idx;
    for (auto& q : quads) idx.insert(idx.end(), {q[0], q[1], q[2], q[0], q[2], q[3]});
    RefSdf sdf;
    sdf.build(v, idx);
    // narrow band: about (1 + band) cells of ~1.07 units around the surface
    EXPECT_NEAR(sdf.distance(glm::vec3(0, 0, 22)), 2.0f, 0.2f);
    EXPECT_NEAR(sdf.distance(glm::vec3(3, -4, 18.5f)), -1.5f, 0.2f);
    EXPECT_EQ(sdf.distance(glm::vec3(0, 0, 0)), 1e10f) << "deep inside is outside the band";
    for (glm::vec3 p : {glm::vec3(0, 0, 19), glm::vec3(18.5f, 3, -2), glm::vec3(-5, -19.2f, 6)}) {
        glm::vec3 x = p, xp = p;
        EXPECT_TRUE(sdf.collide(x, xp));
        EXPECT_GT(sdf.distance(x), sdf.margin - 1.0f) << p.x << " " << p.y << " " << p.z;
    }
}

namespace {
// Signed distance of p to each collider of g at the bind pose (negative inside).
std::vector<float> colliderDistances(const Groom& g, glm::vec3 p)
{
    std::vector<float> d;
    for (const Collider& c : g.colliders) {
        const glm::vec3 a = c.p0, b = c.kind == Collider::Kind::Capsule ? c.p1 : c.p0, ab = b - a;
        const float l2 = glm::dot(ab, ab);
        const float t = l2 > 0 ? glm::clamp(glm::dot(p - a, ab) / l2, 0.0f, 1.0f) : 0.0f;
        d.push_back(glm::length(p - (a + t * ab)) - c.radius);
    }
    return d;
}

RefSdf proxySdf(const Groom& g)
{
    std::vector<gpu::HairCollVertex> verts;
    std::vector<uint32_t> idx;
    sdfProxy(g, verts, idx);
    std::vector<glm::vec3> world;
    std::vector<float> parts;
    for (const gpu::HairCollVertex& v : verts) world.push_back(glm::vec3(v.pos)), parts.push_back(v.pos.w);
    RefSdf sdf;
    sdf.dims = glm::ivec3(32); // VkHair's grid
    sdf.margin = 0.25f;        // SimParams::collisionMargin default
    sdf.build(world, idx, parts);
    return sdf;
}
} // namespace

// The proxy SDF's sign comes from the nearest triangle. Where several triangles share the nearest edge or vertex, every
// one of them must agree on the outside: a negative cell outside the colliders makes collide() push the hair by the
// whole (wrong) depth along a meaningless gradient (the 25x strand tears of collision = sdf).
TEST(HairSdf, ProxySignMatchesColliders)
{
    const Groom g = test::makeTestGroom(8, 0);
    const RefSdf sdf = proxySdf(g);
    int outside = 0, inside = 0, wrongOutside = 0, wrongInside = 0;
    for (int z = 0; z < sdf.dims.z; ++z)
        for (int y = 0; y < sdf.dims.y; ++y)
            for (int x = 0; x < sdf.dims.x; ++x) {
                const float v = sdf.cells[size_t(sdf.dims.x * sdf.dims.y) * z + size_t(sdf.dims.x) * y + x];
                if (v == 1e10f) continue;
                const std::vector<float> d = colliderDistances(g, glm::vec3(x, y, z) * sdf.cellSize + sdf.origin);
                const float nearest = *std::min_element(d.begin(), d.end());
                if (nearest > sdf.cellSize) {
                    ++outside;
                    wrongOutside += v <= 0;
                    continue;
                }
                // Inside the union, over a cell and within the narrow band (band cells) from a collider's surface:
                // deeper, a part may have no triangle in reach and the cell no meaningful value.
                if (nearest < -sdf.cellSize && nearest > -float(sdf.band) * sdf.cellSize) {
                    ++inside;
                    wrongInside += v >= 0;
                }
            }
    EXPECT_GT(outside, 500);
    EXPECT_GT(inside, 50);
    EXPECT_EQ(wrongOutside, 0) << "cells outside the colliders reading inside";
    EXPECT_EQ(wrongInside, 0) << "cells inside the colliders reading outside";
}

// The proxy contains the colliders: a point the SDF pushes out ends outside the true sphere / capsule (an inscribed
// polygon left the hair up to 1.4 units inside the chest capsule).
TEST(HairSdf, PushLeavesTheColliders)
{
    const Groom g = test::makeTestGroom(8, 0);
    const RefSdf sdf = proxySdf(g);
    const glm::vec3 head = g.colliders[0].p0;
    const float r = g.colliders[0].radius;
    int pushed = 0;
    for (int i = 0; i < 64; ++i) { // upper half of the head sphere (clear of the body capsule), spiral directions
        const float zc = 0.3f + 0.7f * (float(i) + 0.5f) / 64.0f, phi = float(i) * 2.399963f;
        const glm::vec3 dir(std::sqrt(1 - zc * zc) * std::cos(phi), std::sqrt(1 - zc * zc) * std::sin(phi), zc);
        glm::vec3 x = head + (r - 0.5f) * dir, xp = x;
        if (!sdf.collide(x, xp)) continue;
        ++pushed;
        EXPECT_GT(colliderDistances(g, x)[0], -0.1f) << "direction " << i;
    }
    EXPECT_GT(pushed, 32);
}

// collision = sdf on the hair self-test's walk: lengths hold like with capsules only.
TEST(HairSdf, WalkKeepsLengths)
{
    const Groom g = test::makeTestGroom(64, 4);
    RefSolver s;
    RefSolver::Options o;
    o.sdf = true;
    ASSERT_TRUE(s.init(g, 0, o));
    const Motion walk = [](float t) {
        return pose(glm::vec3(8 * std::sin(2 * kPi * 1.8f * t), -1.5f * kMeter * t, 4 * std::sin(2 * kPi * 3.6f * t)), 0.3f * std::sin(2 * kPi * 0.9f * t));
    };
    float worst = 0;
    run(s, walk, 0, 2, 60, {}, [&](float) { worst = std::max(worst, maxStretch(s)); });
    EXPECT_TRUE(allFinite(s));
    EXPECT_LT(worst, 0.03f);
}

