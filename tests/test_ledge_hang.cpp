// Ledge free hang (ledgeu_*), corner hustles, shimmy variants and the pull-up's root motion against tru.exe's traces (Batch20LedgeHang).
// Real-data tests need OU_GAME_DIR.
#include "game/Game.hpp"
#include "cdc/Cdc.hpp"
#include "collision/Collision.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace ou;
using game::Actions;
using game::State;
using game::vec3;

namespace {
const char* gameDir() { return std::getenv("OU_GAME_DIR"); }

game::World unitWorld(const cdc::BigfileSet& bf, const char* unit, game::Spawn spawn) {
    auto bytes = bf.read(std::string("pc-w\\") + unit + ".drm");
    if (!bytes) throw std::runtime_error(unit);
    return game::World(collision::loadLevelCollision(cdc::parseDrm(std::move(*bytes))), game::loadLaraAnims(bf), spawn);
}

Actions stick(const game::World& w, float x, float y, bool interact = false) {
    Actions a;
    a.interact = interact;
    const float d = w.camera().yaw, c = std::cos(d), sn = std::sin(d);
    a.move = {x * c + y * sn, y * c - x * sn};
    return a;
}

// l4_temple ledge 1155 (a braced hang: a block wall under it; tru.exe's hang there was traced under Wine): jump onto it and settle.
struct TempleHang {
    game::World w;
    const game::PlayerState& s;
    explicit TempleHang(const cdc::BigfileSet& bf) : w(unitWorld(bf, "l4_temple", {{-465.9f, -11850.2f, 1698.6f}, 0})), s(w.player().state()) {
        Actions jump;
        jump.jump = true;
        for (int i = 0; i < 20; ++i) w.tick({});
        for (int i = 0; i < 240 && s.state != State::Hang; ++i) w.tick(i < 6 ? jump : Actions{});
        for (int i = 0; i < 20; ++i) w.tick({});
    }
};

int markupIndex(const game::World& w, int id) {
    const auto& m = w.collision().markup;
    for (size_t i = 0; i < m.size(); ++i)
        if (m[i].id == id) return int(i);
    return -1;
}
} // namespace

// tru.exe under Wine (l3_main_bedroom ledge 973, w2/Batch20LedgeHang mid_left / mid_right; node 33's program): the right shimmy from the idle plays
// ledgeb_right_3 (964) at once and one pass later ledgeb_right (966); the left one the transition ledgeb_idlertol (956) and then ledgeb_right.
TEST(LedgeHangReal, ShimmyEntryClipsFollowNode33) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    for (const int side : {1, -1}) {
        TempleHang h(bf);
        ASSERT_EQ(h.s.state, State::Hang);
        for (int i = 0; i < 60; ++i) h.w.tick({}); // the catch's attach clip is over
        std::vector<std::string> seq;
        for (int i = 0; i < 100; ++i) {
            h.w.tick(stick(h.w, float(side), 0));
            if (seq.empty() || seq.back() != h.s.clip) seq.push_back(h.s.clip);
        }
        const std::vector<std::string> want = side > 0 ? std::vector<std::string>{"ledgeb_right_3", "ledgeb_right"}
                                                       : std::vector<std::string>{"ledgeb_idlertol", "ledgeb_right"};
        ASSERT_GE(seq.size(), 2u) << side;
        EXPECT_EQ(seq[0], want[0]) << side;
        EXPECT_EQ(seq[1], want[1]) << side;
    }
}

// A hustle that follows a hustle is a random entry of [ledgeb_right_hustle, ledgeb_right_hustle2] (node 34, cdc::RandomTarget::PlayRandomEntry 0x448320),
// not the other one: both come up, and the same sequence every run.
TEST(LedgeHangReal, ChainedHustlePicksRandomlyAndRepeats) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    std::vector<std::string> runs[2];
    for (auto& seq : runs) {
        TempleHang h(bf);
        const game::PlayerState base = h.s;
        for (int rep = 0; rep < 12; ++rep) {
            h.w.restore(base, base.yaw, -0.25f);
            h.w.tick({});
            for (int i = 0; i < 30; ++i) h.w.tick(stick(h.w, 1, 0));
            h.w.tick(stick(h.w, 1, 0, true)); // hustle
            while (h.s.clipTime * 30.0 < 10.5 && h.s.clip.starts_with("ledgeb_right_hustle")) h.w.tick(stick(h.w, 1, 0));
            h.w.tick(stick(h.w, 1, 0, true)); // queued: starts again when the clip ends
            const uint32_t serial = h.s.clipSerial;
            for (int i = 0; i < 40 && h.s.clipSerial == serial; ++i) h.w.tick(stick(h.w, 1, 0));
            seq.push_back(h.s.clip);
        }
    }
    EXPECT_EQ(runs[0], runs[1]);
    EXPECT_GT(std::count(runs[0].begin(), runs[0].end(), "ledgeb_right_hustle"), 0);
    EXPECT_GT(std::count(runs[0].begin(), runs[0].end(), "ledgeb_right_hustle2"), 0);
}

// l3_chapel's scaffold loop 1009 has no wall under it: tru.exe's free hang (0x74F480 finds no wall, ledgeu_idle 990, ledgeu_right, no hang jump).
TEST(LedgeHangReal, FreeHangPlaysTheLedgeuSet) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = unitWorld(bf, "l3_chapel", {{4800, 4500, -6700}, 0});
    const auto& s = w.player().state();
    const int ledge = markupIndex(w, 1009);
    ASSERT_GE(ledge, 0);
    bool hung = false;
    for (const float side : {1.0f, -1.0f}) {
        game::PlayerState h;
        h.state = State::Hang, h.ledge = ledge, h.ledgeSeg = 0, h.ledgeSide = side, h.ledgeT = 400, h.clip = "ledgeb_idle";
        w.restore(h, 0, -0.25f);
        w.tick({});
        if (s.state == State::Hang && std::cos(s.yaw) < -0.7f) { hung = true; break; }
    }
    ASSERT_TRUE(hung);
    for (int i = 0; i < 5; ++i) w.tick({});
    EXPECT_EQ(s.clip, "ledgeu_idle");
    for (int i = 0; i < 20; ++i) w.tick(stick(w, 1, 0));
    EXPECT_EQ(s.clip, "ledgeu_right");
    EXPECT_EQ(s.state, State::Shimmy);
    Actions jump = stick(w, 1, 0);
    jump.jump = true;
    w.tick(jump);
    for (int i = 0; i < 10; ++i) w.tick(stick(w, 1, 0));
    EXPECT_TRUE(s.state == State::Hang || s.state == State::Shimmy) << game::stateName(s.state); // no hang jump from a free hang
}

// Wine idle_long (ledge 973, 2600 ticks): the idle plays ledgeB_idleB (4.0 s, request 953) now and then, between passes of ledgeb_idle.
TEST(LedgeHangReal, IdleVariantComesAndGoes) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    TempleHang h(bf);
    ASSERT_EQ(h.s.state, State::Hang);
    int variantTicks = 0, idleTicks = 0;
    for (int i = 0; i < 2600; ++i) {
        h.w.tick({});
        variantTicks += h.s.clip == "ledgeB_idleB", idleTicks += h.s.clip == "ledgeb_idle";
    }
    EXPECT_GT(variantTicks, 200);
    EXPECT_GT(idleTicks, 1000);
}

// tru.exe under Wine (l3_main_bedroom ledge 973, w2/Batch20LedgeHang mid_pullup; node 26): Jump let go in the idle hang plays `ledgeb_jumpuptostand` (request 957, not
// climbup_fast), the root holds 4 ticks, then climbs; she stands 49 ticks after the release, 231 in and 494 up.
TEST(LedgeHangReal, PullUpIsJumpUpToStand) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = unitWorld(bf, "l3_main_bedroom", {{-8484.3f, -4330, 244}, glm::radians(-90.0f)});
    const auto& s = w.player().state();
    Actions jump;
    jump.jump = true;
    for (int i = 0; i < 120 && !(s.state == State::Hang && s.clip == "ledgeb_idle"); ++i) w.tick(i == 5 ? jump : Actions{});
    ASSERT_EQ(s.clip, "ledgeb_idle");
    for (int i = 0; i < 40; ++i) w.tick({});
    const vec3 p0 = s.pos;
    int release = -1, stand = -1;
    for (int i = 0; i < 120; ++i) {
        Actions a;
        a.jump = i < 9; // Wine: Jump down 150 ms
        w.tick(a);
        if (release < 0 && s.state == State::ClimbUp) release = i;
        if (release >= 0 && s.state != State::ClimbUp) { stand = i; break; }
        if (release >= 0 && s.clip != "ledgeb_jumpuptostand") ADD_FAILURE() << s.clip;
    }
    ASSERT_GE(release, 0);
    ASSERT_GT(stand, 0);
    EXPECT_NEAR(stand - release, 49, 4);
    EXPECT_NEAR(glm::length(game::vec2(s.pos - p0)), 231.0f, 10.0f);
}

// A plain shimmy into a convex corner (Wine t1155_corner_left / _right: ledge 1155, 966 -> phase 1 (request 1030) -> phase 2 (1031) -> `ledgeb_right_3` (964)): phase 2 follows phase 1
// at once (no corner idle in between while the stick is held).
TEST(LedgeHangReal, ConvexCornerRunsPhase1ThenPhase2) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    TempleHang h(bf);
    ASSERT_EQ(h.s.state, State::Hang);
    for (int i = 0; i < 60; ++i) h.w.tick({});
    std::vector<std::string> seq;
    for (int i = 0; i < 1200; ++i) {
        h.w.tick(stick(h.w, 1, 0));
        if (seq.empty() || seq.back() != h.s.clip) seq.push_back(h.s.clip);
        if (seq.size() >= 2 && seq[seq.size() - 2] == "ledgeb_convex_right_phase2") break; // the stick is camera-relative: after the turn it no longer points along the ledge
    }
    const auto at = [&](std::string_view c) { return std::find(seq.begin(), seq.end(), c) - seq.begin(); };
    ASSERT_LT(at("ledgeb_convex_right_phase1"), int(seq.size()));
    EXPECT_EQ(seq[size_t(at("ledgeb_convex_right_phase1")) + 1], "ledgeb_convex_right_phase2");
}
