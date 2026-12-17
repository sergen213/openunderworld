// The yacht she can drive (src/game/Boat.cpp, docs/GAMEPLAY.md "Driving the yacht"): l2_cliffclimb's ms_uo_yacht 2566.
#include "game/Game.hpp"
#include "save/Save.hpp"
#include "engine/FrameClock.hpp"
#include "app/game/Autopilot.hpp"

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

// A point of the yacht's model space (-X = bow, +Y = starboard) in the world.
glm::vec3 onYacht(const game::World& w, glm::vec3 model) { return glm::vec3(*w.boatFrame(kYacht) * glm::vec4(model, 1)); }
glm::vec3 inYacht(const game::World& w, glm::vec3 world) { return glm::vec3(glm::inverse(*w.boatFrame(kYacht)) * glm::vec4(world, 1)); }
// The hull's bow, stern, beams and middle, at deck height.
const glm::vec3 kHull[] = {{-3200, 0, 450}, {3100, 0, 450}, {0, -900, 450}, {0, 900, 450}, {0, 0, 450}};

// Level rock in the hull: the first thing under a hull point at deck height is terrain above the waterline. (From deck
// height, not the sky: the bay's rock stacks overhang their feet, and her bow may lie under such a brow.)
bool rockOverHull(const game::World& w) {
    for (const glm::vec3 m : kHull) {
        const glm::vec3 p = onYacht(w, m);
        if (const auto hit = w.collision().groundProbe(p, 650); hit && hit->dynamic < 0 && hit->point.z > -100) {
            std::printf("boat: rock in the hull at %.0f %.0f: world %.0f %.0f %.0f\n", m.x, m.y, hit->point.x, hit->point.y, hit->point.z);
            return true;
        }
    }
    return false;
}

// `plan` by the autopilot until it is done (at most `seconds`); `each(tick, world)` after every tick. False if it failed.
template <class F> bool pilot(game::World& w, const std::string& plan, double seconds, F&& each) {
    auto p = app::Autopilot::parse(plan);
    for (uint64_t i = 0; i < uint64_t(seconds * 60) && !p.done(); ++i) w.tick(p.step(i, w)), each(i, w);
    EXPECT_TRUE(p.done()) << "plan not finished: " << plan;
    EXPECT_FALSE(p.failed()) << p.failure();
    return p.done() && !p.failed();
}
const auto kNothing = [](uint64_t, game::World&) {};
// The same state hash; if not, which parts differ.
bool sameState(const game::World& a, const game::World& b) {
    if (a.stateHash() == b.stateHash()) return true;
    const auto pa = a.stateParts(), pb = b.stateParts();
    for (size_t i = 0; i < std::min(pa.size(), pb.size()); ++i)
        if (pa[i] != pb[i]) ADD_FAILURE() << "part " << i << ": " << pa[i].first << " / " << pb[i].first;
    EXPECT_EQ(pa.size(), pb.size());
    return false;
}
const std::string kToTheWheel = "wait 0.5\npress interact\nwait 1\n";
// Off the saloon wheel she walks aft through the cabin and out onto the aft deck (the yacht's model space).
std::string walkAft(const game::World& w) {
    std::string plan;
    for (const glm::vec3 m : {glm::vec3(1250, -20, 281), glm::vec3(2450, 0, 281)}) {
        const glm::vec3 p = onYacht(w, m);
        plan += "go " + std::to_string(p.x) + " " + std::to_string(p.y) + " 120\n";
    }
    return plan;
}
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

// Throttle, rudder and drag, by input at the saloon wheel: full ahead reaches the top speed and no more, the rudder turns
// her only with way on and towards the stick, she leans into the turn, astern is slower and steers the other way, and
// she stops when the engine idles. Lara sits at the wheel all along; the hull rides the waves as it does at anchor.
TEST(BoatReal, ThrottleRudderAndDrag) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const auto world = cliffclimb(bf, anims, kSaloon);
    game::World& w = *world;
    const auto bowYaw = [&] { const auto f = *w.boatFrame(kYacht); return std::atan2(-f[0].y, -f[0].x); };
    const auto roll = [&] { return glm::degrees(std::asin(std::clamp((*w.boatFrame(kYacht))[1].z, -1.0f, 1.0f))); }; // + = port side down
    float top = 0, astern = 0, yaw0 = 0, yawIdle = 0, yawStarboard = 0, yawPort = 0, yawAstern0 = 0, rollStarboard = 0, rollPort = 0, seat = 0;
    float heaveLo = 1e9f, heaveHi = -1e9f, tilt = 0;
    int n = 0;
    const auto turned = [&](float from) { return std::remainder(bowYaw() - from, 2 * 3.14159265f); };
    // The anchorage lies in the bay's south-west corner, bow to the corner: the rudder alone at rest (1.5 .. 4 s), then
    // full ahead hard to port round to the east (4 .. 12), straight across the bay (.. 16), starboard (.. 19), the
    // engine idle (.. 25), astern with starboard rudder (.. 33).
    sail(w, kTakeWheel + "1.5 right 1\n4 right -1\n4 forward 1\n12 right 0\n16 right 1\n19 right 0\n19 forward 0\n25 forward -1\n25 right 1\n33 forward 0\n33 right 0\n",
         34, [&](uint64_t i, game::World& w) {
        const float v = w.boatSpeed(kYacht);
        if (i == 90) yaw0 = bowYaw();
        if (i == 4 * 60) yawIdle = turned(yaw0);
        if (i == 6 * 60) yawPort = bowYaw();
        if (i > 6 * 60 && i <= 9 * 60) rollPort += roll(), ++n;
        if (i == 9 * 60) yawPort = turned(yawPort), rollPort /= float(n), n = 0;
        if (i > 14 * 60 && i < 16 * 60) top = std::max(top, v);
        if (i == 16 * 60 + 30) yawStarboard = bowYaw();
        if (i > 16 * 60 + 30 && i <= 19 * 60) rollStarboard += roll(), ++n;
        if (i == 19 * 60) yawStarboard = turned(yawStarboard), rollStarboard /= float(n);
        if (i == 25 * 60) EXPECT_LT(std::abs(v), 150) << "engine idle for 6 s: she has all but stopped";
        if (i == 28 * 60) yawAstern0 = bowYaw();
        if (i > 30 * 60 && i < 33 * 60) astern = std::min(astern, v);
        if (i == 33 * 60) yawAstern0 = turned(yawAstern0);
        if (i >= 90) {
            ASSERT_NE(w.helm(), nullptr);
            EXPECT_EQ(w.player().state().state, State::Vehicle);
            seat = std::max(seat, glm::distance(inYacht(w, w.player().state().pos), glm::vec3(-905, 45, 487)));
            const auto f = *w.boatFrame(kYacht);
            heaveLo = std::min(heaveLo, f[3].z), heaveHi = std::max(heaveHi, f[3].z);
            tilt = std::max(tilt, glm::degrees(std::acos(std::clamp(f[2].z, -1.0f, 1.0f))));
        }
    });
    std::printf("boat: top %.0f astern %.0f; turn idle %.3f starboard %.3f port %.3f astern+starboard %.3f rad; roll %.1f / %.1f deg; heave %.0f..%.0f tilt %.1f; seat %.2f\n",
                top, astern, yawIdle, yawStarboard, yawPort, yawAstern0, rollStarboard, rollPort, heaveLo, heaveHi, tilt, seat);
    EXPECT_GT(top, 1800);
    EXPECT_LT(top, 2200);
    EXPECT_LT(astern, -600);
    EXPECT_GT(astern, -1000);
    EXPECT_LT(std::abs(yawIdle), 0.03f) << "no way on, engine idle: the rudder does nothing";
    EXPECT_LT(yawStarboard, -0.6f) << "starboard rudder under way: clockwise seen from above";
    EXPECT_GT(yawPort, 0.6f);
    EXPECT_GT(yawAstern0, 0.15f) << "astern the same rudder turns her the other way";
    EXPECT_LT(rollStarboard, -2.0f) << "she leans into the turn: starboard side down";
    EXPECT_GT(rollPort, 1.0f); // this turn is the one from rest: less way, less lean
    EXPECT_LT(std::max(-rollStarboard, rollPort), 12.0f);
    EXPECT_LT(seat, 1.0f) << "Lara's root stays on the seat point of the hull";
    EXPECT_GT(heaveLo, -500) << "afloat: the origin stays in its band about the volume's top (108)";
    EXPECT_LT(heaveHi, 250);
    EXPECT_LT(tilt, 20);
}

// A whole trip by input: the saloon wheel, full ahead at the bay's rock pillar, held by it; astern, the wheel let go,
// through the cabin onto the aft deck while the hull comes to rest; then a save, and the loaded game goes on bit for bit.
TEST(BoatReal, DriveToTheRockWalkTheDeckSaveAndLoad) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const auto world = cliffclimb(bf, anims, kSaloon);
    game::World& w = *world;
    const glm::vec3 anchorage = (*w.boatFrame(kYacht))[3];
    const glm::vec2 pillar(-24750, -10100);
    float top = 0;
    bool inRock = false;
    ASSERT_TRUE(pilot(w, kToTheWheel + "sail -24750 -10100 600\n", 120, [&](uint64_t, game::World& w) {
        top = std::max(top, w.boatSpeed(kYacht));
        inRock |= rockOverHull(w);
    }));
    const glm::vec3 held = (*w.boatFrame(kYacht))[3];
    std::printf("boat: held at %.0f %.0f, %.0f from the pillar's middle, %.0f from the anchorage, top speed %.0f\n", held.x, held.y,
                glm::distance(glm::vec2(held), pillar), glm::distance(held, anchorage), top);
    EXPECT_GT(top, 1500);
    EXPECT_GT(glm::distance(held, anchorage), 8000);
    EXPECT_GT(glm::distance(glm::vec2(held), pillar), 600) << "the rock stopped her short of the point inside it";
    EXPECT_LT(std::abs(w.boatSpeed(kYacht)), 60);
    EXPECT_FALSE(inRock) << "no hull point inside level rock on the way";
    // astern off the rock, then the wheel is let go under way
    sail(w, "0 forward -1\n4 forward 0\n4 interact 1\n4.1 interact 0\n", 5, [&](uint64_t, game::World& w) { inRock |= rockOverHull(w); });
    EXPECT_GT(glm::distance(glm::vec3((*w.boatFrame(kYacht))[3]), held), 1000) << "she backs away from the rock";
    EXPECT_EQ(w.helm(), nullptr);
    EXPECT_EQ(w.player().state().state, State::Idle);
    EXPECT_LT(glm::distance(inYacht(w, w.player().state().pos), glm::vec3(-200, -20, 281)), 40) << "back at the foot of the helm steps";
    // the deck under her while the hull still coasts: she is carried, never dropped or left behind
    bool fell = false;
    ASSERT_TRUE(pilot(w, walkAft(w), 30, [&](uint64_t, game::World& w) {
        const State st = w.player().state().state;
        fell |= st == State::Fall || w.player().state().water >= 0;
        inRock |= rockOverHull(w);
    }));
    EXPECT_FALSE(fell);
    EXPECT_FALSE(inRock);
    for (int i = 0; i < 6 * 60; ++i) w.tick({});
    const glm::vec3 onDeck = inYacht(w, w.player().state().pos);
    EXPECT_NEAR(onDeck.z, 281, 15) << "on the aft deck";
    EXPECT_GT(onDeck.x, 2000);
    EXPECT_EQ(w.player().state().state, State::Idle);
    EXPECT_LT(glm::length(glm::vec2(w.boatVelocity(kYacht))), 60) << "left alone she lies still";
    EXPECT_FALSE(w.boats().at(kYacht).coast);
    // save, load into a fresh game, and both go on alike
    const auto save = save::parse(save::serialize(save::capture(w)));
    EXPECT_TRUE(save.vehicles.contains("boats"));
    const auto loaded = cliffclimb(bf, anims);
    save::apply(save, *loaded);
    const auto script = game::InputScript::parse("0.5 forward 1\n1.5 forward 0\n2 right 1\n2.5 right 0\n");
    for (uint64_t i = 0; i < 4 * 60; ++i) {
        w.tick(script.at(i)), loaded->tick(script.at(i));
        ASSERT_TRUE(sameState(w, *loaded)) << "tick " << i << " after the load";
    }
    EXPECT_LT(glm::distance(glm::vec3((*loaded->boatFrame(kYacht))[3]), glm::vec3((*w.boatFrame(kYacht))[3])), 0.01f);
}

// The bay as the edge rule sees it, 200 units a cell: where the hull can be (any of 16 headings with all its tested
// points navigable) against the rock standing in the waterline. Returns the cells of hull reach over rock: there only
// the hull's Jolt contacts would stop her (which wedged her at a tilt between the north shore's stacks). `pgm`: the map
// as a picture, north up (40 rock, 90 navigable point, 170 hull reach, 255 hull reach over rock).
int shoreAudit(const game::World& world, const char* pgm) {
    const game::BoatSpec& spec = *game::boatSpec("l2_cliffclimb");
    const game::BoatTuning t;
    constexpr int kW = 220, kH = 170;
    constexpr float kX0 = -50000, kY0 = -31000, kCell = 200;
    std::vector<uint8_t> nav(kW * kH), rock(kW * kH), reach(kW * kH);
    const auto at = [&](int x, int y) { return glm::vec2(kX0 + (float(x) + 0.5f) * kCell, kY0 + (float(y) + 0.5f) * kCell); };
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            nav[size_t(y * kW + x)] = world.boatNavigable(spec, at(x, y));
            const auto g = world.collision().groundProbe(glm::vec3(at(x, y), 600), 700);
            rock[size_t(y * kW + x)] = g && g->dynamic < 0 && g->point.z > 0;
        }
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x)
            for (int h = 0; h < 16; ++h) {
                const float a = float(h) * glm::two_pi<float>() / 16;
                const glm::vec2 bow(std::cos(a), std::sin(a)), side(-bow.y, bow.x), c = at(x, y);
                bool ok = true;
                for (int i = -3; ok && i <= 3; ++i) // as World::boatDrives tests them
                    for (int j = -1; ok && j <= 1; ++j) ok = world.boatNavigable(spec, c + bow * (float(i) / 3 * t.hull.x) + side * (float(j) * t.hull.y));
                if (!ok) continue;
                for (float i = -3500; i <= 3500; i += 100) // the hull itself: 7000 by 2060
                    for (float j = -1030; j <= 1030; j += 103) {
                        const glm::vec2 p = (c + bow * i + side * j - glm::vec2(kX0, kY0)) / kCell;
                        if (p.x >= 0 && p.y >= 0 && int(p.x) < kW && int(p.y) < kH) reach[size_t(int(p.y) * kW + int(p.x))] = 1;
                    }
            }
    std::FILE* f = pgm ? std::fopen(pgm, "wb") : nullptr;
    if (f) std::fprintf(f, "P5\n%d %d\n255\n", kW, kH);
    int over = 0, open = 0;
    for (int y = kH - 1; y >= 0; --y)
        for (int x = 0; x < kW; ++x) {
            const size_t i = size_t(y * kW + x);
            open += reach[i];
            if (reach[i] && rock[i]) ++over, std::printf("boat: hull reach over rock at %.0f %.0f\n", at(x, y).x, at(x, y).y);
            if (f) std::fputc(reach[i] && rock[i] ? 255 : reach[i] ? 170 : nav[i] ? 90 : rock[i] ? 40 : 0, f);
        }
    if (f) std::fclose(f);
    std::printf("boat: %d cells of sea the hull can reach, %d of them over rock\n", open, over);
    EXPECT_GT(open, 20000) << "most of the bay (220 x 170 cells) is hers";
    return over;
}

// Nowhere in the bay does the edge rule let the hull lie over rock that stands in the waterline.
TEST(BoatReal, TheHullReachesNoRock) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto w = cliffclimb(bf, game::loadLaraAnims(bf), kSaloon);
    for (int i = 0; i < 30; ++i) w->tick({});
    EXPECT_EQ(shoreAudit(*w, nullptr), 0);
}

// The edge of the playable sea: driven at the open sea west, south and east, at the north shore and at the coves, the
// yacht stops without a hull point leaving navigable water or entering rock, and she can back away again.
TEST(BoatReal, StopsAtTheEdgeOfThePlayableSea) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::BoatSpec* spec = game::boatSpec("l2_cliffclimb");
    ASSERT_NE(spec, nullptr);
    struct Case { const char* name; float x, y; };
    for (const Case c : {Case{"west", -52000, -16000}, Case{"south", -36000, -32000}, Case{"east", -4000, -24000}, Case{"north shore", -36000, 4000},
                         Case{"north-east", -4000, -8000}, Case{"tunnel mouth", -19500, 4000}}) {
        const auto world = cliffclimb(bf, anims, kSaloon);
        game::World& w = *world;
        float out = 0; // how far a hull point got into water that is not navigable
        bool inRock = false;
        const auto watch = [&](uint64_t, game::World& w) {
            inRock |= rockOverHull(w);
            const glm::vec2 centre(onYacht(w, glm::vec3(0)));
            for (const glm::vec3 m : kHull) {
                const glm::vec2 p(onYacht(w, m));
                float in = 0; // back towards the hull's middle until navigable
                while (in < 2000 && !w.boatNavigable(*spec, p + (centre - p) * (in / std::max(1.0f, glm::distance(centre, p))))) in += 50;
                out = std::max(out, in);
            }
        };
        ASSERT_TRUE(pilot(w, kToTheWheel + "sail " + std::to_string(c.x) + " " + std::to_string(c.y) + " 1500\n", 150, watch)) << c.name;
        const glm::vec3 held = (*w.boatFrame(kYacht))[3];
        std::printf("boat edge %-12s held at %7.0f %7.0f, hull points at most %4.0f out\n", c.name, held.x, held.y, out);
        EXPECT_GT(glm::distance(glm::vec2(held), glm::vec2(c.x, c.y)), 1500) << c.name << ": the target lies outside the playable sea";
        EXPECT_LT(std::abs(w.boatSpeed(kYacht)), 60) << c.name;
        EXPECT_LE(out, 250) << c.name;
        EXPECT_FALSE(inRock) << c.name;
        sail(w, "0 forward -1\n", 6, watch);
        EXPECT_GT(glm::distance(glm::vec3((*w.boatFrame(kYacht))[3]), held), 1500) << c.name << ": she backs away";
        EXPECT_LE(out, 250) << c.name;
    }
}

// tests/replays/yacht_drive.txt twice from the chapter's saloon spot: the same state both times, bit for bit, with the
// yacht far from its anchorage; and at 30 / 60 / 144 Hz drawing the fixed tick gives the same game.
TEST(BoatReal, ReplayRepeatsWithTheYachtMoved) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const auto replay = game::InputScript::load(OU_SOURCE_DIR "/tests/replays/yacht_drive.txt");
    const uint64_t kTicks = 40 * 60;
    auto run = [&](double renderHz) {
        const auto world = cliffclimb(bf, anims, kSaloon);
        const glm::vec3 anchorage = (*world->boatFrame(kYacht))[3];
        engine::FrameClock clock(game::kTickSeconds);
        while (world->ticks() < kTicks)
            for (int n = clock.advance(1.0 / renderHz); n > 0 && world->ticks() < kTicks; --n) world->tick(replay.at(world->ticks()));
        const glm::vec3 at = (*world->boatFrame(kYacht))[3];
        EXPECT_GT(glm::distance(at, anchorage), 8000) << "the replay moved the yacht";
        EXPECT_EQ(world->helm(), nullptr) << "and left the wheel";
        EXPECT_EQ(world->player().state().state, State::Idle);
        EXPECT_NEAR(inYacht(*world, world->player().state().pos).z, 281, 15) << "on its deck";
        return std::tuple(world->stateHash(), at, world->player().state().pos);
    };
    const auto a = run(60), b = run(60);
    EXPECT_EQ(a, b);
    EXPECT_EQ(a, run(30));
    EXPECT_EQ(a, run(144));
}

// At a wheel the camera is outside, behind the yacht, at its full distance (the camera on foot collapses against the
// cabin walls at the saloon's); it turns with the hull and swings back astern; taking and leaving the wheel it moves
// without a jump (leaving it: the helm camera flies to BoatHelm::footEye / footLook, where the camera on foot starts).
TEST(BoatReal, HelmCameraOrbitsTheYachtFromOutside) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    for (const bool upper : {false, true}) {
    SCOPED_TRACE(upper ? "flybridge" : "saloon");
    const game::Spawn& spawn = upper ? kFlybridge : kSaloon;
    const auto world = cliffclimb(bf, anims, spawn);
    game::World& w = *world;
    const game::BoatTuning t;
    glm::vec3 last = w.camera().position;
    float step = 0, leaving = 0, nearest = 1e9f;
    const auto astern = [&] { // the camera's bearing off the stern, seen from the pivot
        const glm::vec3 c = inYacht(w, w.camera().position) - t.camPivot;
        return std::abs(std::atan2(c.y, c.x));
    };
    //                    hold the wheel   full ahead, hard to port     straight       leave the wheel
    sail(w, kTakeWheel + "3 forward 1\n3 right -1\n8 right 0\n13 forward 0\n13 interact 1\n13.1 interact 0\n", 16, [&](uint64_t i, game::World& w) {
        const glm::vec3 c = w.camera().position;
        if (i > 31) step = std::max(step, glm::distance(c, last)); // from the tick after the press on
        if (i >= 13 * 60) leaving = std::max(leaving, glm::distance(c, last));
        last = c;
        if (i < 2 * 60 || i >= 13 * 60) return;
        const glm::vec3 m = inYacht(w, c);
        const float d = glm::distance(m, t.camPivot);
        nearest = std::min(nearest, d);
        EXPECT_TRUE(std::abs(m.y) > 1100 || std::abs(m.x) > 3600 || m.z > 2000) << "outside the hull, tick " << i;
        EXPECT_GT(c.z, 200) << "over the water";
        EXPECT_LT(glm::distance(inYacht(w, w.camera().target), t.camPivot), 1.0f);
        if (i == 8 * 60) EXPECT_GT(astern(), 0.05f) << "in the turn the hull leads the camera";
        if (i == 13 * 60 - 1) EXPECT_LT(astern(), 0.15f) << "sailing straight it is behind the stern again";
    });
    std::printf("boat camera (%s): nearest %.0f, largest step %.0f units a tick, leaving the wheel %.0f\n", upper ? "flybridge" : "saloon", nearest, step, leaving);
    EXPECT_GT(nearest, t.camDistance - 5) << "open sea: nothing shortens the boom, the yacht itself least of all";
    EXPECT_LT(step, 600) << "no jump taking or leaving the wheel: the 6800 of the boom in half a second, eased";
    EXPECT_EQ(w.helm(), nullptr);
    EXPECT_LT(glm::distance(w.camera().position, w.player().state().pos), 4200) << "the camera on foot again";
    }
}

// A save in the middle of a turn at speed, Lara at the wheel: the loaded game goes on bit for bit.
TEST(BoatReal, SaveRestoreMidDrive) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const auto script = game::InputScript::parse(kTakeWheel + "1.5 forward 1\n5 right 1\n9 right -0.5\n11 forward -1\n");
    const auto a = cliffclimb(bf, anims, kSaloon);
    uint64_t i = 0;
    for (; i < 7 * 60; ++i) a->tick(script.at(i));
    ASSERT_NE(a->helm(), nullptr);
    EXPECT_GT(a->boatSpeed(kYacht), 1200);
    const auto save = save::parse(save::serialize(save::capture(*a)));
    EXPECT_EQ(save.vehicles.at("riding"), kYacht) << "builds without the feature refuse a save taken at the wheel";
    const auto b = cliffclimb(bf, anims);
    save::apply(save, *b);
    ASSERT_NE(b->helm(), nullptr);
    EXPECT_EQ(b->player().state().state, State::Vehicle);
    for (; i < 13 * 60; ++i) {
        a->tick(script.at(i)), b->tick(script.at(i));
        ASSERT_TRUE(sameState(*a, *b)) << "tick " << i;
    }
}

// A death without the chapter cinematic returns to the anchored yacht. Walking across dormant marker 3835
// must not change that; a live save, unlike the checkpoint, does preserve the moved deck and its passenger.
TEST(BoatReal, OldSavesAndTheDeckCheckpoint) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const auto fresh = cliffclimb(bf, anims, kSaloon);
    for (int i = 0; i < 60; ++i) fresh->tick({});
    const auto before = save::parse(save::serialize(save::capture(*fresh)));
    EXPECT_FALSE(before.vehicles.contains("boats"));
    EXPECT_EQ(before.vehicles.at("riding"), 0);
    const glm::vec3 anchorage = (*fresh->boatFrame(kYacht))[3];

    const auto world = cliffclimb(bf, anims, kSaloon);
    game::World& w = *world;
    for (int i = 0; i < 60; ++i) w.tick({});
    const uint32_t volume = 3916; // the cabin's sound volume rides a driven yacht
    const glm::vec3 volumeAt = w.script().find(volume)->pos;
    sail(w, kTakeWheel + "1.5 forward 1\n9 forward 0\n9 interact 1\n9.1 interact 0\n", 14, kNothing);
    const glm::vec3 moved = (*w.boatFrame(kYacht))[3];
    ASSERT_GT(glm::distance(moved, anchorage), 8000);
    {
        const auto* v = w.script().find(volume);
        const glm::vec3 now = glm::vec3(glm::translate(glm::mat4(1), v->pos) * glm::mat4(glm::mat3(1)) * v->body[3]) + (v->pos - volumeAt);
        (void)now;
        EXPECT_GT(glm::length(glm::vec3(v->body[3])), 8000) << "the cabin sound volume went with the hull";
    }
    // a death before any checkpoint: the level start's save, the yacht at anchor, the wheel never taken
    w.respawn();
    for (int i = 0; i < 120; ++i) w.tick({});
    EXPECT_TRUE(w.boats().empty());
    EXPECT_LT(glm::distance(glm::vec2((*w.boatFrame(kYacht))[3]), glm::vec2(anchorage)), 30);
    EXPECT_EQ(w.player().state().state, State::Idle);
    EXPECT_NEAR(inYacht(w, w.player().state().pos).z, 281, 15);

    // From the aft deck through the cabin to the wheel, drive again, then walk over the moved marker.
    {
        std::string plan;
        for (const glm::vec3 m : {glm::vec3(2450, 0, 281), glm::vec3(1250, -20, 281), glm::vec3(-170, -20, 281)}) {
            const glm::vec3 p = onYacht(w, m);
            plan += "go " + std::to_string(p.x) + " " + std::to_string(p.y) + " 100\n";
        }
        ASSERT_TRUE(pilot(w, plan + "press interact\nwait 1\n", 40, kNothing));
        ASSERT_NE(w.helm(), nullptr) << "at the saloon wheel again";
    }
    sail(w, "0 forward 1\n8 forward 0\n8 interact 1\n8.1 interact 0\n", 13, kNothing);
    ASSERT_GT(glm::distance(glm::vec3((*w.boatFrame(kYacht))[3]), anchorage), 8000);
    ASSERT_TRUE(w.script().unintroduced(3835));
    EXPECT_FALSE(w.checkpoint());
    const glm::vec3 marker = onYacht(w, {2543, -23, 281});
    ASSERT_TRUE(pilot(w, walkAft(w) + "go " + std::to_string(marker.x) + " " + std::to_string(marker.y) + " 40 walk\n", 30, kNothing));
    for (int i = 0; i < 30; ++i) w.tick({});
    const glm::vec3 savedDeckPos = inYacht(w, w.player().state().pos);
    ASSERT_LT(glm::distance(glm::vec2(savedDeckPos), glm::vec2(2543, -23)), 120);
    EXPECT_TRUE(w.script().unintroduced(3835));
    EXPECT_FALSE(w.checkpoint());
    const glm::vec3 yachtThen = (*w.boatFrame(kYacht))[3];
    const auto onDeck = save::parse(save::serialize(save::capture(w)));
    { // off the stern into the sea (a world heading: the stick alone goes where the camera looks)
        const glm::vec3 stern = (*w.boatFrame(kYacht))[0];
        // Running off the stern can leave her holding the platform. Let go before testing respawn.
        ASSERT_TRUE(pilot(w, "run " + std::to_string(glm::degrees(std::atan2(stern.y, stern.x))) +
                                 " 4\nhold drop 0.2\nwait 3\n", 10, kNothing));
    }
    EXPECT_GE(w.player().state().water, 0);
    w.respawn();
    for (int i = 0; i < 120; ++i) w.tick({});
    EXPECT_TRUE(w.boats().empty());
    EXPECT_LT(glm::distance(glm::vec2((*w.boatFrame(kYacht))[3]), glm::vec2(anchorage)), 30);
    save::apply(onDeck, w);
    for (int i = 0; i < 120; ++i) w.tick({});
    EXPECT_FALSE(w.checkpoint());
    EXPECT_LT(glm::distance(glm::vec2((*w.boatFrame(kYacht))[3]), glm::vec2(yachtThen)), 60);
    const glm::vec3 born = inYacht(w, w.player().state().pos);
    EXPECT_LT(glm::distance(glm::vec2(born), glm::vec2(savedDeckPos)), 30);
    EXPECT_NEAR(born.z, 281, 15);
    EXPECT_EQ(w.player().state().state, State::Idle);

    // the save from before the first drive, loaded over the driven game
    save::apply(before, w);
    EXPECT_TRUE(w.boats().empty());
    EXPECT_EQ(w.helm(), nullptr);
    for (int i = 0; i < 60; ++i) w.tick({});
    EXPECT_LT(glm::distance(glm::vec2((*w.boatFrame(kYacht))[3]), glm::vec2(anchorage)), 30);
}

// After a drive she leaves the wheel, walks aft, goes over the stern (hang, let go), dives, comes up astern and swims
// straight at the stern platform's ledge, which lifts her aboard: the deck is under her feet at its own height in the yacht's
// space, and the yacht did not go anywhere meanwhile.
TEST(BoatReal, DivesAndBoardsAgainAfterADrive) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    auto w = cliffclimb(bf, anims, kSaloon);
    ASSERT_TRUE(pilot(*w, kToTheWheel + "sail -30000 -22000 1500\nwait 5\npress interact\nwait 1.5\n", 60, kNothing));
    EXPECT_GT(glm::distance(onYacht(*w, glm::vec3(0)), glm::vec3(-36434, -16567, -162)), 5000.0f);
    // On the moving (coasting, heaving) deck she stays at deck height in the yacht's space, tick by tick.
    float lo = 1e9f, hi = -1e9f;
    ASSERT_TRUE(pilot(*w, "aboard 1250 -20 100\naboard 2450 0 100\nwait 1\n", 30, [&](uint64_t, game::World& w) {
        const glm::vec3 m = inYacht(w, w.player().state().pos);
        if (m.x > 1500) lo = std::min(lo, m.z), hi = std::max(hi, m.z);
    }));
    const glm::vec3 left = onYacht(*w, glm::vec3(0)); // braked to a stop by now
    EXPECT_GT(lo, 281 - 12.0f) << "she sank into the aft deck";
    EXPECT_LT(hi, 281 + 12.0f) << "she floated above the aft deck";
    ASSERT_TRUE(pilot(*w, "aboard 3050 0 120\naboard 3700 0 200\n", 30, kNothing));
    EXPECT_EQ(w->player().state().state, game::State::Hang) << "over the stern she hangs from the platform's ledge";
    ASSERT_TRUE(pilot(*w, "hold drop 0.2\nwait 3\nhold drop 2\nwait 1\n", 30, kNothing));
    EXPECT_EQ(w->player().state().state, game::State::SwimUnder);
    ASSERT_TRUE(pilot(*w, "hold jump 3\nwait 1\naboard 5200 0 300\naboard 2450 0 150\nwait 2\n", 90, kNothing));
    const glm::vec3 m = inYacht(*w, w->player().state().pos);
    EXPECT_EQ(w->player().state().state, game::State::Idle);
    EXPECT_NEAR(m.z, 281, 12) << "on the aft deck again";
    EXPECT_NEAR(m.x, 2450, 200);
    EXPECT_LT(glm::distance(glm::vec2(onYacht(*w, glm::vec3(0))), glm::vec2(left)), 400.0f) << "the yacht stayed where she left it";
}

TEST(BoatReal, Trace) {
    if (!gameDir() || !trace()) GTEST_SKIP() << "OU_GAME_DIR / OU_BOAT_TRACE not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    if (const char* path = std::getenv("OU_BOAT_MAP")) { // the shore audit's map as a PGM
        const auto world = cliffclimb(bf, anims, kSaloon);
        for (int i = 0; i < 30; ++i) world->tick({});
        shoreAudit(*world, path);
        return;
    }
    if (const char* targets = std::getenv("OU_BOAT_SURVEY")) { // "x,y;x,y;...": from the anchorage towards each, until held
        std::string list = targets;
        for (size_t at = 0; at < list.size();) {
            const size_t end = std::min(list.find(';', at), list.size());
            std::string xy = list.substr(at, end - at);
            at = end + 1;
            xy[xy.find(',')] = ' ';
            const auto world = cliffclimb(bf, anims, kSaloon);
            auto pilot = app::Autopilot::parse("wait 0.5\npress interact\nwait 1\nsail " + xy + " 1500\n");
            uint64_t i = 0;
            for (; i < 200 * 60 && !pilot.done(); ++i) world->tick(pilot.step(i, *world));
            const auto f = *world->boatFrame(kYacht);
            std::printf("SURVEY to %s: tick %llu yacht %.0f %.0f bow %.1f deg%s\n", xy.c_str(), (unsigned long long)i, f[3].x, f[3].y,
                        glm::degrees(std::atan2(-f[0].y, -f[0].x)), pilot.failed() ? (" FAILED " + pilot.failure()).c_str() : "");
        }
        return;
    }
    const auto world = cliffclimb(bf, anims, kSaloon);
    const char* in = std::getenv("OU_BOAT_INPUT");
    std::string input = in ? in : "1.5 forward 1\n";
    for (auto& c : input) if (c == ';') c = '\n';
    sail(*world, kTakeWheel + input, std::atof(std::getenv("OU_BOAT_SECONDS") ? std::getenv("OU_BOAT_SECONDS") : "30"), [](uint64_t, game::World&) {});
}
