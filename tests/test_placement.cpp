// Editor placement on real units: the unit override registry reaching the game's loaders, and live edits of a running
// world (World::setIntroPlacement, reenterUnit). Skipped without OU_GAME_DIR.
#include "formats/Overrides.hpp"
#include "game/Chart.hpp"
#include "game/Game.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>

using namespace ou;

namespace {
const char* gameDir() { return std::getenv("OU_GAME_DIR"); }
struct ClearOverrides {
    ~ClearOverrides() { formats::clearUnitOverrides(); }
};
std::unique_ptr<game::World> ballcourt(const cdc::BigfileSet& bf) {
    auto w = std::make_unique<game::World>(game::UnitLoader([&bf](const std::string& n) { return game::loadUnitData(bf, n); }),
                                           "l4_ballcourt", game::loadLaraAnims(bf), game::Spawn{{-20066, 14150, 3540}, 0});
    w->script().setBigfile(&bf);
    return w;
}
std::vector<uint64_t> hashes(game::World& w, int ticks) {
    const auto input = game::InputScript::parse("0.3 interact 1\n0.4 interact 0\n1.7 forward 1\n2.85 forward 0\n2.9 right 1\n");
    std::vector<uint64_t> out;
    for (int t = 0; t < ticks; ++t) {
        w.tick(input.at(w.ticks()));
        out.push_back(w.stateHash());
    }
    return out;
}
const formats::Intro* byUid(const formats::Unit& u, int32_t uid) {
    const auto it = std::ranges::find(u.intros, uid, &formats::Intro::uniqueId);
    return it == u.intros.end() ? nullptr : &*it;
}
// The intro whose collider a downward ray from `at` (above everything it should meet, within 2000) meets first; 0 for
// none / terrain.
int32_t hitOwner(const game::World& w, glm::vec3 at) {
    const auto& c = w.collision();
    const auto hit = c.raycast(at, {0, 0, -1}, 2000);
    return hit && hit->dynamic >= 0 ? c.dynamics[size_t(hit->dynamic)].id : 0;
}
// Just above the top of the first collider of `uid`, over its vertex centroid (world frame).
std::optional<glm::vec3> aboveCollider(const game::World& w, int32_t uid) {
    for (const auto& d : w.collision().dynamics) {
        if (d.id != uid || !d.shape || d.shape->vertices.empty()) continue;
        glm::vec3 sum(0);
        float top = -1e30f;
        for (const auto& v : d.shape->vertices) {
            const glm::vec3 p(d.transform * glm::vec4(v, 1));
            sum += p, top = std::max(top, p.z);
        }
        const glm::vec3 c = sum / float(d.shape->vertices.size());
        return glm::vec3(c.x, c.y, top + 20);
    }
    return std::nullopt;
}
} // namespace

// An override set that names other units leaves the world bit-identical (and so does none at all).
TEST(PlacementReal, UnrelatedOverridesKeepStateHash) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const ClearOverrides clear;
    auto a = ballcourt(bf);
    const auto expected = hashes(*a, 240);
    formats::UnitOverrides o;
    o.intros[1].deleted = true; // l1_seatop's records only
    o.added.push_back({formats::editorUid(1), std::nullopt, 3, {1, 2, 3}, {}, std::nullopt, {}, 0});
    formats::setUnitOverrides(bf, {{"l1_seatop", o}, {"l4_ballcourt", {}}});
    auto b = ballcourt(bf);
    EXPECT_EQ(hashes(*b, 240), expected);
}

// A unit override moves a scripted door (6505) and a scriptless prop for every consumer: the unit data's records,
// the script runtime, and (OverridesReal.RegistryReachesParseUnitAndScenes) the render scene.
TEST(PlacementReal, OverrideMovesIntrosForLoadersAndRuntime) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const ClearOverrides clear;
    const auto original = formats::parseOriginalUnit(cdc::parseDrm(*bf.read("pc-w\\l4_ballcourt.drm")));
    auto plain = ballcourt(bf);
    plain->tick({}); // the script objects exist from the first tick
    int32_t prop = 0;
    for (const auto& in : original.intros)
        if (!in.scriptId && !formats::dormant(in) && in.objectId != formats::kMarkerObjectId && !plain->script().find(in.uniqueId)) {
            prop = in.uniqueId;
            break;
        }
    ASSERT_NE(prop, 0);
    ASSERT_TRUE(plain->script().find(6505));
    const glm::vec3 doorWas = plain->script().find(6505)->pos;

    formats::UnitOverrides o;
    for (const int32_t uid : {6505, prop}) {
        const auto* in = byUid(original, uid);
        o.intros[uid].position = std::array{in->position[0] + 3000, in->position[1], in->position[2]};
    }
    formats::setUnitOverrides(bf, {{"l4_ballcourt", o}});
    const auto data = game::loadUnitData(bf, "l4_ballcourt");
    for (const int32_t uid : {6505, prop}) {
        const auto m = std::ranges::find(data.markers, uid, &game::UnitData::IntroMarker::uid);
        ASSERT_NE(m, data.markers.end()) << uid;
        EXPECT_EQ(m->pos.x, byUid(original, uid)->position[0] + 3000) << uid;
    }
    auto edited = ballcourt(bf);
    edited->tick({});
    ASSERT_TRUE(edited->script().find(6505));
    EXPECT_EQ(edited->script().find(6505)->pos, doorWas + glm::vec3(3000, 0, 0));
}

// setIntroPlacement moves a live door with its collision (no tick in between: the editor's world does not tick), and
// the move holds while the world runs.
TEST(PlacementReal, SetIntroPlacementMovesCollider) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = ballcourt(bf);
    w->tick({}); // colliders made
    const auto centre = aboveCollider(*w, 6505);
    ASSERT_TRUE(centre) << "door 6505 collides";
    ASSERT_EQ(hitOwner(*w, *centre), 6505);

    const auto& unit = w->currentUnit();
    ASSERT_EQ(unit.data.name, "l4_ballcourt");
    const script::Object* door = w->script().find(6505);
    const glm::vec3 pos = door->pos - unit.offset + glm::vec3(3000, 0, 0);
    const auto edit = w->setIntroPlacement("l4_ballcourt", 6505, pos, door->rot);
    ASSERT_TRUE(edit);
    EXPECT_TRUE(edit->scriptObject);
    EXPECT_EQ(glm::vec3(edit->world[3]), pos + unit.offset);
    const glm::vec3 moved = *centre + glm::vec3(3000, 0, 0);
    EXPECT_EQ(hitOwner(*w, moved), 6505) << "the collider is at the new place";
    EXPECT_NE(hitOwner(*w, *centre), 6505) << "and gone from the old";
    for (int i = 0; i < 30; ++i) w->tick({});
    EXPECT_EQ(hitOwner(*w, moved), 6505) << "kept while ticking";

    EXPECT_FALSE(w->setIntroPlacement("l4_ballcourt", 999999, pos, {}));
    EXPECT_FALSE(w->setIntroPlacement("l1_seatop", 6505, pos, {}));
}

// reenterUnit reloads the unit (with the published overrides) and keeps Lara where she stood.
TEST(PlacementReal, ReenterUnitAppliesOverridesAndKeepsLara) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const ClearOverrides clear;
    auto w = ballcourt(bf);
    for (int i = 0; i < 10; ++i) w->tick({});
    const glm::vec3 lara = w->player().state().pos;
    const glm::vec3 doorWas = w->script().find(6505)->pos;
    formats::UnitOverrides o;
    o.intros[6505].deleted = true;
    formats::setUnitOverrides(bf, {{"l4_ballcourt", o}});
    w->reenterUnit();
    EXPECT_LT(glm::distance(w->player().state().pos, lara), 1.0f);
    w->tick({});
    EXPECT_FALSE(w->script().find(6505)) << "deleted";
    formats::clearUnitOverrides();
    w->reenterUnit();
    w->tick({});
    ASSERT_TRUE(w->script().find(6505));
    EXPECT_EQ(w->script().find(6505)->pos, doorWas);
}

// The editor's PIE Stop (World::reloaded, app::HostContext::reloadWorld): a world played for seconds (moving, jumping,
// scripts, enemies, physics) and then reloaded is the fresh load of its unit exactly: the same World::stateHash at
// once and on every tick after with the same input. Background streaming carries over.
TEST(PlacementReal, ReloadedIsAFreshLoad) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const game::UnitLoader load([&bf](const std::string& n) { return game::loadUnitData(bf, n); });
    const auto anims = game::loadLaraAnims(bf);
    const std::pair<const char*, game::Spawn> cases[] = {{"l2_cliffclimb", {{-34749.2f, -14716.0f, 71.3f}, 2.35f}},
                                                         {"l4_ballcourt", {{-20066, 14150, 3540}, 0}}};
    for (const auto& [unit, spawn] : cases) {
        const auto make = [&] {
            auto w = std::make_unique<game::World>(load, unit, anims, spawn);
            w->setAsyncStreaming(load);
            w->script().setBigfile(&bf);
            w->enemies().setBigfile(&bf);
            return w;
        };
        auto fresh = make();
        auto played = make();
        hashes(*played, 300);
        EXPECT_NE(played->stateHash(), fresh->stateHash()) << unit << ": the play changed nothing";
        auto reloaded = played->reloaded(unit, spawn);
        played.reset(); // the editor drops the played world: nothing of the new one may point into it
        EXPECT_EQ(reloaded->stateHash(), fresh->stateHash()) << unit;
        EXPECT_EQ(hashes(*reloaded, 240), hashes(*fresh, 240)) << unit;
    }
}

// "Play from here" (World::placePlayer): Lara stands at the spot in a loaded unit, without a level load.
TEST(PlacementReal, PlacePlayerMovesLaraWithoutALoad) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = ballcourt(bf);
    for (int i = 0; i < 10; ++i) w->tick({});
    const uint64_t loads = w->levelLoads();
    const glm::vec3 at = w->player().state().pos - w->currentUnit().offset + glm::vec3(300, 0, 200); // 200 up: dropped to the floor
    EXPECT_FALSE(w->placePlayer("l1_seatop", {at, 0}));
    ASSERT_TRUE(w->placePlayer("l4_ballcourt", {at, 1.0f}));
    const auto& s = w->player().state();
    EXPECT_EQ(w->levelLoads(), loads);
    EXPECT_LT(glm::distance(glm::vec2(s.pos), glm::vec2(at + w->currentUnit().offset)), 1.0f);
    EXPECT_LT(s.pos.z, at.z + w->currentUnit().offset.z - 50) << "on the floor";
    EXPECT_FLOAT_EQ(s.yaw, 1.0f);
    for (int i = 0; i < 30; ++i) w->tick({});
    EXPECT_EQ(w->player().state().state, game::State::Idle);
}

// The PIE panels' chart readout (PlayerDriver::chartState): the chart's state once --traversal chart drives her.
TEST(PlacementReal, ChartStateWhileTheChartDrives) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::chart::Shadow chart(bf, std::nullopt, false, true);
    ASSERT_TRUE(chart.driver());
    game::World w(game::UnitLoader([&bf](const std::string& n) { return game::loadUnitData(bf, n); }), "l4_ballcourt",
                  game::loadLaraAnims(bf, "lara", true), game::Spawn{{-20066, 14150, 3540}, 0});
    w.setPlayerDriver(chart.driver());
    for (int i = 0; i < 30; ++i) w.tick({}), chart.tick(w, {});
    ASSERT_TRUE(w.playerDriver());
    EXPECT_GE(w.playerDriver()->chartState(), 0);
}
