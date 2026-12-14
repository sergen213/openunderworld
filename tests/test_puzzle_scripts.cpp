// Real PC bytecode run in isolation. These exercise the bindings, not access to the puzzles.
#include "game/Game.hpp"
#include "app/game/PuzzleInspect.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <unistd.h>

using namespace ou;

TEST(PuzzleScripts, InspectorChainsAndReleasesObservers) {
    game::World world(collision::CollisionMesh{}, game::AnimLibrary{}, game::Spawn{});
    int calls = 0, engagements = 0, events = 0;
    world.script().onCall = [&](int, int, int) { ++calls; };
    world.script().onEvent = [&](const auto&) { ++events; };
    world.onEngagement = [&](int, int, const auto&, auto, const char*) { ++engagements; };
    const auto path = std::filesystem::temp_directory_path() / ("ou-inspect-" + std::to_string(::getpid()) + ".jsonl");
    {
        app::PuzzleInspect inspector(world, {79}, path);
        EXPECT_THROW(app::PuzzleInspect(world, {79}, path), std::runtime_error);
        world.script().onCall(88, 79, 31);
        world.script().onCall(80, 81, 6);
        world.script().endCinematic(79);
        world.script().tick({});
        world.script().endCinematic(80);
        world.script().endCinematic(79);
        world.onEngagement(79, -1, {}, {}, "missing item");
        game::Actions a;
        a.aim = a.fire = true;
        a.move = {-0.75f, 0.25f};
        EXPECT_TRUE(inspector.tick(a, {"test sound"}));
    }
    world.script().onCall(79, 81, 7);
    world.script().endCinematic(79);
    world.onEngagement(79, -1, {}, {}, "selected");
    EXPECT_EQ(calls, 3);
    EXPECT_EQ(engagements, 2);
    EXPECT_EQ(events, 4);
    const auto row = nlohmann::json::parse(std::ifstream(path));
    std::filesystem::remove(path);
    EXPECT_EQ(row.at("calls").size(), 1u);
    const auto& recorded = row.at("events");
    ASSERT_EQ(recorded.size(), 2u);
    EXPECT_EQ(recorded[0].at("kind"), "cinematicend");
    EXPECT_EQ(recorded[0].at("to"), 79);
    EXPECT_LT(recorded[0].at("script_tick"), recorded[1].at("script_tick"));
    EXPECT_EQ(row.at("input_mask"), 0xc04u);
    EXPECT_EQ(row.at("move"), nlohmann::json::array({-0.75, 0.25}));
    EXPECT_EQ(row.at("calls").at(0).at("vt"), 31);
    EXPECT_EQ(row.at("engagements").at(0).at("result"), "missing item");
    EXPECT_EQ(row.at("objects").at("79").at("loaded"), false);
}

TEST(PuzzleScriptsReal, InspectorExplainsTheClosedGemChestWithoutChangingIt) {
    const char* dir = std::getenv("OU_GAME_DIR");
    if (!dir || !*dir) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(dir);
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l2_norsehub", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    for (int tick = 0; tick < 30; ++tick) w.tick({});
    const auto* lid = w.uberSectionState(2384, 1);
    ASSERT_TRUE(lid);
    ASSERT_NE(lid->state, 2);
    const auto before = w.stateParts(true);
    const auto path = std::filesystem::temp_directory_path() / ("ou-chest-" + std::to_string(::getpid()) + ".jsonl");
    {
        app::PuzzleInspect inspector(w, {2384}, path);
        ASSERT_TRUE(inspector.tick({}, {}));
    }
    const auto row = nlohmann::json::parse(std::ifstream(path));
    std::filesystem::remove(path);
    EXPECT_EQ(w.stateParts(true), before);
    const auto origin = w.currentUnit().offset;
    EXPECT_EQ(row.at("unit_origin"), nlohmann::json::array({origin.x, origin.y, origin.z}));
    const auto& chest = row.at("objects").at("2384");
    EXPECT_EQ(chest.at("section_details").at(1).at("elapsed_seconds"), lid->time);
    const auto& edge = chest.at("outgoing").at(0);
    EXPECT_EQ(edge.at("trigger"), 9);
    EXPECT_EQ(edge.at("conditions_met"), false);
    const auto& condition = edge.at("requires").at(0);
    EXPECT_EQ(condition.at("section"), 1);
    EXPECT_EQ(condition.at("value"), 2);
    EXPECT_EQ(condition.at("actual"), lid->state);
    EXPECT_EQ(condition.at("met"), false);
}

TEST(PuzzleScriptsReal, PoolPotionWorksAtThePromptAndCanOnlyBeTakenOnce) {
    const char* dir = std::getenv("OU_GAME_DIR");
    if (!dir || !*dir) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(dir);
    auto unit = game::loadUnitData(bf, "l1_kraken_entrance");
    const auto item = std::ranges::find(unit.pickups, 680, &game::Pickup::id);
    ASSERT_NE(item, unit.pickups.end());
    // The landing on shelf 187 is inside the pickup record but 278 units from the potion.
    const game::Spawn start{item->pos + glm::vec3(168.6f, 221.1f, 1), -1.5708f};
    game::World world([&](const std::string& n) { return game::loadUnitData(bf, n); }, unit.name,
                      game::loadLaraAnims(bf), start);
    world.script().setBigfile(&bf);
    for (int i = 0; i < 10; ++i) world.tick({});
    ASSERT_EQ(world.prompt().uid, 680);
    ASSERT_GT(glm::distance(world.player().state().pos, item->pos), game::kPickupRadius);
    game::Actions press;
    press.interact = true;
    const auto before = world.found[size_t(game::PickupKind::HealthPack)];
    world.tick(press);
    int startTick = -1, contactTick = -1;
    for (int i = 0; i < 200; ++i) {
        const auto& s = world.player().state();
        if (s.clip == "hosted:2409" && startTick < 0) {
            startTick = i;
            EXPECT_NEAR(s.clipTime * 30, -2, 0.01);
        }
        if (world.collected.contains(680) && contactTick < 0) {
            contactTick = i;
            EXPECT_EQ(s.clip, "hosted:2409");
            EXPECT_NEAR(s.clipTime * 30, 14, 0.01);
        }
        world.tick(i == 2 || i == 10 ? press : game::Actions{});
    }
    ASSERT_GE(startTick, 0);
    EXPECT_EQ(contactTick - startTick, 32); // PC shelf 187: S1411 -> item 680 hidden
    EXPECT_TRUE(world.collected.contains(680));
    EXPECT_EQ(world.found[size_t(game::PickupKind::HealthPack)], before + 1);
    EXPECT_NE(world.prompt().uid, 680);
}

TEST(PuzzleScriptsReal, MediterraneanCheckpointsFollowTheTripBackFromTheTomb) {
    const char* dir = std::getenv("OU_GAME_DIR");
    if (!dir || !*dir) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bigfile(dir);
    const auto asset = [&](const char* unit) {
        return script::UnitRef{unit, game::loadUnitData(bigfile, unit).drm};
    };
    const std::vector<script::UnitRef> passage{asset("l1_norse_hallway_a"), asset("l1_kraken_entrance")};
    const auto check = [](const script::Runtime& runtime, bool returning) {
        for (const int uid : {781, 782, 672, 673, 674, 675}) {
            SCOPED_TRACE(uid);
            const auto* checkpoint = runtime.find(uid);
            ASSERT_NE(checkpoint, nullptr);
            const bool outbound = uid == 782 || uid == 674 || uid == 675;
            EXPECT_EQ(checkpoint->interactionDisabled, outbound != returning);
        }
    };
    game::World tomb([&](const std::string& n) { return game::loadUnitData(bigfile, n); },
                     "l1_baldrs_tomb", game::loadLaraAnims(bigfile));
    auto& runtime = tomb.script();
    runtime.setBigfile(&bigfile);
    runtime.setUnits(passage);
    check(runtime, false);
    runtime.setUnits({asset("l1_baldrs_tomb")});
    // Isolate trigger 224's condition. The real vt 54 writes dispatcher 43's
    // stickybool 5871. The passage later reads it through instanceref 15.
    const auto* plane = runtime.find(224);
    ASSERT_NE(plane, nullptr);
    ASSERT_NE(runtime.find(160), nullptr);
    runtime.setMemberBits(160, 64, 1);
    runtime.setMemberBits(160, 61, 0);
    const auto center = plane->pos;
    const glm::vec3 up(0, 0, script::kTestPointHeight);
    for (const auto delta : {glm::vec3(10, 0, 0), glm::vec3(0, 10, 0), glm::vec3(-10, 0, 0), glm::vec3(0, -10, 0)}) {
        if (!script::crosses(plane->shape, center, plane->rot, center - delta, center + delta)) continue;
        runtime.tick({center - delta - up});
        runtime.tick({center + delta - up});
        break;
    }
    ASSERT_EQ(runtime.memberBits(43, 4), 1u);
    for (const auto& [fault, count] : runtime.failures())
        if (fault.first == 224) ADD_FAILURE() << fault.second << " x" << count;
    runtime.setUnits({});
    const auto saved = runtime.serialize();
    runtime.setUnits(passage);
    check(runtime, true);
    script::Runtime reloaded;
    reloaded.setBigfile(&bigfile);
    reloaded.restore(saved);
    reloaded.setUnits(passage);
    check(reloaded, true);
}

TEST(PuzzleScriptsReal, ChapterRequestsComeFromReleaseHandlers) {
    const char* dir = std::getenv("OU_GAME_DIR");
    if (!dir || !*dir) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bigfile(dir);
    const struct { const char* unit; int32_t uid; const char* destination; } endings[] = {
        {"l3_main_hall", 4106, "l1_seatop"},
        {"l1_cine_ship_sinking", 1005, "l2_cliffclimb"},
        {"l2_cliffclimb", 2565, "l3_caverns_start"},
        {"l3_mansion_exterior_afterburn", 4070, "l4_trailstart"},
        {"l4_ballcourt", 5483, "l5_startsnow"},
        {"l5_valaskjalf", 6846, "l6_ship_exterior"},
        {"l6_ship_natla_room", 1387, "l7_thin_ice"},
    };
    const auto anims = game::loadLaraAnims(bigfile);
    for (const auto& [unit, uid, destination] : endings) {
        SCOPED_TRACE(unit);
        game::World world([&](const std::string& n) { return game::loadUnitData(bigfile, n); }, unit, anims);
        auto& runtime = world.script();
        runtime.setBigfile(&bigfile);
        world.beginCinematic(game::loadUnitData(bigfile, unit).cinematics.at(uid));
        ASSERT_TRUE(runtime.find(uid));
        EXPECT_FALSE(runtime.takeLevelRequest());
        runtime.cinematicEvent(uid, 1);
        runtime.endCinematic(uid);
        if (uid == 4070) { // state 3 waits two seconds, fades the sound and waits one more
            for (int i = 0; i < 179; ++i) {
                ASSERT_FALSE(runtime.takeLevelRequest()) << i;
                runtime.tick({});
            }
            for (int i = 0; i < 3; ++i) runtime.tick({});
        }
        const auto request = runtime.takeLevelRequest();
        EXPECT_EQ(request, std::optional<std::string>(destination));
        EXPECT_FALSE(runtime.takeLevelRequest());
        if (uid == 4106) {
            EXPECT_EQ(runtime.memberBits(uid, 712), 0);
            runtime.cinematicEvent(uid, 1);
            runtime.endCinematic(uid);
            EXPECT_FALSE(runtime.takeLevelRequest());
        }
        for (const auto& [fault, count] : runtime.failures())
            if (fault.first == uid) ADD_FAILURE() << fault.second << " x" << count;
    }
}


TEST(PuzzleScripts, RainSoakUsesScriptWeatherAndSimulationTime) {
    script::Runtime::Weather weather;
    EXPECT_EQ(weather.rainSoak(), 0);
    weather.rain = 50;
    EXPECT_FLOAT_EQ(weather.rainSoak(), 0.01f);
    weather.rainRamp = 4096;
    EXPECT_FLOAT_EQ(weather.rainSoak(), 0.5f);
    game::Wetness wet;
    wet.water = 1;
    wet.tick(0.5f, weather.rainSoak());
    EXPECT_FLOAT_EQ(wet.region[0], 0.5f);
    EXPECT_FLOAT_EQ(wet.region[1], 0.025f);
    weather.suppressRainSoak = true;
    wet.tick(0.5f, weather.rainSoak());
    EXPECT_FLOAT_EQ(wet.region[0], 1.0f);
    EXPECT_NEAR(wet.region[1], 0.0249f, 1e-6f);
}
