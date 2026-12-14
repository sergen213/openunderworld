// ou_hair_tests, core part: strand hair settings (config), the legacy hair cards, the controller's resets. CPU only, no
// game data. Other hair slices add tests/test_hair_*.cpp to the same binary.
#include <gtest/gtest.h>

#include <filesystem>
#include <tuple>
#include <unistd.h>

#include <glm/gtc/matrix_transform.hpp>

#include "config/Config.hpp"
#include "hair/Controller.hpp"
#include "hair/Legacy.hpp"

namespace {

using namespace ou;

config::GraphicsSettings hairOf(const std::string& quality, const std::string& rt = "auto") {
    config::GraphicsConfig g;
    g.hair = quality, g.rt = rt;
    return config::resolve(g);
}

TEST(HairConfig, OriginalKeepsTheDefaults) {
    // Positional GraphicsSettings initialisers in older tests rely on resolve() leaving the trailing hair fields at their defaults.
    const auto s = config::resolve({}), d = config::GraphicsSettings{};
    EXPECT_EQ(s.hair, 0);
    EXPECT_EQ(std::tie(s.hairSimRate, s.hairIterations, s.hairThickness, s.hairCollision, s.hairTransparency, s.hairShadows,
                       s.hairWind, s.hairWetness, s.hairRt, s.hairBudgetMs),
              std::tie(d.hairSimRate, d.hairIterations, d.hairThickness, d.hairCollision, d.hairTransparency, d.hairShadows,
                       d.hairWind, d.hairWetness, d.hairRt, d.hairBudgetMs));
}

TEST(HairConfig, PresetsAndOverrides) {
    const auto low = hairOf("low");
    EXPECT_EQ(low.hair, 1);
    EXPECT_EQ(low.hairSimRate, 60);
    EXPECT_EQ(low.hairIterations, 1);
    EXPECT_EQ(low.hairCollision, 0);
    EXPECT_FALSE(low.hairRt);
    const auto high = hairOf("high");
    EXPECT_EQ(high.hair, 3);
    EXPECT_EQ(high.hairIterations, 3);
    EXPECT_EQ(high.hairCollision, 1);
    EXPECT_EQ(high.hairTransparency, 0) << "auto: opaque up to high, blended from ultra (docs/hair/OIT.md)";
    EXPECT_EQ(hairOf("ultra").hairTransparency, 1);
    EXPECT_EQ(high.hairShadows, 2);
    EXPECT_TRUE(high.hairRt) << "enhanced preset, rt auto -> shadows";
    EXPECT_FALSE(hairOf("high", "off").hairRt) << "hair rays need the scene's RT";
    EXPECT_EQ(hairOf("cinematic").hairSimRate, 240);
    EXPECT_EQ(hairOf("adaptive").hair, 6);

    config::GraphicsConfig g;
    g.hair = "ultra", g.hairSimRate = 60, g.hairIterations = 7, g.hairThickness = 2.5f, g.hairCollision = "capsules";
    g.hairTransparency = "opaque", g.hairShadows = "off", g.hairWind = false, g.hairRt = false, g.hairBudgetMs = 1.5f;
    const auto s = config::resolve(g);
    EXPECT_EQ(s.hairSimRate, 60);
    EXPECT_EQ(s.hairIterations, 7);
    EXPECT_FLOAT_EQ(s.hairThickness, 2.5f);
    EXPECT_EQ(s.hairCollision, 0);
    EXPECT_EQ(s.hairTransparency, 0);
    EXPECT_EQ(s.hairShadows, 0);
    EXPECT_FALSE(s.hairWind);
    EXPECT_TRUE(s.hairWetness);
    EXPECT_FALSE(s.hairRt);
    EXPECT_FLOAT_EQ(s.hairBudgetMs, 1.5f);
}

TEST(HairConfig, RejectsBadValues) {
    const auto bad = [](auto edit) {
        config::GraphicsConfig g;
        g.hair = "high";
        edit(g);
        EXPECT_THROW(config::resolve(g), std::runtime_error);
    };
    bad([](auto& g) { g.hair = "fuzzy"; });
    bad([](auto& g) { g.hairSimRate = 90; });
    bad([](auto& g) { g.hairIterations = 21; });
    bad([](auto& g) { g.hairThickness = 0.1f; });
    bad([](auto& g) { g.hairThickness = 5.0f; });
    bad([](auto& g) { g.hairCollision = "spheres"; });
    bad([](auto& g) { g.hairTransparency = "dithered"; });
    bad([](auto& g) { g.hairShadows = "soft"; });
    bad([](auto& g) { g.hairBudgetMs = 0.05f; });
    bad([](auto& g) { g.hairBudgetMs = 6.0f; });
    config::GraphicsConfig g;
    EXPECT_THROW(config::applyGraphicsFlag(g, "--hair-wind", "maybe"), std::runtime_error);
}

TEST(HairConfig, FlagsAndJsonRoundTrip) {
    config::Config c;
    auto& g = c.graphics;
    const std::pair<const char*, const char*> flags[] = {
        {"--hair", "medium"}, {"--hair-sim-rate", "240"}, {"--hair-iterations", "4"}, {"--hair-thickness", "1.5"},
        {"--hair-collision", "sdf"}, {"--hair-transparency", "blended"}, {"--hair-shadows", "deep"}, {"--hair-wind", "off"},
        {"--hair-wetness", "on"}, {"--hair-rt", "off"}, {"--hair-budget", "2"}};
    for (auto [flag, value] : flags) EXPECT_TRUE(config::applyGraphicsFlag(g, flag, value)) << flag;
    const auto p = std::filesystem::temp_directory_path() / ("ou_hair_config_" + std::to_string(::getpid())) / "config.json";
    config::save(p, c);
    const auto d = config::load(p).graphics;
    std::filesystem::remove_all(p.parent_path());
    EXPECT_EQ(d.hair, "medium");
    EXPECT_EQ(d.hairSimRate, 240);
    EXPECT_EQ(d.hairIterations, 4);
    EXPECT_FLOAT_EQ(d.hairThickness, 1.5f);
    EXPECT_EQ(d.hairCollision, "sdf");
    EXPECT_EQ(d.hairTransparency, "blended");
    EXPECT_EQ(d.hairShadows, "deep");
    EXPECT_EQ(d.hairWind, std::optional(false));
    EXPECT_EQ(d.hairWetness, std::optional(true));
    EXPECT_EQ(d.hairRt, std::optional(false));
    EXPECT_FLOAT_EQ(d.hairBudgetMs, 2.0f);
    EXPECT_NO_THROW(config::resolve(d));
}

// A Lara-like mesh: opaque cap partly on a hair bone, alpha cards on the chain, alpha side cards of the same material on
// the head only, alpha lashes (another material) on the head.
scene::MeshData hairMesh() {
    scene::MeshData m;
    m.vertices.resize(12);
    m.skin.resize(12);
    for (uint32_t v = 0; v < 12; ++v) m.skin[v].bone[0] = 17, m.skin[v].weight[0] = 255;
    m.skin[1].bone[1] = 120, m.skin[1].weight[0] = 200, m.skin[1].weight[1] = 55; // cap vertex on a chain bone
    m.skin[4].bone[0] = 116;                                                       // card vertex on the ponytail chain
    m.indices = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
    using scene::Blend;
    m.submeshes = {{.firstIndex = 0, .indexCount = 3, .blend = Blend::Opaque, .materialId = 2404},
                   {.firstIndex = 3, .indexCount = 3, .blend = Blend::Alpha, .materialId = 2406},
                   {.firstIndex = 6, .indexCount = 3, .blend = Blend::Alpha, .materialId = 2406},
                   {.firstIndex = 9, .indexCount = 3, .blend = Blend::Alpha, .materialId = 2397}};
    return m;
}

TEST(HairLegacy, CardsHideByBonesAndMaterial) {
    const std::vector<scene::MeshData> meshes{hairMesh()};
    const auto mats = hair::legacyHairMaterials(meshes);
    EXPECT_EQ(mats, std::vector<uint32_t>{2406}) << "the opaque cap and the head-only lashes are not cards";

    auto visible = hairMesh();
    EXPECT_TRUE(hair::stripLegacyHair(visible, hair::LegacyMode::Visible, mats));
    EXPECT_EQ(visible.submeshes.size(), 4u);
    for (const auto& s : visible.submeshes) EXPECT_FALSE(s.shadowOnly);

    auto shadow = hairMesh();
    EXPECT_TRUE(hair::stripLegacyHair(shadow, hair::LegacyMode::ShadowOnly, mats));
    ASSERT_EQ(shadow.submeshes.size(), 3u);
    EXPECT_TRUE(shadow.submeshes[0].shadowOnly);
    EXPECT_TRUE(shadow.submeshes[1].shadowOnly) << "side card: head bone only, card material";
    EXPECT_FALSE(shadow.submeshes[2].shadowOnly);
    EXPECT_EQ(shadow.submeshes[2].materialId, 2397u);

    auto hidden = hairMesh();
    EXPECT_TRUE(hair::stripLegacyHair(hidden, hair::LegacyMode::Hidden, mats));
    ASSERT_EQ(hidden.submeshes.size(), 1u);
    EXPECT_EQ(hidden.submeshes[0].materialId, 2397u);

    auto noMaterials = hairMesh(); // without the material list the head-only side card cannot be identified
    hair::stripLegacyHair(noMaterials, hair::LegacyMode::Hidden);
    ASSERT_EQ(noMaterials.submeshes.size(), 2u);
    EXPECT_EQ(noMaterials.submeshes[0].firstIndex, 6u);

    scene::MeshData cardsOnly = hairMesh();
    cardsOnly.submeshes = {cardsOnly.submeshes[1], cardsOnly.submeshes[2]};
    EXPECT_FALSE(hair::stripLegacyHair(cardsOnly, hair::LegacyMode::Hidden, mats)) << "an emptied mesh is dropped";
}

struct Pose {
    std::vector<glm::mat4> palette = std::vector<glm::mat4>(20, glm::mat4(1));
    hair::Inputs in(glm::vec3 at = glm::vec3(0)) {
        hair::Inputs i;
        i.palette = palette, i.toWorld = glm::translate(glm::mat4(1), at), i.outfit = "lara";
        return i;
    }
};

TEST(HairController, FrameAndResets) {
    hair::Controller c;
    Pose p;
    EXPECT_EQ(c.frame(p.in(), 0), nullptr) << "original quality: no hair work";
    c.configure(hairOf("high"), true);
    const hair::Frame* f = c.frame(p.in(), 0.1f);
    ASSERT_NE(f, nullptr);
    EXPECT_EQ(f->quality, hair::Quality::High);
    EXPECT_EQ(f->iterations, 3);
    EXPECT_TRUE(f->rt);
    ASSERT_EQ(f->instances.size(), 1u);
    EXPECT_TRUE(f->instances[0].reset) << "first frame";
    EXPECT_FALSE(c.frame(p.in(glm::vec3(10, 0, 0)), 0.2f)->instances[0].reset);
    EXPECT_TRUE(c.frame(p.in(glm::vec3(1000, 0, 0)), 0.3f)->instances[0].reset) << "teleport";
    auto in = p.in(glm::vec3(1000, 0, 0));
    in.respawns = 1;
    EXPECT_TRUE(c.frame(in, 0.4f)->instances[0].reset) << "respawn";
    in.cameraHidden = true;
    f = c.frame(in, 0.45f);
    ASSERT_NE(f, nullptr);
    EXPECT_TRUE(f->cameraHidden);
    EXPECT_FALSE(f->instances[0].reset);
    in.cameraHidden = false;
    f = c.frame(in, 0.5f);
    EXPECT_FALSE(f->cameraHidden);
    EXPECT_FALSE(f->instances[0].reset);
    in.cineFrame = 5, in.cineCut = -1;
    EXPECT_TRUE(c.frame(in, 0.6f)->instances[0].reset) << "play -> cutscene";
    in.cineFrame = 6, in.cineCut = 8;
    EXPECT_FALSE(c.frame(in, 0.7f)->instances[0].reset) << "cut armed, not reached";
    in.cineFrame = 8;
    EXPECT_TRUE(c.frame(in, 0.8f)->instances[0].reset) << "cut reached";
    in.cineFrame = 9;
    EXPECT_FALSE(c.frame(in, 0.9f)->instances[0].reset) << "each cut once";
    in.waterSurfaceZ = 100, in.head = glm::vec3(1000, 0, 50);
    EXPECT_FLOAT_EQ(c.frame(in, 1.0f)->instances[0].submersion, 1.0f);
    c.configure(hairOf("original"), true);
    EXPECT_EQ(c.frame(in, 1.1f), nullptr);
}

} // namespace
