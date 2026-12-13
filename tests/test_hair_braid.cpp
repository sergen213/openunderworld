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

// The Doppelgaenger's braid (co_doppelganger.drm submesh m2_s4 + tuft cards, BRAID.md "Reference measurement").
constexpr float kRefLength = 148.9f;  // plait 119.2 + tuft 29.2
constexpr float kRefWidthTop = 11.1f; // y 46..50 (t ~ 0.07)
constexpr float kRefWidthLow = 6.2f;  // y 140..144 (t ~ 0.71)

// Parameters of assets/hair/lara_braid.json the plait test uses (cycles, half-width, tie, taper; bundle radius).
const glm::vec4 kBraid{148.9f / 26.0f, 3.87f, 0.80f, -0.65f};
constexpr float kBundle = 1.75f;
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

// The three bundle centres never come closer than two bundle radii (they touch at most) anywhere along the plait,
// including the phase jitter's extremes: the rest plait does not pass through itself.
TEST(HairBraid, PlaitBundlesNeverMeetAtRest) {
    const glm::vec3 T(0, 0, -1), side(1, 0, 0);
    for (float jitter : {0.0f, 0.008f, -0.008f})
        for (int i = 0; i <= 2000; ++i) {
            const float t = float(i) / 2000 * (kBraid.z - 0.06f); // up to where the tie starts gathering it
            glm::vec3 c[3];
            for (int k = 0; k < 3; ++k) c[k] = braidOffset(T, side, {0, 0, 0, (float(k) + 0.5f) / 3 + (k == 1 ? jitter : 0.0f)}, t, kBraid);
            const float r = kBundle * (1 + kBraid.w * t);
            for (int a = 0; a < 3; ++a)
                for (int b = a + 1; b < 3; ++b) ASSERT_GE(glm::length(c[a] - c[b]), 2 * r * 0.97f) << "t " << t << " bundles " << a << b;
        }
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
TEST(HairBraidLara, BraidGroomMatchesTheDoppelgaengerBraid) {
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
        // Rest rope clear of the colliders it hangs against (by the guide's own clearance, a quarter of the plait).
        for (const auto& c : g.colliders) {
            if (!(c.groupMask >> 1 & 1u)) continue;
            for (const auto& q : b.restPositions) {
                const glm::vec3 p(q), s = c.p1 - c.p0;
                const float l2 = glm::dot(s, s);
                const glm::vec3 near = c.p0 + s * (l2 > 0 ? std::clamp(glm::dot(p - c.p0, s) / l2, 0.0f, 1.0f) : 0.0f);
                EXPECT_GE(glm::length(p - near), c.radius) << c.name;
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
