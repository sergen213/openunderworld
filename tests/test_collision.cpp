#include "collision/Collision.hpp"
#include "formats/Formats.hpp"
#include <glm/common.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <gtest/gtest.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <random>

using namespace ou;
using collision::CollisionMesh;
using collision::vec3;

namespace {

void addTri(CollisionMesh& m, vec3 a, vec3 b, vec3 c) {
    const auto base = uint32_t(m.vertices.size());
    m.vertices.insert(m.vertices.end(), {a, b, c});
    m.faces.push_back({{base, base + 1, base + 2}});
}

// Floor z = 0 over [-500, 500]^2 split into 2x10x10 triangles, plus a wall x = 200.
CollisionMesh room() {
    CollisionMesh m;
    for (int i = 0; i < 10; ++i)
        for (int j = 0; j < 10; ++j) {
            const float x0 = -500 + 100.f * i, y0 = -500 + 100.f * j, x1 = x0 + 100, y1 = y0 + 100;
            addTri(m, {x0, y0, 0}, {x1, y0, 0}, {x1, y1, 0});
            addTri(m, {x0, y0, 0}, {x1, y1, 0}, {x0, y1, 0});
        }
    addTri(m, {200, -500, 0}, {200, 500, 0}, {200, 500, 400});
    addTri(m, {200, -500, 0}, {200, 500, 400}, {200, -500, 400});
    m.build();
    return m;
}

} // namespace

// COLLISION.md "Validation": loadLevelCollision on a synthetic unit (one terrain group, one float mesh of one face);
// a face vertex out of range, arrays past the section, missing pointers and a non-general section 0 throw.
TEST(Collision, LoaderRejectsMalformedMeshes) {
    std::vector<uint8_t> d(0x1C0, 0);
    const auto set32 = [&](size_t o, uint32_t v) { std::memcpy(&d[o], &v, 4); };
    const auto setf = [&](size_t o, float v) { std::memcpy(&d[o], &v, 4); };
    set32(0x90 + 8, 1);                                          // Terrain: one group
    set32(0x100 + 0x40, 1), set32(0x100 + 0x44, 1), set32(0x100 + 0x48, 3);
    d[0x100 + 0x54] = 1;                                         // float vertices
    setf(0x160 + 16, 100), setf(0x160 + 32 + 4, 100);            // (0,0,0) (100,0,0) (0,100,0)
    set32(0x190, 0), set32(0x194, 1), set32(0x198, 2);
    d[0x1B0 + 13] = 1;                                           // the BIH leaf holds the face
    std::map<uint32_t, uint32_t> ptr{{0x00, 0x90}, {0x9C, 0xB0}, {0xB0 + 0x38, 0x100},
                                     {0x130, 0x160}, {0x134, 0x190}, {0x138, 0x1B0}};
    std::vector<uint8_t> rel;
    auto type = cdc::SectionType::General;
    const auto load = [&] {
        rel.clear();
        for (uint32_t v : {uint32_t(ptr.size()), 0u, 0u, 0u, 0u}) rel.insert(rel.end(), {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)});
        for (auto [p, t] : ptr)
            for (uint32_t v : {p, t}) rel.insert(rel.end(), {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)});
        cdc::Drm drm;
        cdc::Section s{};
        s.type = type, s.data = d, s.relocations = rel;
        drm.sections.push_back(s);
        return collision::loadLevelCollision(drm);
    };
    const auto m = load();
    ASSERT_EQ(m.faces.size(), 1u);
    EXPECT_EQ(m.vertices.size(), 3u);
    const auto throwsWith = [&](auto&& change, auto&& restore, const char* what) {
        change();
        EXPECT_THROW(load(), cdc::FormatError) << what;
        restore();
        EXPECT_NO_THROW(load()) << what << " (restored)";
    };
    throwsWith([&] { set32(0x198, 3); }, [&] { set32(0x198, 2); }, "face vertex >= the vertex count");
    throwsWith([&] { set32(0x100 + 0x48, 100); }, [&] { set32(0x100 + 0x48, 3); }, "vertices past the section");
    throwsWith([&] { set32(0x100 + 0x44, 10); }, [&] { set32(0x100 + 0x44, 1); }, "faces past the section");
    throwsWith([&] { set32(0x100 + 0x40, 100); }, [&] { set32(0x100 + 0x40, 1); }, "BIH past the section");
    throwsWith([&] { set32(0x90 + 8, 100); }, [&] { set32(0x90 + 8, 1); }, "terrain groups past the section");
    throwsWith([&] { ptr[0xB0 + 0x38] = 0x1A0; }, [&] { ptr[0xB0 + 0x38] = 0x100; }, "mesh header past the section");
    throwsWith([&] { ptr.erase(0x134); }, [&] { ptr[0x134] = 0x190; }, "face pointer missing");
    throwsWith([&] { ptr.erase(0x9C); }, [&] { ptr[0x9C] = 0xB0; }, "group pointer missing");
    throwsWith([&] { ptr.erase(0x00); }, [&] { ptr[0x00] = 0x90; }, "no Level::terrain");
    throwsWith([&] { ptr[0x00] = 0x1B0; }, [&] { ptr[0x00] = 0x90; }, "Terrain past the section");
    throwsWith([&] { type = cdc::SectionType::DtpData; }, [&] { type = cdc::SectionType::General; }, "section 0 not general");
}

TEST(Collision, RaycastFloorAndWall) {
    const auto m = room();
    auto h = m.raycast({10, 20, 100}, {0, 0, -5}, 1000);
    ASSERT_TRUE(h);
    EXPECT_NEAR(h->t, 100, 1e-3);
    EXPECT_NEAR(h->point.z, 0, 1e-3);
    EXPECT_NEAR(h->normal.z, 1, 1e-5); // faces the ray origin
    h = m.raycast({10, 20, -100}, {0, 0, 1}, 1000);
    ASSERT_TRUE(h);
    EXPECT_NEAR(h->normal.z, -1, 1e-5); // double-sided, normal flipped toward the origin
    EXPECT_FALSE(m.raycast({10, 20, 100}, {0, 0, -1}, 99));     // out of range
    EXPECT_FALSE(m.raycast({10, 20, 100}, {1, 0, 0}, 50));      // parallel, wall too far
    h = m.raycast({0, 0, 100}, {1, 0, 0}, 1000);
    ASSERT_TRUE(h);
    EXPECT_NEAR(h->point.x, 200, 1e-3);
    EXPECT_NEAR(h->normal.x, -1, 1e-5);
    // Ray exactly on BVH slab planes (axis-aligned through vertices) must still hit.
    h = m.groundProbe({100, 100, 50}, 100);
    ASSERT_TRUE(h);
    EXPECT_NEAR(h->point.z, 0, 1e-3);
}

TEST(Collision, MaskAndIgnoredFaces) {
    CollisionMesh m;
    addTri(m, {-10, -10, 0}, {10, -10, 0}, {0, 10, 0});
    addTri(m, {-10, -10, -5}, {10, -10, -5}, {0, 10, -5});
    addTri(m, {-10, -10, -9}, {10, -10, -9}, {0, 10, -9});
    m.faces[0].flags = 0x40; // skipped by tru.exe queries
    m.faces[1].mask = 2;
    m.build();
    EXPECT_NEAR(m.groundProbe({0, 0, 10}, 100)->point.z, -5, 1e-4);
    EXPECT_NEAR(m.groundProbe({0, 0, 10}, 100, 1)->point.z, -9, 1e-4);
}

TEST(Collision, MatchesBruteForce) {
    std::mt19937 rng(1234);
    std::uniform_real_distribution<float> u(-1000, 1000), s(-60, 60);
    CollisionMesh m;
    for (int i = 0; i < 2000; ++i) {
        const vec3 c(u(rng), u(rng), u(rng));
        addTri(m, c + vec3(s(rng), s(rng), s(rng)), c + vec3(s(rng), s(rng), s(rng)), c + vec3(s(rng), s(rng), s(rng)));
    }
    m.build();
    // Brute force: every face as its own single-face mesh.
    int hits = 0;
    for (int r = 0; r < 300; ++r) {
        const vec3 o(u(rng), u(rng), u(rng)), d(u(rng), u(rng), u(rng));
        const vec3 p(u(rng), u(rng), u(rng));
        float bestRay = INFINITY, bestPt = INFINITY;
        for (uint32_t f = 0; f < m.faces.size(); ++f) {
            CollisionMesh t;
            for (uint32_t v : m.faces[f].v) t.vertices.push_back(m.vertices[v]);
            t.faces.push_back({{0, 1, 2}});
            t.build();
            if (auto h = t.raycast(o, d, 5000)) bestRay = std::min(bestRay, h->t);
            if (auto h = t.closestPoint(p, 5000)) bestPt = std::min(bestPt, h->t);
        }
        const auto h = m.raycast(o, d, 5000);
        if (std::isinf(bestRay)) EXPECT_FALSE(h);
        else {
            ++hits;
            ASSERT_TRUE(h);
            EXPECT_NEAR(h->t, bestRay, 1e-2);
        }
        const auto c = m.closestPoint(p, 5000);
        ASSERT_EQ(bool(c), !std::isinf(bestPt));
        if (c) { EXPECT_NEAR(c->t, bestPt, 1e-2); }
    }
    EXPECT_GT(hits, 10);
}

// World streaming merges each unit's prebuilt BVH (appendPart + finishParts): the same hits as one BVH over the merged
// faces (same face indices, as the faces are concatenated in the same order; random faces, so no equal-distance ties,
// which go by traversal order).
TEST(Collision, PartsMatchOneBuild) {
    std::mt19937 rng(99);
    std::uniform_real_distribution<float> u(-1000, 1000), s(-60, 60);
    const vec3 offsets[] = {{0, 0, 0}, {-20475.4f, -2872.2f, 12591.4f}, {3000.5f, 0, -7.25f}};
    CollisionMesh merged, whole;
    merged.clearParts();
    for (const vec3 off : offsets) {
        CollisionMesh part;
        for (int i = 0; i < 700; ++i) {
            const vec3 c(u(rng), u(rng), u(rng));
            addTri(part, c + vec3(s(rng), s(rng), s(rng)), c + vec3(s(rng), s(rng), s(rng)), c + vec3(s(rng), s(rng), s(rng)));
        }
        part.build();
        merged.appendPart(part, off);
        const auto base = uint32_t(whole.vertices.size());
        for (const vec3& v : part.vertices) whole.vertices.push_back(v + off);
        for (auto f : part.faces) {
            for (auto& i : f.v) i += base;
            whole.faces.push_back(f);
        }
    }
    merged.finishParts();
    whole.build();
    ASSERT_EQ(merged.vertices, whole.vertices);
    auto same = [](const std::optional<collision::Hit>& a, const std::optional<collision::Hit>& b) {
        ASSERT_EQ(bool(a), bool(b));
        if (!a) return;
        EXPECT_EQ(a->t, b->t);
        if (a->t == 0) return; // a capsule starting in contact touches several faces at t 0: traversal order picks
        EXPECT_EQ(a->point, b->point);
        EXPECT_EQ(a->normal, b->normal);
        EXPECT_EQ(a->face, b->face);
    };
    int hits = 0;
    for (int r = 0; r < 600; ++r) {
        const vec3 off = offsets[r % 3];
        const vec3 o = off + vec3(u(rng), u(rng), u(rng)), d(u(rng), u(rng), u(rng)), p = off + vec3(u(rng), u(rng), u(rng));
        const auto h = merged.raycast(o, d, 30000);
        hits += bool(h);
        same(h, whole.raycast(o, d, 30000));
        same(merged.closestPoint(p, 400), whole.closestPoint(p, 400));
        same(merged.sweepCapsule(p, p + vec3(0, 0, 200), 40, d * 0.2f), whole.sweepCapsule(p, p + vec3(0, 0, 200), 40, d * 0.2f));
    }
    EXPECT_GT(hits, 50);
}

TEST(Collision, SphereAndCapsuleSweeps) {
    const auto m = room();
    // Sphere r=10 at z=50 dropping 100: touches the floor after 40 -> t = 0.4.
    auto h = m.sweepSphere({0, 0, 50}, 10, {0, 0, -100});
    ASSERT_TRUE(h);
    EXPECT_NEAR(h->t, 0.4, 1e-3);
    EXPECT_NEAR(h->normal.z, 1, 1e-3);
    EXPECT_NEAR(h->point.z, 0, 1e-3);
    EXPECT_FALSE(m.sweepSphere({0, 0, 50}, 10, {0, 0, -30}));  // stops short
    EXPECT_FALSE(m.sweepSphere({0, 0, 50}, 10, {100, 0, 0}));  // slides parallel, wall not reached
    h = m.sweepSphere({0, 0, 5}, 10, {50, 0, 0});              // already touching
    ASSERT_TRUE(h);
    EXPECT_EQ(h->t, 0);
    // Upright capsule (z 30..130, r 20) walking +x into the wall at x=200: contact when x+20 = 200.
    h = m.sweepCapsule({0, 0, 30}, {0, 0, 130}, 20, {400, 0, 0});
    ASSERT_TRUE(h);
    EXPECT_NEAR(h->t, 180.f / 400, 1e-3);
    EXPECT_NEAR(h->normal.x, -1, 1e-3);
    EXPECT_NEAR(h->point.x, 200, 1e-2);
    // Capsule passing over the wall top (z 400) misses; its bottom sphere clipping the top edge hits.
    EXPECT_FALSE(m.sweepCapsule({0, 0, 430}, {0, 0, 530}, 20, {400, 0, 0}));
    h = m.sweepCapsule({0, 0, 410}, {0, 0, 510}, 20, {400, 0, 0});
    ASSERT_TRUE(h);
    EXPECT_NEAR(h->point.z, 400, 1e-2); // contact on the edge
    const float dx = std::sqrt(20.f * 20 - 10.f * 10);
    EXPECT_NEAR(h->t, (200 - dx) / 400, 1e-3);
}

// kSweepSkipLeaving (Player::slide, OU-PLY-012): a face the capsule overlaps at the start but does not close on (here a
// side wall it moves along, 0.3 into it) is no hit, so the wall ahead is; without the flag the side wall stops the sweep
// at t = 0 and a caller ignoring touching contacts it leaves would apply the whole move, through the wall ahead.
TEST(Collision, SweepSkipsFacesItLeaves) {
    CollisionMesh m;
    addTri(m, {-1000, 20, 0}, {1000, 20, 0}, {1000, 20, 400}); // side wall y = 20
    addTri(m, {-1000, 20, 0}, {1000, 20, 400}, {-1000, 20, 400});
    addTri(m, {200, -500, 0}, {200, 500, 0}, {200, 500, 400}); // ahead, x = 200
    addTri(m, {200, -500, 0}, {200, 500, 400}, {200, -500, 400});
    m.build();
    const vec3 a(0, 0.3f, 100), b(0, 0.3f, 200), d(400, 0, 0);
    auto h = m.sweepCapsule(a, b, 20, d);
    ASSERT_TRUE(h);
    EXPECT_EQ(h->t, 0);
    EXPECT_NEAR(h->normal.y, -1, 1e-4);
    h = m.sweepCapsule(a, b, 20, d, collision::kSolidMask, collision::kSweepSkipLeaving);
    ASSERT_TRUE(h);
    EXPECT_NEAR(h->t, (200 - 20) / 400.0f, 1e-3);
    EXPECT_NEAR(h->normal.x, -1, 1e-4);
    // Closing on the overlapped face is still a hit at t = 0.
    h = m.sweepCapsule(a, b, 20, {400, 10, 0}, collision::kSolidMask, collision::kSweepSkipLeaving);
    ASSERT_TRUE(h);
    EXPECT_EQ(h->t, 0);
}

// kSweepOneSided (Player::slide; tru.exe 0x461640 COLLIDE_SegmentTriangleOneSided): the room's wall at x = 200 faces +X by its winding. Swept into from
// its front it stops the capsule; from behind it is passed.
TEST(Collision, OneSidedSweepPassesFacesFromBehind) {
    const auto m = room();
    ASSERT_GT(m.faceNormal(m.raycast({300, 0, 100}, {-1, 0, 0}, 200)->face).x, 0.99f);
    auto h = m.sweepCapsule({400, 0, 50}, {400, 0, 150}, 20, {-400, 0, 0}, collision::kSolidMask, collision::kSweepOneSided);
    ASSERT_TRUE(h);
    EXPECT_NEAR(h->t, (200 - 20) / 400.0f, 1e-3);
    EXPECT_FALSE(m.sweepCapsule({0, 0, 50}, {0, 0, 150}, 20, {400, 0, 0}, collision::kSolidMask, collision::kSweepOneSided));
    EXPECT_TRUE(m.sweepCapsule({0, 0, 50}, {0, 0, 150}, 20, {400, 0, 0})); // double-sided by default
}

// Faces closer than the radius to the capsule's segment (Player::depenetrate, OU-PLY-012).
TEST(Collision, CapsuleOverlaps) {
    const auto m = room();
    // Upright capsule (z 30..130, r 20) with its axis 15 from the wall at x = 200: overlaps the wall by 5, not the floor.
    auto o = m.overlapCapsule({185, 0, 30}, {185, 0, 130}, 20);
    ASSERT_EQ(o.size(), 1u);
    EXPECT_NEAR(o[0].t, 15, 1e-3);
    EXPECT_NEAR(o[0].normal.x, -1, 1e-4);
    EXPECT_NEAR(o[0].point.x, 200, 1e-3);
    EXPECT_EQ(o[0].dynamic, -1);
    EXPECT_TRUE(m.overlapCapsule({170, 0, 30}, {170, 0, 130}, 20).empty()); // 30 away
    // Bottom sphere 10 over the floor: the floor's triangles at (185, 0) too, normal up, distance 10 (and the floor tiles
    // past the wall's foot, 18 away).
    o = m.overlapCapsule({185, 0, 10}, {185, 0, 130}, 20);
    int floor = 0, wall = 0;
    for (const auto& h : o) {
        EXPECT_LT(h.t, 20);
        if (h.normal.z > 0.999f && std::abs(h.t - 10) < 1e-3f) ++floor;
        if (h.normal.x < -0.999f && std::abs(h.t - 15) < 1e-3f) ++wall;
    }
    EXPECT_GE(floor, 1);
    EXPECT_EQ(wall, 1);
    // A dynamic: its faces come back in world space (box x -150..-50, z 30..130; the x = -50 side is 2 triangles).
    collision::CollisionMesh d = m;
    auto box = std::make_shared<collision::CollisionMesh>();
    collision::addBox(*box, glm::mat4(1), {100, 100, 100});
    box->build();
    d.dynamics.push_back({7, box, glm::translate(glm::mat4(1), vec3(-100, 0, 80))});
    // Water's wall mask keeps the nearest-face result, including a tie at z=15 and a moving box in front.
    for (float z : {10.f, 15.f, 20.f, 30.f, 80.f, 200.f})
        for (float radius : {10.f, 25.f, 150.f}) {
            const vec3 p(-100, 0, z);
            const auto h = d.closestPoint(p, radius);
            EXPECT_EQ(d.terrainIsClosest(p, radius), h && h->dynamic < 0) << z << " " << radius;
        }
    o = d.overlapCapsule({-30, 0, 60}, {-30, 0, 100}, 25);
    ASSERT_FALSE(o.empty());
    for (const auto& h : o) {
        EXPECT_EQ(h.dynamic, 0);
        EXPECT_NEAR(h.t, 20, 1e-3);
        EXPECT_NEAR(h.normal.x, 1, 1e-4);
        EXPECT_NEAR(h.point.x, -50, 1e-3);
    }
}

TEST(Collision, ClosestPointAndMarkupFlags) {
    const auto m = room();
    auto c = m.closestPoint({150, 0, 30}, 100);
    ASSERT_TRUE(c);
    EXPECT_NEAR(c->t, 30, 1e-3); // floor (30) beats wall (50)
    EXPECT_NEAR(c->normal.z, 1, 1e-4);
    EXPECT_FALSE(m.closestPoint({0, 0, 300}, 100));
    EXPECT_EQ(collision::markupFlags(1), 0x40000001u);  // ledgegrab | polyline
    EXPECT_EQ(collision::markupFlags(10), 0x100000u);   // water (volume, no polyline bit)
    EXPECT_EQ(collision::markupFlags(16), 0x4000u | 0x8001u);
    EXPECT_EQ(collision::markupFlags(30), 0x80000000u); // unknown -> disabled
    EXPECT_EQ(collision::markupTypeName(14), "balancebeam");
    // 0x5BE650 Markup_InitBoxMudFlags: the type's bits, 0x8 on every box, 0x4 for a closed polyline (Wine: beam 1031 0x00010009, a closed
    // ledge 0x4000000D); a loaded word wins
    collision::Markup beam;
    beam.type = 14, beam.points = {{0, 0, 0}, {100, 0, 0}};
    EXPECT_EQ(collision::mud(beam), 0x00010009u);
    collision::Markup loop;
    loop.type = 1, loop.points = {{0, 0, 0}, {100, 0, 0}, {100, 100, 0}, {0, 0, 0}};
    EXPECT_EQ(collision::mud(loop), 0x4000000Du);
    loop.mud = 0x40000001u;
    EXPECT_EQ(collision::mud(loop), 0x40000001u);
}

// ---- Real data (skipped without OU_GAME_DIR) -------------------------------------------
namespace {

struct Unit {
    cdc::Drm drm;
    CollisionMesh col;
    CollisionMesh render; // render terrain triangles, for agreement checks
};

Unit loadUnit(const std::string& path) {
    const char* g = std::getenv("OU_GAME_DIR");
    const cdc::BigfileSet bf(g);
    auto bytes = bf.read(path);
    if (!bytes) throw cdc::FormatError("missing " + path);
    Unit u{cdc::parseDrm(std::move(*bytes)), {}, {}};
    std::vector<std::string> warn;
    u.col = collision::loadLevelCollision(u.drm, &warn);
    EXPECT_TRUE(warn.empty()) << warn.front();
    std::vector<std::string> mw;
    for (const auto& mesh : formats::decodeModels(u.drm, mw, path)) {
        if (mesh.origin.find("terrain") == std::string::npos) continue;
        const auto base = uint32_t(u.render.vertices.size());
        for (const auto& v : mesh.vertices) u.render.vertices.push_back({v.position[0], v.position[1], v.position[2]});
        for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
            u.render.faces.push_back({{base + mesh.indices[i], base + mesh.indices[i + 1], base + mesh.indices[i + 2]}});
    }
    u.render.build();
    return u;
}

// Vertical probes on a 100-unit grid over the collision bounds, stepping down through every
// collision surface. For each floor crossing (face normal by CCW winding has z > 0.7) the render
// terrain surface nearest that height on the same vertical (searched +-64 units) gives |dz|.
// (Top-down first hits are not comparable: render roofs are thick shells, collision has thin lids.)
struct Agreement { int probes = 0, floorHits = 0, matched = 0; std::vector<float> dz; };
Agreement probeAgreement(const Unit& u) {
    vec3 lo(INFINITY), hi(-INFINITY);
    for (const auto& v : u.col.vertices) lo = glm::min(lo, v), hi = glm::max(hi, v);
    Agreement a;
    for (float x = lo.x + 50; x < hi.x; x += 100)
        for (float y = lo.y + 50; y < hi.y; y += 100) {
            ++a.probes;
            // Step below each hit; at |z| ~ 5e5 (l1_seatop) a fixed 0.01 rounds back to the same float.
            for (float z = hi.z + 10; auto c = u.col.groundProbe({x, y, z}, z - lo.z + 10, 0x0F);
                 z = c->point.z - std::max(0.01f, std::abs(c->point.z) * 1e-6f)) {
                if (u.col.faceNormal(c->face).z <= 0.7f) continue;
                ++a.floorHits;
                const auto r = u.render.raycast({x, y, c->point.z + 64}, {0, 0, -1}, 128);
                if (!r) continue;
                ++a.matched;
                a.dz.push_back(std::abs(r->point.z - c->point.z));
            }
        }
    std::sort(a.dz.begin(), a.dz.end());
    return a;
}

} // namespace

TEST(CollisionRealData, TerrainGroupEnableGatesQueries) {
    if (!std::getenv("OU_GAME_DIR")) GTEST_SKIP() << "OU_GAME_DIR not set";
    Unit u = loadUnit("pc-w\\l4_pool.drm");
    // Native model index 0 resolves through the model-list identity to group 1, not group 0.
    ASSERT_EQ(u.col.terrainGroupForModel(0), 1u);
    ASSERT_EQ(u.col.terrainGroupForModel(5), 6u);
    ASSERT_EQ(u.col.terrainGroupEnabled(0), true);
    uint32_t face = 0;
    std::optional<collision::Hit> ray, sweep;
    std::optional<collision::Hit> closest;
    vec3 start{};
    for (uint32_t i = 0; i < u.col.faces.size(); ++i) {
        const auto& f = u.col.faces[i];
        if (f.group != 1) continue;
        const vec3 center = (u.col.vertices[f.v[0]] + u.col.vertices[f.v[1]] + u.col.vertices[f.v[2]]) / 3.0f;
        const vec3 normal = u.col.faceNormal(i);
        const vec3 candidate = center + normal * 20.0f;
        auto r = u.col.raycast(candidate, -normal, 40);
        if (!r || u.col.faces[r->face].group != 1) continue;
        face = i;
        start = candidate;
        ray = r;
        sweep = u.col.sweepSphere(candidate, 1, -normal * 40.0f);
        closest = u.col.closestPoint(center, 100);
        break;
    }
    ASSERT_TRUE(ray) << "no isolated ray hit on terrain group 1";
    ASSERT_TRUE(sweep);
    ASSERT_TRUE(closest);
    EXPECT_EQ(u.col.faces[ray->face].group, 1);
    EXPECT_EQ(u.col.faces[sweep->face].group, 1);
    EXPECT_EQ(u.col.faces[closest->face].group, 1);
    ASSERT_TRUE(u.col.setTerrainGroupEnabled(0, false));
    EXPECT_EQ(u.col.terrainGroupEnabled(0), false);
    auto offGroup = [&](const std::optional<collision::Hit>& hit) {
        return !hit || u.col.faces[hit->face].group != 1;
    };
    EXPECT_TRUE(offGroup(u.col.raycast(start, -u.col.faceNormal(face), 40)));
    EXPECT_TRUE(offGroup(u.col.sweepSphere(start, 1, -u.col.faceNormal(face) * 40.0f)));
    EXPECT_TRUE(offGroup(u.col.closestPoint((u.col.vertices[u.col.faces[face].v[0]] +
                                             u.col.vertices[u.col.faces[face].v[1]] +
                                             u.col.vertices[u.col.faces[face].v[2]]) / 3.0f, 100)));
    ASSERT_TRUE(u.col.setTerrainGroupEnabled(0, true));
    EXPECT_EQ(u.col.terrainGroupEnabled(0), true);
    EXPECT_EQ(u.col.faces[u.col.raycast(start, -u.col.faceNormal(face), 40)->face].group, 1);
    EXPECT_EQ(u.col.faces[u.col.sweepSphere(start, 1, -u.col.faceNormal(face) * 40.0f)->face].group, 1);
    EXPECT_EQ(u.col.faces[u.col.closestPoint((u.col.vertices[u.col.faces[face].v[0]] +
                                              u.col.vertices[u.col.faces[face].v[1]] +
                                              u.col.vertices[u.col.faces[face].v[2]]) / 3.0f, 100)->face].group, 1);
}

// tru.exe's camera skips terrain groups with TerrainGroupExtra flag 0x200 (0x5EB9B0 CameraCollider_QueryTerrainFaces): their faces lose the camera bit,
// so a camera query passes through them while Lara's queries (and an ordinary wall for the camera) still hit.
TEST(CollisionRealData, CameraSkipsTheTerrainGroupsTruSkips) {
    if (!std::getenv("OU_GAME_DIR")) GTEST_SKIP() << "OU_GAME_DIR not set";
    const Unit u = loadUnit("pc-w\\l4_pool.drm");
    // Hit by a ray from 20 along the face's normal, both with all bits and with the camera mask.
    const auto probe = [&](uint32_t i, uint8_t mask) {
        const auto& f = u.col.faces[i];
        const vec3 c = (u.col.vertices[f.v[0]] + u.col.vertices[f.v[1]] + u.col.vertices[f.v[2]]) / 3.0f, n = u.col.faceNormal(i);
        const auto h = u.col.raycast(c + n * 20.0f, -n, 40, mask);
        return h && h->face == i;
    };
    int skipped = 0, walls = 0;
    for (uint32_t i = 0; i < u.col.faces.size(); ++i) {
        const auto& f = u.col.faces[i];
        if ((f.mask & 3) == 1 && probe(i, 0xFF)) { // the low two bits: terrain + camera (0x04 is the sight bit)
            EXPECT_FALSE(probe(i, collision::kCameraMask)) << i;
            ++skipped;
        } else if ((f.mask & 3) == 3 && walls < 100 && std::abs(u.col.faceNormal(i).z) < 0.3f && probe(i, 0xFF)) {
            EXPECT_TRUE(probe(i, collision::kCameraMask)) << i;
            ++walls;
        }
    }
    EXPECT_GT(skipped, 10);
    EXPECT_EQ(walls, 100);
}

// tru.exe's targeting line of sight (0x713090 Targeting_CastSightRay, ray flags 0xC5AC1983) sees terrain faces with mask bit 1 except in the
// groups its filter 0x48EF50 Collision_TerrainGroupFilter skips (TerrainGroupExtra flags 0x8 / 0x20000 / 0x40000 / 0x80000): 24 354 faces in 124
// groups over the 82 units. l1_kraken_entrance: groups 3 (5667 faces, flags 0xE004CF00), 4 (16, 0xE004E300) and 6 (64,
// 0xE004CC00). Group 4 is Lara's (no 0x800): its faces lack the sight bit, so a kSightMask ray passes through them
// while her queries hit. Groups 3 and 6 are flagged 0x400 and 0x800 too (no character's, test below): Lara's queries
// do not meet them. The unit's other mask-1 faces block the sight ray.
TEST(CollisionRealData, SightSkipsTheTerrainGroupsTruSkips) {
    if (!std::getenv("OU_GAME_DIR")) GTEST_SKIP() << "OU_GAME_DIR not set";
    const Unit u = loadUnit("pc-w\\l1_kraken_entrance.drm");
    const auto probe = [&](uint32_t i, uint8_t mask) {
        const auto& f = u.col.faces[i];
        const vec3 c = (u.col.vertices[f.v[0]] + u.col.vertices[f.v[1]] + u.col.vertices[f.v[2]]) / 3.0f, n = u.col.faceNormal(i);
        const auto h = u.col.raycast(c + n * 20.0f, -n, 40, mask);
        return h && h->face == i;
    };
    int skipped = 0, seen = 0, group3 = 0, group4 = 0;
    for (uint32_t i = 0; i < u.col.faces.size(); ++i) {
        const auto& f = u.col.faces[i];
        if (f.group == 3 || f.group == 6) { // not Lara's nor the sight ray's; group 6 (no 0x300) is still the camera's
            EXPECT_EQ(f.mask, f.group == 3 ? 0 : collision::kNotPlayerCameraBit) << i;
            group3 += f.group == 3;
            continue;
        }
        if (!(f.mask & 1)) continue;
        EXPECT_EQ(bool(f.mask & 0x04), f.group != 4) << i;
        if (f.group == 4) {
            ++group4;
            if (probe(i, collision::kSolidMask)) {
                EXPECT_FALSE(probe(i, collision::kSightMask)) << i;
                ++skipped;
            }
        } else if (seen < 200 && (f.mask & 0x04) && probe(i, collision::kSolidMask)) {
            EXPECT_TRUE(probe(i, collision::kSightMask)) << i;
            ++seen;
        }
    }
    EXPECT_EQ(group3, 5667);
    EXPECT_EQ(group4, 16);
    EXPECT_GT(skipped, 4);
    EXPECT_EQ(seen, 200);
}

// tru.exe's ray filter 0x48EF50 Collision_TerrainGroupFilter drops terrain groups flagged 0x800 for the player's rays (flags 0x2C19E7: class bit
// 4) and those flagged 0x400 for the enemies'. A group with both is no character's; ours takes it out of
// general collision (collision::kSolidMask). l4_traprooms group 1
// (flags 0xE004CF00) is such a wall: two faces across the entrance of the crusher aisle at y -22123.5, between the
// doorway and the first pair of jaws. A default query (Lara's) passes it; the faces are still loaded.
TEST(CollisionRealData, LaraSkipsTheTerrainGroupsTruSkipsForThePlayer) {
    if (!std::getenv("OU_GAME_DIR")) GTEST_SKIP() << "OU_GAME_DIR not set";
    const Unit u = loadUnit("pc-w\\l4_traprooms.drm");
    int wall = 0, notPlayers = 0;
    for (uint32_t i = 0; i < u.col.faces.size(); ++i) {
        const auto& f = u.col.faces[i];
        if (f.mask & collision::kSolidMask) continue;
        ++notPlayers;
        EXPECT_EQ(f.mask & ~(collision::kNotPlayerCameraBit | collision::kNotPlayerSightBit), 0) << i;
        const vec3 c = (u.col.vertices[f.v[0]] + u.col.vertices[f.v[1]] + u.col.vertices[f.v[2]]) / 3.0f;
        if (f.group == 1 && std::abs(c.y + 22123.5f) < 1 && std::abs(c.x - 55) < 1500) ++wall;
    }
    EXPECT_GE(wall, 2) << "the aisle's wall is loaded";
    EXPECT_GT(notPlayers, wall);
    // From the doorway into the aisle, at chest height and above the jaws: nothing within the first pair's depth.
    for (const float z : {6500.0f, 7200.0f}) {
        const auto ray = u.col.raycast({54, -22400, z}, {0, 1, 0}, 600);
        EXPECT_FALSE(ray) << "y " << ray->point.y << " group " << u.col.faces[ray->face].group;
    }
    EXPECT_FALSE(u.col.sweepCapsule({54, -22400, 6440}, {54, -22400, 6760}, 79, {0, 600, 0}));
    EXPECT_TRUE(u.col.groundProbe({54, -22100, 6500}, 400)) << "the aisle's floor is hers";
}

// 0x72898F casts 94.815 out from the ledge with flags 0x3C19E7. Group 3 (0xE004E800) spans both
// sides of this edge, obscuring the full height of the step if the general collision mask is used.
TEST(CollisionRealData, PoolRockPlayerRaysSeeTheStepUnderTheNonPlayerCover) {
    if (!std::getenv("OU_GAME_DIR")) GTEST_SKIP() << "OU_GAME_DIR not set";
    const Unit u = loadUnit("pc-w\\l4_pool.drm");
    const auto& c = u.col;
    const auto ledge = std::find_if(c.markup.begin(), c.markup.end(), [](const auto& m) { return m.type == 1 && m.id == 1253; });
    ASSERT_NE(ledge, c.markup.end());
    ASSERT_GE(ledge->points.size(), 2u);
    const vec3 along = glm::normalize(ledge->points[1] - ledge->points[0]);
    const vec3 edge = ledge->points[0] + along * 525.0f;
    const vec3 out{along.y, -along.x, 0};
    const vec3 approach = edge + out * 94.815f + vec3(0, 0, 31.605f);
    const auto cover = c.groundProbe(approach, 600);
    ASSERT_TRUE(cover);
    EXPECT_EQ(c.faces[cover->face].group, 3);
    EXPECT_GT(cover->point.z, edge.z);
    const auto floor = c.playerRayOneSided(approach, {0, 0, -1}, 600);
    ASSERT_TRUE(floor);
    EXPECT_NEAR(floor->point.z, 3039.5f, 1);
    const auto top = c.groundProbe(edge - out * 88.496f + vec3(0, 0, 256), 512, collision::kLaraMask);
    ASSERT_TRUE(top);
    EXPECT_NEAR(top->point.z, edge.z, 1);
    EXPECT_NEAR(top->point.z - floor->point.z, 523, 1);
}

// In l7_helheim01 the low end of the inclined beam is inside a group 4 box (0x6005FB00).
// A character-class 7 sweep must cross its side, and Lara must not land on its invisible lid.
TEST(CollisionRealData, HelheimBeamExcludesTheNonPlayerBox) {
    if (!std::getenv("OU_GAME_DIR")) GTEST_SKIP() << "OU_GAME_DIR not set";
    const Unit u = loadUnit("pc-w\\l7_helheim01.drm");
    const vec3 side{800, -17300, 490}, top{800, -17300, 590}, delta{420, 0, 0};
    const auto wall = u.col.sweepCapsule(side, top, 79, delta);
    ASSERT_TRUE(wall);
    ASSERT_EQ(u.col.faces[wall->face].group, 4);
    EXPECT_FALSE(u.col.sweepCapsule(side, top, 79, delta, collision::kLaraMask));
    const vec3 above{1200, -17300, 900};
    const auto lid = u.col.groundProbe(above, 300);
    ASSERT_TRUE(lid);
    EXPECT_EQ(u.col.faces[lid->face].group, 4);
    EXPECT_FALSE(u.col.groundProbe(above, 300, collision::kLaraMask));
    EXPECT_FALSE(u.col.playerRay(above, {0, 0, -1}, 300));
    EXPECT_FALSE(u.col.groundProbe(above, 300, collision::kCameraMask));
    EXPECT_FALSE(u.col.groundProbe(above, 300, collision::kSightMask));
}

// Group 9 is a 0x20000 curtain across the intact staircase up to the second club, not the
// physical treads (group 0). tru.exe 0x48D2D0 rejects this bit for Lara, 0x69CE70 admits the bike.
TEST(CollisionRealData, ThroneRoomStairsExcludeOnlyTheBike) {
    if (!std::getenv("OU_GAME_DIR")) GTEST_SKIP() << "OU_GAME_DIR not set";
    const Unit u = loadUnit("pc-w\\l4_traprooms.drm");
    const vec3 p{3890, -29900, 5230}, d = glm::normalize(vec3(-1, 1, 0));
    const auto wall = u.col.raycast(p, d, 650);
    ASSERT_TRUE(wall);
    EXPECT_EQ(u.col.faces[wall->face].group, 9);
    EXPECT_NEAR(wall->point.x, 3556.0f, 3.0f);
    EXPECT_FALSE(u.col.raycast(p, d, 650, collision::kLaraMask));
    EXPECT_FALSE(u.col.playerRay(p, d, 650));
    EXPECT_FALSE(u.col.sweepCapsule(p, p + vec3(0, 0, 225), 79, d * 650.0f, collision::kLaraMask));
    const auto stair = u.col.groundProbe({3395, -29195, 5600}, 800, collision::kLaraMask);
    ASSERT_TRUE(stair);
    EXPECT_EQ(u.col.faces[stair->face].group, 0);
    EXPECT_GT(stair->point.z, 4800.0f);
}

TEST(CollisionRealData, PoolCollisionMarkupAndRenderAgreement) {
    if (!std::getenv("OU_GAME_DIR")) GTEST_SKIP() << "OU_GAME_DIR not set";
    const Unit u = loadUnit("pc-w\\l4_pool.drm");
    // Terrain groups 0-7 (signal group skipped): 5811+8+14+84+38+44+44 faces.
    EXPECT_EQ(u.col.faces.size(), 6043u);
    EXPECT_EQ(u.col.markup.size(), 73u);
    std::map<std::string_view, int> types;
    for (const auto& mk : u.col.markup) {
        ++types[collision::markupTypeName(mk.type)];
        EXPECT_GE(mk.points.size(), 2u);
    }
    EXPECT_EQ(types["ledgegrab"], 61);
    EXPECT_EQ(types["balancebeam"], 10);
    EXPECT_EQ(types["jumplanding"], 2);

    const Agreement a = probeAgreement(u);
    ASSERT_FALSE(a.dz.empty());
    auto within = [&](float tol) {
        return float(std::upper_bound(a.dz.begin(), a.dz.end(), tol) - a.dz.begin()) / float(a.dz.size());
    };
    std::printf("l4_pool grid probes %d, collision floor crossings %d, render surface within 64: %d (%.1f%%)\n"
                "|dz| median %.2f p90 %.2f p99 %.2f; within 1: %.1f%%, 4: %.1f%%, 16: %.1f%%\n",
                a.probes, a.floorHits, a.matched, 100.f * a.matched / a.floorHits, a.dz[a.dz.size() / 2],
                a.dz[a.dz.size() * 9 / 10], a.dz[a.dz.size() * 99 / 100], 100 * within(1), 100 * within(4),
                100 * within(16));
    // Observed 2026-10-18: 88.6% matched, median 8.4, p90 11.9, 92.3% of matched within 16 (collision
    // floors sit 0-12 units above the render floors, e.g. pool floor -3477 vs -3487; COLLISION.md).
    EXPECT_GT(float(a.matched) / float(a.floorHits), 0.85f);
    EXPECT_LT(a.dz[a.dz.size() / 2], 12.f);
    EXPECT_GT(within(16), 0.9f);

    // Ledge markup lies on collision geometry.
    int near = 0, total = 0;
    for (const auto& mk : u.col.markup)
        if (mk.type == 1)
            for (const auto& p : mk.points) ++total, near += bool(u.col.closestPoint(p, 16));
    EXPECT_GT(near, total * 9 / 10) << near << " of " << total;
}

// Focus points (unit data +0x200 / +0x204, 0x100-byte records; docs/re/CAMERA.md §9 "Focus points"): what the 82 units
// carry, the records tru.exe's camera gathers (0x5F0B30 FocusPoint_Gather) and blends its look toward (0x5F1540 CameraFocusPoints_Update).
TEST(CollisionRealData, FocusPointSurvey) {
    const char* g = std::getenv("OU_GAME_DIR");
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    const auto list = bf.read("\\tr8\\pc-w\\unitlist.txt");
    ASSERT_TRUE(list);
    const std::string text(list->begin(), list->end());
    int units = 0, points = 0;
    std::map<uint32_t, int> flags, inTypes, outTypes;
    for (size_t pos = text.find('\n') + 1; pos < text.size();) {
        const size_t nl = std::min(text.find('\n', pos), text.size());
        std::string line = text.substr(pos, nl - pos);
        pos = nl + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty()) continue;
        const std::string name = line.substr(line.rfind('\\') + 1);
        auto bytes = bf.read("pc-w\\" + name + ".drm");
        if (!bytes) continue;
        const cdc::Drm drm = cdc::parseDrm(std::move(*bytes));
        const CollisionMesh col = collision::loadLevelCollision(drm);
        ++units;
        for (size_t i = 0; i < col.focusPoints.size(); ++i) {
            const auto& f = col.focusPoints[i];
            ++points, ++flags[f.flags], ++inTypes[f.in.type], ++outTypes[f.out.type];
            std::printf("%s %zu: pos %.1f %.1f %.1f weight %.1f radius %.1f view %.1f falloff %.1f in %u %.2f %d out %u %.2f %d flags 0x%X\n",
                        name.c_str(), i, f.pos.x, f.pos.y, f.pos.z, f.weight, f.radius, f.viewMargin, f.falloff, f.in.type, f.in.length,
                        f.in.curved, f.out.type, f.out.length, f.out.curved, f.flags);
        }
    }
    for (const auto& [k, n] : flags) std::printf("flags 0x%X: %d\n", k, n);
    for (const auto& [k, n] : inTypes) std::printf("in type %u: %d\n", k, n);
    for (const auto& [k, n] : outTypes) std::printf("out type %u: %d\n", k, n);
    std::printf("%d units, %d focus points\n", units, points);
    EXPECT_EQ(units, 82);
}
