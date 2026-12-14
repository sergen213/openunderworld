// Braid hair style (docs/hair/BRAID.md): config, the plait math, the braid groom and the original-hair braid. The Lara
// tests need OU_GAME_DIR and skip without it.
#include "cdc/Cdc.hpp"
#include "config/Config.hpp"
#include "formats/Formats.hpp"
#include "hair/LaraBraid.hpp"
#include "hair/Legacy.hpp"
#include "hair/RefSolver.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <unistd.h>

using namespace ou;
using namespace ou::hair;

namespace {
const char* gameDir() { return std::getenv("OU_GAME_DIR"); }

// Strand silhouette: about a quarter head-width at the band, halving near the lower tie.
constexpr float kRefLength = 165.0f;
constexpr float kRefWidthTop = 13.8f;
constexpr float kRefWidthLow = 8.1f;

Group braidAtBand(std::span<const Collider> colliders = {}) {
    LaraHairSource src;
    src.tie.pos = {{-8.9f, 31.6f, 478.5f}, {8.9f, 38.3f, 493.2f}};
    return buildLaraBraid(src, colliders, 0);
}
} // namespace

TEST(HairBraidConfig, ParsesValidatesAndRoundTrips) {
    EXPECT_EQ(config::resolve({}).hairStyle, 0);
    config::Config c;
    EXPECT_TRUE(config::applyGraphicsFlag(c.graphics, "--hair-style", "braid"));
    EXPECT_EQ(config::resolve(c.graphics).hairStyle, 1);
    const auto p = std::filesystem::temp_directory_path() / ("ou_hair_braid_" + std::to_string(::getpid())) / "config.json";
    config::save(p, c);
    const auto d = config::load(p).graphics;
    std::filesystem::remove_all(p.parent_path());
    EXPECT_EQ(d.hairStyle, "braid");
    config::GraphicsConfig bad;
    bad.hairStyle = "plait";
    EXPECT_THROW(config::resolve(bad), std::runtime_error);
}

TEST(HairBraid, LeavesTheBandBeforeBendingAndMovesAsOneRope) {
    const Group g = braidAtBand();
    const auto rope = g.strand(0);
    const auto free = std::find_if(rope.begin(), rope.end(), [](auto p) { return p.w > 0; });
    ASSERT_NE(free, rope.begin());
    ASSERT_NE(free, rope.end());
    EXPECT_GT((free - 1)->y, 38.3f); // the pinned section clears the rim
    EXPECT_LT((free - 1)->z, rope.front().z - 3.0f); // already falling at the exit
    EXPECT_NEAR((free - 1)->x, rope.front().x, 0.5f);
    EXPECT_LT(rope[32].x - rope.front().x, -25.0f);
    EXPECT_LT(rope.back().x - rope.front().x, -25.0f);
    EXPECT_GT(rope.back().w, 0.0f);
    // The section below the tie curves into the nape and away again at the shoulders.
    const auto nape = std::min_element(rope.begin() + 11, rope.begin() + 20, [](auto a, auto b) { return a.y < b.y; });
    EXPECT_LT(nape->y, rope[9].y - 2.0f);
    EXPECT_GT(rope[34].y, nape->y + 8.0f);
    EXPECT_LT(rope.back().y, rope[46].y - 3.0f);
    for (uint32_t j = 1; j < g.guideCount(); ++j)
        EXPECT_TRUE(std::equal(rope.begin(), rope.end(), g.strand(j).begin()));
    // A distant LOD can show just the first three strands of the first follow layer.
    // Their phases must already cover all three lobes.
    ASSERT_GE(g.guideCount(), 3u);
    for (uint32_t j = 0; j < 3; ++j) {
        const float phase = g.followRootOffsets[j * g.followPerGuide].w;
        const float next = g.followRootOffsets[((j + 1) % 3) * g.followPerGuide].w;
        const float separation = std::abs(phase - next);
        EXPECT_NEAR(std::min(separation, 1.0f - separation), 1.0f / 3, 0.02f);
    }
    float lo = 0, hi = 0;
    std::vector<glm::vec3> f;
    for (uint32_t j = 0; j < g.guideCount(); ++j) {
        followStrand(g, j, 0, f);
        lo = std::min(lo, f[4].x);
        hi = std::max(hi, f[4].x);
    }
    EXPECT_GT(hi - lo, kRefWidthTop * 0.7f);
}

TEST(HairBraid, NonContactingArmDoesNotChangeTheHang) {
    // An arm reaching behind the torso extends further back than the pack
    // but is well to one side of the braid. It shouldn't set the bend at the tie.
    Collider arm;
    arm.kind = Collider::Kind::Capsule;
    arm.groupMask = 1;
    arm.p0 = {35, 9, 418};
    arm.p1 = {62, 73, 404};
    arm.radius = 12;
    const auto free = braidAtBand();
    const auto besideArm = braidAtBand({&arm, 1});
    EXPECT_EQ(besideArm.restPositions, free.restPositions);
}

// At the band all three bundles share a filled neck. Between the two ties the three
// bundle centres stay two bundle radii apart, including the phase jitter's extremes.
TEST(HairBraid, PlaitBundlesNeverMeetAtRest) {
    const Group g = braidAtBand();
    const glm::vec4 braid{g.followBraid.x, g.followCurl, g.followBraid.y, g.followTipSpread};
    const glm::vec3 T(0, 0, -1), side(1, 0, 0);
    for (int k = 0; k < 3; ++k)
        EXPECT_EQ(braidOffset(T, side, {0, 0, 0, (float(k) + 0.5f) / 3}, 0, braid), glm::vec3(0));
    for (float jitter : {0.0f, 0.008f, -0.008f})
        for (int i = 0; i <= 2000; ++i) {
            const float t = 0.06f + float(i) / 2000 * (braid.z - 0.12f);
            glm::vec3 c[3];
            for (int k = 0; k < 3; ++k) c[k] = braidOffset(T, side, {0, 0, 0, (float(k) + 0.5f) / 3 + (k == 1 ? jitter : 0.0f)}, t, braid);
            const float r = 2.4f * (1 + braid.w * t);
            for (int a = 0; a < 3; ++a)
                for (int b = a + 1; b < 3; ++b) ASSERT_GE(glm::length(c[a] - c[b]), 2 * r * 0.97f) << "t " << t << " bundles " << a << b;
        }
}

TEST(HairBraid, FillsTheBandAndTheSpaceBetweenCrossings) {
    const Group g = braidAtBand();
    const glm::vec4 braid{g.followBraid.x, g.followCurl, g.followBraid.y, g.followTipSpread};
    const glm::vec3 T(0, 0, -1), side(1, 0, 0);
    // At the rear rim the lock should still fill most of the 17.8 x 14.7 band.
    glm::vec2 lo(0), hi(0);
    for (const auto& offset : g.followRootOffsets) {
        const glm::vec2 p(braidOffset(T, side, offset, 2.0f / float(g.pointsPerStrand - 1), braid));
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    EXPECT_GT(hi.x - lo.x, 0.8f * 17.8f);
    EXPECT_GT(hi.y - lo.y, 0.8f * 14.7f);

    // Rear view: every narrow column through the middle of the tapered plait
    // needs more than an occasional stray, even where two lobes align.
    for (uint32_t i = 0; i < g.pointsPerStrand; ++i) {
        const float t = float(i) / float(g.pointsPerStrand - 1);
        if (t < 0.06f || t > braid.z - 0.06f) continue;
        const float w = braid.y * (1 + braid.w * t);
        size_t columns[10]{};
        for (const auto& offset : g.followRootOffsets) {
            const float x = braidOffset(T, side, offset, t, braid).x / w;
            const int column = int(std::floor(x * 10)) + 5;
            if (column >= 0 && column < 10) ++columns[column];
        }
        for (auto count : columns)
            ASSERT_GT(count, g.followRootOffsets.size() / 250) << "point " << i;
    }
}

// At the side of the plait the depth wave runs at twice the lateral frequency. Limit
// the visible error between each drawn straight segment and the curve it represents.
TEST(HairBraid, SideProfileFollowsTheWeave) {
    const Group g = braidAtBand();
    const glm::vec4 braid{g.followBraid.x, g.followCurl, g.followBraid.y, g.followTipSpread};
    const float step = 1.0f / float(g.pointsPerStrand - 1);
    for (int k = 0; k < 3; ++k) {
        auto depth = [&](float t) {
            return braidOffset({0, 0, -1}, {1, 0, 0}, {0, 0, 0, (float(k) + 0.5f) / 3}, t, braid).y;
        };
        for (float t = 4 * step; t + step < braid.z - 0.06f; t += step)
            EXPECT_NEAR(0.5f * (depth(t) + depth(t + step)), depth(t + 0.5f * step), 0.3f);
    }
}

TEST(HairBraid, LooseEndsBendAndFinishAtDifferentLengths) {
    const Group g = braidAtBand();
    const glm::vec4 braid{g.followBraid.x, g.followCurl, g.followBraid.y, g.followTipSpread};
    auto tip = [&](float phase) {
        return braidOffset({0, 0, -1}, {1, 0, 0}, {0, 0, 0, phase}, 1, braid);
    };
    EXPECT_LT(tip(0.25f).y, -g.followCurl);
    EXPECT_GT(tip(0.25f).z - tip(0.75f).z, g.followCurl);
}

TEST(HairBraid, GroomFormatsKeepFollowBraid) {
    Groom g;
    g.skeletonBones = 1;
    Group& gr = g.groups.emplace_back();
    gr.name = "braid", gr.pointsPerStrand = 8, gr.followPerGuide = 3;
    for (uint32_t k = 0; k < 8; ++k) gr.restPositions.push_back({0, 0, -float(k), k ? 1.0f : 0.0f});
    gr.influenceCount = {1};
    gr.influenceBone.assign(kMaxInfluences, 0), gr.influenceWeight.assign(kMaxInfluences, 0), gr.influenceWeight[0] = 1;
    gr.followRootOffsets = {{0.5f, 0, 0, 0.17f}, {0, 0.5f, 0, 0.5f}, {-0.5f, 0, 0, 0.83f}};
    g.presets.push_back({"high", 3, 1, 3});
    const auto plain = saveBinary(g);
    uint32_t flags;
    std::memcpy(&flags, plain.data() + 12, 4);
    EXPECT_EQ(flags, 0u); // no braid: version-1 bytes as before
    gr.followBraid = {5.7f, 0.8f}, gr.followCurl = 3.87f;
    ASSERT_TRUE(validate(g).empty());
    const auto bytes = saveBinary(g);
    EXPECT_EQ(loadBinary(bytes).groups[0].followBraid, gr.followBraid);
    EXPECT_EQ(loadJson(saveJson(g)).groups[0].followBraid, gr.followBraid);
    EXPECT_NE(loadBinary(plain).contentHash(), loadBinary(bytes).contentHash());
    gr.followBraid.y = 0;
    EXPECT_FALSE(validate(g).empty());
}

// ---- Lara (game data) ----------------------------------------------------------------------------------------------
TEST(HairBraidLara, BraidGroomTapersAndFollowsTheNape) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    for (const std::string outfit : {"lara", "lara_wetsuit_warm", "lara_snow_heavy"}) {
        SCOPED_TRACE(outfit);
        const LaraHairSource src = loadLaraHairSource(bf, outfit);
        const Groom g = generateLaraBraidGroom(src), pony = generateLaraGroom(src);
        ASSERT_TRUE(validate(g, uint32_t(src.boneBind.size())).empty());
        ASSERT_EQ(g.groups.size(), pony.groups.size());
        const Group& b = g.groups[1];
        EXPECT_EQ(b.name, "braid");
        EXPECT_GT(b.followBraid.x, 0.0f);
        EXPECT_EQ(saveBinary(g), saveBinary(generateLaraBraidGroom(src))); // same input -> same bytes
        Groom scalpOnly = g, ponyScalp = pony; // the other groups are the ponytail groom's
        scalpOnly.groups.erase(scalpOnly.groups.begin() + 1), ponyScalp.groups.erase(ponyScalp.groups.begin() + 1);
        scalpOnly.name = ponyScalp.name;
        EXPECT_EQ(saveBinary(scalpOnly), saveBinary(ponyScalp));
        for (uint32_t s = 0; s < b.guideCount(); ++s) {
            std::vector<glm::vec3> p;
            for (const auto& q : b.strand(s)) p.push_back(glm::vec3(q));
            EXPECT_NEAR(polylineLength(p), kRefLength, kRefLength * 0.03f);
            EXPECT_EQ(b.strand(s)[0].w, 0.0f);
            EXPECT_EQ(b.influenceBone[s * kMaxInfluences], 17);
        }
        // The plait must already be falling down the neck before it reaches the shoulders.
        const auto rope = b.strand(0);
        for (size_t k = 1; k + 1 < rope.size() && rope[k].z > 440; ++k) {
            const auto a = glm::normalize(glm::vec3(rope[k] - rope[k - 1]));
            const auto d = glm::normalize(glm::vec3(rope[k + 1] - rope[k]));
            EXPECT_GT(glm::dot(a, d), 0.98f);
            if (rope[k].z < 470) {
                EXPECT_LT(rope[k].y, 55);
                // Check the side profile separately from the sweep across the back.
                EXPECT_LT(d.z, -0.80f * glm::length(glm::vec2(d.y, d.z)));
            }
        }
        // Free points must not get kicked out of contact on the first solver step.
        for (const auto& c : g.colliders) {
            if (!(c.groupMask >> 1 & 1u)) continue;
            for (const auto& q : b.restPositions) {
                const glm::vec3 p(q), s = c.p1 - c.p0;
                const float l2 = glm::dot(s, s);
                const glm::vec3 near = c.p0 + s * (l2 > 0 ? std::clamp(glm::dot(p - c.p0, s) / l2, 0.0f, 1.0f) : 0.0f);
                const float clearance = q.w ? b.sim.collisionMargin : 0.0f;
                EXPECT_GE(glm::length(p - near), c.radius + clearance - 1e-3f) << c.name;
            }
        }
        // Width across the plait (lateral axis) at the top and low on it, every follow strand of every guide.
        auto width = [&](float t) {
            const uint32_t k = uint32_t(std::lround(t * float(b.pointsPerStrand - 1)));
            float lo = 1e9f, hi = -1e9f;
            std::vector<glm::vec3> f;
            for (uint32_t s = 0; s < b.guideCount(); ++s)
                for (uint32_t j = 0; j < b.followPerGuide; ++j) {
                    followStrand(b, s, j, f);
                    lo = std::min(lo, f[k].x), hi = std::max(hi, f[k].x);
                }
            return hi - lo;
        };
        EXPECT_NEAR(width(0.07f), kRefWidthTop, 1.6f);
        EXPECT_NEAR(width(0.71f), kRefWidthLow, 1.2f);
        auto strands = [&](const Groom& gg, const char* name) { for (const auto& p : gg.presets) if (p.name == name) return stats(gg, &p).strands; return 0u; };
        EXPECT_LT(strands(g, "high"), strands(pony, "high")); // cheaper than the ponytail
    }
}

TEST(HairBraidLara, DoppelgaengerBraidOnLaraForOriginalHair) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    scene::SceneData lara = formats::loadDrmScene(bf, "pc-w\\lara.drm");
    const scene::SceneData doppel = formats::loadDrmScene(bf, "pc-w\\co_doppelganger.drm");
    const size_t meshes = lara.meshes.size();
    ASSERT_TRUE(addLegacyBraid(lara, doppel));
    ASSERT_EQ(lara.meshes.size(), meshes + 1);
    // No ponytail sheet left in the cards.
    const auto cards = legacyHairMaterials(lara.meshes);
    for (const auto& m : lara.meshes) {
        if (m.skin.empty() || &m == &lara.meshes.back()) continue;
        for (const auto& s : m.submeshes) {
            if (std::find(cards.begin(), cards.end(), s.materialId) == cards.end()) continue;
            for (uint32_t i = s.firstIndex; i + 2 < s.firstIndex + s.indexCount; i += 3) {
                int on = 0;
                for (int j = 0; j < 3; ++j) {
                    int w = 0;
                    for (int q = 0; q < 4; ++q) w += m.skin[m.indices[i + j]].bone[q] >= 116 && m.skin[m.indices[i + j]].bone[q] <= 122 ? m.skin[m.indices[i + j]].weight[q] : 0;
                    on += w >= 128;
                }
                EXPECT_LT(on, 3);
            }
        }
    }
    // The braid: on Lara's rig, her bones only, from the tie (y ~37) past her chain end (tuft).
    const auto& b = lara.meshes.back();
    float ylo = 1e9f, yhi = -1e9f;
    for (const auto& v : b.vertices) ylo = std::min(ylo, v.position[1]), yhi = std::max(yhi, v.position[1]);
    for (const auto& k : b.skin)
        for (int j = 0; j < 4; ++j) EXPECT_LE(k.bone[j], 152);
    EXPECT_NEAR(ylo, 36.7f, 4.0f);
    EXPECT_GT(yhi, 175.0f);
    for (const auto& s : b.submeshes) {
        EXPECT_TRUE(std::any_of(lara.materials.begin(), lara.materials.end(), [&](const auto& m) { return m.id == s.materialId; }));
        EXPECT_TRUE(std::any_of(lara.textures.begin(), lara.textures.end(), [&](const auto& t) { return t.id == s.textureId; }));
    }
}
