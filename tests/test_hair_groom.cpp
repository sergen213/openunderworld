// hair::Groom / Binding / LaraGroom tests. Core tests use synthetic grooms; the Lara tests need OU_GAME_DIR and skip without it.
#include "cdc/Cdc.hpp"
#include "hair/Binding.hpp"
#include "hair/Groom.hpp"
#include "hair/LaraGroom.hpp"
#include "hair/RefSolver.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <span>

using namespace ou::hair;

namespace {

// Two groups of curved strands with mixed influences, triangle binding, follow offsets, colliders and presets.
Groom synthetic(uint32_t guides = 40) {
    Groom g;
    g.name = "synthetic";
    g.skeletonBones = 4;
    g.boneBind = {{0, 0, 0}, {0, 0, 10}, {0, 0, 20}, {5, 0, 20}};
    Rng rng(7);
    for (uint32_t gi = 0; gi < 2; ++gi) {
        Group gr;
        gr.name = gi ? "b" : "a";
        gr.pointsPerStrand = gi ? 8 : 16;
        gr.followPerGuide = 3;
        for (uint32_t s = 0; s < guides; ++s) {
            const float a = rng.uniform() * 6.28f;
            for (uint32_t k = 0; k < gr.pointsPerStrand; ++k)
                gr.restPositions.push_back({std::cos(a) * (2 + 0.1f * float(k)), std::sin(a) * 2 + std::sin(float(k)), 20 - 1.5f * float(k), k ? 1.0f : 0.0f});
            const uint8_t n = uint8_t(1 + s % 3);
            gr.influenceCount.push_back(n);
            for (uint32_t j = 0; j < kMaxInfluences; ++j) {
                gr.influenceBone.push_back(j < n ? uint16_t(j + 1) : 0);
                gr.influenceWeight.push_back(j < n ? 1.0f / float(n) : 0.0f);
            }
            gr.rootTriangle.push_back(int32_t(s % 5));
            gr.rootBarycentric.push_back({0.25f, 0.25f});
            gr.strandUV.push_back({rng.uniform(), rng.uniform()});
            for (uint32_t f = 0; f < gr.followPerGuide; ++f) gr.followRootOffsets.push_back({rng.range(-1, 1), rng.range(-1, 1), 0, rng.uniform()});
        }
        g.groups.push_back(std::move(gr));
    }
    g.colliders.push_back({Collider::Kind::Sphere, 2, -1, {0, 0, 20}, {0, 0, 20}, 1.5f, ~0u, "head"});
    g.colliders.push_back({Collider::Kind::Capsule, 1, 2, {0, 0, 10}, {0, 0, 20}, 1.0f, 2u, "neck"});
    g.presets.push_back({"low", 1, 0.25f, 1});
    g.presets.push_back({"high", 3, 1.0f, 3});
    return g;
}

const char* gameDir() { return std::getenv("OU_GAME_DIR"); }

} // namespace

TEST(HairGroom, SyntheticIsValid) { EXPECT_TRUE(validate(synthetic()).empty()); }

TEST(HairGroom, ValidationCatchesBadData) {
    auto bad = [](auto edit) { Groom g = synthetic(); edit(g); return !validate(g).empty(); };
    EXPECT_TRUE(bad([](Groom& g) { g.groups[0].pointsPerStrand = 12; }));                              // not a power of two
    EXPECT_TRUE(bad([](Groom& g) { g.groups[0].restPositions.pop_back(); }));                          // ragged strand
    EXPECT_TRUE(bad([](Groom& g) { g.groups[0].restPositions[5].y = NAN; }));                          // non-finite
    EXPECT_TRUE(bad([](Groom& g) { g.groups[0].restPositions[0].w = 1; }));                            // root not pinned
    EXPECT_TRUE(bad([](Groom& g) { g.groups[1].influenceWeight[0] = 0.7f; }));                         // weights not normalised
    EXPECT_TRUE(bad([](Groom& g) { g.groups[1].influenceBone[0] = 4; }));                              // bone >= skeleton
    EXPECT_TRUE(bad([](Groom& g) { g.groups[1].influenceCount[0] = 17; }));                            // > 16 influences
    EXPECT_TRUE(bad([](Groom& g) { g.groups[0].followRootOffsets.pop_back(); }));                      // follow array size
    EXPECT_TRUE(bad([](Groom& g) { g.groups[0].rootBarycentric[0] = {0.8f, 0.8f}; }));                 // outside the triangle
    EXPECT_TRUE(bad([](Groom& g) { g.colliders[1].bone1 = 9; }));                                      // collider bone range
    EXPECT_TRUE(bad([](Groom& g) { g.colliders[0].radius = 0; }));
    EXPECT_TRUE(bad([](Groom& g) { g.presets[0].guideFraction = 0; }));
    EXPECT_TRUE(bad([](Groom& g) { g.boneBind.pop_back(); }));
    // An explicit skeleton bone count overrides the recorded one.
    EXPECT_TRUE(validate(synthetic(), 4).empty());
    EXPECT_FALSE(validate(synthetic(), 3).empty());
}

TEST(HairGroom, BinaryRoundTripIsExactAndDeterministic) {
    const Groom g = synthetic();
    const auto a = saveBinary(g);
    EXPECT_EQ(a, saveBinary(synthetic()));                 // same input -> same bytes
    const Groom b = loadBinary(a);
    EXPECT_EQ(saveBinary(b), a);
    EXPECT_EQ(b.contentHash(), g.contentHash());
    EXPECT_EQ(b.groups[1].influenceWeight, g.groups[1].influenceWeight);
    EXPECT_EQ(b.colliders[1].name, "neck");
    EXPECT_EQ(b.presets[0].quality, 1);
}

TEST(HairGroom, BinaryRejectsCorruption) {
    auto a = saveBinary(synthetic());
    auto flipped = a;
    flipped[flipped.size() / 2] ^= 0x40;
    EXPECT_THROW(loadBinary(flipped), std::runtime_error);  // checksum
    EXPECT_THROW(loadBinary(std::span(a).first(a.size() - 9)), std::runtime_error);
    auto magic = a;
    magic[0] = 'X';
    EXPECT_THROW(loadBinary(magic), std::runtime_error);
}

TEST(HairGroom, JsonRoundTrip) {
    const Groom g = synthetic();
    const Groom b = loadJson(saveJson(g));
    EXPECT_EQ(saveBinary(b), saveBinary(g));
    EXPECT_THROW(loadJson("{\"format\":\"something\"}"), std::runtime_error);
}

TEST(HairGroom, TfxRoundTrip) {
    Groom g = synthetic();
    Group& src = g.groups[0];
    std::vector<std::string> names = {"root", "neck", "head", "tie"};
    const auto tfx = exportTfx(src), bone = exportTfxBone(src, names);
    const Group back = importTfx(tfx, bone, names);
    ASSERT_EQ(back.guideCount(), src.guideCount());
    EXPECT_EQ(back.pointsPerStrand, src.pointsPerStrand);
    EXPECT_EQ(back.restPositions, src.restPositions);
    EXPECT_EQ(back.strandUV, src.strandUV);
    EXPECT_EQ(back.influenceCount, src.influenceCount);    // <= 3 influences here: all survive TressFX's four slots
    for (size_t i = 0; i < back.influenceWeight.size(); ++i) EXPECT_NEAR(back.influenceWeight[i], src.influenceWeight[i], 1e-6f);
    EXPECT_EQ(back.influenceBone, src.influenceBone);
    // Y-up files convert to our Z-up with scale.
    const Group yup = importTfx(tfx, {}, {}, {2.0f, true});
    EXPECT_FLOAT_EQ(yup.restPositions[1].y, -2 * src.restPositions[1].z);
    EXPECT_FLOAT_EQ(yup.restPositions[1].z, 2 * src.restPositions[1].y);
    // Malformed input throws instead of reading out of bounds.
    auto shortTfx = tfx;
    shortTfx.resize(shortTfx.size() - 20);
    EXPECT_THROW(importTfx(shortTfx, {}, {}), std::runtime_error);
    EXPECT_THROW(importTfx(tfx, bone, {"root"}), std::runtime_error); // bone names missing from the skeleton
}

TEST(HairGroom, TfxImportRepairsDegenerateStrands) {
    // Real exporters write duplicate points and zero-length strands (AMD's Ratboy_mohawk.tfx): respace / drop them.
    Group g = synthetic(3).groups[1];
    g.strand(0)[3] = g.strand(0)[2];                                   // duplicate point
    for (auto& p : g.strand(1)) p = glm::vec4(glm::vec3(g.strand(1)[0]), p.w); // no length at all
    std::vector<std::string> names = {"root", "neck", "head", "tie"};
    const Group back = importTfx(exportTfx(g), exportTfxBone(g, names), names);
    ASSERT_EQ(back.guideCount(), 2u);                                  // the zero-length strand is gone, its bones with it
    EXPECT_EQ(back.influenceCount[1], g.influenceCount[2]);
    std::vector<glm::vec3> a, b;
    for (const auto& p : g.strand(0)) a.emplace_back(p);
    for (const auto& p : back.strand(0)) b.emplace_back(p);
    EXPECT_LE(polylineLength(b), polylineLength(a) + 1e-4f);              // respaced along the same polyline
    EXPECT_GT(polylineLength(b), 0.8f * polylineLength(a));
    EXPECT_EQ(b.front(), a.front());
    EXPECT_EQ(b.back(), a.back());
    Groom wrap;
    wrap.groups.push_back(back);
    EXPECT_TRUE(validate(wrap).empty());
}

TEST(HairGroom, ResamplePreservesLengthAndEnds) {
    std::vector<glm::vec3> arc;
    for (int i = 0; i <= 200; ++i) arc.push_back({30 * std::cos(i * 0.01f), 30 * std::sin(i * 0.01f), float(i) * 0.1f});
    const float L = polylineLength(arc);
    for (uint32_t n : {4u, 8u, 16u, 32u, 64u}) {
        const auto r = resample(arc, n);
        ASSERT_EQ(r.size(), n);
        EXPECT_EQ(r.front(), arc.front());
        EXPECT_EQ(r.back(), arc.back());
        EXPECT_NEAR(polylineLength(r), L, L * (n >= 16 ? 0.002f : 0.03f)) << n; // chords of a gentle curve
        const float seg = glm::length(r[1] - r[0]);
        for (uint32_t k = 2; k < n; ++k) EXPECT_NEAR(glm::length(r[k] - r[k - 1]), seg, seg * 0.02f); // even spacing
    }
}

TEST(HairGroom, LodPrefixIsStableAndKeepsStrandsIntact) {
    Groom g = synthetic(64);
    Group& gr = g.groups[1];
    const Group before = gr;
    shuffleForLod(gr, 99);
    Group again = before;
    shuffleForLod(again, 99);
    EXPECT_EQ(again.restPositions, gr.restPositions);       // deterministic
    EXPECT_NE(before.restPositions, gr.restPositions);      // actually shuffled
    EXPECT_TRUE(validate(g).empty());
    // Every shuffled guide is an original guide with its own influences and follow offsets.
    for (uint32_t s = 0; s < gr.guideCount(); ++s) {
        uint32_t o = 0;
        while (o < before.guideCount() && before.restPositions[o * gr.pointsPerStrand] != gr.restPositions[s * gr.pointsPerStrand]) ++o;
        ASSERT_LT(o, before.guideCount());
        EXPECT_EQ(before.influenceCount[o], gr.influenceCount[s]);
        EXPECT_EQ(before.followRootOffsets[o * 3 + 2], gr.followRootOffsets[s * 3 + 2]);
    }
    // A preset keeps a prefix; strand totals follow guides x (1 + follow) and skip groups above the preset's quality.
    EXPECT_EQ(lodGuides(gr, g.presets[0]), 16u);
    const Stats low = stats(g, &g.presets[0]);
    EXPECT_EQ(low.strands, 2u * 16u * 2u);
    g.groups[1].minQuality = 3;
    EXPECT_EQ(stats(g, &g.presets[0]).strands, 16u * 2u);
}

TEST(HairGroom, SkinningAndRebinding) {
    Groom g = synthetic();
    // Palette: bone 2 translated by (1, 2, 3); a root weighted 100 % to bone 1 stays, 50/50 bones 1+2 moves half.
    std::vector<glm::mat4> pal(4, glm::mat4(1));
    pal[2] = glm::translate(glm::mat4(1), glm::vec3(1, 2, 3));
    const Group& a = g.groups[0];
    const glm::vec3 p(a.strand(0)[0]);
    EXPECT_EQ(skinPoint(a, 0, p, pal), p);                                    // guide 0: 1 influence (bone 1)
    const glm::vec3 half = skinPoint(a, 1, p, pal) - p;                         // guide 1: bones 1, 2 at 0.5
    EXPECT_NEAR(half.x, 0.5f, 1e-5f);
    EXPECT_NEAR(half.z, 1.5f, 1e-5f);
    // Moving bone 3's pivot moves nothing bound to bones 1..2, but a capsule end on bone 2 follows bone 2.
    std::vector<glm::vec3> to = g.boneBind;
    to[2] += glm::vec3(0, 1, 0);
    const Groom before = g;
    const auto errors = bindToSkeleton(g, to);
    EXPECT_TRUE(errors.empty());
    EXPECT_EQ(g.groups[0].strand(0)[3], before.groups[0].strand(0)[3]);
    EXPECT_NEAR(g.groups[0].strand(1)[3].y - before.groups[0].strand(1)[3].y, 0.5f, 1e-5f);
    EXPECT_EQ(g.colliders[1].p1, before.colliders[1].p1 + glm::vec3(0, 1, 0));
    EXPECT_EQ(g.colliders[1].p0, before.colliders[1].p0);
}

TEST(HairGroom, NearestBoneAndTriangleBinding) {
    Groom g = synthetic(8);
    Group& gr = g.groups[0];
    const std::vector<uint16_t> cand = {1, 2, 3};
    bindNearestBones(gr, g.boneBind, cand, 2);
    EXPECT_TRUE(validate(g).empty());
    for (uint32_t s = 0; s < gr.guideCount(); ++s) EXPECT_EQ(gr.influenceBone[s * kMaxInfluences], 2); // roots at z 20 near bone 2
    // A flat square under the roots: every root projects inside with distance ~0.
    for (uint32_t s = 0; s < gr.guideCount(); ++s) gr.strand(s)[0].z = 20;
    const std::vector<glm::vec3> v = {{-5, -5, 20}, {5, -5, 20}, {5, 5, 20}, {-5, 5, 20}};
    const std::vector<glm::uvec3> t = {{0, 1, 2}, {0, 2, 3}};
    EXPECT_LT(bindRootsToTriangles(gr, v, t), 1e-4f);
    for (uint32_t s = 0; s < gr.guideCount(); ++s) {
        const auto tr = t[size_t(gr.rootTriangle[s])];
        const glm::vec2 b = gr.rootBarycentric[s];
        const glm::vec3 q = v[tr.x] * (1 - b.x - b.y) + v[tr.y] * b.x + v[tr.z] * b.y;
        EXPECT_NEAR(glm::length(q - glm::vec3(gr.strand(s)[0])), 0, 1e-4f);
    }
}

TEST(HairGroom, FollowStrandOffsetsAndSpread) {
    Groom g = synthetic(4);
    Group& gr = g.groups[0];
    gr.followCurl = 0, gr.followTipSpread = 1;
    std::vector<glm::vec3> f;
    followStrand(gr, 2, 1, f);
    const glm::vec3 off(gr.followRootOffsets[2 * 3 + 1]);
    EXPECT_NEAR(glm::length(f.front() - glm::vec3(gr.strand(2)[0]) - off), 0, 1e-5f);
    EXPECT_NEAR(glm::length(f.back() - glm::vec3(gr.strand(2).back()) - 2.0f * off), 0, 1e-5f);
}

// ---- Lara (game data) ----------------------------------------------------------------------------------------------
TEST(HairGroomLara, FringeSwingsRelativeToTheHeadThenSettles) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const ou::cdc::BigfileSet bf(gameDir());
    const auto groom = generateLaraGroom(loadLaraHairSource(bf, "lara_casual"));
    RefSolver solver;
    ASSERT_TRUE(solver.init(groom, 2, {}));
    const auto& fringe = groom.groups[2];
    std::vector<glm::mat4> bones(groom.skeletonBones);
    std::vector<glm::vec3> rest(fringe.guideCount());
    std::vector<float> excursion(fringe.guideCount());
    for (int frame = 0; frame <= 120; ++frame) {
        const float dx = 10.0f * glm::smoothstep(24.0f, 34.0f, float(frame));
        const glm::vec3 travel(dx, 0, 0);
        std::fill(bones.begin(), bones.end(), glm::translate(glm::mat4(1), travel));
        solver.step(1.0f / 60, bones, {});
        for (unsigned i = 0; i < fringe.guideCount(); ++i) {
            const auto root = i * fringe.pointsPerStrand;
            const auto tip = glm::vec3(solver.positions()[root + fringe.pointsPerStrand - 1]) - travel;
            ASSERT_LT(glm::distance(glm::vec3(solver.positions()[root]) - travel, glm::vec3(fringe.strand(i).front())), 0.01f);
            if (frame == 24) rest[i] = tip;
            if (frame > 24) excursion[i] = std::max(excursion[i], rest[i].x - tip.x);
            if (frame == 120) EXPECT_LT(glm::distance(tip, rest[i]), 1.0f);
        }
    }
    // A static lock attached to the skull has zero excursion even as the head moves.
    const auto moving = std::count_if(excursion.begin(), excursion.end(), [](float x) { return x > 0.5f; });
    EXPECT_GT(moving, int(fringe.guideCount() / 2));
}

TEST(HairGroomLara, GeneratesValidDeterministicGroomForEveryOutfit) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const ou::cdc::BigfileSet bf(gameDir());
    for (const auto& outfit : laraOutfits()) {
        SCOPED_TRACE(outfit);
        const LaraHairSource src = loadLaraHairSource(bf, outfit);
        const Groom g = generateLaraGroom(src);
        EXPECT_TRUE(validate(g, uint32_t(src.boneBind.size())).empty());
        ASSERT_GE(g.groups.size(), 3u);
        EXPECT_EQ(g.groups[0].name, "scalp");
        EXPECT_EQ(g.groups[1].name, "ponytail");
        const Group& fringe = g.groups[2];
        EXPECT_EQ(fringe.name, "front_locks");
        EXPECT_GT(fringe.guideCount(), 2u * 16u); // forehead strands as well as both longer locks
        // Check the actual High prefix, not just the full groom. Short fringe strands don't
        // count as coverage: hair from both temples and behind both ears must reach the band.
        const auto high = std::find_if(g.presets.begin(), g.presets.end(), [](const Preset& p) { return p.name == "high"; });
        ASSERT_NE(high, g.presets.end());
        ASSERT_GE(g.groups.size(), 4u);
        EXPECT_GT(lodGuides(g.groups[3], *high), 0u);
        EXPECT_LE(g.groups[3].minQuality, high->quality);
        const Group& scalp = g.groups[0];
        uint32_t temples[2]{}, nape[2]{};
        for (uint32_t i = 0; i < lodGuides(scalp, *high); ++i) {
            const auto st = scalp.strand(i);
            const glm::vec3 root(st.front()), end(st.back());
            if (end.y < 32 || end.y > 38 || glm::length(glm::vec2(end.x, end.z - 486)) > 7) continue;
            const int side = root.x > 0 ? 1 : 0;
            if (std::abs(root.x) > 14 && root.y < -3 && root.z < 490) ++temples[side];
            if (std::abs(root.x) > 9 && root.y < 13 && root.z < 471) ++nape[side];
        }
        for (int side : {0, 1}) {
            EXPECT_GE(temples[side], 8u);
            EXPECT_GE(nape[side], 8u);
        }
        // Ponytail, pre-settled under gravity: it hangs from the tie down her back as one bundle (cross-section still
        // ~19 units across, nothing splayed over the shoulders); the longest strand (~134 units from the tie, the card
        // tips) ends well below the tie, the median strand (the alpha-tested silhouette, ~113) ends below the shoulders.
        float tipZ = 1e9f, xmin = 1e9f, xmax = -1e9f;
        std::vector<float> tips;
        for (const auto& p : g.groups[1].restPositions) tipZ = std::min(tipZ, p.z), xmin = std::min(xmin, p.x), xmax = std::max(xmax, p.x);
        for (uint32_t s = 0; s < g.groups[1].guideCount(); ++s) tips.push_back(g.groups[1].strand(s).back().z);
        std::nth_element(tips.begin(), tips.begin() + tips.size() / 2, tips.end());
        const float tieZ = g.groups[1].strand(0)[0].z;
        EXPECT_LT(tipZ, tieZ - 90.0f);
        EXPECT_LT(tips[tips.size() / 2], tieZ - 60.0f);
        EXPECT_NEAR(xmax - xmin, 19.0f, 6.0f);
        // No movable rest point inside a collider of its group (the solver's first step would push it out, stretching the
        // pinned root segment).
        for (uint32_t gi = 0; gi < g.groups.size(); ++gi)
            for (const auto& c : g.colliders) {
                if (!(c.groupMask >> gi & 1u)) continue;
                const glm::vec3 ab = c.p1 - c.p0;
                for (const auto& p : g.groups[gi].restPositions) {
                    if (p.w == 0.0f) continue;
                    const float t = glm::dot(ab, ab) > 1e-8f ? std::clamp(glm::dot(glm::vec3(p) - c.p0, ab) / glm::dot(ab, ab), 0.0f, 1.0f) : 0.0f;
                    EXPECT_GE(glm::length(glm::vec3(p) - (c.p0 + ab * t)), c.radius + g.groups[gi].sim.collisionMargin - 1e-3f)
                        << g.groups[gi].name << " in " << c.name;
                }
            }
        // The rest pose is at rest: 2 s of simulation from it in the bind pose (a reset) moves no ponytail / front-lock
        // point far (the bind-pose ponytail used to fall ~90 units). 64-guide prefix (LOD order) of each group.
        if (outfit == "lara")
            for (uint32_t gi : {1u, 2u}) {
                Groom part = g;
                Group& gr = part.groups[gi];
                const uint32_t keep = std::min(64u, gr.guideCount());
                gr.restPositions.resize(size_t(keep) * gr.pointsPerStrand);
                gr.influenceCount.resize(keep), gr.influenceBone.resize(keep * kMaxInfluences), gr.influenceWeight.resize(keep * kMaxInfluences);
                gr.followPerGuide = 0, gr.followRootOffsets.clear();
                RefSolver s;
                ASSERT_TRUE(s.init(part, gi, {}));
                const std::vector<glm::mat4> bones(part.skeletonBones, glm::mat4(1.0f));
                for (int f = 0; f < 120; ++f) s.step(1.0f / 60.0f, bones, {});
                float drop = 0;
                for (size_t i = 0; i < gr.restPositions.size(); ++i) drop = std::max(drop, glm::length(glm::vec3(s.positions()[i]) - glm::vec3(gr.restPositions[i])));
                std::printf("%s: max move from rest after 2 s at bind %.2f units\n", gr.name.c_str(), drop);
                EXPECT_LT(drop, gi == 1 ? 12.0f : 6.0f) << gr.name;
            }
        // Every root is pinned and rigid on the head bone.
        for (const auto& gr : g.groups)
            for (uint32_t s = 0; s < gr.guideCount(); ++s) {
                EXPECT_EQ(gr.influenceBone[s * kMaxInfluences], 17);
                EXPECT_EQ(gr.strand(s)[0].w, 0.0f);
            }
        if (outfit == "lara") { EXPECT_EQ(saveBinary(g), saveBinary(generateLaraGroom(src))); } // same input -> same bytes
        // Preset strand totals within spec §27 targets.
        auto strands = [&](const char* name) { for (const auto& p : g.presets) if (p.name == name) return stats(g, &p).strands; return 0u; };
        EXPECT_GE(strands("low"), 5000u);
        EXPECT_LE(strands("low"), 10000u);
        EXPECT_GE(strands("medium"), 15000u);
        EXPECT_LE(strands("medium"), 25000u);
        EXPECT_GE(strands("high"), 30000u);
        EXPECT_LE(strands("high"), 50000u);
        EXPECT_GE(strands("ultra"), 60000u);
        EXPECT_LE(strands("ultra"), 100000u);
        EXPECT_GE(strands("cinematic"), 100000u);
    }
}
