// Traversal state machine against lara.drm and the player chart (docs/re/PLAYER_CHART.md): the ledge hustle (S441 / S442),
// the ladder's fast climb (S1057), their press windows, and the shimmy clips. Real-data tests need OU_GAME_DIR.
#include "game/Game.hpp"
#include "cdc/Cdc.hpp"
#include "collision/Collision.hpp"
#include "engine/FrameClock.hpp"
#include "game/Chart.hpp"

#include <gtest/gtest.h>

#include <cmath>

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

// The stick as if the camera still looked along +X (the orbit camera drags after her).
Actions stick(const game::World& w, float x, float y, bool interact = false) {
    Actions a;
    a.interact = interact;
    const float d = w.camera().yaw, c = std::cos(d), s = std::sin(d);
    a.move = {x * c + y * s, y * c - x * s};
    return a;
}

// l4_temple ledge 1155 (tru.exe's hang there was traced under Wine): jump onto it and settle.
struct TempleHang {
    game::World w;
    const game::PlayerState& s;
    explicit TempleHang(const cdc::BigfileSet& bf) : w(unitWorld(bf, "l4_temple", {{-465.9f, -11850.2f, 1698.6f}, 0})), s(w.player().state()) {
        Actions jump;
        jump.jump = true;
        for (int i = 0; i < 20; ++i) w.tick({});
        for (int i = 0; i < 240 && s.state != State::Hang; ++i) w.tick(i < 6 ? jump : Actions{});
        for (int i = 0; i < 60; ++i) w.tick({});
    }
    // Shimmy `x` (+1 her right = -Y here) until she is in one of the shimmy loop clips (after the transition `ledgeb_idlertol`).
    void shimmy(float x) {
        for (int i = 0; i < 120 && !isPass(s.clip); ++i) w.tick(stick(w, x, 0));
    }
    static bool isPass(const std::string& c) { return c == "ledgeb_right" || c == "ledgeb_right_2" || c == "ledgeb_right_3"; }
    static bool isHustle(const std::string& c) { return c == "ledgeb_right_hustle" || c == "ledgeb_right_hustle2"; }
};
} // namespace

// The shimmy is ledgeb_idlertol and then ledgeb_right / _2 / _3 both ways (S432 / S431 play request 33's node, the left one mirrored, never
// the right clip played backwards, which crosses her arms); E with the stick plays the whole hustle (S441 / S442: Wine hang_hustle_left
// ledgeb_right_hustle2 36 ticks = its 18 frames, 384.6 aside; ledgeb_right_hustle after ledgeb_right, 17 frames), mirrored to the left, equal both ways.
TEST(ClimbTraversalReal, HustleIsTheChartsClipBothWays) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    float moved[2];
    for (const int side : {-1, 1}) { // -1 left, 1 right
        TempleHang h(bf);
        auto& w = h.w;
        const auto& s = h.s;
        ASSERT_EQ(s.state, State::Hang);
        h.shimmy(float(side));
        ASSERT_TRUE(TempleHang::isPass(s.clip)) << s.clip;
        EXPECT_EQ(s.mirror, side < 0);
        EXPECT_EQ(s.clipRate, 1.0f);
        const vec3 p0 = s.pos;
        const bool after1 = s.clip == "ledgeb_right"; // node 34: _hustle after ledgeb_right, _hustle2 after _2 / _3
        w.tick(stick(w, float(side), 0, true));
        ASSERT_EQ(s.clip, after1 ? "ledgeb_right_hustle" : "ledgeb_right_hustle2");
        EXPECT_EQ(s.mirror, side < 0);
        int ticks = 1;
        for (; ticks < 80 && TempleHang::isHustle(s.clip); ++ticks) w.tick(stick(w, float(side), 0));
        EXPECT_NEAR(ticks, after1 ? 34 : 36, 3);
        EXPECT_TRUE(TempleHang::isPass(s.clip)) << s.clip;
        moved[side > 0] = glm::length(game::vec2(s.pos - p0));
        if (!after1) EXPECT_NEAR(moved[side > 0], 384.6f, 30);
    }
    EXPECT_NEAR(moved[0], moved[1], 8);
}

// The press windows (T621 / T624: cond 0xD7 AnimFramesRemaining_AtMost 8, flags 1 | 4): a press in the clip's first frames
// is dropped, one in its last 8 frames waits for the clip's end and restarts the move exactly then, Interact held through
// everything is one press, a press without the stick or one that is older than the stick is nothing.
TEST(ClimbTraversalReal, HustleAgainWindowQueuesToTheClipsEnd) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    TempleHang h(bf);
    auto& w = h.w;
    const auto& s = h.s;
    ASSERT_EQ(s.state, State::Hang);
    h.shimmy(1);
    w.tick(stick(w, 1, 0, true));
    ASSERT_TRUE(TempleHang::isHustle(s.clip));
    const uint32_t first = s.clipSerial;
    for (int i = 0; i < 6; ++i) w.tick(stick(w, 1, 0));
    w.tick(stick(w, 1, 0, true)); // frame 3.5 of 18: too early
    w.tick(stick(w, 1, 0));
    EXPECT_EQ(s.clipSerial, first);
    while (s.clipTime * 30.0 < 10.5) w.tick(stick(w, 1, 0));
    w.tick(stick(w, 1, 0, true)); // 7.5 frames left: queued
    EXPECT_EQ(s.clipSerial, first) << "the press restarted the move at once";
    int ticks = 0;
    double last = s.clipTime;
    for (; ticks < 40 && s.clipSerial == first; ++ticks) last = s.clipTime, w.tick(stick(w, 1, 0));
    EXPECT_GE(last * 30.0, 16.0) << "restarted before the clip ended";
    EXPECT_TRUE(TempleHang::isHustle(s.clip)) << "a queued press chains the other hustle clip (Wine hustle_inside: 967 then 968)";
    EXPECT_LT(s.clipTime * 30.0, 1.0);
}

TEST(ClimbTraversalReal, HustleRejectsHeldAndStalePresses) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    { // Interact held down from the first press on: one move, then the shimmy (no second start)
        TempleHang h(bf);
        auto& w = h.w;
        const auto& s = h.s;
        h.shimmy(1);
        int starts = 0;
        uint32_t serial = s.clipSerial;
        for (int i = 0; i < 90; ++i) {
            w.tick(stick(w, 1, 0, true));
            if (s.clipSerial != serial && TempleHang::isHustle(s.clip)) ++starts;
            serial = s.clipSerial;
        }
        EXPECT_EQ(starts, 1);
    }
    { // a tap with nothing to hustle (no stick), and one made before the stick: no hustle follows
        TempleHang h(bf);
        auto& w = h.w;
        const auto& s = h.s;
        for (int i = 0; i < 3; ++i) w.tick(stick(w, 0, 0, i == 0));
        for (int i = 0; i < 4; ++i) w.tick({});
        bool seen = false;
        for (int i = 0; i < 60; ++i) w.tick(stick(w, 1, 0)), seen |= TempleHang::isHustle(s.clip);
        EXPECT_FALSE(seen);
    }
}

// The same inputs at 30 / 60 / 144 frames per second of rendering end in one state: the controller ticks at tru.exe's fixed
// 60 Hz whatever the display does (engine::FrameClock).
TEST(ClimbTraversalReal, HustleIsTickDeterministicAcrossRenderRates) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    vec3 end[3];
    int k = 0;
    for (const double hz : {30.0, 60.0, 144.0}) {
        TempleHang h(bf);
        const uint64_t t0 = h.w.ticks();
        engine::FrameClock clock(game::kTickSeconds);
        while (h.w.ticks() < t0 + 150)
            for (int n = clock.advance(1.0 / hz); n > 0 && h.w.ticks() < t0 + 150; --n) {
                const uint64_t t = h.w.ticks() - t0;
                Actions a = stick(h.w, 1, 0, t >= 20 && t < 24 || t >= 60 && t < 62);
                if (t < 10) a.move = {};
                h.w.tick(a);
            }
        end[k++] = h.s.pos;
    }
    EXPECT_EQ(end[0], end[1]);
    EXPECT_EQ(end[1], end[2]);
}

// l7_arctic_sea ladder 2044 (14 rungs): the fast climb's press windows. Interact in the first frames of
// ladder_climb_up_fast is nothing; in its last 10 frames (T1809, chart variable 193) it waits for the clip's end and the
// move starts over from there; Interact held is one press.
TEST(ClimbTraversalReal, LadderFastClimbQueuesToTheClipsEnd) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto rungZ = [](int r) { return -17318.5f - 575.221f - 110.619f * float(r); };
    auto w = unitWorld(bf, "l7_arctic_sea", {{16513.6f - 79, -47420.7f + 110.619f, rungZ(13)}, glm::radians(-90.0f)}); // in front of it, on its lowest rung
    const auto& s = w.player().state();
    const auto fwd = [](bool e = false) { Actions a; a.move.y = 1, a.interact = e; return a; };
    for (int i = 0; i < 5 && s.state != State::Ladder; ++i) w.tick(fwd());
    ASSERT_EQ(s.state, State::Ladder);
    for (int i = 0; i < 3000 && !(s.clip == "ladder_idle" && s.pos.z < rungZ(12) + 1); ++i) w.tick(s.clip != "ladder_idle" ? Actions{} : s.pos.z < rungZ(12) + 1 ? Actions{} : fwd(false));
    ASSERT_EQ(s.clip, "ladder_idle");
    const float z0 = s.pos.z;
    w.tick(fwd(true));
    ASSERT_EQ(s.clip, "ladder_climb_up_fast");
    const uint32_t first = s.clipSerial;
    for (int i = 0; i < 4; ++i) w.tick(fwd());
    w.tick(fwd(true)); // frame ~3 of 14: too early
    w.tick(fwd());
    EXPECT_EQ(s.clipSerial, first);
    while (s.clipTime * 30.0 < 5.0) w.tick(fwd());
    w.tick(fwd(true)); // 9 frames left: queued
    EXPECT_EQ(s.clipSerial, first);
    double last = s.clipTime;
    for (int i = 0; i < 40 && s.clipSerial == first; ++i) last = s.clipTime, w.tick(fwd());
    EXPECT_GE(last * 30.0, 13.0) << "restarted before the clip ended";
    EXPECT_EQ(s.clip, "ladder_climb_up_fast");
    EXPECT_LT(s.clipTime * 30.0, 1.0);
    for (int i = 0; i < 60 && s.clip == "ladder_climb_up_fast"; ++i) w.tick(fwd());
    EXPECT_NEAR(s.pos.z - z0, 2 * 4 * 110.619f, 60); // two moves of four rungs each
}

// l2_cliffclimb: a fall past DICE holds that sit beside ledge 45 (Wine cc_dice_attach: the original air-attaches onto the
// rock; a ledge no tryGrab could take must not veto it).
TEST(ClimbTraversalReal, FallingBesideALedgeStillAttachesToTheRock) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = unitWorld(bf, "l2_cliffclimb", {{-24532.14f, -3082.63f, 2335.41f}, glm::radians(36.48f)});
    const auto& s = w.player().state();
    for (int t = 0; t < 40 && s.state != State::Climb; ++t) w.tick({});
    EXPECT_EQ(s.state, State::Climb);
    EXPECT_EQ(s.climbHold, 9) << "the stance R hold (898) profile 45 meets, not the nearer stance B hold 5";
}

// l3_main_bedroom ledge 973 (Wine ledge/hang_jump_left: Left held along it, then Jump): the side jump out of a shimmy meets the
// far end of the very ledge she hangs from (lara.drm profiles 7 / 8 keep the attached markup a candidate, +0x2C bit 0x10), 26 ticks
// of flight and a catch there; before, ours found no target and leapt free off the end.
TEST(ClimbTraversalReal, SideJumpFromAShimmyCatchesTheLedgesFarEnd) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    for (const float way : {1.0f, -1.0f}) {
        auto w = unitWorld(bf, "l3_main_bedroom", {{-8457.1f, -4330.0f, 239.02f}, glm::radians(-90.0f)});
        const auto& s = w.player().state();
        Actions jump;
        jump.jump = true;
        for (int t = 0; t < 200 && s.state != State::Hang; ++t) w.tick(t < 4 ? jump : Actions{});
        ASSERT_EQ(s.state, State::Hang);
        const int ledge = s.ledge;
        for (int t = 0; t < 12; ++t) w.tick({});
        w.restore(s, s.yaw, -0.25f);
        const auto stick = [&](const game::World&, float x, float) {
            Actions a;
            const float d = w.camera().yaw - s.yaw;
            a.move = {x * std::cos(d), -x * std::sin(d)};
            return a;
        };
        for (int t = 0; t < 40 && s.state != State::Shimmy; ++t) w.tick(stick(w, way, 0));
        ASSERT_EQ(s.state, State::Shimmy);
        // far end x (the ledge's points -8432 .. -7579 less the 79 inset); the jump needs 553+ to it (kFar), so first walk the other way
        const float farX = way < 0 ? -7658.0f : -8353.0f;
        for (int t = 0; t < 400 && std::abs(s.pos.x - farX) < 640.0f; ++t) w.tick(stick(w, -way, 0));
        for (int t = 0; t < 30; ++t) w.tick({});
        for (int t = 0; t < 12; ++t) w.tick(stick(w, way, 0));
        const vec3 from = s.pos;
        Actions go = stick(w, way, 0);
        go.jump = true;
        w.tick(go);
        EXPECT_EQ(s.state, State::HangJump) << "a target on the ledge's far end";
        for (int t = 0; t < 200 && s.state == State::HangJump; ++t) w.tick({});
        for (int t = 0; t < 60; ++t) w.tick({});
        EXPECT_EQ(s.state, State::Hang) << "way " << way;
        EXPECT_EQ(s.ledge, ledge);
        EXPECT_GT(std::abs(s.pos.x - from.x), 400.0f) << "carried toward the far end";
    }
}

// Chart drive, Wine ledge/hang_jump_right (bedroom ledge 973, Right held 100.., Jump 112..118 at the ledge's -x end): the side leap's
// launch is along the ledge (-2123.9, 0.0), as measured; the take-off clip has turned her and moved her root by then, and the
// launch used to read her root's offset from the grip, sending the leap 23 degrees aside.
TEST(ClimbTraversalReal, DriveSideLeapLaunchesAlongTheLedge) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = unitWorld(bf, "l3_main_bedroom", {{-8482.95f, -4330.0f, 243.79f}, glm::radians(-90.0f)});
    game::chart::Shadow shadow(bf, std::nullopt, false, true);
    w.setPlayerDriver(shadow.driver());
    const auto& s = w.player().state();
    const auto step = [&](Actions a) {
        w.tick(a);
        shadow.tick(w, a);
    };
    for (int t = 0; t < 180; ++t) step({}); // the case's settle
    glm::vec2 launch(0);
    State prev = s.state;
    for (int t = 0; t < 200; ++t) {
        Actions a;
        a.jump = (t >= 10 && t < 14) || (t >= 112 && t < 118);
        if (t >= 100) {
            const float d = w.camera().yaw - glm::radians(-90.0f);
            a.move = {std::cos(d), -std::sin(d)};
        }
        step(a);
        if (t >= 112 && s.state == State::HangJump && glm::length(glm::vec2(s.vel)) > 1000 && launch == glm::vec2(0)) launch = glm::vec2(s.vel);
        prev = s.state;
        if (std::getenv("CT_LOG") && t >= 96) std::printf("L %d %s %s vel %.0f %.0f %.0f pos %.0f %.0f %.0f\n", t, std::string(game::stateName(s.state)).c_str(), s.clip.c_str(), s.vel.x, s.vel.y, s.vel.z, s.pos.x, s.pos.y, s.pos.z);
    }
    (void)prev;
    ASSERT_GT(glm::length(launch), 1000.0f) << "the leap launched";
    EXPECT_NEAR(launch.x, -2124.0f, 15.0f);
    EXPECT_NEAR(launch.y, 0.0f, 15.0f);
}

namespace {
// Her at hold `i`'s idle on the rock, one stick held for a few ticks: the hold she is heading for (or stays at).
int moveTarget(game::World& w, size_t i, glm::vec2 stick) {
    const auto& m = w.collision().markup[i];
    glm::vec3 c = glm::cross(m.points[2] - m.points[0], m.points[1] - m.points[0]);
    c.z = 0;
    c = glm::normalize(c);
    const glm::vec3 out = w.collision().raycast(m.points[0], -c, 60.0f) ? c : -c;
    static const char* idle[] = {"DICE_B_Idle", "DICE_L_Idle", "DICE_Lw_Idle", "DICE_R_Idle", "DICE_Rw_Idle"};
    game::PlayerState h;
    h.state = State::Climb, h.climbHold = int(i), h.climbStance = game::holdStance(m.type), h.climbNormal = out;
    h.pos = m.points[0] - glm::vec3(0, 0, 158.025f), h.yaw = std::atan2(-out.y, -out.x);
    h.clip = idle[game::holdStance(m.type)], h.loop = true;
    w.restore(h, 0, -0.25f);
    w.tick({});
    Actions a;
    a.move = stick;
    for (int t = 0; t < 4; ++t) w.tick(a);
    return w.player().state().climbHold;
}
} // namespace

// Coastal Thailand (l2_cliffclimb): Left on the keyboard reached into the air where a pad's (-0.97, 0.2) moved to the hold up-left. The
// move sweep is a volume (the hold's capsule), so the exact axes must find the holds a slightly tilted stick finds. Pairs measured
// before the fix with the pad's tilt (-0.97, +-0.2) / (0.97, +-0.2): hold -> the hold it moved to.
TEST(ClimbTraversalReal, KeyboardAxesFindTheHoldsAPadsTiltFinds) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = unitWorld(bf, "l2_cliffclimb", {{0, 0, 0}, 0});
    const struct { size_t from; glm::vec2 key, pad; int to; } cases[] = {
        {14, {-1, 0}, {-0.97f, 0.2f}, 15},  // left, the hold up-left (155 up, 158 left)
        {12, {-1, 0}, {-0.97f, -0.2f}, 38}, // left, down-left
        {36, {-1, 0}, {-0.97f, -0.2f}, 39}, // left, down-left
        {38, {1, 0}, {0.97f, 0.2f}, 12},    // right, up-right: the mirror
        {39, {1, 0}, {0.97f, 0.2f}, 36},    // right, up-right: the mirror
    };
    for (const auto& c : cases) {
        const int key = moveTarget(w, c.from, c.key), pad = moveTarget(w, c.from, c.pad);
        EXPECT_NE(key, int(c.from)) << "keyboard reaches into the air at hold " << c.from;
        EXPECT_NE(pad, int(c.from)) << "pad, hold " << c.from;
    }
    // every key and diagonal at every hold: a key never does less than reach for a hold the same key tilted 0.1 rad either way is aiming at
    // within the fan (a pad's jitter): exact keys never stay where both tilts moved to the same hold
    const float k = 0.7071f;
    const glm::vec2 keys[] = {{-1, 0}, {1, 0}, {0, 1}, {0, -1}, {-k, k}, {k, k}, {-k, -k}, {k, -k}};
    int moved = 0;
    for (size_t i = 0; i < w.collision().markup.size(); ++i) {
        const auto& m = w.collision().markup[i];
        if (m.type < 16 || m.type > 20 || m.points.size() != 3) continue;
        for (const auto& key : keys) moved += moveTarget(w, i, key) != int(i);
    }
    EXPECT_GT(moved, 20);
}

// The full matrix: 4 keys + 4 diagonals against a pad a hair off each (0.05 rad either way), at every hold of every free-climb wall: when
// the pad moves to a hold both ways, the exact key must not reach into the air.
TEST(ClimbTraversalReal, KeyboardDirectionsMatchAPadOffAxis) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const float k = 0.7071f;
    const glm::vec2 keys[] = {{-1, 0}, {1, 0}, {0, 1}, {0, -1}, {-k, k}, {k, k}, {-k, -k}, {k, -k}};
    const char* names[] = {"left", "right", "up", "down", "up-left", "up-right", "down-left", "down-right"};
    const auto turn = [](glm::vec2 v, float a) { return glm::vec2(std::cos(a) * v.x - std::sin(a) * v.y, std::sin(a) * v.x + std::cos(a) * v.y); };
    int compared = 0;
    for (const char* unit : {"l2_cliffclimb", "l1_ship_sinking_hall", "l2_norsehub", "l4_temple"}) {
        auto w = unitWorld(bf, unit, {{0, 0, 0}, 0});
        for (size_t i = 0; i < w.collision().markup.size(); ++i) {
            const auto& m = w.collision().markup[i];
            if (m.type < 16 || m.type > 20 || m.points.size() != 3) continue;
            glm::vec3 c = glm::cross(m.points[2] - m.points[0], m.points[1] - m.points[0]);
            c.z = 0;
            if (glm::dot(c, c) < 1e-6f) continue;
            for (int d = 0; d < 8; ++d) {
                const int a = moveTarget(w, i, turn(keys[d], 0.05f)), b = moveTarget(w, i, turn(keys[d], -0.05f));
                if (a == int(i) || a != b) continue; // (two different holds: the hold sits on the 90-degree cone's edge, which is a side move's)
                ++compared;
                EXPECT_NE(moveTarget(w, i, keys[d]), int(i)) << unit << " hold " << i << " " << names[d];
            }
        }
    }
    EXPECT_GT(compared, 30);
}

// The shimmy's entry ledgeb_idlertol moves her LEFT unmirrored (the clip's own motion), so it plays mirrored for the right shimmy: tru.exe's
// 89 units in 27 ticks go the way the stick points (Wine left_end / shimmy_stop).
TEST(ClimbTraversalReal, ShimmyEntryMovesTheWayTheStickPoints) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    for (const int side : {-1, 1}) {
        TempleHang h(bf);
        const vec3 p0 = h.s.pos;
        for (int i = 0; i < 27; ++i) h.w.tick(stick(h.w, float(side), 0));
        EXPECT_EQ(h.s.clip, "ledgeb_idlertol");
        const float along = glm::dot(h.s.pos - p0, glm::vec3(0, -float(side), 0)); // +1 right = -Y here
        EXPECT_NEAR(along, 89.0f, 25.0f) << side;
    }
}
