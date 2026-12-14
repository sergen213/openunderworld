#include <gtest/gtest.h>

#include <cstdlib>

#include "anim/Anim.hpp"
#include "cdc/Cdc.hpp"
#include "formats/Formats.hpp"
#include "hair/Controller.hpp"
#include "hair/Legacy.hpp"

namespace {
using namespace ou;

TEST(HairLegacy, StrandsRemoveFringeAndKeepTieOnHead) {
    // A fringe triangle and tie triangle with the partial chain weights used by Lara's outfits.
    scene::MeshData source;
    source.vertices.resize(6);
    source.skin.resize(6);
    for (auto& k : source.skin) k = {{hair::Controller::kHeadBone}, {255}};
    source.skin[1] = {{138, 17}, {126, 129}};
    source.skin[5] = {{17, 116, 117}, {230, 15, 10}};
    source.indices = {0, 1, 2, 3, 4, 5};
    source.submeshes = {{.firstIndex = 0, .indexCount = 3, .blend = scene::Blend::Opaque, .materialId = 2404},
                        {.firstIndex = 3, .indexCount = 3, .blend = scene::Blend::Opaque, .materialId = 2405}};

    std::vector<glm::mat4> pose(153, glm::mat4(1));
    pose[17][3].x = 4;
    pose[138][3].x = 30;
    pose[116][3].x = pose[117][3].x = -20;
    std::vector<scene::Vertex> vertices;
    for (auto mode : {hair::LegacyMode::Hidden, hair::LegacyMode::ShadowOnly, hair::LegacyMode::Visible}) {
        auto m = source;
        ASSERT_TRUE(hair::stripLegacyHair(m, mode));
        anim::skinVertices(m, pose, vertices);
        if (mode == hair::LegacyMode::Visible) {
            ASSERT_EQ(m.submeshes.size(), 2u);
            EXPECT_EQ(m.submeshes.front().materialId, 2404u);
            EXPECT_GT(vertices[1].position[0], 16.0f);
            EXPECT_LT(vertices[5].position[0], 2.0f);
        } else {
            ASSERT_EQ(m.submeshes.size(), 1u);
            for (size_t i = 3; i < 6; ++i) EXPECT_FLOAT_EQ(vertices[i].position[0], 4.0f);
        }
        EXPECT_FALSE(m.submeshes.back().shadowOnly);
        EXPECT_EQ(m.submeshes.back().materialId, 2405u);
    }
}

TEST(HairLegacy, RetailCapsLeaveOnlyRecessedRootCoverage) {
    const auto* dir = std::getenv("OU_GAME_DIR");
    if (!dir) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(dir);
    // Separate shells, joined in either order, and a joined shell with part of the fringe.
    for (const char* outfit : {"lara", "lara_snow_light", "lara_jungle_b", "lara_bikini"}) {
        SCOPED_TRACE(outfit);
        auto lara = formats::loadDrmScene(bf, std::string("pc-w\\") + outfit + ".drm");
        const auto cards = hair::legacyHairMaterials(lara.meshes);
        uint32_t coverage = 0, tie = 0, faceBefore = 0, faceAfter = 0;
        for (auto& m : lara.meshes) {
            for (const auto& s : m.submeshes)
                if (s.materialId == 2400) faceBefore += s.indexCount;
            hair::stripLegacyHair(m, hair::LegacyMode::Hidden, cards);
            for (const auto& s : m.submeshes) {
                EXPECT_NE(s.materialId, 2404u);
                EXPECT_NE(s.materialId, 2406u);
                if (s.materialId == 2400) faceAfter += s.indexCount;
                if (s.materialId == 2405) tie += s.indexCount;
                if (s.materialId != 0 || s.textureId != 0) continue;
                coverage += s.indexCount;
                ASSERT_LE(s.firstIndex + s.indexCount, m.indices.size());
                for (uint32_t i = s.firstIndex; i < s.firstIndex + s.indexCount; ++i) {
                    const auto& v = m.vertices.at(m.indices[i]);
                    EXPECT_NE(v.color, 0xffffffffu);
                    EXPECT_GE(v.position[1], -21.3f); // no forehead lock
                    EXPECT_LE(v.position[1], 31.4f);  // behind the band
                    EXPECT_GE(v.position[2], 459.5f); // no nape locks
                    EXPECT_LE(v.position[2], 509.f);  // below the crown
                }
            }
        }
        EXPECT_GT(faceBefore, 0u);
        EXPECT_EQ(faceAfter, faceBefore);
        EXPECT_EQ(tie, 160u * 3);
        EXPECT_EQ(coverage, 292u * 3);
    }
}
} // namespace
