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

// ch01_hall_molding_back_jump's pit. Wine ledge19/hustle_inside (same braced requests):
// 967 advances 29.09 during its first three frames and 384.6 in total, including key zero.
TEST(LedgeHangReal, HallHustleMovesThroughTheBlendAndChains) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = unitWorld(bf, "l3_bedroom_hall", {{-6050, -10760, 1745}, glm::radians(65.0f)});
    const auto& s = w.player().state();
    for (int t = 0; t < 180; ++t) {
        Actions a;
        a.move.y = t < 18 ? 1.0f : 0.0f;
        a.jump = t >= 3 && t < 18;
        w.tick(a);
    }
    ASSERT_EQ(s.ledge, markupIndex(w, 965));
    ASSERT_EQ(s.clip, "ledgeb_idle");
    const auto idle = s;
    // Wine shimmy_stop: S459 on the first stick tick, S432 the next, S445 on release.
    for (int t = 0; t < 40; ++t) w.tick(stick(w, -1, 0));
    EXPECT_NEAR(s.pos.y - idle.pos.y, 147.52f, 0.3f);
    const float stop = s.pos.y;
    w.tick({});
    EXPECT_EQ(s.clip, "ledgeb_idle");
    EXPECT_FLOAT_EQ(s.pos.y, stop);
    w.restore(idle, idle.yaw, -0.25f);
    for (int t = 0; t < 6; ++t) w.tick(stick(w, -1, 0));
    ASSERT_EQ(s.clip, "ledgeb_idlertol");
    const float start = s.pos.y;
    for (int t = 0; t < 35; ++t) {
        w.tick(stick(w, -1, 0, t == 0 || t == 22));
        ASSERT_EQ(s.clip, "ledgeb_right_hustle2");
        if (t < 6) {
            EXPECT_NEAR(s.pos.y - start, (t + 1) * 4.85f, 0.2f);
        }
    }
    const auto first = s.clipSerial;
    w.tick(stick(w, -1, 0));
    EXPECT_NEAR(s.pos.y - start, 384.6f, 0.3f);
    ASSERT_NE(s.clipSerial, first);
    ASSERT_TRUE(s.clip == "ledgeb_right_hustle" || s.clip == "ledgeb_right_hustle2");
    EXPECT_DOUBLE_EQ(s.clipTime, 0.0);
    const float next = s.pos.y;
    w.tick(stick(w, -1, 0));
    EXPECT_NEAR(s.pos.y - next, s.clip == "ledgeb_right_hustle" ? 7.82f : 4.85f, 0.1f);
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

// The first Mexico temple: the shelf after the pillar leap (1457), then the twist to 1460.
TEST(LedgeHangReal, TempleShelfPullAndTwistFollowTheRoot) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = unitWorld(bf, "l4_trailstart", {{64120, -40795, 5707}, 0});
    game::PlayerState h;
    h.state = State::Hang;
    h.ledge = markupIndex(w, 1457);
    ASSERT_GE(h.ledge, 0);
    h.ledgeSide = -1;
    h.ledgeT = 532.094f;
    h.clip = "ledgeb_idle";
    w.restore(h, 0, -0.25f);
    const auto& s = w.player().state();
    for (int i = 0; i < 20; ++i) w.tick({});
    ASSERT_EQ(s.clip, "ledgeb_idle");
    const auto start = s.pos;
    const float heading = s.yaw;
    Actions jump;
    jump.jump = true;
    w.tick(jump);
    ASSERT_EQ(s.state, State::WallHug);
    EXPECT_EQ(s.clip, "Wall_Hug_Ledge_Braced_Pullup");
    for (int i = 0; i < 30; ++i) w.tick({});
    // At frame 15 (zero-based key 14), 1398 is at shelf height and turning clockwise.
    EXPECT_NEAR(s.pos.z - start.z, 494.46f, 5);
    EXPECT_NEAR(std::sin(s.yaw - heading), std::sin(-1.157f), 0.04f);
    for (int i = 30; i < 88; ++i) w.tick({});
    ASSERT_EQ(s.clip, "Wall_Hug_Idle");
    w.tick(jump);
    ASSERT_EQ(s.clip, "Wall_hug_Jump_Up_Twist");
    const float shelfYaw = s.yaw;
    for (int i = 0; i < 20 && s.flight <= 0; ++i) w.tick({});
    ASSERT_GT(s.flight, 0);
    EXPECT_NEAR(std::cos(s.yaw - shelfYaw), std::cos(glm::radians(150.0f)), 0.03f);
    for (int i = 0; i < 60 && s.state == State::HangJump; ++i) {
        const float previous = s.yaw;
        w.tick({});
        EXPECT_GT(std::cos(s.yaw - previous), 0.999f) << "flight or catch tick " << i;
    }
    ASSERT_EQ(s.state, State::Hang);
    EXPECT_EQ(s.ledge, markupIndex(w, 1460));
}

// l3_chapel's scaffold loop 1009 has no wall under it: tru.exe's free hang (0x74F480 Ledge_ProbeBraceWall finds no wall, ledgeu_idle 990, ledgeu_right, no hang jump).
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
    // ch_hang_right_hold (Wine): S434 -> S446/958 -> S447, without moving the grip.
    const vec3 grip = s.pos;
    const auto up = [&] { return stick(w, -std::sin(s.yaw), std::cos(s.yaw)); };
    w.tick(up());
    ASSERT_EQ(s.clip, "ledgeu_climbup_antic");
    int held = 1;
    while (s.clip == "ledgeu_climbup_antic" && held < 150) w.tick(up()), ++held;
    EXPECT_EQ(held - 1, 135);
    ASSERT_EQ(s.clip, "ledgeu_climbup_to_idle");
    for (int i = 1; i < 26; ++i) w.tick(up());
    EXPECT_EQ(s.clip, "ledgeu_climbup_to_idle");
    w.tick(up());
    EXPECT_EQ(s.clip, "ledgeu_idle");
    EXPECT_LT(glm::distance(s.pos, grip), 0.1f);
    w.tick(up());
    ASSERT_EQ(s.clip, "ledgeu_climbup_antic");
    w.tick({});
    EXPECT_EQ(s.clip, "ledgeu_climbup_to_idle");
    for (int i = 0; i < 30; ++i) w.tick({});
    for (int i = 0; i < 20; ++i) w.tick(stick(w, 1, 0));
    ASSERT_EQ(s.clip, "ledgeu_right");
    // S458 takes a tick. Node 33 from idle 990 uses 984 (start 5, blend 5).
    EXPECT_NEAR(s.clipTime * 30, 9.5, 1e-4);
    const vec3 stop = s.pos;
    w.tick({});
    EXPECT_EQ(s.clip, "ledgeu_rightend");
    for (int i = 0; i < 56; ++i) w.tick({});
    EXPECT_EQ(s.clip, "ledgeu_idle");
    EXPECT_LT(glm::distance(s.pos, stop), 0.1f);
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
    const auto hang = s;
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

    // hang_jump_up: T244 gives control back at the critical end (tick 34), not T274 (49).
    w.restore(hang, hang.yaw, -0.25f);
    const auto up = [&] { return stick(w, -std::sin(s.yaw), std::cos(s.yaw)); };
    for (int i = 0; i < 50; ++i) w.tick(up());
    auto upJump = up();
    upJump.jump = true;
    w.tick(upJump);
    ASSERT_EQ(s.clip, "ledgeb_jumpuptostand");
    int ticks = 0;
    while (s.state == State::ClimbUp && ticks < 60) {
        w.tick(up());
        ++ticks;
        if (ticks == 16) {
            EXPECT_NEAR(s.pos.z - p0.z, 373.34f, 5);
        }
    }
    EXPECT_EQ(s.state, State::Idle);
    EXPECT_EQ(ticks, 34);
    EXPECT_NEAR(s.pos.z - p0.z, 494, 4);
    EXPECT_NEAR(glm::length(game::vec2(s.pos - p0)), 179, 10);

    // mid_flair: 1003 blends from key zero; its fifth key is already 133 units up.
    w.restore(hang, hang.yaw, -0.25f);
    for (int i = 0; i < 45 && s.state == State::Hang; ++i) w.tick(jump);
    ASSERT_EQ(s.clip, "ledgeb_climbupflair");
    EXPECT_NEAR(s.pos.z, p0.z, 5);
    ticks = 0;
    while (s.state == State::ClimbUp && ticks < 160) w.tick(jump), ++ticks;
    EXPECT_EQ(ticks, 147);
    EXPECT_NEAR(s.pos.z - p0.z, 494, 4);
}

// Wine b20_sprint_jump (436): phase 2 (1031) hands off to 985 at frame -4.
// Exercise that turn on the open scaffold 1009; h759_walk_sweep_birth (685..733)
// clocks a full free loop at 48 ticks, moving 161.07 units.
TEST(LedgeHangReal, ChapelCornerResumesTheFreeShimmy) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = unitWorld(bf, "l3_chapel", {{4707, 5137, -6654}, 0});
    game::PlayerState h;
    h.state = State::Hang;
    h.ledge = markupIndex(w, 1009);
    ASSERT_GE(h.ledge, 0);
    h.ledgeSeg = 1;
    h.ledgeT = 40;
    h.ledgeSide = -1;
    h.clip = "ledgeb_idle";
    w.restore(h, 0, -0.25f);
    w.tick({});
    const auto& s = w.player().state();
    auto left = [&] { w.tick(stick(w, -std::cos(s.yaw), -std::sin(s.yaw))); };
    for (int t = 0; t < 100 && s.clip != "ledgeb_convex_right_phase2"; ++t) left();
    ASSERT_EQ(s.clip, "ledgeb_convex_right_phase2");
    for (int t = 0; t < 60 && s.state != State::Shimmy; ++t) left();
    ASSERT_EQ(s.ledgeSeg, 0);
    ASSERT_EQ(s.clip, "ledgeu_right");
    EXPECT_NEAR(s.clipTime * 30, -4, 1e-4);
    const float grip = s.ledgeT;
    for (int t = 0; t < 56; ++t) left();
    EXPECT_NEAR(grip - s.ledgeT, 161.07f, 0.1f);
    // Sample inside each movement burst, not the long rest between strokes.
    for (int t = 0; t < 12; ++t) left();
    EXPECT_NEAR(grip - s.ledgeT, 181.21f, 0.1f);
    for (int t = 0; t < 48; ++t) left();
    EXPECT_NEAR(grip - s.ledgeT, 342.28f, 0.2f);
}

// Wine b20_sprint_jump: at tick 404 the root is 161.62 from the joint, not
// the 212 of the idle hand pose. The outgoing 1031 selects 985 at tick 436.
TEST(LedgeHangReal, ChapelConvexTurnClearsTheNarrowPost) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = unitWorld(bf, "l3_chapel", {{4882, 4094, -5867}, 0});
    game::PlayerState h;
    h.state = State::Hang;
    h.ledge = markupIndex(w, 1076);
    ASSERT_GE(h.ledge, 0);
    h.ledgeSeg = 7;
    h.ledgeT = 40;
    h.ledgeSide = -1;
    h.clip = "ledgeb_idle";
    w.restore(h, 0, -0.25f);
    w.tick({});
    const auto& s = w.player().state();
    auto left = [&] { w.tick(stick(w, -std::cos(s.yaw), -std::sin(s.yaw))); };
    for (int t = 0; t < 100 && s.clip != "ledgeb_convex_right_phase2"; ++t) left();
    ASSERT_EQ(s.clip, "ledgeb_convex_right_phase2");
    const auto joint = w.collision().markup[size_t(h.ledge)].points[7];
    EXPECT_NEAR(std::hypot(s.pos.x - joint.x, s.pos.y - joint.y), 161.62f, 1);
    EXPECT_NEAR(joint.z - s.pos.z, 493.83f, 1);
    for (int t = 0; t < 60 && s.state != State::Shimmy; ++t) left();
    ASSERT_EQ(s.ledgeSeg, 6);
    EXPECT_TRUE(w.player().hangFree());
    EXPECT_EQ(s.clip, "ledgeu_right");
    EXPECT_NEAR(s.clipTime * 30, -4, 1e-4);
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

// Survey (OU_LEDGE_SURVEY=file): every ledge segment of every unit, probed from both sides at its midpoint like Player::hangFreeAt does, with the original's reach 20 and ours 150:
// the ledges (unit id) that are free by 20 but braced by 150. Not a regression test.
TEST(LedgeHangReal, SurveyReach) {
    const char* out = std::getenv("OU_LEDGE_SURVEY");
    if (!gameDir() || !out) GTEST_SKIP() << "OU_GAME_DIR and OU_LEDGE_SURVEY not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const auto list = bf.read("\\tr8\\pc-w\\unitlist.txt");
    ASSERT_TRUE(list);
    const std::string text(list->begin(), list->end());
    std::FILE* f = std::fopen(out, "w");
    for (size_t pos = text.find('\n') + 1; pos < text.size();) {
        const size_t nl = std::min(text.find('\n', pos), text.size());
        std::string line = text.substr(pos, nl - pos);
        pos = nl + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty()) continue;
        const std::string name = line.substr(line.rfind('\\') + 1);
        auto bytes = bf.read("pc-w\\" + name + ".drm");
        if (!bytes) continue;
        const auto col = collision::loadLevelCollision(cdc::parseDrm(std::move(*bytes)));
        int ledges = 0, segs = 0, free20 = 0, free150 = 0;
        std::string changed;
        for (const auto& m : col.markup) {
            if (m.type != 1 || m.points.size() < 2) continue;
            ++ledges;
            bool ch = false;
            for (size_t si = 0; si + 1 < m.points.size(); ++si) {
                const glm::vec3 a = m.points[si], b = m.points[si + 1];
                const glm::vec2 d = glm::vec2(b - a);
                if (glm::length(d) < 1e-3f) continue;
                const glm::vec2 dir = glm::normalize(d);
                for (const float side : {1.0f, -1.0f}) {
                    const glm::vec2 toward = glm::vec2(-dir.y, dir.x) * side;
                    const glm::vec3 p = (a + b) * 0.5f + glm::vec3(0, 0, anims.braceRayH);
                    const auto hit = [&](float reach) { return col.playerRay(p + glm::vec3(toward * 90.0f, 0), glm::vec3(-toward, 0), 90.0f + reach).has_value(); };
                    ++segs;
                    const bool f20 = !hit(anims.braceRayBack), f150 = !hit(150.0f);
                    free20 += f20, free150 += f150;
                    if (f20 && !f150) ch = true;
                }
            }
            if (ch) changed += " " + std::to_string(m.id);
        }
        std::fprintf(f, "%s ledges %d probes %d free20 %d free150 %d changed(free by 20, braced by 150):%s\n", name.c_str(), ledges, segs, free20, free150, changed.c_str());
    }
    std::fclose(f);
}
