#include "physics/Physics.hpp"

#include "engine/FrameClock.hpp"
#include "cdc/Cdc.hpp"
#include "formats/Formats.hpp"
#include "formats/Uber.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <cmath>
#include <cstdlib>
#include <cstring>

using namespace ou;
using physics::vec3;

namespace {

constexpr float kDt = 1.0f / 60.0f;
constexpr float kDeg = 3.14159265f / 180;

// A 700 x 200 x 1000 door panel (mass 100) hanging from a hinge along X at its top (z = 1000).
physics::Scene doorScene(float lo, float hi) {
    physics::ObjectPhysics o;
    o.segments = {glm::mat4(1)};
    physics::Prim p;
    p.kind = physics::PrimKind::Box, p.size = {700, 200, 1000}, p.pos = {0, 0, 500}, p.mass = 100;
    o.prims = {p};
    physics::Scene s;
    const int b = s.addBody(physics::massProps(o), glm::translate(glm::mat4(1), {1000, 2000, 0}));
    s.addHinge(b, {0, 0, 1000}, {1, 0, 0}, lo, hi);
    s.hinges[0].maxTorque = 1e9f;
    return s;
}

} // namespace

// PHYSICS.md "Validation": loadObjectPhysics / loadRagdoll on a synthetic object (ObjectBase +0xA0/+0xA4 -> model DTP
// 20 with two segments; +0x78/+0x7C ragdoll). A missing model DTP, bad segment counts or parents, an HInfo count over
// 4 096, a ragdoll over 24 bones or with a bone parent out of order, and reads past a section throw.
TEST(Physics, LoaderRejectsBadCountsAndParents) {
    std::vector<uint8_t> object(12), ob(0x300), model(0x100);
    const auto put = [](std::vector<uint8_t>& v, size_t o, uint32_t x) { std::memcpy(&v[o], &x, 4); };
    const auto table = [](std::vector<std::pair<uint32_t, uint32_t>> in, std::vector<uint32_t> res) {
        std::vector<uint32_t> w{uint32_t(in.size()), 0, 0, 0, uint32_t(res.size())};
        for (auto [p, t] : in) w.push_back(p), w.push_back(t);
        for (uint32_t p : res) w.push_back(p / 4 | uint32_t(cdc::SectionType::DtpData) << 25);
        std::vector<uint8_t> v(4 * w.size());
        std::memcpy(v.data(), w.data(), v.size());
        return v;
    };
    put(object, 0, 10);
    const auto objRel = table({}, {0});
    ob[0xA0] = 1, put(ob, 0xB0, 20); // one model: DTP 20
    std::vector<std::pair<uint32_t, uint32_t>> obPtrs{{0xA4, 0xB0}}, modelPtrs{{0x0C, 0x40}};
    put(model, 4, 2), put(model, 0x40 + 0x38, uint32_t(-1)), put(model, 0x80 + 0x38, 0);
    std::vector<uint8_t> obRel, modelRel;
    const auto drm = [&] {
        obRel = table(obPtrs, {0xB0}), modelRel = table(modelPtrs, {});
        cdc::Drm d;
        const auto add = [&](cdc::SectionType type, uint32_t id, const std::vector<uint8_t>& data, const std::vector<uint8_t>& rel) {
            cdc::Section s{};
            s.type = type, s.id = id, s.data = data, s.relocations = rel;
            d.sections.push_back(s);
        };
        add(cdc::SectionType::Object, 1, object, objRel);
        add(cdc::SectionType::DtpData, 10, ob, obRel);
        add(cdc::SectionType::DtpData, 20, model, modelRel);
        return d;
    };
    EXPECT_EQ(physics::loadObjectPhysics(drm()).segments.size(), 2u);
    const auto throwsWith = [&](auto&& change, auto&& restore, const char* what) {
        change();
        EXPECT_THROW(physics::loadObjectPhysics(drm()), cdc::FormatError) << what;
        restore();
        EXPECT_NO_THROW(physics::loadObjectPhysics(drm())) << what << " (restored)";
    };
    throwsWith([&] { put(ob, 0xB0, 21); }, [&] { put(ob, 0xB0, 20); }, "model DTP missing");
    throwsWith([&] { put(model, 4, 4097); }, [&] { put(model, 4, 2); }, "segment count over 4 096");
    throwsWith([&] { modelPtrs.clear(); }, [&] { modelPtrs = {{0x0C, 0x40}}; }, "segments without their pointer");
    throwsWith([&] { put(model, 0x80 + 0x38, 1); }, [&] { put(model, 0x80 + 0x38, 0); }, "segment parent = its index");
    throwsWith([&] { put(model, 0x40 + 0x38, 0); }, [&] { put(model, 0x40 + 0x38, uint32_t(-1)); }, "segment 0 parent 0");
    throwsWith([&] { put(model, 4, 4); }, [&] { put(model, 4, 2); }, "segments past the section");
    // segment 0 HInfo (+0x3C) at 0xC0: slot 0 {count, -> spheres}
    throwsWith([&] { modelPtrs.push_back({0x40 + 0x3C, 0xC0}), modelPtrs.push_back({0xC4, 0xE0}), put(model, 0xC0, 4097); },
               [&] { put(model, 0xC0, 0); }, "HInfo count over 4 096");
    throwsWith([&] { put(model, 0xC0, 2); }, [&] { put(model, 0xC0, 0); }, "spheres past the section");

    // Ragdoll: ObjectBase +0x78 set, +0x7C -> record {+0x2C -> 0x78-byte bones, +0x30 count}; bone parent at +0x24.
    ob[0x78] = 1;
    obPtrs = {{0xA4, 0xB0}, {0x7C, 0xC0}, {0xC0 + 0x2C, 0x100}};
    put(ob, 0x100 + 0x24, uint32_t(-1)), put(ob, 0x178 + 0x24, 0);
    put(ob, 0xC0 + 0x30, 2);
    const auto rd = physics::loadRagdoll(drm());
    ASSERT_TRUE(rd);
    EXPECT_EQ(rd->bones.size(), 2u);
    put(ob, 0xC0 + 0x30, 25);
    EXPECT_THROW(physics::loadRagdoll(drm()), cdc::FormatError) << "25 bones";
    put(ob, 0xC0 + 0x30, 2), put(ob, 0x178 + 0x24, 1);
    EXPECT_THROW(physics::loadRagdoll(drm()), cdc::FormatError) << "bone parent = its index";
    put(ob, 0x178 + 0x24, 0), put(ob, 0xC0 + 0x30, 7);
    EXPECT_THROW(physics::loadRagdoll(drm()), cdc::FormatError) << "bones past the section";
}

TEST(Physics, MassPropsBoxMatchesExeFormula) {
    physics::ObjectPhysics o;
    o.segments = {glm::mat4(1)};
    physics::Prim p;
    p.kind = physics::PrimKind::Box, p.size = {10, 100, 200}, p.pos = {0, 0, 50}, p.mass = 12;
    o.prims = {p};
    const auto m = physics::massProps(o);
    EXPECT_FLOAT_EQ(m.mass, 12);
    EXPECT_EQ(m.com, vec3(0, 0, 50));
    // 0x4E9100 MassProps_SetBoxInertia: sides clamped to >= 0.2 * longest (x: 10 -> 40).
    EXPECT_FLOAT_EQ(m.inertia[0][0], 12 * (100.f * 100 + 200 * 200) / 12);
    EXPECT_FLOAT_EQ(m.inertia[1][1], 12 * (40.f * 40 + 200 * 200) / 12);
    EXPECT_FLOAT_EQ(m.inertia[2][2], 12 * (40.f * 40 + 100 * 100) / 12);
}

TEST(Physics, HingeMotorOpensToTargetAndHolds) {
    auto s = doorScene(0, 85 * kDeg);
    EXPECT_NEAR(s.angle(0), 0, 1e-5f);
    s.hinges[0].target = 80 * kDeg;
    float maxAngle = 0;
    for (int i = 0; i < 4 * 60; ++i) s.step(kDt), maxAngle = std::max(maxAngle, s.angle(0));
    EXPECT_NEAR(s.angle(0), 80 * kDeg, 1.5f * kDeg);
    EXPECT_LT(maxAngle, 85.5f * kDeg);
    // The anchor stays put and the body turns only about the hinge axis.
    const auto& h = s.hinges[0];
    const vec3 anchor = glm::vec3(s.bodies[0].model() * glm::vec4(h.localAnchor, 1));
    EXPECT_LT(glm::distance(anchor, h.worldAnchor), 1.0f);
    EXPECT_GT(glm::dot(glm::mat3_cast(s.bodies[0].rot) * h.localAxis, h.worldAxis), 0.9999f);
    // Closing: back to the lower limit.
    s.hinges[0].target = 0;
    for (int i = 0; i < 4 * 60; ++i) s.step(kDt);
    EXPECT_NEAR(s.angle(0), 0, 1.5f * kDeg);
}

TEST(Physics, HingeLimitsStopAFreeSwing) {
    auto s = doorScene(-30 * kDeg, 30 * kDeg);
    s.hinges[0].maxTorque = 0;
    s.setAngle(0, 30 * kDeg);
    float lo = 0, hi = 0;
    for (int i = 0; i < 20 * 60; ++i) {
        s.step(kDt);
        lo = std::min(lo, s.angle(0)), hi = std::max(hi, s.angle(0));
        ASSERT_TRUE(std::isfinite(s.angle(0)));
    }
    EXPECT_LT(hi, 31 * kDeg);
    EXPECT_GT(lo, -31 * kDeg);
    EXPECT_NEAR(s.angle(0), 0, 3 * kDeg); // damped back to hanging straight down
}

TEST(Physics, DeterministicAcrossRenderRates) {
    // The sim steps on the fixed tick whatever the render rate: 30, 60 and 144 Hz frames give the same ticks and
    // bit-identical bodies.
    auto run = [](double hz) {
        auto s = doorScene(0, 85 * kDeg);
        s.hinges[0].target = 70 * kDeg;
        engine::FrameClock clock(1.0 / 60.0);
        while (clock.ticks() < 180) // 3 s
            for (int n = clock.advance(1.0 / hz); n > 0; --n) s.step(float(clock.step()));
        return std::pair{clock.ticks(), s.bodies[0]};
    };
    const auto [t30, b30] = run(30);
    const auto [t60, b60] = run(60);
    const auto [t144, b144] = run(144);
    EXPECT_EQ(t30, t60);
    EXPECT_EQ(t60, t144);
    EXPECT_EQ(std::memcmp(&b30, &b60, sizeof b30), 0);
    EXPECT_EQ(std::memcmp(&b60, &b144, sizeof b60), 0);
}

TEST(Physics, DynamicCollisionQueriesFollowTheTransform) {
    collision::CollisionMesh world;
    auto shape = std::make_shared<collision::CollisionMesh>();
    collision::addBox(*shape, glm::translate(glm::mat4(1), {0, 0, 500}), {700, 200, 1000});
    shape->build();
    world.dynamics.push_back({7, shape, glm::translate(glm::mat4(1), {0, 1000, 0})});
    // Ray toward the closed door: hits its +y face (y = 1100), normal back at the ray.
    auto h = world.raycast({0, 3000, 300}, {0, -1, 0}, 5000);
    ASSERT_TRUE(h);
    EXPECT_NEAR(h->point.y, 1100, 1e-2f);
    EXPECT_EQ(h->dynamic, 0);
    EXPECT_GT(h->normal.y, 0.99f);
    // A capsule walking into it stops at the face; closest point agrees.
    auto c = world.sweepCapsule({0, 1400, 100}, {0, 1400, 412}, 100, {0, -1000, 0});
    ASSERT_TRUE(c);
    EXPECT_NEAR(1400 - 1000 * c->t, 1200, 1.0f);
    auto p = world.closestPoint({0, 1300, 300}, 500);
    ASSERT_TRUE(p);
    EXPECT_NEAR(p->t, 200, 1e-2f);
    // Swing the door up 90 degrees about its top edge (x axis at z = 1000): the doorway is clear below.
    world.dynamics[0].transform = glm::translate(glm::mat4(1), {0, 1000, 1000}) *
                                  glm::rotate(glm::mat4(1), 3.14159265f / 2, {1, 0, 0}) *
                                  glm::translate(glm::mat4(1), {0, 0, -1000});
    EXPECT_FALSE(world.raycast({0, 3000, 300}, {0, -1, 0}, 5000));
    EXPECT_FALSE(world.sweepCapsule({0, 1400, 100}, {0, 1400, 412}, 100, {0, -1000, 0}));
    // ... and now blocks from above.
    auto up = world.groundProbe({0, 1500, 2000}, 3000);
    ASSERT_TRUE(up);
    EXPECT_NEAR(up->point.z, 1100, 1e-2f);
    // Face masks filter dynamics like terrain.
    EXPECT_FALSE(world.groundProbe({0, 1500, 2000}, 3000, 0x00));
}

// ---- real data (skipped without OU_GAME_DIR) -----------------------------------------------------------
namespace {
const cdc::BigfileSet* bigfile() {
    static std::unique_ptr<cdc::BigfileSet> bf;
    if (!bf) {
        const char* g = std::getenv("OU_GAME_DIR");
        if (!g) return nullptr;
        bf = std::make_unique<cdc::BigfileSet>(g);
    }
    return bf.get();
}
} // namespace

TEST(PhysicsRealData, BallcourtDoorObject) {
    const auto* bf = bigfile();
    if (!bf) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto o = physics::loadObjectPhysics(cdc::parseDrm(*bf->read("pc-w\\ca_rb_wall_hpole_door.drm")));
    EXPECT_EQ(o.physClass, physics::kClassRigidBody);
    EXPECT_TRUE(o.oflags & 0x80000000u);
    ASSERT_EQ(o.prims.size(), 3u);
    EXPECT_EQ(o.prims[1].kind, physics::PrimKind::Box);
    EXPECT_EQ(o.prims[0].mass + o.prims[1].mass + o.prims[2].mass, 100);
    EXPECT_NEAR(o.prims[0].size.z, 1026.36f, 0.01f);
    EXPECT_NEAR(o.prims[0].pos.z, 512.86f, 0.01f);
    ASSERT_EQ(o.markers.size(), 1u);
    EXPECT_NEAR(o.markers[0].pos.z, 952.9f, 0.01f);
    EXPECT_EQ(o.markers[0].kind, 2u);
    EXPECT_TRUE(physics::solidShape(o, 0));
}

TEST(PhysicsRealData, BallcourtLeverObject) {
    const auto* bf = bigfile();
    if (!bf) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto o = physics::loadObjectPhysics(cdc::parseDrm(*bf->read("pc-w\\ca_pt_phole_lever.drm")));
    EXPECT_EQ(o.physClass, 6u);
    ASSERT_EQ(o.markers.size(), 1u);
    EXPECT_EQ(o.markers[0].kind, 2u);
    EXPECT_NEAR(o.markers[0].pos.z, 1062.76f, 0.01f);
    EXPECT_NEAR(physics::massProps(o).mass, 50.0f, 1e-4f);
}

// The gameplay camera collides only with objects whose oflags have bit 0x02 (tru.exe 0x5E94C0 CameraCollider_QueryObjects): the Thor slide door
// does, a pole does not (its shape lacks kCameraObjectMask, so camera queries pass through it).
TEST(PhysicsRealData, CameraCollidesOnlyWithFlaggedObjects) {
    const auto* bf = bigfile();
    if (!bf) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto mask = [&](const char* name) {
        const auto o = physics::loadObjectPhysics(cdc::parseDrm(*bf->read(std::string("pc-w\\") + name + ".drm")));
        for (int s = 0; s < int(o.segments.size()); ++s)
            if (const auto shape = physics::solidShape(o, s)) return int(shape->faces[0].mask);
        return -1;
    };
    // Both also have oflags bit 0x08, so they block the targeting line of sight (kSightObjectMask, tru.exe 0x713090 Targeting_CastSightRay).
    EXPECT_EQ(mask("ar_ei_thor_slide_door"), physics::kObjectMask | physics::kCameraObjectMask | physics::kSightObjectMask);
    EXPECT_EQ(mask("ar_pt_pole_a"), physics::kObjectMask | physics::kSightObjectMask);
    EXPECT_EQ(physics::kSightObjectMask & collision::kSightMask, physics::kSightObjectMask);
    EXPECT_EQ(physics::kObjectMask & collision::kSightMask, 0);
    EXPECT_EQ(physics::kCameraObjectMask & collision::kCameraMask, physics::kCameraObjectMask);
    EXPECT_EQ(physics::kObjectMask & collision::kCameraMask, 0);
}

TEST(PhysicsRealData, AllObjectsParse) {
    const auto* bf = bigfile();
    if (!bf) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto list = bf->read("\\tr8\\pc-w\\objectlist.txt");
    ASSERT_TRUE(list);
    size_t objects = 0, prims = 0, boxes = 0, spheres = 0, capsules = 0, rigid = 0;
    for (const auto& [id, name] : formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()})) {
        const auto bytes = bf->read("pc-w\\" + name + ".drm");
        if (!bytes) continue;
        const auto o = physics::loadObjectPhysics(cdc::parseDrm(*bytes));
        ++objects;
        prims += o.prims.size();
        rigid += o.physClass == physics::kClassRigidBody;
        for (const auto& p : o.prims) {
            boxes += p.kind == physics::PrimKind::Box, spheres += p.kind == physics::PrimKind::Sphere;
            capsules += p.kind == physics::PrimKind::Capsule;
            ASSERT_LT(p.segment, int(o.segments.size())) << name;
            ASSERT_TRUE(std::isfinite(p.pos.x) && std::isfinite(p.size.x)) << name;
        }
    }
    // 2026-10-18 survey: every object DRM decodes; 28 rigid bodies (class 34).
    EXPECT_GT(objects, 700u);
    EXPECT_EQ(rigid, 28u);
    EXPECT_GT(boxes, 1000u);
    EXPECT_GT(spheres, 300u);
    EXPECT_GT(capsules, 50u);
    std::printf("objects %zu prims %zu (boxes %zu spheres %zu capsules %zu) rigid %zu\n", objects, prims, boxes, spheres,
                capsules, rigid);
}

// Uber joints on the Jolt scene (one step per 60 Hz tick): a vertical prismatic body falls to its lower limit and
// stops there, its linked follower at half its travel; a motor whose impulse bound exceeds the body's weight per step
// (mass 100, 395: tru.exe's hallway ramps) lifts it to the upper limit; a weaker one (250 < m * g per step, 286) lets it
// slide down; same steps, same result.
TEST(Physics, FractionalGearLinkPreservesPhaseAcrossTurnsAndReengagement) {
    // The inner calendar ring can rotate past 180° and move independently while the lever is out.
    physics::Scene scene;
    physics::Joint1 driver;
    driver.hinge = true, driver.mass = 100, driver.inertia = 100 * 300.0f * 300.0f;
    physics::Joint1 follower = driver;
    constexpr float ratio = 2.0f / 3.0f;
    auto turn = [&](int ticks, float velocity, std::optional<float> offset) {
        std::vector<physics::Scene::JointLink> links;
        if (offset) links.push_back({1, 2, ratio, *offset});
        for (int i = 0; i < ticks; ++i) {
            driver.grip = true, driver.push = velocity;
            scene.setJoints({{1, &driver}, {2, &follower}}, links);
            scene.step(kDt);
            if (offset) ASSERT_NEAR(follower.x, ratio * driver.x + *offset, 0.1f * kDeg) << i;
        }
    };
    turn(320, 2 * kDeg, 0.0f);
    ASSERT_GT(driver.x, 300 * kDeg);
    turn(20, 0, 0.0f);
    const float before = follower.x;
    turn(150, -2 * kDeg, std::nullopt);
    EXPECT_NEAR(follower.x, before, 0.1f * kDeg);
    const float phase = follower.x - ratio * driver.x;
    ASSERT_GT(phase, 90 * kDeg);
    turn(390, -2 * kDeg, phase);
    EXPECT_LT(driver.x, -180 * kDeg);
}

TEST(Physics, IdleLinkageSleepsAndWakesFromEitherEnd) {
    physics::Scene scene;
    physics::Joint1 slider;
    slider.mass = 100, slider.axis = glm::normalize(vec3(-1, 0, -0.00015f)), slider.allowSleep = true;
    physics::Joint1 wheel;
    wheel.hinge = true, wheel.mass = 100, wheel.inertia = 100 * 300.0f * 300.0f, wheel.allowSleep = true;
    constexpr float ratio = 0.15f * kDeg;
    auto step = [&](int ticks, bool slide, bool rotate) {
        for (int i = 0; i < ticks; ++i) {
            if (slide) slider.grip = true, slider.push = 1;
            if (rotate) wheel.grip = true, wheel.push = -ratio;
            scene.setJoints({{1, &slider}, {2, &wheel}}, {{1, 2, ratio}});
            scene.step(kDt);
        }
    };
    step(1800, false, false);
    EXPECT_NEAR(slider.x, 0, 0.3f);
    EXPECT_NEAR(wheel.x, 0, 0.05f * kDeg);
    step(120, true, false);
    EXPECT_GT(wheel.x, 7 * kDeg);
    slider.motor = true;
    step(180, false, false);
    const float atRest = slider.x;
    slider.motor = false;
    step(120, false, true);
    EXPECT_LT(slider.x, atRest - 45.0f);
    EXPECT_NEAR(wheel.x, slider.x * ratio, 0.1f * kDeg);
}

TEST(Physics, CounterweightCarriesTheAnchorAndPreservesSpeedOnRelease) {
    physics::Scene scene;
    physics::Joint1 head;
    head.mass = 400, head.payload = 25 + 5, head.counterweighted = true;
    head.axis = {0, 0.34202014f, -0.93969262f};
    head.x = 10, head.v = 1;
    auto weight = head;
    weight.axis = -head.axis, weight.mass = 450, weight.payload = 0;
    const auto both = std::vector<std::pair<uint64_t, physics::Joint1*>>{{1, &head}, {2, &weight}};
    for (int i = 0; i < 12; ++i) {
        const float v = head.v;
        scene.setJoints(both, {{1, 2, 1}});
        scene.step(kDt);
        // PC stroke 82 after release. Gravity acts on the 20 kg difference.
        EXPECT_NEAR(head.v, 0.995f * v + 1.5f * head.axis.z * 20 / 880, 0.002f);
        EXPECT_NEAR(weight.x, head.x, 0.005f);
    }
    const float v = head.v;
    head.payload -= 5;
    scene.setJoints(both, {});
    scene.step(kDt);
    EXPECT_NEAR(head.v, 0.995f * v - 1.5f * head.axis.z, 0.002f);
    EXPECT_LT(weight.v, 0);
}

TEST(Physics, PairedSliderMotorCarriesGateAndBrakesOnReturn) {
    // ca_ei_lever_grapple_post. The fixed ring rides on the post. Lifting the
    // gate by r*x reflects its weight by r and its inertia by r*r.
    physics::Scene scene;
    physics::Joint1 post, gate;
    post.mass = 70, post.payload = 30 + 5, post.axis = {1, 0, 0};
    gate.mass = 100, gate.axis = {0, 0, 1};
    post.linkedMotor = gate.linkedMotor = true;
    post.motor = true, post.speed = 158.028f / 30, post.force = 474.083f;
    constexpr float ratio = 0.75f;
    const auto step = [&] {
        scene.setJoints({{1, &post}, {2, &gate}}, {{1, 2, ratio}});
        scene.step(kDt);
        EXPECT_NEAR(gate.x, ratio * post.x, 0.005f);
    };
    step();
    EXPECT_NEAR(post.v, (post.force - gate.mass * 3 * ratio) * 0.5f / (105 + gate.mass * ratio * ratio), 0.003f);
    for (int i = 0; i < 32; ++i) step();
    EXPECT_NEAR(post.v, post.speed, 0.003f);
    post.payload -= 5;
    post.speed = post.v = gate.v = 0;
    post.force = 158.028f;
    step();
    EXPECT_NEAR(post.v, (post.force - gate.mass * 3 * ratio) * 0.5f / (100 + gate.mass * ratio * ratio), 0.003f);
}

TEST(Physics, LinkedSliderEasesInAndRecoversFromOvertravel) {
    physics::Scene scene;
    physics::Joint1 post, gate;
    post.mass = 70, post.payload = 35, post.axis = {1, 0, 0};
    gate.mass = 100, gate.axis = {0, 0, 1};
    post.linkedMotor = gate.linkedMotor = post.limited = gate.limited = true;
    post.hi = 1264.2225f, gate.hi = 948.1669f;
    post.motor = true, post.speed = 158.028f / 30, post.force = 474.083f;
    const auto step = [&] {
        scene.setJoints({{1, &post}, {2, &gate}}, {{1, 2, 0.75f}});
        scene.step(kDt);
        EXPECT_NEAR(gate.x, 0.75f * post.x, 0.01f);
    };
    for (int i = 0; i < 470; ++i) step();
    ASSERT_GT(post.x, post.hi - 45);
    for (int i = 0; i < 16; ++i) {
        const float before = post.x;
        step();
        EXPECT_NEAR(post.v, (post.hi + 1 - before) * 0.1f, 0.01f);
        EXPECT_LT(post.x, post.hi);
    }
    for (int i = 0; i < 180; ++i) step();
    EXPECT_NEAR(post.x, post.hi + 1, 0.03f);
    post.payload -= 5, post.speed = 0, post.force = 158.028f;
    for (int i = 0; i < 200 && post.x >= 0; ++i) step();
    ASSERT_LT(post.x, 0);
    step();
    EXPECT_LT(std::abs(post.v), 1.5f);
    for (int i = 0; i < 120; ++i) step();
    EXPECT_NEAR(post.x, -1, 0.1f);
    EXPECT_NEAR(post.v, 0, 0.01f);
}

TEST(Physics, UberJointFallsLiftsAndLinks) {
    physics::Scene s;
    physics::Joint1 ramp;
    ramp.mass = 100, ramp.axis = {0, 0, 1}, ramp.pivot = {1000, 2000, 500};
    ramp.limited = true, ramp.lo = -948.167f, ramp.hi = 0;
    physics::Joint1 follower = ramp;
    follower.pivot.x += 500, follower.limited = false;
    for (int i = 0; i < 120; ++i) s.setJoints({{1, &ramp}, {2, &follower}}, {{1, 2, 0.5f}}), s.step(kDt);
    EXPECT_NEAR(ramp.x, ramp.lo, 2.0f);
    EXPECT_NEAR(ramp.v, 0.0f, 0.5f);
    EXPECT_NEAR(follower.x, 0.5f * ramp.x, 2.0f);
    const auto run = [&](physics::Joint1& j, int n) { for (int i = 0; i < n; ++i) s.setJoints({{1, &j}}, {}), s.step(kDt); };
    ramp.motor = true, ramp.speed = 316.056f / 30.0f, ramp.force = 395.07f;
    float before = ramp.x;
    run(ramp, 1);
    EXPECT_GT(ramp.x, before) << "the motor beats gravity per step";
    run(ramp, 400);
    EXPECT_NEAR(ramp.x, 0.0f, 2.0f);
    ramp.force = 250;
    before = ramp.x;
    run(ramp, 10);
    EXPECT_LT(ramp.x, before - 1.0f);
    physics::Joint1 a = ramp, b = ramp;
    physics::Scene sa, sb;
    for (int i = 0; i < 100; ++i) sa.setJoints({{1, &a}}, {}), sa.step(kDt), sb.setJoints({{1, &b}}, {}), sb.step(kDt);
    EXPECT_EQ(a.x, b.x);
    EXPECT_EQ(a.v, b.v);
    // A hinge with its centre of mass beside the axis swings down toward hanging below the pivot.
    physics::Joint1 arm;
    arm.hinge = true, arm.mass = 10, arm.inertia = 10 * 100.0f * 100.0f, arm.axis = {1, 0, 0}, arm.arm = {0, 100, 0};
    for (int i = 0; i < 60; ++i) s.setJoints({{3, &arm}}, {}), s.step(kDt);
    EXPECT_LT(arm.x, -0.1f) << "turned about +X so the arm points down";
}

// Loose bodies (World: grapple-pulled weights): boxes dropped onto the floor land, stack and settle; one dropped
// tilted tumbles onto a face.
TEST(Physics, LooseBodiesLandStackAndTumble) {
    collision::CollisionMesh floor;
    collision::addBox(floor, glm::translate(glm::mat4(1), {0, 0, -50}), {6000, 6000, 100});
    floor.build();
    physics::ObjectPhysics o;
    o.segments = {glm::mat4(1)};
    physics::Prim p;
    p.kind = physics::PrimKind::Box, p.size = {100, 100, 100}, p.pos = {0, 0, 50}, p.mass = 50, p.head[1] = 0x11;
    o.prims = {p};
    physics::Scene s;
    const std::vector<physics::Scene::Terrain> terrain{{"floor", &floor, vec3(0)}};
    const std::vector<physics::Scene::Loose> loose{
        {1, &o, glm::translate(glm::mat4(1), {0, 0, 300})},
        {2, &o, glm::translate(glm::mat4(1), {10, 0, 500})},
        {3, &o, glm::translate(glm::mat4(1), {1500, 0, 400}) * glm::rotate(glm::mat4(1), 0.6f, {1, 0, 0})}};
    for (int i = 0; i < 6 * 60; ++i) s.setTerrain(terrain), s.setLoose(loose), s.step(kDt);
    const auto m1 = *s.loose(1), m2 = *s.loose(2), m3 = *s.loose(3);
    EXPECT_NEAR(m1[3].z, 0, 5);
    EXPECT_NEAR(m2[3].z, 100, 8) << "stacked on the first";
    EXPECT_NEAR(std::max({std::abs(m3[0].z), std::abs(m3[1].z), std::abs(m3[2].z)}), 1.0f, 0.01f) << "tumbled onto a face";
    EXPECT_LT(m3[3].z, 60) << "fell";
    s.setLoose({}), s.step(kDt);
    EXPECT_FALSE(s.loose(1));
}

TEST(Physics, RemovingOneOfTwoIdenticalPlatformsDoesNotLaunchItsLoad) {
    auto platform = std::make_shared<collision::CollisionMesh>();
    collision::addBox(*platform, glm::translate(glm::mat4(1), {0, 0, -50}), {600, 600, 100});
    platform->build();
    const collision::Dynamic pair[]{{1, platform, glm::mat4(1)}, {2, platform, glm::translate(glm::mat4(1), {0, 0, 500})}};
    physics::ObjectPhysics box;
    box.segments = {glm::mat4(1)};
    physics::Prim p;
    p.kind = physics::PrimKind::Box, p.size = {100, 100, 100}, p.pos = {0, 0, 50}, p.mass = 50;
    box.prims = {p};
    const physics::Scene::Loose load{3, &box, glm::mat4(1)};
    physics::Scene scene;
    scene.setLoose({&load, 1});
    scene.setColliders(pair);
    for (int i = 0; i < 10; ++i) scene.step(kDt);
    ASSERT_NEAR((*scene.loose(3))[3].z, 0, 2);
    scene.setColliders({&pair[1], 1}); // lower platform disappears; upper one has not moved
    for (int i = 0; i < 16; ++i) scene.step(kDt);
    EXPECT_LT((*scene.loose(3))[3].z, -40);
}

TEST(Physics, StreamedTerrainUsesTheFinalPortalOffset) {
    collision::CollisionMesh level;
    collision::addBox(level, glm::translate(glm::mat4(1), {0, 0, -50}), {600, 600, 100});
    level.build();
    const auto prepared = physics::Scene::prepareTerrain(level, {0, 0, 170});
    auto resident = std::move(level);
    physics::Scene s;
    const physics::Scene::Segment ray{{0, 0, 500}, {0, 0, -500}};
    std::optional<physics::Scene::SegmentHit> hit;
    for (float height : {170.f, -200.f, 170.f}) {
        const physics::Scene::Terrain t{"floor", &resident, {0, 0, height}, prepared};
        s.setTerrain({&t, 1});
        s.castSegments({&ray, 1}, {&hit, 1});
        ASSERT_TRUE(hit);
        EXPECT_EQ(hit->mesh, &resident);
        EXPECT_NEAR(hit->point.z, height, 0.5f);
        EXPECT_EQ(s.bodyCount(), 0u);
    }
    // Removing an earlier room moves this one. A fresh query must use its new address and active masks.
    auto moved = std::move(resident);
    for (auto& face : moved.faces) face.mask = 0;
    const physics::Scene::Terrain t{"floor", &moved, {0, 0, 170}, prepared};
    s.setTerrain({&t, 1});
    s.castSegments({&ray, 1}, {&hit, 1});
    EXPECT_FALSE(hit);
}

// Scene::castSegments (the weather's splash segment, the Enhanced shelter test): Jolt rays on the terrain and collider
// shapes stop at the nearest queryable face (a roof over a floor shelters the floor), report its face (material), skip
// faces outside the mask, hit a moved collider where its transform puts it, and add no body to the scene.
TEST(Physics, SegmentQueriesStopUnderCover) {
    collision::CollisionMesh level;
    collision::addBox(level, glm::translate(glm::mat4(1), {0, 0, -50}), {6000, 6000, 100});  // floor, top at z 0
    collision::addBox(level, glm::translate(glm::mat4(1), {0, 0, 1000}), {1000, 1000, 40});  // roof over the middle
    collision::addBox(level, glm::translate(glm::mat4(1), {2000, 0, 1000}), {500, 500, 40}, 0); // outside the mask
    for (size_t f = 12; f < 24; ++f) level.faces[f].material = 7;                              // the roof's faces
    level.build();
    auto block = std::make_shared<collision::CollisionMesh>();
    collision::addBox(*block, glm::mat4(1), {200, 200, 200});
    block->build();
    physics::Scene s;
    const std::vector<physics::Scene::Terrain> terrain{{"level", &level, vec3(0)}};
    s.setTerrain(terrain);
    s.setColliders(std::vector<collision::Dynamic>{{9, block, glm::translate(glm::mat4(1), {-2000, 0, 100})}});
    const std::vector<physics::Scene::Segment> rays{
        {{0, 0, 3000}, {0, 0, -100}},        // onto the roof
        {{0, 0, 500}, {0, 0, -100}},         // under it: the floor
        {{2000, 0, 3000}, {2000, 0, -100}},  // through the masked-out roof onto the floor
        {{-2000, 0, 3000}, {-2000, 0, -100}}, // onto the collider block (top at 200)
        {{4000, 0, 3000}, {4000, 0, 2000}}}; // nothing
    std::vector<std::optional<physics::Scene::SegmentHit>> hits(rays.size());
    s.castSegments(rays, hits);
    ASSERT_TRUE(hits[0] && hits[1] && hits[2] && hits[3]);
    EXPECT_NEAR(hits[0]->point.z, 1020, 0.5f);
    EXPECT_EQ(hits[0]->mesh, &level);
    EXPECT_EQ(level.faces[hits[0]->face].material, 7);
    EXPECT_NEAR(hits[0]->normal.z, 1, 1e-3f);
    EXPECT_NEAR(hits[1]->point.z, 0, 0.5f);
    EXPECT_NE(level.faces[hits[1]->face].material, 7);
    EXPECT_NEAR(hits[2]->point.z, 0, 0.5f);
    EXPECT_NEAR(hits[3]->point.z, 200, 0.5f);
    EXPECT_TRUE(hits[3]->dynamic);
    EXPECT_FALSE(hits[4]);
    EXPECT_EQ(s.bodyCount(), 0u);
    // A frozen SegmentCaster (the Enhanced weather's worker) casts as castSegments did when it was taken, with no mesh
    // pointer, even after the collider moved and the terrain was dropped.
    const auto caster = s.segmentCaster();
    s.setColliders(std::vector<collision::Dynamic>{{9, block, glm::translate(glm::mat4(1), {-2000, 0, 900})}});
    s.setTerrain({});
    std::vector<std::optional<physics::Scene::SegmentHit>> frozen(rays.size());
    caster->cast(rays, frozen);
    for (size_t i = 0; i < rays.size(); ++i) {
        ASSERT_EQ(bool(frozen[i]), bool(hits[i])) << i;
        if (!hits[i]) continue;
        EXPECT_EQ(frozen[i]->point, hits[i]->point) << i;
        EXPECT_EQ(frozen[i]->face, hits[i]->face) << i;
        EXPECT_EQ(frozen[i]->dynamic, hits[i]->dynamic) << i;
        EXPECT_EQ(frozen[i]->mesh, nullptr);
    }
    std::vector<std::optional<physics::Scene::SegmentHit>> live(rays.size());
    s.castSegments(rays, live);
    ASSERT_TRUE(live[3]);
    EXPECT_NEAR(live[3]->point.z, 1000, 0.5f); // the live scene: only the moved block (top at 1000)
    EXPECT_FALSE(live[1]);
}

TEST(Physics, LoadedSliderStopAllowsReleaseInward) {
    physics::Joint1 rail;
    rail.mass = 400, rail.counterweighted = rail.limited = rail.grappleLoaded = true;
    rail.hi = 100;
    physics::Scene scene;
    for (int tick = 0; tick < 100; ++tick) {
        scene.setJoints({{4, &rail}}, {});
        scene.step(1.0f / 60);
        if (!tick) { EXPECT_NEAR(rail.x, -0.05f, 0.001f); }
    }
    EXPECT_NEAR(rail.x, -1.0f, 0.01f);
    rail.velocityDelta = 5;
    scene.setJoints({{4, &rail}}, {});
    scene.step(1.0f / 60);
    EXPECT_GT(rail.x, 0.0f);
}

TEST(Physics, FirstJointImpulseSurvivesRestore) {
    physics::Joint1 rail;
    rail.mass = 400, rail.payload = 30, rail.counterweighted = true;
    rail.axis = {1, 0, 0};
    physics::Scene live, loaded;
    const auto tick = [](physics::Scene& world, physics::Joint1& j) {
        world.setJoints({{751, &j}}, {});
        world.step(1.0f / 60);
    };
    tick(live, rail);
    ASSERT_TRUE(loaded.restore(live.save()));
    auto copy = rail;
    rail.velocityDelta = copy.velocityDelta = 0.27f;
    tick(live, rail);
    tick(loaded, copy);
    ASSERT_TRUE(loaded.lastRestoreApplied());
    EXPECT_NEAR(copy.v, 0.27f, 1e-5f); // the engine damps the prior velocity only
    EXPECT_EQ(copy.x, rail.x);
    EXPECT_EQ(copy.v, rail.v);
    EXPECT_EQ(copy.velocityDelta, 0);
    tick(loaded, copy);
    EXPECT_NEAR(copy.v, 0.995f * rail.v, 1e-5f);
}

// A slot from another topology can introduce a new joint before the first saved
// body. Both constraints must remain independent when the new joint streams out.
TEST(Physics, NewJointCannotStealReservedBodyOnRestore) {
    physics::Joint1 rail;
    rail.mass = 400, rail.axis = {1, 0, 0}, rail.counterweighted = true;
    physics::Scene live, loaded;
    live.setJoints({{751, &rail}}, {});
    live.step(kDt);
    ASSERT_TRUE(loaded.restore(live.save()));
    auto extra = rail;
    extra.pivot = {0, 500, 0};
    loaded.setJoints({{750, &extra}, {751, &rail}}, {});
    loaded.step(kDt);
    EXPECT_FALSE(loaded.lastRestoreApplied());
    rail.velocityDelta = 0.27f;
    loaded.setJoints({{751, &rail}}, {});
    loaded.step(kDt);
    EXPECT_NEAR(rail.v, 0.27f, 1e-5f);
    EXPECT_GT(rail.x, 0);
}

TEST(Physics, KnockClearanceSurvivesRestoreAndExpires) {
    physics::ObjectPhysics block;
    block.segments = {glm::mat4(1)};
    physics::Prim box;
    box.size = {100, 100, 100}, box.mass = 50, box.head[1] = 0x11;
    block.prims = {box};
    physics::Scene::Loose body;
    body.id = -20, body.physics = &block;
    physics::Scene live, loaded;
    live.setLoose({&body, 1});
    const auto version = [](const std::string& data) {
        uint32_t value = 0;
        if (data.size() >= sizeof(value)) std::memcpy(&value, data.data(), sizeof(value));
        return value;
    };
    EXPECT_EQ(version(live.save()), 1u);
    ASSERT_TRUE(live.knock(body.id, {900, 0, 0}, vec3(0)));
    for (int i = 0; i < 3; ++i) live.step(kDt);
    const auto knocked = live.save();
    EXPECT_EQ(version(knocked), 2u);
    ASSERT_TRUE(loaded.restore(knocked));
    EXPECT_EQ(loaded.save(), knocked);
    loaded.setLoose({&body, 1});
    for (int i = 0; i < 12; ++i) {
        live.step(kDt);
        loaded.step(kDt);
        ASSERT_TRUE(loaded.lastRestoreApplied());
        ASSERT_EQ(live.save(), loaded.save()) << i;
    }
    EXPECT_EQ(version(live.save()), 1u);
    auto invalid = knocked;
    uint32_t missing = 0xffffffffu;
    // Single body "l-20", no constraint zeros or constraints. Corrupt the active knock count.
    constexpr size_t countAt = 7 * sizeof(uint32_t);
    ASSERT_GE(invalid.size(), countAt + sizeof(missing));
    std::memcpy(invalid.data() + countAt, &missing, sizeof(missing));
    EXPECT_FALSE(loaded.restore(invalid));
}

TEST(Physics, HookOnSlidingHingeTransmitsThePullAcrossRestore) {
    physics::Joint1 leaf, ring;
    leaf.rail = ring.rail = 2;
    leaf.mass = 240;
    leaf.axis = {-1, 0, 0};
    ring.mass = 25, ring.hinge = true, ring.axis = {0, 1, 0};
    ring.arm = {0, 0, -45}, ring.inertia = 72834;
    ring.hookArm = {-21, 0, -84}, ring.payload = 5;
    ring.grappleLoaded = leaf.grappleLoaded = true;
    auto step = [](physics::Scene& sc, physics::Joint1& panel, physics::Joint1& handle) {
        sc.setJoints({{1, &handle}, {2, &panel}}, {}); // the asset lists the child first
        sc.step(1.0f / 60);
    };
    physics::Scene source, restored;
    for (int t = 0; t < 9; ++t) {
        ring.hookImpulse = {-180, 0, -36};
        step(source, leaf, ring);
    }
    EXPECT_GT(ring.x, 1);
    EXPECT_GT(leaf.x, 0);
    EXPECT_EQ(ring.hookImpulse, glm::vec3(0));
    ASSERT_TRUE(restored.restore(source.save()));
    auto savedLeaf = leaf, savedRing = ring;
    for (int t = 0; t < 24; ++t) {
        if (t == 6) { // unhook and rebuild the unloaded hinge while the panel is moving
            savedRing.payload = ring.payload = 0;
            savedRing.hookArm = ring.hookArm = glm::vec3(0);
            savedRing.grappleLoaded = ring.grappleLoaded = savedLeaf.grappleLoaded = leaf.grappleLoaded = false;
        }
        if (t < 6) savedRing.hookImpulse = ring.hookImpulse = {-70, 0, -25};
        step(source, leaf, ring);
        step(restored, savedLeaf, savedRing);
        ASSERT_TRUE(restored.lastRestoreApplied());
        ASSERT_EQ(leaf.x, savedLeaf.x) << t;
        ASSERT_EQ(ring.x, savedRing.x) << t;
        ASSERT_EQ(ring.v, savedRing.v) << t;
    }
    source.setJoints({}, {});
    EXPECT_EQ(source.bodyCount(), 0u);
}

// The rope can slide across the same moving surface without changing bodies.
// On reload Jolt recreates its pin at the latest contact in model space.
TEST(Physics, RopeBendTracksContactAcrossRestore) {
    physics::ObjectPhysics head;
    head.segments = {glm::mat4(1)};
    physics::Prim box;
    box.kind = physics::PrimKind::Box, box.size = {100, 100, 100}, box.pos = {0, 0, 50}, box.mass = 50;
    head.prims = {box};
    const physics::Scene::Loose loose{7, &head, glm::mat4(1)};
    physics::Scene running, loaded;
    const auto step = [&](physics::Scene& scene, vec3 contact) {
        const vec3 at = vec3(*running.loose(7) * glm::vec4(contact, 1));
        const physics::Scene::RopeBend bend{7, at, contact, {5000, 0, 0}};
        scene.setRopeBends({&bend, 1});
        scene.step(kDt);
    };
    running.setLoose({&loose, 1});
    ASSERT_TRUE(running.loose(7));
    step(running, {0, 0, 100});
    step(running, {0, 8, 100});
    ASSERT_TRUE(loaded.restore(running.save()));
    loaded.setLoose({&loose, 1});
    for (int i = 0; i < 8; ++i) {
        step(loaded, {0, 8, 100});
        step(running, {0, 8, 100});
        ASSERT_TRUE(loaded.lastRestoreApplied());
        ASSERT_EQ(*loaded.loose(7), *running.loose(7)) << "tick " << i;
    }
}

// Scene::save / restore: a scene saved mid-tumble (bodies in contact, a body removed earlier so IDs are not in creation
// order) and restored into a fresh scene whose caller re-creates the same entities continues bit for bit.
TEST(Physics, SavedSceneContinuesBitIdentically) {
    collision::CollisionMesh floor;
    collision::addBox(floor, glm::translate(glm::mat4(1), {0, 0, -50}), {6000, 6000, 100});
    floor.build();
    physics::ObjectPhysics o;
    o.segments = {glm::mat4(1)};
    physics::Prim p;
    p.kind = physics::PrimKind::Box, p.size = {100, 100, 100}, p.pos = {0, 0, 50}, p.mass = 50;
    o.prims = {p};
    const std::vector<physics::Scene::Terrain> terrain{{"floor", &floor, vec3(0)}};
    std::vector<physics::Scene::Loose> loose{
        {7, &o, glm::translate(glm::mat4(1), {0, 0, 200})},
        {1, &o, glm::translate(glm::mat4(1), {20, 0, 400}) * glm::rotate(glm::mat4(1), 0.6f, {1, 0, 0})},
        {2, &o, glm::translate(glm::mat4(1), {-30, 10, 650}) * glm::rotate(glm::mat4(1), 0.4f, {0, 1, 0})}};
    physics::Joint1 ramp; // a joint too: its constraint zero and warm start travel with the state
    ramp.mass = 100, ramp.axis = {0, 0, 1}, ramp.pivot = {3000, 0, 500}, ramp.limited = true, ramp.lo = 400, ramp.hi = 400;
    physics::Scene a;
    const auto tick = [&](physics::Scene& s, physics::Joint1& j) { s.setJoints({{9, &j}}, {}), s.setTerrain(terrain), s.setLoose(loose), s.step(kDt); };
    for (int i = 0; i < 40; ++i) tick(a, ramp);
    loose.erase(loose.begin()); // body 7 goes: its ID is free again
    for (int i = 0; i < 10; ++i) tick(a, ramp);
    const std::string saved = a.save();
    physics::Joint1 copy = ramp;
    physics::Scene b;
    ASSERT_TRUE(b.restore(saved));
    for (int i = 0; i < 90; ++i) tick(a, ramp), tick(b, copy);
    for (const int32_t id : {1, 2}) {
        const auto ma = *a.loose(id), mb = *b.loose(id);
        EXPECT_EQ(std::memcmp(&ma, &mb, sizeof ma), 0) << "body " << id;
    }
    EXPECT_EQ(ramp.x, copy.x);
    EXPECT_EQ(a.save(), b.save());
    EXPECT_FALSE(b.restore("not a state"));
}

// Three-axis joints (Scene::setJoints3; tru.exe engine joint 10, the Thor pillars): a 500 kg pillar rests on the floor
// under gravity, a motor slides it, a push bounded below the floor's friction does not move it and a stronger one does,
// a limit stops it, a locked axis stays, and past the floor's edge it drops into the hollow. A scene saved mid-push
// continues bit for bit.
TEST(Physics, ThreeAxisJointRestsSlidesStopsAndDrops) {
    collision::CollisionMesh floor;
    collision::addBox(floor, glm::translate(glm::mat4(1), {0, 0, -50}), {2000, 2000, 100});      // top 0, x -1000..1000
    collision::addBox(floor, glm::translate(glm::mat4(1), {2000, 0, -350}), {2000, 2000, 100});  // the hollow: top -300
    floor.build();
    const std::vector<physics::Scene::Terrain> terrain{{"floor", &floor, vec3(0)}};
    physics::ObjectPhysics o;
    o.segments = {glm::mat4(1)};
    physics::Prim p;
    p.kind = physics::PrimKind::Box, p.size = {200, 200, 400}, p.pos = {0, 0, 200}, p.mass = 500;
    o.prims = {p};
    physics::Joint3 j;
    j.physics = &o, j.model = glm::translate(glm::mat4(1), {0, 0, 3});
    j.limited[1] = true; // Y locked at 0
    const auto tick = [&](physics::Scene& s, physics::Joint3& q) { s.setJoints3({{5, &q}}), s.setTerrain(terrain), s.setLoose({}), s.step(kDt); };
    physics::Scene a;
    for (int i = 0; i < 60; ++i) tick(a, j);
    EXPECT_NEAR(j.x.z, -3, 1.5f) << "rests on the floor";
    EXPECT_NEAR(j.x.x, 0, 0.5f);
    j.motor[0] = true, j.speed[0] = 2; // 60 units a second, unbounded
    for (int i = 0; i < 60; ++i) tick(a, j);
    EXPECT_NEAR(j.x.x, 60, 3);
    EXPECT_NEAR(j.v.x, 2, 0.05f);
    j.motor[0] = false;
    for (int i = 0; i < 60; ++i) tick(a, j);
    const float rest = j.x.x;
    EXPECT_NEAR(j.v.x, 0, 0.01f) << "the floor's friction stops it";
    // Her push takes the floor's friction off the body (286 a step here; tru.exe's block gains speed by her bound
    // alone, docs/GAMEPLAY.md "Push and pull objects"): 0.2 a step along what is missing of (4, 3); Y is locked, so
    // its 3 stay missing and X gets the smaller share. (Before: a push under the friction did not move it.)
    for (int i = 0; i < 60; ++i) j.push = {4, 3, 0}, j.pushBound = 100, tick(a, j);
    EXPECT_NEAR(j.x.x, rest + 85, 5) << "a bounded push gains speed by its bound a step, not at once (60 x 2 = 120)";
    EXPECT_EQ(j.push, vec3(0)) << "a push lasts one step";
    for (int i = 0; i < 30; ++i) j.grip = true, j.pushBound = 569, tick(a, j); // held: no velocity asked, 1.14 a step off it
    EXPECT_NEAR(j.v.x, 0, 0.01f) << "her grip stops it";
    EXPECT_FALSE(j.grip) << "a grip lasts one step";
    const float held = j.x.x;
    j.limited[0] = true, j.lo[0] = held - 160, j.hi[0] = held + 30;
    for (int i = 0; i < 20; ++i) j.push = {4, 3, 0}, j.pushBound = 569, tick(a, j);
    EXPECT_GT(j.x.x, held + 20);
    const std::string saved = a.save(); // mid-push
    physics::Joint3 copy = j;
    physics::Scene b;
    ASSERT_TRUE(b.restore(saved));
    for (int i = 0; i < 90; ++i) {
        j.push = copy.push = {4, 3, 0}, j.pushBound = copy.pushBound = 569;
        tick(a, j), tick(b, copy);
    }
    EXPECT_EQ(std::memcmp(&j.x, &copy.x, sizeof j.x), 0);
    EXPECT_EQ(std::memcmp(&j.v, &copy.v, sizeof j.v), 0);
    EXPECT_EQ(a.save(), b.save());
    EXPECT_NEAR(j.x.x, held + 30, 1) << "held at its limit";
    EXPECT_NEAR(j.x.y, 0, 0.5f) << "the locked axis";
    j.limited[0] = false;
    for (int i = 0; i < 400 && j.x.x < 1300; ++i) j.push = {6, 0, 0}, j.pushBound = 569, tick(a, j);
    for (int i = 0; i < 90; ++i) tick(a, j);
    EXPECT_GT(j.x.x, 1100);
    EXPECT_NEAR(j.x.z, -303, 2) << "dropped into the hollow";
}

// Pressure plates (World::stepPhysics): a plate body on a prismatic joint whose motor lifts it stays up unloaded; a
// kinematic weight (Lara, 55 kg) over it presses it to its limit and it rises once she leaves; a loose box landing on
// it presses it by contact. Lara's proxy shoves a loose box she walks into. A scene saved mid-press continues bit for bit.
// A push block (a body on a three-axis joint) weighs on a pressure plate through its contacts: pushed off the floor's
// edge onto a plate lying flush with it, the plate gives way under it (its motor holds 20 kg) and carries it at the
// bottom of its travel; the floor's edge then stands 60 over the plate and keeps the block on it.
TEST(Physics, PushBlockWeighsOnAPlate) {
    auto plateMesh = std::make_shared<collision::CollisionMesh>();
    collision::addBox(*plateMesh, glm::translate(glm::mat4(1), {0, 0, -10}), {400, 400, 20}); // top 0, x -200..200
    plateMesh->build();
    const std::vector<collision::Dynamic> meshes{{1, plateMesh, glm::mat4(1)}};
    collision::CollisionMesh floor;
    collision::addBox(floor, glm::translate(glm::mat4(1), {1200, 0, -50}), {2000, 2000, 100}); // top 0, x 200..2200
    floor.build();
    const std::vector<physics::Scene::Terrain> terrain{{"floor", &floor, vec3(0)}};
    physics::ObjectPhysics o;
    o.segments = {glm::mat4(1)};
    physics::Prim p;
    p.kind = physics::PrimKind::Box, p.size = {200, 200, 200}, p.pos = {0, 0, 100}, p.mass = 90;
    o.prims = {p};
    physics::Joint1 plate;
    plate.mass = 20, plate.limited = true, plate.lo = -60, plate.hi = 0;
    plate.motor = true, plate.speed = 4, plate.force = (20 + 20) * physics::kJointGravity * 0.5f;
    physics::Joint3 block;
    block.physics = &o, block.model = glm::translate(glm::mat4(1), {600, 0, 1});
    physics::Scene s;
    const auto tick = [&] {
        s.setPlates(std::vector<physics::Scene::Plate>{{1, meshes}}, {}), s.setJoints({{1, &plate}}, {});
        s.setJoints3({{5, &block}}), s.setTerrain(terrain), s.setLoose({}), s.step(kDt);
    };
    for (int i = 0; i < 60; ++i) tick();
    EXPECT_NEAR(block.x.z, -1, 1.5f) << "on the floor";
    EXPECT_NEAR(plate.x, 0, 1) << "unloaded: held up";
    for (int i = 0; i < 600 && block.x.x > -600; ++i) block.push = {-4, 0, 0}, tick(); // 120 units a second toward the plate
    for (int i = 0; i < 90; ++i) tick();
    EXPECT_NEAR(plate.x, -60, 2) << "the block's 90 kg press it down";
    EXPECT_NEAR(block.x.z, -61, 3) << "the block stands on the plate";
    EXPECT_LT(block.x.x, -480) << "wholly off the floor";
    for (int i = 0; i < 240; ++i) block.push = {4, 0, 0}, tick();
    EXPECT_NEAR(block.x.x, -500, 3) << "pushed back, it stops against the floor's edge, 60 over the sunk plate";
    EXPECT_NEAR(block.x.z, -61, 3);
    EXPECT_NEAR(plate.x, -60, 2);
}

TEST(Physics, PlateTracksChangesToItsContactSurface) {
    auto mesh = std::make_shared<collision::CollisionMesh>();
    collision::addBox(*mesh, glm::translate(glm::mat4(1), {0, 0, -10}), {200, 200, 20});
    mesh->build();
    collision::Dynamic surface{1, mesh, glm::mat4(1)};
    const physics::Scene::Plate pad{1, {&surface, 1}};
    physics::Scene::Weight load{{0, 0, 0}, 55};
    physics::Joint1 plate;
    plate.mass = 20, plate.limited = true, plate.lo = -60, plate.hi = 0;
    plate.motor = true, plate.speed = 4, plate.force = (plate.mass + 20) * physics::kJointGravity * 0.5f;
    physics::Scene scene;
    const auto settle = [&] {
        for (int i = 0; i < 60; ++i) {
            load.at.z = plate.x;
            scene.setPlates({&pad, 1}, {&load, 1});
            scene.setJoints({{1, &plate}}, {});
            scene.step(kDt);
        }
    };
    settle();
    EXPECT_NEAR(plate.x, -60, 2);
    surface.shape.reset();
    settle();
    EXPECT_NEAR(plate.x, 0, 1) << "disabled collision must not keep a weight on the plate";
    surface.shape = mesh;
    surface.transform[3].x = 400;
    settle();
    EXPECT_NEAR(plate.x, 0, 1);
    load.at.x = 400;
    settle();
    EXPECT_NEAR(plate.x, -60, 2);
    surface.transform[3].x = 0;
    settle();
    EXPECT_NEAR(plate.x, 0, 1) << "the previous bind transform no longer supports the load";
}

TEST(Physics, PlatesWeighedByContactsAndProxyPushesLooseBodies) {
    auto plateMesh = std::make_shared<collision::CollisionMesh>();
    collision::addBox(*plateMesh, glm::translate(glm::mat4(1), {0, 0, -10}), {200, 200, 20});
    plateMesh->build();
    const std::vector<collision::Dynamic> meshes{{1, plateMesh, glm::mat4(1)}};
    collision::CollisionMesh floor;
    collision::addBox(floor, glm::translate(glm::mat4(1), {2000, 0, -50}), {2000, 2000, 100});
    floor.build();
    const std::vector<physics::Scene::Terrain> terrain{{"floor", &floor, vec3(0)}};
    physics::ObjectPhysics o;
    o.segments = {glm::mat4(1)};
    physics::Prim p;
    p.kind = physics::PrimKind::Box, p.size = {60, 60, 60}, p.pos = {0, 0, 30}, p.mass = 50;
    o.prims = {p};
    physics::Joint1 plate;
    plate.mass = 20, plate.limited = true, plate.lo = -60, plate.hi = 0;
    plate.motor = true, plate.speed = 4, plate.force = (20 + 20) * physics::kJointGravity * 0.5f;
    std::vector<physics::Scene::Loose> loose;
    std::vector<physics::Scene::Weight> weights;
    physics::Scene::Character lara{{1500, 0, 0}, 40, 180, 55};
    const auto tick = [&](physics::Scene& s, physics::Joint1& j) {
        s.setPlates(std::vector<physics::Scene::Plate>{{1, meshes}}, weights), s.setJoints({{1, &j}}, {});
        s.setCharacter(&lara), s.setTerrain(terrain), s.setLoose(loose), s.step(kDt);
    };
    physics::Scene s;
    for (int i = 0; i < 30; ++i) tick(s, plate);
    EXPECT_NEAR(plate.x, 0, 1) << "unloaded: held up";
    weights = {{{0, 0, 0}, 55}};
    for (int i = 0; i < 60; ++i) weights[0].at.z = plate.x, tick(s, plate); // she rides it down
    EXPECT_NEAR(plate.x, -60, 2) << "Lara on it";
    weights.clear();
    for (int i = 0; i < 60; ++i) tick(s, plate);
    EXPECT_NEAR(plate.x, 0, 1) << "rises back";
    loose = {{2, &o, glm::translate(glm::mat4(1), {0, 0, 50})}, {3, &o, glm::translate(glm::mat4(1), {1600, 0, 0})}};
    for (int i = 0; i < 60; ++i) tick(s, plate);
    EXPECT_NEAR(plate.x, -60, 2) << "a loose box landed on it";
    EXPECT_NEAR((*s.loose(2))[3].z, -60, 5);
    const float boxX = (*s.loose(3))[3].x;
    for (int i = 0; i < 30; ++i) lara.feet.x += 4, tick(s, plate);
    EXPECT_GT((*s.loose(3))[3].x, boxX + 50) << "shoved by her proxy";
    physics::Joint1 copy = plate;
    physics::Scene b;
    ASSERT_TRUE(b.restore(s.save()));
    for (int i = 0; i < 30; ++i) lara.feet.x += 4, tick(s, plate), tick(b, copy);
    EXPECT_EQ(plate.x, copy.x);
    EXPECT_EQ(s.save(), b.save());
}

// A two-wheel vehicle (Scene::setVehicles, Jolt VehicleConstraint + MotorcycleController) on a flat floor: it settles on
// its springs, drives forward under throttle, brakes to a stop, steers, and a scene saved mid-run continues bit for bit.
TEST(Physics, VehicleDrivesBrakesAndSavesBitIdentically) {
    collision::CollisionMesh floor;
    collision::addBox(floor, glm::translate(glm::mat4(1), {0, 0, -50}), {200000, 200000, 100});
    floor.build();
    physics::ObjectPhysics o;
    o.segments = {glm::mat4(1)};
    physics::Prim chassis;
    chassis.kind = physics::PrimKind::Box, chassis.size = {80, 500, 150}, chassis.pos = {0, 0, 250}, chassis.mass = 150;
    o.prims = {chassis};
    physics::VehicleSpec spec;
    spec.physics = &o;
    for (const float y : {-230.0f, 230.0f}) {
        physics::VehicleSpec::Wheel w;
        w.attach = {0, y, 250}, w.travel = 250, w.radius = 100, w.mass = 10, w.frequency = 2.7f, w.damping = 0.35f;
        w.drive = 0.5f, w.brake = 400, w.steer = y < 0 ? 0.5f : 0.0f, w.raise = 0.7f;
        spec.wheels.push_back(w);
    }
    spec.maxTorque = 30, spec.minRpm = 1000, spec.maxRpm = 18000, spec.torque = {1, 1}, spec.ratio = 40, spec.reverseRatio = 160, spec.reverseTorque = 20;
    spec.maxPitchRoll = 0.74f;
    const std::vector<physics::Scene::Terrain> terrain{{"floor", &floor, vec3(0)}};
    physics::VehicleDrive drive;
    const auto tick = [&](physics::Scene& s) {
        const physics::Scene::Vehicle v{5, &spec, glm::mat4(1), drive};
        s.setTerrain(terrain), s.setVehicles({&v, 1}), s.step(kDt);
    };
    physics::Scene a;
    for (int i = 0; i < 60; ++i) tick(a);
    auto st = *a.vehicle(5);
    EXPECT_EQ(st.contacts, 3u) << "both wheels down";
    EXPECT_NEAR(st.model[3].z, 100 - 25, 15) << "on its springs: wheels 100 below at full extension, the weight sags them";
    EXPECT_LT(glm::length(st.vel), 20);
    drive.forward = 1;
    for (int i = 0; i < 120; ++i) tick(a);
    st = *a.vehicle(5);
    const float fast = -st.vel.y; // model -Y forward
    EXPECT_GT(fast, 1000) << "accelerated";
    EXPECT_LT(std::abs(st.vel.x), 50) << "straight";
    const std::string saved = a.save();
    physics::Scene b;
    ASSERT_TRUE(b.restore(saved));
    drive.forward = 0, drive.right = 1;
    for (int i = 0; i < 30; ++i) tick(a), tick(b);
    drive.right = 0, drive.brake = 1;
    for (int i = 0; i < 180; ++i) tick(a), tick(b);
    const auto sa = *a.vehicle(5), sb = *b.vehicle(5);
    EXPECT_LT(glm::length(sa.vel), 30) << "braked to a stop";
    EXPECT_GT(std::abs(sa.model[3].x), 50) << "steered off the line";
    EXPECT_EQ(std::memcmp(&sa.model, &sb.model, sizeof sa.model), 0);
    EXPECT_EQ(a.save(), b.save());
    a.setVehicles({}), a.step(kDt);
    EXPECT_FALSE(a.vehicle(5));

    // The chassis must pass a mask-zero curtain, but stop at a motorcycle barrier. The wheels
    // must stay on the road beneath a class-11-excluded surface, including across restore.
    const auto ride = [&](uint8_t mask, bool narrow = false) {
        collision::CollisionMesh road;
        collision::addBox(road, glm::translate(glm::mat4(1), {0, 0, 95}), {4000, 20000, 10});
        for (auto& f : road.faces) f.rays = collision::kSkipVehicle;
        collision::addBox(road, glm::translate(glm::mat4(1), {0, 0, -50}), {4000, 20000, 100});
        collision::addBox(road, glm::translate(glm::mat4(1), {0, -1100, 500}), {4000, 20, 1000}, mask);
        if (narrow)
            for (float x : {-200.0f, 200.0f})
                collision::addBox(road, glm::translate(glm::mat4(1), {x, -1100, 500}), {200, 20, 1000});
        road.build();
        const physics::Scene::Terrain t{"road", &road, vec3(0), physics::Scene::prepareTerrain(road, vec3(0))};
        physics::Scene s;
        s.setTerrain({&t, 1});
        physics::Scene::Vehicle v{5, &spec, glm::mat4(1), {}};
        for (int i = 0; i < 180; ++i) {
            if (i == 60) {
                EXPECT_NEAR(s.vehicle(5)->model[3].z, 75, 15);
                EXPECT_TRUE(s.restore(s.save()));
                s.setTerrain({&t, 1});
            }
            v.drive.forward = i >= 60;
            s.setVehicles({&v, 1});
            s.step(kDt);
        }
        return -s.vehicle(5)->model[3].y;
    };
    EXPECT_GT(ride(0), 1500);
    EXPECT_NEAR(ride(collision::kBikeTerrainBit), 840, 100);

    // Like the passage past the displaced rubble in Mexico: only the central chassis fits. Changing just
    // the category on the same outboard prims must make the narrow opening impassable again.
    for (float x : {-150.0f, 150.0f}) {
        auto side = chassis;
        side.pos.x = x;
        side.head[2] = 9;
        side.mass = 0;
        o.prims.push_back(side);
    }
    EXPECT_GT(ride(0, true), 1500);
    EXPECT_NEAR(ride(collision::kBikeTerrainBit, true), 840, 100);
    o.prims[1].head[2] = o.prims[2].head[2] = 0;
    EXPECT_NEAR(ride(0, true), 840, 100);
}

// Ragdolls (Scene::setRagdolls): a three-bone chain (root, a hinged bone, a cone-twist bone) dropped over a 300-unit
// step falls, lands on both levels and sleeps; its joints keep the bones together; a scene saved mid-fall and restored
// into a fresh scene whose caller re-creates the same ragdoll continues bit for bit.
TEST(Physics, RagdollFallsDownAStepJointsHoldAndSaves) {
    collision::CollisionMesh floor;
    collision::addBox(floor, glm::translate(glm::mat4(1), {0, 0, -50}), {6000, 6000, 100});
    collision::addBox(floor, glm::translate(glm::mat4(1), {-1500, 0, 150}), {3000, 6000, 300}); // a 300-unit ledge at x < 0
    floor.build();
    physics::RagdollDef def;
    def.mass = 60;
    physics::RagdollBone root, hinge, cone;
    root.segment = 0, root.endSegment = 1, root.massShare = 50, root.radius = 30;
    hinge.segment = 1, hinge.endSegment = 2, hinge.parent = 0, hinge.massShare = 30, hinge.radius = 20, hinge.joint = 1;
    hinge.axis1 = {1, 0, 0}, hinge.limits[0] = -90, hinge.limits[1] = 0, hinge.friction = 10;
    cone.segment = 2, cone.endSegment = 3, cone.parent = 1, cone.massShare = 20, cone.radius = 15, cone.joint = 3;
    cone.axis1 = {1, 0, 0}, cone.limits[0] = -20, cone.limits[1] = 20, cone.limits[4] = 40, cone.friction = 10;
    def.bones = {root, hinge, cone};
    const std::vector<vec3> bind{{0, 0, 0}, {0, 0, 200}, {0, 0, 400}, {0, 0, 550}};
    // lying along +X across the ledge's edge, 200 above the lower floor
    const glm::mat4 lie = glm::rotate(glm::mat4(1), 1.5707964f, vec3(0, 1, 0));
    std::vector<glm::mat4> frames;
    for (const vec3& b : {bind[0], bind[1], bind[2]}) frames.push_back(glm::translate(glm::mat4(1), vec3(-250, 0, 500)) * lie * glm::translate(glm::mat4(1), b));
    const std::vector<vec3> velocity(3, vec3(0));
    const std::vector<physics::Scene::Terrain> terrain{{"floor", &floor, vec3(0)}};
    const physics::Scene::Ragdoll r{4, &def, bind, frames, velocity, vec3(0, 0, 500), vec3(0, 0, -3000)};
    const auto tick = [&](physics::Scene& s) { s.setTerrain(terrain), s.setRagdolls({&r, 1}), s.step(kDt); };
    physics::Scene a;
    for (int i = 0; i < 20; ++i) tick(a);
    const std::string saved = a.save();
    physics::Scene b;
    ASSERT_TRUE(b.restore(saved));
    std::optional<physics::Scene::RagdollPose> pa, pb;
    for (int i = 0; i < 600 && !(pa && pa->asleep); ++i) tick(a), tick(b), pa = a.ragdoll(4), pb = b.ragdoll(4);
    ASSERT_TRUE(pa && pb);
    EXPECT_TRUE(pa->asleep) << "settled";
    ASSERT_EQ(pa->frames.size(), 3u);
    EXPECT_EQ(std::memcmp(pa->frames.data(), pb->frames.data(), sizeof(glm::mat4) * 3), 0) << "bit for bit after the load";
    EXPECT_EQ(a.save(), b.save());
    const auto end = [&](size_t k) { return vec3(pa->frames[k] * glm::vec4(bind[k + 1] - bind[k], 1)); };
    for (size_t k = 0; k < 2; ++k) // each bone's end stays at its child's start (the joint pivots)
        EXPECT_LT(glm::distance(end(k), vec3(pa->frames[k + 1][3])), 5.0f) << "joint " << k + 1;
    EXPECT_NEAR(pa->frames[0][3].z, 300 + 30, 15) << "the root rests on the ledge";
    EXPECT_LT(end(2).z, 300.0f) << "the far end hangs or lies below the ledge top";
    a.setRagdolls({}), a.step(kDt);
    EXPECT_FALSE(a.ragdoll(4));
}

// Scene::ragdollJoints (Lara's death-ragdoll joint sounds, tru.exe 0x4F2840 JointSound_UpdateContact with lara.drm DTP 961): one entry per
// jointed bone, the child's spin relative to its parent, and the limits acting when the chain folds on landing.
TEST(Physics, RagdollJointsReportSpinAndLimitHits) {
    collision::CollisionMesh floor;
    collision::addBox(floor, glm::translate(glm::mat4(1), {0, 0, -50}), {6000, 6000, 100});
    collision::addBox(floor, glm::translate(glm::mat4(1), {-1500, 0, 150}), {3000, 6000, 300});
    floor.build();
    physics::RagdollDef def;
    def.mass = 60;
    physics::RagdollBone root, hinge, cone;
    root.segment = 0, root.endSegment = 1, root.massShare = 50, root.radius = 30;
    hinge.segment = 1, hinge.endSegment = 2, hinge.parent = 0, hinge.massShare = 30, hinge.radius = 20, hinge.joint = 1;
    hinge.axis1 = {1, 0, 0}, hinge.limits[0] = -90, hinge.limits[1] = 0, hinge.friction = 10;
    cone.segment = 2, cone.endSegment = 3, cone.parent = 1, cone.massShare = 20, cone.radius = 15, cone.joint = 3;
    cone.axis1 = {1, 0, 0}, cone.limits[0] = -20, cone.limits[1] = 20, cone.limits[4] = 40, cone.friction = 10;
    def.bones = {root, hinge, cone};
    const std::vector<vec3> bind{{0, 0, 0}, {0, 0, 200}, {0, 0, 400}, {0, 0, 550}};
    const glm::mat4 lie = glm::rotate(glm::mat4(1), 1.5707964f, vec3(0, 1, 0));
    std::vector<glm::mat4> frames;
    for (const vec3& b : {bind[0], bind[1], bind[2]}) frames.push_back(glm::translate(glm::mat4(1), vec3(-250, 0, 500)) * lie * glm::translate(glm::mat4(1), b));
    const std::vector<vec3> velocity(3, vec3(0));
    const std::vector<physics::Scene::Terrain> terrain{{"floor", &floor, vec3(0)}};
    const physics::Scene::Ragdoll r{4, &def, bind, frames, velocity, vec3(0, 0, 500), vec3(0, 0, -3000)};
    physics::Scene s;
    EXPECT_TRUE(s.ragdollJoints(4).empty());
    int limited = 0;
    float fastest = 0;
    for (int i = 0; i < 240; ++i) {
        s.setTerrain(terrain), s.setRagdolls({&r, 1}), s.step(kDt);
        const auto joints = s.ragdollJoints(4);
        ASSERT_EQ(joints.size(), 2u);
        EXPECT_EQ(joints[0].bone, 1);
        EXPECT_EQ(joints[1].bone, 2);
        for (const auto& j : joints) limited += j.atLimit, fastest = std::max(fastest, j.angular);
    }
    EXPECT_GT(limited, 0) << "a limit acted while the chain folded over the ledge";
    EXPECT_GT(fastest, 30.0f) << "fast enough for DTP 961's impact band (30..100 degrees/s)";
}

// Poacher ragdoll record (ObjectBase +0x7C): 15 bones, mass shares summing to 100, the pelvis root on segments 2 -> 3.
TEST(PhysicsRealData, PoacherRagdoll) {
    const auto* bf = bigfile();
    if (!bf) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto r = physics::loadRagdoll(cdc::parseDrm(*bf->read("pc-w\\poacher.drm")));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->mass, 60.0f);
    EXPECT_EQ(r->radiusScale, 2.0f);
    ASSERT_EQ(r->bones.size(), 15u);
    float share = 0;
    for (const auto& b : r->bones) share += b.massShare;
    EXPECT_NEAR(share, 100, 1e-3f);
    EXPECT_EQ(r->bones[0].segment, 2);
    EXPECT_EQ(r->bones[0].endSegment, 3);
    EXPECT_EQ(r->bones[0].parent, -1);
    EXPECT_EQ(r->bones[0].joint, 0);
    EXPECT_EQ(r->bones[5].joint, 1);                // forearm hinge
    EXPECT_EQ(r->bones[5].limits[0], -125.0f);
    EXPECT_EQ(r->bones[2].joint, 3);                // head cone
    EXPECT_EQ(r->bones[2].radius, 30.0f);           // 15 x 2
    EXPECT_EQ(r->bones[1].friction, 150.0f);
    EXPECT_FALSE(physics::loadRagdoll(cdc::parseDrm(*bf->read("pc-w\\ca_rb_wall_hpole_door.drm"))));
}

// Buoyancy (Scene::setWater, tru.exe 0x6AD070 WaterVolume_UpdateContents / 0x4DEE60 PhysPrimitive_ApplyBuoyancy, per primitive by its buoyancy percent): a 100-unit box of
// 10 kg (220 kg/m^3) floats with 22 % of it under the surface; one of 100 kg (2200 kg/m^3) sinks to the floor, and so
// does a light one whose primitive has no buoyancy percent (0: no buoyancy at all).
TEST(Physics, LooseBodiesFloatOrSinkInWater) {
    collision::CollisionMesh floor;
    collision::addBox(floor, glm::translate(glm::mat4(1), {0, 0, -50}), {6000, 6000, 100});
    floor.build();
    const auto box = [](float mass, int8_t buoyancy) {
        physics::ObjectPhysics o;
        o.segments = {glm::mat4(1)};
        physics::Prim p;
        p.kind = physics::PrimKind::Box, p.size = {100, 100, 100}, p.pos = {0, 0, 50}, p.mass = mass, p.head[1] = 0x11, p.buoyancy = buoyancy;
        o.prims = {p};
        return o;
    };
    const physics::ObjectPhysics light = box(10, 100), heavy = box(100, 100), dense = box(10, 0);
    physics::Scene s;
    const std::vector<physics::Scene::Terrain> terrain{{"floor", &floor, vec3(0)}};
    const std::vector<physics::Scene::Loose> loose{{1, &light, glm::translate(glm::mat4(1), {0, 0, 300})},
                                                   {2, &heavy, glm::translate(glm::mat4(1), {1000, 0, 300})},
                                                   {3, &dense, glm::translate(glm::mat4(1), {-1000, 0, 300})}};
    const std::vector<physics::Scene::Water> water{{vec3(0, 0, 0), vec3(3000, 3000, 500), {1, 0}, 500.0f}};
    for (int i = 0; i < 20 * 60; ++i) s.setTerrain(terrain), s.setLoose(loose), s.setWater(water), s.step(kDt);
    const float z = (*s.loose(1))[3].z; // bottom face; Jolt's convex radius rounds the box, so not exactly 22 under
    EXPECT_GT(z, 500 - 60.0f) << "floats";
    EXPECT_LT(z, 500 - 10.0f) << "partly under the surface";
    EXPECT_NEAR((*s.loose(2))[3].z, 0, 5) << "sinks";
    EXPECT_NEAR((*s.loose(3))[3].z, 0, 5) << "no buoyancy percent: sinks";
}

// A sphere afloat rides the waves under it (the plane at the surface + waves over each primitive's centre, 0x6AD070 WaterVolume_UpdateContents):
// half a 210-unit ball of 70 % buoyancy under a swell of 100 units heaves with it, a quarter period behind at most.
TEST(Physics, FloatingSphereRidesTheWaves) {
    physics::ObjectPhysics ball;
    ball.segments = {glm::mat4(1)};
    physics::Prim p;
    p.kind = physics::PrimKind::Sphere, p.radius = 210, p.mass = 1000, p.head[1] = 0x11, p.buoyancy = 70;
    ball.prims = {p};
    physics::Scene s;
    const std::vector<physics::Scene::Loose> loose{{1, &ball, glm::mat4(1)}};
    static constexpr float kAmp = 100, kSpeed = 0.7f;
    physics::Scene::Water water{vec3(0, 0, -5000), vec3(50000, 50000, 5000), {1, 0}, 0.0f};
    water.waves = [](const void*, glm::vec2, double t) { return kAmp * (std::cos(kSpeed * float(t)) - 1.0f); };
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < 30 * 60; ++i) {
        water.seconds = i * double(kDt);
        s.setLoose(loose), s.setWater({&water, 1}), s.step(kDt);
        if (i < 10 * 60) continue;
        const float z = (*s.loose(1))[3].z;
        lo = std::min(lo, z), hi = std::max(hi, z);
    }
    EXPECT_GT(hi - lo, 1.5f * kAmp) << "heaves with the swell (2 x 100 crest to trough)";
    EXPECT_LT(hi - lo, 2.6f * kAmp);
    EXPECT_LT(hi, 0.0f) << "never above the crest";
    EXPECT_GT(lo, -2 * kAmp - 210.0f) << "afloat";
}

// The switches' "use" record [O data]: class 6 without an engagement list keeps its default set in the physical record
// itself (+0x70 {id -1, -> records, count}): one kind-8 record, a cylinder with a facing cone (tru.exe 0x6F3C60 Engagement_TestRecord).
TEST(PhysicsRealData, SwitchesCarryOneUseRecord) {
    const auto* bf = bigfile();
    if (!bf) GTEST_SKIP() << "OU_GAME_DIR not set";
    struct Want { const char* name; float radius, heading, half; };
    for (const Want& want : {Want{"ms_ei_switch_oneway_wall", 553.1f, 0, 95}, Want{"ma_ei_switch_wall_chapel", 790.1f, 0, 95},
                             Want{"ma_ei_wall_switch_electric", 553.1f, 15, 64}, Want{"ar_ei_switch_oneway", 632.1f, -89, 93}}) {
        const auto o = physics::loadObjectPhysics(cdc::parseDrm(*bf->read(std::string("pc-w\\") + want.name + ".drm")));
        EXPECT_EQ(o.physClass, 6u) << want.name;
        ASSERT_EQ(o.engagements.size(), 1u) << want.name;
        EXPECT_EQ(o.engagements[0].id, -1) << want.name;
        ASSERT_EQ(o.engagements[0].records.size(), 1u) << want.name;
        const auto& e = o.engagements[0].records[0];
        EXPECT_EQ(e.kind, 8) << want.name;
        EXPECT_EQ(e.shape, 2) << want.name;
        EXPECT_EQ(e.segment, -1) << want.name;
        EXPECT_NEAR(e.radius, want.radius, 0.1f) << want.name;
        EXPECT_NEAR(glm::degrees(e.heading), want.heading, 0.01f) << want.name;
        EXPECT_NEAR(glm::degrees(e.half), want.half, 0.01f) << want.name;
    }
    // an anim-graph object keeps its list (+0x68): the default set is not added to it
    const auto eye = physics::loadObjectPhysics(cdc::parseDrm(*bf->read("pc-w\\ms_ani_eye_puzzle_piece.drm")));
    EXPECT_FALSE(eye.engagements.empty());
}

// Seal 5701 uncovers the ramp by switching model 1 off. The visible floor
// and the ramp occupy the same tile, not the same elevation.
TEST(PhysicsReal, TraproomsTerrainSwitchRetiresPreparedSeal) {
    const char* g = std::getenv("OU_GAME_DIR");
    if (!g) GTEST_SKIP();
    const cdc::BigfileSet bf(g);
    const auto drm = cdc::parseDrm(std::move(*bf.read("pc-w\\l4_traprooms.drm")));
    auto col = collision::loadLevelCollision(drm);
    ASSERT_TRUE(col.setTerrainGroupEnabled(7, false));
    ASSERT_TRUE(col.setTerrainGroupEnabled(1, true));
    const auto prepared = physics::Scene::prepareTerrain(col, vec3(0));
    const physics::Scene::Terrain t{"l4_traprooms", &col, vec3(0), prepared};
    const physics::Scene::Segment ray{{7100, -32800, 4900}, {7100, -32800, 3000}};
    physics::Scene scene;
    for (bool closed : {true, false, true}) {
        ASSERT_TRUE(col.setTerrainGroupEnabled(1, closed));
        scene.setTerrain({&t, 1});
        std::optional<physics::Scene::SegmentHit> hit;
        scene.castSegments({&ray, 1}, {&hit, 1}, collision::kTerrainMask);
        ASSERT_TRUE(hit);
        EXPECT_NEAR(hit->point.z, closed ? 4422.f : 3591.f, 2.f);
    }
}

// Scene::castSegments against the level collision it stands in for (CollisionMesh::raycast): 4096 vertical segments over
// l4_ballcourt hit the same faces at the same heights (and the time per ray, printed: 0.22 us Jolt, 0.43 us ours there).
TEST(PhysicsReal, SegmentQueriesMatchLevelCollision) {
    const char* g = std::getenv("OU_GAME_DIR");
    if (!g) GTEST_SKIP();
    const cdc::BigfileSet bf(g);
    const auto drm = cdc::parseDrm(std::move(*bf.read("pc-w\\l4_ballcourt.drm")));
    const collision::CollisionMesh col = collision::loadLevelCollision(drm);
    physics::Scene s;
    const std::vector<physics::Scene::Terrain> terrain{{"bc", &col, vec3(0)}};
    s.setTerrain(terrain);
    std::vector<physics::Scene::Segment> segs;
    uint32_t r = 1;
    auto rnd = [&] { r = r * 1103515245u + 12345u; return float((r >> 8) & 0xFFFF) / 65535.0f; };
    for (int i = 0; i < 4096; ++i) {
        const vec3 p(27431 + (rnd() - 0.5f) * 8000, 23521 + (rnd() - 0.5f) * 8000, 2556);
        segs.push_back({p + vec3(0, 0, 3000), p - vec3(0, 0, 3000)});
    }
    std::vector<std::optional<physics::Scene::SegmentHit>> hits(segs.size());
    s.castSegments({segs.data(), 1}, {hits.data(), 1}); // builds the query shape
    auto t0 = std::chrono::steady_clock::now();
    s.castSegments(segs, hits);
    auto t1 = std::chrono::steady_clock::now();
    int nj = 0, nc = 0, agree = 0;
    for (size_t i = 0; i < segs.size(); ++i) {
        const auto h = col.raycast(segs[i].from, {0, 0, -1}, 6000);
        nj += hits[i].has_value(), nc += h.has_value();
        agree += hits[i].has_value() == h.has_value() && (!h || std::abs(h->point.z - hits[i]->point.z) < 1.0f);
    }
    auto t2 = std::chrono::steady_clock::now();
    EXPECT_EQ(agree, int(segs.size()));
    EXPECT_GT(nj, 1000);
    std::printf("faces %zu: jolt %.3f us/ray, collision %.3f us/ray; hits %d / %d, agree %d / %zu\n", col.faces.size(),
                std::chrono::duration<double, std::micro>(t1 - t0).count() / segs.size(),
                std::chrono::duration<double, std::micro>(t2 - t1).count() / segs.size(), nj, nc, agree, segs.size());
}

// The grapple rope body (physics::stepRopeSwing, tru.exe 0x6A4570 Rope_CreateBody / 0x699960 RopeBend_CreateJoint): a 55 kg body on a rope joint under the
// rope's 8.5 units / frame^2 swings as a pendulum of the rope's length (period 2 pi sqrt(L / g) at small amplitude), never
// farther from the pivot than the rope, slack never pushed out, and the same inputs give the same tick bit for bit.
TEST(Physics, RopeSwingIsARopePendulum) {
    const float g = 8.5f * 900.0f, L = 3000.0f, dt = 1.0f / 60.0f;
    const vec3 pivot(100, -200, 5000);
    physics::RopeSwing r{pivot, L, pivot + L * vec3(std::sin(0.1f), 0, -std::cos(0.1f)), vec3(0), 55, g, 0};
    float far = 0;
    int crossings = 0;
    double first = -1, last = -1;
    for (int i = 1; i <= 60 * 12; ++i) {
        const float vx0 = r.vel.x;
        physics::stepRopeSwing(r, dt);
        far = std::max(far, glm::distance(r.pos, pivot));
        if (vx0 < 0 && r.vel.x >= 0) { // a turning point on the -x side, once per period
            if (first < 0) first = i * dt;
            last = i * dt, ++crossings;
        }
    }
    ASSERT_GE(crossings, 2);
    EXPECT_NEAR((last - first) / (crossings - 1), 2 * 3.14159265 * std::sqrt(L / g), 0.05);
    EXPECT_LT(far, L + 1.0f);

    physics::RopeSwing slack{pivot, L, pivot - vec3(0, 0, 1000), vec3(0), 55, g, 0}, again = slack;
    physics::stepRopeSwing(slack, dt);
    EXPECT_NEAR(slack.vel.z, -g * dt, 1.0f) << "slack: a free fall";
    physics::stepRopeSwing(again, dt);
    EXPECT_EQ(std::memcmp(&slack, &again, sizeof slack), 0) << "repeatable";
}

// Survey (OU_SWITCH_SURVEY=1): every switch / lever intro of every unit (script::Runtime's name rule) and whether its use
// record has a stand pose (pose type 3 at an HInfo marker the object has: Lara walks up, docs/GAMEPLAY.md "Walking up to
// a switch") or not (the placement rule). Prints "unit uid name class kind8 poseType marker hasMarker", and every insert
// record (K5 lines).
TEST(PhysicsRealData, SwitchStandPoseSurvey) {
    const auto* bf = bigfile();
    if (!bf || !std::getenv("OU_SWITCH_SURVEY")) GTEST_SKIP() << "OU_GAME_DIR and OU_SWITCH_SURVEY not set";
    const auto ol = bf->read("\\tr8\\pc-w\\objectlist.txt");
    const auto ul = bf->read("\\tr8\\pc-w\\unitlist.txt");
    ASSERT_TRUE(ol && ul);
    const auto names = formats::parseObjectList({reinterpret_cast<const char*>(ol->data()), ol->size()});
    const std::string text(ul->begin(), ul->end());
    std::map<std::string, physics::ObjectPhysics> cache;
    for (size_t pos = text.find('\n') + 1; pos < text.size();) {
        const size_t nl = std::min(text.find('\n', pos), text.size());
        std::string line = text.substr(pos, nl - pos);
        pos = nl + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty()) continue;
        const std::string unit = line.substr(line.rfind('\\') + 1);
        const auto data = bf->read("pc-w\\" + unit + ".drm");
        if (!data) continue;
        std::vector<formats::Intro> intros;
        try {
            intros = formats::parseUnit(cdc::parseDrm(*data)).intros;
        } catch (const std::exception&) { continue; }
        for (const auto& in : intros) {
            const auto n = names.find(in.objectId);
            if (n == names.end()) continue;
            std::string low = n->second;
            for (auto& c : low) c = char(std::tolower(static_cast<unsigned char>(c)));
            const bool named = low.find("switch") != std::string::npos || low.find("swich") != std::string::npos || low.find("lever") != std::string::npos;
            auto it = cache.find(n->second);
            if (it == cache.end()) {
                physics::ObjectPhysics p;
                if (const auto od = bf->read("pc-w\\" + n->second + ".drm")) try { p = physics::loadObjectPhysics(cdc::parseDrm(*od)); } catch (const std::exception&) {}
                it = cache.emplace(n->second, std::move(p)).first;
            }
            const auto& p = it->second;
            int kind8 = 0, pose = -1, marker = -1;
            const physics::Engagement* rec = nullptr;
            for (const auto& set : p.engagements)
                for (const auto& e : set.records)
                    if (e.kind == 8 && !kind8++) pose = e.poseType, marker = e.poseMarker, rec = &e;
            if (p.physClass == 79 && !it->second.engagements.size()) // an uber object: its sections' sets (start and state actions)
                if (const auto od = bf->read("pc-w\\" + n->second + ".drm")) {
                    const auto drm = cdc::parseDrm(*od);
                    if (const auto u = formats::loadUberObject(drm))
                        for (size_t si = 0; si < u->sections.size(); ++si) {
                            std::vector<int32_t> offs{u->sections[si].engagement};
                            for (const auto& acts : u->sections[si].stateActions)
                                for (const auto& a : acts) offs.push_back(a.engagement);
                            for (const int32_t off : offs)
                                if (off >= 0)
                                    if (const auto set = physics::loadEngagementSet(drm, uint32_t(off)))
                                        for (const auto& e : set->records)
                                            std::printf("UBER %s %d sec %zu kind %d pose %d marker %d off %.1f use %.1f face %.1f settle %d noAlign %d\n", n->second.c_str(), in.uniqueId, si,
                                                        e.kind, e.poseType, e.poseMarker, e.poseOffset.x / 3.1605f, e.useDistance, glm::degrees(e.facing), e.settleFrames, e.noAlign);
                        }
                }
            for (const auto& set : p.engagements) // the insert records (kind 5): "K5 unit uid name pose marker use face settle noAlign"
                for (const auto& e : set.records)
                    if (e.kind == 5)
                        std::printf("K5 %s %d %s pose %d marker %d use %.1f face %.1f settle %d noAlign %d\n", unit.c_str(), in.uniqueId, n->second.c_str(),
                                    e.poseType, e.poseMarker, e.useDistance, glm::degrees(e.facing), e.settleFrames, e.noAlign);
            if (!named && !kind8) continue;
            const bool has = std::ranges::any_of(p.hmarkers, [&](const auto& m) { return m.id == marker; });
            std::printf("SW %s %d %s %d %d %d %d %d %d\n", unit.c_str(), in.uniqueId, n->second.c_str(), p.physClass, kind8, pose, marker, int(has), int(named));
            if (rec) std::printf("REC %s off %.3f %.3f %.3f use %.1f face %.1f settle %d noAlign %d\n", n->second.c_str(), rec->poseOffset.x / 3.1605f,
                                 rec->poseOffset.y / 3.1605f, rec->poseOffset.z / 3.1605f, rec->useDistance, glm::degrees(rec->facing), rec->settleFrames, rec->noAlign);
        }
    }
}
