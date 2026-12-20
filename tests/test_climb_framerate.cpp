// Climbing / traversal at every render rate. The simulation ticks at tru.exe's fixed 60 Hz (engine::FrameClock); what the display's
// frame rate can still change is WHEN a held key or a tap is first seen (the app samples the devices once a frame, runs the frame's
// ticks on that sample and filters the move stick with the frame's wall time: StickRateFilter), and what the renderer interpolates
// between two ticks. These tests drive real routes from WALL-CLOCK input at 30 / 60 / 75 / 120 / 144 / 240 Hz, with uneven frame
// times and with hitches (the app's loop, src/app/game/main.cpp), and assert that the end state, the clip order and the press
// windows (hustle: last 8 frames, ladder: last 10) come out as at 60 Hz within one tick of input timing, with no teleport or pose pop
// from tick to tick. Real-data tests need OU_GAME_DIR.
#include "game/Game.hpp"
#include "cdc/Cdc.hpp"
#include "collision/Collision.hpp"
#include "engine/FrameClock.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <ranges>
#include <cmath>
#include <functional>
#include <map>
#include <string>
#include <vector>

using namespace ou;
using game::Actions;
using game::State;
using game::vec2;
using game::vec3;

namespace {
const char* gameDir() { return std::getenv("OU_GAME_DIR"); }

const cdc::BigfileSet& bigfile() {
    static const cdc::BigfileSet bf(gameDir());
    return bf;
}
const game::AnimLibrary& anims() {
    static const auto a = game::loadLaraAnims(bigfile());
    return a;
}
game::World unitWorld(const char* unit, game::Spawn spawn) {
    static std::map<std::string, collision::CollisionMesh> levels;
    auto it = levels.find(unit);
    if (it == levels.end()) {
        auto bytes = bigfile().read(std::string("pc-w\\") + unit + ".drm");
        if (!bytes) throw std::runtime_error(unit);
        auto mesh = collision::loadLevelCollision(cdc::parseDrm(std::move(*bytes)));
        mesh.build();
        it = levels.emplace(unit, std::move(mesh)).first;
    }
    return game::World(collision::CollisionMesh(it->second), anims(), spawn);
}

void addQuad(collision::CollisionMesh& m, vec3 a, vec3 b, vec3 c, vec3 d) {
    for (const auto& t : {std::array<vec3, 3>{a, b, c}, std::array<vec3, 3>{a, c, d}}) {
        const auto base = uint32_t(m.vertices.size());
        m.vertices.insert(m.vertices.end(), t.begin(), t.end());
        m.faces.push_back({{base, base + 1, base + 2}});
    }
}
game::World pillarWorld() {
    collision::CollisionMesh m;
    for (float x = -2000; x < 2000; x += 200)
        for (float y = -2000; y < 2000; y += 200) addQuad(m, {x, y, 0}, {x + 200, y, 0}, {x + 200, y + 200, 0}, {x, y + 200, 0});
    m.markup.push_back({15, 1, {{400, 0, 1600}, {400, 0, 0}}});
    m.build();
    return game::World(std::move(m), anims(), {{300, 0, 0}, 0});
}

// ---- the app's frame loop -----------------------------------------------------------------------------------------------

// What the player holds at wall time `t` (seconds since the route began): the stick as a WORLD direction (the camera drags after her,
// so a held key means "toward the ledge's end", which the frame converts to the screen stick under the current camera), buttons held.
struct Cmd {
    vec2 dir{0};
    bool jump = false, interact = false, drop = false;
};
using Script = std::function<Cmd(double t, const game::World&)>;

struct Rate {
    std::string name;
    std::function<double(int frame)> dt; // seconds the frame took
};
std::vector<Rate> rates() {
    std::vector<Rate> r;
    for (const double hz : {30.0, 60.0, 75.0, 120.0, 144.0, 240.0}) r.push_back({std::to_string(int(hz)) + "Hz", [hz](int) { return 1.0 / hz; }});
    // uneven frames: 4 .. 40 ms from a fixed generator; and 60 Hz with a 120 ms hitch (7 ticks in one frame) every 37 frames
    r.push_back({"jitter", [](int f) {
                     uint32_t x = uint32_t(f) * 2654435761u + 12345u;
                     x ^= x >> 15, x *= 2246822519u, x ^= x >> 13;
                     return 0.004 + 0.036 * double(x % 1000u) / 1000.0;
                 }});
    r.push_back({"hitch", [](int f) { return f % 37 == 36 ? 0.120 : 1.0 / 60; }});
    return r;
}
const Rate& rateNamed(const std::vector<Rate>& r, const char* n) { return *std::ranges::find(r, n, &Rate::name); }

struct Sample {
    State state;
    std::string clip;
    uint32_t serial;
    vec3 pos;
    float yaw;
    float poseStep; // the largest move of any bone (model space) between this tick's pose and the last one
    uint64_t tick;
    vec2 stick{0};  // the move stick the tick ran on (after the filter)
    float camYaw = 0;
};
struct Trace {
    std::vector<Sample> s;
    const Sample& end() const { return s.back(); }
    std::vector<std::string> clips() const { // consecutive duplicates folded
        std::vector<std::string> c;
        for (const auto& x : s)
            if (c.empty() || c.back() != x.clip) c.push_back(x.clip);
        return c;
    }
    std::vector<State> states() const {
        std::vector<State> c;
        for (const auto& x : s)
            if (c.empty() || c.back() != x.state) c.push_back(x.state);
        return c;
    }
    int starts(const std::string& clip) const { // how often `clip` (re)started
        int n = 0;
        for (size_t i = 0; i < s.size(); ++i)
            if (s[i].clip == clip && (i == 0 || s[i - 1].clip != clip || s[i - 1].serial != s[i].serial)) ++n;
        return n;
    }
    float maxStep() const {
        float m = 0;
        for (size_t i = 1; i < s.size(); ++i) m = std::max(m, glm::length(s[i].pos - s[i - 1].pos));
        return m;
    }
    float maxPoseStep() const {
        float m = 0;
        for (const auto& x : s) m = std::max(m, x.poseStep);
        return m;
    }
    // The ticks whose root or any bone jumped (> 60 units / > 90 units in one 60 Hz tick) as "from>to" clips, the same pop once. The
    // chart's own discontinuities (a pull-up's first tick, a pole attach) are in every rate's list; a pop only a rate has is a bug.
    std::vector<std::string> pops() const {
        std::vector<std::string> p;
        for (size_t i = 1; i < s.size(); ++i)
            if (glm::length(s[i].pos - s[i - 1].pos) > 60 || s[i].poseStep > 90) {
                std::string e = s[i - 1].clip + ">" + s[i].clip;
                if (p.empty() || p.back() != e) p.push_back(e);
            }
        return p;
    }
    float maxTurn() const {
        float m = 0;
        for (size_t i = 1; i < s.size(); ++i) m = std::max(m, std::abs(std::remainder(s[i].yaw - s[i - 1].yaw, 6.2831853f)));
        return m;
    }
};

float poseStep(const game::World& w) {
    const auto a = w.pose(0.0), b = w.pose(1.0);
    float m = 0;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) m = std::max(m, glm::length(vec3(a[i][3]) - vec3(b[i][3])));
    return m;
}

// `ticks` ticks of the app's loop (main.cpp): per frame the devices are read once at the frame's end time, the frame's ticks all see
// that sample, and the move stick passes StickRateFilter with the frame's own time on the frame's first tick (a tick's 0.5 after).
Trace drive(game::World& w, const Script& script, int ticks, const Rate& rate) {
    static const float stickRate = game::moveStickRate(bigfile()).value_or(0.4f);
    game::StickRateFilter filter(stickRate);
    engine::FrameClock clock(game::kTickSeconds);
    Trace tr;
    const uint64_t t0 = w.ticks();
    double wall = 0;
    for (int f = 0; w.ticks() < t0 + uint64_t(ticks); ++f) {
        const double dt = rate.dt(f);
        wall += dt;
        const Cmd c = script(wall, w);
        const float y = w.camera().yaw;
        const vec2 screen{glm::dot(c.dir, vec2(std::sin(y), -std::cos(y))), glm::dot(c.dir, vec2(std::cos(y), std::sin(y)))};
        const int n = clock.advance(dt);
        for (int k = 0; k < n && w.ticks() < t0 + uint64_t(ticks); ++k) {
            Actions a;
            a.move = filter.step(screen, k == 0 ? float(dt * 30.0) : float(game::kTickSeconds * 30.0));
            a.jump = c.jump, a.interact = c.interact, a.drop = c.drop;
            w.tick(a);
            const auto& s = w.player().state();
            tr.s.push_back({s.state, s.clip, s.clipSerial, s.pos, s.yaw, poseStep(w), w.ticks() - t0, a.move, w.camera().yaw});
        }
    }
    return tr;
}

// A press of `len` seconds from `at`.
bool held(double t, double at, double len) { return t >= at && t < at + len; }

// Runs `route` (a fresh world each) at every rate; the 60 Hz run is the reference.
struct Routes {
    std::vector<Rate> all = rates();
    std::vector<std::pair<std::string, Trace>> t;
    Routes(const std::function<game::World()>& make, const Script& script, int ticks, const std::function<void(game::World&)>& preroll = {}) {
        for (const auto& r : all) {
            auto w = make();
            if (preroll) preroll(w);
            t.emplace_back(r.name, drive(w, script, ticks, r));
        }
    }
    const Trace& ref() const { return t[1].second; } // 60 Hz
};

// What every route must show at every rate. `posTol`: how far the end may be from 60 Hz's (a shifted input is up to a frame later: a
// frame at 30 Hz, 33 ms, of the fastest move). Root / pose jumps (Trace::pops) are the 60 Hz run's and no others.
void expectSame(const Routes& r, float posTol, bool sameClips = true) {
    const Trace& ref = r.ref();
    ASSERT_FALSE(ref.s.empty());
    for (const auto& [name, tr] : r.t) {
        SCOPED_TRACE(name);
        if (std::getenv("CT_LOG") && name == "60Hz") {
            size_t ms = 0, mp = 0;
            for (size_t i = 1; i < tr.s.size(); ++i) {
                if (glm::length(tr.s[i].pos - tr.s[i - 1].pos) > glm::length(tr.s[ms].pos - tr.s[ms ? ms - 1 : 0].pos)) ms = i;
                if (tr.s[i].poseStep > tr.s[mp].poseStep) mp = i;
            }
            std::printf("%-7s end %s %s d=%.1f step %.1f @%llu %s>%s pose %.1f @%llu %s>%s clips:", name.c_str(), std::string(game::stateName(tr.end().state)).c_str(),
                        tr.end().clip.c_str(), glm::length(tr.end().pos - ref.end().pos), tr.maxStep(), (unsigned long long)tr.s[ms].tick,
                        tr.s[ms ? ms - 1 : 0].clip.c_str(), tr.s[ms].clip.c_str(), tr.maxPoseStep(), (unsigned long long)tr.s[mp].tick,
                        tr.s[mp ? mp - 1 : 0].clip.c_str(), tr.s[mp].clip.c_str());
            for (const auto& c : tr.clips()) std::printf(" %s", c.c_str());
            std::printf("\n   pops:");
            for (const auto& c : tr.pops()) std::printf(" [%s]", c.c_str());
            std::printf("\n");
        }
        if (const char* d = std::getenv("CT_DUMP")) { // "from-to": the ticks' clip, stick, camera and heading, per rate
            unsigned from = 0, to = 0;
            std::sscanf(d, "%u-%u", &from, &to);
            for (const auto& x : tr.s)
                if (x.tick >= from && x.tick <= to)
                    std::printf("dump %-7s %3llu %-36s stick (%5.2f %5.2f) cam %.3f yaw %.3f pos %.1f %.1f\n", name.c_str(), (unsigned long long)x.tick, x.clip.c_str(), x.stick.x,
                                x.stick.y, x.camYaw, x.yaw, x.pos.x, x.pos.y);
        }
        ASSERT_EQ(tr.s.size(), ref.s.size());
        EXPECT_EQ(tr.end().state, ref.end().state);
        EXPECT_EQ(tr.end().clip, ref.end().clip);
        EXPECT_LT(glm::length(tr.end().pos - ref.end().pos), posTol) << "end position";
        if (sameClips) EXPECT_EQ(tr.clips(), ref.clips()) << "clip order";
        EXPECT_EQ(tr.states(), ref.states()) << "state order";
        EXPECT_EQ(tr.pops(), ref.pops()) << "a root / pose jump at this rate only";
        EXPECT_LT(tr.maxStep(), 400.0f) << "a tick moved her that far (teleport)";
    }
}

const Script kNone = [](double, const game::World&) { return Cmd{}; };

// l4_temple ledge 1155 (hang traced under Wine), as ClimbTraversalReal's TempleHang: jump onto it and settle.
game::World templeWorld() { return unitWorld("l4_temple", {{-465.9f, -11850.2f, 1698.6f}, 0}); }
void templeHang(game::World& w) {
    Actions jump;
    jump.jump = true;
    const auto& s = w.player().state();
    for (int i = 0; i < 20; ++i) w.tick({});
    for (int i = 0; i < 240 && s.state != State::Hang; ++i) w.tick(i < 6 ? jump : Actions{});
    for (int i = 0; i < 60; ++i) w.tick({});
}
constexpr vec2 kTempleRight{0, -1}, kTempleLeft{0, 1}; // along ledge 1155
} // namespace

// Shimmy right, a hustle with E, a second E in the move's last frames (it chains), back left, then Jump to pull up: the same states and
// clips at every render rate; the end within the 33 ms an input may be late at 30 Hz of the 640 units/s hustle. The first press runs
// through the shimmy-entry clip's end (ledgeb_idlertol: 28 ticks from the stick, 0.60 s at the stick's 0.10 s): which hustle clip follows
// is the clip the press lands in; the sweep below shows that edge is the same at 30..240 Hz to within one frame, so presses either side
// of it (not exactly on it, which is one frame's phase at any rate) give the same clip order at every rate.
TEST(ClimbFrameRate, LedgeShimmyHustlePullUp) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    for (const double first : {0.40, 0.55, 0.66, 0.75}) {
        SCOPED_TRACE("first press at " + std::to_string(first));
        const Script script = [first](double t, const game::World&) {
            Cmd c;
            // The stick is held past the end of the convex corner (she turns the corner by ~2.0 s): releasing right at the corner's end
            // would make whether she leans for a tick a matter of the one tick the input's frame can shift it by.
            if (held(t, 0.10, 2.1)) c.dir = kTempleRight;
            if (held(t, 2.35, 1.2)) c.dir = kTempleLeft;
            c.interact = held(t, first, 0.07) || held(t, first + 0.45, 0.07); // the 2nd in the last 8 frames of the first move
            c.jump = held(t, 3.9, 0.15);
            return c;
        };
        const Routes r(templeWorld, script, 6 * 60, templeHang);
        expectSame(r, 20);
        EXPECT_EQ(r.ref().starts("ledgeb_right_hustle2") + r.ref().starts("ledgeb_right_hustle"), 2) << "the first hustle and the chained one";
    }
}

// One-tap-and-hold behaviours at the ledge: Interact held from before the stick is not a hustle, held through is one move.
TEST(ClimbFrameRate, HeldInteractIsOneHustleAtEveryRate) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const Script script = [](double t, const game::World&) {
        Cmd c;
        if (t >= 0.2) c.dir = kTempleRight;
        c.interact = t >= 0.5 && t < 2.5;
        return c;
    };
    const Routes r(templeWorld, script, 3 * 60, templeHang);
    for (const auto& [name, tr] : r.t) EXPECT_EQ(tr.starts("ledgeb_right_hustle2"), 1) << name;
    expectSame(r, 20);
}

// The press window sweep. E taps of 60 ms at offsets after the first hustle's start: a tap in the clip's first frames is nothing, one
// in the last 8 frames (T621 / T624) chains a second move. Whether the tap chains must depend on WHEN in the clip it lands, not on the
// render rate: one contiguous window, its edges within a tick (we sample every 25 ms) of 60 Hz's.
TEST(ClimbFrameRate, HustlePressWindowIsTheSameAtEveryRate) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto rs = rates();
    std::map<std::string, std::vector<int>> chained;
    std::vector<double> offsets;
    for (double o = 0.05; o < 0.72; o += 0.025) offsets.push_back(o);
    for (const auto& rate : rs)
        for (const double o : offsets) {
            auto w = templeWorld();
            templeHang(w);
            const Script script = [o](double t, const game::World&) {
                Cmd c;
                c.dir = kTempleRight;
                c.interact = held(t, 0.40, 0.06) || held(t, 0.40 + o, 0.06);
                return c;
            };
            const Trace tr = drive(w, script, 2 * 60, rate);
            chained[rate.name].push_back(tr.starts("ledgeb_right_hustle2"));
        }
    const auto& ref = chained["60Hz"];
    const auto in = [&](const std::vector<int>& v) {
        std::string s;
        for (int x : v) s += char('0' + x);
        return s;
    };
    for (const auto& [name, v] : chained) {
        SCOPED_TRACE(name + " " + in(v) + " ref " + in(ref));
        if (std::getenv("CT_LOG")) std::printf("hustle window %-7s %s\n", name.c_str(), in(v).c_str());
        // one contiguous run of "2"s (a chained move); nothing before it chains
        const auto first = std::ranges::find(v, 2), last = std::ranges::find(v | std::views::reverse, 2).base();
        ASSERT_NE(first, v.end()) << "no tap chains a second hustle";
        EXPECT_TRUE(std::all_of(first, last, [](int x) { return x == 2; })) << "a hole in the window";
        int diff = 0;
        for (size_t i = 0; i < v.size(); ++i) diff += v[i] != ref[i];
        EXPECT_LE(diff, 2) << "the window's edges move with the render rate";
    }
}

// Input is read once per frame (the devices' level at the frame's end), so a tap shorter than the frame it falls in can be missed
// (a 120 ms hitch swallows a 60 ms tap, as tru.exe's own per-frame read would). A tap longer than the longest frame (the 120 ms
// hitch) in the middle of the window must chain at every rate: no press is dropped by the loop itself.
TEST(ClimbFrameRate, ATapLongerThanAnyFrameIsNeverDropped) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    for (const auto& rate : rates())
        for (const double o : {0.38, 0.45, 0.52}) {
            auto w = templeWorld();
            templeHang(w);
            const Script script = [o](double t, const game::World&) {
                Cmd c;
                c.dir = kTempleRight;
                c.interact = held(t, 0.40, 0.13) || held(t, 0.40 + o, 0.13);
                return c;
            };
            EXPECT_EQ([&] { const auto tr = drive(w, script, 2 * 60, rate); return tr.starts("ledgeb_right_hustle2") + tr.starts("ledgeb_right_hustle"); }(), 2) << rate.name << " offset " << o;
        }
}

// l7_arctic_sea ladder 2044 (14 rungs): up with E taps (fast climbs, the second tap in the last 10 frames queues the next), then down
// by the stick, then Jump off: the same at every rate.
TEST(ClimbFrameRate, LadderFastUpDownAndJump) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto rungZ = [](int r) { return -17318.5f - 575.221f - 110.619f * float(r); };
    const auto make = [&] { return unitWorld("l7_arctic_sea", {{16513.6f - 79, -47420.7f + 110.619f, rungZ(13)}, glm::radians(-90.0f)}); };
    const auto pre = [](game::World& w) {
        const auto& s = w.player().state();
        Actions f;
        f.move.y = 1;
        for (int i = 0; i < 5 && s.state != State::Ladder; ++i) w.tick(f);
        for (int i = 0; i < 300 && s.clip != "ladder_idle"; ++i) w.tick({});
    };
    const Script script = [](double t, const game::World&) {
        Cmd c;
        // the stick forward in world terms: toward the ladder, which she faces
        c.dir = vec2(0, -1); // her heading -Y
        if (!(t < 2.6)) c.dir = vec2(0, 0);
        if (held(t, 2.8, 1.6)) c.dir = vec2(0, 1); // down
        c.interact = held(t, 0.15, 0.07) || held(t, 0.85, 0.07);
        c.jump = held(t, 4.6, 0.15);
        return c;
    };
    const Routes r(make, script, 6 * 60, pre);
    for (const auto& [name, tr] : r.t) {
        EXPECT_GE(tr.starts("ladder_climb_up_fast"), 1) << name;
        EXPECT_EQ(tr.starts("ladder_climb_up_fast"), r.ref().starts("ladder_climb_up_fast")) << name;
    }
    expectSame(r, 40);
}

// The ladder's press window sweep (last 10 frames of ladder_climb_up_fast), as the hustle's.
TEST(ClimbFrameRate, LadderPressWindowIsTheSameAtEveryRate) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto rungZ = [](int r) { return -17318.5f - 575.221f - 110.619f * float(r); };
    const auto rs = rates();
    std::map<std::string, std::string> chained;
    for (const auto& rate : rs)
        for (double o = 0.05; o < 0.52; o += 0.025) {
            auto w = unitWorld("l7_arctic_sea", {{16513.6f - 79, -47420.7f + 110.619f, rungZ(13)}, glm::radians(-90.0f)});
            const auto& s = w.player().state();
            Actions f;
            f.move.y = 1;
            for (int i = 0; i < 5 && s.state != State::Ladder; ++i) w.tick(f);
            for (int i = 0; i < 300 && s.clip != "ladder_idle"; ++i) w.tick({});
            const Script script = [o](double t, const game::World&) {
                Cmd c;
                c.dir = vec2(0, -1);
                c.interact = held(t, 0.20, 0.06) || held(t, 0.20 + o, 0.06);
                return c;
            };
            chained[rate.name] += char('0' + drive(w, script, 90, rate).starts("ladder_climb_up_fast"));
        }
    const std::string& ref = chained["60Hz"];
    for (const auto& [name, v] : chained) {
        SCOPED_TRACE(name + " " + v + " ref " + ref);
        if (std::getenv("CT_LOG")) std::printf("ladder window %-7s %s\n", name.c_str(), v.c_str());
        int diff = 0;
        for (size_t i = 0; i < v.size(); ++i) diff += v[i] != ref[i];
        EXPECT_LE(diff, 2) << "the window's edges move with the render rate";
        EXPECT_NE(v.find('2'), std::string::npos) << "no press chains";
    }
}

// Pillar: up with E (fast), round, up, then down to slide off.
TEST(ClimbFrameRate, PillarClimbRoundAndSlide) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto pre = [](game::World& w) {
        Actions f;
        f.move.y = 1;
        w.tick(f);
        for (int i = 0; i < 120 && w.player().state().clip != "pillar_idle"; ++i) w.tick({});
    };
    const Script script = [](double t, const game::World& w) {
        // the stick is screen-relative on a pillar: build the world direction of "up the screen" from the camera
        const float y = w.camera().yaw;
        const vec2 up(std::cos(y), std::sin(y)), right(std::sin(y), -std::cos(y));
        Cmd c;
        if (held(t, 0.1, 1.2)) c.dir = up;
        if (held(t, 1.6, 0.1)) c.dir = right;
        if (held(t, 2.0, 1.0)) c.dir = up;
        if (t >= 3.2) c.dir = -up;
        c.interact = held(t, 0.3, 0.07) || held(t, 2.2, 0.07);
        return c;
    };
    const Routes r(pillarWorld, script, 7 * 60, pre);
    expectSame(r, 70);
}

// l3_caverns_start's pole (pillar 963): a running jump at it from 700 out (aimed flight, the air attach), the idle, then Crouch: the let-go
// clip's root motion, the fall and the landing outside the column. The flight is dt-stepped and the let-go a warp, so every rate must show
// the same clips and end beside the shaft.
TEST(ClimbFrameRate, PillarRunningJumpAndLetGo) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto make = [] { return unitWorld("l3_caverns_start", {{8533.3f - 700, -1264.2f, -6200}, 0}); };
    const auto pre = [](game::World& w) {
        for (int i = 0; i < 120; ++i) w.tick({});
    };
    const Script script = [](double t, const game::World& w) {
        Cmd c;
        if (w.player().state().state != State::Pillar && t < 2.0) c.dir = vec2(1, 0); // toward the pole (+X)
        c.jump = held(t, 0.25, 0.1);
        c.drop = held(t, 2.5, 0.1);
        return c;
    };
    const Routes r(make, script, 6 * 60, pre);
    const auto clips = r.ref().clips();
    for (const char* c : {"pillar_attach_M", "pillar_idle", "pillar_detach_drop"}) EXPECT_NE(std::ranges::find(clips, c), clips.end()) << c;
    EXPECT_EQ(r.ref().end().state, State::Idle);
    EXPECT_GT(glm::length(vec2(r.ref().end().pos) - vec2(8533.3f, -1264.2f)), 158.0f);
    expectSame(r, 30);
}

// l4_traprooms: jump to the pole, hand over hand, swing, stop (PoleTraversalIndependentOfRenderRate, by wall clock).
TEST(ClimbFrameRate, PoleJumpHandOverHandAndSwing) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto make = [] { return unitWorld("l4_traprooms", {{14300, -21328, 6400}, glm::radians(90.0f)}); };
    const Script script = [](double t, const game::World&) {
        Cmd c;
        if (t < 0.34) c.dir = vec2(0, 1) * 1.0f, c.jump = true; // toward her heading (+Y)
        if (held(t, 3.4, 3.4)) c.dir = vec2(1, 0);
        if (held(t, 6.8, 2.0)) c.dir = vec2(0, 1);
        return c;
    };
    const Routes r(make, script, 11 * 60);
    EXPECT_EQ(r.ref().end().state, State::PoleHang);
    expectSame(r, 20);
}

// l2_cliffclimb: the hold-to-hold route of GameReal.CliffclimbIndependentOfRenderRate, now with the frame loop's key sampling, the
// stick filter and uneven frames. `pulseE`: Interact tapped every half second the whole way (tru.exe's free climb has no Interact
// move [I: PLAYER_CHART.md: nothing in the DICE states reads it]), which must not change the route.
struct CliffRoute {
    Trace trace;
    std::vector<int> holds;
};
CliffRoute cliffRoute(const Rate& rate, bool pulseE) {
    static const std::vector<int> plan = {21, 11, 38, 12, 7, 19, 17, 13, 18, 14, 16, 15, 6, 4, 40, 8, 3, 9, 5};
    auto w = unitWorld("l2_cliffclimb", {{-23835, -3600, 300}, glm::radians(90.0f)});
    size_t next = 1;
    CliffRoute r;
    const Script script = [&](double t, const game::World& world) {
        const auto& s = world.player().state();
        Cmd c;
        c.interact = pulseE && std::fmod(t, 0.5) < 0.07;
        if (s.state != State::Climb) {
            if (t < 1.0) c.dir = vec2(0, 1); // toward the rock (+Y)
            return c;
        }
        if (r.holds.empty() || r.holds.back() != s.climbHold) r.holds.push_back(s.climbHold);
        if (next < plan.size() && s.climbHold == plan[next] && !s.climbWarp) ++next;
        if (next < plan.size()) {
            const vec3 d = world.collision().markup[size_t(plan[next])].points[0] - world.collision().markup[size_t(s.climbHold)].points[0];
            const vec3 right = glm::normalize(glm::cross(-s.climbNormal, vec3(0, 0, 1)));
            const vec2 m = glm::normalize(vec2(glm::dot(d, right), d.z));
            // the stick (right, up) on the wall as a world direction: right along `right`, up = the screen's up on the wall (the camera looks at it)
            const float y = world.camera().yaw;
            c.dir = m.x * vec2(std::sin(y), -std::cos(y)) + m.y * vec2(std::cos(y), std::sin(y));
        } else {
            const float y = world.camera().yaw;
            c.dir = vec2(std::cos(y), std::sin(y));
            c.jump = s.clip == "DICE_B_Reach_up";
        }
        return c;
    };
    r.trace = drive(w, script, 60 * 70, rate); // ticks until the ledge at the top: capped
    return r;
}

TEST(ClimbFrameRate, FreeClimbRouteOnTheCliff) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto rs = rates();
    std::vector<CliffRoute> routes;
    for (const auto& rate : rs) routes.push_back(cliffRoute(rate, false));
    const CliffRoute& ref = routes[1];
    for (size_t i = 0; i < routes.size(); ++i) {
        SCOPED_TRACE(rs[i].name);
        EXPECT_EQ(routes[i].holds, ref.holds) << "the holds she passed";
        EXPECT_EQ(routes[i].trace.pops(), ref.trace.pops()) << "a root / pose jump at this rate only";
        EXPECT_LT(routes[i].trace.maxStep(), 400.0f) << "a tick moved her that far (teleport along the rock)";
        EXPECT_EQ(routes[i].trace.end().state, ref.trace.end().state);
    }
    EXPECT_GE(ref.holds.size(), 15u) << "the route climbed";
}

// E tapped all along the same route: the holds and the end are those of the route without it, at every rate.
TEST(ClimbFrameRate, InteractWhileFreeClimbingChangesNothing) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto rs = rates();
    const CliffRoute plain = cliffRoute(rateNamed(rs, "60Hz"), false);
    for (const auto& rate : rs) {
        SCOPED_TRACE(rate.name);
        const CliffRoute e = cliffRoute(rate, true);
        EXPECT_EQ(e.holds, plain.holds) << "the holds she passed";
        EXPECT_EQ(e.trace.end().state, plain.trace.end().state);
        EXPECT_EQ(e.trace.states(), plain.trace.states());
    }
}

// l3_main_bedroom ledge 973: the four hang jumps (left / right along the ledge, up, back) with a tap of Jump, at every rate.
TEST(ClimbFrameRate, HangJumpsLeftRightUpBack) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto make = [] { return unitWorld("l3_main_bedroom", {{-8457.1f, -4330.0f, 239.02f}, glm::radians(-90.0f)}); };
    const auto pre = [](game::World& w) {
        Actions jump;
        jump.jump = true;
        const auto& s = w.player().state();
        for (int t = 0; t < 200 && s.state != State::Hang; ++t) w.tick(t < 4 ? jump : Actions{});
        for (int t = 0; t < 70; ++t) w.tick({});
    };
    const struct { const char* name; vec2 dir; } dirs[] = {{"left", {1, 0}}, {"right", {-1, 0}}, {"up", {0, -1}}, {"back", {0, 1}}};
    for (const auto& d : dirs) {
        SCOPED_TRACE(d.name);
        const Script script = [&](double t, const game::World&) {
            Cmd c;
            if (t >= 0.10 && t < 0.60) c.dir = d.dir;
            c.jump = held(t, 0.35, 0.10);
            return c;
        };
        const Routes r(make, script, 4 * 60, pre);
        expectSame(r, 20);
    }
}

// ---- corners, hurdles, ladder jumps, pole fling, beams, long runs ----------------------------------------------------------

namespace {
// A ledge (markup 1) of the given polyline on a synthetic floor; ledgeHang() hangs her from it on segment 0 at `t`, her side -1
// (as GameReal.HangShimmyRoundCorners).
game::World ledgeWorld(std::vector<vec3> pts) {
    collision::CollisionMesh m;
    addQuad(m, {-4000, -4000, -2000}, {4000, -4000, -2000}, {4000, 4000, -2000}, {-4000, 4000, -2000});
    m.markup.push_back({1, 1, std::move(pts)});
    m.build();
    return game::World(std::move(m), anims(), {{0, 500, 0}, 0});
}
void ledgeHang(game::World& w, float t) {
    game::PlayerState st = w.player().state();
    st.state = State::Hang, st.ledge = 0, st.ledgeSeg = 0, st.ledgeT = t, st.ledgeSide = -1, st.vel = vec3(0);
    st.clip = "ledgeb_idle", st.loop = true, st.yaw = 0;
    w.restore(st, 0, -0.25f);
    w.tick({});
}
} // namespace

// Ledge corners, both ways round (GameReal.HangShimmyRoundCorners's route by wall clock): shimmy to the joint, the corner idle,
// the stick pushed round it, the next wall's idle. The same clips / states at every rate, no root jump at any rate alone.
TEST(ClimbFrameRate, HangCornersConcaveAndConvex) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    for (const bool concave : {false, true}) {
        SCOPED_TRACE(concave ? "concave" : "convex");
        const auto make = [&] { return ledgeWorld({{400, 1000, 1200}, {400, 0, 1200}, {concave ? -600.0f : 1400.0f, 0, 1200}}); };
        double cornerIdleSince = -1;
        const Script script = [&](double t, const game::World& w) {
            const auto& s = w.player().state();
            Cmd c;
            if (t < 0.05) cornerIdleSince = -1;
            const bool corner = s.clip.starts_with(concave ? "ledgeb_concave" : "ledgeb_convex");
            if (s.ledgeSeg == 0 && !corner) c.dir = vec2(0, -1); // shimmy to the joint
            if (corner && s.clip.ends_with("_idle")) {          // the corner idle, then right, round it
                if (cornerIdleSince < 0) cornerIdleSince = t;
                if (t > cornerIdleSince + 0.5) c.dir = vec2(std::sin(s.yaw), -std::cos(s.yaw));
            }
            return c;
        };
        const Routes r(make, script, 6 * 60, [](game::World& w) { ledgeHang(w, 700); });
        EXPECT_EQ(r.ref().end().state, State::Hang);
        {
            const auto c = r.ref().clips();
            EXPECT_TRUE(std::ranges::count(c, std::string("ledgeb_") + (concave ? "concave" : "convex") + "_right_phase2") > 0);
        }
        expectSame(r, 30);
    }
}

// l2_junglehub's 273-high wall (hurdle_low_over) and l4_pool's rock top (hurdle_down_low_50): run at them, the same hurdle and end.
TEST(ClimbFrameRate, HurdlesOverAndDown) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const struct { const char* unit; vec3 at; float yawDeg; int ticks; } cases[] = {{"l2_junglehub", {-9422.8f, 18174.8f, 4100}, -90, 120},
                                                                                    {"l4_pool", {-3993.2f, 4255.0f, 3100}, -47.7f, 90}};
    for (const auto& k : cases) {
        SCOPED_TRACE(k.unit);
        const float yaw = glm::radians(k.yawDeg);
        const auto make = [&] { return unitWorld(k.unit, {k.at, yaw}); };
        const Script script = [&](double, const game::World&) {
            Cmd c;
            c.dir = vec2(std::cos(yaw), std::sin(yaw));
            return c;
        };
        const Routes r(make, script, k.ticks);
        const auto clips = r.ref().clips();
        EXPECT_TRUE(std::ranges::any_of(clips, [](const std::string& c) { return c.starts_with("hurdle_"); })) << "no hurdle at 60 Hz";
        expectSame(r, 60);
    }
}

// The ladder's other jumps (l7_arctic_sea ladder 2044, rung 11): Jump off it with no stick (ladder_jump_back onto the beam behind),
// then with the stick to a side (ladder_jump_left / _right, or the lean), the press landing at every rate.
TEST(ClimbFrameRate, LadderJumpVariants) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto rungZ = [](int r) { return -17318.5f - 575.221f - 110.619f * float(r); };
    const auto make = [&] { return unitWorld("l7_arctic_sea", {{16513.6f - 79, -47420.7f + 110.619f, rungZ(11)}, glm::radians(-90.0f)}); };
    const auto pre = [](game::World& w) {
        const auto& s = w.player().state();
        Actions f;
        f.move.y = 1;
        for (int i = 0; i < 5 && s.state != State::Ladder; ++i) w.tick(f);
        for (int i = 0; i < 300 && s.clip != "ladder_idle"; ++i) w.tick({});
    };
    const struct { const char* name; vec2 dir; } ways[] = {{"back", {0, 0}}, {"left", {1, 0}}, {"right", {-1, 0}}, {"leanback", {0, 1}}};
    for (const auto& way : ways) {
        SCOPED_TRACE(way.name);
        const Script script = [&](double t, const game::World&) {
            Cmd c;
            c.dir = way.dir;
            c.jump = held(t, 0.3, 0.12);
            return c;
        };
        const Routes r(make, script, 4 * 60, pre);
        if (std::string(way.name) == "back") EXPECT_EQ(r.ref().end().state, State::Beam);
        expectSame(r, 40);
    }
}

// l4_traprooms pole fling (GameReal.TrapRoomsPoleFling by wall clock): jump to the pole, hang, Jump: the fling lands on the next pole.
TEST(ClimbFrameRate, PoleFlingToTheNextPole) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto make = [] { return unitWorld("l4_traprooms", {{14300, -21328, 6400}, glm::radians(90.0f)}); };
    const Script script = [](double t, const game::World&) {
        Cmd c;
        if (t < 2.1) c.dir = vec2(0, 1); // toward her heading (+Y)
        c.jump = t < 0.34 || held(t, 2.0, 0.1);
        return c;
    };
    const Routes r(make, script, 6 * 60);
    EXPECT_EQ(r.ref().end().state, State::PoleHang);
    EXPECT_EQ(r.ref().starts("HPole_JumpToHPole1"), 1);
    EXPECT_EQ(r.ref().starts("ng_inair_hpoleflip_stage1"), 1);
    expectSame(r, 30);
}

// l4_temple's balance beam 1079 (GameReal.TempleBalanceBeamWalkAndJump by wall clock): walk, jump, walk on to the far end.
TEST(ClimbFrameRate, BalanceBeamWalkJumpAndStop) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto make = [] { return unitWorld("l4_temple", {{-5500, -8099, 3100}, 0}); };
    const Script script = [](double t, const game::World&) {
        Cmd c;
        c.dir = vec2(0.3f, 0); // along the beam (+X)
        c.jump = held(t, 3.0, 0.1);
        return c;
    };
    const Routes r(make, script, 18 * 60);
    EXPECT_EQ(r.ref().end().state, State::Beam);
    EXPECT_NEAR(r.ref().end().pos.x, -3986 - 75, 4) << "stopped 75.18 short of the far end (Wine ch_beam_crouch_walk, as GameReal.TempleBalanceBeamWalkAndJump)";
    expectSame(r, 30);
}

// A 30 s shimmy along a long ledge at 30 / 60 / 144 Hz: the position never walks away from 60 Hz's (the clips' root motion
// is per tick; only the input's arrival can differ, by a frame, once).
TEST(ClimbFrameRate, LongShimmyDoesNotDrift) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto rs = rates();
    std::map<std::string, Trace> t;
    for (const char* n : {"60Hz", "30Hz", "144Hz"}) {
        auto w = ledgeWorld({{400, 30000, 1200}, {400, -30000, 1200}});
        ledgeHang(w, 30000);
        const Script script = [](double tt, const game::World&) {
            Cmd c;
            if (tt >= 0.1) c.dir = vec2(0, -1);
            return c;
        };
        t.emplace(n, drive(w, script, 30 * 60, rateNamed(rs, n)));
    }
    const Trace& ref = t.at("60Hz");
    ASSERT_EQ(ref.end().state, State::Shimmy);
    EXPECT_GT(glm::length(ref.end().pos - ref.s.front().pos), 5000) << "she shimmied the whole time";
    for (const char* n : {"30Hz", "144Hz"}) {
        SCOPED_TRACE(n);
        const Trace& tr = t.at(n);
        ASSERT_EQ(tr.s.size(), ref.s.size());
        for (const size_t at : {size_t(600), size_t(1200), tr.s.size() - 1}) EXPECT_LT(glm::length(tr.s[at].pos - ref.s[at].pos), 25) << "tick " << at;
        EXPECT_EQ(tr.end().state, ref.end().state);
    }
}

// Which hustle clip a press makes is the clip it lands in: ledgeb_idlertol (the shimmy's entry, 28 ticks) gives ledgeb_right_hustle2,
// the shimmy loop after it ledgeb_right_hustle. Where that edge lies in press time must not move with the render rate (it did not at
// 30 / 60 / 144 / 240 Hz to the 5 ms sampled, 75 Hz 10 ms later: the frame the stick and the press are seen in), so a press "at" the edge
// is one frame's phase at any rate and tru.exe's own per-frame read (0x483520 StickRateFilter_Update) has the same: it is not asserted exactly.
TEST(ClimbFrameRate, HustleEntryEdgeIsTheSameAtEveryRate) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto rs = rates();
    std::map<std::string, double> edge; // the first press time that makes the plain hustle
    for (const char* n : {"30Hz", "60Hz", "75Hz", "120Hz", "144Hz", "240Hz"}) {
        edge[n] = -1;
        for (double p = 0.40; p < 0.80 && edge[n] < 0; p += 0.005) {
            auto w = templeWorld();
            templeHang(w);
            const Script script = [p](double t, const game::World&) {
                Cmd c;
                c.dir = kTempleRight;
                c.interact = held(t, p, 0.07);
                return c;
            };
            const Trace tr = drive(w, script, 90, rateNamed(rs, n));
            if (tr.starts("ledgeb_right_hustle") && !tr.starts("ledgeb_right_hustle2")) edge[n] = p;
        }
    }
    for (const auto& [n, e] : edge) {
        SCOPED_TRACE(n);
        EXPECT_GT(e, 0) << "no press made the plain hustle";
        EXPECT_NEAR(e, edge["60Hz"], 0.016) << "the shimmy entry's edge moved with the render rate";
    }
}
