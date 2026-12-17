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
        physics::Engagement socket;
        socket.kind = 5;
        socket.needs = {999};
        world.onEngagement(79, -1, socket, {}, "missing item");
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
    EXPECT_LT(row.at("calls").at(0).at("script_tick"), row.at("script_tick"));
    EXPECT_EQ(row.at("engagements").at(0).at("result"), "missing item");
    const auto& attempt = row.at("engagements").at(0);
    EXPECT_EQ(attempt.at("rejected"), true);
    EXPECT_EQ(attempt.at("required_any").at(0).at("source"), "unresolved");
    EXPECT_EQ(attempt.at("required_any").at(0).at("id"), 999);
    EXPECT_EQ(row.at("objects").at("79").at("loaded"), false);
}

TEST(PuzzleScripts, InspectorDistinguishesInactiveTriggersFromEmptyVolumes) {
    game::World w(collision::CollisionMesh{}, game::AnimLibrary{}, game::Spawn{});
    auto& rt = w.script();
    script::Object trigger;
    trigger.uid = 71;
    trigger.unit = "hall";
    trigger.kind = script::Kind::Volume;
    trigger.pos.z = script::kTestPointHeight;
    trigger.shape = {script::ShapeKind::Box, {50, 50, 50}};
    trigger.links[script::kVtOnFirstIn] = {73};
    rt.addObject(trigger, false);
    trigger.uid = 72;
    trigger.dead = true;
    rt.addObject(trigger, false);
    script::Object door;
    door.uid = 73;
    door.unit = "hall";
    door.kind = script::Kind::Door;
    rt.addObject(door, false);

    const auto path = std::filesystem::temp_directory_path() / ("ou-triggers-" + std::to_string(::getpid()) + ".jsonl");
    {
        app::PuzzleInspect inspector(w, {71, 72, 73}, path);
        const script::UnitRef resident{"hall", {}, {}, true};
        rt.setUnits({resident});
        rt.tick({});
        EXPECT_TRUE(inspector.tick({}, {}));
        rt.setUnits({resident, {"hall", {}, {}, false}});
        rt.tick({{100, 0, 0}});
        EXPECT_TRUE(inspector.tick({}, {}));
        rt.tick({});
        EXPECT_TRUE(inspector.tick({}, {}));
    }
    std::ifstream input(path);
    std::filesystem::remove(path);
    nlohmann::json dormant, outside, inside;
    input >> dormant >> outside >> inside;
    const auto& inactive = dormant.at("objects").at("71");
    EXPECT_EQ(inactive.at("trigger").at("player_active"), false);
    EXPECT_EQ(inactive.at("trigger").at("inactive_reason"), "resident only");
    EXPECT_EQ(inactive.at("first_in"), false);
    EXPECT_EQ(outside.at("objects").at("71").at("trigger").at("player_active"), true);
    EXPECT_EQ(outside.at("objects").at("71").at("inside"), false);
    EXPECT_EQ(outside.at("objects").at("73").at("door_open"), false);
    EXPECT_EQ(inside.at("objects").at("71").at("inside"), true);
    EXPECT_EQ(inside.at("objects").at("72").at("trigger").at("inactive_reason"), "dead");
    EXPECT_EQ(inside.at("objects").at("72").at("first_in"), false);
    EXPECT_EQ(inside.at("objects").at("73").at("door_open"), true);
}

TEST(PuzzleScriptsReal, InspectorSeparatesMissingHandleFromOutOfReachSocket) {
    const char* dir = std::getenv("OU_GAME_DIR");
    if (!dir || !*dir) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(dir);
    // The measured 970 pickup approach from ProgressionReal.EyeKeySwimAlignmentAndAnimationEvents.
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l1_seafloor", game::loadLaraAnims(bf),
                  game::Spawn{{8711.41f, -912.44f, -2936.05f}, glm::radians(61.215f)});
    w.script().setBigfile(&bf);
    const auto path = std::filesystem::temp_directory_path() / ("ou-eye-" + std::to_string(::getpid()) + ".jsonl");
    const auto sample = [&] {
        {
            app::PuzzleInspect inspector(w, {231, 232}, path);
            w.tick({});
            EXPECT_TRUE(inspector.tick({}, {}));
        }
        auto row = nlohmann::json::parse(std::ifstream(path));
        std::filesystem::remove(path);
        return row;
    };
    for (int i = 0; i < 24; ++i) w.tick({});
    const auto before = sample();
    game::Actions use;
    use.interact = true;
    w.tick(use);
    for (int i = 0; i < 130; ++i) w.tick({});
    ASSERT_EQ(w.heldPortable(), 970);
    const auto after = sample();
    const auto socket = [](const auto& e) { return e.at("uid") == 232 && e.at("kind") == 5; };
    const auto missing = std::find_if(before.at("engagements").begin(), before.at("engagements").end(), socket);
    ASSERT_NE(missing, before.at("engagements").end());
    EXPECT_EQ(missing->at("result"), "missing item");
    EXPECT_EQ(missing->at("required_any").at(0).at("name"), "ms_pt_seafloor_key_a");
    EXPECT_EQ(missing->at("required_any").at(0).at("source"), "unavailable");
    const auto distant = std::find_if(after.at("engagements").begin(), after.at("engagements").end(), socket);
    ASSERT_NE(distant, after.at("engagements").end());
    EXPECT_EQ(distant->at("result"), "outside radius");
    EXPECT_EQ(distant->at("required_any").at(0).at("source"), "held");
    EXPECT_EQ(distant->at("required_any").at(0).at("uid"), 970);
    EXPECT_EQ(after.at("objects").at("231").at("graph").at("accepts").at("insert"), false);
    EXPECT_EQ(after.at("objects").at("232").at("graph").at("accepts").at("insert"), true);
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

// The pole, ring and switch have separate player-input routes. Exercise their original
// object callbacks together: a premature pull must jam but must not consume either catch.
TEST(PuzzleScriptsReal, BhogavatiLiftRequiresBothIndependentCatches) {
    const char* dir = std::getenv("OU_GAME_DIR");
    if (!dir || !*dir) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(dir);
    const auto anims = game::loadLaraAnims(bf);
    using Signals = std::vector<std::pair<int, int>>;
    for (bool poleFirst : {false, true}) {
        SCOPED_TRACE(poleFirst);
        Signals signals;
        game::World world([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l2_puzzleroom", anims);
        auto& script = world.script();
        script.setBigfile(&bf);
        for (int i = 0; i < 30; ++i) world.tick({});
        ASSERT_NE(script.find(2961), nullptr);
        script.onCall = [&](int32_t from, int32_t to, int16_t vt) {
            if (from == 2961 && (to == 2959 || to == 2960 || to == 2973 || to == 2945))
                signals.emplace_back(to, vt);
        };
        const auto freeSide = [&](bool pole) {
            if (pole) script.call(2969, 20, {0}); // pole removed from its hole
            else script.call(2972, 55);           // grapple pulled debris free
            for (int i = 0; i < 90; ++i) world.tick({});
        };
        freeSide(poleFirst);
        ASSERT_TRUE(signals.empty());
        script.call(2961, 20, {0});
        world.tick({});
        ASSERT_EQ(signals, (Signals{{2959, 56}, {2960, 56}, {2973, 55}}));
        EXPECT_FALSE(script.find(2961)->interactionDisabled);
        signals.clear();
        freeSide(!poleFirst);
        ASSERT_TRUE(signals.empty()); // freeing the other side is not a second pull
        script.call(2961, 20, {0});
        world.tick({});
        EXPECT_EQ(signals, (Signals{{2945, 62}, {2959, 55}, {2960, 55}, {2973, 56}}));
        EXPECT_TRUE(script.find(2961)->interactionDisabled);
    }
}

// One gemstone opens one grate at EACH doorway, not both grates near its lotus.
// Start at each pedestal independently so the other gem is always still in place.
TEST(PuzzleScriptsReal, BhogavatiGemOpensOnlyItsCrossCourtPair) {
    const char* dir = std::getenv("OU_GAME_DIR");
    if (!dir || !*dir) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(dir);
    const auto anims = game::loadLaraAnims(bf);
    struct Lotus { int gem, local, opposite; game::Spawn start; };
    for (const auto& lotus : {Lotus{2388, 2387, 2400, {{-27500, 27574, 981}, 3.141593f}},
                              Lotus{2398, 2386, 2401, {{-13429, 27535, 981}, 0}}}) {
        SCOPED_TRACE(lotus.gem);
        game::World world([&](const std::string& n) { return game::loadUnitData(bf, n); },
                          "l2_norsehub", anims, lotus.start);
        world.script().setBigfile(&bf);
        for (int i = 0; i < 60; ++i) world.tick({});
        for (int grate : {2386, 2387, 2400, 2401}) {
            const auto* section = world.uberSectionState(grate, 0);
            ASSERT_NE(section, nullptr) << grate;
            ASSERT_EQ(section->state, 0u) << grate;
        }
        game::Actions press;
        press.interact = true;
        world.tick(press);
        for (int i = 0; i < 65; ++i) world.tick({});
        ASSERT_EQ(world.heldPortable(), lotus.gem);
        for (int i = 0; i < 720; ++i) world.tick({});
        ASSERT_EQ(world.stowedPortables(), std::vector<int32_t>{lotus.gem});
        for (int grate : {2386, 2387, 2400, 2401}) {
            const auto* section = world.uberSectionState(grate, 0);
            ASSERT_NE(section, nullptr) << grate;
            EXPECT_EQ(section->state, grate == lotus.local || grate == lotus.opposite ? 1u : 0u) << grate;
        }
    }
}

// C10-06 subsystem only. Sample joint 0 as the pole descends, not the missing
// player-weight drive. Type 9654 watches [1800,2500] (9) and [800,2500] (4).
TEST(PuzzleScriptsReal, MaproomPoleOpensFlushGateOnlyPastTheLowerEdge) {
    const char* dir = std::getenv("OU_GAME_DIR");
    if (!dir || !*dir) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(dir);
    int openings = 0;
    game::World world([&](const std::string& n) { return game::loadUnitData(bf, n); },
                      "l2_maproom", game::loadLaraAnims(bf));
    auto& script = world.script();
    script.setBigfile(&bf);
    for (int i = 0; i < 180; ++i) world.tick({});
    ASSERT_EQ(world.insertedIn(2665), 2664);
    ASSERT_NE(script.find(2665), nullptr);
    ASSERT_NE(script.find(2664), nullptr);
    ASSERT_TRUE(script.find(2664)->joint);
    ASSERT_NE(world.uberSectionState(2666, 0), nullptr);
    ASSERT_EQ(world.uberSectionState(2666, 0)->state, 0u);
    script.onCall = [&](int32_t from, int32_t to, int16_t vt) {
        if (from == 2664 && to == 2666 && vt == 55) ++openings;
    };
    for (float position : {2000.f, 1800.f, 1799.f, 800.f}) {
        script.setJointPosition(2664, position);
        ASSERT_EQ(openings, 0) << position;
    }
    script.setJointPosition(2664, 799);
    // onCall sees nested script dispatches, not the number of physical gate openings.
    const int callsAtExit = openings;
    ASSERT_GT(callsAtExit, 0);
    EXPECT_EQ(script.find(2665)->engagement, 2);
    script.setJointPosition(2664, 0);
    EXPECT_EQ(openings, callsAtExit); // staying below the threshold is not another exit
    for (int i = 0; i < 180; ++i) world.tick({});
    ASSERT_NE(world.uberSectionState(2666, 0), nullptr);
    EXPECT_NE(world.uberSectionState(2666, 0)->state, 0u);
    EXPECT_TRUE(script.failures().empty());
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
