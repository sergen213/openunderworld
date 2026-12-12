// The yacht she can drive (src/game/Boat.cpp, docs/GAMEPLAY.md "Driving the yacht"): l2_cliffclimb's ms_uo_yacht 2566.
#include "game/Game.hpp"
#include "save/Save.hpp"
#include "engine/FrameClock.hpp"

#include "cdc/Cdc.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <tuple>

using namespace ou;
using game::State;

namespace {
const char* gameDir() { return std::getenv("OU_GAME_DIR"); }
constexpr int32_t kYacht = 2566;
constexpr float kRad = 3.14159265f / 180.0f;

game::UnitLoader loader(const cdc::BigfileSet& bf) {
    return [&bf](const std::string& name) { return game::loadUnitData(bf, name); };
}
// Lara in the anchored yacht's saloon at the foot of the helm steps, facing the bow (the saloon wheel's mount spot).
const game::Spawn kSaloon{{-36562, -16722, 140}, -135.2f * kRad};
// ... and on its flybridge beside the bench (the upper wheel's).
const game::Spawn kFlybridge{{-36178, -16215, 990}, -135.2f * kRad};

bool trace() { return std::getenv("OU_BOAT_TRACE") != nullptr; }

// Chapter 2's first unit with its scripts (the yacht is a scripted object), Lara at `spawn`, else at the chapter's start.
std::unique_ptr<game::World> cliffclimb(const cdc::BigfileSet& bf, const game::AnimLibrary& anims, std::optional<game::Spawn> spawn = std::nullopt) {
    auto w = std::make_unique<game::World>(loader(bf), "l2_cliffclimb", anims);
    w->script().setBigfile(&bf);
    w->enemies().setBigfile(&bf);
    w->enterUnit("l2_cliffclimb", spawn);
    return w;
}

// `input` (an input script, times from 0) for `seconds` in a fresh Chapter 2 world from `spawn`; `each(tick, world)`.
template <class F> void sail(game::World& w, const std::string& input, double seconds, F&& each) {
    const auto script = game::InputScript::parse(input);
    for (uint64_t i = 0; i < uint64_t(seconds * 60); ++i) {
        w.tick(script.at(i));
        if (trace() && i % 30 == 0) {
            const auto f = w.boatFrame(kYacht).value_or(glm::mat4(1));
            const auto& s = w.player().state();
            const game::Boat* b = w.helm();
            std::printf("t %5.1f %-8s thr %5.2f rud %5.2f v %6.0f yacht %.0f %.0f %.0f bow %6.3f roll %6.3f lara %.0f %.0f %.0f %s\n", double(i) / 60,
                        b ? std::string(game::bikePhaseName(b->phase)).c_str() : "-", b ? b->throttle : 0, b ? b->rudder : 0, w.boatSpeed(kYacht),
                        f[3].x, f[3].y, f[3].z, std::atan2(-f[0].y, -f[0].x), std::asin(std::clamp(f[1].z, -1.0f, 1.0f)), s.pos.x, s.pos.y, s.pos.z,
                        std::string(game::stateName(s.state)).c_str());
        }
        each(i, w);
    }
}
const std::string kTakeWheel = "0.5 interact 1\n0.6 interact 0\n";
} // namespace

// Interact at the foot of the saloon's helm steps seats her at the wheel; Interact again stands her back there.
// Nothing happens from the aft deck, and a yacht whose wheel was never taken has no record.
TEST(BoatReal, TakesAndLeavesTheWheel) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    {
        const auto world = cliffclimb(bf, anims); // the chapter's own start, on the aft deck
        game::World& w = *world;
        sail(w, "1 interact 1\n1.1 interact 0\n", 3, [](uint64_t, game::World&) {});
        EXPECT_EQ(w.helm(), nullptr);
        EXPECT_TRUE(w.boats().empty());
        EXPECT_FALSE(w.serializeVehicles().contains("boats"));
    }
    for (const auto& [spawn, helm] : {std::pair{kSaloon, 0}, std::pair{kFlybridge, 1}}) {
        const auto world = cliffclimb(bf, anims, spawn);
        game::World& w = *world;
        bool sat = false;
        sail(w, kTakeWheel + "4 interact 1\n4.1 interact 0\n", 6, [&](uint64_t i, game::World& w) {
            if (i == 20) EXPECT_EQ(w.prompt().uid, kYacht) << "the interaction icon at the wheel";
            if (i != 180) return;
            ASSERT_NE(w.helm(), nullptr);
            sat = w.helm()->phase == game::BikePhase::Ride && w.helm()->helm == helm && w.player().state().state == State::Vehicle;
            EXPECT_EQ(w.prompt().uid, 0);
        });
        EXPECT_TRUE(sat) << "helm " << helm;
        EXPECT_EQ(w.helm(), nullptr);
        EXPECT_EQ(w.player().state().state, State::Idle);
        ASSERT_TRUE(w.boatMountSpot(kYacht, size_t(helm)));
        EXPECT_LT(glm::distance(w.player().state().pos, *w.boatMountSpot(kYacht, size_t(helm))), 60) << "helm " << helm;
    }
}

TEST(BoatReal, Trace) {
    if (!gameDir() || !trace()) GTEST_SKIP() << "OU_GAME_DIR / OU_BOAT_TRACE not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const auto world = cliffclimb(bf, anims, kSaloon);
    const char* in = std::getenv("OU_BOAT_INPUT");
    std::string input = in ? in : "1.5 forward 1\n";
    for (auto& c : input) if (c == ';') c = '\n';
    sail(*world, kTakeWheel + input, std::atof(std::getenv("OU_BOAT_SECONDS") ? std::getenv("OU_BOAT_SECONDS") : "30"), [](uint64_t, game::World&) {});
}
