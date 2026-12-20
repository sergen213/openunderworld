// Lara's controller: state machine, root-motion locomotion, capsule collide-and-slide, ledges, beams, poles.
// Numbers and their provenance: docs/GAMEPLAY.md.
#include "game/Game.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <tuple>

namespace ou::game {

namespace {

constexpr float kPi = 3.14159265f;
// Swim turning, surface and under water (Player::swim, swimTurn). tru.exe under Wine (2026-11-16, Forward + Right /
// Left held, camera free; w2/WineMeasure/s1/swim-turn.txt, s2/under-turn.txt, heading +0x38 yaw against the camera's
// view line): her heading's angle off the view line runs to the stick's angle at a constant 3.3 deg a 33 ms sample -
// 97..101 deg/s on the press and 101..103 deg/s on the release, while her world turn rate goes 96 -> 118 deg/s on the
// press (the camera follows her) and 57 -> 92 deg/s on the release (it is still swinging the other way): the turn is
// relative to the view, at the run loop's 1.755 rad/s (Tuning::runTurnRate, the same chart steering [I]). On top, she
// turns at most kSwimTurnAccel / her speed rad/s in the world: with the camera turning after her the press tops out at
// 118..123 deg/s at 1290..1340 units/s while the angle off the view falls behind its 100 deg/s (camfollow-wine/
// turn1.txt: 117.5 deg/s at full speed 1348.6) [O-runtime; the 1 / speed form [I]]. The view line is the look point's
// (World::stickYaw, camera +0x160 lookVector), which trails the camera-to-pivot line in a turn: the circle settles 44.5 deg off the
// view, 42.1 off that line (Wine 2026-11-20, w2/Swim9/s3, s4).
constexpr float kSwimTurnRate = 1.755f, kSwimTurnAccel = 2765.0f;
// tru.exe 0x755A00 PSCAF_AnalogLocomotionVelocity_Update: the swim velocity moves this share of the way to heading x swim speed every 30 Hz frame (lara.drm
// player data +0x240 turnRate = 0.25, passed with the difference to 0x6E6FE0 Controller_SetParams for the controller 0xFAE030 g_SwimVelocityController). In a steady
// turn at w rad/s the velocity trails the heading by atan(w / 8.63): Wine 5.4 deg at 46.5 deg/s (surface), 5.6 at 48.2
// (under water), up to 12.8 still rising in the 118 deg/s press [O; O-runtime].
constexpr float kSwimVelocityBlend = 0.25f;
// Under-water steering (Player::swim): how far above the camera's root-to-camera pitch she swims, and the pitches
// between which that lead falls to nothing [O-runtime fit, Wine trace under1.txt].
constexpr float kSwimSteerLead = 9.2f * kPi / 180, kSwimSteerLo = -14.0f * kPi / 180, kSwimSteerHi = 8.5f * kPi / 180;
// Poles, tru.exe under Wine (2026-11-06, docs/GAMEPLAY.md "Poles"): the catch hands over to the idle
// hang after kPoleAttachIdle; q17/q33's take-off (73.72 forward, 52.10 up a 30 Hz frame, lara.drm query
// table); a targeted fling reaches its target kFlingFrames (30 Hz) after leaving; across -> along turns in 0.30 s.
constexpr float kPoleAttachIdle = 0.83f; // attach: clip time (Hpole_perp_attach_M starts at frame 4)
constexpr float kFlingForward = 73.72f * 30.0f, kFlingUp = 52.10f * 30.0f, kFlingFrames = 23.5f;
constexpr float kPerpToParaRate = 1.5f / 0.30f;
// Standing on a pole: the root kPoleTopRise over its axis (hpole_to_perch 638.4 up from the hang, hands 619.4 over its
// root; Wine l4_traprooms 1336: 19.9) [O]; landing on it from the air within kPoleTopLand of the axis [I].
constexpr float kPoleTopRise = 19.0f, kPoleTopLand = 40.0f;
constexpr float kSkin = 1.0f;       // gap kept to surfaces after a sweep, units
constexpr float kEdgePush = 200.0f; // units/s: a capsule resting on an edge corner slides off at least this fast [I]
// Balance beams off balance (docs/GAMEPLAY.md "Balance beams"). The about-to-fall states' balance tuning [O]: lara.drm
// objdata +0xF88 balanceTuning401 (the record 0x72A430 Balance_GetTuningBlock picks for state property 0x209 = 0x191, chart S895 / S896): tolerance 15 and fall
// angle 100 degrees, wiggle filter (smoothing 0.35, period 10 frames, penalty 1), grace 20 frames, not-improving 30,
// unbalanced 45, recovery 2 and full-lean 10 frames, flags 3 (bit 0: re-aim the sway on recovery, bit 1: the side
// holds once leaning); its sway rates are 0 (no sway). Objdata +0xE94 balanceFlags bit 3 is set: the fall flag needs a full lean.
// Lean target = 2 x the weight + 2 x the unbalanced time (objdata +0xE78 leanWeightScale / +0xE7C leanUnbalancedTimeScale = 2, 2) [O]; ours divides that time
// by 30 frames and moves the lean 0.1 a frame (the record's +0x28) [I: the exe's spring 0x7431F1..0x7437D5 in BalanceController_Update is not
// reproduced]. Frames are tru.exe's 30 Hz ones (gameTracker_timeMult).
struct BalanceTuning {
    float tol, fall, smooth, period, penalty, grace, notImprove, unbal, recover, full, leanRate, leanTime;
    bool sideLock;
};
constexpr BalanceTuning kAboutFall{0.2617994f, 1.7453293f, 0.35f, 10, 1, 20, 30, 45, 2, 10, 0.1f, 30, true};
constexpr float kBeamTipFrames = 45; // ours [I]: the stick held across the beam this long tips her (the record's 45)
// Falling off: tru.exe's fall states (S890 / S893, action 416 = 0x76D4D0 PSCAF_BeamFallSearchLedge_Update) run query 64 from her root moved 47.4075
// to the fall side (prop 912 = 452: +90 degrees, 453: -90) [O]; q64: 0.32 out + 0.32 up a frame, falling, gravity
// 5.72443, cone 90 degrees, from frame 1 [O-data]; a ledge (markup flag 610) found -> bbeam_fall_<side> then the
// ledge hang (S526 / S527), none -> bbeam_fall_<side>_no_ledge then the fall (S894 -> S1012) [O-data].
constexpr float kBeamFallOffset = 47.4075f, kBeamFallQueryV = 0.32f;
constexpr float kBeamCatchFrames = 10, kBeamCatchReach = 200; // ours [I]: catches the clip can carry her to

float wrapAngle(float a) {
    a = std::fmod(a + kPi, 2 * kPi);
    return (a < 0 ? a + 2 * kPi : a) - kPi;
}
float approachAngle(float from, float to, float maxStep) {
    const float d = wrapAngle(to - from);
    return wrapAngle(from + std::clamp(d, -maxStep, maxStep));
}
vec2 xy(vec3 v) { return {v.x, v.y}; }
float yawOf(vec2 d) { return std::atan2(d.y, d.x); }
// Model-space vector -> world for heading `yaw` (model -Y = forward).
vec3 rotYaw(float yaw, vec3 m) {
    const float c = std::cos(yaw + kPi / 2), s = std::sin(yaw + kPi / 2);
    return {c * m.x - s * m.y, s * m.x + c * m.y, m.z};
}

// Root segment channels [first, first + 3) of `c` at unbounded time `t` (see rootTranslation).
vec3 rootChannels(const anim::Clip& c, double t, bool loop, int first) {
    if (c.tracks.empty() || c.keyCount == 0 || c.timePerKey == 0) return vec3(0);
    const auto& tr = c.tracks[0];
    const int n = c.keyCount;
    auto raw = [&](int i) {
        vec3 v(0);
        for (int a = 0; a < 3; ++a)
            if (!tr[size_t(first + a)].empty()) v[a] = tr[size_t(first + a)][size_t(i)];
        return v;
    };
    // Rotation keys take the short way round between keys: bbeam_walk_turn180's root Z keys run 1.927 -> -3.142 (its
    // 180 stored as -180), which Wine plays as +17.4 deg a tick into S935's 90 (ch_beam_walk_back_rng t278..t282), not
    // -72.6 a tick the long way back [O-runtime]. Unwrapped cumulatively so the cycle and the end value agree.
    const bool rot = first == anim::RotX;
    auto key = [&](int i) {
        if (!rot) return raw(i);
        vec3 v = raw(0), p = v;
        for (int j = 1; j <= i; ++j) {
            const vec3 q = raw(j);
            for (int a = 0; a < 3; ++a) v[a] += wrapAngle(q[a] - p[a]);
            p = q;
        }
        return v;
    };
    const double dur = c.durationSeconds();
    double cycles = 0;
    if (loop) {
        cycles = std::floor(t / dur);
        t -= cycles * dur;
    } else {
        t = std::clamp(t, 0.0, dur);
    }
    const vec3 first0 = key(0), last = key(n - 1);
    // Cycle displacement: n key intervals per loop (the seam interval runs last -> first), each the average step.
    const vec3 cycle = n > 1 ? (last - first0) * (float(n) / float(n - 1)) : vec3(0);
    const double u = t * anim::kTimeUnitsPerSecond / c.timePerKey;
    const int k = int(std::floor(u));
    if (k >= n) return last + cycle * float(cycles);
    const vec3 b = key(k), a = k > 0 ? key(k - 1) : loop ? last - cycle : first0;
    return glm::mix(a, b, float(u - k)) + cycle * float(cycles);
}
// Root yaw (segment 0 axis-angle Z; turn clips rotate about Z only) at unbounded time `t`.
float rootYaw(const anim::Clip& c, double t, bool loop) { return rootChannels(c, t, loop, anim::RotX).z; }

// ---- markup polylines (x/y geometry; z interpolated along the segment) ----
float segLen(const collision::Markup& m, int seg) { return glm::length(xy(m.points[size_t(seg) + 1] - m.points[size_t(seg)])); }
vec2 segDir(const collision::Markup& m, int seg) {
    const vec2 d = xy(m.points[size_t(seg) + 1] - m.points[size_t(seg)]);
    const float l = glm::length(d);
    return l > 1e-4f ? d / l : vec2(1, 0);
}
vec3 pointOn(const collision::Markup& m, int seg, float t) {
    const float len = segLen(m, seg);
    return glm::mix(m.points[size_t(seg)], m.points[size_t(seg) + 1], len > 1e-4f ? t / len : 0.0f);
}
struct OnLine {
    int seg = -1;
    float t = 0, u = 0; // clamped / unclamped distance along the segment
    vec3 q{0};
    float dist = 1e30f; // x/y
};
OnLine closestOn(const collision::Markup& m, vec3 p) {
    OnLine best;
    for (size_t s = 0; s + 1 < m.points.size(); ++s) {
        const float len = segLen(m, int(s));
        if (len < 1e-2f) continue;
        const float u = glm::dot(xy(p - m.points[s]), segDir(m, int(s)));
        const float t = std::clamp(u, 0.0f, len);
        const vec3 q = pointOn(m, int(s), t);
        const float d = glm::length(xy(p - q));
        if (d < best.dist) best = {int(s), t, u, q, d};
    }
    return best;
}
// The length of the polyline still ahead of (seg, t) walking away from its first point (side > 0) or toward it.
float beamRemaining(const collision::Markup& m, int seg, float t, float side, bool stopAtCorner = false) {
    const int step = side > 0 ? 1 : -1;
    float r = side > 0 ? segLen(m, seg) - t : t;
    for (int i = seg + step; i >= 0 && size_t(i) + 1 < m.points.size(); i += step) {
        if (stopAtCorner) { // 0x5C9170 Markup_ClassifyVertexCorner
            const vec2 a = segDir(m, i - step), b = segDir(m, i);
            if (std::abs(a.x * b.y - a.y * b.x) > 0.5f) break;
        }
        r += segLen(m, i);
    }
    return r;
}
constexpr float kBeamJumpUpVz = 1611.8f;   // Wine s19_sprint S295: the beam's vertical jump (units/s)
constexpr float kBeamStopDist = 100.0f;    // [I] Player::beam: the walk / sprint stops this far from a beam's open end
constexpr float kBeamSprintRate = 0.8064f; // Wine s19_sprint: the sprint layer's rate (c0 +0x50)
// Moves (seg, t) by `ds` along the polyline, crossing joints; true if it stopped at an end.
bool moveAlong(const collision::Markup& m, int& seg, float& t, float ds, float* remaining = nullptr) {
    t += ds;
    while (t > segLen(m, seg) && size_t(seg) + 2 < m.points.size()) t -= segLen(m, seg++);
    while (t < 0 && seg > 0) t += segLen(m, --seg);
    const float len = segLen(m, seg);
    const bool end = t < 0 || t > len;
    const float clamped = std::clamp(t, 0.0f, len);
    if (remaining) *remaining = t - clamped;
    t = clamped;
    return end;
}
bool isPole(const collision::Markup& m) { return m.type == 4 || m.type == 6; } // pole, horizpole (MUD 0x8000000 / 0x2000000)
// The hang side of a ledge (out = segment normal * side) drops more than 200 within 240 units of the line:
// somewhere to hang. Ledge lines can sit well inside the collision top (l4_pool 1253 by up to ~180), and
// platform-edge ledges must not be hung from the platform side.
bool openBelow(const collision::CollisionMesh& col, const collision::Markup& m, int seg, float t, float side) {
    const vec3 q = pointOn(m, seg, t);
    const vec2 dir = segDir(m, seg), out = vec2(-dir.y, dir.x) * side;
    for (float k = 40; k <= 240; k += 40) {
        const auto g = col.groundProbe(vec3(xy(q) + out * k, q.z + 50), 250);
        if (!g || g->point.z <= q.z - 200) return true;
    }
    return false;
}
// tru.exe's jump-to-target solver 0x73EDC0 Player_ReaimJumpToTarget: the velocity that carries the root by `delta` in `time` under gravity g.
vec3 jumpVelocity(vec3 delta, float time, float g) { return vec3(xy(delta), delta.z + 0.5f * g * time * time) / time; }
// 0x73EDC0 Player_ReaimJumpToTarget with the velocity she has: corrected by the miss of her ballistic arc at `target` after `time`, divided by
// the time; only while she is under the speed limit, and the result clamped to it (0x73EE2F..0x73EE51 in Player_ReaimJumpToTarget: the jump
// query's +0xD4 speedLimit when positive, else player data +0xC10; every query record of lara.drm has -1 there, +0xC10 =
// 18963.34 units a 30 Hz frame; 0x73EFA0..0x73EFD6 (same function) normalise x limit) [O-data, decomp]. The limit is never reached
// by a jump.
constexpr float kAimSpeedLimit = 18963.338f * 30.0f; // units/s
vec3 aimVelocity(vec3 v, vec3 pos, vec3 target, float time, float g) {
    if (time <= 0 || glm::dot(v, v) >= kAimSpeedLimit * kAimSpeedLimit) return v;
    const vec3 miss = target - (pos + v * time + vec3(0, 0, -0.5f * g * time * time));
    const vec3 out = v + miss / time;
    return glm::dot(out, out) > kAimSpeedLimit * kAimSpeedLimit ? glm::normalize(out) * kAimSpeedLimit : out;
}

// PC 0x72B5C0 refines flight after the take-off clip. For a distant grip the
// rising root can pass its height immediately, long before she can catch it.
float refinedFlightTime(vec3 delta, float vz, float gravity, const MarkupProfile::Flight& flight) {
    const float disc = vz * vz - 2 * gravity * delta.z;
    const float root = std::sqrt(std::max(disc, 0.0f));
    const float time = disc < 0 ? std::sqrt(2 * delta.z / gravity)
                     : glm::length(xy(delta)) < flight.flatReach && vz > root ? (vz - root) / gravity
                                                                              : (vz + root) / gravity;
    return std::max(flight.minFrames / 30.0f, time);
}

// S533 aligns to the ledge normal, not the idle clip's hand centroid.
// Keep that target through S445 so the next release starts at the same depth.
constexpr float kBracedDepth = 161.19f, kBracedHeight = 493.84f; // 0x74ED30 + settled root motion (ChartShadow)
bool bracedIdle(std::string_view clip) { return clip == "ledgeb_idle" || clip == "ledgeB_idleB"; }
bool aimedDrop(const PlayerState& s) {
    return s.jumpQuery == 44 && s.aimMarkup >= 0 &&
           (s.state == State::Fall || (s.state == State::Hang && s.ledge == s.aimMarkup &&
                                      (s.clip == "ledgeb_attach_M" || bracedIdle(s.clip))));
}

// S1037: straight braced drop. Pattern 1461, joint 107 has constant translations
// in M/D and FM/FD; the side weight is zero. 0x751D10 subtracts the sampled
// offset (+A50), 0x751FC0 repeats the solve +C22 times. Units: 30 Hz frames.
constexpr float kDropDownSpeed = 63.211128f, kDropFlatSpeed = 632.111267f; // q44 +DC/+E4
vec2 bracedOffset(float speed, float downWeight) {
    constexpr vec2 middle(167.50650f, 493.03799f), down(142.22250f, 284.44501f);
    constexpr vec2 farMiddle(276.93021f, 444.52515f), farDown(268.64252f, 158.02501f);
    const float far = std::min(1.0f, std::abs(speed) / kDropFlatSpeed);
    return glm::mix(glm::mix(middle, farMiddle, far), glm::mix(down, farDown, far), downWeight);
}

struct DropFlight { vec3 velocity; float seconds; };
DropFlight bracedDrop(const MarkupProfile& p, float descent, vec3 forward, float gravity) {
    const float g = gravity / (30.0f * 30.0f);
    float vz = p.velocity.z, speed = 0, frames = 0;
    // Straight release starts in D [I]. Subsequent box weights use velocity
    // at impact, not height: 0x74D810 -> 0x744710. At 237 down the first
    // solve hits the eight-frame minimum and launches upward, unlike 632 down.
    float downWeight = 1;
    for (int pass = 0; pass < 4; ++pass) {
        const vec2 offset = bracedOffset(speed, downWeight);
        const float dz = kBracedHeight - descent - offset.y;
        frames = refinedFlightTime(vec3(0, 0, dz), vz * 30, gravity, p.flight) * 30;
        speed = (kBracedDepth - offset.x) / frames;
        vz = dz / frames + 0.5f * g * frames;
        downWeight = std::clamp((g * frames - vz) / kDropDownSpeed, 0.0f, 1.0f);
    }
    return {(forward * speed + vec3(0, 0, vz)) * 30.0f, frames / 30};
}

bool swanClip(std::string_view c) { return c.starts_with("ng_inair_swan_stage"); }
bool swimSprintClip(std::string_view c) { return c == "swim_surface_sprint_forward" || c == "swim_submerged_sprint"; }
bool swimExhaustedClip(std::string_view c) { return c == "swim_surface_exhausted" || c == "swim_submerged_exhausted"; }
// Take-off clips of hang leaps whose root motion (and turn) plays before the launch (the wall-hug ones: lara.drm
// S272 / S273 / S274 / S1258, Traverse.cpp Player::wallHugJump); a ladder's jump back waits its clip out too (Wine
// ladder/lad_a234_jump_back: press 170, S294 launch 184, the root already turned and moved by then) [O-runtime].
bool hangTakeOff(std::string_view c) {
    return c == "ledgeb_jump_back" || c == "ladder_jump_back" || c == "ledgeb_jump_right" || c == "ledgeb_jump_right_from_antic" || c == "ladder_jump_left" ||
           c == "ladder_jump_right" || c == "Wall_Hug_Jump_Forward" || c == "Wall_Hug_jump_left" || c == "Wall_hug_Jump_Up_Twist" ||
           c == "hpole_perch_Jump_up" || c == "hpole_perch_Jump_left" || c == "hpole_perch_Jump_right"; // the pole top's (S676 / S684 / S685)
}

} // namespace

std::string_view stateName(State s) {
    static constexpr std::string_view k[] = {"idle", "walk", "run", "stop", "turn", "jumpprep", "jump",
                                             "fall", "land", "hang", "shimmy", "climbup", "swimsplash",
                                             "swimtread", "swimsurface", "swimdive", "swimunder", "surfacing",
                                             "swimclimbout", "dead", "crouch", "roll", "slide", "beam", "droptohang",
                                             "hangjump", "polehang", "climb", "ladder", "perch", "pillar", "grapplethrow",
                                             "grappleswing", "hit", "railslide", "grapplepull", "vehicle", "grapplerappel",
                                             "use", "block", "wallhug", "walljump", "swimdodge", "melee", "knocked"};
    return size_t(s) < std::size(k) ? k[size_t(s)] : "unknown";
}

const anim::Clip* AnimLibrary::find(std::string_view name) const {
    const auto it = clips.find(name);
    return it == clips.end() ? nullptr : &it->second;
}

std::optional<vec3> AnimLibrary::handsAt(const anim::Clip& clip, double t) const {
    if (skeleton.bones.size() <= 80) return std::nullopt;
    auto local = anim::sample(clip, skeleton, t, false);
    local[0] = anim::bindPose(skeleton)[0]; // as rendered: root motion lives in the player position
    const auto w = anim::worldMatrices(skeleton, local);
    return (vec3(w[55][3]) + vec3(w[80][3])) * 0.5f;
}

std::optional<vec3> AnimLibrary::boneAt(const anim::Clip& clip, double t, size_t bone) const {
    if (skeleton.bones.size() <= bone) return std::nullopt;
    auto local = anim::sample(clip, skeleton, t, false);
    local[0] = anim::bindPose(skeleton)[0]; // as rendered: root motion lives in the player position
    return vec3(anim::worldMatrices(skeleton, local)[bone][3]);
}

vec3 rootTranslation(const anim::Clip& c, double t, bool loop) { return rootChannels(c, t, loop, anim::TransX); }

Player::Player(const collision::CollisionMesh& col, const AnimLibrary& anims, Tuning tuning)
    : col_(col), anims_(anims), t_(tuning) {}

glm::mat4 Player::modelMatrix(vec3 pos, float yaw, float pitch, float roll) const {
    // Model -Y is forward: rotate by yaw + 90 degrees about Z; pitch raises -Y towards +Z (about model X); roll lowers +X
    // (about model Y).
    glm::mat4 m = glm::rotate(glm::translate(glm::mat4(1), pos), yaw + kPi / 2, vec3(0, 0, 1));
    if (pitch != 0) m = glm::rotate(m, -pitch, vec3(1, 0, 0));
    return roll == 0 ? m : glm::rotate(m, roll, vec3(0, 1, 0));
}

vec3 Player::forward() const { return {std::cos(s_.yaw), std::sin(s_.yaw), 0}; }

vec3 Player::toWorld(vec3 m) const { return rotYaw(s_.yaw, m); }

float Player::capHeight() const {
    return s_.state == State::Crouch || s_.state == State::Roll ? t_.crouchHeight : t_.capsuleTop;
}

// Room to stand up: the crouched capsule swept up to the standing height hits nothing [I: the chart's
// PSCCF_LowCeiling 0x1F7 test is not decoded].
bool Player::roomToStand() const {
    return !col_.sweepCapsule(s_.pos + vec3(0, 0, t_.stepUp + t_.radius), s_.pos + vec3(0, 0, t_.crouchHeight - t_.radius), t_.radius,
                              vec3(0, 0, t_.capsuleTop - t_.crouchHeight));
}

std::optional<float> Player::floorBelow(float maxDrop) const {
    if (const auto g = col_.groundProbe(s_.pos + vec3(0, 0, t_.stepUp), t_.stepUp + maxDrop); g && g->normal.z >= t_.slideMinNormalZ)
        return g->point.z;
    return std::nullopt;
}

void Player::play(std::string_view clip, bool loop, float rate, bool mirror) {
    if (s_.clip == clip && s_.loop == loop && s_.clipRate == rate && s_.mirror == mirror) return;
    // A new clip starts at the original request's start frame (clipBlend); swapping between the looping
    // gaits of one blend space keeps the stride phase instead (walk and run line up at phase 0).
    double t = 0;
    if (s_.clip != clip) {
        const auto gait = [](std::string_view n) {
            return n == "ng_walk" || n == "ng_run" || n == "sprint_loop" ? 1 : n == "swim_sub" || n == "swim_sub_up" || n == "swim_sub_down" ? 2 : 0;
        };
        const anim::Clip *from = anims_.find(s_.clip), *to = anims_.find(clip);
        t = from && to && s_.loop && loop && gait(clip) && gait(clip) == gait(s_.clip)
                ? anim::syncedStartTime(*from, s_.clipTime, *to)
                : clipBlend(s_.clip, clip).startSeconds;
    }
    s_.clip = clip;
    s_.loop = loop;
    s_.clipRate = rate;
    s_.mirror = mirror;
    s_.clipTime = s_.clipStart = t;
    ++s_.clipSerial;
    s_.clipMix.clear();
    s_.mix = 0;
    s_.blendClips.clear(), s_.blendWeights.clear();
}

void Player::playMix(std::string_view clip, std::string_view other, float mix) {
    play(clip, false);
    if (mix <= 0 || !anims_.find(other)) return;
    s_.clipMix = other;
    s_.mix = std::min(mix, 1.0f);
}

// Root motion of the clip between t0 and t1, its blend-space partner phase-synced and weighted in.
static vec3 rootDelta(const AnimLibrary& anims, const PlayerState& s, const anim::Clip& c, double t0, double t1) {
    // Braced shimmy requests 956, 964..968 have a three-frame mode-0 blend from
    // the origin. Wine hustle_inside: 967 moves 4.85 per tick, not four still ticks
    // followed by a lurch. Dropping key zero also loses 13.33 per hustle.
    constexpr double shimmyBlend = 3.0 / 30.0;
    const bool shimmy = s.state == State::Shimmy && !s.loop && t0 < shimmyBlend && s.clip.starts_with("ledgeb_");
    if (shimmy || s.clip == "perch_jump_forward" || s.clip.starts_with("hpole_perch_to_top_run") ||
        (s.state == State::Beam && s.clip == "bbeam_somersault_forward")) {
        // Requests 663, 1300, 1301 and 161 blend to the first in-motion sample,
        // including the nonzero first key. Subtracting key 0 loses 30.490 on 663.
        const double blend = shimmy ? shimmyBlend : clipBlend({}, s.clip).blendSeconds;
        const auto root = [&](double t) {
            if (t >= blend) return rootTranslation(c, t, false);
            return rootTranslation(c, blend, false) * float(std::max(t, 0.0) / blend);
        };
        vec3 d = root(t1) - root(t0);
        if (shimmy && s.mirror) d.x = -d.x;
        return d;
    }
    vec3 d = rootTranslation(c, t1, s.loop) - rootTranslation(c, t0, s.loop);
    if (!s.blendWeights.empty()) {
        // The anim layer blend (chart drive): each sub-layer's root motion at its phase-synced time, weighted as its pose
        // (anim::layerBlendWeights) and normalised [I: tru.exe takes the blended pose's root, 0x4385A0 AnimLayer_UpdateBlend -> 0x4361C0 Anim_AccumulateBlendedPose].
        vec3 sum = s.blendWeights[0] * d;
        float total = s.blendWeights[0];
        for (size_t i = 1; i < s.blendWeights.size() && i <= s.blendClips.size(); ++i) {
            const anim::Clip* m = s.blendWeights[i] > 0 ? anims.find(s.blendClips[i - 1]) : nullptr;
            if (!m) continue;
            const double a = anim::partnerTime(c, *m, t0), b = anim::partnerTime(c, *m, t1);
            sum += s.blendWeights[i] * (rootTranslation(*m, b, s.loop) - rootTranslation(*m, a, s.loop));
            total += s.blendWeights[i];
        }
        if (total > 0) d = sum / total;
    } else if (const anim::Clip* m = s.mix > 0 ? anims.find(s.clipMix) : nullptr) {
        const double k = m->durationSeconds() / c.durationSeconds();
        d = glm::mix(d, rootTranslation(*m, t1 * k, s.loop) - rootTranslation(*m, t0 * k, s.loop), s.mix);
    }
    if (s.mirror) d.x = -d.x; // tru.exe 0x441FB0 AnimLayer_StartClip: a mirrored request's root translation x negated
    return d;
}

// S533 plays pattern 952 on the U layer's 16-frame clock. The first tick
// already contributes to its four-frame blend; align the clip end to the grip.
static vec3 bracedCatch(const AnimLibrary& anims, const PlayerState& s, vec3 to, float yaw, float dt) {
    const double elapsed = s.clipTime - s.clipStart + dt;
    const auto& clip = *anims.find(s.clip);
    const double end = clip.durationSeconds();
    const vec3 remaining = rootDelta(anims, s, clip, elapsed * (30.0 / 16) * end, end);
    return glm::mix(s.climbFrom, to - rotYaw(yaw, remaining), std::min(1.0f, float(elapsed) * (30.0f / 4)));
}

std::optional<std::pair<vec3, float>> Player::rootSpan(std::string_view clip, double t0, double t1, bool mirror) const {
    const anim::Clip* c = anims_.find(clip);
    if (!c) return std::nullopt;
    const double d = c->durationSeconds();
    t0 = std::clamp(t0, 0.0, d), t1 = std::clamp(t1, 0.0, d);
    vec3 r = rootTranslation(*c, t1, false) - rootTranslation(*c, t0, false);
    float turn = rootYaw(*c, t1, false) - rootYaw(*c, t0, false);
    if (mirror) r.x = -r.x, turn = -turn;
    return std::pair{r, turn};
}

std::optional<std::pair<vec3, float>> Player::clipAlign(std::string_view clip, bool mirror) const {
    const anim::Clip* c = anims_.find(clip);
    if (!c) return std::nullopt;
    vec3 r(c->alignPos[0], c->alignPos[1], c->alignPos[2]);
    float turn = c->alignRot[2];
    if (mirror) r.x = -r.x, turn = -turn;
    return std::pair{r, turn};
}

vec3 Player::rootLeft() const {
    const anim::Clip* c = anims_.find(s_.clip);
    return c ? rootDelta(anims_, s_, *c, s_.clipTime, c->durationSeconds()) : vec3(0);
}

bool Player::clipDone() const {
    const anim::Clip* c = anims_.find(s_.clip);
    return !c || (!s_.loop && s_.clipTime >= c->durationSeconds());
}

vec3 Player::advanceClip(float dt) {
    const anim::Clip* c = anims_.find(s_.clip);
    if (!c) return vec3(0);
    const double t0 = s_.clipTime;
    double t1 = t0 + double(s_.clipRate) * dt;
    // A request's lead (clipBlend: a negative start) holds the clip at its first frame until the time reaches 0.
    if (!s_.loop) t1 = std::clamp(t1, std::min(t0, 0.0), c->durationSeconds());
    s_.clipTime = t1;
    return rootDelta(anims_, s_, *c, t0, t1);
}

// Clips that turn the root (drop_to_ledgeb, bbeam_walk_turn180, ledgeb_jump_back): the yaw carries the root's
// Z rotation (the pose is rendered with the root at bind), and the root translation is in the frame the clip
// started in (yaw minus the rotation so far).
vec3 Player::advanceRoot(float dt) {
    const anim::Clip* c = anims_.find(s_.clip);
    const double t0 = s_.clipTime;
    const vec3 d = advanceClip(dt);
    if (!c) return vec3(0);
    // A mirrored request turns the other way: tru.exe negates the root quaternion's y / z (0x441FB0 AnimLayer_StartClip: 0x442786 /
    // 0x44278E fchs), i.e. the yaw.
    const float k = s_.mirror ? -1.0f : 1.0f;
    const double blend = s_.clip.starts_with("hpole_perch_to_top_run") ? clipBlend({}, s_.clip).blendSeconds : 0;
    const auto yaw = [&](double t) {
        return t < blend && blend > 0 ? rootYaw(*c, blend, false) * float(t / blend) : rootYaw(*c, t, s_.loop);
    };
    const float base = s_.yaw - k * yaw(t0);
    s_.yaw = wrapAngle(base + k * yaw(s_.clipTime));
    return rotYaw(base, d);
}

void Player::spawn(vec3 feet, float yaw) {
    s_ = PlayerState{};
    ++placements_;
    s_.pos = feet;
    s_.yaw = yaw;
    // tru.exe 0x5D40C0 LEVEL_SpawnPlayerAtCheckpoint -> 0x698180 Checkpoint_PlacePlayerAtIntro births her on the intro's position. Ours drops a dry spawn onto the floor under it
    // (intros sit on or a little in their floor) [I]; one under water further than a step above the floor stays where
    // it is, as the original's does: tru.exe under Wine, l1_seafloor checkpoint 234 (803 over the sea floor), born
    // swimming there and settling 13 units in 0.9 s (BUGS OU-SAV-002).
    const auto g = col_.groundProbe(feet + vec3(0, 0, t_.stepUp), t_.stepUp + 1000.0f);
    const int w = waterAt(feet);
    const bool afloat = w >= 0 && feet.z < waterSurface(col_.markup[size_t(w)], vec2(feet), waveSeconds_) - t_.swimSurfaceDepth &&
                        (!g || feet.z - g->point.z > t_.stepDown);
    if (g && !afloat) s_.pos.z = g->point.z;
    s_.fallStartZ = s_.pos.z;
    play("ng_idle", true);
}

void Player::die(std::string_view clip) {
    s_.state = State::Dead;
    s_.vel = vec3(0);
    if (!clip.empty()) play(clip, false);
}

void Player::hitReact(std::string_view clip, bool mirror) {
    s_.state = State::Hit;
    s_.vel = vec3(0);
    s_.clip.clear(); // restart even when the same reaction is playing
    play(clip, false, 1, mirror);
}

bool Player::canInteract() const {
    using enum State;
    const State s = s_.state;
    return s_.water < 0 && (s == Idle || s == Walk || s == Run || s == Stop || s == Turn || s == Land || s == Crouch);
}

bool Player::use(std::string_view clip, vec3 pos, float yaw, float settle, int startFrame) {
    if ((!canInteract() && !approachDone()) || !anims_.find(clip)) return false;
    walkUp_ = {};
    s_.state = State::Use;
    s_.vel = vec3(0);
    if (const anim::Clip* c = settle < 0 ? anims_.find(clip) : nullptr)
        settle = float(c->durationSeconds()) - float(startFrame) / 30.0f;
    settle_ = {pos, yaw, settle};
    if (settle <= 0) s_.pos = pos, s_.yaw = yaw;
    s_.clip.clear(), s_.clipMix.clear(), s_.mix = 0;
    play(clip, false);
    if (startFrame) s_.clipTime = s_.clipStart = double(startFrame) / 30.0;
    return true;
}

// The walk-up (lara.drm chart, tru.exe; docs/GAMEPLAY.md "Walking up to a switch"). Interact on a use record: S38 T66 -> S1390,
// whose action 1409 gives the walk-up 3.5 s; S1390 goes on to the use (T2300 -> S1413 -> S1411) once she is within the
// record's useDistance of the stand point (0x72CB70 PSCCF_EngagementInRange) and faces its facing within its tolerance (0x738F50 PSCCF_EngagementFacing), else to S1392
// (through S1393 when only the facing is off). S1392 plays anim-graph node 173: 0x7389D0 EngagementAnim_SelectBestEntry_guess picks one of
// its 20 entries (one or two engagement clips) and action 231 (0x75F470 PSCAF_AlignToTarget_StartAlign -> 0x43E480 AnimLayer_SetAlignTargetPosRot) warps it onto the stand
// point and the aimed yaw; when it ends S1394 -> S1390 tests again [O decomp]. The aimed yaw is the direction to the
// point from where she pressed (+0xF0), the record's facing once S1393's exit (action 1407) copies it (+0x100) [O decomp;
// Wine l3_main_bedroom switch 4525 d250l40: the first turn ends at -105.4, the direction to the point, not the facing].
namespace {
struct WalkUpEntry { const char* a; const char* b; bool mirror; };
// lara.drm anim-graph node 173's entries in order (requests 1235..1245, flag 16 = mirrored) [O data]
constexpr WalkUpEntry kWalkUpEntries[] = {
    {"engagement_90_left", nullptr, false}, {"engagement_90_left", nullptr, true}, {"engagement_180_left", nullptr, false},
    {"engagement_180_left", nullptr, true}, {"engagement_walk_one_step", nullptr, false}, {"engagement_idle_turn_45", nullptr, false},
    {"engagement_idle_turn_45", nullptr, true}, {"engagement_idle_turn_90", nullptr, false}, {"engagement_idle_turn_90", nullptr, true},
    {"engagement_idle_turn_180", nullptr, false}, {"engagement_idle_turn_180", nullptr, true}, {"engagement_walk_forward", nullptr, false},
    {"engagement_walk_turn_90", "engagement_walk_one_step", false}, {"engagement_walk_turn_90", "engagement_walk_one_step", true},
    {"engagement_walk_turn_180", "engagement_walk_one_step", false}, {"engagement_walk_turn_180", "engagement_walk_one_step", true},
    {"engagement_walk_turn_90", "engagement_walk_two_step", false}, {"engagement_walk_turn_90", "engagement_walk_two_step", true},
    {"engagement_walk_turn_180", "engagement_walk_two_step", false}, {"engagement_walk_turn_180", "engagement_walk_two_step", true}};
constexpr float kWalkUpSeconds = 3.5f; // action 1409: deadline now + 3500 ms [O decomp]
// A turn-only entry (no root translation) carries her 0.41 of the way to the point over its first 9 ticks: Wine
// d250l40's two engagement_idle_turn_45 entries 68.6 of 166 and 40.2 of 98.3 [I: fitted, the warp of a kind-2 request's
// crossfade window (0x43B870 AnimCrossfade_StepWindowMotion case 3) is not decoded].
constexpr float kTurnShare = 0.41f, kTurnShareSeconds = 9.0f / 60.0f;
// The standing turns start 250 / 300 time units before their first key (Wine d250l40: 21 and 22 ticks for 16 ticks of
// engagement_idle_turn_45), the walks at once (d450: engagement_walk_one_step's 52 ticks in 53) [I: the node's blend
// for the request is not decoded; 5 ticks].
constexpr double kTurnLead = 5.0 / 60.0;
} // namespace

void Player::endApproach() {
    if (s_.state != State::Use || !walkUp_.phase) return;
    if (s_.water >= 0) { walkUp_ = {}; swimIdle(); return; }
    walkUp_ = {}, s_.state = State::Idle;
    play("ng_idle", true);
}

void Player::swimIdle() {
    s_.state = s_.pos.z < surfaceZ() - 1 ? State::SwimUnder : State::SwimTread;
    s_.pitch = s_.roll = s_.swimSpeed = 0;
    play(s_.state == State::SwimUnder ? "swim_submerged_idle" : "swim_surfaceidle", true);
}

// S1398 uses request 200 for the move to the stand point, then again to turn if still
// outside the facing tolerance. Wine measured 48 ticks for the seafloor handle and
// both statue sockets, 48 + 48 for the two loose gears. Heading at the end of the
// first pass is the direction of travel, e.g. -93.055° at the lower socket.
bool Player::swimApproach(const UsePose& p) {
    const auto* clip = anims_.find("swim_submerged_idle_turn_90");
    if (!clip || s_.water < 0 || (s_.state != State::SwimUnder && s_.state != State::SwimSurface && s_.state != State::SwimTread)) return false;
    auto& w = walkUp_;
    w = {};
    w.pose = p;
    w.start = s_.pos;
    w.rawYaw = s_.yaw;
    const vec3 to = p.pos - w.start;
    w.translates = glm::length(to) > p.range;
    w.aimYaw = w.translates && glm::length(xy(to)) > 1e-3f ? yawOf(xy(to)) : p.yaw;
    s_.state = State::Use;
    s_.vel = vec3(0);
    s_.swimSpeed = 0;
    settle_ = {};
    if (!w.translates && std::abs(wrapAngle(p.yaw - s_.yaw)) <= p.facing) { w.phase = 2; return true; }
    w.phase = 3;
    play("swim_submerged_idle_turn_90", false);
    w.total = float(clip->durationSeconds());
    w.fixYaw = rootYaw(*clip, w.total, false);
    swimApproachTick(float(kTickSeconds)); // the press is sampled after Player::tick. S1398 already moved on this tick.
    return true;
}

void Player::swimApproachTick(float dt) {
    auto& w = walkUp_;
    w.elapsed += dt;
    const float t = std::min(1.0f, w.elapsed / w.total);
    advanceClip(dt);
    if (w.translates) s_.pos = swimSlide(s_.pos, glm::mix(w.start, w.pose.pos, t) - s_.pos);
    const auto* clip = anims_.find(s_.clip);
    const float angle = clip ? rootYaw(*clip, s_.clipTime, false) : w.fixYaw * t;
    s_.yaw = wrapAngle(w.rawYaw + angle + wrapAngle(w.aimYaw - w.rawYaw - w.fixYaw) * t);
    s_.pitch *= 1 - dt / std::max(dt, w.total - w.elapsed + dt);
    if (w.elapsed + 1e-5f < w.total) return;
    if (w.translates && std::abs(wrapAngle(w.pose.yaw - s_.yaw)) > w.pose.facing) {
        w.translates = false;
        w.rawYaw = s_.yaw;
        w.aimYaw = w.pose.yaw;
        w.elapsed = 0;
        s_.clipTime = s_.clipStart = 0;
        ++s_.clipSerial;
    } else {
        w.phase = 2;
    }
}

// The submerged actions (S1297 pickup, S1303 insertion) keep the authored lead
// and translate vertically too. The last slide takes over the clip's root up to
// the settle frame. The swimmer resumes at the last key's offset, not the marker.
bool Player::swimUse(std::string_view clip, const UsePose& pose, float settle, int startFrame, State state) {
    const auto* c = anims_.find(clip);
    if (!c || s_.water < 0 || (!approachDone() && s_.state != State::SwimUnder &&
        s_.state != State::SwimSurface && s_.state != State::SwimTread)) return false;
    walkUp_ = {};
    s_.state = state;
    s_.vel = vec3(0);
    s_.swimSpeed = 0;
    s_.pitch = s_.roll = 0;
    if (settle < 0) settle = float(c->durationSeconds());
    settle_ = {pose.pos, pose.yaw, settle};
    play(clip, false);
    s_.clipTime = s_.clipStart = double(startFrame) / 30.0;
    // With no lead, the first step belongs to the press (Wine S1303 key and
    // S1409 turn). Leads after S1398 begin at their negative start frame.
    if (startFrame == 0) swimUseTick(float(kTickSeconds));
    return true;
}

static vec3 swimSweep(const LaraCollision& mesh, vec3 pos, vec3 delta, float radius, float halfCylinder = 0) {
    const vec3 axis(0, 0, halfCylinder);
    for (int iter = 0; iter < 4 && glm::dot(delta, delta) > 1e-8f; ++iter) {
        const auto hit = mesh.sweepCapsule(pos - axis, pos + axis, radius, delta, collision::kLaraMask,
                                           halfCylinder > 0 ? collision::kSweepSkipLeaving : 0);
        if (!hit || (hit->t == 0 && glm::dot(delta, hit->normal) >= 0)) { pos += delta; break; }
        // Clear the sweep tolerance before sliding. Repeated zero-time
        // contacts on a wheel would otherwise consume the tangential step.
        pos += delta * hit->t + hit->normal * (halfCylinder > 0 ? 0.01f : kSkin);
        const vec3 rest = delta * (1 - hit->t);
        delta = rest - hit->normal * std::min(0.0f, glm::dot(rest, hit->normal));
    }
    return pos;
}

void Player::swimUseTick(float dt) {
    // S1297, S1303 and S1409 drive the upright proxy at segment 1. As her hips
    // reach the wheel the root can still move back, even after the slide ends.
    const auto* clip = anims_.find(s_.clip);
    const auto centreOffset = [&] {
        return clip ? toWorld(anims_.boneAt(*clip, s_.clipTime, 1).value_or(vec3(0))) : vec3(0);
    };
    const vec3 from = centreOffset();
    vec3 step = toWorld(advanceClip(dt));
    if (settle_.left > 1e-5f) {
        const float k = std::min(dt / settle_.left, 1.0f);
        step = (settle_.to - s_.pos) * k;
        s_.yaw = wrapAngle(s_.yaw + wrapAngle(settle_.yaw - s_.yaw) * k);
        settle_.left = std::max(0.0f, settle_.left - dt);
    }
    if (clip && anims_.skeleton.bones.size() > 1) {
        const vec3 to = centreOffset();
        const ProxyTarget upright;
        const vec3 move = step + (to - from);
        const vec3 centre = s_.pos + from;
        s_.pos += step + (swimSweep(col_, centre, move, upright.radius - 2, upright.cylinder / 2) - (centre + move));
        s_.pos.z = std::min(s_.pos.z, surfaceZ());
    } else {
        s_.pos = swimSlide(s_.pos, step);
    }
    if (clipDone()) { settle_ = {}; swimIdle(); }
}

bool Player::approach(const UsePose& p) {
    if (!canInteract()) return false;
    walkUp_ = {};
    walkUp_.pose = p;
    const vec2 to = xy(p.pos - s_.pos);
    walkUp_.dirYaw = glm::length(to) > 1e-3f ? yawOf(to) : p.yaw;
    walkUp_.aimYaw = walkUp_.dirYaw;
    s_.state = State::Use;
    s_.vel = vec3(0);
    settle_ = {};
    walkUp_.phase = walkUpEntry() ? 1 : 2;
    return true;
}

bool Player::walkUpEntry() {
    WalkUp& w = walkUp_;
    const float dist = glm::length(xy(w.pose.pos - s_.pos));
    const bool near = dist < w.pose.range, facing = std::abs(wrapAngle(s_.yaw - w.pose.yaw)) < w.pose.facing;
    if ((near && facing) || w.timer >= kWalkUpSeconds) return false; // S1390 -> the use (T2300); past the deadline as well
    if (near) w.aimYaw = w.pose.yaw; // S1393's exit (action 1407): the facing becomes the aim
    // 0x7389D0 EngagementAnim_SelectBestEntry_guess: an entry's end = her root + its clips' header alignment (rotated in turn), its turn
    // their sum; score = |point - end| / |point - root| + |turn - (facing - yaw)| / 2 pi, + total length / 5000 time
    // units within 0.05 of the best: the shorter wins [O decomp].
    const vec3 target(vec2(w.pose.pos), s_.pos.z);
    const float yawDiff = wrapAngle(w.pose.yaw - s_.yaw), d0 = std::max(glm::length(target - s_.pos), 1e-3f);
    int best = -1;
    float bestScore = 1e30f, bestLen = 0;
    for (int i = 0; i < int(std::size(kWalkUpEntries)); ++i) {
        const WalkUpEntry& e = kWalkUpEntries[i];
        vec3 end = s_.pos;
        float turn = 0, len = 0;
        bool ok = true;
        for (const char* c : {e.a, e.b}) {
            if (!c) continue;
            const auto al = clipAlign(c, e.mirror);
            const anim::Clip* clip = anims_.find(c);
            if (!al || !clip) { ok = false; break; }
            end += rotYaw(s_.yaw + turn, al->first), turn += al->second;
            len += float(clip->keyCount) * float(clip->timePerKey);
        }
        if (!ok) continue;
        end.z = s_.pos.z;
        const float score = glm::length(target - end) / d0 + std::abs(wrapAngle(turn - yawDiff)) / (2 * kPi), total = score + len / 5000.0f;
        if (total < bestScore + 0.05f && (bestScore > total || len < bestLen)) best = i, bestScore = score, bestLen = len;
    }
    if (best < 0) return false; // no engagement clips: the use as she stands
    const WalkUpEntry& e = kWalkUpEntries[best];
    w.entry.clear();
    w.entry.emplace_back(e.a, e.mirror);
    if (e.b) w.entry.emplace_back(e.b, e.mirror);
    // the entry's clips as they run (each from its request's start; a lead holds its first frame), and where they alone
    // would leave her: the warp spreads the rest over the entry
    w.total = 0;
    vec3 rawEnd = s_.pos;
    float rawTurn = 0;
    for (const auto& [c, m] : w.entry) {
        const anim::Clip* clip = anims_.find(c);
        w.total += float(clip->durationSeconds() + (c.find("idle_turn") != std::string::npos ? kTurnLead : 0.0));
        const auto r = rootSpan(c, 0, clip->durationSeconds(), m); // the root as the clip moves it (walkUpTick's raw*)
        rawEnd += rotYaw(s_.yaw + rawTurn, r->first), rawTurn += r->second;
    }
    w.translates = glm::length(xy(rawEnd - s_.pos)) > 50.0f; // the walks; the turns carry 0..22 [I]
    w.start = w.rawPos = s_.pos, w.rawYaw = w.clipBase = s_.yaw;
    w.fixPos = w.translates ? target - vec3(vec2(rawEnd), s_.pos.z) : (target - s_.pos) * kTurnShare;
    w.fixPos.z = 0;
    w.fixYaw = wrapAngle(w.aimYaw - (s_.yaw + rawTurn));
    w.elapsed = 0, w.clip = 0;
    startWalkUpClip();
    return true;
}

void Player::startWalkUpClip() {
    const auto& [c, m] = walkUp_.entry[walkUp_.clip];
    s_.clip.clear();
    play(c, false, 1, m);
    s_.clipTime = s_.clipStart = c.find("idle_turn") != std::string::npos ? -kTurnLead : 0.0; // held at its first frame
}

void Player::walkUpTick(float dt) {
    WalkUp& w = walkUp_;
    w.timer += dt, w.elapsed += dt;
    const double t0 = s_.clipTime;
    advanceClip(dt);
    if (const auto r = rootSpan(s_.clip, t0, s_.clipTime, s_.mirror)) {
        w.rawPos += rotYaw(w.clipBase, r->first);
        w.rawYaw += r->second;
    }
    const float p = std::min(w.elapsed / std::max(w.total, 1e-3f), 1.0f);
    const float share = w.translates ? p : std::min(w.elapsed / kTurnShareSeconds, 1.0f);
    vec3 pos = w.rawPos + w.fixPos * share;
    if (const auto g = col_.groundProbe(vec3(vec2(pos), s_.pos.z + t_.stepUp), 2 * t_.stepUp); g && g->normal.z >= t_.slideMinNormalZ)
        pos.z = g->point.z;
    else
        pos.z = s_.pos.z;
    s_.pos = pos;
    s_.yaw = wrapAngle(w.rawYaw + w.fixYaw * p);
    if (!clipDone()) return;
    if (++w.clip < w.entry.size()) { // the entry's next clip, from where the last one turned her
        w.clipBase = w.rawYaw;
        startWalkUpClip();
        return;
    }
    if (!walkUpEntry()) w.phase = 2, play("ng_idle", true);
}

// [O] lara.drm requests 60 obj_block_grab, 61 obj_block_idle, 62 / 58 obj_block_front/left/right/back, 1452
// obj_block_release; the clips have no root motion. [I] front = pushing, back = pulling, left / right = sidestepping.
// [O] lara.drm animations 1659-1665 thor_idle / _engage (15 frames) / _disengage (9) / _backward / _forward / _left /
// _right: their root motion (406-582 units a second) is not applied, the pushed object carries her (World::tick); [I]
// they are her PushPull state's clips (the chart's requests are not decoded), played at their own rate.
void Player::grip(vec3 axis, int moving, bool thor) {
    thor = thor && anims_.find("thor_engage") && anims_.find("thor_idle");
    const char* const grab = thor ? "thor_engage" : "obj_block_grab";
    if (s_.state != State::Block) {
        if (axis == vec3(0) || !canInteract() || !anims_.find(grab)) return;
        clearUse(); // a release reuses State::Use, never a previous interaction's slide
        s_.state = State::Block;
        s_.vel = vec3(0), s_.yaw = std::atan2(axis.y, axis.x);
        s_.clip.clear(), s_.clipMix.clear(), s_.mix = 0;
        play(grab, false);
        return;
    }
    if (axis == vec3(0)) { // let go
        const bool wasThor = s_.clip.starts_with("thor_");
        s_.state = State::Use;
        s_.clip.clear();
        play(wasThor && anims_.find("thor_disengage") ? "thor_disengage" : "obj_block_release", false);
        return;
    }
    s_.yaw = std::atan2(axis.y, axis.x);
    if (s_.clip == grab && !clipDone()) return;
    if (thor)
        play(moving == 1 ? "thor_forward" : moving == -1 ? "thor_backward" : moving == 2 ? "thor_left" : moving == -2 ? "thor_right" : "thor_idle", true);
    else {
        const char* const side = moving == 2 ? "obj_block_left" : "obj_block_right";
        play(moving == 1 ? "obj_block_front" : moving == -1 ? "obj_block_back" : moving == 0 ? "obj_block_idle" : anims_.find(side) ? side : "obj_block_front", true);
    }
}

// Collide-and-slide of a capsule [pos + bottom + r, pos + height - r]. `horizontalNormals` flattens
// contact normals (grounded movement: walls only push sideways; the floor is handled by the probe).
vec3 Player::slide(vec3 pos, vec3 delta, float bottom, bool horizontalNormals) const {
    for (int iter = 0; iter < 4 && glm::dot(delta, delta) > 1e-8f; ++iter) {
        const vec3 a = pos + vec3(0, 0, bottom + t_.radius), b = pos + vec3(0, 0, capHeight() - t_.radius);
        // A face touched at t = 0 that the move does not close on (a wall she runs alongside, one she steps away from)
        // is skipped by the sweep (kSweepSkipLeaving), so the faces ahead still stop her. Before, such a contact was the
        // earliest hit and the whole move was applied past every face ahead: brushing one wall walked her through
        // the next (OU-PLY-012).
        // One-sided (kSweepOneSided, tru.exe 0x461640 COLLIDE_SegmentTriangleOneSided's rule): a face met from behind does not stop her; the ch01 roll
        // under the bedroom's leaning beam passes its south and end faces (965 / 966, 907) from behind as in the game.
        const auto hit = col_.sweepCapsule(a, b, t_.radius, delta, collision::kLaraMask,
                                           collision::kSweepSkipLeaving | collision::kSweepOneSided);
        vec3 n = hit ? hit->normal : vec3(0);
        if (horizontalNormals) n.z = 0;
        const float nl = glm::length(n);
        // An overlapping contact whose axis lies in the face (no direction) or one left after flattening is passed.
        if (!hit || nl < 1e-4f || (hit->t == 0 && glm::dot(delta, n) >= 0)) {
            pos += delta;
            break;
        }
        n /= nl;
        pos += delta * hit->t + n * kSkin;
        const vec3 rest = delta * (1 - hit->t);
        delta = rest - n * std::min(0.0f, glm::dot(rest, n));
    }
    return pos;
}

// tru.exe 0x5DCE20 Instance_GroundCheck on the face under her root [O]: with L = cos(player data +0x100E maxWalkAngle = 52 deg), U = cos(+0x100C slideMinAngle =
// 28 deg; the check's slope limit, word 3 of its query record from 0x5C0CA0 Collision_AllocQueryRecord = Lara +0x644 cosSlideAngle, set at 0x71B550 (in Player_InitOnSpawn) / 0x720170 (in Player_HandleMessage),
// read as [edi+0xC] at 0x5DD3A2 / 0x5DD4E8 / 0x5DD56C in Instance_GroundCheck) and the face's client flags (terrain +0x0E clientFlags through 0x5D3AF0 Collision_GetHitSurfaceFlags): a
// slide-flagged face with L <= nz <= U and nz < 1 is a
// slope slide (message 0x1CA; Lara +0x11D0 slopeSlideKind = kind, +0x11CF slideFlag, the chart's PSCCF_OnSlopeSlide); any face with 0 < nz < L
// is too steep (message 0x1C9) unless flagged 0x0020 (never tested, when not slide-flagged) or 0x0100 (stood on).
// solidShape translates the object's slide flags; its steepness overrides remain [U].
Player::Floor Player::floorKind(const collision::Hit& g) const {
    const auto& faces = g.dynamic < 0 ? col_.faces : col_.dynamics[g.dynamic].shape->faces;
    const uint16_t cf = g.face < faces.size() ? faces[g.face].clientFlags : uint16_t(0);
    const float nz = g.normal.z;
    const bool flagged = cf & collision::kClientSlide;
    if (flagged && nz >= t_.minFloorNormalZ && nz <= t_.slideMaxNormalZ && nz < 1.0f) return Floor::Slide;
    if ((flagged || !(cf & collision::kClientNeverSteep)) && nz < t_.minFloorNormalZ && !(cf & collision::kClientStandSteep)) return Floor::Steep;
    return Floor::Stand;
}

bool Player::steepUnder() const {
    const auto g = col_.groundProbe(s_.pos + vec3(0, 0, t_.stepUp), t_.stepUp + t_.stepDown);
    return g && floorKind(*g) == Floor::Steep;
}

bool Player::slideUnder() const {
    const auto g = col_.groundProbe(s_.pos + vec3(0, 0, t_.stepUp), t_.stepUp + t_.stepDown);
    return g && floorKind(*g) == Floor::Slide;
}

// One slide step down the fall line of floor hit `g` (dl = its horizontal normal length): heading downhill, the speed
// along the slope by the chart's slide controller 0x73FFC0 PlayerSC_Slide_Update on a slide face (S814's props [O]) or gravity on a
// too-steep one, then the move and the floor under the new spot. False when there is none (off the slide's end).
bool Player::slideStep(const collision::Hit& g, float dl, float dt) {
    const vec2 dir = xy(g.normal) / dl; // the normal leans downhill
    s_.yaw = yawOf(dir);
    const float nz = std::max(g.normal.z, 1e-3f), sn = std::sqrt(std::max(0.0f, 1 - nz * nz));
    float along; // speed along the slope
    if (floorKind(g) == Floor::Slide) {
        const float f = std::clamp((glm::degrees(std::acos(std::min(nz, 1.0f))) - t_.slideAngleMin) / (t_.slideAngleMax - t_.slideAngleMin), 0.0f, 1.0f);
        // slope_landfront: at rest for the clip (Wine, l2_junglehub 45-degree face: 0.40 s still, then +1.25 a tick)
        const float want = s_.clip == "slope_landfront" ? 0.0f
                           : s_.clip == "slope_transitionto" ? t_.slideEnterSpeed : glm::mix(t_.slideSpeedMin, t_.slideSpeedMax, f);
        along = glm::length(s_.vel);
        along += std::clamp(want - along, -t_.slideDecel * dt, t_.slideAccel * dt);
    } else {
        along = std::max(0.0f, glm::dot(xy(s_.vel), dir)) / nz + t_.gravity * sn * dt;
    }
    const float speed = along * nz; // horizontal part
    s_.vel = vec3(dir * speed, -along * sn); // z: the descent, carried into a fall
    vec3 p = slide(s_.pos, vec3(xy(s_.vel) * dt, 0), t_.stepUp, true);
    const auto g2 = col_.groundProbe(p + vec3(0, 0, t_.stepUp), t_.stepUp + t_.stepDown + speed * dt * 3);
    s_.pos = p;
    if (!g2) return false;
    s_.pos.z = g2->point.z;
    return true;
}

Player::GroundCheck Player::groundCheck(vec3 feet, float above, float below) const {
    GroundCheck r;
    if (const auto g = col_.groundProbe(feet + vec3(0, 0, above), above + below)) {
        r.z = g->point.z, r.normal = g->normal;
        r.steep = floorKind(*g) == Floor::Steep;
        r.floor = !r.steep;
        r.onBody = g->dynamic >= 0;
        if (r.onBody) r.stairs = std::nullopt; // an object's own flags & 0x20 [U]
        else r.stairs = g->face < col_.faces.size() && (col_.faces[g->face].clientFlags & 0x0100) != 0;
    }
    return r;
}

// A floor hit under `p` supports standing: by the original's rule (floorKind), and [I] a too-steep sliver / seam
// with a standable face within 20 units of its height 60 units to a side (floor bumps; narrow steep strips).
// ponytail: four fixed probes; a footprint sweep would catch narrower walkable bits.
bool Player::standable(vec3 p, const collision::Hit& g) const {
    const Floor k = floorKind(g);
    if (k != Floor::Steep) return k == Floor::Stand;
    for (const vec2 o : {vec2(60, 0), vec2(-60, 0), vec2(0, 60), vec2(0, -60)}) {
        const auto h = col_.groundProbe(vec3(p.x + o.x, p.y + o.y, g.point.z + t_.stepUp), t_.stepUp + 20);
        if (h && h->normal.z >= t_.minFloorNormalZ && floorKind(*h) == Floor::Stand && std::abs(h->point.z - g.point.z) <= 20) return true;
    }
    return false;
}

// Out of geometry the capsule is in, on every ground tick (Player::tick; OU-PLY-012). tru.exe under Wine
// (l3_main_bedroom, the prologue wall under ledge 973; `ref tpv` for 3..15 ms, then per-frame traces): her root put
// 10..116 units past where a walk into the wall stops (y -4066.2 in tru's frame) is back at that contact
// (-4062.0..-4065.6) on the next frame, every depth, moved only along the wall's normal (x unchanged) [O-runtime]; the
// code doing it (her proxy, instance +0x288 havokProxy: 0x7018E0 PlayerProxy_Create / 0x494E60 Player_CreateProxyBody) is not decoded [U]. The moves that used to end inside
// our collision were slide()'s (it skipped the faces ahead after brushing one; it stopped her on faces met from behind,
// which tru.exe's one-sided test 0x461640 COLLIDE_SegmentTriangleOneSided passes) and the roll's stand-up under a low ceiling (it crouches now, chart
// T250). Ours: the deepest overlapping terrain face pushes her out along its horizontal normal by the
// depth + kSkin, up to 4 passes (corners) [I: closest points, the sweep's frame]. Ignored [I]: overlaps under
// kDepenetrateSlop (touching contacts as slide() leaves them); faces with a normal steeper than 60 degrees from
// horizontal and faces a cap of the capsule rests on or under (floors, slopes, ceilings: the ground probe's); faces the
// axis passes through (no outward direction); moving solids (World carries and pushes her with those); a pass that
// leaves a deeper overlap than it removed (a gap narrower than the capsule: she stays as she was) and a result with no
// standable floor under it (it never pushes her off an edge).
constexpr float kDepenetrateSlop = 0.5f;
constexpr float kProxyBottom = 141.6f; // the proxy capsule's lowest point above her feet (centre 315.4 - cylinder 189.63 / 2 - radius 79.01), docs/formats/PHYSICS.md
// The proxy capsule's shape. Its target is property 1301 (0x515) of the chart state in force: tru.exe's property handler 0x766C50 PSCPF_ProxyShapeBlock_Apply hands the
// state's 10-float block {euler deg x3, offset x3, cylinder, radius, 2 flags} to 0x6F1270 Player_SetProxyShapeFromBlock (radius = block[7], cylinder = block[6],
// offset = block[3..5], 0x48CD60 PhysProxy_SetCapsuleSize / 0x48CD80 PhysProxy_SetShapeOffset) [O: zword instructions_at 0x766C50 PSCPF_ProxyShapeBlock_Apply + Ghidra 0x6F1270 Player_SetProxyShapeFromBlock; the blocks
// decoded from lara.drm equal Wine's steady values: stand 79.01 / 189.63 / 0, hang 40 / 316.1 / (0, 31.6, -47.4), catch 30 / 268.6 / (0, 0, 20),
// leap 30 / 268.6 / (0, -47.4, 20), fall S1033 50 / 150 / (0, -47.4, 0)]. 0x490E60 PlayerProxy_Resize moves the shape toward it each tick, by at most
// 20 (radius), 40 (cylinder) and 20 (offset length) x timeMult [O-decomp; 10 / 20 / 10 a 60 Hz tick, as Wine]. The capsule's centre is the root
// + 315.4 up + the offset (0x5B64F0 Instance_UpdatePhysProxyTarget puts the target on the instance position; local y is backwards).
// Ported for upright blocks only (block euler 0): the tilted ones (swimming, crawling, ledge-flip lying shapes) keep the standing capsule [I].
struct AirCapsule { float radius, bottom, top, fwd; };
constexpr float kProxyCentre = 315.4f;
static std::optional<AirCapsule> airCapsule(const ProxyTarget& p) {
    if (!p.upright || (std::abs(p.radius - 79.0139f) < 0.01f && std::abs(p.cylinder - 189.633f) < 0.01f && glm::length(p.offset) < 0.01f)) return std::nullopt;
    const float cz = kProxyCentre + p.offset.z, half = 0.5f * p.cylinder;
    return AirCapsule{p.radius, cz - half - p.radius, cz + half + p.radius, -p.offset.y};
}

// S294 starts from standing. Movement and contact queries use the same
// 0x490E60 ramp, derived from flight time without additional proxy history.
static std::optional<AirCapsule> runningJumpCapsule(const PlayerState& s, const AnimLibrary& anims) {
    if (s.state != State::Jump || s.jumpQuery != 1 || s.jumpAimed || swanClip(s.clip) || !anims.runningJumpProxy) return std::nullopt;
    ProxyTarget current;
    current.approach(*anims.runningJumpProxy, s.jumpTime);
    return airCapsule(current);
}

float Player::contactDepthWith(int32_t uid) const {
    // 0x4954C0 collects contacts on the proxy, not the floor probe at the feet.
    // 0x48CB6E copies signed separation before the movement solver's 2-unit allowance.
    const auto shape = runningJumpCapsule(s_, anims_);
    const float radius = shape ? shape->radius : t_.radius;
    const vec3 origin = s_.pos + (shape ? forward() * shape->fwd : vec3(0));
    const float top = (shape ? shape->top : capHeight()) - radius;
    const float bottom = std::min(top, (shape ? shape->bottom : kProxyBottom) + radius);
    const vec3 a = origin + vec3(0, 0, bottom), b = origin + vec3(0, 0, top);
    float depth = 0;
    for (const auto& d : col_.dynamics) {
        if (d.id != uid || !d.shape) continue;
        const auto local = glm::transpose(glm::mat3(d.transform));
        const vec3 pos(d.transform[3]);
        for (const auto& h : d.shape->overlapCapsule(local * (a - pos), local * (b - pos), radius, collision::kPlayerRayObjectMask))
            depth = std::max(depth, radius - h.t);
    }
    return depth;
}

float Player::groundCheckAbove(float half) const {
    return std::max(half, kProxyCentre + proxy_.offset.z - std::min(0.5f * proxy_.cylinder, proxy_.radius));
}

void ProxyTarget::approach(const ProxyTarget& target, float dt) {
    const float tm = dt * 30.0f; // 0x490E60 PlayerProxy_Resize: gameTracker timeMult, 1 per 30 Hz frame
    const auto toward = [](float v, float to, float step) { return v + std::clamp(to - v, -step, step); };
    radius = toward(radius, target.radius, 20.0f * tm);
    cylinder = toward(cylinder, target.cylinder, 40.0f * tm);
    const vec3 gap = target.offset - offset;
    const float l = glm::length(gap);
    offset = l <= 20.0f * tm ? target.offset : offset + gap * (20.0f * tm / l);
    upright = target.upright;
}

vec3 Player::depenetrate(vec3 pos, float bottom, bool needFloor, bool proxy) const {
    const auto shape = proxy ? airCapsule(proxy_) : std::nullopt;
    // The contact plane sits 2.0 inside the capsule (0x4954C0 PhysProxy_ResolveMovement_guess: depth = n . p - d - 2.0): Wine rests at radius + offset - 2.
    const float R = shape ? shape->radius - 2.0f : t_.radius;
    const vec3 shift = shape ? vec3(xy(forward()) * shape->fwd, 0) : vec3(0);
    if (shape) bottom = shape->bottom;
    // Depth of the capsule at `p`'s deepest pushable overlap (0: none) and its push-out.
    const auto deepest = [&](vec3 p, vec3& push) {
        const vec3 a = p + shift + vec3(0, 0, bottom + R), b = p + shift + vec3(0, 0, (shape ? shape->top : capHeight()) - R);
        float depth = 0;
        push = vec3(0);
        for (const auto& h : col_.overlapCapsule(a, b, R)) {
            const float over = R - h.t;
            // only faces whose front her axis is on: a face she is behind (inside an open-backed shell, under the
            // beam) is not pushed out of, as the one-sided sweep let her pass it
            if (h.dynamic >= 0 || over < kDepenetrateSlop || over <= depth || glm::dot(col_.faceNormal(h.face), h.normal) <= 0) continue;
            const float axisZ = h.point.z + h.normal.z * h.t;
            if ((axisZ <= a.z + 1e-3f && h.normal.z > 0.01f) || (axisZ >= b.z - 1e-3f && h.normal.z < -0.01f)) continue;
            const vec2 n = xy(h.normal);
            const float nl = glm::length(n);
            if (nl < 0.5f) continue;
            depth = over, push = vec3(n / nl * ((over + kSkin) / nl), 0);
        }
        return depth;
    };
    vec3 push, next;
    float depth = deepest(pos, push);
    if (depth == 0) return pos;
    vec3 p = pos;
    for (int iter = 0; iter < 4 && depth > 0; ++iter) {
        const float d = deepest(p + push, next);
        if (d >= depth) break;
        p += push, push = next, depth = d;
    }
    if (p == pos) return pos;
    if (!needFloor) return p;
    const auto g = col_.groundProbe(p + vec3(0, 0, t_.stepUp), t_.stepUp + t_.stepDown);
    return g && standable(p, *g) ? p : pos;
}

constexpr float kRunOffHold = 3.0f / 30.0f; // chart S11 / S13: T90 / T92 hold while the state time is under 3 frames
// A staircase's risers up to 132 (the prologue main hall's, flagged 0x100 onStairs, 103 / 115 / 129 / 132 high) she climbs at a run: tru.exe under
// Wine (ring 4089 walk-out, mh_swing_birth) takes them with the root snapping up a tick, where the 121-unit hearth
// (unflagged) stops her. Up to 150 [I: the proxy's bottom is 141.6 up, and she meets the riser from a ramp 12 lower].
constexpr float kStairStep = 150.0f;
void Player::groundMove(vec3 delta, float dt) {
    delta.z = 0;
    float up = t_.stepUp;
    const auto stairFace = [&](const std::optional<collision::Hit>& h) { return h && h->dynamic < 0 && h->face < col_.faces.size() && (col_.faces[h->face].clientFlags & 0x0100); };
    if (const float l = glm::length(xy(delta)); l > 1e-4f)
        if (const auto top = col_.groundProbe(s_.pos + vec3(xy(delta) / l * (t_.radius + 25.0f), kStairStep), kStairStep + t_.stepDown);
            top && top->point.z > s_.pos.z + t_.stepUp && top->point.z <= s_.pos.z + kStairStep && standable(s_.pos, *top) &&
            (stairFace(top) || stairFace(col_.groundProbe(s_.pos + vec3(0, 0, t_.stepUp), t_.stepUp + t_.stepDown)))) // the tread she stands on counts too (the last riser's top is the balcony's)
            up = kStairStep;
    vec3 p = slide(s_.pos, delta, up, true);
    const auto g = col_.groundProbe(p + vec3(0, 0, up), up + t_.stepDown);
    if (g && standable(p, *g)) {
        p.z = g->point.z;
        s_.pos = p;
        s_.runOffHold = 0;
        return;
    }
    s_.pos = p; // walked off an edge, or onto a slope too steep to stand on
    const vec3 vel(xy(delta) / dt, 0);
    if (g && g->normal.z >= t_.slideMinNormalZ) {
        s_.runOffHold = 0;
        s_.pos.z = g->point.z;
        startSlide(vel, true);
        return;
    }
    // Falling (no floor in reach, or only a face too steep to slide: a wall under the edge, as the side of a boat
    // rolled by the swell) the safety drop catches the edge's ledge (chart T114: PSCCF_IsFalling). Running, tru.exe
    // first holds her in S11 / S13 (T88 / T91 out of the run states on PSCCF_IsFalling): no request, so the run clip
    // carries her on at its speed, her height kept, and T90 / T92 loop there while the state time (cond 0x14) is under
    // 3 frames, ahead of T114 and the fall T89 [O-data]. Under Wine (l4_temple ledge 1155, w2/Drop9/s1 back / sprint
    // and gameplaygoal/inputrules/wine2.txt) that hold lasts 0.10 s: 109 on from a run start, 155 at a sprint, then the
    // attach blends her back to the edge (dropToHang); walking (no hold state) she attaches at once [O]. Ours holds
    // only over an edge the safety drop takes [I: tru.exe holds a plain run-off too, before T89's fall].
    float extra = 0;
    // Roped on the ground she runs off an edge into the fall and hangs on the rope (Wine, l3_main_hall ring 4089: S725 -> S382 ~40
    // ticks later, no ledge catch) [O runtime]; Grapple.cpp turns the fall into the swing.
    if (s_.state == State::GrappleSwing && s_.grappleUid) return startFall(vel);
    if (s_.state == State::Run && (s_.runOffHold > 0 || trySafetyDrop(vel, "drop_to_ledgeb", false))) {
        if (s_.runOffHold <= 0) s_.runOffHold = kRunOffHold;
        s_.runOffHold -= dt;
        if (s_.runOffHold > 1e-4f) return;
        s_.runOffHold = 0;
        extra = glm::length(xy(vel)) * kRunOffHold; // the ledge she was over when the hold began
    }
    if (!trySafetyDrop(vel, "drop_to_ledgeb", true, extra)) startFall(vel);
}

// The chart's stick quadrants against her heading (cond 0x192: 410 forward, 411 back, 412 / 413 the sides) [I: 45 degrees]
constexpr float kStickQuadrant = 0.70710678f;

void Player::startFall(vec3 vel) {
    s_.state = State::Fall;
    s_.vel = vel;
    s_.ledge = -1;
    s_.fallStartZ = s_.pos.z;
    play("NG_InAir_Feet_Forward_stage3", true);
}

// Onto a slide: the chart's ground states take T84 to S804 slope_transitionto on PSCCF_OnSlopeSlide, landings T12 to
// S802 slope_landfront, both then S801 slope_slidefront (T1701 / T1698) [O-data]. On a too-steep unflagged floor she
// is falling along it (S812, the same loop).
void Player::startSlide(vec3 vel, bool fromGround) {
    const auto g = col_.groundProbe(s_.pos + vec3(0, 0, t_.stepUp), t_.stepUp + t_.stepDown);
    const bool flagged = g && floorKind(*g) == Floor::Slide;
    s_.state = State::Slide;
    s_.vel = flagged && !fromGround ? vec3(0) : vec3(xy(vel), 0); // a landing on a slide face stops her [O-runtime]
    s_.ledge = -1;
    s_.fallStartZ = s_.pos.z;
    const std::string_view intro = fromGround ? "slope_transitionto" : "slope_landfront";
    if (flagged && anims_.find(intro)) play(intro, false);
    else play("slope_slidefront", true);
}

// Landing: lara.drm's player chart sends every landing through the dispatcher S1275, whose transitions are tried in
// this order [O-data; the fall = z on becoming airborne (player +0x6DC fallStartZ) - z, cond 0x1E = tru.exe 0x764B40 PSCCF_FallDistance]:
// - T2100: Crouch down (cond 0x96, action 51) but not held long (not cond 0x9B: tru.exe under Wine, Crouch held from
//   0.7 s before the landing with the stick forward lands in the stumble and then crouches; [I] the limit is the
//   buttons' 15 frames), the stick pushed forward of her heading (0x191 not neutral, 0x192 = 410), nothing carried ->
//   S1283 `ng_land_rolling` (a roll: 808 forward in 0.67 s), at any height;
// - T2091 / T2092: a fall of chart variable 345 = 3185.84 / 346 = 1264.22 or more -> S1280 / S1281 `ng_land_hard`;
// - T2118: variable 344 = 632.11 or more with the stick pushed, not backward -> S1278 `ng_running_land_stumble`;
// - T2089: the stick pushed at run level (0x191 not 401 / 402), not backward -> S1284 `ng_running_land`;
// - T2094: else S1279 `ng_generic_land_forwards`.
// No transition tests her speed. While the landing clip plays (group S1276): Player::tick, State::Land.
void Player::land(vec2 move) {
    s_.fallHeight = s_.fallStartZ - s_.pos.z;
    if (tryBeam("bbeam_jumpland", true)) return;
    // Out of a swan dive she tucks and rolls: ng_swan_land (request 66; root 591 forward in 11 frames), in wading water
    // swim_land_swan_wading (843). The fall counts as any other (Combat: Health::fall on fallHeight).
    if (swanClip(s_.clip) && anims_.find("ng_swan_land")) {
        s_.vel = vec3(0);
        s_.state = State::Roll;
        play(wading() && anims_.find("swim_land_swan_wading") ? "swim_land_swan_wading" : "ng_swan_land", false);
        return;
    }
    s_.vel = vec3(0);
    s_.landTime = 0;
    const float mag = glm::length(move);
    const float along = mag > 0.1f ? glm::dot(move, xy(forward())) / mag : 0.0f; // the stick against her heading
    const bool pushed = mag > 0.1f, ahead = pushed && along > kStickQuadrant, back = pushed && along < -kStickQuadrant;
    if (wading() && anims_.find("swim_land_wading")) { // into class-0x100 water
        s_.state = State::Land;
        play("swim_land_wading", false);
    } else if (s_.buttons.drop.down && !s_.buttons.drop.heldLong(t_.holdLongFrames) && ahead && !s_.encumbered && anims_.find("ng_land_rolling")) {
        s_.state = State::Roll;
        play("ng_land_rolling", false);
    } else if (s_.fallHeight >= t_.landHardFall && anims_.find("ng_land_hard")) {
        s_.state = State::Land;
        play("ng_land_hard", false);
    } else if (s_.fallHeight >= t_.landStumbleFall && pushed && !back && anims_.find("ng_running_land_stumble")) {
        s_.state = State::Run;
        play("ng_running_land_stumble", false);
    } else if (pushed && !back && mag >= 0.5f && !walk_) {
        s_.state = State::Run;
        play("ng_running_land", false);
    } else {
        s_.state = State::Land;
        play("ng_generic_land_forwards", false);
    }
}

// tru.exe 0x5D3860 Water_GetDepthClass classes the water under her by floor depth (surface - feet on the floor): class 0x100 = wading.
bool Player::wading() const {
    const int w = waterAt(s_.pos);
    if (w < 0 || !anims_.find("wading_idle") || !anims_.find("wading_walk")) return false;
    const float d = waterSurface(col_.markup[size_t(w)], vec2(s_.pos), waveSeconds_) - s_.pos.z;
    return d >= t_.wadeDepth && d < t_.swimDepth;
}

constexpr float kWedgeStep = 2.0f, kWedgeTime = 0.25f; // units a tick, seconds
static bool rappelToLip(const PlayerState& s) {
    return s.state == State::Jump && s.jumpQuery == 53 && s.jumpAimed && s.aimMarkup >= 0 && s.aimPerch && s.aimClass == 2;
}

// A rounded lower cap resting on a slope holds the root above its surface.
// Project the cap's separation along the vertical probe to reach that plane.
// Keep the short probe on other contacts: the edge of a shelf is not a floor.
static float supportDepth(bool slide, vec3 normal, vec3 bottom, float radius) {
    if (!slide) return kSkin + 2;
    return std::max(kSkin, (radius + kSkin - glm::dot(normal, bottom)) / normal.z) + 2;
}

void Player::airMove(float dt, vec2 move) {
    const vec3 prevPos = s_.pos;
    // tru.exe integrator 0x5DB370 Instance_IntegrateVelocity: pos += v t + a t^2 / 2; v += a t (constant acceleration, exact for any t).
    // No terminal velocity: the exe never clamps zVel.
    vec3 d = s_.vel * dt + vec3(0, 0, -0.5f * t_.gravity * dt * dt);
    if (rappelToLip(s_) && s_.jumpTime == dt) {
        // The outgoing root step and its turn apply once, on the first airborne tick.
        d += s_.climbFrom;
        s_.vel = rotYaw(s_.climbYawTo - s_.yaw - kPi / 2, s_.vel);
        s_.yaw = s_.climbYawTo;
    }
    s_.vel.z -= t_.gravity * dt;
    vec3 p = s_.pos;
    bool propped = false; // something under the capsule this tick
    const auto shape = runningJumpCapsule(s_, anims_);
    const float radius = shape ? shape->radius - 2.0f : t_.radius;
    const vec3 shift = shape ? vec3(xy(forward()) * shape->fwd, 0) : vec3(0);
    const vec3 bottom = shift + vec3(0, 0, (shape ? shape->bottom : 0) + radius);
    const vec3 top = shift + vec3(0, 0, (shape ? shape->top : capHeight()) - radius);
    for (int iter = 0; iter < 4 && glm::dot(d, d) > 1e-8f; ++iter) {
        const auto hit = col_.sweepCapsule(p + bottom, p + top, radius, d, collision::kLaraMask, shape ? collision::kSweepSkipLeaving : 0);
        if (!hit || (hit->t == 0 && glm::dot(d, hit->normal) >= 0)) { p += d; break; }
        const vec3 n = hit->normal;
        p += d * hit->t + n * kSkin;
        propped |= n.z > 0.2f;
        if (n.z >= t_.slideMinNormalZ && s_.vel.z <= 0) {
            // S294 raises the lower cap. A shelf supporting it can be above the standing
            // radius (the Kraken pool steps), so probe from that cap's centre. Still
            // require a floor beneath the root, not merely a corner under the rim.
            const float above = std::max(t_.radius, bottom.z);
            const float below = supportDepth(floorKind(*hit) == Floor::Slide, n, bottom, radius);
            if (auto g = col_.groundProbe(p + vec3(0, 0, above), above + below)) {
                s_.pos = vec3(p.x, p.y, g->point.z);
                // The solid cap of a perch can intercept the last tick of the aimed arc.
                // Prefer S829 to a floor landing only on the target's own plane.
                if (s_.jumpQuery == 48 && s_.jumpAimed && s_.aimMarkup >= 0 && s_.aimLeft <= 0) {
                    const auto& m = col_.markup[size_t(s_.aimMarkup)];
                    if (m.type == 13 && std::abs(pointOn(m, s_.aimSeg, s_.aimT).z - s_.pos.z) <= kSkin && tryPerch(true)) return;
                }
                if (standable(p, *g)) { land(move); return; }
                if (g->normal.z >= t_.slideMinNormalZ) { startSlide(s_.vel); return; }
            } else if (s_.state == State::Jump && s_.jumpAimed && s_.aimMarkup >= 0 && s_.aimLeft <= 0 &&
                       n.z >= t_.minFloorNormalZ && col_.markup[size_t(s_.aimMarkup)].type == 14) {
                // 0x74C110 attaches the jump target (0x707B90). At a sloping beam's tip the cap
                // can land before the root crosses the line. Require the target to lie on the
                // supporting contact plane [I], not just within reach through a higher obstacle.
                const vec3 target = pointOn(col_.markup[size_t(s_.aimMarkup)], s_.aimSeg, s_.aimT);
                const float gap = glm::dot(p + bottom - target, n) - (radius + kSkin);
                if (std::abs(gap) <= kSkin && glm::distance(p, target) <= t_.beamAttach) {
                    s_.pos = target;
                    if (tryBeam("bbeam_jumpland", true)) { s_.fallHeight = s_.fallStartZ - s_.pos.z; return; }
                }
            }
            if (n.z >= t_.minFloorNormalZ && glm::length(xy(n)) > 1e-4f) {
                const vec2 out = glm::normalize(xy(n));
                const float vo = glm::dot(xy(s_.vel), out);
                if (vo < kEdgePush) s_.vel += vec3(out * (kEdgePush - vo), 0);
            }
        }
        const vec3 rest = d * (1 - hit->t);
        d = rest - n * std::min(0.0f, glm::dot(rest, n));
        // At the pool step S294 retains its launch velocity while the wall limits displacement.
        if (!shape || n.z >= t_.slideMinNormalZ) s_.vel -= n * std::min(0.0f, glm::dot(s_.vel, n));
    }
    s_.pos = p;
    // Wedged: held up without a floor under her root (a notch between a prop and a slope, l4_traprooms under pole 1337)
    // and going nowhere for kWedgeTime: she stands where she is [I: tru.exe's own collision response is not ported].
    s_.fallStall = propped && s_.state == State::Fall && glm::length(p - prevPos) < kWedgeStep ? s_.fallStall + dt : 0.0f;
    if (s_.fallStall >= kWedgeTime) { s_.fallStall = 0; land(move); return; }
    if (s_.vel.z > 0) return;
    // Falling through a balance beam's line (beams can be thinner than the capsule): stand on it.
    for (const auto& m : col_.markup) {
        if (m.type != 14) continue;
        const OnLine o = closestOn(m, p);
        if (o.seg >= 0 && o.dist <= t_.beamAttach && prevPos.z >= o.q.z - 1 && p.z <= o.q.z + 1) {
            s_.pos = o.q;
            if (tryBeam("bbeam_jumpland", true)) { s_.fallHeight = s_.fallStartZ - s_.pos.z; return; }
            s_.pos = p; // not attachable (cooldown, beside an end): keep falling
        }
    }
    // Falling through a pole's top (its axis + kPoleTopRise) within kPoleTopLand of it: back on top, square to it [I]
    // (tru.exe lands pole-top jumps through its air states' jump-target conditions, not ported).
    for (size_t li = 0; li < col_.markup.size(); ++li) {
        const auto& m = col_.markup[li];
        if (!isPole(m)) continue;
        const OnLine o = closestOn(m, p);
        const float top = o.q.z + kPoleTopRise;
        if (o.seg < 0 || o.dist > kPoleTopLand || prevPos.z < top - 1 || p.z > top + 1) continue;
        const vec2 dir = segDir(m, o.seg), n(-dir.y, dir.x);
        const float side = glm::dot(xy(forward()), n) >= 0 ? 1.0f : -1.0f;
        s_.pos = vec3(xy(o.q), top), s_.yaw = yawOf(n * side), s_.vel = vec3(0);
        s_.ledge = int(li), s_.ledgeSeg = o.seg, s_.ledgeT = o.t, s_.ledgeSide = side, s_.polePara = false;
        s_.fallHeight = s_.fallStartZ - s_.pos.z;
        s_.state = State::Perch;
        play("hpole_perch_ready", true);
        return;
    }
    if (auto g = col_.groundProbe(p + vec3(0, 0, t_.radius), t_.radius + kSkin + 2); g && standable(p, *g)) {
        s_.pos.z = g->point.z;
        land(move);
        return;
    }
    if (tryGrab(prevPos)) return;
    tryGrabPole(prevPos);
    if (tryLadder(true)) return;
    if (tryPerch(true)) return;
    if (!tryClimb(true)) tryRail(true); // ledges, poles, ladders, perches and rock faces win over a rail
}

// Ledge grab: markup type 1 ("ledgegrab") polylines. The hands (hang pose) must pass the ledge height while falling,
// with Lara facing the ledge, from grabReach in front of its line to anywhere over it while her root is still on her
// side: pressed square against the wall under a ledge at its face, the capsule (radius 79) holds the root 79 short of
// the line and the hands, 141.7 ahead, reach 63 over it (a running jump into l2_cliffclimb's ledge 911 missed it).
// A catch is a bad attach - the saving grab - when her root comes to rest more than a limit under where the fall or
// jump began (tru.exe 0x74FDF0 Player_CheckBadAttach, run on every markup attach: player +0x6DC fall start z + 0x6E0 fallStartZOffset - attach point +0x9F8 attachPointZ +
// the markup's +0x68 > limit -> player +0xEE8 badAttach = 1 [O]; +0x68 read as the root's offset under the attach point [I],
// which makes it root to root: the game's stacked drop-down ledges are 1304 (l1_ship_sinking_hall 242 -> 241) to 1427
// (l5_valaskjalf 1488 -> 1485 -> 1484 -> 1483) apart, just over the fall limit). The limit is the +0xC of the fall record (+0xC4 fallRecord) of the jump query in effect (player +0xA84 jumpQuery,
// lara.drm): 711.13 for the ground, hang, pole and ladder jump queries, 1280.03 for the fall states' air grab q44 (and
// q35 / q46 / q47 / q51 / q64 / q71 / q98 / q106); with no query Lara data +0xC14 defaultBadAttachLimit = 951.33 [O-data]. A markup whose
// record has bit 0 of +0x50 flags_50 set is always a bad attach, and state property 0x1A7 forces either [O; neither is in our
// markup data: U]. Which query each of our states stands for: State::Jump / HangJump = a jump query, else q44 [I].
bool Player::badAttach(float attachZ) const { // attachZ: her root at the catch
    const bool jump = s_.state == State::Jump || s_.state == State::HangJump || s_.state == State::WallJump;
    return s_.fallStartZ - attachZ > (jump ? t_.badAttachJump : t_.badAttachFall);
}

// The free hang: tru.exe's player +0xED4 attachSurfaceClass (0x75D6C0 Player_ClassifyAttachSurface) is 1 for a ledge when 0x74F480 Ledge_ProbeBraceWall finds no wall
// under the hang; the anim-graph natives (module 1 fn 7: +0xED4 == 0) then take the `ledgeu_*` branch of the hang states' nodes (30 idle, 33 shimmy, 34 hustle,
// 23 / 27 the leans, 26 the climb-ups, 22 the attach) and the hang jumps are not offered (T573..T580 need cond 0x26C = 691 = braced) [O: decomp
// 0x75D6C0 Player_ClassifyAttachSurface / 0x74F480 Ledge_ProbeBraceWall (zword and Ghidra agree on the structure), node programs dumped from lara.drm]. The probe is the chart's `ledgeBrace` (chart/Ledge.cpp): one
// ray from 90 on her side of the line to Lara data +0x6E6 behind it, at +0x6E4 - +0x252 from the ledge point (0x744E90 Chart_RayWallUnderHang). [I]: at a polyline joint tru.exe probes both
// segments; ours only this one, 40 in from the vertex when the point is within 1% of it; the limb-class shift of the probe at the ends is not ported. [I] REACH: the ray goes max(+0x6E6 = 20, kFreeReach)
// behind the line. With the original's 20 the cliff ledges of l2_cliffclimb (wall 20.2 behind the line at the probe's height, 6.6..33.6 over the hang) and the chimney's l5_valaskjalf 1512 / 1510 (the wall recedes 94.8 below the lip) count
// as free; no Wine trace shows what tru.exe plays there (only l3_main_bedroom 973 / l4_temple 1155 / l2_junglehub 796 braced: wall 0..5.4 behind, l3_chapel 1009 free: none), and the chart's hang jumps would then be gone from
// them (a chimney that can no longer be climbed), so ours keeps them braced until a trace says otherwise; a ledge with no wall within 150 is free by either reading.
constexpr float kFreeReach = 150.0f;
bool Player::hangFreeAt(int markup, int seg, float t, float side) const {
    if (anims_.braceRayBack <= 0 || size_t(markup) >= col_.markup.size()) return false;
    const auto& m = col_.markup[size_t(markup)];
    if (m.type != 1 || seg < 0 || size_t(seg) + 1 >= m.points.size()) return false;
    const float len = segLen(m, seg);
    const float at = len > 80.0f ? (t > len * 0.99f ? len - 40.0f : t < len * 0.01f ? 40.0f : t) : len * 0.5f;
    const vec2 dir = segDir(m, seg), toward = vec2(-dir.y, dir.x) * side;
    const vec3 p = pointOn(m, seg, at) + vec3(0, 0, anims_.braceRayH);
    const vec3 a = p + vec3(toward * 90.0f, 0), b = p - vec3(toward * std::max(anims_.braceRayBack, kFreeReach), 0);
    return !col_.playerRay(a, glm::normalize(b - a), glm::length(b - a));
}

// The clip of the hang set that fits the ledge: the braced name as the code calls it -> the free hang's (ledgeu_*: requests 990 idle, 984 / 985 right, 987 hustle, 994 end,
// 1014 attach, 961 / 1001 / 1018 the climbs, 959 / 1005 the leans' loops) when there is no wall under the hang and the clip exists; else unchanged. The corners keep the braced clips
// (the free ones, ledgeu_concave / convex_*, are not ported).
std::string Player::hangClip(std::string_view braced) const {
    static constexpr std::pair<std::string_view, std::string_view> kFree[] = {
        {"ledgeb_idle", "ledgeu_idle"}, {"ledgeb_attach_M", "ledgeu_attach_U"}, {"ledgeb_attach_S", "ledgeu_attach_U"}, {"ledgeb_attach_U", "ledgeu_attach_U"},
        {"ledgeb_attach_F", "ledgeu_attach_U"}, {"ledgeb_right", "ledgeu_right"}, {"ledgeb_right_2", "ledgeu_right"}, {"ledgeb_right_3", "ledgeu_right"},
        {"ledgeb_idlertol", "ledgeu_right"}, {"ledgeb_right_hustle", "ledgeu_right_hustle"}, {"ledgeb_right_hustle2", "ledgeu_right_hustle"},
        {"ledgeb_right_end", "ledgeu_rightend"}, {"ledgeb_climbup_fast", "ledgeu_climbupground"}, {"ledgeb_jumpuptostand", "ledgeu_climbupground"}, {"ledgeb_climbupflair", "ledgeu_climbupflair"},
        {"ledgeb_jumpuptocrouch", "ledgeu_climbupcrouch"}, {"ledgeb_untargeted_jump_back_antic", "ledgeu_drop_antic_untargeted"}};
    if (s_.ledge >= 0 && braced.starts_with("ledgeb_") && hangFree())
        for (const auto& [from, to] : kFree)
            if (from == braced && anims_.find(to)) return std::string(to);
    return std::string(braced);
}

// Node 34's random pick after a hustle (0x448320 cdc::RandomTarget::PlayRandomEntry: rand % entry count, entries [ledgeb_right_hustle (968), ledgeb_right_hustle2 (967)]; node
// 34 enters when IsPlaying(968) or IsPlaying(967), pc 56..118). The draw is ours [I]: tru.exe's shared generator 0x597780 Rng_LaggedFibonacciNext is not ported; this LCG is seeded alike at
// every start, advanced only by these draws, so a replay repeats.
uint32_t Player::shimmyDraw() {
    shimmyRng_ = shimmyRng_ * 1664525u + 1013904223u;
    return shimmyRng_ >> 16;
}

bool Player::shimmyPick() { return (shimmyDraw() & 1u) == 0; }

bool Player::tryGrab(vec3 prevPos) {
    // Up to twice grabMinVz she still catches [I: tru.exe's limit on a falling catch is not decoded]; the vertical
    // window grows to one tick's fall.
    if (s_.regrabCooldown > 0 || s_.vel.z < 2 * t_.grabMinVz || s_.vel.z > t_.grabMaxVz) return false;
    const vec3 hand = s_.pos + toWorld(anims_.hangHandOffset), prevHand = prevPos + toWorld(anims_.hangHandOffset);
    const float window = std::max(t_.grabWindow, prevHand.z - hand.z);
    for (size_t li = 0; li < col_.markup.size(); ++li) {
        const auto& m = col_.markup[li];
        if (m.type != 1) continue;
        for (size_t si = 0; si + 1 < m.points.size(); ++si) {
            const vec3 p0 = m.points[si], p1 = m.points[si + 1];
            const vec2 seg = xy(p1 - p0);
            const float len2 = glm::dot(seg, seg);
            if (len2 < 1e-4f) continue;
            const float u = std::clamp(glm::dot(xy(hand - p0), seg) / len2, 0.0f, 1.0f);
            const vec3 q = glm::mix(p0, p1, u);
            if (hand.z > q.z + 10.0f || prevHand.z < q.z - window || hand.z < q.z - window) continue;
            // Lara's side of the ledge: the wall is the other side; she must be facing it.
            const vec2 dir = seg / std::sqrt(len2);
            vec2 out(-dir.y, dir.x);
            float side = 1;
            if (glm::dot(xy(s_.pos - q), out) < 0) side = -1, out = -out;
            const float over = glm::dot(xy(hand - q), -out); // hands past the line (> 0) or short of it
            if (over < -t_.grabReach || std::abs(glm::dot(xy(hand - q), dir)) > t_.grabReach) continue;
            if (glm::dot(xy(forward()), -out) < 0.5f) continue;
            s_.ledge = int(li);
            s_.ledgeSeg = int(si);
            s_.ledgeT = u * std::sqrt(len2);
            s_.ledgeSide = side;
            const bool saving = badAttach(q.z - anims_.hangHandOffset.z);
            s_.vel = vec3(0);
            s_.state = State::Hang;
            s_.savingGrab = saving ? t_.savingGrabSeconds : 0.0f;
            play(saving ? "ledgeb_bad_attach_M" : hangClip("ledgeb_attach_M"), false);
            // This physical catch seats her immediately. Only an aimed HangJump
            // seeds the q37 attach blend; a free grapple leap can still carry
            // the previous perch's query and otherwise blend from that old lip.
            if (s_.jumpQuery == 37) s_.jumpQuery = 0;
            placeOnLedge();
            return true;
        }
    }
    return false;
}

// Horizontal poles (markup 4 "pole", 6 "horizpole"): the hands (pole hang pose, Lara turned square to the
// pole) within poleReach of the pole axis, rising or falling inside the zVel window, from grabWindow below the
// axis to poleGrabAbove above it.
bool Player::tryGrabPole(vec3 prevPos) {
    if (s_.regrabCooldown > 0 || s_.vel.z < t_.grabMinVz || s_.vel.z > t_.grabMaxVz) return false;
    for (size_t li = 0; li < col_.markup.size(); ++li) {
        const auto& m = col_.markup[li];
        // Not the pole she just let go of (Drop): l4_traprooms' pole 1337 hangs her feet 9..25 over a rubble mound, where
        // she would slide in reach of it until the re-grab pause ran out [I: tru.exe's let-go state S522 looks for
        // what is below her (q44), not for what she left].
        if (!isPole(m) || int(li) == s_.droppedPole) continue;
        for (int si = 0; size_t(si) + 1 < m.points.size(); ++si) {
            const vec2 dir = segDir(m, si), n(-dir.y, dir.x);
            const float c = glm::dot(xy(forward()), n);
            // Facing across the pole: the perpendicular hang; along it (within 60 degrees): the parallel one
            // (Hpole_para_attach_* of request 1337 [O]; the 30 / 60 degree split is [I]).
            const bool para = std::abs(c) < 0.5f;
            const float side = para ? (glm::dot(xy(forward()), dir) > 0 ? 1.0f : -1.0f) : c > 0 ? 1.0f : -1.0f;
            const float yaw = yawOf(para ? dir * side : n * side);
            const vec3 off = para ? anims_.poleParaHandOffset : anims_.poleHandOffset;
            const vec3 hand = s_.pos + rotYaw(yaw, off), prevHand = prevPos + rotYaw(yaw, off);
            const float window = std::max(t_.grabWindow, prevHand.z - hand.z);
            const float t = std::clamp(glm::dot(xy(hand - m.points[size_t(si)]), dir), 0.0f, segLen(m, si));
            const vec3 q = pointOn(m, si, t);
            if (glm::length(xy(hand - q)) > t_.poleReach) continue;
            if (hand.z > q.z + t_.poleGrabAbove || hand.z < q.z - window) continue;
            s_.ledge = int(li), s_.ledgeSeg = si, s_.ledgeT = t, s_.ledgeSide = side, s_.polePara = para;
            s_.vel = vec3(0);
            s_.state = State::PoleHang;
            s_.takeOffWait = 0;
            play(para ? "Hpole_para_attach_S" : "Hpole_perp_attach_M", false);
            placeOnLedge();
            return true;
        }
    }
    return false;
}

// The leap from a jump onto a pole in reach: tru.exe under Wine (l4_traprooms 1336, a standing and a running jump)
// flies her root in a straight line, no gravity, onto the hang in 11 frames at 60 Hz (0.183 s; 1718 and 1135 units/s
// for 315 and 208 out) [O]. The reach (kPoleLeapReach out, 0..kPoleLeapRise up to the hang root) is [I]: both leaps
// started within it.
constexpr float kPoleLeapTime = 11.0f / 60.0f, kPoleLeapReach = 330.0f, kPoleLeapRise = 250.0f;
bool Player::tryPoleLeap() {
    if (s_.regrabCooldown > 0) return false;
    const vec2 f = xy(forward());
    for (size_t li = 0; li < col_.markup.size(); ++li) {
        const auto& m = col_.markup[li];
        if (!isPole(m)) continue;
        for (int si = 0; size_t(si) + 1 < m.points.size(); ++si) {
            const vec2 dir = segDir(m, si), n(-dir.y, dir.x);
            const float c = glm::dot(f, n);
            const bool para = std::abs(c) < 0.5f; // as tryGrabPole
            const float side = para ? (glm::dot(f, dir) > 0 ? 1.0f : -1.0f) : c > 0 ? 1.0f : -1.0f;
            const float t = std::clamp(glm::dot(xy(s_.pos - m.points[size_t(si)]), dir), 0.0f, segLen(m, si));
            const vec3 d = attachPose(int(li), si, t, side, para).first - s_.pos;
            if (glm::length(xy(d)) > kPoleLeapReach || d.z < 0 || d.z > kPoleLeapRise) continue;
            if (glm::length(xy(d)) > 1 && glm::dot(glm::normalize(xy(d)), f) < 0.5f) continue; // ahead of her
            s_.ledge = int(li), s_.ledgeSeg = si, s_.ledgeT = t, s_.ledgeSide = side, s_.polePara = para;
            s_.vel = d / kPoleLeapTime;
            s_.flight = kPoleLeapTime;
            s_.state = State::HangJump;
            return true;
        }
    }
    return false;
}

// Root and heading for hanging at (markup, seg, t, side). Ledges: facing the wall, hands (hang pose) on the
// ledge; poles: facing along the polyline normal * side (perpendicular hang) or along the polyline * side
// (parallel hang, `para`), hands (that pole pose) on the axis.
std::pair<vec3, float> Player::attachPose(int markup, int seg, float t, float side, bool para) const {
    const auto& m = col_.markup[size_t(markup)];
    const vec2 dir = segDir(m, seg), out = vec2(-dir.y, dir.x) * side;
    const bool pole = isPole(m);
    para = pole && para;
    const float yaw = yawOf(para ? dir * side : pole ? out : -out);
    vec3 off = para ? anims_.poleParaHandOffset : pole ? anims_.poleHandOffset : hangFreeAt(markup, seg, t, side) ? anims_.hangFreeHandOffset : anims_.hangHandOffset;
    // The chart drive sets tru.exe's ledge hang offset (setLedgeHang, 0x74ED30 Chart_LedgeHangTarget_Set); legacy keeps ledgeb_idle's hands on
    // the line (its hand IK and ik_pose depend on that).
    if (!pole && ledgeHang_) off = *ledgeHang_;
    else if (markup == s_.ledge && aimedDrop(s_))
        off = vec3(off.x, -kBracedDepth, kBracedHeight); // preserve the lateral grip selected at release
    return {pointOn(m, seg, t) - rotYaw(yaw, off), yaw};
}

void Player::placeOnLedge() {
    std::tie(s_.pos, s_.yaw) = attachPose(s_.ledge, s_.ledgeSeg, s_.ledgeT, s_.ledgeSide, s_.polePara);
}

// Ledge corners. lara.drm has a corner set for the hang (requests 1030..1046 [O]): ledgeb_concave_right_phase1 (0.27 s,
// a 45 degree turn to the right, ending with the hands 38 in front of the root: ledgeb_concave_idle's pose) and _phase2
// (another 43 degrees, ending in ledgeb_idle's pose), ledgeb_convex_right_phase1 (0.6 s, 206 to the right and 45 degrees
// to the left, hands 212 out: ledgeb_convex_idle) and _phase2 (37 degrees more), the corner idles and their leans
// ledgeb_<concave|convex>_jump_up_antic / _jump_back_antic (loops, requests 1036..1039) [O: clip poses]. Ledge polylines
// turn by ~90 degrees at their corners (openunderworld-work/ladderleans/survey.txt: 740 joints over 45 degrees in the
// units, 573 of them 85..95) [O-data]. Ours [I: the hang group's requests are not decoded, so which state plays which]:
// shimmying onto a joint turning more than 45 degrees plays phase1 into the corner pose (her hands on the joint, facing
// between the two walls), concave where the next segment turns toward her side, convex where it turns away; there the
// corner idle plays, the stick up / back leans, the stick on along the ledge plays phase2 onto the next segment (back the
// way she came: phase2 mirrored onto the first); left = the right clips mirrored. Jumping at a corner is the hang's.
namespace {
constexpr float kCornerTurn = 0.7853982f; // 45 degrees
float jointTurn(const collision::Markup& m, int seg) { // the polyline's turn from seg to seg + 1
    const vec2 a = segDir(m, seg), b = segDir(m, seg + 1);
    return std::atan2(a.x * b.y - a.y * b.x, glm::dot(a, b));
}

// 0x5D0090 -> 0x5D0040 -> 0x5CFF10 also walks other active markup. Its callback 0x5CF760 emits
// corner events (0x5C9170: |cross| > 0.5) on distinct ledges. At a seam the 3-D distance test
// is < 20 (0x5CFC87, 0x5CFDDF). [I] Match oriented ends, nearest first; never weld the pieces:
// each can break independently between the two phases of a turn.
std::pair<int, int> cornerExit(std::span<const collision::Markup> rails, int index, int seg, bool end) {
    const auto& m = rails[size_t(index)];
    const int to = end ? seg + 1 : seg - 1;
    if (to >= 0 && size_t(to) + 1 < m.points.size()) return {index, to};
    if (m.type != 1 || (collision::mud(m) & 0x40000004u) != 0x40000000u) return {-1, -1};
    const vec3 vertex = end ? m.points.back() : m.points.front();
    const vec2 a = segDir(m, seg);
    float best = 20.f * 20.f;
    std::pair<int, int> exit{-1, -1};
    for (size_t i = 0; i < rails.size(); ++i) {
        const auto& next = rails[i];
        if (i == size_t(index) || next.type != 1 || next.points.size() < 2) continue;
        const vec3 gap = vertex - (end ? next.points.front() : next.points.back());
        const float d2 = glm::dot(gap, gap);
        if (d2 >= best || (collision::mud(next) & 0x40000004u) != 0x40000000u) continue;
        const int dst = end ? 0 : int(next.points.size()) - 2;
        if (segLen(next, dst) <= 1e-4f) continue;
        const vec2 b = segDir(next, dst);
        if (std::abs(a.x * b.y - a.y * b.x) <= 0.5f) continue;
        best = d2;
        exit = {int(i), dst};
    }
    return exit;
}
} // namespace

bool Player::startHangCorner(int seg, float along, float lateral) {
    const auto& m = col_.markup[size_t(s_.ledge)];
    const auto [index, to] = cornerExit(col_.markup, s_.ledge, seg, along > 0);
    if (index < 0 || (index == s_.ledge && std::abs(jointTurn(m, std::min(seg, to))) <= kCornerTurn)) return false;
    const auto& next = col_.markup[size_t(index)];
    const vec2 dir = segDir(m, seg), out = vec2(-dir.y, dir.x) * s_.ledgeSide;
    const bool concave = glm::dot(segDir(next, to) * (along > 0 ? 1.0f : -1.0f), out) > 0; // the next wall comes round to her
    const bool mirror = lateral < 0;
    s_.ledgeSeg = seg;
    s_.ledgeT = along > 0 ? segLen(m, seg) : 0.0f;
    const float yawA = attachPose(s_.ledge, seg, s_.ledgeT, s_.ledgeSide).second;
    const float yawB = attachPose(index, to, along > 0 ? 0.0f : segLen(next, to), s_.ledgeSide).second;
    const float mid = yawA + wrapAngle(yawB - yawA) * 0.5f;
    // Wine b20_sprint_jump t404 and t1155_corner_left t264: the convex pivot
    // keeps the hang radius (~161.6) and height (493.83). The idle hands are
    // 212 out and would put the next grip on the narrow post at chapel 1076.
    vec3 hands(0, -kBracedDepth, kBracedHeight);
    if (concave) {
        const anim::Clip* idle = anims_.find("ledgeb_concave_idle");
        hands = idle ? anims_.handsAt(*idle, 0).value_or(anims_.hangHandOffset) : anims_.hangHandOffset;
        if (mirror) hands.x = -hands.x;
    }
    s_.climbFrom = s_.pos, s_.climbYawFrom = s_.yaw;
    s_.climbTo = pointOn(m, seg, s_.ledgeT) - rotYaw(mid, hands);
    s_.climbYawTo = s_.yaw + wrapAngle(mid - s_.yaw);
    s_.state = State::Hang;
    // tru.exe under Wine (l4_temple ledge 1155's corners, w2/Batch20LedgeHang t1155_corner_*; node 118's program: IsPlaying(968 ledgeb_right_hustle) -> request 1032, else 1030): after
    // ledgeb_right_hustle the convex phase 1 starts 2 frames in (request 1032: start 5, blend 3), after any other clip as 1030 (start 4, blend 6) [O]. The concave one (node 116) is 1040 for every clip.
    const bool afterHustle = s_.clip == "ledgeb_right_hustle";
    play(concave ? "ledgeb_concave_right_phase1" : "ledgeb_convex_right_phase1", false, 1, mirror);
    if (afterHustle && !concave) s_.clipTime = s_.clipStart = 2.0 / 30.0;
    return true;
}

bool Player::hangCorner(float lateral, float fw, bool jumpPressed, float dt) {
    const std::string c = s_.clip;
    if (!c.starts_with("ledgeb_concave") && !c.starts_with("ledgeb_convex")) return false;
    const std::string kind = c.starts_with("ledgeb_concave") ? "concave" : "convex";
    if (c.ends_with("_phase1")) {
        const bool hustled = s_.clipStart > 0; // started as request 1032
        if (!warpStep(dt)) return true;
        // The stick still on: straight on into phase 2 (Wine: S469 -> S479 on the tick the clip ended, 1030 -> 1031; after a hustle 1032 -> 1033, start 2, blend 2 = the first frame)
        if (std::abs(lateral) > 0.3f && !jumpPressed) {
            cornerPhase2(kind, lateral, hustled);
            return true;
        }
        play("ledgeb_" + kind + "_idle", true, 1, s_.mirror);
        return true;
    }
    if (c.ends_with("_phase2")) {
        if (warpStep(dt)) {
            // On along the ledge: the shimmy goes on at once, ledgeb_right_3 (964: Wine S432 / S431 296 / 298), after a hustle the hustle again (967, S441 223 / S442 235)
            // [O: w2/Batch20LedgeHang t1155_corner_*]; stick released: the idle.
            const bool hustled = s_.clipStart >= 0, stick = std::abs(lateral) > 0.3f;
            shimmyHustled_ = true;
            if (stick) {
                s_.state = State::Shimmy;
                // Keep the outgoing phase: on a free span node 33 selects 985 (-4), not the
                // idle/loop start 984. Wine b20_sprint_jump, chapel 1076, tick 436.
                play(hangFree() ? "ledgeu_right" : hustled ? "ledgeb_right_hustle2" : "ledgeb_right_3", false, 1, lateral < 0);
            } else {
                play("ledgeb_idle", true);
            }
            placeOnLedge();
        }
        return true;
    }
    if (jumpPressed) return false;
    if (std::abs(lateral) > 0.3f) { // round onto the next segment, or back onto this one
        cornerPhase2(kind, lateral, false);
        return true;
    }
    play("ledgeb_" + kind + (fw > 0.5f ? "_jump_up_antic" : fw < -0.5f ? "_jump_back_antic" : "_idle"), true, 1, s_.mirror);
    advanceClip(dt);
    return true;
}

// Phase 2 of the corner: the clip that takes her round onto the next segment (or back onto this one), its end placement solved against that segment.
void Player::cornerPhase2(const std::string& kind, float lateral, bool afterHustle) {
    const int seg = s_.ledgeSeg;
    const bool atEnd = s_.ledgeT > 0.5f * segLen(col_.markup[size_t(s_.ledge)], seg);
    const bool onward = lateral * (s_.mirror ? -1.0f : 1.0f) > 0;
    int dst = seg;
    if (onward) {
        const auto [index, to] = cornerExit(col_.markup, s_.ledge, seg, atEnd);
        if (index < 0) {
            play("ledgeb_" + kind + "_idle", true, 1, s_.mirror);
            return;
        }
        s_.ledge = index, dst = to;
    }
    const auto& m = col_.markup[size_t(s_.ledge)];
    const float len = segLen(m, dst);
    const bool fromStart = onward ? atEnd : !atEnd; // the joint is dst's start
    const bool mirror = lateral < 0;
    const std::string phase2 = "ledgeb_" + kind + "_right_phase2";
    const anim::Clip* p2 = anims_.find(phase2);
    vec3 mv = p2 ? rootTranslation(*p2, p2->durationSeconds(), false) - rootTranslation(*p2, 0, false) : vec3(0);
    if (mirror) mv.x = -mv.x;
    const float yawDst = attachPose(s_.ledge, dst, fromStart ? 0.0f : len, s_.ledgeSide).second;
    const vec3 hands = s_.pos + rotYaw(s_.yaw, mv) + rotYaw(yawDst, anims_.hangHandOffset); // where the clip ends her
    const float d = std::abs(glm::dot(xy(hands - pointOn(m, dst, fromStart ? 0.0f : len)), segDir(m, dst)));
    const float t = std::clamp(fromStart ? d : len - d, std::min(1.0f, len), std::max(len - 1.0f, 0.0f));
    s_.climbFrom = s_.pos, s_.climbYawFrom = s_.yaw;
    std::tie(s_.climbTo, s_.climbYawTo) = attachPose(s_.ledge, dst, t, s_.ledgeSide);
    s_.climbYawTo = s_.yaw + wrapAngle(s_.climbYawTo - s_.yaw);
    s_.ledgeSeg = dst, s_.ledgeT = t;
    play(phase2, false, 1, mirror);
    if (afterHustle) s_.clipTime = s_.clipStart = 0; // request 1033 (start 2, blend 2)
}

// Balance beam (markup 14): the root within beamAttach of the line (and of its height), on the beam's extent;
// from the ground only when heading along it.
bool Player::tryBeam(std::string_view clip, bool anyHeading) {
    if (s_.regrabCooldown > 0) return false;
    for (size_t li = 0; li < col_.markup.size(); ++li) {
        const auto& m = col_.markup[li];
        if (m.type != 14) continue;
        const OnLine o = closestOn(m, s_.pos);
        if (o.seg < 0 || o.dist > t_.beamAttach || std::abs(s_.pos.z - o.q.z) > t_.beamAttach) continue;
        if (o.u < -t_.beamAttach || o.u > segLen(m, o.seg) + t_.beamAttach) continue;
        const vec2 dir = segDir(m, o.seg);
        const float c = glm::dot(xy(forward()), dir);
        if (!anyHeading && std::abs(c) < 0.7f) continue;
        s_.ledge = int(li), s_.ledgeSeg = o.seg, s_.ledgeT = o.t, s_.ledgeSide = c >= 0 ? 1.0f : -1.0f;
        s_.pos = o.q;
        s_.yaw = yawOf(dir * s_.ledgeSide);
        s_.vel = vec3(0);
        s_.state = State::Beam;
        s_.balance = {};
        s_.beamStopped = false;
        play(clip, false);
        return true;
    }
    return false;
}

// Standing within 250 [I] of a ledge (markup 1; a hurdle_onto leaves her 208 past it) at floor height whose far side
// (away from Lara) drops more than 200 within 240 units of the line (ledge lines can sit well inside the collision
// top: l4_pool 1253 by up to ~180):
// drop_to_ledgeb, which starts facing the drop and turns half round into the hang. Placed so the clip's root
// ends on the hang pose.
bool Player::tryDropToHang() {
    int best = -1;
    OnLine bestOn;
    float bestSide = 1;
    for (size_t li = 0; li < col_.markup.size(); ++li) {
        const auto& m = col_.markup[li];
        if (m.type != 1) continue;
        const OnLine o = closestOn(m, s_.pos);
        if (o.seg < 0 || o.dist > 250.0f || o.dist >= bestOn.dist || std::abs(o.q.z - s_.pos.z) > 40.0f) continue;
        const vec2 dir = segDir(m, o.seg), n(-dir.y, dir.x);
        const float side = glm::dot(xy(s_.pos - o.q), n) > 0 ? -1.0f : 1.0f; // hang on the side away from Lara
        if (!openBelow(col_, m, o.seg, o.t, side)) continue;
        best = int(li), bestOn = o, bestSide = side;
    }
    if (best < 0) return false;
    dropToHang(best, bestOn.seg, bestOn.t, bestSide);
    return true;
}

// The safety drop: stepping, running or rolling off an edge that carries a ledge she turns and hangs from it, no key
// (lara.drm chart T114 out of the ground states S7 / S8 / S59 / S75 ...: PSCCF_IsFalling, the state's jump target a
// ledgegrab (cond 0x262 type 610) with result flag 6 and not 7 (0x76F760 PSCCF_MarkupQueryFlag), its entry not 5 / 7..10 -> S534 -> the
// attach states S542..S544 of the hang group [O-chart]). tru.exe under Wine, l4_temple ledge 1155: walking and
// running off the block's edge both end hanging from it ~1.0 s later, no key [O]. [I]: the result flags' geometry is
// not decoded; ours takes the ledge of tryDropToHang (level with her feet, open below) within kSafetyReach of where
// she left the ground, on the side she is heading to, and plays the Crouch drop's drop_to_ledgeb. Not while she
// stands roped: off an edge on the grapple line she hangs from the rope (chart T1409, the roped ground states are
// not T114's sources [O-chart]).
constexpr float kSafetyReach = 150.0f;
bool Player::trySafetyDrop(vec3 vel, std::string_view clip, bool act, float extra) {
    const bool backing = s_.state == State::GrapplePull && s_.grappleContact() && s_.clip == "combat_runback";
    if ((s_.grappleUid && !backing) || s_.regrabCooldown > 0 || glm::length(xy(vel)) < 1.0f) return false;
    const vec2 heading = glm::normalize(xy(vel));
    int best = -1;
    OnLine bestOn;
    float bestSide = 1;
    for (size_t li = 0; li < col_.markup.size(); ++li) {
        const auto& m = col_.markup[li];
        if (m.type != 1) continue;
        const OnLine o = closestOn(m, s_.pos);
        if (o.seg < 0 || o.dist > kSafetyReach + extra || o.dist >= bestOn.dist || std::abs(o.q.z - s_.pos.z) > 40.0f) continue;
        const vec2 dir = segDir(m, o.seg), n(-dir.y, dir.x);
        const float side = glm::dot(heading, n) > 0 ? 1.0f : -1.0f; // hang on the side she is going off
        if (std::abs(glm::dot(heading, n)) < 0.5f || !openBelow(col_, m, o.seg, o.t, side)) continue;
        best = int(li), bestOn = o, bestSide = side;
    }
    if (best < 0) return false;
    if (backing) { // T1406. S336 keeps the rope and aligns the clip's marker to the target edge.
        const vec2 dir = segDir(col_.markup[size_t(best)], bestOn.seg);
        const vec3 out = vec3(-dir.y, dir.x, 0) * bestSide;
        constexpr std::string_view runoff = "grapple_rappel_ledge_runoff_back";
        const auto* c = anims_.find(runoff);
        if (!c || !grappleBeyondEdge(s_.pos, ropePivot(s_), out) || !anims_.boneAt(*c, 0, 107)) return false;
        if (!act) return true;
        s_.aimMarkup = best, s_.aimSeg = bestOn.seg, s_.aimT = bestOn.t, s_.aimSide = bestSide;
        s_.climbNormal = out;
        s_.climbFrom = s_.pos;
        s_.climbTo = bestOn.q;
        s_.climbYawFrom = s_.yaw;
        s_.climbYawTo = yawOf(-xy(out));
        s_.state = State::GrappleRappel;
        s_.vel = vec3(0);
        s_.stroke = {};
        s_.flight = 0;
        play(runoff, false);
    } else if (act) dropToHang(best, bestOn.seg, bestOn.t, bestSide, clip, true);
    return true;
}

// blend: the safety drop's attach states (S542..S544, anim target property 410) carry her from where she is onto the
// clip's start pose linearly in kDropAttachBlend (tru.exe under Wine, l4_temple ledge 1155, gameplaygoal/inputrules/
// wine2.txt [O]: walking off, 0.9 back and 13 down, her heading turned 0.57 rad onto the clip's; running off, 117 back
// from where she had run on to, the same 13 down and the same end - both linear over 10 ticks of the 60 Hz trace, after
// which the two drops are the same to 0.01). The Crouch drop (another attach state, 0d9da390 in that trace) does not.
constexpr float kDropAttachBlend = 10.0f / 60.0f;
void Player::dropToHang(int ledge, int seg, float t, float side, std::string_view clip, bool blend) {
    const vec3 from = s_.pos;
    const float fromYaw = s_.yaw;
    const float bestSide = side;
    s_.ledge = ledge, s_.ledgeSeg = seg, s_.ledgeT = t, s_.ledgeSide = side;
    const auto [hang, hangYaw] = attachPose(s_.ledge, s_.ledgeSeg, s_.ledgeT, bestSide);
    s_.state = State::DropToHang;
    s_.vel = vec3(0);
    play(anims_.find(clip) ? clip : std::string_view("drop_to_ledgeb"), false);
    s_.pos = hang, s_.yaw = hangYaw;
    if (const anim::Clip* c = anims_.find(s_.clip)) {
        const double end = c->durationSeconds();
        const float base = hangYaw - rootYaw(*c, end, false);
        s_.yaw = wrapAngle(base + rootYaw(*c, s_.clipTime, false));
        s_.pos = hang - rotYaw(base, rootTranslation(*c, end, false) - rootTranslation(*c, s_.clipTime, false));
    }
    s_.flight = 0;
    if (!blend) return;
    // the blend: climbFrom / climbYawFrom where she was, climbTo / climbYawTo the clip's start, flight the time left
    s_.climbFrom = from, s_.climbYawFrom = fromYaw, s_.climbTo = s_.pos, s_.climbYawTo = fromYaw + wrapAngle(s_.yaw - fromYaw);
    s_.flight = kDropAttachBlend;
    s_.pos = from, s_.yaw = fromYaw;
}

// The hang's clearance class, tru.exe 0x74E290 Player_ComputeHangClearanceClass (run on the attached ledgegrab by 0x76D010 PlayerChart_MarkupAttachInit in the segment frame of
// 0x737D60 Markup_GetSegmentFrame; result in player data +0xEDC clearanceResult, read by the chart's PSCCF_Markup_ClearanceResult) with lara.drm player data
// [O: decomp]: a ray 252 (+0x6F0 markupMoveVector) above the ledge from 100 (+0x6E8 clearanceRayBack) on her side to 139 (+0x6EA clearanceRayOver) over the top hitting
// something = the shelf test 0x74E160 Player_HangShelfClearanceTest (0x74BB50 Ledge_JunctionShelfTest == 1: 8, the wall-hug shelf; == 2: 11, wall too close), else 1; no
// hit: the first surface down from 252 over the point 139 over the top 30 below to 40 above the ledge (0x72BAE0 Ledge_FloorWithinClearanceBand), then
// the room above 69.5 over the top from 252 up to +0x10 = 512.01: all of it = 2 (ledgeb_climbup_fast), from +0x14 =
// 260 = 5 (onto the top crouching), less = 1; no top = 1 (a beam narrower than 139, a top that drops away).
// The chart (S530 T558 / T573 / T563, S439): 2 climbs up, 11 jumps up, anything else goes on to S439 (5 crouching,
// 8 the wall hug, a balance beam as the jump target bbeam_ledgeu_climbup). Classes 0 / 12 (0x7375C0 Player_CheckGroundUnderHang's check of what
// is under her) are not modelled [I].
// Its rays are the player code's (0x74E290 Player_ComputeHangClearanceClass: 0x4935F0 Collision_CastSegment, and 0x72BAE0 Ledge_FloorWithinClearanceBand / 0x7144B0 Player_CastLineQuery_7144B0 -> 0x70B5A0 Player_CastLineQuery -> 0x493330 COLLIDE_RayQuery; ray flags 0x2C19E7 [O decomp]):
// they pass terrain groups flagged 0x800 (CollisionMesh::playerRay). l5_valaskjalf's central steps to the hammer
// chamber carry such a group (5, 0x6005FB00): a smooth ramp over the treads from ledge 1542 up, face mask 1,
// client flags 0xA0, material 0x14; with it the point 139 over the top is 69.5 up (class 1), without it the first
// tread at the ledge's height (class 2, the pull-up the walkthrough's "up the central steps" needs).
int Player::hangClearance() const {
    const int c = hangClearanceClass();
    return c == 11 ? 1 : c; // [I] the controller has no up jump without a target: 11 plays as 1
}

// Clearance above the lip from the ledge's approach side. A sliver of floor behind it can carry
// the floor probe while the wall in front of the top blocks Lara's body.
static int ledgeRoomClass(const collision::CollisionMesh& col, vec3 q, vec3 top) {
    constexpr float kRayZ = 252.0f, kBack = 100.0f, kOver = 139.0f, kStand = 512.0101f, kCrouch = 260.0f;
    if (col.playerRay(q - top * kBack + vec3(0, 0, kRayZ), top, kBack + kOver))
        return 11; // 0x74E160 Player_HangShelfClearanceTest: 0x74BB50 Ledge_JunctionShelfTest's 2 (a wall in front of the top)
    const auto floor = col.playerRay(q + top * kOver + vec3(0, 0, kRayZ), vec3(0, 0, -1), kRayZ + 30.0f);
    const float dz = floor ? floor->point.z - q.z : -30.0f;
    if (!(dz > -30.0f && dz < 40.0f)) return 1;
    const vec3 above = q + top * (kOver * 0.5f) + vec3(0, 0, kRayZ);
    const auto roof = col.playerRay(above, vec3(0, 0, 1), kStand - kRayZ);
    const float room = roof ? kRayZ + roof->t : kStand;
    return room >= kStand ? 2 : room < kCrouch ? 1 : 5;
}

int Player::hangClearanceClass() const {
    const auto& m = col_.markup[size_t(s_.ledge)];
    const int room = ledgeRoomClass(col_, pointOn(m, s_.ledgeSeg, s_.ledgeT), forward());
    if (room == 11) {
        const vec2 d = segDir(m, s_.ledgeSeg);
        if (glm::dot(vec2(-d.y, d.x), xy(forward())) > 0.7f && shelfAt(s_.ledge, s_.ledgeSeg, s_.ledgeT)) return 8;
    }
    return room;
}

// Hanging from a ledge with a balance beam (markup 14) as the jump target: the chart's S439 T698 (jump target type
// 625 = beam) -> S882 -> S885 bbeam_ledgeu_climbup (request 184) -> the beam idle [O-data]. Lara's root does not move
// in the clip: it stands on the beam line from the start, the hands 105 behind it and 28.6 to her side, where the
// ledge is (the clip's last pose is bbeam_idle's) [O: clip]. Which beam the hang-up query picks: the one along the
// ledge, its line within 100 over the top and 60 of its height [I] (l3_chapel: ledges 63 apart round 63-wide beams).
bool Player::tryHangToBeam() {
    const auto& lm = col_.markup[size_t(s_.ledge)];
    const vec3 q = pointOn(lm, s_.ledgeSeg, s_.ledgeT);
    const anim::Clip* c = anims_.find("bbeam_ledgeu_climbup");
    if (!c) return false;
    const auto hands = anims_.handsAt(*c, clipBlend("", "bbeam_ledgeu_climbup").startSeconds);
    if (!hands) return false;
    for (size_t li = 0; li < col_.markup.size(); ++li) {
        const auto& m = col_.markup[li];
        if (m.type != 14) continue;
        const OnLine o = closestOn(m, q);
        if (o.seg < 0 || o.dist > 100.0f || std::abs(o.q.z - q.z) > 60.0f) continue;
        vec3 grip = q;
        if (glm::dot(xy(o.q - q), xy(forward())) < 0) {
            // A jump can select the far side of a narrow ledge loop (1009 around 1031).
            // The beam must still be in front of Lara, between two opposite edges of the
            // same ledge. Match the hands to the near edge, never an unrelated rear beam.
            const OnLine near = closestOn(lm, 2.0f * o.q - q);
            if (near.seg < 0 || near.seg == s_.ledgeSeg || near.dist >= o.dist ||
                glm::dot(segDir(lm, near.seg), segDir(lm, s_.ledgeSeg)) >= 0 ||
                glm::dot(xy(near.q - o.q), xy(q - o.q)) >= 0 ||
                glm::dot(xy(near.q - s_.pos), xy(forward())) < 0 ||
                glm::length(xy(near.q - o.q)) > 100.0f || std::abs(near.q.z - o.q.z) > 60.0f) continue;
            grip = near.q;
        }
        const vec2 dir = segDir(m, o.seg);
        for (const float side : {1.0f, -1.0f}) {
            const float yaw = yawOf(dir * side);
            const vec3 h = rotYaw(yaw, *hands);
            if (glm::dot(xy(h), xy(grip - o.q)) <= 0) continue; // her hands on the ledge's side of the beam
            // root on the line where the hands reach the ledge point
            int seg = o.seg;
            float t = o.t;
            moveAlong(m, seg, t, -glm::dot(xy(h), dir));
            s_.ledge = int(li), s_.ledgeSeg = seg, s_.ledgeT = t, s_.ledgeSide = side;
            s_.pos = pointOn(m, seg, t);
            s_.yaw = yaw;
            s_.vel = vec3(0);
            s_.state = State::Beam;
            s_.balance = {};
            s_.beamStopped = false; // a previous beam's open end must not hold the new one (641 -> 792)
            play("bbeam_ledgeu_climbup", false);
            return true;
        }
    }
    return false;
}

// ---- obstacles: ledges (markup 1) met from the ground (docs/GAMEPLAY.md "Obstacles") ----
// lara.drm's obstacle anim requests are blend spaces (object DTP +0x60 animPatterns, 0x24-byte records; tru.exe 0x4428A0 AnimLayer_PlayPattern syncs
// their clips by phase) whose clips are named by height and depth in cm, 1 cm = 3.16050 units: the exe's own
// 158.02501 / 316.05002 / 474.075 / 632.1 (0x707C60 FreeClimb_RootFromHold, 0x72CCD0 Ledge_WithinDepth316, 0x7396E0 Grapple_ProbeAttachWall, our probe of the clips' root motion).
//   127 hurdle_ground_attach_low_50 / _low_100, 128 _mid_100 / _mid_150, 129 _high_150 / _high_200: no root motion; the
//       mid / high ones end with the hands 103 ahead on an edge that high (323 / 477 / 480 / 642), the low ones hop
//   132 hurdle_low_onto / _100 (rise 162.7 / 316.1), 133 hurdle_onto (317.3): onto the top
//   130 hurdle_low_over / _over_low_long_50 / _low_over_100 / _over_low_long_100 (640 / 860 / 635 / 907 forward),
//       131 hurdle_over / _over_long_100 (594 / 722): over a thin obstacle back to the same floor
//   134 hurdle_to_ledgeb_low_25 / _65 / _100, 135 _mid_*: over the top (79 / 205 / 316 deep: 332 / 459 / 571
//       forward) and down its far side into a hang, turning half round
//   139 hurdle_down_low_50 / _100, 141 _mid_100 / _mid_150, 140 _mid_150 / _high_200: down 158..632 off a ledge
//   147 / 149 / 148 hurdle_ground_attach_*_cancel: back off the attach (low / mid / high), 107-110 back
// Selection: lara.drm's player state chart (decoded, docs/GAMEPLAY.md "Obstacles"; tool openunderworld-work/hurdles/sc.py):
// - the ground locomotion states (chart S724 / S730) run markup query 96 (state property 0x21D); its winning ledge is
//   classed by the ledge markup table (objdata +0x121C0 ledgeClassTable, evaluated by 0x728650 Ledge_ClassifyMarkup): the floor 94.8 out from the ledge on
//   her side 154.87..312.90 / 312.90..474.08 / 474.08..635.27 below it = class 5 / 6 / 7 (up), the same drop beyond a
//   ledge she stands on = 8 / 9 / 10 (down), each also needing the clearance test 0x727BF0 Ledge_ClearanceTest. On the ground, class 5 goes
//   straight into S958 (no attach clip: low onto / over / far-side hang), 6 only bumps (wall_collide_mid, not played),
//   8 / 9 / 10 play the down clips (S996 / S995 / S994); from the jump states (S289, running jump S775) class 6 / 7 play
//   the mid / high attach (S959 / S957; 5 again S958): mid / high need the jump.
// - the hurdle parent S954 runs action 0x201 = 0x73DFF0 Hurdle_ClassifyPastLedge on entry, which classes what is past the ledge (player +0x6C hurdleClass,
//   condition 0x1D1): see hurdleClass. 0 over (S971 / S981), 1 onto (S974 / S980), 2 onto the far side into a hang
//   (S966 / S983, the jump target a ledge); unclassed (-1) falls to onto. (3 / 4 / 5 = the same with flair clips when
//   0x72F360 Hurdle_CheckFlairRoom finds room around her; not played.)
// - anim target 0x273 (0x73DD70 Player_AnimTargetHurdleAlign, state property 0x19A): the root is drawn to the ledge point + 86.94 out (property
//   0x119 of S954) at her own height (0x11A = 0); down (S997): on the line, heading the normal + 180 (0x11C). We measure
//   from the face under the line (l4_pool 1253's line sits up to ~180 back: on the line she sank into the rock).
// - cancel: stick back (conditions 0x192 MoveDir 411) during the attach (S959 -> S961, request 149 / 148 / 147).
namespace {
constexpr float kCm50 = 158.02501f, kCm100 = 316.05002f, kCm150 = 474.075f, kCm200 = 632.1f;
// ledge markup class table (objdata +0x121C0 ledgeClassTable): class 5..7 / 8..10 bands of the floor 94.815 out below the ledge
constexpr float kBand0 = 154.86726f, kBand1 = 312.89508f, kBand2 = 474.08347f, kBand3 = 635.27185f;
constexpr float kFloorOut = 94.815f, kAttachOut = 86.94f; // 0x728650 Ledge_ClassifyMarkup; S954 property 0x119
float span(float v, float a, float b) { return std::clamp((v - a) / (b - a), 0.0f, 1.0f); }

// What is past the ledge point q for a hurdle along f (tru.exe 0x73DFF0 Hurdle_ClassifyPastLedge, tuning objdata +0x530 hurdleTuning): rays along f from 6.32
// behind q to 474.08 past it at 237.04 and then 31.61 above q: a hit within 237.04 = -1, beyond = 1 (onto); else a
// down ray 347 + 6.32 past q from 37.9 above to 53.7 below it: a top there = 1; none = 2 when a ledge along the top's far
// end can be hung from (query 100 in the original; ours the nearest ledge within 200 of where the top ends) unless a
// floor lies within 632 below 158 past it (then 0), else 0 (over).
struct Past { int cls = 1; int li = -1, seg = 0; float t = 0, side = 1, depth = 0; };
Past hurdleClass(const collision::CollisionMesh& col, vec3 q, vec2 f) {
    Past p;
    for (const float z : {237.04f, 31.606f})
        if (const auto hit = col.raycast(vec3(xy(q) - f * 6.321f, q.z + z), vec3(f, 0), kBand2 + 6.321f)) {
            p.cls = hit->t < 237.04f ? -1 : 1;
            return p;
        }
    if (col.raycast(vec3(xy(q) + f * 353.321f, q.z + 37.926f), vec3(0, 0, -1), 91.642f)) return p; // onto
    float k = 20;
    for (; k < 353.0f; k += 20)
        if (!col.raycast(vec3(xy(q) + f * k, q.z + 37.926f), vec3(0, 0, -1), 91.642f)) break;
    p.depth = k - 20;
    const vec3 far = q + vec3(f * p.depth, 0);
    float best = 200.0f;
    p.cls = 0;
    for (size_t fi = 0; fi < col.markup.size(); ++fi) {
        const auto& fm = col.markup[fi];
        if (fm.type != 1) continue;
        const OnLine fo = closestOn(fm, far);
        if (fo.seg < 0 || fo.dist >= best || std::abs(fo.q.z - q.z) > 40.0f || glm::dot(xy(fo.q - q), f) < 20.0f) continue;
        const vec2 n(-segDir(fm, fo.seg).y, segDir(fm, fo.seg).x);
        if (std::abs(glm::dot(n, f)) < 0.7f) continue;
        const float side = glm::dot(n, f) > 0 ? 1.0f : -1.0f;
        best = fo.dist;
        const bool floor = bool(col.raycast(fo.q + vec3(n * side * 158.0f, 6.321f), vec3(0, 0, -1), kCm200 + 12.642f));
        p.cls = floor ? 0 : 2, p.li = int(fi), p.seg = fo.seg, p.t = fo.t, p.side = side;
    }
    return p;
}
// Ledge class test 0 (0x727BF0 Ledge_ClearanceTest; tuning +0x6E8 100, +0x6EA 139, +0x6F0 252, +0x10 height 512), its segments in the
// ledge's frame (out = away from the top, up): over the top 252 above the ledge from 100 out to 139 onto it (both ways)
// and a standing column 69.5 onto the top from 31.6 to 543.6 above it must be clear. Its first segment (100 out,
// 252 below to 252 above) would cross the floor under every low ledge as we read the frame: not applied [U].
bool ledgeClear(const collision::CollisionMesh& col, vec3 q, vec2 out) {
    const auto p = [&](float y, float z) { return q + vec3(out * y, z); };
    // 0x727BF0 calls 0x7277E0, which casts 0x2C19E7 at 0x72785E. Use the same one-sided
    // player rays as the chart: motorcycle barriers can run flush with a climbable lip.
    const auto clear = [&](vec3 a, vec3 b) { const vec3 d = b - a; return !col.playerRayOneSided(a, glm::normalize(d), glm::length(d)); };
    return clear(p(100, 252), p(-139, 252)) && clear(p(-139, 252), p(100, 252)) && clear(p(-69.5f, 31.605f), p(-69.5f, 512.0f + 31.605f));
}
// Face under the ledge point q seen from `from` along -out at 20 below the top (q when nothing is hit or it is behind).
vec3 faceEdge(const collision::CollisionMesh& col, vec3 from, vec3 q, vec2 out) {
    const float toLine = glm::dot(xy(from - q), out);
    if (const auto hit = col.raycast(vec3(xy(from), q.z - 20), vec3(-out, 0), std::max(toLine, 0.0f) + 10); hit && hit->t < toLine)
        return vec3(xy(from) - out * hit->t, q.z);
    return q;
}
} // namespace

int hurdlePastClass(const collision::CollisionMesh& col, vec3 q, vec2 f) { return hurdleClass(col, q, f).cls; }

bool Player::tryHurdle(bool jumped) {
    for (size_t li = 0; li < col_.markup.size(); ++li) {
        const auto& m = col_.markup[li];
        if (m.type != 1) continue;
        const OnLine o = closestOn(m, s_.pos);
        if (o.seg < 0 || o.u < 0 || o.u > segLen(m, o.seg) || o.dist > t_.radius + 120.0f + 200.0f) continue;
        // Test the lip against Lara before classifying its local floor: that floor can be another storey.
        // lara.drm q96 entry 0x2BF54, kind 4 (tru.exe 0x725870): source 4 above 28 (root + 28.445) by
        // (35, 410]. Jump entry 0x2C0C0 also admits (300, 885] above the root, excluding class 5.
        const float queryRise = o.q.z - (s_.pos.z + 28.445007f);
        const bool groundReach = queryRise > 35 && queryRise <= 410;
        const float rise = o.q.z - s_.pos.z;
        const bool jumpReach = jumped && rise > 300 && rise <= 885;
        if (!groundReach && !jumpReach) continue;
        vec2 out = vec2(-segDir(m, o.seg).y, segDir(m, o.seg).x);
        if (glm::dot(xy(s_.pos - o.q), out) < 0) out = -out; // Lara's side
        if (glm::dot(xy(forward()), -out) < 0.6f) continue;
        const vec3 edge = faceEdge(col_, s_.pos, o.q, out);
        const float reach = glm::dot(xy(s_.pos - edge), out);
        if (reach < -1.0f || reach > t_.radius + (jumped ? 120.0f : 40.0f)) continue; // [U] query 96's reach
        const auto below = col_.groundProbe(vec3(xy(edge) + out * kFloorOut, o.q.z + 60), kBand3 + 200.0f);
        const float h = o.q.z - (below ? below->point.z : s_.pos.z);
        const int band = h <= kBand0 ? -1 : h <= kBand1 ? 0 : h <= kBand2 ? 1 : h <= kBand3 ? 2 : -1;
        if (band < 0 || (band == 0 ? !groundReach : !jumped)) continue; // 6 / 7 only from the jump states
        if (!anims_.find("hurdle_low_onto") || !ledgeClear(col_, o.q, out)) continue;
        const Past past = hurdleClass(col_, o.q, xy(forward()));
        PlayerState::Hurdle hu;
        hu.edge = edge, hu.out = out, hu.h = h, hu.endZ = o.q.z;
        if (const auto top = col_.groundProbe(vec3(xy(edge) - out * 40.0f, o.q.z + 60), 100); top && std::abs(top->point.z - o.q.z) <= 40)
            hu.endZ = top->point.z;
        // blend weights: requests' axes (state properties 0x0E6 / 0x0E7: 158.1..316.2 / 316.2..474.1 / 474.1..632.2)
        const float hw = band == 0 ? span(h, kCm50, kCm100) : band == 1 ? span(h, kCm100, kCm150) : span(h, kCm150, kCm200);
        if (past.cls == 2) {
            hu.next = PlayerState::Hurdle::ToLedge, hu.farLedge = past.li, hu.farSeg = past.seg, hu.farT = past.t, hu.farSide = past.side;
            hu.alt = past.depth > 205.4f; // depth axis 79.06 / 205.4 / 316.2 (S977 properties 0x0E5..0x0E7)
            hu.mix = hu.alt ? span(past.depth, 205.4f, kCm100) : span(past.depth, 79.06f, 205.4f);
        } else if (past.cls == 0) {
            hu.next = PlayerState::Hurdle::Over, hu.endZ = s_.pos.z;
            // depth axis 316.2..632.2 (S971 properties 0x0E6 / 0x0E7; its height axis 0x0E9 / 0x0EA 158.1..316.2): [U]
            // which distance; ours from her root to the top's far end
            const float dw = span(reach + past.depth + kAttachOut, kCm100, kCm200);
            hu.alt = band == 0 && dw >= 0.5f;
            hu.mix = band == 0 ? hw : dw;
        } else {
            hu.next = PlayerState::Hurdle::Onto;
        }
        // Low onto: where the request's root motion ends must be on the top; tru.exe under Wine (the prologue slab, 34
        // degrees off square) started it moved ~50 along the ledge, away from the slab's corner: the nearest start up to
        // 100 along it whose landing is on the top (0, 25, -25, ... [I] the step).
        float along = 0;
        if (band == 0 && hu.next == PlayerState::Hurdle::Onto) {
            const anim::Clip *ca = anims_.find("hurdle_low_onto"), *cb = anims_.find("hurdle_low_onto_100");
            if (!ca || !cb) continue;
            const double t0 = clipBlend("", "hurdle_low_onto").startSeconds;
            const vec3 tr = glm::mix(rootTranslation(*ca, ca->durationSeconds(), false) - rootTranslation(*ca, t0, false),
                                     rootTranslation(*cb, cb->durationSeconds(), false) - rootTranslation(*cb, t0 / ca->durationSeconds() * cb->durationSeconds(), false), hw);
            const vec2 land = xy(s_.pos) + out * (kAttachOut - reach) + xy(rotYaw(s_.yaw, tr));
            const auto supported = [&](float a) {
                if (o.u + a < 0 || o.u + a > segLen(m, o.seg)) return false;
                const auto g = col_.groundProbe(vec3(land + segDir(m, o.seg) * a, o.q.z + 100), 140);
                return g && g->normal.z >= t_.minFloorNormalZ && std::abs(g->point.z - o.q.z) <= 40;
            };
            while (!supported(along) && along > -100.0f) along = along > 0 ? -along : 25.0f - along;
            if (!supported(along)) continue;
            if (const auto g = col_.groundProbe(vec3(land + segDir(m, o.seg) * along, o.q.z + 100), 140)) hu.endZ = g->point.z;
        }
        s_.pos += vec3(segDir(m, o.seg) * along, 0);
        hu.edge += vec3(segDir(m, o.seg) * along, 0);
        s_.ledge = int(li), s_.ledgeSeg = o.seg, s_.ledgeT = std::clamp(o.t + along, 0.0f, segLen(m, o.seg)), s_.ledgeSide = 1;
        s_.vel = vec3(0);
        s_.state = State::ClimbUp;
        s_.hurdle = hu;
        if (band == 0) { // S958: no attach clip
            s_.hurdle.draw = true, s_.hurdle.drawOff = out * (kAttachOut - reach);
            s_.mix = hw;
            startHurdleFollowUp(true);
        } else if (band == 1) {
            playMix("hurdle_ground_attach_mid_100", "hurdle_ground_attach_mid_150", hw);
        } else {
            playMix("hurdle_ground_attach_high_150", "hurdle_ground_attach_high_200", hw);
        }
        return true;
    }
    return false;
}

// Down off an obstacle (ledge class 8 / 9 / 10: chart S724 -> S996 / S995 / S994, no other condition): walking or
// running at the edge of a ledge's top she stands on (the class test: ledge less than 6.33 above her feet), facing it
// within 53 degrees, the floor 94.8 out past the ledge 154.87..312.90 / ..474.08 / ..635.27 below it: request 139 / 141 /
// 140, weighted 158.1..316.2 / 316.2..474.1 / 474.1..632.2 (S996 properties 0x0E6 / 0x0E7), heading the ledge normal +
// 180 from the line (S997 property 0x11C, 0x119 = 0); the drop scaled to the floor. Trigger distance: the top ending
// within radius + 40 ahead [U: query 96's reach].
bool Player::tryHurdleDown() {
    for (size_t li = 0; li < col_.markup.size(); ++li) {
        const auto& m = col_.markup[li];
        if (m.type != 1) continue;
        const OnLine o = closestOn(m, s_.pos);
        if (o.seg < 0 || o.u < 0 || o.u > segLen(m, o.seg) || o.dist > 400.0f || std::abs(o.q.z - s_.pos.z) > 40.0f) continue;
        vec2 out = vec2(-segDir(m, o.seg).y, segDir(m, o.seg).x);
        if (glm::dot(xy(forward()), out) < 0) out = -out;
        if (glm::dot(xy(forward()), out) < 0.6f) continue;
        // the ledge ahead of her (she stands on its top side; a ledge she has just climbed over is behind her)
        if (glm::dot(xy(o.q - s_.pos), out) < -20.0f) continue;
        float k = 0; // where the top ends ahead
        for (; k <= t_.radius + 40.0f; k += 10.0f) {
            const auto g = col_.groundProbe(vec3(xy(s_.pos) + out * k, s_.pos.z + 60), 100);
            if (!g || g->normal.z < t_.minFloorNormalZ || std::abs(g->point.z - s_.pos.z) > 40.0f) break;
        }
        if (k > t_.radius + 40.0f || std::abs(glm::dot(xy(s_.pos) + out * k - xy(o.q), out)) > 200.0f) continue; // no edge near / not at this ledge
        if (o.q.z - s_.pos.z >= 6.3281126f || !ledgeClear(col_, o.q, out)) continue; // 0x7260B0 Ledge_ClassKindTest kind 2, test 0
        const auto below = col_.groundProbe(vec3(xy(s_.pos) + out * (k + kFloorOut), s_.pos.z + 60), kBand3 + 120.0f);
        if (!below || below->normal.z < t_.minFloorNormalZ) continue;
        const float d = o.q.z - below->point.z;
        if (d <= kBand0 || d > kBand3) continue;
        const std::string_view a = d <= kBand1 ? "hurdle_down_low_50" : d <= kBand2 ? "hurdle_down_mid_100" : "hurdle_down_mid_150";
        const std::string_view b = d <= kBand1 ? "hurdle_down_low_100" : d <= kBand2 ? "hurdle_down_mid_150" : "hurdle_down_high_200";
        const float w = d <= kBand1 ? span(d, kCm50, kCm100) : d <= kBand2 ? span(d, kCm100, kCm150) : span(d, kCm150, kCm200);
        const anim::Clip *ca = anims_.find(a), *cb = anims_.find(b);
        if (!ca || !cb) continue;
        const vec2 land = xy(s_.pos) + out * -glm::mix(rootTranslation(*ca, ca->durationSeconds(), false).y, rootTranslation(*cb, cb->durationSeconds(), false).y, w);
        const auto g = col_.groundProbe(vec3(land, s_.pos.z + 60), kBand3 + 120.0f);
        if (!g || g->normal.z < t_.minFloorNormalZ || std::abs(g->point.z - below->point.z) > t_.stepUp) continue;
        s_.hurdle = {};
        s_.hurdle.next = PlayerState::Hurdle::Down;
        s_.hurdle.edge = g->point;
        s_.hurdle.out = -out;
        s_.hurdle.h = -d;
        s_.hurdle.endZ = g->point.z;
        s_.yaw = yawOf(out);
        s_.vel = vec3(0);
        s_.state = State::ClimbUp;
        playMix(a, b, w);
        return true;
    }
    return false;
}

void Player::startHurdleFollowUp(bool low) {
    const auto& hu = s_.hurdle;
    switch (hu.next) {
    case PlayerState::Hurdle::Onto:
        if (low) playMix("hurdle_low_onto", "hurdle_low_onto_100", s_.mix);
        else play("hurdle_onto", false);
        break;
    case PlayerState::Hurdle::Over:
        if (!low) playMix("hurdle_over", "hurdle_over_long_100", hu.mix);
        else if (hu.alt) playMix("hurdle_over_low_long_50", "hurdle_over_low_long_100", hu.mix);
        else playMix("hurdle_low_over", "hurdle_low_over_100", hu.mix);
        break;
    default: { // ToLedge: the 25 / 65 or 65 / 100 cm deep pair
        const std::string base = low ? "hurdle_to_ledgeb_low_" : "hurdle_to_ledgeb_mid_";
        playMix(base + (hu.alt ? "65" : "25"), base + (hu.alt ? "100" : "65"), hu.mix);
        // Turning half round into the hang: start at the heading that ends on the hang's.
        const anim::Clip* c = anims_.find(s_.clip);
        const float hangYaw = attachPose(hu.farLedge, hu.farSeg, hu.farT, hu.farSide).second;
        if (c) s_.yaw = wrapAngle(hangYaw - (rootYaw(*c, c->durationSeconds(), false) - rootYaw(*c, s_.clipTime, false)));
        break;
    }
    }
}

bool Player::hurdleTick(vec2 move, float dt) {
    auto& hu = s_.hurdle;
    const bool low = s_.clip.find("_low_") != std::string::npos;
    const auto hands = [&]() -> std::optional<vec3> { // blended hands now (model space, root removed)
        const anim::Clip *c = anims_.find(s_.clip), *mc = s_.mix > 0 ? anims_.find(s_.clipMix) : nullptr;
        const auto h = c ? anims_.handsAt(*c, s_.clipTime) : std::nullopt;
        const auto hm = mc && c ? anims_.handsAt(*mc, s_.clipTime / c->durationSeconds() * mc->durationSeconds()) : std::nullopt;
        return h && hm ? std::optional<vec3>(glm::mix(*h, *hm, s_.mix)) : h;
    };
    if (s_.clip.starts_with("hurdle_ground_attach") && !s_.clip.ends_with("_cancel")) {
        const bool high = s_.clip.find("_high_") != std::string::npos;
        if (glm::dot(move, xy(forward())) < -0.5f) { // pulled back: cancel (requests 147 / 149 / 148)
            const float w = s_.mix;
            if (low) playMix("hurdle_ground_attach_low_50_cancel", "hurdle_ground_attach_low_100_cancel", w);
            else if (high) playMix("hurdle_ground_attach_mid_150_cancel", "hurdle_ground_attach_high_200_cancel", w);
            else playMix("hurdle_ground_attach_mid_100_cancel", "hurdle_ground_attach_mid_150_cancel", w);
            return false;
        }
        const anim::Clip* a = anims_.find(s_.clip);
        if (!low) { // square up: root to the edge + 86.94 out (anim target 0x273, S954 property 0x119), over the attach clip
            const float f = a ? float(std::min(1.0, dt / std::max(double(dt), a->durationSeconds() - s_.clipTime))) : 1.0f;
            s_.pos += vec3((xy(hu.edge) + hu.out * kAttachOut - xy(s_.pos)) * f, 0);
            s_.yaw = wrapAngle(s_.yaw + wrapAngle(yawOf(-hu.out) - s_.yaw) * f);
        }
        advanceClip(dt);
        if (!clipDone()) return false;
        const auto end = hands();
        startHurdleFollowUp(low);
        // Mid / high: moved so the hands stay where the attach left them (on the edge; the follow-up starts mid-clip).
        if (!low)
            if (const auto start = hands(); start && end) s_.pos += toWorld(*end - *start);
        return false;
    }
    if (s_.clip.ends_with("_cancel")) {
        s_.pos += toWorld(advanceClip(dt));
        return clipDone();
    }
    if (hu.next == PlayerState::Hurdle::ToLedge && hu.farLedge >= 0) {
        // Root motion and half turn, drawn onto the hang pose at the far ledge by the clip end.
        s_.pos += advanceRoot(dt);
        const anim::Clip* c = anims_.find(s_.clip);
        const auto [hang, hangYaw] = attachPose(hu.farLedge, hu.farSeg, hu.farT, hu.farSide);
        if (c) {
            const float base = s_.yaw - rootYaw(*c, s_.clipTime, false);
            const double left = c->durationSeconds() - s_.clipTime;
            const float f = left <= dt ? 1.0f : float(dt / left);
            s_.pos += (hang - (s_.pos + rotYaw(base, rootLeft()))) * f;
        }
        if (!clipDone()) return false;
        s_.ledge = hu.farLedge, s_.ledgeSeg = hu.farSeg, s_.ledgeT = hu.farT, s_.ledgeSide = hu.farSide;
        s_.state = State::Hang;
        play("ledgeb_idle", true);
        placeOnLedge();
        return false;
    }
    // Onto / down: root motion, the rise / drop scaled to end on the top / the floor below. Over: the clip's own arc
    // (the request's blend clears 50..100 cm; mid / high start raised onto the edge), drawn down onto her floor.
    const vec3 remaining = rootLeft();
    if (hu.next == PlayerState::Hurdle::Over && s_.clipTime == s_.clipStart) {
        // Over (0x73DFF0 class 0) does not imply equal floors. Sample under the blended
        // landing after the hands have aligned, before the arc can sink through a raised
        // floor. Exclude the ledge's own top band and leave drops to the normal fall.
        const vec2 land = xy(s_.pos + toWorld(remaining)) + (hu.draw ? hu.drawOff : vec2(0));
        const auto g = col_.groundProbe(vec3(land, hu.edge.z + 60), hu.edge.z + 60 - hu.endZ);
        if (g && g->normal.z >= t_.minFloorNormalZ && g->point.z > hu.endZ && g->point.z < hu.edge.z - 40)
            hu.endZ = g->point.z;
    }
    const float zLeft = remaining.z;
    vec3 d = toWorld(advanceClip(dt));
    if (const anim::Clip* c = hu.draw ? anims_.find(s_.clip) : nullptr) d += vec3(hu.drawOff * float(dt / c->durationSeconds()), 0);
    if (hu.next != PlayerState::Hurdle::Over) {
        if (std::abs(zLeft) > 1.0f) d.z *= (hu.endZ - s_.pos.z) / zLeft;
    } else if (const anim::Clip* c = anims_.find(s_.clip)) {
        const double left = c->durationSeconds() - s_.clipTime;
        d.z += (hu.endZ - (s_.pos.z + zLeft)) * (left <= 0 ? 1.0f : std::min(1.0f, float(dt / (left + dt))));
    }
    s_.pos += d;
    return clipDone();
}

// Targeted jump from a hang (kind 0 up, +-1 right/left, 2 back) to another ledge: the hang states' jump queries
// (lara.drm; tru.exe runs them in the lean states S434 / S456 / S457 [O: Wine, l3_main_bedroom]), from the attach point
// (+0xCC = 1: player data +0xCA0 attachPoint, the ledge point she hangs from [I]) along her facing f [O-data]:
// - q10 up: from 79 out of the wall (-79 along f; its target type 3 there too), 75.85 up a 30 Hz frame, coming down
//   (+0x2C 0x3890), cone 65 degrees about f, record 0x2A9EC, no class table;
// - q7 / q8 to the sides: from 474.1 under it and 63.21 out, target type 3 from the attach point, type 1 474.08 under
//   it; 70.80 aside + 34.77 up a frame, cone 45 degrees about that side, +0x28 553 (the hit at least that far from the
//   attach point: record 0x2AA4C's kind 1), with the class table (+0x2C 0x3850), record 0x2AA4C;
// - q9 back: the same starts, 57.33 out + 42.54 up a frame, cone 90 degrees about -f, record 0x2A9EC (class table).
// ledgeOnArc runs them; the first ledge met is the target. Sideways and back, the take-off clip plays first with its
// root motion (tru.exe under Wine: ledgeb_jump_right / _back carry her 122 aside + 107 up / 62 out + 32 up and turn her
// before she leaves); launchHangJump() then aims the flight. (Pole flings: Player::poleFling.)
Player::JumpQuery Player::hangJumpQuery(int kind) const {
    const vec3 at = pointOn(col_.markup[size_t(s_.ledge)], s_.ledgeSeg, s_.ledgeT);
    const vec2 f = xy(forward()), r(std::sin(s_.yaw), -std::cos(s_.yaw));
    JumpQuery q;
    q.base = at, q.attach = 1, q.hang = at, q.root = at - vec3(0, 0, 474.083f);
    q.start = at + vec3(-f * 63.2111f, -474.083f);
    q.record = JumpRecord::HangLadder;
    if (kind == 0) {
        q.start = q.hang = q.root = at + vec3(-f * 79.0139f, 0);
        q.v = vec3(0, 0, 75.85f), q.dir = f, q.cone = glm::radians(65.0f), q.falling = true;
    } else if (kind == 2) {
        q.v = vec3(-f * 57.33f, 42.54f), q.dir = -f, q.cone = glm::radians(90.0f), q.classify = true;
    } else {
        q.v = vec3(r * (70.80f * float(kind)), 34.77f), q.dir = r * float(kind), q.cone = glm::radians(45.0f);
        q.minDist = 553, q.classify = true, q.record = JumpRecord::Side;
        q.profileFlags = 0x3850; // lara.drm profiles 7 / 8: +0x2C bit 0x10 keeps the attached ledge a candidate (a shimmy's side jump meets its far end)
    }
    return q;
}

Player::JumpTarget Player::hangJumpTarget(int kind) const {
    if (kind != 0) {
        // The side and back queries can hit a crossbar before a lower ledge.
        // Keep the take-off and turn before flight, as on l2_junglehub 857 -> 856.
        const auto* profile = anims_.traversalQuery(kind == 2 ? 9 : kind < 0 ? 7 : 8);
        if (profile) {
            const float heading = kind == 2 ? s_.yaw + glm::radians(180.0f) : s_.yaw;
            const auto found = markupSearch(*profile, kind < 0, heading, true);
            auto j = found.target;
            // q7/8's 0x2AA4C entries 1/2 exclude holds as the source, not the target.
            // A free side leap turns away from the wall before it passes these grips.
            if (kind != 2 && found.known && j.markup >= 0 && j.frames > 0) {
                const auto& m = col_.markup[size_t(j.markup)];
                if (m.type >= 16 && m.type <= 20 && m.points.size() == 3) return j;
            }
            // q9's third class entry also accepts perches. The ledge-only fallback
            // would fly past the broken column at Bhogavati and grab the wall below.
            if (kind == 2 && found.known && j.markup >= 0 && j.frames > 0 && col_.markup[size_t(j.markup)].type == 13)
                return j;
            if (found.known && j.markup >= 0 && isPole(col_.markup[size_t(j.markup)])) {
                // The crossbar grip faces the approach direction, perpendicular to the bar.
                // In l1_kraken_entrance the back jump from the corner to 684 turns south.
                const auto& bar = col_.markup[size_t(j.markup)];
                const vec2 dir = segDir(bar, j.seg);
                const vec2 travel = xy(pointOn(bar, j.seg, j.t) - s_.pos);
                j.side = glm::dot(vec2(-dir.y, dir.x), travel) > 0 ? 1.0f : -1.0f;
                return j;
            }
        }
    }
    return ledgeOnArc(hangJumpQuery(kind));
}

// The slope's q3 (S805) and hang's q10 both have a pole entry in lara.drm. The ledge-only sweep does not
// consider it. Run the chart search before falling back to a free jump or the existing ledge flight. An
// attached HangJump follows a moving target's local frame (carry), including the last tick of the leap.
bool Player::jumpToPole(const MarkupFound& found, uint8_t query, std::string_view clip) {
    const JumpTarget& j = found.target;
    if (!found.known || j.markup < 0 || j.frames <= 0 || !isPole(col_.markup[size_t(j.markup)])) return false;
    const vec2 dir = segDir(col_.markup[size_t(j.markup)], j.seg), f = xy(forward());
    const float cross = glm::dot(f, vec2(-dir.y, dir.x));
    if (query == 32 && (j.markup == s_.ledge || std::abs(cross) >= 0.5f)) return false; // leave crosswise catches to poleFling
    // [I] As in tryGrabPole, approach along the pole for the parallel grip, across it for the perpendicular one.
    s_.polePara = std::abs(cross) < 0.5f;
    s_.ledgeSide = (s_.polePara ? glm::dot(f, dir) : cross) > 0 ? 1.0f : -1.0f;
    s_.ledge = j.markup, s_.ledgeSeg = j.seg, s_.ledgeT = j.t;
    s_.state = State::HangJump;
    s_.jumpQuery = query;
    s_.fallStartZ = s_.pos.z;
    play(clip, false);
    // [I] Use the query's hit frame for the flight to the hang, as for a targeted ground jump.
    s_.flight = j.frames / 30.0f;
    if (query == 32) s_.vel = vec3(0); // launch after hpole_para_fling ends
    else {
        const vec3 goal = attachPose(j.markup, j.seg, j.t, s_.ledgeSide, s_.polePara).first;
        s_.vel = aimVelocity(s_.vel, s_.pos, goal, s_.flight, t_.gravity);
    }
    return true;
}

bool Player::startHangJump(int kind) {
    if (const auto* up = anims_.traversalQuery(10); kind == 0 && up &&
        jumpToPole(markupSearch(*up, false, s_.yaw, false), 10, "ledgeb_jump_up")) return true;
    const JumpTarget j = hangJumpTarget(kind);
    if (j.markup < 0) return false;
    const auto type = col_.markup[size_t(j.markup)].type;
    if (type >= 16 && type <= 20) {
        s_.jumpQuery = kind < 0 ? 7 : 8;
        s_.fallStartZ = s_.pos.z;
        beginHoldFlight(j.markup, j.frames, -forward());
        play("ledgeb_jump_right", false, 1, kind < 0);
        return true;
    }
    s_.ledge = j.markup, s_.ledgeSeg = j.seg, s_.ledgeT = j.t, s_.ledgeSide = j.side, s_.polePara = false;
    s_.state = State::HangJump;
    s_.jumpQuery = kind == 0 ? 10 : kind == 2 ? 9 : kind < 0 ? 7 : 8; // S449 (left) reads q7, S450 (right) q8
    if (type == 13) s_.flight = j.frames / 30.0f;
    s_.fallStartZ = s_.pos.z;
    // Left: ledgeb_jump_right mirrored (lara.drm request 979 has the mirror bit, 1009 is the same clip unmirrored) [O].
    play(kind == 0 ? "ledgeb_jump_up" : kind == 2 ? "ledgeb_jump_back" : "ledgeb_jump_right", false, 1, kind == -1);
    s_.vel = vec3(0); // not launched yet (HangJump: the take-off clip first)
    if (kind == 0) launchHangJump();
    return true;
}

namespace {
// Times in [0, frames] where |r0 + r1 t + r2 t^2| has a local minimum, at most two (tru.exe 0x6F9940 JumpArc_SegmentClosestTimes's cubic
// (r . r' = 0), its roots clamped to the frame range) [O].
int arcMinima(vec3 r0, vec3 r1, vec3 r2, float frames, float out[2]) {
    const float c0 = glm::dot(r0, r1), c1 = glm::dot(r1, r1) + 2 * glm::dot(r0, r2), c2 = 3 * glm::dot(r1, r2),
                c3 = 2 * glm::dot(r2, r2);
    const auto f = [&](float t) { return ((c3 * t + c2) * t + c1) * t + c0; };
    float cuts[4] = {0, 0, 0, 0}; // 0, f's turning points inside the range, frames
    int n = 1;
    if (const float a = 3 * c3, b = 2 * c2; std::abs(a) > 1e-9f) { // f' = a t^2 + b t + c1
        if (const float disc = b * b - 4 * a * c1; disc > 0) {
            const float s = std::sqrt(disc), t0 = (-b - s) / (2 * a), t1 = (-b + s) / (2 * a);
            for (float t : {std::min(t0, t1), std::max(t0, t1)})
                if (t > 0 && t < frames) cuts[n++] = t;
        }
    } else if (std::abs(b) > 1e-9f && -c1 / b > 0 && -c1 / b < frames) {
        cuts[n++] = -c1 / b;
    }
    cuts[n++] = frames;
    int found = 0;
    for (int i = 0; i + 1 < n && found < 2; ++i) {
        float lo = cuts[i], hi = cuts[i + 1];
        if (!(f(lo) < 0 && f(hi) >= 0)) continue;
        for (int k = 0; k < 40; ++k) {
            const float mid = 0.5f * (lo + hi);
            (f(mid) < 0 ? lo : hi) = mid;
        }
        out[found++] = hi;
    }
    if (found < 2 && f(frames) < 0) out[found++] = frames; // still closing at the last frame: clamped there
    return found;
}

// lara.drm's default markup record (player data +0x584 ledgeClassRecord; ledges, MUD 0x40000000): target types 3 / 1, the capsule
// offset from the query's arc point (12.64 behind her heading, 219.03 down), height, radius and end insets [O].
constexpr float kCapsuleBack = 12.64f, kCapsuleDown = 219.03f, kCapsuleHeight = 252.84f, kCapsuleRadius = 316.06f;
constexpr float kLedgeInset = 79.0f;
constexpr float kBeamCapsuleHeight = 252.84f, kBeamCapsuleRadius = 252.84f; // the balance beam class record's capsule [O-data, lara.drm]
constexpr float kQueryG = 5.72443f;
constexpr float kLedgeSide = -1; // a ledge's hang side: right of its direction (attachPose side -1) [O-data]
// Lara's jump queries name a class record at +0x94, so 0x7296C0 Player_MarkupSearch runs it (0x729670 JumpQuery_RunClassRecordAll -> 0x729540 MarkupQueryClass_EvalEntries) on every swept candidate
// instead of the default checks: a candidate counts when one of the record's entries passes (0x729540 MarkupQueryClass_EvalEntries returns at the
// first). An entry is gated by the candidate markup's type (0x723330 MarkupEntry_TypeListed: entry flags 0x10, bit 0 = not in the list) and,
// while she is attached to one (query state +0x280 = the candidate of player data +0xC94 attachedMarkup), by the attached markup's
// type (0x723380 MarkupEntry_AttachTypeListed: flags 0x04, bit 3 = not in the list); then all its tests must hold (0x729420 MarkupQuery_TestEntry -> 0x728F00 MarkupQuery_EvalEntryTests). A test
// is {kind, point source a1, a2, value, flags: bit 0 the value given, else the query's own (kind 1: +0x28, 13: +0x20,
// 22: +0x24 = query state +0x50 / +0x4C / +0x54), bit 1 negated, bit 2 active} [O: decomp]. Point sources (0x723AB0 MarkupTest_GetPointSource):
// 0 her root, 4 / 31 the hit (the ledge point), 9 / 10 the query's heading / right, 13 the target type's arc at the
// hit time, 24 the hit less the query start (22 / 23 its direction), 28 the query's base point, 33 the target markup's point
// (holds). Kinds: 1 horizontal distance a1..a2 < v; 4 z(a2) - z(a1) <= v; 10 the ledge record's capsule round source
// 13 holds the hit (0x725B50 Ledge_CapsuleHitHolds -> 0x6FCB10 MarkupClass_CapsuleContainsPoint); 11 a moving markup's angle (static: passes, 0x6EC2E0 LedgeQuery_CheckMarkupAngle); 12 the arc's vertical
// speed at the hit < v (no value: only for +0x2C bit 0x80); 13 hit time < v; 14 / 18 / 19 / 20 the ledge class (0x728A80 MarkupTest_GetLedgeClass:
// not 3 / 11 / 12 / 13, = 6, = 5, 8..10); 21 the wall side (0x725D00 LedgeQuery_CheckWallSide -> 0x6FC6B0 Markup_TestApproachSide); 22 the cone (0x6FC530 JumpQuery_CheckDirectionCone); 31 the hit
// at most player data +0xC18 maxDropDepth = 1583.44 under her (sources 27 / 32: her z + the record's +0x68, the hit less it; the
// ledge record's is 0); 33 for classes 5 / 6 the class table's +0xA4 value > v; 34 source a1 along direction a2 < v
// (0x7256F0 LedgeQuery_CheckDistance 0x22); 36 horizontal distance < v + the drop when the hit is below her, applied only while neither she
// (query state +0x30, her base's velocity) nor the markup moves faster than 3.1605 a frame (0x725F40 MarkupTest_HorizDistStill) [O: decomp].
using ClassTest = MarkupTest;
using ClassEntry = MarkupEntry;
constexpr uint8_t kHoldTypes[] = {16, 17, 18, 19, 20}, kHoldTypes15[] = {16, 17, 18, 19, 20, 15};
constexpr uint8_t kT14[] = {14}, kT15[] = {15}, kT14_15_2_13[] = {14, 15, 2, 13}, kT2_13[] = {2, 13}, kT4_1[] = {4, 1};
constexpr uint8_t kT14_15[] = {14, 15};
constexpr ClassTest kAngle{11, 0, 0, 4, 0}, kCapsule{10, 13, 4, 4, 0}, kCone{22, 0, 0, 4, 0}, kWall{21, 0, 0, 4, 0};
constexpr ClassTest kAfterMin{13, 0, 0, 6, 0}, kVzOff{12, 0, 0, 0, 0}, kVzDown{12, 0, 0, 5, 1}, kDepth{31, 27, 32, 4, 0};
constexpr ClassTest kClass{14, 0, 0, 4, 0}, kNot6{18, 0, 0, 6, 0}, kNot5{19, 0, 0, 6, 0}, kNotDown{20, 0, 0, 6, 0};
constexpr ClassTest kHurdleA4{33, 0, 0, 5, -375}, kRise700{4, 0, 4, 5, 700}, kFar{1, 28, 31, 6, 3};
// lara.drm 0x2AB8C (q2 / q26 / q43 and q1, q6, q20, q94, q102..q104) [O-data]
constexpr ClassTest kG0[] = {kAngle, kCapsule, kCone, kWall, kAfterMin, kVzDown, kDepth, {36, 0, 4, 5, 1700}};
constexpr ClassTest kG1[] = {kRise700, {36, 0, 4, 5, 1581}, kAngle, kCapsule, kCone, kWall, kAfterMin, kVzOff, kDepth,
                             kClass, kHurdleA4};
constexpr ClassTest kG2[] = {kAngle, {36, 0, 4, 5, 1581}, kCapsule, kCone, kWall, kAfterMin, kVzOff, kDepth, kClass,
                             kNotDown, kNot5, kHurdleA4};
constexpr ClassTest kG3[] = {kAngle, kCapsule, kCone, kWall, kAfterMin, kVzOff, kDepth, kClass, kHurdleA4};
constexpr ClassTest kG4[] = {{34, 24, 9, 5, 632}, {34, 24, 9, 7, -150}, {34, 24, 10, 7, -316}, {34, 24, 10, 5, 316},
                             {4, 0, 31, 5, 885}, {4, 0, 31, 7, 300}, kWall, kCone, kClass, kNotDown, kNot5};
constexpr ClassEntry kGround[] = {{0x12, kT14, {}, kG0}, {0x12, kT15, {}, kG1}, {0x13, kT14_15_2_13, {}, kG2},
                                  {0x12, kT2_13, {}, kG3}, {0x12, kT4_1, {}, kG4}};
// lara.drm 0x2AA4C (q7 / q8 hang sides, q28 / q29 DICE sides, q30, q38) [O-data]
constexpr ClassTest kS0[] = {kFar, kAngle, kCapsule, kCone, kWall, kAfterMin, kVzDown};
constexpr ClassTest kS1[] = {kRise700, kFar, kAngle, kCapsule, kCone, kWall, kAfterMin, kVzOff, kDepth, kClass, kNot6,
                             kHurdleA4};
constexpr ClassTest kS2[] = {kFar, kAngle, kCapsule, kCone, kWall, kAfterMin, kVzOff, kDepth, kClass, kHurdleA4, kNot6,
                             kNotDown};
// Entry 3 (from a hold): the hit's distance from the base point against the record's own 360, not q28 / q29's +0x28
// (410) [O-runtime: tru.exe under Wine, l1_ship_sinking_hall hold 209, Left held: onto bar 238's inset end, 394 from
// the hold point; I: the decoded flags read "value not given", and the base point (source 28: query state +0xA0 plus
// the candidate's +0x90) is not decoded, so either may be what differs].
constexpr ClassTest kS3[] = {{1, 28, 4, 7, 360}, kAngle, kCapsule, kCone, kWall, kAfterMin, kVzOff, kDepth};
constexpr ClassEntry kSide[] = {{0x12, kT14, {}, kS0}, {0x1F, {}, kHoldTypes, kS1}, {0x1F, {}, kHoldTypes15, kS2},
                                {0x06, {}, kHoldTypes, kS3}};
// lara.drm 0x2A9EC (q9 / q10 hang back / up, q22 / q23 ladder, q32 / q33 poles and 17 more) [O-data]
constexpr ClassTest kH0[] = {kAngle, kCapsule, kCone, kWall, kAfterMin, kVzDown, kDepth};
constexpr ClassTest kH1[] = {kRise700, kAngle, kCapsule, kCone, kWall, kAfterMin, kVzOff, kDepth, kClass, kHurdleA4};
constexpr ClassTest kH2[] = {kAngle, kCapsule, kCone, kWall, kAfterMin, kVzOff, kDepth, kClass, kHurdleA4, kNot6,
                             kNotDown};
constexpr ClassEntry kHangLadder[] = {{0x12, kT14, {}, kH0}, {0x12, kT15, {}, kH1}, {0x13, kT14_15, {}, kH2}};
// lara.drm 0x2AE2C (q31, the DICE jump up): entry 0 {0x16: holds, attached to a hold; the hit within 120 of the hold
// point, ...} (holds: Climb.cpp's sweep) and entry 1 {0x1B: not holds; its attach list not gated (no 0x04)}, so from
// a hold it meets ledges too [O-data; tru.exe under Wine, l2_cliffclimb hold 5 -> ledge 45]
constexpr ClassTest kD1[] = {kAngle, kCapsule, kCone, kWall, kAfterMin, kVzOff, kDepth, kClass};
constexpr ClassEntry kDiceUp[] = {{0x1B, kHoldTypes, kHoldTypes, kD1}};
std::span<const ClassEntry> classRecord(int r) { // Player::JumpRecord: 1 Ground, 2 Side, 3 HangLadder, 4 DiceUp
    switch (r) {
    case 1: return kGround;
    case 2: return kSide;
    case 3: return kHangLadder;
    case 4: return kDiceUp;
    default: return {};
    }
}
// 0x723330 MarkupEntry_TypeListed / 0x723380 MarkupEntry_AttachTypeListed: `type` in `list`, or not in it with `exclude`
bool listed(std::span<const uint8_t> list, int type, bool exclude) {
    return (std::find(list.begin(), list.end(), uint8_t(type)) != list.end()) != exclude;
}
constexpr float kPlayerDepth = 1583.4387f; // player data +0xC18 maxDropDepth (kind 31) [O-data]
// The ledge class table (0x728650 Ledge_ClassifyMarkup; only for queries with +0x2C flags bit 0x40; lara.drm objdata +0x116B0 ledgeMarkupTable: enabled +0x8C,
// entries +0x90 = objdata +0x121C0, count +0x94 = 18): {class, min, max, kind (0x7260B0 Ledge_ClassKindTest), test (0x728500 LedgeClassTable_RunTest)}, first entry
// whose kind and test hold (and class != 13) wins, none = 0 (0x728A73 in Ledge_ClassifyMarkup) [O-data, decomp].
struct LedgeClassRow { int cls; float min, max; int kind, test; };
constexpr LedgeClassRow kLedgeClasses[] = {
    {11, -154.86726f, 0, 1, 0},       {8, -312.89508f, -154.86726f, 2, 0},  {5, -312.89508f, -154.86726f, 1, 0},
    {9, -474.08347f, -312.89508f, 2, 0}, {6, -474.08347f, -312.89508f, 1, 0}, {10, -635.27185f, -474.08347f, 2, 0},
    {7, -635.27185f, -474.08347f, 1, 0}, {0, 0, 0, 4, 4},                   {4, 0, 0, 5, 1},
    {4, -316.056f, 505.689f, 0, 1},   {0, 0, 0, 3, 4},                      {2, -252.845f, 63.2111f, 0, 0},
    {0, -948.167f, 63.2111f, 0, 0},   {0, -948.167f, 63.2111f, 0, 2},       {12, -284450.0f, -632.111f, 1, 0},
    {12, -284450.0f, -632.111f, 1, 2}, {0, -948.167f, 63.2111f, 0, 3},      {3, -316.056f, 15802.8f, 6, 4},
};
constexpr float kSweepPad = 424.5f;
// A running jump's box catch (record 0x2AB8C entry 4) reaches a ledge up to this far (horizontally, root at take-off ->
// the ledge point where it will be at the hit, Markup::velocity x the hit time) [O: tru.exe under Wine, l4_temple
// ledge 1204 (782 over the floor): caught from 1222.9, not from 1243.4; l7_yggdrasil_end stone 8368 (w-GapsB10/s2/
// j1.txt, take-off at ours -6647.0 as ours): caught at 1237.4 from the ledge point led by the flight; I: what in
// tru.exe sets it, the middle of 1237.4 .. 1243.4]
constexpr float kRunJumpReach = 1240.0f;
} // namespace

// 0x728650 Ledge_ClassifyMarkup on one candidate [O: decomp 0x728650 Ledge_ClassifyMarkup / 0x7260B0 Ledge_ClassKindTest / 0x728500 LedgeClassTable_RunTest / 0x726420 LedgeClass_ComputeValueA4, lara.drm]:
// - the floor: 0x493330 COLLIDE_RayQuery from 94.815 out of the hang side, 31.605 over the ledge point down to 31.605 under the lowest
//   kind-1 band (284450); kinds 0 / 1 / 2 / 3 / 4 read d = its z - the point's.
// - kind 0: +0xA4 (0x726420 LedgeClass_ComputeValueA4, below) inside (min, max), a floor and d < -628.94; 1 / 2: d inside (min, max), 2 also her
//   standing on it (the point < 6.33 over her, facing out of its face, as before [I: ours' facing]); 3 / 4 / 5: the
//   query's launch velocity (candidate +0xC0 launchVelocity, 0x724BB0 LedgeCandidate_CopyLaunchVelocity copies the query's +0xB0 launchVelocity) under 9.4815 a frame horizontally,
//   then 5 its vz < 9.4815, 4 its vz > 9.4815 and 3 / 4 a floor with d < -628.94; 6 passes.
// - tests (each run once per candidate), 0 / 2 / 3 the casts of 0x7277E0 Chart_LedgeClassRayTest in the ledge's frame (y along `out`, up), each
//   a one-sided player ray (0x4935F0 Collision_CastSegment -> 0x493330 COLLIDE_RayQuery, flags 0x2C19E7 -> 0x461640 COLLIDE_SegmentTriangleOneSided: a face counts only met from its front, so
//   the cast up from 252 under the ledge passes the floors it starts under) [O: decomp 0x727BF0 Ledge_ClearanceTest / 0x727960 LedgeClass_TestThreeCasts / 0x727880 LedgeClass_TestCastUp;
//   the frame's axes as ledgeClear reads them [I]]: 0 0x727BF0 Ledge_ClearanceTest = up at 100 out from 252 under to 252 over, over the
//   top to 139 onto it and back, and the column 69.5 onto the top from 31.605 to 543.6 over it; 1 0x74BB50 Ledge_JunctionShelfTest (the shelf
//   0x74B920 WallHug_ShelfClass == 1; at a corner junction both sides' shelf answers, which differing go to state property 499 and
//   0x741B30 WallHugCheckClearance, below [I: 0x731DD0 Ledge_GetCornerSideAnswers's first side taken as the candidate's own]); 2 0x727960 LedgeClass_TestThreeCasts = test 0's first three casts;
//   3 0x727880 LedgeClass_TestCastUp = its first cast up to 31.605 over the ledge; 4 passes.
// - +0xA4 arcHeight: ledges only; 0 unless the launch moves 10 a frame horizontally; the arc height over the ledge point as if
//   launched from her root (her z - the arc start's z added): at the hit time when the segment is degenerate or the
//   motion runs within 75 degrees of the ledge line (|cos| under cos(1.3089969), 0x85E4C0 kLedgeArcMaxAngle75Deg through the CRT at 0x813420 CRT_cos
//   [I: cos]), else where the arc's straight motion meets the ledge's vertical plane (0x6FAD70 Ledge_IntersectArcWithPlane).
std::optional<int> Player::ledgeClassTable(int li, int si, float along, vec3 h, vec2 out, vec2 dir, const LedgeArc& arc) const {
    const auto& m = col_.markup[size_t(li)];
    const auto floor = col_.groundProbe(vec3(xy(h) + out * kFloorOut, h.z + 31.605f), 31.605f + 284450.0f + 31.605f);
    const std::optional<float> d = floor ? std::optional<float>(floor->point.z - h.z) : std::nullopt;
    const vec2 vh = xy(arc.v);
    const bool slow = glm::dot(vh, vh) < 89.89886f;
    const auto a4 = [&]() -> float {
        if (m.type != 1 || glm::length(vh) < 10.0f) return 0;
        const vec3 lead = markupVelocity(li, si, h) * (arc.t / 30.0f);
        const vec3 hh = h + lead, seg = m.points[size_t(si) + 1] - m.points[size_t(si)];
        const auto zAt = [&](float t) { return arc.from.z + arc.v.z * t - 0.5f * arc.gravity * t * t; };
        const auto value = [&](float z) { return z + s_.pos.z - arc.from.z - hh.z; };
        if (glm::length(xy(seg)) < 1e-6f) return value(zAt(arc.t));
        const vec2 sd = glm::normalize(xy(seg)), n(sd.y, -sd.x);
        if (std::abs(glm::dot(glm::normalize(vh), n)) < std::cos(1.3089969f)) return value(zAt(arc.t));
        const float den = glm::dot(vh, n);
        if (std::abs(den) < 1.1920929e-7f) return 0;
        return value(zAt((glm::dot(xy(hh), n) - glm::dot(xy(arc.from), n)) / den));
    };
    std::optional<float> a4v;
    const auto kind = [&](const LedgeClassRow& r) {
        switch (r.kind) {
        case 0:
            if (!a4v) a4v = a4();
            return *a4v > r.min && *a4v < r.max && d && *d < -628.9395f;
        case 1: case 2:
            if (!d || !(*d > r.min && *d < r.max)) return false;
            return r.kind == 1 || (h.z - s_.pos.z < 6.3281126f && glm::dot(dir, out) > -0.1f);
        case 3: case 4: case 5:
            if (!slow) return false;
            if (r.kind == 5) return arc.v.z < 9.481501f;
            if (r.kind == 4 && arc.v.z <= 9.481501f) return false;
            return d && *d < -628.9395f;
        default: return true;
        }
    };
    std::array<int, 5> tests{}; // 0 not run, 1 passes, 2 fails, 3 unknown
    const auto test = [&](int id) {
        int& r = tests[size_t(id)];
        if (r) return r;
        const auto clear = [&](vec3 a, vec3 b) { const vec3 v = b - a; return !col_.playerRayOneSided(a, glm::normalize(v), glm::length(v)); };
        const auto p = [&](float y, float z) { return h + vec3(out * y, z); };
        const auto top = [&] { return clear(p(100, -252), p(100, 252)) && clear(p(100, 252), p(-139, 252)) && clear(p(-139, 252), p(100, 252)); };
        switch (id) {
        case 0: r = top() && clear(p(-69.5f, 31.605f), p(-69.5f, 512.0f + 31.605f)) ? 1 : 2; break;
        case 1: { // 0x74BB50 Ledge_JunctionShelfTest
            const float len = segLen(m, si), frac = len > 1e-4f ? along / len : 0.0f;
            const int here = shelfClass(li, si, along);
            const auto plain = [&] { return here == 1 ? 1 : 2; };
            // 0x731EA0 Markup_IsAtSegmentVertex: within 0.05 of a segment end; 0x737B30 Markup_FindCornerNeighbourSegment: a corner there (ours' markup is never closed, +0x28 flags_28 bit
            // 2): the neighbour (0x72BC40 MarkUp_GetNeighbourSegment, before when the fraction is under 0.5) turns by over 30 degrees (|2-D cross|
            // > 0.5) and the candidate lies within the class record's +0x9E cornerZone of that end [O: decomp]
            const int nb = frac < 0.5f ? si - 1 : si + 1;
            if (!(frac < 0.05f || frac > 0.95f) || nb < 0 || size_t(nb) + 2 > m.points.size()) { r = plain(); break; }
            const vec2 sd = segDir(m, si), nd = segDir(m, nb);
            if (std::abs(sd.x * nd.y - sd.y * nd.x) <= 0.5f) { r = plain(); break; }
            const int there = shelfClass(li, nb, nb < si ? segLen(m, nb) : 0.0f);
            if (arc.cornerZone <= 0) { r = here != there ? 3 : plain(); break; } // the record's +0x9E not known here
            const float len3 = glm::distance(m.points[size_t(si)], m.points[size_t(si) + 1]), zone = len3 > 0 ? arc.cornerZone / len3 : 0.0f;
            if (frac < 0.5f ? !(frac < zone) : !(0.99999f - zone < frac)) { r = plain(); break; }
            if (here == there) { r = plain(); break; }
            // the two sides differ: state property 499 (0x784BC0 ChartState_GetPropertyBool); 0x1C2 fails; else 0x741B30 WallHugCheckClearance
            // picks a side: true -> the neighbour's answer, false -> this one's. 0x741B30 WallHugCheckClearance: 0x1C5 true, any value but
            // 0x1C4 / 0x1C6 true (its "invalid MoveZone" branch), 0x1C4 / 0x1C6 its clearance casts [U: not ported]
            if (arc.moveZone < 0 || arc.moveZone == 0x1C4 || arc.moveZone == 0x1C6) r = 3;
            else if (arc.moveZone == 0x1C2) r = 2;
            else r = there == 1 ? 1 : 2;
            break;
        }
        case 2: r = top() ? 1 : 2; break;
        case 3: r = clear(p(100, -252), p(100, 31.605f)) ? 1 : 2; break;
        default: r = 1; break;
        }
        return r;
    };
    for (const LedgeClassRow& r : kLedgeClasses) {
        if (!kind(r)) continue;
        const int t = test(r.test);
        if (t == 3) return std::nullopt;
        if (t == 1 && r.cls != 13) return r.cls;
    }
    return 0;
}

// Jump queries meeting ledges [O: tru.exe 0x70F300 JumpQuery_TestArcMarkup sweep, 0x70EC60 JumpQuery_CheckLedgeHit checks, 0x6FCB10 MarkupClass_CapsuleContainsPoint capsule; lara.drm player data
// +0x584 ledgeClassRecord]. For each of the ledge record's target types (3, 1) the arc from that type's start (the query's +0x8C typeStarts entry
// for it) gives the times of closest approach to each segment's line (0x6F9940 JumpArc_SegmentClosestTimes: at most two minima, clamped to the
// frame range); the nearest segment point there (the polyline's first / last ends inset 79), or, past an end, the
// arc's closest approach to that end, is the hit. It counts when (0x70EC60 JumpQuery_CheckLedgeHit): later than the query's minimum time
// (+0x20 minTime); for queries with +0x2C bit 0x80 the arc is coming down (vz < 0.05 a frame, 0x6EC3D0 JumpArc_IsComingDown); the point lies in the
// record's capsule (0x6FCB10 MarkupClass_CapsuleContainsPoint: upright, centred 219.03 under and 12.64 behind the QUERY'S OWN arc point at that time —
// the arc from its start, not the target type's — half-height 126.42, radius 316.06 round its axis and end points);
// it is within the query's cone (+0x24) of its heading (0x6FC530 JumpQuery_CheckDirectionCone); and the arc's horizontal motion (or, standing
// still, the way to the point) is not away from the ledge's wall (0x6FC6B0 Markup_TestApproachSide MUD 0x40000000: dot with the ledge's
// outward normal, 0x737D60 Markup_GetSegmentFrame, <= 0.2618) [O]. A ledge hangs to the right of its polyline's direction (kLedgeSide: every
// ledge with a wall under one side and its top behind it in l2 / l3 / l4 / l7 units is wound so) [O-data], so from
// behind (its top) the way to it points out of its face and is refused: l3_main_hall ledge 944 hangs toward -x and the
// standing jump under Wine that catches nothing was made on its +x side, 113 behind its line. Ours adds that the hang
// has room under it (openBelow) and keeps the earliest hit [I: 0x710100 JumpQuery_KeepFirstAccepted keeps the first of its list]. Queries naming
// a class record (`record`) take its entries instead of 0x70EC60 JumpQuery_CheckLedgeHit's checks (above the anonymous namespace's tables).
Player::JumpTarget Player::ledgeOnArcIn(const JumpQuery& q, int only) const {
    const vec3 a2(0, 0, -0.5f * q.gravity), dir3(q.dir, 0);
    const vec2 right(q.dir.y, -q.dir.x);
    const auto arcAt = [&](vec3 from, float t) { return from + q.v * t + a2 * (t * t); };
    JumpTarget best;
    best.frames = 1e9f;
    const auto capsule = [&](vec3 c, vec3 h) {
        constexpr float hh = 0.5f * kCapsuleHeight;
        c -= dir3 * kCapsuleBack + vec3(0, 0, kCapsuleDown);
        const float d = h.z > c.z + hh ? glm::distance(h, c + vec3(0, 0, hh))
                        : h.z < c.z - hh ? glm::distance(h, c - vec3(0, 0, hh))
                                         : glm::length(xy(h - c));
        return d <= kCapsuleRadius;
    };
    const auto beamCapsule = [&](vec3 c, vec3 h) {
        constexpr float hh = 0.5f * kBeamCapsuleHeight;
        const float d = h.z > c.z + hh ? glm::distance(h, c + vec3(0, 0, hh))
                        : h.z < c.z - hh ? glm::distance(h, c - vec3(0, 0, hh))
                                         : glm::length(xy(h - c));
        return d <= kBeamCapsuleRadius;
    };
    // a free-climb hold's triangle (3 points, parallel to the rock) normal, flattened, by the winding cross(p2 - p0, p1 - p0) and NOT flipped toward her:
    // Wine cc20_right_calls t100 profile 27's kind 6 (negated, 120 degrees) reads source 11 = (-0.467, -0.884, 0.016) for the hold to her right, which is this winding
    // (Climb.cpp holdNormal is the flipped one, for the rock's face)
    const auto holdOut = [&](const collision::Markup& m) {
        vec3 c = glm::cross(m.points[2] - m.points[0], m.points[1] - m.points[0]);
        c.z = 0;
        if (glm::dot(c, c) < 1e-6f) return vec3(xy(forward()), 0);
        return glm::normalize(c);
    };
    const std::span<const ClassEntry> record = !q.classes.empty() ? q.classes : classRecord(int(q.record));
    // 0x7232E0 MarkupQuery_RecordTypeGate: a record's own type list gates the candidate (listed: !(flags bit 1), else flags bit 1)
    const auto recordGate = [](std::span<const uint8_t> types, uint8_t flags, int type) {
        return listed(types, type, false) ? !(flags & 2) : (flags & 2) != 0;
    };
    // 0x729540 MarkupQueryClass_EvalEntries walks a record's entries: 0x723330 MarkupEntry_TypeListed (types, +0x14 flags bit 0x10 / 1), 0x723380 MarkupEntry_AttachTypeListed (attach types, bit 4 / 8, open
    // while she is attached to nothing), then 0x729420 MarkupQuery_TestEntry, which passes no entry without +0x14 bit 2 [O: decomp]
    const auto entryGate = [&](const ClassEntry& e, int type) {
        if (!(e.flags & 2)) return false;
        if ((e.flags & 0x10) && !listed(e.types, type, e.flags & 1)) return false;
        return !((e.flags & 4) && q.attach != 0 && !listed(e.attach, q.attach, e.flags & 8));
    };
    const bool holdReach = q.strict && q.attach >= 16 && q.attach <= 20 && (q.profileFlags & 0x400);
    // from: the target type's arc start the hit time t belongs to
    const auto check = [&](int li, int si, float t, vec3 h, vec3 from) {
        // +0x2C bit 0x80, the arc coming down (0x6EC3D0 JumpArc_IsComingDown): a default check (0x70EC60 JumpQuery_CheckLedgeHit), not in the class record path
        // (0x7296C0 Player_MarkupSearch) [O: decomp]; ours keeps it for both to time the re-aimed flight (the record path's box test holds
        // at every time, its first hit is the take-off) [I]
        // a perch (13), and for the ground jumps' record (0x2AB8C entries 0 and 3) a balance beam (14) or jump landing (2), is landed on; the [I] step rule (q.minZ) is the ledges' (1) alone
        const int hitType = col_.markup[size_t(li)].type;
        // q82/83 start at frame 1. A ladder behind the moving hand has its minimum at frame zero.
        if (holdReach && hitType == 9 && t < q.minT) return;
        const bool landing = q.landings && !q.strict && q.record == JumpRecord::Ground && (hitType == 2 || hitType == 14);
        const bool perch = hitType == 13 || landing || (hitType == 15 && q.pillars && !q.strict && q.record == JumpRecord::Ground);
        if ((col_.markup[size_t(li)].type == 1 && h.z < q.minZ) || (q.score.empty() && !q.sweepLedges && t >= best.frames) ||
            (q.falling && q.v.z - q.gravity * t >= 0.05f))
            return;
        if (q.sight) { // a ledge on the far side of what she jumps at is none (a ledge point lies on its wall: 100 short)
            const vec3 d = h - from;
            const float len = glm::length(d);
            if (len > 100.0f && col_.raycast(from, d / len, len - 100.0f)) return;
        }
        int entry = -1, cls = -1;
        float score = 0;
        uint16_t resultBits = 0, resultUncertain = 0;
        const auto& m = col_.markup[size_t(li)];
        const vec2 sd = segDir(m, si), n(-sd.y, sd.x), toHit = xy(h - q.start);
        constexpr float side = kLedgeSide;
        const auto cone = [&](float c) { return glm::length(toHit) <= 1e-3f || glm::dot(glm::normalize(toHit), q.dir) >= std::cos(c); };
        // MUD 0x40000000 (0x6FC6B0 Markup_TestApproachSide): the 2-D dot of the way in with the ledge's outward normal against 0.2618 (0x855314 kLedgeWallSideDotLimit),
        // loosened to 0.5236 (0x85DBF4 kLedgeWallSideDotMovingLimit) when the ledge itself moves: the length of the candidate's +0x80 ownerVelocity (the velocity
        // at the attach point of the markup's owner, 0x6F6C50 LedgeCandidate_Init -> 0x6EC930 Markup_GetOwnerPointVelocity -> 0x5D75B0 Instance_GetSegmentPointVelocity, units per 30 Hz frame) above
        // 3.1605 (0x6FCAD2..0x6FCAE4 in Markup_TestApproachSide). Ours: Markup::velocity interpolated to the hit, x 1/30 s.
        const auto ledgeSpeed = [&] {
            if (m.velocity.size() != m.points.size()) return 0.0f;
            const vec3 a = m.points[size_t(si)], ab = m.points[size_t(si) + 1] - a;
            const float ll = glm::dot(ab, ab), u = ll > 1e-6f ? std::clamp(glm::dot(h - a, ab) / ll, 0.0f, 1.0f) : 0.0f;
            return glm::length(glm::mix(m.velocity[size_t(si)], m.velocity[size_t(si) + 1], u));
        };
        // 0x6FC6B0 Markup_TestApproachSide switches on the candidate's MUD flags: only a ledge (0x40000000) tests the way in against its face;
        // jump landings, perches, rail slides and beams (0x20000000 / 0x800000 / 0x20000 / 0x10000) pass [O: decomp]
        const auto wallSide = [&] {
            if (perch) return true;
            vec2 motion = xy(q.v + q.frameVel); // her own motion, not the markup frame's [I: OU-PLY-014's reading]
            if (glm::length(motion) < 1e-3f) motion = glm::length(toHit) > 1e-3f ? toHit : q.dir;
            const float limit = ledgeSpeed() > 3.1605f * 30.0f ? 0.5235988f : 0.2617994f;
            return glm::dot(glm::normalize(motion), n * side) <= limit;
        };
        if (record.empty()) { // the default checks (0x70EC60 JumpQuery_CheckLedgeHit)
            if (t <= q.minT || !capsule(arcAt(q.start, t), h) || !cone(q.cone) ||
                !wallSide())
                return;
        } else {
            const auto ledgeClass = [&] {
                if (cls >= 0) return cls;
                // 0x728687 in Ledge_ClassifyMarkup returns zero for a disabled table.
                // In lara.drm only the ledge record (+0x584) enables +0x8C. Applying
                // its wall casts to a perch (+0x5A8) rejects the landing in q102.
                if (!q.classify || hitType != 1) return cls = 0;
                const auto c = ledgeClassTable(li, si, glm::length(xy(h - m.points[size_t(si)])), h, n * side, q.dir,
                                               {from, q.v, q.gravity, t, q.cornerZone, q.moveZone});
                if (!c && q.strict) q.unknown = true; // an entry ours cannot evaluate decides the class
                cls = c.value_or(0);
                return cls;
            };
            const auto unitOr = [](vec3 v, vec3 none) { return glm::length(v) > 1e-4f ? glm::normalize(v) : none; };
            const ClassEntry* curEntry = nullptr; // the entry whose tests run (point source 5's offset)
            const auto point = [&](uint8_t src) {
                switch (src) {
                case 0: return s_.pos; // her root (her instance's position)
                case 1: // 0x723AB0 MarkupTest_GetPointSource case 1: the MarkUp box's centre (+0x34 boxCentre), in the world (the built-in records: the hit)
                    return q.strict ? m.centre : h;
                case 5: { // 0x729420 MarkupQuery_TestEntry / 0x728F00 MarkupQuery_EvalEntryTests: her root plus the entry's offset turned by her rotation (model X = left,
                    // -Y = facing, Z = up) [O: disasm 0x729443..0x72947C in MarkupQuery_TestEntry; the query state 0x7296C0 Player_MarkupSearch builds on its stack
                    // is constructed by 0x716220 MarkupQuery_InitState, which zeroes +0x90..+0x9C, and nothing in the search writes them]
                    const vec3 o = curEntry ? curEntry->offset : vec3(0);
                    const vec2 f = xy(forward()), left(-f.y, f.x);
                    return s_.pos + vec3(left * o.x - f * o.y, o.z);
                }
                case 8: return vec3(q.stickDir, 0); // 0x49F5D0 Vec_DirFromYaw of the stick's world yaw (0xFADFB0 g_PlayerControl +0xB0 +8)
                case 9: return vec3(xy(forward()), 0); // her facing axis (instance matrix +0x10 object, negated)
                case 11: // 0x6FE7E0 Markup_GetNormal, the markup's normal by its MUD flags
                    if (m.type == 9) return ladderOut(m); // 0x400000: 0x72BA40 MarkUp_LadderOutNormal [I: its manager call untraced; ours' wall side]
                    if (m.type == 4 || m.type == 6) { // 0x8000000 / 0x2000000: 0x72B4A0 MarkUp_PoleSideNormal, cross(segment, up), toward her [I sign]
                        const vec3 c = glm::cross(m.points[size_t(si) + 1] - m.points[size_t(si)], vec3(0, 0, 1));
                        const vec3 nn = unitOr(vec3(xy(c), 0), vec3(xy(forward()), 0));
                        return glm::dot(xy(s_.pos - h), xy(nn)) < 0 ? -nn : nn;
                    }
                    if (m.type >= 16 && m.type <= 20) // 0x8000: 0x5C3CC0 MarkUpBox_GetNormal, the manager's normal [I: the hold triangle's, out toward her]
                        return holdOut(m);
                    if (m.type == 15 || m.type == 5) { // 0x10 / 0x4000000 (default branch): her root less the point, off the segment's axis
                        const vec3 axis = unitOr(m.points[size_t(si)] - m.points[size_t(si) + 1], vec3(0, 0, 1));
                        const vec3 r = s_.pos - h;
                        return unitOr(r - axis * glm::dot(r, axis), vec3(xy(forward()), 0));
                    }
                    return vec3(n * side, 0); // 0x40000000: the ledge's horizontal normal, out toward her
                // 14 / 15: 0x6E5A10 Instance_GetVelocityScaled(arc, out, 0) on the query's own trajectory object (the arc's +0x10 velocity, +0x18 plus +0x20 gravity x 0:
                // the layout 0x697220 Trajectory_GetPositionAtTime reads), not her instance's: its direction, 14 flattened; none: straight down [O: decomp 0x723AB0 MarkupTest_GetPointSource cases 0xE / 0xF; Wine
                // cc_dice_right t100: profile 27's kinds 24 `15 vs 22, 35 degrees` pass for the candidate 29 degrees off the stick's velocity (30.09, -46.79, 0) and fail the one 45 off,
                // and profile 45's source 15 is (0, 0, -1) for its velocity (0, 0, -0.01)]
                case 14: return unitOr(vec3(xy(q.v), 0), vec3(0, 0, -1));
                case 15: return unitOr(q.v, vec3(0, 0, -1));
                // 22 / 23: the hit less the start led by the markup's own motion (0x7233E0 MarkUpQuery_StartPlusMotion; static here), as a direction
                // [I: 0x16 / 0x17 told apart by a step Ghidra folded]; none: straight down
                case 22: case 23: return unitOr(h - q.start, vec3(0, 0, -1));
                case 34: { // 0x5C3AA0 MarkUp_GetSegmentEnds: the markup's two ends; the one nearer the candidate point
                    const vec3 e0 = m.points.front(), e1 = m.points.back();
                    return glm::distance(e1, h) < glm::distance(e0, h) ? e1 : e0;
                }
                case 13: return arcAt(from, t);
                // 24: the same vector as 22 / 23 unnormalized (0x723AB0 MarkupTest_GetPointSource cases 0x16..0x18 share it: the hit plus the
                // candidate's +0x70 motion less 0x7233E0 MarkUpQuery_StartPlusMotion, the start plus that same motion) [O: decomp]
                case 24: return h - q.start;
                // 2 / 3: MarkUpBox_GetSegmentPos (0x5C39D0) of point 0 / of the candidate's segment (+0x34): the polyline's
                // point, in the world [O: 0x723AB0 MarkupTest_GetPointSource cases 2 / 3]
                case 2: return m.points.front();
                case 3: return m.points[size_t(si)];
                // 28 / 29: 0x723AB0 MarkupTest_GetPointSource cases 0x1C / 0x1D, the query block's +0xA0 = the profile's start (base plus its
                // offset, q.start) [O-runtime: Wine ch_beam_walk frame 120, source 29 x 8000.73 = her attach point
                // less 63.21 along her facing, profile 84's offset], 29 plus t times its velocity (+0x30 = the query
                // object's +0x20, 0x771830 JumpQuery_BuildArc's velocity), both plus the candidate's +0x90 offset90 (taken as 0) [O decomp]
                case 28: return q.start;
                case 29: return q.start + q.v * t;
                case 21: { // 0x723AB0 MarkupTest_GetPointSource case 0x15 -> 0x711530 MarkUp_GetPointByMudFlags by the candidate's MUD flags & 0xFFFFFC10, then 0x431FD0 Vec4_Subtract against
                    // the block's base (+0xA0, with t x its velocity +0x30): for 0x800000 / 0x40000 / 0x20000 / 0x10000 /
                    // 0x1000000 / 0x20000000 / 0x40000000 the candidate point less source 29 [O decomp + O-runtime: Wine
                    // ch_beam_walk frame 120, beam 1031: source 21 = (-95.23, 55.60, -0.02) = source 4 (7905.50, 1754.03)
                    // - source 29 (8000.73, 1698.43)]; the other types (holds, poles, 0x80000 / 0x400000 / 0x10 / 0x4000000)
                    // are not ported
                    const uint32_t mf = collision::mud(m);
                    const uint32_t k = mf & 0xFFFFFC10u;
                    const bool plain = !(mf & 0x8000) && (k == 0x800000 || k == 0x40000 || k == 0x20000 || k == 0x10000 ||
                                                          k == 0x1000000 || k == 0x20000000 || k == 0x40000000);
                    if (!plain && q.strict) q.unknown = true;
                    return h - (q.start + q.v * t);
                }
                case 4: case 31: return h;
                case 25: // 0x723AB0 MarkupTest_GetPointSource case 0x19: candidate +0x70 motion + 0x72AD10 Markup_GetBoxCentre(markup) less 0x7233E0 MarkUpQuery_StartPlusMotion (the block's start + t x
                    // the CANDIDATE's own velocity, i.e. its owner's: 0 for a hold; not the arc's: Wine cc20_right_calls / cc20_up_calls t100, profile 27's source 25 is the same vector for the two
                    // candidates (t 1.83 and 4.30) of a hold, and equals the box centre less the start to 1 unit [O-runtime]; source 29 below keeps t x the arc's v [O-runtime: profile 84]).
                    // 0x72AD10 Markup_GetBoxCentre = the centre of 0x6EBEF0 MarkUp_ComputeBox's box: the markup's points
                    // projected into the plane through point 0 normal to 0x5C3CC0 MarkUpBox_GetNormal's normal, bounded along a1 = normal x up
                    // (unit; segment 0's direction when that is nil) and a2 = a1 x normal, origin and both extents taken
                    // with 0 included [O: decomp]. Ours for a hold (the triangle's normal, holdOut [I]); +0x70 taken as 0 for
                    // a static markup [I]; other types unknown.
                    if (m.type >= 16 && m.type <= 20 && m.points.size() == 3) {
                        const vec3 nrm = holdOut(m);
                        vec3 a1 = glm::cross(nrm, vec3(0, 0, 1));
                        if (glm::dot(a1, a1) < 1e-12f) a1 = m.points[1] - m.points[0];
                        a1 = glm::normalize(a1);
                        const vec3 a2 = glm::normalize(glm::cross(a1, nrm));
                        float lo1 = 0, hi1 = 0, lo2 = 0, hi2 = 0;
                        for (size_t i = 1; i < m.points.size(); ++i) {
                            vec3 r = m.points[i] - m.points[0];
                            r -= glm::dot(r, nrm) * nrm;
                            const float c1 = glm::dot(r, a1), c2 = glm::dot(r, a2);
                            lo1 = std::min(lo1, c1), hi1 = std::max(hi1, c1), lo2 = std::min(lo2, c2), hi2 = std::max(hi2, c2);
                        }
                        const vec3 centre = m.points[0] + a1 * (0.5f * (lo1 + hi1)) + a2 * (0.5f * (lo2 + hi2));
                        return centre - (q.start + q.frameVel * t);
                    }
                    if (q.strict) q.unknown = true;
                    return h;
                case 26: // 0x7114F0 FreeClimb_RootFromHoldDefault -> 0x707C60 FreeClimb_RootFromHold: a hold's (0x8000) point 0 less 158.025 in z [O: decomp]
                    if (m.type >= 16 && m.type <= 20 && m.points.size() == 3) return m.points[0] - vec3(0, 0, 158.025f);
                    if (q.strict) q.unknown = true;
                    return h;
                default: // 33: a hold's point; ledges are no holds
                    if (q.strict && src != 33) q.unknown = true;
                    return h;
                }
            };
            const auto pass = [&](const ClassTest& c) {
                if (!(c.flags & 4)) return true;
                const bool given = c.flags & 1;
                bool r = true, neg = c.flags & 2;
                // 0x725870 MarkupTest_HeightDelta with a2 = source 1 (kinds 3 / 4 / 5 alike): a1's z strictly within the MarkUp box's height
                // (centre +0x34 boxCentre plus +0x48 boxMin .. +0x54 boxMax) grown by v
                if (q.strict && c.kind >= 3 && c.kind <= 5 && c.a2 == 1) {
                    const float z = point(c.a1).z;
                    r = m.centre.z + m.boxMin.z - c.value < z && z < m.centre.z + m.boxMax.z + c.value;
                    return r != neg;
                }
                switch (c.kind) {
                case 1: r = glm::length(xy(point(c.a2) - point(c.a1))) < (given ? c.value : q.minDist); break;
                case 0: r = glm::length(point(c.a2) - point(c.a1)) < (given ? c.value : q.minDist); break; // 0x7256F0 LedgeQuery_CheckDistance: 3-D
                case 4: r = point(c.a2).z - point(c.a1).z <= c.value; break;
                case 5: r = point(c.a2).z - point(c.a1).z > -c.value; break; // 0x725870 MarkupTest_HeightDelta kind 5
                case 2: case 9: { // 0x725610 MarkUpCond_CheckHeadingWithin: |yaw - the heading from a1 to a2| < v degrees (no way: 0); kind 2 her
                    // heading (instance +0x38), kind 9 the control yaw (0x6EBA90 PlayerInput_GetControlYaw)
                    const vec2 d = xy(point(c.a2) - point(c.a1));
                    const float yaw = c.kind == 9 ? q.controlYaw : s_.yaw;
                    const float x = glm::length(d) > 1e-4f ? std::abs(wrapAngle(yaw - std::atan2(d.y, d.x))) : 0.0f;
                    r = x < glm::radians(c.value);
                    break;
                }
                case 6: case 7: { // 0x725980 MarkupTest_AngleBetween: the angle between the two points as vectors (6: flattened) under v
                    // degrees; either one nil passes. A limit of 180 passes any pair short of exactly opposite (cos 180 =
                    // -1, strict), so the screen-space sources 6 / 7 (the camera-projected point 0x48A3F0 Camera_ProjectPoint / 0x5E7900 Camera_GetProjScale, the
                    // stick direction 0x49F5D0 Vec_DirFromYaw, unported) are not read for it [O-runtime: Wine cc_dice_up_hold t100,
                    // profile 80's kind 6 on 7 / 6 limit 180: AL 1 on all 8 candidates, source 7 (0, 1, 0), source 6
                    // (-122.0, -1804.4, 463.5)]
                    const auto screen = [](int s) { return s == 6 || s == 7; };
                    if ((screen(c.a1) || screen(c.a2)) && c.value >= 180.0f) { r = true; break; }
                    vec3 a = point(c.a1), b = point(c.a2);
                    if (c.kind == 6) a.z = 0, b.z = 0;
                    r = glm::length(a) < 1e-4f || glm::length(b) < 1e-4f ||
                        glm::dot(glm::normalize(a), glm::normalize(b)) > std::cos(glm::radians(c.value));
                    break;
                }
                case 15: r = ledgeClass() == 4; break;                                          // 0x728A80 MarkupTest_GetLedgeClass
                case 17: { const int k = ledgeClass(); r = k == 0 || k == 1 || k == 2 || k == 12; break; } // 0x728A80 MarkupTest_GetLedgeClass
                case 10: // 0x725B50 Ledge_CapsuleHitHolds -> 0x6FCB10 MarkupClass_CapsuleContainsPoint with the markup's class record (0x5D57A0 Markup_GetClassRecord)
                    if (q.strict && (m.type == 4 || m.type == 6 || m.type == 5)) {
                        // a pole's record: horizontal (MUD 0x2000000, or 0x8000000 that 0x733F60 Markup_IsLevelEnough accepts) +0x594 poleHorizCapsule, else
                        // +0x58C poleVertCapsule [O: 0x733F60 Markup_IsLevelEnough's limit 40 degrees from level (Wine, Chart.cpp markupLevel); 0x74B5F0 MarkUpType_PoleTableTest not ported]; the capsule round the
                        // arc point plus the record's offset in her model frame (X left, Y back, Z up) against the hit
                        const vec3 d = m.points[size_t(si) + 1] - m.points[size_t(si)];
                        const bool flat = m.type == 6 ||
                                          std::abs(std::atan2(std::abs(d.z), glm::length(xy(d)))) <= glm::radians(40.0f);
                        const MarkupProfile::Capsule& k = flat ? q.poleH : q.poleV;
                        const vec2 f = xy(forward()), left(-f.y, f.x);
                        const vec3 c0 = arcAt(from, t) + vec3(left * k.offset.x - f * k.offset.y, k.offset.z);
                        const float hh = 0.5f * k.height;
                        const float dist = h.z > c0.z + hh ? glm::distance(h, c0 + vec3(0, 0, hh))
                                           : h.z < c0.z - hh ? glm::distance(h, c0 - vec3(0, 0, hh))
                                                             : glm::length(xy(h - c0));
                        r = dist <= k.radius;
                        break;
                    }
                    if (q.strict && m.type >= 16 && m.type <= 20) { // a hold's record +0x5B8 holdCapsule, as a pole's capsule
                        const MarkupProfile::Capsule& k = q.hold;
                        const vec2 f = xy(forward()), left(-f.y, f.x);
                        const vec3 c0 = arcAt(from, t) + vec3(left * k.offset.x - f * k.offset.y, k.offset.z);
                        const float hh = 0.5f * k.height;
                        const float dist = h.z > c0.z + hh ? glm::distance(h, c0 + vec3(0, 0, hh))
                                           : h.z < c0.z - hh ? glm::distance(h, c0 - vec3(0, 0, hh))
                                                             : glm::length(xy(h - c0));
                        r = dist <= k.radius;
                        break;
                    }
                    // the beam record's capsule: height 252.84, radius 252.84, no offset (lara.drm, docs/GAMEPLAY.md "Jump query hit test"); a jump
                    // landing's own record is not decoded, taken as the beam's [I]
                    r = landing ? beamCapsule(arcAt(from, t), h) : capsule(arcAt(from, t), h);
                    break;
                case 12:
                    if (!given && !q.falling) break;
                    if (!given) neg = true; // 0x728F00 MarkupQuery_EvalEntryTests forces the negation with -1
                    r = q.v.z - q.gravity * t < (given ? c.value : -1.0f);
                    break;
                case 13: r = t < (given ? c.value : q.minT); break;
                case 14: r = ledgeClass() != 3 && ledgeClass() < 11; break;
                case 18: r = ledgeClass() == 6; break;
                case 19: r = ledgeClass() == 5; break;
                case 20: r = ledgeClass() >= 8 && ledgeClass() <= 10; break;
                case 21: // 0x725D00 LedgeQuery_CheckWallSide -> 0x6FC6B0 Markup_TestApproachSide both ways, which switches on the candidate's MUD flags
                    if (q.strict && (m.type == 4 || m.type == 5 || m.type == 6 || m.type == 15 || m.type == 13 || m.type == 14 || m.type == 2)) {
                        // poles (0x8000000 unless 0x74B5F0 MarkUpType_PoleTableTest claims it [I: not ported, taken as no]; 0x2000000 /
                        // 0x4000000), pillars (0x10), perches (0x20000), balance beams (0x10000) and jump landings (0x20000000) pass
                        r = true;
                    } else if (q.strict && ((m.type >= 16 && m.type <= 20) || m.type == 9 || m.type == 1)) {
                        // 0x725D00 LedgeQuery_CheckWallSide builds two ways and calls 0x6FC6B0 Markup_TestApproachSide twice with them swapped; both calls must pass
                        // [O: disasm 0x725EF0 / 0x725F12 in LedgeQuery_CheckWallSide]:
                        // - vel: her own velocity (0x6E5A10 Instance_GetVelocityScaled) flattened, then normalized; (0,0,-1) when nil (0x4354D0 Vec3_IsNonZero);
                        // - hit: the hit (plus the candidate's +0x70 motion) less 0x7233E0 MarkUpQuery_StartPlusMotion (the query start plus the
                        //   candidate's +0x80, the markup's own velocity, times its +0xC time), normalized, (0,0,-1) when nil,
                        //   as point source 22 / 23 (static markup here [I]); when its x/y are nil (0x49AF50 Vector_IsXYZero) the
                        //   direction 0x49F5D0 Vec_DirFromYaw makes of the query's +0x48 [I: taken as the query's facing q.dir].
                        // 0x6FC6B0 Markup_TestApproachSide takes its third argument flattened, the second flattened when that one's x/y are
                        // nil, and passes when both are [O: decomp 0x6FC6B0 Markup_TestApproachSide]
                        const auto nilXY = [](const vec3& v) {
                            return std::abs(v.x) < 6.1035156e-05f && std::abs(v.y) < 6.1035156e-05f;
                        };
                        const vec3 velWay = unitOr(vec3(xy(s_.vel), 0), vec3(0, 0, -1));
                        vec3 hitWay = unitOr(h - q.start, vec3(0, 0, -1));
                        if (nilXY(hitWay)) hitWay = vec3(q.dir, 0);
                        const auto check = [&](const vec3& second, const vec3& third) {
                            vec3 way(xy(third), 0);
                            if (nilXY(way)) way = vec3(xy(second), 0);
                            if (nilXY(way)) return true;
                            if (m.type == 1) {
                                // 0x40000000: the way, renormalized (0x49D420 Vec_Normalized), . the ledge's outward normal (0x737D60 Markup_GetSegmentFrame,
                                // normalized) <= 0.2618, 0.5236 while the ledge moves, as the default check's wallSide
                                // [O: disasm 0x6FCA6D..0x6FCAFD in Markup_TestApproachSide]. Before that 0x6FC6B0 Markup_TestApproachSide passes when the hit stands above
                                // her root z + tunable 0x1AC (0x6EEED0 Chart_GetStateFloatProperty) + (0xE7F094 g_PlayerInstance, +0x50)+0x728 heightOffset728 (0x731C30 Player_HitAboveRootThreshold) and 0x7511C0 Ledge_ShelfTest's
                                // shelf test (0x74BB50 Ledge_JunctionShelfTest == 1) holds [I: not ported, taken as no]
                                const float limit = ledgeSpeed() > 3.1605f * 30.0f ? 0.5235988f : 0.2617994f;
                                return glm::dot(glm::normalize(xy(way)), n * side) <= limit;
                            }
                            if (m.type == 9) {
                                // 0x400000: 0x72B860 MarkupQuery_LadderFacingTest(normal . way): cos(Lara data byte +0x775 ladderFaceDeg degrees) < -dot [O: disasm
                                // 0x72B860..0x72B8B8 MarkupQuery_LadderFacingTest]; the normal (0x5C3CC0 MarkUpBox_GetNormal) the ladder's wall side, ladderOut [I]
                                return std::cos(glm::radians(q.ladderFaceDeg)) < -glm::dot(ladderOut(m), way);
                            }
                            // 0x8000: normal . way under 0.2 [O]; the normal the hold triangle's, out toward her [I]
                            return glm::dot(holdOut(m), way) < 0.2f;
                        };
                        r = check(hitWay, velWay) && check(velWay, hitWay);
                    } else {
                        r = wallSide();
                    }
                    break;
                case 22: {
                    // 0x729142 -> 0x723470 -> 0x6FC530 -> 0x724A60: in a falling query or when the approach
                    // or velocity rises/falls over three times its horizontal length (0x8415E8), test the
                    // markup heading. 0x724A4A returns the query yaw for horizontal poles, so they pass even
                    // with a small lateral offset on an upward leap. The capsule and other tests still apply.
                    const vec3 d = h - q.start;
                    const bool vertical = q.falling || glm::length(xy(d)) * 3 < std::abs(d.z) ||
                                          glm::length(xy(q.v)) * 3 < std::abs(q.v.z);
                    const vec3 axis = m.points[size_t(si) + 1] - m.points[size_t(si)];
                    const bool pole = m.type == 6 || (m.type == 4 &&
                        std::atan2(std::abs(axis.z), glm::length(xy(axis))) <= glm::radians(40.0f));
                    r = (q.strict && pole && vertical) || cone(given ? c.value : q.cone);
                    break;
                }
                case 3: r = std::abs(point(c.a2).z - point(c.a1).z) <= c.value; break;
                case 16: r = ledgeClass() >= 5 && ledgeClass() <= 11; break;
                case 25: { // 0x725980 MarkupTest_AngleBetween: the angle between her motion (15) and the way from the arc's linear point to the
                    // hit (23), both flattened (the instance's up axis), under v degrees; either one nil passes
                    const vec2 a = xy(q.v), b = xy(h - (q.start + q.v * t));
                    r = glm::length(a) < 1e-4f || glm::length(b) < 1e-4f ||
                        glm::dot(glm::normalize(a), glm::normalize(b)) > std::cos(glm::radians(c.value));
                    break;
                }
                case 24: { // 0x725980 MarkupTest_AngleBetween kind 0x18: a1 and a2 as directions, each less its part along the attached markup's
                    // normal (0x6FE7E0 Markup_GetNormal on the query block's +0x280 attached record = player +0xC94 attachedMarkup / +0xC98 gripParam / +0xCA0 attachPoint; skipped when
                    // she is not attached or the normal is nil), then their angle under v degrees; either one nil passes
                    // [O decomp]. The normal is ported for ledges / beams (0x40000000 / 0x40000 / 0x10000: cross(segment, up),
                    // 0x6FEBD9 in Markup_GetNormal) only.
                    vec3 a = point(c.a1), b = point(c.a2);
                    const int aMk = q.attachMarkup != -2 ? q.attachMarkup : s_.ledge;
                    const int aSeg = q.attachMarkup != -2 ? q.attachSeg : s_.ledgeSeg;
                    if (aMk >= 0 && size_t(aMk) < col_.markup.size()) {
                        const collision::Markup& am = col_.markup[size_t(aMk)];
                        const uint32_t k = collision::mud(am) & 0xFFFFFC10u;
                        const int as = std::clamp(aSeg, 0, std::max(0, int(am.points.size()) - 2));
                        if (am.type >= 16 && am.type <= 20 && am.points.size() == 3) {
                            // a hold (0x8000): its triangle's normal, out toward her, as kind 21's [I: holdOut]
                            const vec3 u = holdOut(am);
                            a -= glm::dot(a, u) * u, b -= glm::dot(b, u) * u;
                        } else if (am.points.size() >= 2 && (k == 0x40000000 || k == 0x40000 || k == 0x10000)) {
                            const vec3 nn = glm::cross(am.points[size_t(as) + 1] - am.points[size_t(as)], vec3(0, 0, 1));
                            if (glm::length(nn) > 0) {
                                const vec3 u = glm::normalize(nn);
                                a -= glm::dot(a, u) * u, b -= glm::dot(b, u) * u;
                            }
                        } else if (q.strict) {
                            q.unknown = true;
                        }
                    }
                    r = glm::length(a) < 1e-4f || glm::length(b) < 1e-4f ||
                        glm::dot(glm::normalize(a), glm::normalize(b)) > std::cos(glm::radians(c.value));
                    break;
                }
                case 27: r = false; break; // her base moving (squared speed > 1): the static world
                case 31: r = h.z - s_.pos.z > -(given ? c.value : kPlayerDepth); break;
                case 34: r = glm::dot(xy(point(c.a1)), c.a2 == 9 ? q.dir : right) < c.value; break;
                case 36: { // the markups and her base are static here
                    const vec3 a = point(c.a1), b = point(c.a2);
                    r = glm::length(xy(b - a)) < c.value + std::max(0.0f, a.z - b.z);
                    break;
                }
                case 28: case 29: case 30: { // 0x723540 Markup_CornerTurnTest (data-driven searches; the built-in records pass)
                    if (!q.strict) break;
                    // a ledge (0x5BE340 MarkUp_GetType == 1) whose candidate lies within the class record's +0x9E cornerZone of a segment end
                    // that turns by more than 30 degrees (0x737B30 Markup_FindCornerNeighbourSegment: |2-D cross| > 0.5) onto the neighbour segment
                    // (0x72BC40 MarkUp_GetNeighbourSegment: the one before when the fraction is under 0.5, else after; none past the ends)
                    r = false;
                    if (m.type != 1) break;
                    const int nSeg = int(m.points.size()) - 1;
                    const float slen = segLen(m, si), len3 = glm::distance(m.points[size_t(si)], m.points[size_t(si) + 1]);
                    const float frac = slen > 1e-4f ? glm::length(xy(h - m.points[size_t(si)])) / slen : 0.0f;
                    const int nb = frac < 0.5f ? si - 1 : si + 1;
                    if (nb < 0 || nb >= nSeg || len3 <= 0) break;
                    const vec2 sd = segDir(m, si), nd = segDir(m, nb);
                    const float turn = sd.x * nd.y - sd.y * nd.x;
                    if (std::abs(turn) <= 0.5f) break;
                    const float zone = q.cornerZone / len3;
                    if (frac < 0.5f ? !(frac < zone) : !(0.99999f - zone < frac)) break;
                    // the corner's turn seen walking from the candidate's segment onto the neighbour (negated when the
                    // neighbour lies before); 29 left of sin 60 degrees (0x813680 CRT_CIsin(pi / 3)), 30 right of it
                    const float cross = nb == si - 1 ? -turn : turn;
                    r = c.kind == 28 || (c.kind == 29 ? cross > 0.8660254f : cross < -0.8660254f);
                    break;
                }
                case 33: // 0x726420 LedgeClass_ComputeValueA4's value against v, read for ledge classes 5 / 6 only; any other class passes
                    if (q.strict && (ledgeClass() == 5 || ledgeClass() == 6)) q.unknown = true;
                    break;
                default: // 11 (a static markup)
                    if (q.strict && c.kind != 11) q.unknown = true;
                    break;
                }
                return r != neg;
            };
            if (!q.classes.empty() && !recordGate(q.recordTypes, q.recordFlags, m.type)) return;
            const auto hit = std::find_if(record.begin(), record.end(), [&](const ClassEntry& e) {
                curEntry = &e;
                return entryGate(e, m.type) && std::all_of(e.tests.begin(), e.tests.end(), pass);
            });
            if (hit == record.end()) return;
            entry = int(hit - record.begin());
            // 0x726690 with no explicit score terms uses time and angle. All q53 ledges
            // share the same class bias. The first point along the arc need not be reachable.
            if (q.sweepLedges) {
                const vec3 d = h - q.start;
                const float len = glm::length(d) * glm::length(q.v);
                score = t / q.frames;
                if (len > 1e-4f) score += std::acos(std::clamp(glm::dot(d, q.v) / len, -1.0f, 1.0f)) / kPi;
            }
            // 0x726690 MarkupQuery_ScoreCandidate (the +0x80 terms, summed): kind 0 |t - a| / frames, kind 1 the angle between the way to the hit (the hit less the arc's start; the markups here
            // do not move) and the arc's velocity, less a, wrapped to 0..2 pi, over 2 pi, each times its weight; the lowest accepted candidate wins (0x728C30 MarkupSearch_PickClassCandidate, below the flight
            // check). Kind 2 (the hold's root against the arc, below) is ported; kinds 3 / 4 count 0 [I] [O: decomp; Wine cc_dice_right_drop take B: profile 27's one candidate scored
            // 0.3094, kinds 0 + 1 give 0.2947, kind 2 the rest (0.015)]. The hold class record's +0x6C (0) is the per-markup constant.
            for (const auto& term : q.score) {
                if (term.kind == 0) score += std::abs(t - term.a) / q.frames * term.w;
                if (term.kind == 2 && hitType >= 16 && hitType <= 20 && m.points.size() == 3) {
                    // case 2: |root - her position - the arc's offset at the hit time|^2 against |the arc's offset at its end|^2, | . - a^2 | over the second, times w (the hold's root:
                    // 0x707C60 FreeClimb_RootFromHold = point 0 less 158.025; the arc's start and her position cancel: local_f0 = traj(t) - (start - her position)) [O: decomp + Wine, ValvesSweep21:
                    // holds that share a point of their strip (24's right neighbours 4 and 11, 3's 13 and 16) meet the arc at the same time and tell apart by this term only]
                    const auto offset = [&](float k) { return q.v * k + a2 * (k * k); };
                    const vec3 rel = m.points[0] - vec3(0, 0, 158.025f) - s_.pos - offset(t), whole = offset(q.frames);
                    if (const float den = glm::dot(whole, whole); den > 0)
                        score += std::abs(glm::dot(rel, rel) - term.a * term.a) / den * term.w;
                }
                if (term.kind != 1) continue;
                const vec3 d = h - q.start;
                const float ld = glm::length(d), lv = glm::length(q.v);
                if (ld > 1e-4f && lv > 1e-4f) {
                    const float ang = std::acos(std::clamp(glm::dot(d, q.v) / (ld * lv), -1.0f, 1.0f)) - term.a;
                    score += std::fmod(std::fmod(ang, 6.2831855f) + 6.2831855f, 6.2831855f) / 6.2831855f * term.w;
                }
            }
            // 0x728C30 MarkupSearch_PickClassCandidate keeps a passing candidate only when 0x728320 MarkupQuery_CheckCandidateFlight clears it. Profile +0xE8 flightMode 0 / 1 sweep every one (3:
            // only the attached markup and segment, 4: the attached markup; others pass unswept) [O: asm 0x728320 MarkupQuery_CheckCandidateFlight].
            // 0x727F50 MarkupQuery_BuildCandidateFlight builds the flight from the arc's start to the root she would hold it with (FreeClimb_RootFromHold:
            // a hold's point 0 less 158.025): start velocity the query's plus +0x14 startVelocity; with +0x2C flags bit 0x1000 and a static
            // markup, 0x7236E0 Jump_SolveGravityFlight solves a gravity flight (-5.72443) keeping that vertical speed, its time the later root of
            // z(t) = dz, the earlier root instead when the flat reach |d.xy| is under +0xB8 flatReachLimit / data +0xC04 jumpMaxFlatDistance (0x7238A0 Jump_IsShortReach) and
            // the speed allows it, at least +0xBC minFrames / data +0xC08 jumpMinFrames frames (then the vertical speed is re-solved for that
            // time); the candidate time becomes the flight's [O: decomp; Wine cc_dice_right: hold 898's 13.48 -> 15.547,
            // as this solves]. 0x727100 Markup_SweepFlight sweeps it with player line queries (flags 0x3E11E7) offset by +0xEC sweepOffset: her root to
            // the start, then every 3 frames from frame 1 (4, 7, ...) to the end; a static hit farther than 31.605 from the
            // flight's end drops the candidate [O: decomp; Wine cc_dice_right: hold 894's candidates dropped (AL 1), 898
            // kept]. Ours for static holds and rappel ledges with bit 0x400 clear. Others pass unswept [I: their roots,
            // 0x723850 Jump_SolveVelocityMoving (moving) / 0x727070 Jump_SolveVelocityFlag400 (0x400) and the object hits (local_f4) are not ported]; ours' rays are
            // playerRay [I: 0x3E11E7's class not decoded].
            const bool ledge = q.sweepLedges && m.type == 1;
            const bool hold = m.type >= 16 && m.type <= 20 && m.points.size() == 3;
            if (q.strict && q.flight && (hold || ledge) && m.velocity.empty() && !(q.profileFlags & 0x400)) {
                const auto& f = *q.flight;
                const bool sweep = f.mode == 0 || f.mode == 1 || (f.mode == 3 && int(li) == q.attachMarkup && si == q.attachSeg) ||
                                   (f.mode == 4 && int(li) == q.attachMarkup);
                if (sweep) {
                    // q53 solves from the profile origin, even when the candidate came from
                    // a type-offset arc. Class 2 lands on the lip, the others hang below it.
                    const vec3 start = ledge ? q.start : from;
                    const vec3 root = hold ? m.points[0] - vec3(0, 0, 158.025f)
                                           : ledgeClass() == 2 ? h : h + vec3(n * side * 160.0f, -498.0f);
                    const vec3 d = root - start;
                    vec3 v = q.v + f.v0;
                    float T = t;
                    if ((q.profileFlags & 0x1000) && t > 0) {
                        const float a = -kQueryG * 0.5f;
                        float vz = v.z;
                        bool near = glm::length(vec2(d)) < f.flatReach;
                        if (-d.z == 0.0f) { near = false; if (vz <= 0.1f) vz = 0.1f; }
                        const float disc = vz * vz - 4.0f * a * -d.z;
                        if (disc >= 0) {
                            const float s = std::sqrt(disc);
                            float tt = (!near || vz <= s ? -vz - s : s - vz) / (a + a);
                            if (tt >= 0) {
                                if (tt <= f.minFrames) tt = f.minFrames, vz = d.z / tt - tt * a;
                                T = tt, v = vec3(d.x / tt, d.y / tt, vz);
                            }
                        }
                    }
                    T = std::max(T, f.minFrames);
                    const auto at = [&](float k) { return start + v * k + vec3(0, 0, -kQueryG * 0.5f * k * k); };
                    const vec3 end = at(T);
                    vec3 p0 = s_.pos + f.offset, p1 = start + f.offset;
                    float k = 0;
                    bool blocked = false;
                    while (!blocked) {
                        if (k >= 1.0f) k = std::min(k + 3.0f, T), p1 = at(k) + f.offset;
                        else k = 1.0f;
                        const vec3 seg = p1 - p0;
                        const float len = glm::length(seg);
                        if (len > 1e-4f)
                            if (const auto rh = col_.playerRay(p0, seg / len, len); rh && glm::distance(p0 + seg / len * rh->t, end) > 31.605f)
                                blocked = true;
                        p0 = p1;
                        if (k >= T) break;
                    }
                    if (blocked) return;
                    t = T;
                }
            }
            // The result record on the hit (0x7296C0 Player_MarkupSearch -> 0x729540 MarkupQueryClass_EvalEntries with every entry): each passing entry's bits of word 0
            // (candidate +0xA0 resultBits, copied to player +0xAC0 jumpResultBits) [O: decomp]. An entry ours cannot evaluate (strict) leaves its
            // own bits uncertain, not the whole answer.
            resultBits = 0, resultUncertain = 0;
            if (!q.result.empty() && recordGate(q.resultTypes, q.resultRecordFlags, m.type))
                for (const ClassEntry& e : q.result) {
                    if (!entryGate(e, m.type)) continue;
                    curEntry = &e;
                    const bool wasUnknown = std::exchange(q.unknown, false);
                    const bool ok = std::all_of(e.tests.begin(), e.tests.end(), pass);
                    const bool unsure = std::exchange(q.unknown, wasUnknown);
                    if (!ok && !unsure) continue;
                    for (const uint16_t b : e.bits)
                        if ((b >> 4) == 0) (unsure ? resultUncertain : resultBits) |= uint16_t(1u << (b & 15));
                }
            resultUncertain &= uint16_t(~resultBits);
        }
        // The ladder grip is a distance down the rail, not its (zero) XY projection.
        const vec3 delta = h - m.points[size_t(si)];
        const float along = holdReach && hitType == 9 ? glm::length(delta) : glm::length(xy(delta));
        // ours' room-to-hang rule (openBelow, [I]) is not 0x7296C0 Player_MarkupSearch's: the data-driven record's own tests decide there
        // (its hurdle classes 5..11 are ledges with no drop) [O: decomp, lara.drm 0x19AC / 0x17AC]
        if ((!q.score.empty() || q.sweepLedges) && best.markup >= 0 && score >= best.score) return;
        if (perch || q.strict || openBelow(col_, m, si, along, side)) {
            best = {li, si, along, side, t, entry, resultBits, resultUncertain, from};
            best.score = score;
            if (q.sweepLedges) best.ledgeClass = int8_t(cls);
        }
    };
    // The class path's candidates: the markup sweep-and-prune pass over x / y (0x70F300 JumpQuery_TestArcMarkup -> 0x463DE0 SweepAndPrune_Query, axes mask 3) of
    // the query's start -> start + its whole-range displacement against each ledge segment's box grown by kSweepPad.
    // The sweep takes every markup; the class record's entries gate them by type (lara.drm 0x2AB8C lists 14, 15, 2, 13,
    // 4 and 1) [O-data]. Ours sweeps ledges (1) and, for the ground jumps' record (its entry 3 names 2 / 13), perches
    // (13): a perch is met by the root's arc alone, at its nearest point (no end insets) [I: the perch's own markup
    // record (target types, insets) is not decoded]. The data-driven searches (strict) also sweep ladders (9) and
    // pillars (15), every polyline segment with no end insets, from the profile's arc start for that type (+0x8C targetTypeOffsets,
    // else the query's start) [I: as the perch]. Jump landings (2), beams (14) and the other records' non-ledge
    // candidates are not swept [U].
    const vec3 end = arcAt(q.start, q.frames);
    const vec2 sLo = glm::min(xy(q.start), xy(end)), sHi = glm::max(xy(q.start), xy(end));
    for (size_t li = 0; li < col_.markup.size(); ++li) {
        const auto& m = col_.markup[li];
        // perches: the ground record's (0x2AB8C) and every data-driven search's (a pillar's top perch, S1201 T2009)
        const bool perch = (m.type == 13 && (q.record == JumpRecord::Ground || q.strict)) ||
                           (q.landings && !q.strict && q.record == JumpRecord::Ground && (m.type == 2 || m.type == 14)); // entries 3 and 0 of 0x2AB8C
        // free-climb holds (16..20, MUD 0x8000 + a sub-bit): live only with exactly 3 points (0x5D6F00 Markup_DisableBadPointCount disables the rest)
        const bool hold = m.type >= 16 && m.type <= 20 && m.points.size() == 3;
        // the ground jumps' record (0x2AB8C) names pillars (15) in its entries 1 and 2 [O-data]: swept as a data-driven search sweeps them
        const bool groundPillar = q.pillars && !q.strict && q.record == JumpRecord::Ground && m.type == 15;
        const bool climb = groundPillar || (q.strict && (m.type == 9 || m.type == 15 || m.type == 4 || m.type == 5 || m.type == 6 || m.type == 2 ||
                                                         m.type == 14 || hold));
        if (m.type >= 16 && m.type <= 20 && !hold) continue;
        // 0x771830 JumpQuery_BuildArc's skip list (0x6F9660 MarkupSweep_IsSkipped in the sweep): the attached markup unless the profile's +0x2C bit 0x10, the
        // whole markup with bit 0x20 or a one-segment markup (+0x34 boxCentre 0), else only the attached segment (0x814D20 ftol of
        // the attach point, segment + fraction) [O: decomp]; and the markup the airborne action's entry released
        // (player +0xEA0 releasedMarkup, 0x7522A0 PlayerChart_AirborneEnter -> 0x6FDBE0 Player_DetachMarkup) whole, with bit 0x200, or 0x8000 while nothing is attached [O: decomp
        // 0x771830 JumpQuery_BuildArc]. Built-in records skip the attached markup whole.
        // +0xC94 attachTarget: the caller's attach (the chart's) when given, else her controller's ledge
        const bool callerAttach = q.attachMarkup != -2;
        const int atM = callerAttach ? q.attachMarkup : s_.ledge, atSeg = callerAttach ? q.attachSeg : s_.ledgeSeg;
        const bool attachedHere = int(li) == atM && !(q.profileFlags & 0x10);
        const bool skipWhole = attachedHere && (!q.strict || (q.profileFlags & 0x20) || m.points.size() <= 2);
        int skipSeg = -1;
        if (attachedHere && !skipWhole && atSeg >= 0 && size_t(atSeg) + 1 < m.points.size()) {
            const vec3 sa = m.points[size_t(atSeg)], sb = m.points[size_t(atSeg) + 1];
            const float sl = glm::distance(sa, sb);
            // the attach point's distance along its segment (ledgeT; a caller's: its point projected)
            const float at = callerAttach ? (sl > 1e-4f ? glm::dot(q.attachPoint - sa, sb - sa) / sl : 0.0f) : s_.ledgeT;
            skipSeg = atSeg + (sl > 1e-4f && at / sl >= 0.5f ? 1 : 0);
        }
        const bool released = q.strict && int(li) == q.lastDetached &&
                              ((q.profileFlags & 0x200) || ((q.profileFlags & 0x8000) && atM < 0));
        if ((m.type != 1 && !perch && !climb) || skipWhole || released) continue;
        if (only >= 0 ? int(li) != only : only == -1 && !m.velocity.empty()) continue; // moving: in its own frame
        // 0x5D57A0 selects Lara +0x598 for ladders (0x400000). Its +0x78/+0x7C segment window
        // is 0..0 (0x70F300): the hand reaches the vertical rail, not the bottom width marker.
        const bool rail = holdReach && m.type == 9;
        if (rail && m.points.size() < 3) continue;
        const int last = rail ? 0 : int(m.points.size()) - 2;
        for (int si = 0; si <= last; ++si) {
            if (si == skipSeg) continue;
            const vec3 a = m.points[size_t(si)], b = m.points[size_t(si) + 1];
            const float len = glm::distance(a, b);
            if (len < 1e-2f || (!rail && m.type != 15 && segLen(m, si) < 1e-2f)) continue;
            if (!record.empty() && (glm::any(glm::greaterThan(glm::min(xy(a), xy(b)) - kSweepPad, sHi)) ||
                              glm::any(glm::lessThan(glm::max(xy(a), xy(b)) + kSweepPad, sLo))))
                continue;
            const vec3 u = (b - a) / len;
            // beams (strict): 0x6FE040 Markup_ApplyEndInsets's class-record insets, +0x98 startInset at the first point, +0x9A endInset at the last, skipped for a
            // closed markup (MUD bit 0x4, `flags >> 2 & 1`) [O decomp]
            const bool beam = m.type == 14 && q.strict && !(collision::mud(m) & 0x4u);
            const float inset = perch || climb ? 0.0f : kLedgeInset;
            const float lo = si == 0 ? (beam ? q.beamInset[0] : inset) : 0,
                        hi = len - (si == last ? (beam ? q.beamInset[1] : inset) : 0);
            const auto perp = [&](vec3 w) { return w - u * glm::dot(w, u); };
            vec3 starts[2] = {q.hang, q.root};
            int nStarts = 2;
            if (perch) starts[0] = q.root, nStarts = 1;
            if (climb) {
                // a pole is met by the hands' arc (target type 3, +0x8C), as a ledge's hang [I: tr_pole_fling, Wine meets
                // pole 1337 from the hang start 633 over the root]; ladders / pillars from their own type's start, else
                // the query's start
                // jump landings (2) and balance beams (14) are landed on: the root's arc [I: as a perch]
                // free-climb holds by the hands' arc too [I: 0x707C60 FreeClimb_RootFromHold puts her root 158.025 under the hold's point 0]
                starts[0] = m.type == 4 || m.type == 5 || m.type == 6 || hold ? q.hang : m.type == 2 || m.type == 14 ? q.root : q.start,
                nStarts = 1;
                for (int k = 0; k < q.typeStarts; ++k)
                    if (q.typeStart[size_t(k)].first == m.type) starts[0] = q.typeStart[size_t(k)].second;
            }
            // Candidate times (strict searches) [O: decomp 0x6F9940 JumpArc_SegmentClosestTimes / 0x6F96C0 JumpArc_PointClosestTimes]. A polyline segment (0x6F9940 JumpArc_SegmentClosestTimes): the real
            // roots of the cubic r . r' = 0 for the arc's offset r from the (end-inset) segment line, perpendicular to it
            // (0x6EBBE0 Math_SolveCubic). A root before the start is clamped to t = 0 unconditionally, past the last frame to it. A root
            // counts when the distance has a minimum there (r'.r' + r.r'' > 0 at the clamped time), at most two. So the
            // start counts whenever the distance grows from it (r . r' >= 0 at t = 0 has a root at or before it) with
            // r'.r' + r.r'' > 0 there: beam 1031 level with hang ledge 1009 at l3_chapel, met by profile 84's straight-up
            // probe from the attach point (Wine ch_beam_walk: S439 -> S882 on JumpTargetClass 625 at the jump press).
            // When the arc's nearest point on the segment is an end (0x46AB60 Segment_ClosestPointFraction fraction 0 / 1), or for a point record
            // (+0x74 isPointRecord = 1), 0x6F96C0 JumpArc_PointClosestTimes runs on the point: the same cubic in 3-D, with a root before the start clamped to 0
            // only when the profile's +0x2C has bit 0x10000 (byte +0x2E flagsByte2 bit 0, its last argument), else dropped [O:
            // decomp]. Ours gates the point records (holds) and the polyline ends so [O-runtime: Wine cc_dice_right's
            // spawn grab, profile 45 (no 0x10000): 0x6F9940 JumpArc_SegmentClosestTimes on hang ledge 934's segment 2 trimmed 79 at its last point
            // returns no time, the arc 627 along a 599 segment, 30 under it and moving down]; a beam's inset end keeps
            // the polyline's clamp [I: gating it lost profile 84's beam 1031 hit 48 in from its end (ch_beam_walk /
            // _walk_back / _jump_along), which Wine makes: ours' beam insets or the fraction test differ from 0x6FE040 Markup_ApplyEndInsets /
            // 0x46AB60 Segment_ClosestPointFraction there].
            const auto lineTimes = [&](vec3 r0, vec3 r1, vec3 r2, float out[2]) {
                float in[2];
                const int n = arcMinima(r0, r1, r2, q.frames, in);
                if (!q.strict) return std::copy_n(in, n, out), n;
                int k = 0;
                if (glm::dot(r0, r1) >= 0 && glm::dot(r1, r1) + 2 * glm::dot(r0, r2) > 0) out[k++] = 0;
                for (int i = 0; i < n && k < 2; ++i)
                    if (k == 0 || in[i] != out[0]) out[k++] = in[i];
                return k;
            };
            const bool pointClamp = q.strict && (q.profileFlags & 0x10000u);
            const auto pointTimes = [&](vec3 r0, vec3 r1, vec3 r2, float out[2]) {
                const int n = arcMinima(r0, r1, r2, q.frames, out);
                if (n == 0 && pointClamp && glm::dot(r0, r1) >= 0 && glm::dot(r1, r1) + 2 * glm::dot(r0, r2) > 0) {
                    out[0] = 0;
                    return 1;
                }
                return n;
            };
            for (int fi = 0; fi < nStarts; ++fi) {
                const vec3 from = starts[fi];
                // A record whose +0x74 is 1 (the free-climb hold record, Lara data +0x5B8 freeClimbHoldRecord; lara.drm: the only one) meets
                // the arc at the candidate segment's two end points (0x70F300 JumpQuery_TestArcMarkup: 0x5C3AA0 MarkUp_GetSegmentEnds of the segment, 0x6F96C0 JumpArc_PointClosestTimes on each):
                // the arc's 3-D closest approaches to the point, which is the hit [O: decomp]
                // the class record's segment window +0x78 segmentWindowStart / +0x7C segmentWindowEnd (0x70F300 JumpQuery_TestArcMarkup skips a candidate segment outside it): the
                // hold record's +0x78 is 1, so only segment 1 (points 1 and 2) [O: decomp + lara.drm]
                if (hold && q.strict && si < 1) continue;
                if (hold && q.strict) {
                    for (const vec3 e : {a, b}) {
                        float te[2];
                        const int ne = pointTimes(from - e, q.v, a2, te);
                        for (int j = 0; j < ne; ++j) check(int(li), si, te[j], e, from);
                    }
                    continue;
                }
                float ts[2];
                const int nt = lineTimes(perp(from - a), perp(q.v), perp(a2), ts);
                // For a lateral reach along a level lip, the perpendicular distance to its continuation
                // is constant apart from gravity. The infinite line has no interior minimum. Test the
                // nearest end with the same inset and time clamp used for an off-segment minimum.
                if (!nt && q.strict && q.attach == 1 && (q.profileFlags & 0x400u) && m.type == 1 && lo <= hi) {
                    const float s = glm::dot(from - a, u);
                    if (s < lo || s > hi) {
                        const vec3 e = a + u * std::clamp(s, lo, hi);
                        float te[2];
                        const int ne = pointTimes(from - e, q.v, a2, te);
                        for (int j = 0; j < ne; ++j) check(int(li), si, te[j], e, from);
                    }
                }
                for (int k = 0; k < nt; ++k) {
                    const float s = glm::dot(arcAt(from, ts[k]) - a, u);
                    if (lo <= hi && s >= lo && s <= hi) { check(int(li), si, ts[k], a + u * s, from); continue; }
                    const vec3 e = a + u * (lo > hi ? 0.5f * len : std::clamp(s, lo, hi)); // past an end: that end
                    float te[2];
                    const int ne = beam ? lineTimes(from - e, q.v, a2, te) : pointTimes(from - e, q.v, a2, te);
                    for (int j = 0; j < ne; ++j) check(int(li), si, te[j], e, from);
                }
            }
        }
    }
    // Strict (data-driven) searches: "nothing met" is tru.exe's answer only when no markup of a type ours does not sweep
    // could have been met: such a type admitted by the record (0x7232E0 MarkupQuery_RecordTypeGate and an entry's gate) and present in the level
    // makes the answer unknown [I: a hit of another type earlier than ours would also win; kept]. Judged on the whole
    // sweep, not on ledgeOnArc's per-moving-markup passes (`only` >= 0: one markup, which says nothing of the others).
    // Type 0 carries MUD 0x80000000 (disabled: markupFlags), never a candidate. Only a markup within the sweep's own
    // bounds (the prefilter the swept types pass, kSweepPad round the arc's horizontal extent) counts: its points, or for
    // MUD 0x100000 (type 10) the MarkUp box's diagonal, centre + min to centre + max, the segment 0x70F300 JumpQuery_TestArcMarkup sweeps for it
    // (0x706770 MarkUp_BuildBoxDiagonal_guess) [O: decomp; I: the bound]
    if (q.strict && only < 0 && best.markup < 0 && !record.empty()) {
        uint64_t present = 0;
        for (const auto& m : col_.markup) {
            if (m.type >= 64 || m.points.empty()) continue;
            vec2 lo = xy(m.points.front()), hi = lo;
            for (const vec3& p : m.points) lo = glm::min(lo, xy(p)), hi = glm::max(hi, xy(p));
            if (collision::mud(m) & 0x100000u) lo = xy(m.centre + m.boxMin), hi = xy(m.centre + m.boxMax);
            if (glm::any(glm::greaterThan(glm::min(lo, hi) - kSweepPad, sHi)) || glm::any(glm::lessThan(glm::max(lo, hi) + kSweepPad, sLo)))
                continue;
            present |= uint64_t(1) << m.type;
        }
        for (int type = 1; type < 64 && !q.unknown; ++type) {
            if (!(present >> type & 1)) continue;
            if (type == 1 || type == 2 || type == 13 || type == 14 || type == 9 || type == 15 || type == 4 || type == 5 || type == 6 ||
                (type >= 16 && type <= 20))
                continue;
            if (!recordGate(q.recordTypes, q.recordFlags, type)) continue;
            if (std::any_of(record.begin(), record.end(), [&](const ClassEntry& e) { return entryGate(e, type); })) q.unknown = true;
        }
    }
    if (best.markup < 0) best.frames = 0;
    return best;
}

vec3 Player::markupVelocity(int li, int seg, vec3 at) const {
    const auto& m = col_.markup[size_t(li)];
    if (m.velocity.size() != m.points.size() || size_t(seg) + 1 >= m.points.size()) return vec3(0);
    const vec3 a = m.points[size_t(seg)], ab = m.points[size_t(seg) + 1] - a;
    const float ll = glm::dot(ab, ab), u = ll > 1e-6f ? std::clamp(glm::dot(at - a, ab) / ll, 0.0f, 1.0f) : 0.0f;
    return glm::mix(m.velocity[size_t(seg)], m.velocity[size_t(seg) + 1], u);
}

// The sweep 0x70F300 JumpQuery_TestArcMarkup meets a markup that has an owner in the owner's frame: the velocity of the candidate segment's
// point (0x5D75B0 Instance_GetSegmentPointVelocity, units per 30 Hz frame; one faster than 500 is skipped) comes off the query's arc velocity and,
// times the query's +0xD0 ownerVelocityScale (0 for the ground jumps, 6 / 10 / 14 for the hang jumps q7 / q8, q9, q10), off its
// start, so the jump meets where the markup will be [O: decomp 0x70F6F1..0x70F795 in JumpQuery_TestArcMarkup, lara.drm query records]. Ours does
// so for the queries whose flight does not ride its target (`ownFrame`: the aimed ground jumps, aimGroundJump), per
// markup with the velocity of its first segment's midpoint (Markup::velocity, per second) [I: tru.exe per candidate
// segment]; the others meet a moving markup where it is, since ours flies them in the target's frame from the take-off
// on (HangJump, rideFrame) [I]. The wall-side test keeps her own motion (OU-PLY-014's reading of 0x6FC6B0 Markup_TestApproachSide [I]). The
// earliest hit of the static and the moving markup counts.
Player::JumpTarget Player::ledgeOnArc(const JumpQuery& q) const {
    if (!q.ownFrame) return ledgeOnArcIn(q, -2);
    JumpTarget best = ledgeOnArcIn(q, -1);
    for (size_t li = 0; li < col_.markup.size(); ++li) {
        const auto& m = col_.markup[li];
        if (m.velocity.empty() || m.points.size() < 2 || int(li) == s_.ledge) continue;
        const vec3 vm = markupVelocity(int(li), 0, 0.5f * (m.points[0] + m.points[1])) / 30.0f;
        if (glm::length(vm) > 500.0f) continue;
        JumpQuery r = q;
        r.v -= vm, r.frameVel = vm;
        const JumpTarget j = ledgeOnArcIn(r, int(li));
        q.unknown = q.unknown || r.unknown;
        if (j.markup >= 0 && (best.markup < 0 || j.frames < best.frames)) best = j;
    }
    return best;
}

// A standing jump at a high ledge in front of her [O: tru.exe under Wine, l4_temple, Lara teleported to rest facing
// the ledge, then the jump key; openunderworld-work/ledgecatch, runjump]: S248 runs q2, whose class record (above,
// ledgeOnArc's `record`) took ledges 782 and 830 over her feet from 100..424 out of their line but none from 425
// (no candidate reaches the class tests there), 892 and 907 ones from 100 but not from 125 / 200 (above the box's 885:
// only the capsule round the hands' apex, root + 707.27, takes them), a 1233 one from nowhere. A hit makes S278 go to
// S289, whose ledge class (0x728650 Ledge_ClassifyMarkup: the floor 94.8 out below it) picks S535 for classes 0 / 2 / 12 and the hurdle
// attaches for 5 / 6 / 7 (S958 / S959 / S957: ledges up to the bands' top, 635.27, are hurdled: a 610 one
// hurdle_ground_attach_high) [O-data]. S535 is no ballistic arc: her root rushes straight, at a constant speed
// whatever the distance, for 11 ticks of 60 Hz to 113.8 out of the line and 604.2 under it, then blends into the hang
// (root 161 out, 506 under) over 0.15 s. Ours: q2's class hit above kBand3, the hang clear, a straight 11/60 s leap
// onto the hang pose (HangJump with the standing air clip), then the attach [I: one leg instead of the rush and blend].
bool Player::standJumpToLedge() {
    constexpr float kStandLeap = 11.0f / 60.0f, kHangTarget = 505.69f;
    if (s_.regrabCooldown > 0) return false;
    JumpQuery q; // q2: 48.04 up a 30 Hz frame from 300 over the root, cone 120 degrees, coming down
    q.start = s_.pos + vec3(0, 0, 300.0f), q.hang = s_.pos + vec3(0, 0, kHangTarget), q.root = s_.pos;
    q.v = vec3(0, 0, 48.04f), q.dir = xy(forward()), q.cone = glm::radians(120.0f), q.falling = true, q.base = s_.pos;
    q.record = JumpRecord::Ground, q.classify = true; // record 0x2AB8C, +0x2C 0x18D0
    q.minZ = s_.pos.z + kBand3;
    const JumpTarget best = ledgeOnArc(q);
    if (best.markup < 0 || col_.markup[size_t(best.markup)].type != 1) return false; // S535 rushes onto a hang
    s_.ledge = best.markup, s_.ledgeSeg = best.seg, s_.ledgeT = best.t, s_.ledgeSide = best.side, s_.polePara = false;
    s_.vel = (attachPose(best.markup, best.seg, best.t, best.side).first - s_.pos) / kStandLeap;
    s_.flight = kStandLeap;
    s_.state = State::HangJump;
    return true;
}

// The flight onto the HangJump target, as tru.exe's jump-to-target solver 0x73EDC0 Player_ReaimJumpToTarget aims it: v = (target - pos -
// g t^2 / 2) / t, the root arriving exactly on the target's hang pose after t. The take-off vertical speed is the jump
// query's (q10 up 75.85, q7 / q8 sideways 34.77, q9 back 42.54 a frame) and t when that rise and fall reaches the
// target's height. Side leaps use the query's reach and minimum duration. The legacy launches below
// still approximate the arc for an elevated target [I].
void Player::launchHangJump(float vz) {
    const auto& target = col_.markup[size_t(s_.ledge)];
    if (target.type == 13) {
        // As on ground jumps, aim the root (not the hands) at the perch after
        // the take-off clip turns Lara. [I] Use the query's hit time for flight.
        const vec3 hit = pointOn(target, s_.ledgeSeg, s_.ledgeT);
        const vec3 goal = hit + markupVelocity(s_.ledge, s_.ledgeSeg, hit) * s_.flight;
        s_.vel = aimVelocity(s_.vel, s_.pos, goal, s_.flight, t_.gravity);
        return;
    }
    const vec3 goal = target.type == 9 ? ladderCatch(s_.ledge, s_.ledgeSeg)
                                       : attachPose(s_.ledge, s_.ledgeSeg, s_.ledgeT, s_.ledgeSide).first;
    const vec3 delta = goal - s_.pos;
    const float g = t_.gravity;
    const float vq = vz > 0                         ? vz
                     : s_.clip == "ledgeb_jump_up"   ? t_.hangJumpUpVz
                     : s_.clip == "ledgeb_jump_back" ? t_.hangJumpBackVz
                     : s_.clip.starts_with("ledgeb_jump_right") ? t_.hangJumpSideVz
                     : s_.clip.starts_with("ladder_jump_")      ? t_.ladderJumpVz
                     : s_.clip == "Wall_hug_Jump_Up_Twist"      ? t_.wallHugTwistVz
                     : s_.clip.starts_with("Wall_Hug_")         ? t_.wallHugJumpVz : 0.0f;
    if (s_.clip.starts_with("ledgeb_jump_right") && (s_.jumpQuery == 7 || s_.jumpQuery == 8)) {
        if (const auto* side = anims_.traversalQuery(s_.jumpQuery)) {
            s_.flight = refinedFlightTime(delta, vq, g, side->flight);
            s_.vel = jumpVelocity(delta, s_.flight, g);
            return;
        }
    }
    float time = -1;
    vz = vq;
    if (const float disc = vq * vq - 2 * g * delta.z; vq > 0 && disc >= 0)
        time = (delta.z > 0 ? vq - std::sqrt(disc) : vq + std::sqrt(disc)) / g;
    if (time <= 1e-3f) {
        vz = std::sqrt(2 * g * (std::max(delta.z, 0.0f) + t_.hangJumpApex));
        time = (vz + std::sqrt(vz * vz - 2 * g * delta.z)) / g;
    }
    s_.vel = vec3(xy(delta) / time, vz);
    s_.flight = time;
}

// Hanging from a horizontal pole (markup 4 / 6), perpendicular (facing across it) or parallel (facing along it,
// polePara). lara.drm anim requests [O]: idles 1356 HPole_idleHangPerp / 194 hpole_IdleHangPara; turns 1351
// Hpole_PerptoPara, 1350 Hpole_ParatoPerp, 1352 Hpole_Perpturn180, 1349 Hpole_Paraturn180; hand over hand 1338
// HPole_ParaForward_trans, 1342 HPole_ParaForward, 1340 / 1341 HPole_ParaForward_to_idle_L_hand / _R_hand; swing 1354
// HPole_StartSwing (= phase requests 1312 + 1311), 1355 HPole_swing (= phases 1320 / 1319 / 1318 / 1317: 7 / 5 / 19 /
// 10 frames), 1330 Hpole_startswing_endA, 1333 / 1332 / 1331 Hpole_swingstopA / B / C, 1329 Hpole_swingreverseA; flings
// 1308 / 1309; drops 1361 / 1362. The state chart picks them from the stick's orientation against the hang's (its
// conditions 0x195 / 0x196, values 450-453: two perpendicular, two parallel); the swing is these clips alone (no
// physics conditions on the swing states). Which stick angle selects which, and the stop clip by the phase the loop
// is released in (the clip whose first pose matches that phase's end: B after phase 2, C after 3, A after 4), are [I].
void Player::pole(vec2 move, bool jumpPressed, bool dropPressed, float dt) {
    if (s_.ledge < 0 || size_t(s_.ledge) >= col_.markup.size()) { s_.takeOffWait = 0; startFall(s_.vel); return; }
    const auto& m = col_.markup[size_t(s_.ledge)];
    const std::string clip = s_.clip;
    const bool attaching = clip == "Hpole_perp_attach_M" || clip == "Hpole_para_attach_S";
    const bool turning = clip == "Hpole_PerptoPara" || clip == "Hpole_ParatoPerp" || clip == "Hpole_Paraturn180" ||
                         clip == "Hpole_swingreverseA";
    if (dropPressed && !turning) {
        s_.takeOffWait = 0;
        const bool para = s_.polePara;
        s_.regrabCooldown = 0.4f;
        const int from = s_.ledge;
        startFall(vec3(0));
        s_.droppedPole = from;
        play(para ? "Hpole_detach_dropPara" : "Hpole_detach_dropPerp", false);
        return;
    }
    // T1224 -> S662. Graph 113 queues the rest of the current swing, even on a tap.
    // 1311 carries through 1320 and 1319 to 1346; 1319 goes straight to 1346.
    // The other loop phases wait for the end of 1320, then 1364. Neither restarts the swing.
    const bool start = clip == "HPole_StartSwing", loop = clip == "HPole_swing";
    constexpr float phase1 = 7 / 30.0f, phase2 = 12 / 30.0f;
    if (jumpPressed && (loop || (start && s_.clipTime - s_.clipStart >= 40.0 / 60))) {
        // S659 (the first 40 ticks of 1312) still takes T1210 -> S664.
        if (const auto* c = anims_.find(clip); c && s_.takeOffWait <= 0) {
            const double phase = std::fmod(s_.clipTime, c->durationSeconds());
            s_.takeOffWait = start || (phase >= phase1 && phase < phase2) ? phase2 : phase1;
        }
    }
    const bool flip = clip == "HPole_JumpToHPole1" || clip == "hpole_perp_swing_off";
    bool flinging = flip || clip == "hpole_perp_fling" || clip == "hpole_para_fling";
    if (jumpPressed && !turning && !attaching && !flinging && s_.takeOffWait <= 0) {
        if ((clip == "HPole_idleHangPerp" || clip == "hpole_IdleHangPara") && glm::length(move) <= 0.5f) { // onto the top
            s_.state = State::Perch;
            play(s_.polePara ? "hpole_para_to_perch" : "hpole_to_perch", false);
            return;
        }
        // S663 (req 1309) inherits q32 and schedule 596 from S666.
        // Action 423 runs the search before entry (0x75EA50, 0x7296C0).
        if (s_.polePara) {
            if (const auto* q = anims_.traversalQuery(32); q &&
                jumpToPole(markupSearch(*q, false, s_.yaw, true), 32, "hpole_para_fling")) return;
        }
        play(s_.polePara ? "hpole_para_fling" : "hpole_perp_fling", false);
        flinging = true;
    }
    if (flinging) {
        s_.pos += toWorld(advanceClip(dt));
        if (clipDone()) {
            // S662 and S664 both leave at AnimationEnded. Node 153 tests native 25
            // (0x6E9A10, q17) to pick 73 -> 47 instead of the ordinary 46 -> 47.
            s_.jumpQuery = flip ? 17 : 32;
            s_.jumpTime = 0, s_.aimMarkup = -1, s_.jumpAimed = false;
            poleFling();
            const char* air = flip ? "ng_inair_hpoleflip_stage1" : "NG_InAir_Feet_Forward_stage1";
            // Both S305 (pole) and S296 (ledge) fit request 73 to the target time
            // (+0x77c). The GOG stream-swing traces play at 21/10.3145 and 21/13.0816.
            const auto* anim = flip && s_.flight > 0 ? anims_.find(air) : nullptr;
            play(air, false, anim ? float(anim->durationSeconds() / s_.flight) : 1.0f);
        }
        return;
    }
    // tru.exe under Wine: the catch hands over to the idle hang (input taken again) 0.62-0.85 s after it (three jump
    // grabs on l4_traprooms 1336); the 1.5 s attach clip is cut there.
    if (attaching && s_.clipTime < kPoleAttachIdle && !clipDone()) { advanceClip(dt); placeOnLedge(); return; }
    if (attaching) play(s_.polePara ? "hpole_IdleHangPara" : "HPole_idleHangPerp", true);
    const vec3 perpOff = anims_.poleHandOffset, paraOff = anims_.poleParaHandOffset;
    if (turning) { // the clip's root turn from climbYawFrom; the hands stay on the axis, their offset blending pose to pose
        const anim::Clip* c = anims_.find(clip);
        advanceClip(dt);
        const double dur = c ? c->durationSeconds() : 0;
        const float u = dur > 0 ? float(std::min(1.0, s_.clipTime / dur)) : 1.0f, k = s_.mirror ? -1.0f : 1.0f;
        s_.yaw = wrapAngle(s_.climbYawFrom + (c ? k * (rootYaw(*c, s_.clipTime, false) - rootYaw(*c, 0, false)) : 0.0f));
        const vec3 to = s_.polePara ? paraOff : perpOff;
        const vec3 from = clip == "Hpole_PerptoPara" ? perpOff : clip == "Hpole_ParatoPerp" ? paraOff : to;
        s_.pos = pointOn(m, s_.ledgeSeg, s_.ledgeT) - rotYaw(s_.yaw, glm::mix(from, to, u));
        if (!clipDone()) return;
        placeOnLedge();
        if (clip == "Hpole_swingreverseA") play("HPole_swing", true);
        else play(s_.polePara ? "hpole_IdleHangPara" : "HPole_idleHangPerp", true);
        return;
    }
    // Turn into the hang (para, side): the clip turns the root; mirrored when it turns the other way (half turns: as is).
    const auto turn = [&](std::string_view c, bool para, float side) {
        const float from = s_.yaw, to = attachPose(s_.ledge, s_.ledgeSeg, s_.ledgeT, side, para).second;
        const anim::Clip* cl = anims_.find(c);
        const float by = cl ? rootYaw(*cl, cl->durationSeconds(), false) - rootYaw(*cl, 0, false) : 0.0f;
        const float want = wrapAngle(to - from);
        s_.polePara = para, s_.ledgeSide = side;
        s_.climbYawFrom = from, s_.climbYawTo = to;
        // tru.exe under Wine (l3_main_hall 948): across -> along turns her in 0.30 s, not Hpole_PerptoPara's 1.5 s
        play(c, false, c == "Hpole_PerptoPara" ? kPerpToParaRate : 1.0f, std::abs(std::abs(by) - kPi) > 0.3f && (want > 0) != (by > 0));
    };
    const vec2 dir = segDir(m, s_.ledgeSeg), n(-dir.y, dir.x), f = xy(forward());
    const float mag = glm::length(move);
    const float fwd = mag > 0.5f ? glm::dot(move, f) / mag : 0.0f;
    const float along = mag > 0.5f ? glm::dot(move, dir) / mag : 0.0f, across = mag > 0.5f ? glm::dot(move, n) / mag : 0.0f;
    if (!s_.polePara) {
        if (start || loop) {
            const anim::Clip* c = anims_.find(clip);
            const double t0 = s_.clipTime;
            advanceClip(dt);
            const double t1 = s_.clipTime;
            if (s_.takeOffWait > 0) {
                if (start && clipDone()) {
                    play("HPole_swing", true);
                    s_.clipStart = s_.clipTime = 0; // queued 1320 begins at phase zero
                } else if (loop && c) {
                    const double phase = std::fmod(t0, c->durationSeconds());
                    if (phase < s_.takeOffWait && phase + t1 - t0 >= s_.takeOffWait) {
                        play(s_.takeOffWait == phase2 ? "HPole_JumpToHPole1" : "hpole_perp_swing_off", false);
                        s_.takeOffWait = 0;
                    }
                }
            } else if (start) {
                constexpr double kPhase1 = 0.7; // HPole_StartSwing_Phase1: 21 frames; its end pose starts Hpole_startswing_endA
                if (fwd <= 0.7f && t0 < kPhase1 && t1 >= kPhase1) play("Hpole_startswing_endA", false);
                else if (clipDone()) play(fwd > 0.7f ? "HPole_swing" : "Hpole_swingstopA", fwd > 0.7f);
            } else if (c) {
                const double D = c->durationSeconds(), p0 = std::fmod(t0, D), p1 = p0 + (t1 - t0);
                if (fwd < -0.7f && p1 >= D) turn("Hpole_swingreverseA", false, -s_.ledgeSide);
                else if (fwd <= 0.7f)
                    for (const auto& [b, stop] : {std::pair{12 / 30.0, "Hpole_swingstopB"}, {31 / 30.0, "Hpole_swingstopC"}, {D, "Hpole_swingstopA"}})
                        if (p0 < b && p1 >= b) { play(stop, false); break; }
            } else if (fwd <= 0.7f) {
                play("Hpole_swingstopA", false);
            }
            placeOnLedge();
            return;
        }
        const bool settling = clip == "Hpole_swingstopA" || clip == "Hpole_swingstopB" || clip == "Hpole_swingstopC" ||
                              clip == "Hpole_startswing_endA";
        if (settling && !clipDone()) {
        } else if (fwd > 0.7f) {
            play("HPole_StartSwing", false);
        } else if (std::abs(along) > 0.7f) {
            turn("Hpole_PerptoPara", true, along > 0 ? 1.0f : -1.0f);
            return;
        } else {
            play("HPole_idleHangPerp", true);
        }
        advanceClip(dt);
        placeOnLedge();
        return;
    }
    const auto stroke = [](std::string_view name) {
        return name == "HPole_ParaForward_trans" || name == "HPole_ParaForward" || name == "HPole_ParaForward_fast";
    };
    const bool moving = stroke(clip);
    const bool stopping = clip == "HPole_ParaForward_to_idle_L_hand" || clip == "HPole_ParaForward_to_idle_R_hand" ||
                          clip == "Hpole_para_attach_S";
    // The stop leads with the hand that is behind: the left one in the first half of the hand-over-hand cycle [I].
    const auto stop = [&] {
        const anim::Clip* c = anims_.find(s_.clip);
        const bool firstHalf = !c || s_.clip == "HPole_ParaForward_trans" || std::fmod(s_.clipTime, c->durationSeconds()) < c->durationSeconds() / 2;
        play(firstHalf ? "HPole_ParaForward_to_idle_L_hand" : "HPole_ParaForward_to_idle_R_hand", false);
    };
    // Pole_MarkupLookahead (0x733A70) accepts a connected pole (MUD 0x0A000000).
    // 0x5CFB0D tests the ends within 20; restrict this to straight continuations [I].
    const auto continuation = [&]() {
        const vec3 tip = s_.ledgeSide > 0 ? m.points.back() : m.points.front();
        float nearest = 20 * 20;
        std::pair<int, float> next{-1, 0};
        for (size_t i = 0; i < col_.markup.size(); ++i) {
            const auto& p = col_.markup[i];
            if (!isPole(p) || &p == &m || p.points.size() < 2) continue;
            for (bool reverse : {false, true}) {
                const vec3 gap = (reverse ? p.points.back() : p.points.front()) - tip;
                const float d2 = glm::dot(gap, gap);
                if (d2 >= nearest) continue;
                const int seg = reverse ? int(p.points.size()) - 2 : 0;
                if (segLen(p, seg) < 1e-4f || glm::dot(f, segDir(p, seg)) * (reverse ? -1 : 1) < 0.99f) continue;
                nearest = d2;
                next = {int(i), reverse ? -1.0f : 1.0f};
            }
        }
        return next;
    };
    int endSeg = s_.ledgeSeg;
    float endT = s_.ledgeT;
    const bool atEnd = moveAlong(m, endSeg, endT, s_.ledgeSide);
    if (fwd > 0.7f && (!atEnd || continuation().first >= 0)) {
        // S651 -> S650 (T1192/1197): action 41 pressed (0x760C40; DTP 47 A125, Interact),
        // node 5, request 1339. T1194/1195 queue one more cycle in the last eight frames;
        // without it T1193/1196 return to the normal stroke. Holding is not a second press.
        auto& interact = s_.buttons.interact;
        if (clip == "HPole_ParaForward_fast") {
            const auto* c = anims_.find(clip);
            if (interact.pressed() && c && std::round((c->durationSeconds() - s_.clipTime) * 30) <= 8) {
                interact.take();
                s_.fastAgain = true;
            }
            if (clipDone()) {
                if (s_.fastAgain) s_.clipTime = 0; // self-transition: loop without replaying the lead
                else play("HPole_ParaForward", true);
                s_.fastAgain = false;
            }
        } else if (moving) {
            const bool trans = clip == "HPole_ParaForward_trans";
            if (interact.pressed() && anims_.find("HPole_ParaForward_fast")) {
                interact.take();
                s_.fastAgain = true;
            }
            // Node 5 queues 1339 behind the 1338 start (Play flags 4), but interrupts 1343.
            if (!trans || clipDone()) {
                if (s_.fastAgain) play("HPole_ParaForward_fast", false);
                else if (trans) play("HPole_ParaForward", true);
                s_.fastAgain = false;
            }
        } else play("HPole_ParaForward_trans", false);
    } else if (moving) {
        stop();
    } else if (stopping && !clipDone()) {
    } else if (fwd < -0.7f) {
        turn("Hpole_Paraturn180", true, -s_.ledgeSide);
        return;
    } else if (std::abs(across) > 0.7f) {
        turn("Hpole_ParatoPerp", false, across > 0 ? 1.0f : -1.0f);
        return;
    } else {
        play("hpole_IdleHangPara", true);
    }
    const vec3 d = toWorld(advanceClip(dt));
    // HangGrip_ProjectRootMotion (0x7084B6) promotes the secondary line mid-stroke.
    float remaining;
    if (moveAlong(m, s_.ledgeSeg, s_.ledgeT, glm::dot(xy(d), dir), &remaining) && stroke(s_.clip)) {
        const auto [next, side] = continuation();
        if (next < 0 || remaining * s_.ledgeSide <= 0) stop();
        else {
            const auto& p = col_.markup[size_t(next)];
            s_.ledge = next;
            s_.ledgeSide = side;
            s_.ledgeSeg = side > 0 ? 0 : int(p.points.size()) - 2;
            s_.ledgeT = side > 0 ? 0 : segLen(p, s_.ledgeSeg);
            moveAlong(p, s_.ledgeSeg, s_.ledgeT, std::abs(remaining) * side);
        }
    }
    placeOnLedge();
}

// The leap off a pole after the fling clip (and the pole-top jumps forward / back, q33 / q34). tru.exe under Wine flies
// her onto what lies ahead, re-aimed by its solver 0x73EDC0 Player_ReaimJumpToTarget (v = (target - pos - g t^2 / 2) / t) [O]: l4_traprooms
// 1336 -> pole 1337 (1264 ahead, same height; presses 1.6 s and 2.8 s into the swing, identical flights): caught 242
// short of it and 357 below, 23.5 frames after leaving, 52.10 up a 30 Hz frame; l3_main_hall pole 948 -> ledge 946
// (1052 ahead, 152 under the axis, the edge of a platform): she lands on the edge 23.0 frames after leaving, (35.9
// forward, 74.1 up) a frame. Ours: the nearest pole or ledge ahead (300..poleFlingReach out, +-300 aside, +-500 height,
// crossing the heading), reached kFlingFrames after leaving [I: one time fits both samples within half a frame; the
// fling query q32's sweep does not]: a pole's hang (HangJump; the root on the hang pose, so the catch has no jump [I]),
// a ledge with a floor on top: the ledge's own point at the floor's height [O: polefid2/mhsw.txt, the launch (35.87,
// 74.1) a frame from (2850.33, -416.17) solves 0x73EDC0 Player_ReaimJumpToTarget's v = (target - pos - g t^2 / 2) / t for l3_main_hall ledge
// 946's point (3678.41, -230.93; ours 2094.6, 1708.6) at t = 23.09 frames to 0.2 units; she touches down 3.3 short of
// it, the next tick would be under the floor, and comes to rest on the line, 3678.41], where she lands when the flight
// time runs out (State::Jump, flight); a ledge without one: its hang [I]. Nothing ahead: q33 as it is (73.72 forward,
// 52.10 up a frame) [O].
void Player::poleFling(float dirSign) {
    const vec3 from = pointOn(col_.markup[size_t(s_.ledge)], s_.ledgeSeg, s_.ledgeT);
    const vec2 f = xy(forward()) * dirSign;
    int bestLi = -1, bestSeg = 0;
    float bestT = 0, bestSide = 1, bestFw = 1e30f;
    std::optional<vec3> landAt;
    for (size_t li = 0; li < col_.markup.size(); ++li) {
        const auto& m = col_.markup[li];
        const bool pole = isPole(m);
        if ((!pole && m.type != 1) || int(li) == s_.ledge) continue;
        for (int si = 0; size_t(si) + 1 < m.points.size(); ++si) {
            const vec2 dir = segDir(m, si), n(-dir.y, dir.x);
            if (std::abs(glm::dot(n, f)) < 0.7f) continue; // it must cross the heading
            const float t = std::clamp(glm::dot(xy(from - m.points[size_t(si)]), dir), 0.0f, segLen(m, si));
            const vec3 p = pointOn(m, si, t), rel = p - from;
            const float fw = glm::dot(xy(rel), f), lat = glm::dot(xy(rel), vec2(f.y, -f.x));
            if (fw < 300 || fw > t_.poleFlingReach || std::abs(lat) > 300 || std::abs(rel.z) > 500 || fw >= bestFw) continue;
            // poles: hang facing on; ledges: her side of the wall (out = n * side towards her)
            const float side = (glm::dot(n, f) > 0) == pole ? 1.0f : -1.0f;
            std::optional<vec3> land;
            if (!pole) {
                const vec2 inward = -n * side;
                const vec3 in = p + vec3(inward * t_.radius, 0);
                // [I] Check the standing clearance as for a pull-up. The narrow lip of l2_junglehub 860
                // registers as floor on the point test, but her root would land inside the wall above it.
                if (const auto g = col_.groundProbe(in + vec3(0, 0, 100), 150);
                    g && g->normal.z >= t_.minFloorNormalZ && std::abs(g->point.z - p.z) < 50 &&
                    ledgeRoomClass(col_, p, vec3(inward, 0)) == 2) {
                    // the ledge's point, moved in to where our collision's top begins (it can start a unit or two
                    // inside the markup line) at that floor's height [I: the inset]
                    for (float d = 0; d <= t_.radius; d += 1) {
                        const vec3 q = p + vec3(inward * d, 0);
                        if (const auto h = col_.groundProbe(q + vec3(0, 0, 100), 150); h && std::abs(h->point.z - p.z) < 50) {
                            land = vec3(xy(q), h->point.z);
                            break;
                        }
                    }
                } else if (!openBelow(col_, m, si, t, side)) continue;
            }
            bestFw = fw, bestLi = int(li), bestSeg = si, bestT = t, bestSide = side, landAt = land;
        }
    }
    s_.regrabCooldown = 0.3f;
    s_.fallStartZ = s_.pos.z;
    if (bestLi < 0) {
        s_.ledge = -1;
        s_.flight = 0;
        // S663/S664 share S666's q32. Its sweep (+8) travels at 47.41/frame;
        // the release (+0x14, 0x727F8E) starts at 18.96. A targetless S664
        // in the GOG p150 and swingpole-fast traces leaves at 568.9 units/s.
        const auto* q = s_.clip == "hpole_perp_fling" || s_.clip == "hpole_para_fling" ? anims_.traversalQuery(32) : nullptr;
        s_.vel = q ? vec3(f * q->flight.v0.y, q->flight.v0.z) * 30.0f : vec3(f * kFlingForward, kFlingUp);
        s_.state = State::Jump;
        return;
    }
    const float time = kFlingFrames / 30.0f;
    if (landAt) {
        s_.ledge = -1;
        s_.vel = jumpVelocity(*landAt - s_.pos, time, t_.gravity);
        s_.climbTo = *landAt, s_.flight = time; // State::Jump lands her there when the time runs out
        s_.jumpAimed = true;                    // a markup target: no wall jump (chart cond 0x262)
        s_.state = State::Jump;
        return;
    }
    s_.vel = jumpVelocity(attachPose(bestLi, bestSeg, bestT, bestSide).first - s_.pos, time, t_.gravity);
    s_.flight = time;
    s_.ledge = bestLi, s_.ledgeSeg = bestSeg, s_.ledgeT = bestT, s_.ledgeSide = bestSide, s_.polePara = false;
    s_.state = State::HangJump;
}

// On top of a pole (State::Perch with a pole as `ledge`), lara.drm's state chart [O]: from the idle hang, jump with the
// stick neither along nor across (T1231 / T1235) climbs onto it (hpole_to_perch, along it hpole_para_to_perch, which
// turns her square to it); on top (S668 hpole_perch_ready) the stick across leans into the jump (S689 / S688 loop
// hpole_perch_Jump_forward_Antic / _back_Antic) and jump leaps forward / back (q33 / q34: 73.72 out + 52.10 up a 30 Hz
// frame, aimed as the fling), jump with the stick along it leaps that way (hpole_perch_Jump_left / _right,
// q69 / q70: 45 out + 70 up after the clip's quarter turn), jump alone straight up (hpole_perch_Jump_up, launched ~1240 up a second after its 34-tick clip, Wine);
// drop lowers her back onto the hang (hpole_perch_fall_to_hpole). The stick bands (45 degrees) are [I].
// Wine (l4_traprooms 1336): her root ends 19.9 over the axis (hpole_to_perch: 638.4 up from the hang, 619.4 hands).
void Player::poleTop(vec2 move, bool jumpPressed, bool dropPressed, float dt) {
    const std::string clip = s_.clip;
    if (clip == "hpole_perch_to_top_run" || clip == "hpole_perch_to_top_run_right") {
        // S677 / S687, T1285 and T1286. The jump transition can interrupt the animated
        // turn. In PC b20_top_jump_right the button is down at 304..308. The turn
        // starts at 301 and hands over to S913 at 321. Uninterrupted it ends at 342.
        const auto& line = col_.markup[size_t(s_.ledge)];
        const bool left = clip == "hpole_perch_to_top_run";
        const float side = left ? -s_.ledgeSide : s_.ledgeSide;
        auto& jump = s_.buttons.jump;
        const auto* turn = anims_.find(clip);
        if (turn && jumpPressed) jump.buffer = float(turn->durationSeconds());
        if (dropPressed) {
            jump.take();
            s_.yaw = s_.climbYawFrom;
            play("hpole_perch_fall_to_hpole", false);
            return;
        }
        const bool acceptsJump = anims_.criticalEndFrames.contains(clip)
                                     ? anims_.settleReleased(clip, s_.clipTime)
                                     : s_.clipTime >= 10.0 / 30; // PC interrupt frame, both directions
        if (turn && s_.clipTime + dt < turn->durationSeconds() && !(acceptsJump && jump.buffered())) {
            s_.pos += advanceRoot(dt);
            return;
        }
        const auto grip = closestOn(line, s_.pos);
        if (grip.seg < 0) { startFall(s_.vel); return; }
        s_.ledgeSeg = grip.seg, s_.ledgeT = grip.t, s_.ledgeSide = side;
        s_.yaw = yawOf(segDir(line, grip.seg) * side);
        s_.state = State::Beam;
        s_.balance = {};
        s_.beamStopped = false;
        const bool queued = jump.buffered();
        jump.take();
        if (queued && startBeamJump(move, beamRemaining(line, grip.seg, grip.t, side))) {
            advanceClip(dt);
            return;
        }
        s_.pos = grip.q;
        play("bbeam_walk", true);
        return;
    }
    if (clip == "hpole_to_perch" || clip == "hpole_para_to_perch" || clip == "hpole_perch_fall_to_hpole") {
        s_.pos += advanceRoot(dt);
        if (!clipDone()) return;
        s_.polePara = false;
        if (clip != "hpole_perch_fall_to_hpole") {
            const vec2 dir = segDir(col_.markup[size_t(s_.ledge)], s_.ledgeSeg);
            s_.ledgeSide = glm::dot(xy(forward()), vec2(-dir.y, dir.x)) >= 0 ? 1.0f : -1.0f; // the hang under her facing
            play("hpole_perch_ready", true);
            return;
        }
        s_.state = State::PoleHang;
        play("HPole_idleHangPerp", true);
        placeOnLedge();
        return;
    }
    if (dropPressed) {
        play("hpole_perch_fall_to_hpole", false);
        return;
    }
    const float mag = glm::length(move), a = mag > 0.5f ? wrapAngle(yawOf(move) - s_.yaw) : 0.0f;
    const bool fwd = mag > 0.5f && std::abs(a) < kPi / 4, back = mag > 0.5f && std::abs(a) > 3 * kPi / 4;
    if (jumpPressed) {
        s_.regrabCooldown = 0.3f;
        s_.fallStartZ = s_.pos.z;
        if (fwd || back) {
            play(fwd ? "hpole_perch_Jump_forward" : "hpole_perch_Jump_back", false);
            // The perch's q33/q34 search starts on the pole. A ledge high on the same face can precede
            // a lower, slightly closer one on the arc (l2_cliffclimb 917 above 942). PC q33 takes S673
            // before S296, then catches 917 in S533. Keep the selected grip through the take-off clip.
            if (const auto* profile = anims_.traversalQuery(fwd ? 33 : 34)) {
                const auto found = markupSearch(*profile, false, yawOf(move), true);
                const auto& j = found.target;
                // The chapel has two upper bars with one ID. q33 picks the nearer bar even
                // when it sits above the free fling's height limit. Keep its exact segment.
                if (found.known && j.markup >= 0 && j.frames > 0 &&
                    (col_.markup[size_t(j.markup)].type == 1 || (fwd && isPole(col_.markup[size_t(j.markup)])))) {
                    s_.jumpQuery = profile->id;
                    s_.ledge = j.markup, s_.ledgeSeg = j.seg, s_.ledgeT = j.t, s_.ledgeSide = j.side;
                    s_.polePara = false;
                    s_.flight = j.frames / 30.0f;
                    s_.vel = vec3(0);
                    s_.state = State::HangJump;
                    return;
                }
            }
            poleFling(fwd ? 1.0f : -1.0f);
            return;
        }
        s_.ledge = -1;
        s_.state = State::Jump;
        if (mag > 0.5f) {
            s_.vel = vec3(move / mag * (45.0f * 30.0f), 70.0f * 30.0f);
            play(a > 0 ? "hpole_perch_Jump_left" : "hpole_perch_Jump_right", false);
        } else {
            // Wine (l4_traprooms pole 1336, polefid2-style take tr_pole_top_jump_up): S676's clip plays 34 ticks, then the launch is
            // 1153.6 up a second on the first air sample (apex 147 over the root on top: 1239.5 at the launch a tick earlier; q35's 53.73 a
            // frame is not what flies) [O-runtime]
            // She also ends 82..90 units BEHIND her facing in the traces (Wine: 26.5 at the clip's tick 16 / 20, 37.5 on the first air tick,
            // 27 more over the next 11 ticks, then none; the pole top is a different place in each take): the pole pushing her off, [I: the cause
            // is not traced]. Ours: 180 a second back through the ~0.5 s of flight (the same 90), so she does not drop back onto the pole top.
            s_.vel = vec3(-xy(forward()) * 180.0f, 1239.5f);
            play("hpole_perch_Jump_up", false);
        }
        return;
    }
    if (mag > 0.5f && !fwd && !back) {
        // S668 T1248/1260, T1247/1261. A simultaneous side leap uses q69/70 above.
        const auto turn = a > 0 ? "hpole_perch_to_top_run" : "hpole_perch_to_top_run_right";
        // 0x7642C0 uses the first segment's pitch even if the current grip is on a later segment.
        const auto& line = col_.markup[size_t(s_.ledge)];
        if (line.points.size() < 2) { startFall(s_.vel); return; }
        const auto delta = line.points[1] - line.points[0];
        if (anims_.find(turn) && std::abs(std::atan2(delta.z, glm::length(xy(delta)))) <= glm::radians(40.0f)) {
            s_.climbYawFrom = s_.yaw;
            s_.buttons.jump.take();
            play(turn, false);
            s_.pos += advanceRoot(dt);
            return;
        }
    }
    play(fwd ? "hpole_perch_Jump_forward_Antic" : back ? "hpole_perch_Jump_back_Antic" : "hpole_perch_ready", true);
    advanceClip(dt);
}

// Ground jumps at a ledge: the take-off state's jump query (lara.drm state chart: S248 standing q2 48.04 up, S245 /
// S247 with the stick q43 40 along + 50 up, S249 running q26 90.25 forward + 42.54 up a 30 Hz frame, frames 1..40; q2
// / q26 start 300 over the root, q43 at it; q2 only while coming down (+0x2C bit 0x80); cones 120 / 90 / 90 degrees;
// the ledge's target types start 505.69 over the root (3, the hands) and at it (1)) [O]; ledgeOnArc tests its hits with
// the queries' shared class record (`record` 0x2AB8C) and 0x73EDC0 Player_ReaimJumpToTarget re-aims the flight at the first, a ledge (target type
// offset 505.69) at its hang [O], timed by the hit frame [I]. Running (tru.exe under Wine, l4_temple ledge 1204, 782
// over the floor): close in (take-offs 204..614) S535's straight rush, 11 ticks onto the hang; farther (649..1222.9)
// a re-aimed arc, launch ~59 up a frame, 10.5 frames in the air for 781..1218; from 1243.4 nothing [O]. Ours: a hit by
// the result record's flag 2 (the hit within 550 of her root) rushes (S535), any other arcs (S296), rising to the hang
// and arriving at the arc's top (10.5 frames for 1204); the box entry (4) no farther than kRunJumpReach, the capsule
// entry (2) under 1581 from her root at the press [O: chart S289 keys S535 / S296 on cond 0x2BA and the ledge class;
// I: ledges in the hurdle bands (5..7) go to hurdle states there, which ours does not model]. Only ledges
// kQueryStep or more over the root count [I: lower ones are landed on, vaulted or caught as they are]. Under Wine, a
// standing jump on the far side of l3_main_hall's 817-high ledge 944 rose its plain 201.6 (the wall-side test refuses
// it) [O]. Returns false (no ledge met).
Player::JumpQuery Player::groundJumpQuery(vec2 query, float up, bool falling, float cone) const {
    constexpr float kQueryStep = 158.0f, kHangTarget = 505.69f;
    const vec2 f = xy(forward());
    JumpQuery q;
    q.start = s_.pos + vec3(0, 0, up), q.hang = s_.pos + vec3(0, 0, kHangTarget), q.root = s_.pos;
    q.v = vec3(f * query.x, query.y), q.dir = f, q.cone = cone, q.falling = falling, q.minZ = s_.pos.z + kQueryStep;
    q.record = JumpRecord::Ground, q.classify = true, q.base = s_.pos; // q2 / q26 / q43: record 0x2AB8C, +0x2C bit 0x40
    q.ownFrame = true; // the aimed flight does not ride its target: meet a moving markup where it will be
    return q;
}
// The query's result record (+0x9C, lara.drm 0x2AA8C for q1 / q2 / q26 / q43) flags the hit for the chart (player
// +0x980 +0x140 = +0xAC0 jumpTargetFlags, cond 0x2BA; 0x7296C0 Player_MarkupSearch -> 0x729540 MarkupQueryClass_EvalEntries -> 0x729420 MarkupQuery_TestEntry sets each passing entry's flags) [O-data]: flag
// 2 when the hit lies within 550 (horizontally) of the query's base point, or within 448 and under 9 frames; flag 9
// needs point source 34 [U: not decoded, never set here]. The target type (+0xA80 jumpTargetType, cond 0x294 group 661) is the ledge
// class (ledgeClassTable). For the chart only; the controller does not read them.
Player::GroundAim Player::groundAim(const JumpQuery& q, const JumpTarget& j) const {
    GroundAim a;
    a.target = j;
    if (j.markup < 0) return a;
    const auto& m = col_.markup[size_t(j.markup)];
    const vec3 hit = pointOn(m, j.seg, j.t);
    const float dist = glm::length(xy(hit - q.base));
    a.flags = (dist < 550.0f || (j.frames < 9.0f && dist < 448.0f)) ? uint16_t(1u << 2) : uint16_t(0);
    // +0xA80 = the query object's +0x100, copied from the chosen candidate's +0xC0 (0x770240 JumpTarget_SetFromCandidate), which the ledge class table
    // fills [O: decomp; Wine run_jump_bedroom ledge 973: S289 T313 = cond 0x294 group 661 value 0]. A class ours cannot
    // settle reads 0 here [U]: the legacy aim keeps no uncertainty.
    const vec2 sd = segDir(m, j.seg);
    a.cls = int8_t(m.type != 1 || q.landings ? 0 : ledgeClassTable(j.markup, j.seg, j.t, hit, vec2(-sd.y, sd.x) * j.side, q.dir,
                                                      {j.from, q.v, q.gravity, j.frames}).value_or(0));
    return a;
}
// The take-off states' queries as aimGroundJump runs them (kind 0 standing q2, 1 with the stick q43, 2 running q26), as
// a pure query for the state chart's shadow.
Player::GroundAim Player::groundJumpAim(int kind) const {
    const JumpQuery q = kind == 2 ? groundJumpQuery({90.25f, 42.54f}, 300.0f, false, glm::radians(90.0f))
                      : kind == 1 ? groundJumpQuery({40.0f, 50.0f}, 0.0f, false, glm::radians(90.0f))
                                  : groundJumpQuery({0.0f, 48.04f}, 300.0f, true, glm::radians(120.0f));
    return groundAim(q, ledgeOnArc(q));
}
// 0x7296C0 Player_MarkupSearch on one decoded query profile. The query (0x771830 JumpQuery_BuildArc): base point by +0xCC (0 her root, +0xC8 a bone over it;
// 1 the attach point player +0xCA0 attachPoint while attached (+0xC94 attachedMarkup), else her root), then up +0x58, +0x5C along her model -Y
// axis (her facing) and +0x60 along model X (rotYaw: her left), led by +0xD0 frames of the velocity; the velocity
// (0x76FFC0 JumpQuery_ComputeVelocity) +0x08..+0x10 when record +0 bit 0 is set and +4 is 0, its +0x0C along the heading 0x724F50 JumpQuery_GetHeading picks by +0xA0
// (1 her yaw, 2 / 4 yaw + pi, 3 yaw - pi/2, 5 the control yaw, 6 / 7 / 8 that + pi/2 / - pi/2 / + pi, 9 / 10 the control
// yaw with the stick off rest, else yaw + pi / yaw, 17 the attached segment's direction (+0xCC0 markupNormal), else her yaw, 18 0),
// snapped to her yaw within +0xAC degrees; gravity 5.72443 (+0x2C 0x400: -0.001); frames +0x20 .. +0xA4 (else
// object data +0xBDE jumpMaxFrames); cone +0x24; +0x28 the distance tests' default; target-type starts +0x8C {type, up, out} from the
// base point [O: decomp]. Ours runs ledgeOnArc strictly with the profile's class and result records; anything else
// (bone bases, other velocity modes, headings 0 / 11..16 / 19, the +0xB0 / +0xB4 snaps, a model-X velocity) leaves the
// answer unknown. [I] a mirrored chart state reverses the attached-segment heading (17).
Player::MarkupFound Player::markupSearch(const MarkupProfile& p, bool mirrored, float controlYaw, bool stickOn,
                                         std::optional<vec3> boneLift, int lastDetached,
                                         std::optional<vec3> objectVelocity, std::optional<SearchAttach> attach,
                                         int moveZone) const {
    MarkupFound out;
    // 0x76FFC0 JumpQuery_ComputeVelocity: a fixed record velocity (+0 bit 0, mode 0); record bit 0 clear or mode 3 take her instance velocity
    // (+0x2A0 x player +0x6E4 velocityScale), mode 1 the query object's stored +0xC0 (player +0xA40, the take-off's velocity),
    // mode 2 a bone's motion, 4 the stick's. Ours: modes 1 / 3 / bit-0-clear = her live velocity per 30 Hz frame
    // [I: +0xA40 carrierVelocity / +0x2A0 as her flight velocity]; 2 and 4 unknown.
    const bool liveVelocity = !p.fixedVelocity && p.velocityMode != 2 && p.velocityMode != 4;
    if (p.classes.empty() || (!p.fixedVelocity && !liveVelocity) || (p.fixedVelocity && p.velocity.x != 0))
        return out;
    // +0xC94 (0x771830 JumpQuery_BuildArc base 1, 0x724F50 JumpQuery_GetHeading heading 17, 0x723380 MarkupEntry_AttachTypeListed's attach types): the caller's when given, else her ledge
    const int atM = attach ? attach->markup : s_.ledge, atSeg = attach ? attach->seg : s_.ledgeSeg;
    const bool attached = atM >= 0 && size_t(atM) < col_.markup.size();
    vec3 base;
    if (p.base == 0 && p.bone == 0) base = s_.pos;
    // base 0 with bone +0xC8 (0x771830 JumpQuery_BuildArc): her position plus that segment's world matrix translation minus segment 0's
    // (instance +0x90 segmentMatrices matrices, 0x40 each from +0x30), then offset +0x58 as for the root [O: decomp; our posed
    // skeleton's matrices, World::boneWorld, I]
    else if (p.base == 0 && boneLift) base = s_.pos + *boneLift;
    else if (p.base == 1) base = !attached ? s_.pos : attach ? attach->point : pointOn(col_.markup[size_t(s_.ledge)], s_.ledgeSeg, s_.ledgeT);
    // 3..7 with +0xC94 attached (0x771830 JumpQuery_BuildArc; her root otherwise): 3 the centre of 0x6EBEF0 MarkUp_ComputeBox's box (0x72AD10 Markup_GetBoxCentre; ours for a
    // hold only, as point source 25), 4 / 5 the higher / lower end of segment 1 (0x5C3AA0 MarkUp_GetSegmentEnds(1): the second point when
    // its z is not below the first's, for 4), 6 / 7 points 1 / 2 (MarkUpBox_GetSegmentPos) [O: decomp]. 2 (the jump
    // target's point +0x9F0 jumpTargetPoint) is not passed in: unknown.
    else if (p.base >= 3 && p.base <= 7 && !attached) base = s_.pos;
    else if (p.base >= 3 && p.base <= 7) {
        const auto& am = col_.markup[size_t(atM)];
        const size_t n = am.points.size();
        if (p.base == 3) {
            if (!(am.type >= 16 && am.type <= 20 && n == 3)) return out;
            // the hold triangle's normal flattened, as point source 25's (the centre does not depend on its sign)
            vec3 nrm = glm::cross(am.points[2] - am.points[0], am.points[1] - am.points[0]);
            nrm.z = 0;
            if (glm::dot(nrm, nrm) < 1e-6f) return out;
            nrm = glm::normalize(nrm);
            vec3 a1 = glm::cross(nrm, vec3(0, 0, 1));
            if (glm::dot(a1, a1) < 1e-12f) a1 = am.points[1] - am.points[0];
            a1 = glm::normalize(a1);
            const vec3 a2 = glm::normalize(glm::cross(a1, nrm));
            float lo1 = 0, hi1 = 0, lo2 = 0, hi2 = 0;
            for (size_t i = 1; i < n; ++i) {
                vec3 r = am.points[i] - am.points[0];
                r -= glm::dot(r, nrm) * nrm;
                const float c1 = glm::dot(r, a1), c2 = glm::dot(r, a2);
                lo1 = std::min(lo1, c1), hi1 = std::max(hi1, c1), lo2 = std::min(lo2, c2), hi2 = std::max(hi2, c2);
            }
            base = am.points[0] + a1 * (0.5f * (lo1 + hi1)) + a2 * (0.5f * (lo2 + hi2));
        } else if (p.base == 6 || p.base == 7) {
            if (n < size_t(p.base - 4)) return out;
            base = am.points[size_t(p.base - 5)];
        } else {
            if (n < 2) return out;
            const size_t s1 = n >= 3 ? 1 : 0; // 0x5C3AA0 MarkUp_GetSegmentEnds clamps the segment index to the last
            const vec3 a = am.points[s1], b = am.points[s1 + 1];
            const bool bLower = b.z < a.z;
            base = (p.base == 4) == bLower ? a : b;
        }
    }
    else return out;
    const float yaw = s_.yaw, pi = 3.14159265f, half = 1.57079633f;
    float th;
    switch (p.heading) {
    case 0:
        // 0x724F77 -> 0x7253A1 -> 0x6FDD20: q55 falls through to her yaw (0x6FDF97).
        // Only the straight-up, unrestricted arc is independent of the alternate heading.
        if (!p.fixedVelocity || p.velocity.y != 0 || p.coneDeg != 180) return out;
        th = yaw;
        break;
    case 1: th = yaw; break;
    // 0x724F50 entries 2/3 at 0x724F92 / 0x724F9E add/subtract 0x842EE0 (pi/2).
    // Only entry 4 (0x724FAA) adds 0x841128 (pi). q86 and q87 move opposite hands.
    case 2: th = yaw + half; break;
    case 3: th = yaw - half; break;
    case 4: th = yaw + pi; break;
    case 5: th = controlYaw; break;
    case 6: th = controlYaw + half; break;
    case 7: th = controlYaw - half; break;
    case 8: th = controlYaw + pi; break;
    case 9: th = stickOn ? controlYaw : yaw + pi; break;
    case 10: th = stickOn ? controlYaw : yaw; break;
    // 12: the query object's +0xFC headingSource = player +0xA7C markupHeadingSource, which the running take-off 0x7726D0 Player_LaunchFromJumpQuery sets to heading source 5
    // (the control yaw, 0x6EBA90 PlayerInput_GetControlYaw) right before it searches [O: decomp 0x724F50 JumpQuery_GetHeading case 0xC, 0x7726D0 Player_LaunchFromJumpQuery]
    case 12: th = controlYaw; break;
    // 14 / 16 / 17 (jump table 0x7255BC kJumpQuery_GetHeadingSwitchTable entries 13 / 15 / 16: 0x7251C4 / 0x7252E5 / 0x725280, in JumpQuery_GetHeading): A(n) = 0x49EFC0 Math_YawFromDirection(+0xCC0 markupNormal) =
    // atan2(-n.y, -n.x) - pi/2 (0x8133CA CIatan2 of the negated components), the yaw that faces along n; 14 takes it,
    // 16 adds pi, 17 subtracts pi/2 (0x842EE0 kHalfPiD); her yaw without an attached markup (+0xC94 attachedMarkup 0) [O: disassembly]. A yaw A
    // flies the record velocity along (sin A, -cos A) (0x70F300 JumpQuery_TestArcMarkup rotates 0x771830 JumpQuery_BuildArc's (x, -y, z) by it), so in ours'
    // heading terms 14 = atan2(n), 16 = atan2(n) + pi, 17 = atan2(n) - pi/2. +0xCC0 of a ledge, beam or 0x40000 markup is
    // unit cross(segment, up) (0x74ED30 Chart_LedgeHangTarget_Set / 0x738050 PlayerAttach_BeamMarkup / 0x707730 PlayerAttach_SetMarkup via 0x6FE7E0 Markup_GetNormal) [O], so 17 is the segment reversed: a hang's
    // side leap (profile 7) flies against the ledge's point order, whichever way the chart state is mirrored. Other
    // markups' +0xCC0 (0x707990 MarkUpAttach_SetTargetNegated's negated 0x5C3CC0 MarkUpBox_GetNormal, poles' 0x72B4A0 MarkUp_PoleSideNormal) [I]: 17 keeps the segment heading, reversed in a
    // mirrored chart state. For a hold the attachment normal is the wall normal, not the segment between the hands.
    // Heading 15 is the opposite side, 0x72521B reads the same +0xCC0 then
    // 0x725265 adds 0x842EE0 (+pi/2). q8 uses it where q7 uses 17.
    case 14: case 15: case 16: case 17:
        if (attached) {
            const collision::Markup& am = col_.markup[size_t(atM)];
            const vec2 d = segDir(am, atSeg);
            const uint32_t k = collision::mud(am) & 0xFFFFFC10u;
            if (k == 0x40000000u || k == 0x40000u || k == 0x10000u) {
                const float tn = std::atan2(-d.x, d.y); // n = (d.y, -d.x)
                th = p.heading == 14 ? tn : p.heading == 15 ? tn + half : p.heading == 16 ? tn + pi : tn - half;
            } else if (atM == s_.climbHold && am.type >= 16 && am.type <= 20) {
                // q30 faces out, q31 in. The sideways profiles take the same +0xCC0 normal and turn
                // left (q28 heading 17, 0x7252CA) or right (q29 heading 15, 0x725265).
                const vec3 normal = p.heading == 16 ? -s_.climbNormal : s_.climbNormal;
                th = std::atan2(normal.y, normal.x);
                if (p.heading == 17) th -= half;
                if (p.heading == 15) th += half;
            } else if (p.heading == 17) {
                th = std::atan2(d.y, d.x) + (mirrored ? pi : 0.0f);
            } else {
                return out;
            }
        } else {
            th = yaw;
        }
        break;
    case 18: th = 0; break;
    // 19: player +0x5D0 wallNormal, the wall normal 0x7594C0 WallJump_Probe stored (0x724F50 JumpQuery_GetHeading case 0x13: its yaw) [O: decomp]; none stored: unknown
    case 19:
        if (!wallJumpNormal_ || glm::length(xy(*wallJumpNormal_)) < 1e-4f) return out;
        th = std::atan2(wallJumpNormal_->y, wallJumpNormal_->x);
        break;
    default: return out;
    }
    if (p.snap[0] > 0 && std::abs(wrapAngle(th - yaw)) <= glm::radians(p.snap[0])) th = yaw;
    // 0x72543A and 0x7254EF snap both side headings against +0xB0. The back snap
    // is enabled by +0xB4 (0x7254FC), but 0x725557 uses +0xAC again for the width.
    if (p.snap[1] > 0) {
        if (std::abs(wrapAngle(th - yaw - half)) <= glm::radians(p.snap[1])) th = yaw + half;
        else if (std::abs(wrapAngle(th - yaw + half)) <= glm::radians(p.snap[1])) th = yaw - half;
    }
    if (p.snap[2] > 0 && std::abs(wrapAngle(th - yaw - pi)) <= glm::radians(p.snap[0])) th = yaw + pi;
    const vec2 f = xy(forward()), left(-f.y, f.x), hd(std::cos(th), std::sin(th));
    JumpQuery q;
    q.v = liveVelocity ? s_.vel / 30.0f : vec3(hd * p.velocity.y, p.velocity.z);
    // mode 1 reads the query object's +0xC0 objectVelocity (0x76FFC0 JumpQuery_ComputeVelocity); a caller that set it (0x74C850 Player_DropDownTargetSearch's 0x744310 Player_ComputeStickRelativeVelocity vector) passes it
    if (p.velocityMode == 1 && objectVelocity) q.v = *objectVelocity;
    q.dir = hd;
    q.base = base;
    q.start = base + vec3(f * p.offset.y + left * p.offset.z, p.offset.x);
    // +0xD0 leadFrames leads the start by that many frames of the CARRIER's velocity (0x771830 JumpQuery_BuildArc's param_4 = 0x7694B0 JumpQuery_GetCarrierFrameVelocity: the velocity of
    // the instance she rides, Player_GetCarrierVelocity on an empty handle, or with +0x2C flags bit 0x4000 the query object's
    // +0x120 carrierVelocity; under 3.1605 a frame it is 0) [O: decomp], not the arc's: ours models no carrier here, so no lead [I].
    q.hang = q.root = q.start;
    bool hang = false, root = false;
    for (const auto& s : p.starts) {
        // 0x6F9560 adds the type delta to the arc origin along model +Y, opposite her facing.
        // q53's zero type offset therefore moves the probe another 94.817 forward.
        const vec3 at = q.start + vec3(f * (p.offset.y - s.out), s.up - p.offset.x);
        if (s.type == 3) q.hang = at, hang = true;
        else if (s.type == 1) q.root = at, root = true;
        if (q.typeStarts < int(q.typeStart.size())) q.typeStart[size_t(q.typeStarts++)] = {s.type, at};
    }
    if (hang && !root) q.root = q.hang;
    if (root && !hang) q.hang = q.root;
    q.frames = float(p.frames), q.minT = p.minT, q.cone = glm::radians(p.coneDeg), q.minDist = float(p.minDist);
    q.cornerZone = float(p.cornerZone), q.beamInset[0] = float(p.beamInset[0]), q.beamInset[1] = float(p.beamInset[1]);
    q.moveZone = moveZone;
    q.poleH = p.poleH, q.poleV = p.poleV, q.hold = p.hold, q.ladderFaceDeg = p.ladderFaceDeg, q.flight = &p.flight;
    q.falling = p.flags & 0x80, q.classify = p.flags & 0x40, q.profileFlags = p.flags, q.lastDetached = lastDetached;
    q.gravity = (p.flags & 0x400) ? 0.001f : kQueryG; // 0x771830 JumpQuery_BuildArc: -5.72443, or -0.001 with +0x2C bit 0x400
    q.attach = attached ? int(col_.markup[size_t(atM)].type) : 0;
    q.attachMarkup = attached ? atM : -1, q.attachSeg = atSeg;
    if (attached) q.attachPoint = attach ? attach->point : pointOn(col_.markup[size_t(s_.ledge)], s_.ledgeSeg, s_.ledgeT);
    q.record = p.classRecord == 0x1C0C ? JumpRecord::Ground : JumpRecord::None; // lara.drm 0x2AB8C: perches swept too
    q.ownFrame = true; // 0x70F300 JumpQuery_TestArcMarkup meets a moving markup in its own frame
    q.classes = p.classes, q.result = p.result;
    q.recordTypes = p.recordTypes, q.recordFlags = p.recordFlags;
    q.resultTypes = p.resultTypes, q.resultRecordFlags = p.resultRecordFlags;
    q.strict = true;
    q.sweepLedges = p.id == 53;
    // 0x728E2C -> 0x726690 compares scored hits. Beam jump q104 (lara.drm 0x30B84) scores
    // flight time and angle, which distinguish a loop's side from its end at a scaffold corner.
    if (p.id == 27 || p.id == 37 || p.id == 86 || p.id == 87 || p.id == 104) q.score = p.score;
    // kind 9's control yaw is 0x6EBA90 PlayerInput_GetControlYaw, the same call heading sources 5..8 make (0x728F00 MarkupQuery_EvalEntryTests case 9, 0x724F50 JumpQuery_GetHeading case 5):
    // the caller's controlYaw; source 8's stick yaw: the stick's world heading while it is pushed, else that same yaw
    // [I: the input record keeps its last heading]
    q.controlYaw = controlYaw;
    q.stickDir = vec2(std::cos(controlYaw), std::sin(controlYaw));
    const JumpTarget j = ledgeOnArc(q);
    out.known = !q.unknown;
    out.target = j;
    if (j.markup < 0) return out;
    out.flags = j.resultFlags, out.uncertain = j.resultUncertain;
    if (j.ledgeClass >= 0) {
        out.cls = j.ledgeClass;
        return out;
    }
    // +0xA80 jumpTargetType = the candidate's +0xC0, which only the ledge class table fills (+0x2C bit 0x40) [O: decomp]; the class
    // table's "none of the bands" (ours 4) left 0 under Wine (groundAim) [I]
    if (q.classify) {
        const auto& m = col_.markup[size_t(j.markup)];
        const vec2 sd = segDir(m, j.seg);
        // only a ledge's class tests fill +0xC0 ledgeClass (0x728A80 MarkupTest_GetLedgeClass); a perch, ladder or pillar keeps 0
        if (m.type == 1) {
            const auto c = ledgeClassTable(j.markup, j.seg, j.t, pointOn(m, j.seg, j.t), vec2(-sd.y, sd.x) * j.side, q.dir,
                                           {j.from, q.v, q.gravity, j.frames});
            if (!c) out.known = false; // the target's class rests on an entry ours cannot evaluate
            out.cls = int8_t(c.value_or(0));
        }
    }
    return out;
}

// q86 / q87 in the end-of-ledge states 453 / 454. Their class records decide whether the gap is
// within a hand's reach. A failed search leaves the regular hang and side jump in control.
// The PC trace in l2_cliffhall_b stays on 868 throughout the reach (S518, 1067, ticks 83..132).
// The attachment changes on S614 -> S540 (1068) and the root crosses during the four-frame blend.
// The same from 869 to 870 at 381..430. The left and braced variants use the paired patterns.
bool Player::hangReach(float lateral, bool jumpPressed, float dt) {
    const bool reaching = s_.clip == "ledgeu_reach_right" || s_.clip == "ledgeb_reach_right";
    const bool settling = s_.clip == "ledgeu_reach_settle_right" || s_.clip == "ledgeb_reach_settle_right";
    const auto align = [&] {
        advanceClip(dt);
        const auto [to, yaw] = attachPose(s_.ledge, s_.ledgeSeg, s_.ledgeT, s_.ledgeSide);
        const float blend = clipBlend({}, s_.clip).blendSeconds;
        const float t = blend > 0 ? std::clamp(float(s_.clipTime - s_.clipStart) / blend, 0.f, 1.f) : 1.f;
        s_.pos = glm::mix(s_.climbFrom, to, t);
        s_.yaw = wrapAngle(s_.climbYawFrom + wrapAngle(yaw - s_.climbYawFrom) * t);
    };
    if (settling) {
        // Wine S540 resumes with a held stick after 12 frames on 1068 (t133..156 on 869),
        // 15 on 1048 (t296..325 on 876). Releasing the stick lets the clip settle to idle.
        if (clipDone() || (anims_.settleReleased(s_.clip, s_.clipTime) && (std::abs(lateral) > 0.5f || jumpPressed))) return false;
        align();
        return true;
    }
    if (reaching && !clipDone()) {
        align();
        return true;
    }
    if (!reaching && (jumpPressed || std::abs(lateral) <= 0.5f || (s_.clip.contains("attach") && !clipDone()))) return false;
    const bool left = reaching ? s_.mirror : lateral < 0;
    const auto* profile = anims_.traversalQuery(left ? 86 : 87);
    if (!profile) return false;
    const auto& m = col_.markup[size_t(s_.ledge)];
    const int seg = s_.ledgeSeg;
    const float len = segLen(m, seg);
    // The grip stops one hand inset from the open end, even on an otherwise straight lip.
    const bool end = (s_.ledgeSide < 0) != left;
    const float inset = std::min(kLedgeInset, 0.5f * len);
    if (end ? size_t(seg) + 2 != m.points.size() || s_.ledgeT < len - inset : seg != 0 || s_.ledgeT > inset) return false;
    const float at = end ? len - inset : inset;
    const SearchAttach grip{s_.ledge, seg, pointOn(m, seg, at)};
    // Recheck on the animation event. A lip that went away meanwhile leaves the original grip valid.
    const MarkupFound found = markupSearch(*profile, left, s_.yaw, true, {}, -1, {}, grip);
    const auto& j = found.target;
    if (!found.known || j.markup < 0 || col_.markup[size_t(j.markup)].type != 1) {
        if (!reaching) return false;
        play(hangClip("ledgeb_idle"), true);
        placeOnLedge();
        return true;
    }
    const bool free = reaching ? hangFreeAt(j.markup, j.seg, j.t, j.side) : hangFree();
    const auto clip = reaching ? (free ? "ledgeu_reach_settle_right" : "ledgeb_reach_settle_right")
                               : (free ? "ledgeu_reach_right" : "ledgeb_reach_right");
    if (!anims_.find(clip)) return false;
    if (reaching) {
        s_.ledge = j.markup, s_.ledgeSeg = j.seg, s_.ledgeT = j.t, s_.ledgeSide = j.side;
    } else {
        s_.ledgeT = at;
        s_.state = State::Hang, s_.fastAgain = false, shimmyHustled_ = false;
    }
    s_.climbFrom = s_.pos, s_.climbYawFrom = s_.yaw;
    play(clip, false, 1, left);
    align();
    return true;
}

bool Player::aimGroundJump(vec2 query, float up, bool falling, float cone, bool running, bool stick) {
    constexpr float kRush = 11.0f / 60.0f;
    const vec2 f = xy(forward());
    JumpQuery q = groundJumpQuery(query, up, falling, cone);
    // tru.exe under Wine (l3_caverns_start pillar 963, w2/PillarJump21 chart/pillar, chart2, chart3): running jumps at the pillar from 244 .. 896 out all take it as a
    // target (S304 -> pillar_attach_M); a stick jump does only from far (aimAtPillar: 623 out at the launch yes, 433 and less no: S294 free flight, a wall jump off the
    // shaft), a standing jump never [I: why]
    q.pillars = running || stick;
    JumpTarget j = ledgeOnArc(q);
    constexpr float kStickPillarMinD = 450.0f; // [I] the stick jump's pillar threshold, between Wine's 433 (no) and 473 (yes) at the launch
    if (stick && j.markup >= 0 && col_.markup[size_t(j.markup)].type == 15 && glm::length(xy(col_.markup[size_t(j.markup)].points[0]) - xy(s_.pos)) < kStickPillarMinD) {
        q.pillars = false; // too near: the pillar is no target, what the arc meets after it still is
        j = ledgeOnArc(q);
    }
    if (j.markup < 0) { // no ledge or perch: a balance beam or jump landing the arc meets (entries 0 / 3) [I: ledges first, as the legacy assist was a fallback]
        q.landings = true;
        j = ledgeOnArc(q);
    }
    if (j.markup < 0) return false;
    const auto& m = col_.markup[size_t(j.markup)];
    if (m.type == 15) return aimAtPillar(j, stick);
    const bool perch = m.type == 13 || m.type == 2 || m.type == 14; // landed on: her root arrives on the point (tryPerch / the beam catch from the air take it)
    const vec3 hit = pointOn(m, j.seg, j.t), goal = perch ? hit : attachPose(j.markup, j.seg, j.t, j.side).first;
    const GroundAim aim = groundAim(q, j);
    s_.aimFlags = aim.flags, s_.aimClass = aim.cls;
    if (running && !perch) {
        const vec2 sd = segDir(m, j.seg), out = vec2(-sd.y, sd.x) * j.side;
        const int cls = ledgeClassTable(j.markup, j.seg, j.t, hit, out, f, {j.from, q.v, q.gravity, j.frames}).value_or(0);
        // S289: S535's straight rush onto the hang when the result record set flag 2 (groundAim: the hit within 550 of
        // her root, or 448 and under 9 frames), else S296's re-aimed jump, whichever record entry hit [O-data: chart S289
        // on cond 0x2BA; O-runtime: tru.exe under Wine, l6_ship_exterior triple stack 1766 (635 over her) from the double
        // stack 1763: take-offs 1151.3 .. 1466.3 from its rim are S296 arcs onto it (the capsule entry), 1487.7 a plain jump]
        if ((aim.flags & (1u << 2)) && (cls < 5 || cls > 7)) {
            s_.ledge = j.markup, s_.ledgeSeg = j.seg, s_.ledgeT = j.t, s_.ledgeSide = j.side, s_.polePara = false;
            s_.vel = (goal - s_.pos) / kRush;
            s_.flight = kRush;
            s_.state = State::HangJump;
            return true;
        }
        // the box entry's reach (measured on a ledge over the hurdle bands; S289 sends classes 5..7 to the hurdle states)
        const vec3 led = hit + markupVelocity(j.markup, j.seg, hit) * (j.frames / 30.0f);
        if (j.entry == 4 && (cls < 5 || cls > 7) && glm::length(xy(led - s_.pos)) > kRunJumpReach) return false;
        // the capsule entry's test {36, her root, the hit, 1581}: horizontally under 1581 plus the drop, from where she
        // was at the jump press, not at the take-off [O: record 0x2AB8C entry 2; O-runtime: tru.exe under Wine at 1766
        // above, caught from a take-off 1466.3 short of its rim and not from 1487.7, its take-off state S280 running 5
        // ticks (106 units) after the press, so 1572.5 / 1593.9 from the press root; I: that the press-time result
        // decides (the run state's q1 has q26's arc), no later query refusing it]
        const vec3 press = s_.pos - vec3(f * s_.prepRun, 0);
        if (j.entry == 2 && glm::length(xy(led - press)) >= 1581.0f + std::max(0.0f, press.z - led.z)) return false;
    }
    // 0x73EDC0 Player_ReaimJumpToTarget re-aims the flight at the hang (a perch: its point, timed by the hit frame [I]). A running jump's S296
    // flight rising to the hang is timed as 0x72B5C0 Chart_RefineJumpAim -> 0x7236E0 Jump_SolveGravityFlight solves it (gravity 5.72443 a frame^2): a launch of
    // 44.47 up a frame reaching the rise on its way down (the earlier root within 474.08 flat, player data +0xC04 jumpMaxFlatDistance), else
    // the apex just at it, at least 8 frames (data +0xC08 jumpMinFrames) [O: decomp; O-data lara.drm; O-runtime: tru.exe under Wine,
    // l6_ship_exterior 1766 (above) 44.47 up and 10 frames from every take-off, l4_temple 1204 ~59 up and 10.5 frames;
    // I: the 44.47 launch taken from those traces, its source not traced; ours' target is the hang pose, tru.exe's a catch
    // point ~30 higher (1766: 11.7 frames here)]. A hang at or below her keeps the hit frame [I: stone 8368 of
    // l7_yggdrasil_end, 18 over her, was caught 12.5 frames after the take-off (w-GapsB10/s2/j1.txt), its hit frame
    // 12.39]. The target leads a moving markup by the flight time (reaimJump).
    const vec3 d = goal - s_.pos;
    float time = j.frames / 30.0f;
    if (running && !perch && d.z > 0) {
        constexpr float vz = 44.47f, g = kQueryG;
        const float disc = vz * vz - 2 * g * d.z;
        const float frames = disc < 0 ? std::sqrt(2 * d.z / g)
                       : (glm::length(xy(d)) < 474.083f && vz > std::sqrt(disc)) ? (vz - std::sqrt(disc)) / g
                                                                               : (vz + std::sqrt(disc)) / g;
        time = std::max(frames, 8.0f) / 30.0f;
    }
    if (m.type == 2 || m.type == 14) { // a landing is reached when the arc comes down to its height, not at the box hit's time [I: tru.exe's aim time not traced]
        const float g = t_.gravity, disc = s_.vel.z * s_.vel.z - 2 * g * d.z;
        if (disc >= 0 && s_.vel.z + std::sqrt(disc) > 1e-3f) time = (s_.vel.z + std::sqrt(disc)) / g;
    }
    s_.aimMarkup = j.markup, s_.aimSeg = j.seg, s_.aimT = j.t, s_.aimSide = j.side, s_.aimPerch = perch, s_.aimLeft = time;
    s_.vel = aimVelocity(s_.vel, s_.pos, goal + markupVelocity(j.markup, j.seg, hit) * time, time, t_.gravity);
    return true;
}

// tru.exe 0x73EDC0 Player_ReaimJumpToTarget, every frame of an aimed flight (0x752410 PlayerChart_AirborneUpdate with the time left, player +0x77C jumpTimeLeft; target +0xA64 jumpTargetMarkup /
// +0xA68 jumpTargetParam): the target is the markup point (0x5C9310 Markup_GetPoint) plus the time left x the velocity of the markup's owner there
// (0x6EC930 Markup_GetOwnerPointVelocity, 0x73EEF1 in Player_ReaimJumpToTarget), less her offset from it (+0xA50 ropeFreeJumpKeep), and the velocity becomes v + (target - (pos + v t + g t^2 / 2))
// / t (0x73EF16..0x73EF91, same function) [O]. Ours re-aims every tick with the seconds left; the time left counts down by the tick
// [I: the writer that counts +0x77C down is not traced].
void Player::reaimJump(float dt) {
    if (s_.aimMarkup < 0) return;
    if (size_t(s_.aimMarkup) >= col_.markup.size()) {
        s_.aimMarkup = -1;
        return;
    }
    const auto& m = col_.markup[size_t(s_.aimMarkup)];
    if (s_.aimLeft <= 1e-4f) {
        s_.aimMarkup = -1;
        return;
    }
    if (size_t(s_.aimSeg) + 1 >= m.points.size()) {
        s_.aimMarkup = -1;
        return;
    }
    const vec3 hit = pointOn(m, s_.aimSeg, s_.aimT);
    const vec3 goal = m.type == 15 ? s_.climbTo : s_.aimPerch ? hit : attachPose(s_.aimMarkup, s_.aimSeg, s_.aimT, s_.aimSide).first;
    s_.vel = aimVelocity(s_.vel, s_.pos, goal + markupVelocity(s_.aimMarkup, s_.aimSeg, hit) * s_.aimLeft, s_.aimLeft, t_.gravity);
    s_.aimLeft -= dt;
}

// T256 releases the flight on the last key. R46 scales to the landing time from the
// unrefined arc (0x752C50). The pre-launch heading survives the take-off's root motion.
void Player::rappelTakeoff(float dt) {
    const float before = s_.yaw;
    const vec3 delta = advanceRoot(dt);
    if (!clipDone()) {
        s_.pos += delta;
        return;
    }
    constexpr std::string_view air = "NG_InAir_Feet_Forward_stage1";
    const auto* profile = anims_.traversalQuery(53);
    const auto* clip = anims_.find(air);
    float rate = 1;
    if (rappelToLip(s_) && profile && clip && size_t(s_.aimMarkup) < col_.markup.size() &&
        size_t(s_.aimSeg) + 1 < col_.markup[size_t(s_.aimMarkup)].points.size() && s_.aimLeft > dt) {
        const vec3 hit = pointOn(col_.markup[size_t(s_.aimMarkup)], s_.aimSeg, s_.aimT);
        const vec3 origin = s_.jumpStart - s_.climbNormal * profile->offset.y + vec3(0, 0, profile->offset.x);
        const vec3 d = hit - s_.pos;
        const float time = s_.aimLeft;
        s_.aimLeft = refinedFlightTime(d, s_.vel.z, t_.gravity, profile->flight);
        rate = std::max(float(clip->durationSeconds()), time) / s_.aimLeft;
        reaimJump(0);
        const float facing = yawOf(xy(hit - origin)), turn = wrapAngle(s_.yaw - before);
        s_.climbFrom = rotYaw(facing - before - kPi / 2, delta);
        s_.climbYawTo = facing;
        s_.yaw = wrapAngle(facing + turn);
        s_.vel = rotYaw(turn - kPi / 2, s_.vel);
    } else {
        s_.pos += delta;
        if (s_.jumpAimed) reaimJump(0);
        s_.yaw = yawOf(xy(s_.vel));
    }
    s_.jumpStart = s_.pos;
    s_.fallStartZ = s_.pos.z;
    play(air, false, rate);
}

// S524 properties 421/422 aim 25 into the lip from the first sample.
// At the alignment key R1011 settles 12.27 out and plays half its root travel (GOG).
static void alignRappelLanding(PlayerState& s, const anim::Clip& clip) {
    const double end = clip.timePerKey / anim::kTimeUnitsPerSecond;
    const float a = end > s.clipStart ? float(std::clamp((s.clipTime - s.clipStart) / (end - s.clipStart), 0.0, 1.0)) : 1;
    s.yaw = wrapAngle(s.climbYawFrom + a * wrapAngle(s.climbYawTo - s.climbYawFrom));
    if (a < 1) s.pos = glm::mix(s.climbFrom, s.climbTo + rotYaw(s.climbYawTo, vec3(0, -25, 0)), a);
    else s.pos = s.climbTo + rotYaw(s.climbYawTo, vec3(0, 12.27f, 0) + 0.5f * rootTranslation(clip, s.clipTime, false));
}

// 0x764D80 / T865, S524. Aiming only reserves the point. The flight must reach
// a clear lip before the stumble can take over from collision and gravity.
bool Player::rappelLanding(float dt) {
    if (s_.aimLeft > dt * 0.5f || size_t(s_.aimMarkup) >= col_.markup.size()) return false;
    const auto& m = col_.markup[size_t(s_.aimMarkup)];
    const auto* clip = anims_.find("ledge_attach_bad");
    if (m.type != 1 || size_t(s_.aimSeg) + 1 >= m.points.size() || !clip) return false;
    const vec3 hit = pointOn(m, s_.aimSeg, s_.aimT);
    const vec2 d = segDir(m, s_.aimSeg);
    const vec3 top = vec3(d.y, -d.x, 0) * s_.aimSide;
    if (glm::distance(s_.pos, hit) > t_.radius || ledgeRoomClass(col_, hit, top) != 2) return false;
    s_.ledge = s_.aimMarkup, s_.ledgeSeg = s_.aimSeg, s_.ledgeSide = s_.aimSide, s_.ledgeT = s_.aimT;
    s_.aimMarkup = -1, s_.aimLeft = 0, s_.jumpAimed = false;
    s_.climbFrom = s_.pos, s_.climbYawFrom = s_.yaw;
    s_.climbTo = hit, s_.climbYawTo = yawOf(xy(top));
    s_.state = State::ClimbUp;
    s_.vel = vec3(0);
    // R1011. The first sample advances before the pattern's rate is applied.
    // 0.9362 in each of the three GOG flights (10.97, 17.70, 18.98 frames).
    play("ledge_attach_bad", false);
    advanceClip(dt);
    alignRappelLanding(s_, *clip);
    s_.clipRate = 0.9362f;
    return true;
}

// The one thing the stick does to a free jump: pulled back, it brakes her. The free-flight state S287 (and the wall
// jump's S1292) runs chart action 511 beside the flight's 510: enter 0x73ECE0 PlayerChart_AirSteerEnter stores the horizontal take-off velocity
// (context +0x430) and the stick's forward part s0 against her heading (+0x420); every frame 0x750040 PlayerChart_AirSteerUpdate, when the jump has
// no markup target (player +0xA64 jumpTargetMarkup = 0) and its query's +0x64 airBrakeThreshold >= 0.05 (0.9 for the ground and hang jumps, 0 for the
// straight DICE leap q27), the stick is off centre, its forward part s has moved from s0 by more than 0.05 and
// s < query +0x74 airBrakeStickLimit (-0.2): horizontal velocity = the TAKE-OFF velocity x (1 - clamp((-0.2 - s) / 0.8, 0, 1) x query
// +0x68 airBrakeScale (0.6)); the vertical speed stays. So the stick straight back flies on at 40 % of the take-off speed, half back
// at 78 %; easing off afterwards does not give speed back (nothing writes it while s >= -0.2), and the stick held back
// since the take-off does nothing. Nothing in the flight reads the Jump button: no chart transition out of S287 /
// S294 tests it (conds 0x65, 0x96..0x99 with action 52) and the flight tick 0x752410 PlayerChart_AirborneUpdate reads no input, so a held press
// flies the same arc as a tap [O: decomp, chart]. [U]: the two time limits of 0x750040 PlayerChart_AirSteerUpdate (frames since the first brake
// > query +0x70 timeLimitFrames = 15 with context +0x444 set; frames in the air > 2 x *(*0xFAD764 g_PlayerTuningData + 0x4C) / g) are not applied.
void Player::airBrake(vec2 move) {
    if (s_.jumpTime == 0) {
        const float m0 = glm::length(move);
        s_.jumpVel0 = xy(s_.vel);
        s_.jumpStick0 = m0 > 0.01f ? glm::dot(move, xy(forward())) / m0 : 0.0f;
    }
    const float mag = glm::length(move);
    if (s_.jumpAimed || mag < 0.01f) return;
    const float s = glm::dot(move, xy(forward())) / mag;
    if (s >= t_.airBrakeStick || std::abs(s - s_.jumpStick0) <= 0.05f) return;
    const float k = 1.0f - std::clamp((t_.airBrakeStick - s) / (t_.airBrakeStick + 1.0f), 0.0f, 1.0f) * t_.airBrake;
    s_.vel = vec3(s_.jumpVel0 * k, s_.vel.z);
}

// Moving markup: the states that hold her on (or fly her to) a markup item.
int Player::attachedMarkup() const {
    switch (s_.state) {
    // A shelf can turn throughout the pull-up. Both ends of the move must stay in its frame.
    case State::WallHug:
    case State::Hang: case State::Shimmy: case State::DropToHang: case State::PoleHang: case State::Beam:
    case State::Ladder: case State::Perch: case State::Pillar: case State::ClimbUp: case State::HangJump:
        return s_.ledge >= 0 && size_t(s_.ledge) < col_.markup.size() ? s_.ledge : -1;
    case State::Climb: return s_.climbHold >= 0 && size_t(s_.climbHold) < col_.markup.size() ? s_.climbHold : -1;
    default: return -1;
    }
}

// tru.exe keeps her on a markup box through the box itself, which follows its owner's segment matrix (0x5C41A0 MarkupBox_UpdatePlacement); ours
// stores world-space state, so the frame's motion is applied to it: root, heading (the motion's turn about Z; a
// tilting frame does not pitch or roll her [I]) and the points and directions of a corner / hold-to-hold / hurdle
// move in progress.
void Player::rideFrame(const glm::mat4& d) {
    const vec3 moved = vec3(d * glm::vec4(s_.pos, 1));
    // A conveyor recycles a link at the opposite end. More than a full reach in
    // one tick is a discontinuity, not motion of a grip she can keep [I].
    if (s_.state == State::PoleHang) {
        const vec3 reach = s_.polePara ? anims_.poleParaHandOffset : anims_.poleHandOffset;
        if (glm::dot(moved - s_.pos, moved - s_.pos) > glm::dot(reach, reach)) return letGo();
    }
    const glm::mat3 r(d);
    const vec3 f = r * forward();
    const float turn = glm::length(xy(f)) > 1e-4f ? wrapAngle(std::atan2(f.y, f.x) - s_.yaw) : 0.0f;
    const auto point = [&](vec3& p) { if (p != vec3(0)) p = vec3(d * glm::vec4(p, 1)); };
    s_.pos = moved;
    s_.yaw = wrapAngle(s_.yaw + turn);
    point(s_.climbFrom), point(s_.climbTo), point(s_.hurdle.edge), point(s_.jumpLedge);
    s_.climbYawFrom += turn, s_.climbYawTo += turn;
    s_.climbNormal = r * s_.climbNormal;
    s_.hurdle.out = glm::vec2(r * vec3(s_.hurdle.out, 0));
    if (s_.state == State::HangJump) s_.vel = r * s_.vel; // the leap flies in its target's frame
}

// 0x778000 -> 0x76FC30: post 468 to the chart. Only the supporting traversal groups handle it;
// a leap past the same vent takes damage but does not catch an imaginary grip in mid-air.
void Player::forceSavingGrab() {
    if (s_.ledge < 0 || s_.savingGrab > 0) return;
    switch (s_.state) {
    case State::Hang:
    case State::Shimmy: // T773 -> S565, same helper as a long fall
        s_.state = State::Hang;
        play("ledgeb_bad_attach_M", false);
        placeOnLedge();
        break;
    case State::Perch:
        if (!isPole(col_.markup[size_t(s_.ledge)])) {
            play("perch_attach_air_bad", true); // T1518 -> S872
            break;
        }
        // S668 / S669 are in S616 too. Use the pole-top descent to reach the hang, not
        // a one-tick jump through the pole. The helper is already live on the way down.
        {
            const vec2 dir = segDir(col_.markup[size_t(s_.ledge)], s_.ledgeSeg);
            s_.ledgeSide = glm::dot(xy(forward()), vec2(-dir.y, dir.x)) >= 0 ? 1.0f : -1.0f;
            s_.state = State::PoleHang;
            s_.polePara = false;
            s_.climbFrom = s_.pos, s_.climbYawFrom = s_.yaw;
            std::tie(s_.climbTo, s_.climbYawTo) = attachPose(s_.ledge, s_.ledgeSeg, s_.ledgeT, s_.ledgeSide);
            play("hpole_perch_fall_to_hpole", false);
            break;
        }
    case State::PoleHang: // T1168 -> S625, node 8
        if (s_.clip == "hpole_perch_fall_to_hpole") return; // S672 outside S616
        s_.takeOffWait = 0;
        play(s_.polePara ? "Hpole_para_bad_attach_loop" : "hpole_attach_bad_loop", true);
        placeOnLedge();
        break;
    case State::WallHug: // T2088 -> S1274
        play("Wall_Hug_attach_bad_loop", true);
        break;
    case State::Beam: // T1697 -> S951
        s_.balance = {};
        play("bbeam_forced_saving_grab", false);
        break;
    default: return;
    }
    s_.savingGrab = t_.savingGrabSeconds;
}

void Player::tick(vec2 move, const Actions& a, float dt) {
    Buttons& b = s_.buttons;
    walk_ = a.walk;
    { // in a wall: out of it first, every ground tick as tru.exe (depenetrate, OU-PLY-012)
        const State g = s_.state;
        if (g == State::Idle || g == State::Walk || g == State::Run || g == State::Stop || g == State::Turn || g == State::Land ||
            g == State::Crouch)
            s_.pos = depenetrate(s_.pos, t_.stepUp);
        // The proxy resolves in every state in tru.exe (0x4954C0 PhysProxy_ResolveMovement_guess, [O-decomp]), but ported only for the chart drive's air motion
        // (DriveStep::Motion::Air). On legacy Jump / Fall it broke the DICE free-climb jump (ch06_second_shaft_*, traced 2026-12-08: at the jump's first tick
        // she stands 45 off the wall at the hold and the push-out moved her 15.9 away even with the hold state's own capsule, r 63.2 (S1400's block), so
        // the clip-placed jump missed its hold). Whether tru.exe's DICE jump keeps the instance where the clip puts it (the proxy's result not fed back)
        // is not proven [U]; no exclusion without that proof, so legacy air has none.
    }
    if (s_.state != State::Hang) s_.pullWait = -1;
    if (s_.state != State::Hang && s_.state != State::Shimmy && s_.state != State::Ladder &&
        s_.clip != "HPole_ParaForward_fast" && s_.clip != "HPole_ParaForward_trans") s_.fastAgain = false;
    b.jump.update(a.jump, dt, t_.pressBuffer), b.interact.update(a.interact, dt, t_.pressBuffer);
    b.drop.update(a.drop, dt, t_.pressBuffer), b.grapple.update(a.grapple, dt, t_.pressBuffer);
    const bool jumpPressed = b.jump.pressed(), dropPressed = b.drop.pressed();
    if (s_.state != State::Fall) s_.droppedPole = -1;
    s_.fallHeight = 0;
    // Sprint stamina (tru.exe under Wine, l4_trailstart; swimming the same, l2_cliffclimb sea): sprinting spends it
    // second for second, anything else but the exhaustion clips refills it as fast.
    if (s_.clip == "sprint_loop" || swimSprintClip(s_.clip)) s_.sprintUsed += dt;
    else if (s_.clip != "ng_sprint_to_exhaust" && s_.clip != "ng_run_exhaust" && !swimExhaustedClip(s_.clip))
        s_.sprintUsed = std::max(0.0f, s_.sprintUsed - dt);
    s_.regrabCooldown = std::max(0.0f, s_.regrabCooldown - dt);
    advanceGrappleUpper(dt);
    // Action 411: Interact recovers, timer 2 expiring drops her. Hang and single perches use
    // their usual bad-attach paths. These grips can lose their hold without a preceding fall.
    if (s_.state == State::WallHug || s_.state == State::PoleHang || s_.state == State::Beam) {
        const bool lowering = s_.clip == "hpole_perch_fall_to_hpole";
        if (s_.savingGrab > 0) {
            s_.savingGrab = std::max(0.0f, s_.savingGrab - dt);
            if (b.interact.buffered()) {
                b.interact.take();
                s_.savingGrab = 0;
                if (s_.state == State::WallHug) play("Wall_Hug_attach_bad_recover", false);
                else if (s_.state == State::Beam) play("bbeam_idle", true);
                else if (!lowering) play(s_.polePara ? "Hpole_para_bad_attach_recover" : "Hpole_perp_bad_attach_recover", false);
            } else if (s_.savingGrab <= 0 || dropPressed) {
                s_.savingGrab = 0;
                s_.regrabCooldown = 0.4f;
                if (s_.state == State::Beam) startBeamFall(false);
                else {
                    const bool wall = s_.state == State::WallHug;
                    const int from = s_.ledge;
                    startFall(vec3(0));
                    if (wall) play("Wall_Hug_attach_bad_fall", false);
                    else s_.droppedPole = from;
                }
                return;
            }
            if (!lowering) {
                advanceClip(dt);
                return;
            }
        }
        if (lowering) {
            if (warpStep(dt)) play(s_.savingGrab > 0 ? "hpole_attach_bad_loop" : "Hpole_perp_bad_attach_recover", s_.savingGrab > 0);
            return;
        }
        if ((s_.clip == "Wall_Hug_attach_bad_recover" || s_.clip == "Hpole_para_bad_attach_recover" ||
             s_.clip == "Hpole_perp_bad_attach_recover") && !clipDone()) {
            advanceClip(dt);
            return;
        }
    }
    // Chimney jumps (WallJump.cpp): where a jump takes off, and the count of wall jumps in a row, which tru.exe's
    // chart keeps while the jump group's action 917 stays active (the jump flights and the wall-jump states) [I: read
    // from the states' action lists].
    if (s_.state != State::Jump) {
        s_.jumpStart = s_.pos, s_.jumpTime = 0, s_.jumpAimed = false;
        if (s_.state != State::GrappleRappel && !aimedDrop(s_)) s_.aimMarkup = -1; // the runoff ledge is also the step-on target
    }
    if (s_.state != State::Run) s_.runOffHold = 0;
    else s_.jumpQuery = 56; // the run's state runs q56 every frame (tru.exe under Wine: +0xA84 = 56 while she runs)
    if (s_.state != State::Jump && s_.state != State::JumpPrep && s_.state != State::HangJump && s_.state != State::WallJump) {
        s_.wallJumps = 0;
        const bool hang = (s_.state == State::Hang || s_.state == State::Shimmy) && s_.ledge >= 0 && size_t(s_.ledge) < col_.markup.size();
        s_.jumpFromLedge = hang;
        s_.jumpLedge = hang ? pointOn(col_.markup[size_t(s_.ledge)], s_.ledgeSeg, s_.ledgeT) : vec3(0);
    }
    const float mag = std::min(1.0f, glm::length(move));
    const float target = mag > 0.1f ? std::atan2(move.y, move.x) : s_.yaw;
    const bool wantsMove = mag > 0.1f, wantsWalk = a.walk || mag < 0.5f;

    switch (s_.state) {
    case State::Idle:
    case State::Walk:
    case State::Run:
    case State::Stop:
    case State::Turn:
    case State::Land: {
        if (enterWater()) break; // standing in water deeper than swimDepth
        if (encumberedMove(move, jumpPressed, dt)) break; // carrying a weight (Melee.cpp)
        const float diff = std::abs(wrapAngle(target - s_.yaw));
        if (s_.state == State::Land) {
            // The landing group S1276 while its clip plays [O-data]: Jump takes off again at once (T2112..T2115, into
            // the running / standing jump states); Crouch pressed with the stick forward inside chart variable 347 = 4
            // frames rolls after all (T2107); from then on Crouch held with the stick pushed crouches (T2106), Sprint held
            // at full stick sprints (T2108) and the stick pushed anywhere but forward leaves the clip for the ground moves
            // (T2099) unless the clip is in a critical section [I: ng_land_hard taken as critical to its end, for the jump
            // too].
            s_.landTime += dt;
            const bool hard = s_.clip == "ng_land_hard", late = s_.landTime * 30.0f >= t_.landRollFrames;
            const float along = wantsMove ? glm::dot(move, xy(forward())) / glm::length(move) : 0.0f;
            if (dropPressed && !late && along > kStickQuadrant && !s_.encumbered && anims_.find("ng_land_rolling")) {
                s_.state = State::Roll;
                play("ng_land_rolling", false);
                break;
            }
            if (!hard && a.drop && (wantsMove ? late : s_.landTime >= t_.landCrouchTime)) {
                s_.state = State::Crouch;
                play("crouch_idleToCrouch", false);
                break;
            }
            if (!hard && late && wantsMove && !wantsWalk && a.sprint && s_.sprintUsed <= t_.sprintSeconds - t_.sprintResume) {
                s_.state = State::Run; // T2108: Sprint held at full stick
                play("sprint_loop", true);
            } else if (!hard && late && wantsMove && along <= kStickQuadrant) s_.state = State::Idle;
        }
        if (s_.state == State::Run && (s_.clip == "ng_running_land" || s_.clip == "ng_running_land_stumble")) {
            // the running landings are in the same group: Crouch held from its 4th frame on crouches (T2106; Wine: 0.15 s
            // into the stumble)
            s_.landTime += dt;
            if (a.drop && !dropPressed && s_.landTime * 30.0f >= t_.landRollFrames) {
                s_.state = State::Crouch;
                play("crouch_idleToCrouch", false);
                break;
            }
        }
        if (jumpPressed && (s_.state != State::Land || s_.clip != "ng_land_hard")) {
            if (tryHurdle(true) || tryPerch(false)) break; // a low ledge ahead / a perch
            // tru.exe (Wine): the stick behind her turns her round into a running jump; to a side, a standing one.
            // The take-off state is chosen at the press (chart S246: T283 standing S248 without the stick, else the
            // stick jump S245 / S247; the run's group S64: T60 / T52 the running jump S281 / S280) [O-data]. From the
            // run's start S64 the stick jump is T56: Jump pressed (cond 0x65 = 3), the state younger than 3 frames
            // (!cond 0x14 = 3) and the stick under full (!cond 0x191 = 404: the walk / a light stick) [O-data]; at full
            // stick a press there is the running jump (tru.exe under Wine, Up arrow, Space 50 ms after it: S281,
            // request 678, 16 ms after her run state began; w-GapsB10/s2/j1.txt).
            const bool starting = s_.state == State::Run && s_.clip == "ng_run_start" && wantsWalk &&
                                  s_.clipTime < clipBlend("", "ng_run_start").startSeconds + t_.stickJumpLeadFrames / 30.0f - 1e-4;
            s_.runJump = (s_.state == State::Run && !starting) || (wantsMove && diff > 1.75f);
            if (s_.runJump && s_.state != State::Run) s_.yaw = target;
            s_.state = State::JumpPrep; // launch velocity is set when the take-off ends
            s_.prepTime = 0, s_.prepRun = 0, s_.prepInPlace = false;
            // the stick jump runs on under the run start's root motion until it leaves the ground (JumpPrep)
            play(s_.runJump ? "ng_running_jump_forwards" : wantsMove ? "ng_run_start" : "ng_standing_jump", false);
            break;
        }
        // Drop (crouch button): at an edge drop to hang, running roll, else crouch while held.
        if (dropPressed && s_.state != State::Run && tryDropToHang()) break;
        if (dropPressed && s_.state == State::Run) {
            s_.state = State::Roll;
            play(s_.clip == "sprint_loop" ? "ng_roll_front_sprinting" : "ng_roll_front", false);
            break;
        }
        if (a.drop && s_.state != State::Run && s_.state != State::Land) {
            s_.state = State::Crouch;
            play("crouch_idleToCrouch", false);
            break;
        }
        // Wading (class 0x100): wading_idle, and wading_walk at any stick [I: the original's wading graph not decoded;
        // wading_walk_low and the wading turns / jumps unused]. Leaving it, the on-foot clips come back.
        const bool wade = s_.state != State::Land && wading();
        if (!wade && s_.clip.starts_with("wading_")) play(s_.state == State::Walk ? "ng_walk" : "ng_idle", true);
        if (wade) {
            if (wantsMove) {
                s_.yaw = approachAngle(s_.yaw, target, t_.turnRate * dt);
                s_.state = State::Walk;
                play("wading_walk", true);
            } else {
                s_.state = State::Idle;
                play("wading_idle", true);
            }
        } else
        switch (s_.state) {
        case State::Idle:
            if (!wantsMove) break;
            if (diff > 1.75f) { s_.state = State::Turn; play("ng_turn_center", true); }
            else if (wantsWalk) { s_.state = State::Walk; play("ng_walk", true); }
            else { s_.state = State::Run; play("ng_run_start", false); }
            break;
        case State::Turn: // yaw follows the turn clip's root rotation (applied after the clip advances)
            if (!wantsMove) { s_.state = State::Idle; play("ng_idle", true); }
            else if (diff < 0.2f) { s_.state = State::Idle; play("ng_idle", true); }
            break;
        case State::Walk:
            s_.yaw = approachAngle(s_.yaw, target, t_.turnRate * dt);
            if (!wantsMove) { s_.state = State::Idle; play("ng_idle", true); }
            else if (!wantsWalk) { s_.state = State::Run; play("ng_run", true); }
            break;
        case State::Run:
            // The run and sprint loops steer at a fixed rate (tru.exe under Wine, l4_temple, the stick swung 45 degrees:
            // 1.755 rad/s running, 1.835 sprinting, linear, a slight overshoot); the start clips keep ours [I].
            s_.yaw = approachAngle(s_.yaw, target, (s_.clip == "ng_run" ? t_.runTurnRate : s_.clip == "sprint_loop" ? t_.sprintTurnRate : t_.turnRate) * dt);
            s_.runTime = s_.clip == "ng_run" ? s_.runTime + dt : 0.0f;
            // The stick let go: the run loop S65 goes to S57 `ng_running_stop` (223 on) only after chart variable 374 = 15
            // frames in it (T176); before that, and from the run's start S63 and the sprint S59, the group's T40 stops
            // her on the spot (S39) [O-data; Wine: W let go 0.32 s into the loop, and out of a sprint: not a unit
            // further; 1.2 s into the loop: 266 further]. [I]: S39's settle clip (0.48 s in place) is ours' idle blend.
            if (!wantsMove && !(s_.clip == "ng_run" && s_.runTime * 30.0f >= t_.runStopFrames) && anims_.find("ng_running_stop")) {
                s_.state = State::Idle;
                play("ng_idle", true);
            } else if (!wantsMove) { s_.state = State::Stop; play("ng_running_stop", false); }
            else if (wantsWalk) { s_.state = State::Walk; play("ng_walk", true); }
            else if (s_.clip == "sprint_loop") { // sprint_loop root motion 1927 units/s (tru.exe: ~1860 on a curve)
                if (s_.sprintUsed >= t_.sprintSeconds) play("ng_sprint_to_exhaust", false);
                else if (!a.sprint) play("ng_run", true);
            } else if (s_.clip == "ng_sprint_to_exhaust") {
                if (clipDone()) play("ng_run_exhaust", false);
            } else if (s_.clip == "ng_run_exhaust") {
                if (clipDone()) play("ng_run", true);
            } else if (a.sprint && s_.sprintUsed <= t_.sprintSeconds - t_.sprintResume && (s_.clip == "ng_run" || clipDone()))
                play("sprint_loop", true);
            else if ((s_.clip == "ng_run_start" || s_.clip == "ng_running_land" || s_.clip == "ng_running_land_stumble") && clipDone())
                play("ng_run", true);
            break;
        case State::Stop:
            if (wantsMove && !wantsWalk) { s_.state = State::Run; play("ng_run", true); }
            else if (clipDone()) { s_.state = State::Idle; play("ng_idle", true); }
            break;
        case State::Land:
            if (clipDone()) { s_.state = State::Idle; play("ng_idle", true); }
            break;
        default: break;
        }
        const double t0 = s_.clipTime;
        const vec3 d = advanceClip(dt);
        if (s_.state == State::Turn) {
            // ng_turn_center: root Z rotation 0 -> -1.57 rad (a quarter turn right) over its keys; played
            // either way, the rotation magnitude per tick is the turn rate. Without the clip: turnRate.
            const float rest = wrapAngle(target - s_.yaw);
            const anim::Clip* c = anims_.find(s_.clip);
            const float step = c ? std::abs(rootYaw(*c, s_.clipTime, s_.loop) - rootYaw(*c, t0, s_.loop)) : t_.turnRate * dt;
            s_.yaw = wrapAngle(s_.yaw + std::copysign(std::min(step, std::abs(rest)), rest));
        }
        groundMove(toWorld(d), dt);
        if (s_.state == State::Idle || s_.state == State::Walk || s_.state == State::Run || s_.state == State::Stop)
            tryBeam("bbeam_walk_attach", false);
        const bool grounded = s_.state == State::Idle || s_.state == State::Walk || s_.state == State::Run || s_.state == State::Stop;
        if (grounded && wantsMove && tryWallHug(move)) break;
        if (grounded && wantsMove && glm::dot(move, xy(forward())) > 0.5f * mag &&
            (tryHurdle(false) || ((s_.state == State::Walk || s_.state == State::Run) && tryHurdleDown())))
            break;
        // Pushing into a climbable rock face starts climbing (a jump keeps its normal arc).
        if (wantsMove && glm::dot(move, xy(forward())) > 0.5f && !tryLadder(false)) tryClimb(false);
        if ((s_.state == State::Idle || s_.state == State::Walk || s_.state == State::Run || s_.state == State::Stop) && tryRail(false)) break;
        break;
    }
    case State::Crouch: {
        if (!a.drop && roomToStand()) { s_.state = State::Idle; play("ng_idle", true); break; }
        if (wantsMove) {
            s_.yaw = approachAngle(s_.yaw, target, t_.turnRate * dt);
            play("Crouch_Front", true);
        } else if (s_.clip != "crouch_idleToCrouch" || clipDone()) {
            play("crouch_Idle", true);
        }
        groundMove(toWorld(advanceClip(dt)), dt);
        break;
    }
    case State::Roll:
        groundMove(toWorld(advanceClip(dt)), dt);
        // The roll's end (chart S7, cond 0xC9 the clip done) [O-data]: T253 Crouch held (0x66 = 1) with the stick
        // pushed -> S80 Crouch_Front; T250 a low ceiling (PSCCF_LowCeiling 0x1F7) -> S90, the crouch group; T242 -> S3,
        // the ground group. [I] T249 (stick neutral -> S82 crouch_Idle, which stands at once without Crouch held and
        // with room) is taken as standing straight away.
        if (s_.state == State::Roll && clipDone()) {
            if ((a.drop && wantsMove) || !roomToStand()) { s_.state = State::Crouch; play(wantsMove ? "Crouch_Front" : "crouch_Idle", true); }
            else if (wantsMove && !wantsWalk) { s_.state = State::Run; play("ng_run", true); }
            else { s_.state = State::Idle; play("ng_idle", true); }
        }
        break;
    case State::Slide: {
        // Down the fall line of the floor under her root (heading = downhill). On a slide-flagged face
        // (Floor::Slide) the speed along the slope follows the chart's slide controller (tru.exe 0x73FFC0 PlayerSC_Slide_Update with the
        // props of state group S814 [O]): toward 35..45 units per frame by the slope angle 29..51 degrees at
        // slideAccel / slideDecel; while slope_transitionto plays toward slideEnterSpeed (S818's props; [I] that
        // the controller runs there). On a too-steep floor (Floor::Steep) gravity along it without friction or cap
        // (Wine: l3_main_bedroom roof, normal z 0.45: 51 -> 69 -> 91 units per 30 Hz frame, ~4.7k units/s^2 =
        // g sin 63 deg). A standable floor ends it through slope_slide_stumble_off (S821, T1699), nothing below falls.
        // Jump on a slide face [O chart + lara.drm query table; launch 0x7726D0 Player_LaunchFromJumpQuery -> 0x76FFC0 JumpQuery_ComputeVelocity: the state's jump query
        // (prop 541) +8 / +0xC / +0x10 = right / forward / up per 30 Hz frame in her frame, unscaled (its +0x2C bit 3
        // is clear), nothing of the slide's velocity kept]: sliding (S813 / S814, T1703) -> S805 slope_jumpF, q3 =
        // 69.53 forward + 34.77 up a frame; during slope_transitionto (S819) by the stick: forward T1704 slope_jumpF,
        // left T1710 slope_jumpL q40 = 48 aside + 30 forward + 53 up, right T1711 slope_jumpR q41 (its mirror), else
        // T1709 slope_jumpU q39 = 30 forward + 70 up. [I] the launch at the press (the clips' take-off frame is not
        // decoded) and the side's sign by the clip names. On a too-steep floor (not the chart's slide: the original is
        // in its falling states there) the old leap stays [I]: her velocity + the standing jump's 1441 up.
        advanceClip(dt);
        if (s_.clip != "slope_slidefront" && clipDone()) play("slope_slidefront", true);
        s_.fallStartZ = s_.pos.z; // sliding is not falling (no fall damage on the run-out)
        if (jumpPressed) {
            const auto here = col_.groundProbe(s_.pos + vec3(0, 0, t_.stepUp), t_.stepUp + t_.stepDown);
            s_.state = State::Jump;
            s_.fallStartZ = s_.pos.z;
            if (here && floorKind(*here) == Floor::Slide) {
                vec3 q(0.0f, 69.53f, 34.77f); // q3: right, forward, up per frame
                const char* clip = "slope_jumpF";
                if (s_.clip == "slope_transitionto") {
                    const vec2 f = xy(forward());
                    const float along = wantsMove ? glm::dot(move, f) : 0.0f, left = wantsMove ? move.x * -f.y + move.y * f.x : 0.0f;
                    if (wantsMove && along >= std::abs(left) && along > 0) q = vec3(0.0f, 69.53f, 34.77f);
                    else if (wantsMove && std::abs(left) > std::abs(along)) q = vec3(left > 0 ? -48.0f : 48.0f, 30.0f, 53.0f), clip = left > 0 ? "slope_jumpL" : "slope_jumpR";
                    else q = vec3(0.0f, 30.0f, 70.0f), clip = "slope_jumpU";
                }
                const vec3 f = forward(), r(f.y, -f.x, 0);
                if (const auto* jump = anims_.traversalQuery(3); std::string_view(clip) == "slope_jumpF" && jump &&
                    jumpToPole(markupSearch(*jump, false, wantsMove ? yawOf(move) : s_.yaw, wantsMove), 3, clip))
                    break;
                s_.vel = (r * q.x + f * q.y + vec3(0, 0, q.z)) * 30.0f;
                play(anims_.find(clip) ? clip : "NG_InAir_Feet_Forward_stage1", false);
            } else {
                s_.vel = vec3(xy(s_.vel), t_.jumpVz);
                play("NG_InAir_Feet_Forward_stage1", false);
            }
            break;
        }
        const auto g = col_.groundProbe(s_.pos + vec3(0, 0, t_.stepUp), t_.stepUp + t_.stepDown);
        if (!g) {
            if (!trySafetyDrop(s_.vel, "slope_slide_off_to_ledgeb")) startFall(s_.vel);
            break;
        }
        const float dl = glm::length(xy(g->normal));
        if (standable(s_.pos, *g) || dl < 1e-4f) {
            if (anims_.find("slope_slide_stumble_off")) {
                s_.vel = vec3(0), s_.landTime = 0;
                s_.state = State::Land;
                play("slope_slide_stumble_off", false);
            } else land(move);
            break;
        }
        if (!slideStep(*g, dl, dt)) {
            // Off the slide's end: an edge that carries a ledge is caught as from any ground state (T1713 -> S534, the
            // safety drop's attach states [O-chart]; Wine, l2_junglehub: off a 45-degree face she turned and hung);
            // [I] with slope_slide_off_to_ledgeb (request 1480, which no chart state names).
            if (!trySafetyDrop(s_.vel, "slope_slide_off_to_ledgeb")) startFall(s_.vel);
        }
        break;
    }
    case State::RailSlide:
        rail(jumpPressed, dropPressed, dt);
        break;
    case State::Beam:
        beam(move, jumpPressed, dropPressed, a.sprint, dt);
        break;
    case State::Climb:
        climb(glm::dot(move, move) > 0 ? a.move : vec2(0), jumpPressed, dropPressed, dt); // the stick as on screen: up = up the rock
        break;
    case State::Ladder:
        ladder(move, jumpPressed, dropPressed, dt);
        break;
    case State::Pillar:
        pillar(move, a.move, jumpPressed, dropPressed, dt);
        break;
    case State::Perch:
        if (s_.ledge >= 0 && size_t(s_.ledge) < col_.markup.size() && isPole(col_.markup[size_t(s_.ledge)])) poleTop(move, jumpPressed, dropPressed, dt);
        else perch(move, jumpPressed, dropPressed, dt);
        break;
    case State::WallHug:
        wallHug(move, jumpPressed, dropPressed, dt);
        break;
    case State::WallJump:
        wallJump(jumpPressed, dt);
        break;
    case State::GrappleThrow:
    case State::GrapplePull:
    case State::GrappleSwing:
    case State::GrappleRappel:
        grapple(move, a, jumpPressed, dropPressed, dt);
        // On the rope with her feet swimDepth under a water surface she lets go and swims (the l2_maproom wall ring over
        // the flooded room: a plain step off the bridge ends in the water without the rope). The depth is ours [I].
        if (s_.state == State::GrappleSwing || s_.state == State::GrappleRappel)
            if (const int w = waterAt(s_.pos); w >= 0 && s_.pos.z <= waterSurface(col_.markup[size_t(w)], vec2(s_.pos), waveSeconds_) - t_.swimDepth) {
                releaseGrapple(false);
                enterWater();
            }
        if (s_.state != State::GrappleRappel) s_.wallDriveTicks = 0;
        break;
    case State::DropToHang: {
        // the safety drop's blend onto the clip's start (dropToHang): the offset from where she was fades out linearly
        const float w0 = s_.flight > 0 ? s_.flight / kDropAttachBlend : 0.0f;
        const vec3 off = s_.climbFrom - s_.climbTo;
        const float offYaw = s_.climbYawFrom - s_.climbYawTo;
        s_.pos -= off * w0, s_.yaw -= offYaw * w0;
        s_.pos += advanceRoot(dt); // full root motion and turn, no collision (as ClimbUp)
        s_.flight = s_.flight - dt > 1e-4f ? s_.flight - dt : 0.0f;
        const float w1 = s_.flight > 0 ? s_.flight / kDropAttachBlend : 0.0f;
        s_.pos += off * w1, s_.yaw = wrapAngle(s_.yaw + offYaw * w1);
        if (clipDone()) {
            s_.flight = 0;
            s_.state = State::Hang;
            play("ledgeb_idle", true);
            placeOnLedge();
        }
        break;
    }
    case State::JumpPrep: {
        if (s_.prepInPlace && (s_.clip == "bbeam_jumpup_rftfwd" || s_.clip == "bbeam_jumpfwd_rftfwd")) { // off a balance beam (startBeamJump)
            advanceClip(dt);
            if (!clipDone()) break;
            const bool up = s_.clip == "bbeam_jumpup_rftfwd";
            s_.state = State::Jump;
            s_.flight = 0;
            s_.fallStartZ = s_.pos.z;
            s_.jumpQuery = up ? 104 : 102; // S914 and S912/S913 property 541, inherited search action 423
            if (up) {
                s_.vel = vec3(0, 0, kBeamJumpUpVz);
                s_.jumpAimed = true; // no wall jump (the straight-up queries carry the flag)
                play("bbeam_jump_vertical_stage2", false);
                if (const auto* profile = anims_.traversalQuery(104)) {
                    // S914's q104 sweep starts its hand arc 505.689 above the beam. It can acquire a
                    // handhold higher than the unaided vertical jump (e.g. l2_junglehub 641 -> 791).
                    const auto found = markupSearch(*profile, false, s_.yaw, false);
                    const auto& j = found.target;
                    if (found.known && j.markup >= 0 && j.frames > 0 && col_.markup[size_t(j.markup)].type == 1) {
                        s_.ledge = j.markup, s_.ledgeSeg = j.seg, s_.ledgeT = j.t, s_.ledgeSide = j.side;
                        s_.polePara = false;
                        s_.state = State::HangJump;
                        const vec3 goal = attachPose(j.markup, j.seg, j.t, j.side).first;
                        s_.aimFlags = found.flags;
                        s_.aimClass = found.cls;
                        // Wine l2_junglehub, +0xAC0 = 0x204. S535 rushes for 12 ticks on
                        // request 1460 before request 952 blends onto the grip. [I] Aim
                        // directly at our attach pose over the rush, as for the run jump.
                        if (found.flags & 4) {
                            s_.flight = 12.0f / 60;
                            s_.vel = (goal - s_.pos) / s_.flight;
                        } else {
                            s_.flight = j.frames / 30.0f;
                            s_.vel = aimVelocity(s_.vel, s_.pos, goal, s_.flight, t_.gravity);
                        }
                    }
                }
            } else {
                const auto* p = anims_.traversalQuery(102);
                const auto found = beamLanding(s_.yaw);
                if (jumpToPole(found, 102, "NG_InAir_Feet_Forward_stage1")) break;
                const auto& target = found.target;
                const float vz = p ? p->velocity.z * 30 : t_.runJumpVz;
                s_.vel = forward() * t_.runJumpSpeed + vec3(0, 0, vz);
                // A grip beyond the end permits S913, but the landing pose and height
                // below are only for the targets on which she stands. A ledge or
                // ladder must still be caught with the hands on the normal jump.
                const int type = target.markup < 0 ? -1 : col_.markup[size_t(target.markup)].type;
                if (type == 2 || type == 13 || type == 14) {
                    // 0x7236E0, descending root. S303 over 793 -> 806 lasts 17.939
                    // chart frames (+0x77C), longer than q102's closest approach.
                    const vec3 hit = pointOn(col_.markup[size_t(target.markup)], target.seg, target.t);
                    const float disc = vz * vz - 2 * t_.gravity * (hit.z - s_.pos.z);
                    if (disc >= 0) {
                        s_.aimLeft = (vz + std::sqrt(disc)) / t_.gravity;
                        s_.aimMarkup = target.markup, s_.aimSeg = target.seg, s_.aimT = target.t;
                        s_.aimSide = target.side, s_.aimPerch = true, s_.jumpAimed = true;
                        const vec3 goal = hit + markupVelocity(target.markup, target.seg, hit) * s_.aimLeft;
                        s_.vel = aimVelocity(s_.vel, s_.pos, goal, s_.aimLeft, t_.gravity);
                        s_.yaw = yawOf(xy(s_.vel));
                    }
                }
                if (!s_.jumpAimed)
                    s_.jumpAimed = aimGroundJump({74.32f, 42.54f}, 0, false, glm::radians(90.0f));
                play("NG_InAir_Feet_Forward_stage1", false);
            }
            break;
        }
        // Standing (S248, ng_standing_jump) and running (S280 / S281, ng_running_jump_forwards): the take-off clip from
        // where its request starts it (clipBlend) to its end = 10 and 2 frames; the stick jump: Tuning::stickJumpFrames.
        const bool running = s_.runJump;
        // S248's T280 [O-data]: the stick pushed during the standing take-off turns it into the stick jump (S245)
        if (!running && !s_.prepInPlace && wantsMove && s_.clip == "ng_standing_jump") {
            s_.prepTime = 0;
            play("ng_run_start", false);
        }
        const bool run = !running && s_.clip == "ng_run_start"; // the stick jump's run-up
        s_.prepTime += dt;
        if (run && wantsMove) s_.yaw = approachAngle(s_.yaw, target, t_.stickJumpTurn * dt);
        const vec3 d = rotYaw(run && wantsMove ? target : s_.yaw, advanceClip(dt));
        if (running || run) {
            const vec2 from = xy(s_.pos);
            groundMove(d, dt);
            s_.prepRun += glm::length(xy(s_.pos) - from);
        }
        if (s_.state != State::JumpPrep) break; // fell off during the take-off
        if (run ? s_.prepTime * 30.0f < t_.stickJumpFrames - 1e-3f : !clipDone()) break; // still on the ground
        // off a balance beam (prepInPlace): no run-up, the stick held at the take-off gives the jump along it [I]
        const bool stick = run || (!running && s_.prepInPlace && wantsMove);
        const float h = running ? t_.runJumpSpeed : stick ? t_.standJumpSpeed : 0.0f;
        if (stick && wantsMove) s_.yaw = target;
        s_.vel = forward() * h + vec3(0, 0, running ? t_.runJumpVz : stick ? t_.standMoveJumpVz : t_.jumpVz);
        s_.state = State::Jump;
        s_.flight = 0; // no pole fling's landing time (below)
        s_.fallStartZ = s_.pos.z;
        // q26 running, q43 with the stick, q2 standing (lara.drm query table) [O]; tru.exe under Wine: +0xA84 = 2
        // from a standing jump's take-off on
        s_.jumpQuery = running ? 1 : stick ? 43 : 2;
        const bool aimed = running    ? aimGroundJump({90.25f, 42.54f}, 300.0f, false, glm::radians(90.0f), true)
                           : stick   ? aimGroundJump({40.0f, 50.0f}, 0.0f, false, glm::radians(90.0f), false, true)
                                       : aimGroundJump({0.0f, 48.04f}, 300.0f, true, glm::radians(120.0f));
        s_.jumpAimed = aimed; // a markup target (a ledge, perch, beam or jump landing): no wall jump (chart cond 0x262)
        play(running ? "NG_InAir_Feet_Forward_stage1" : "NG_InAir_Feet_Forward_stage1_standing", false);
        if (s_.state == State::HangJump) break; // the running jump's straight rush (aimGroundJump)
        if (!running && !stick && standJumpToLedge()) break;
        tryPoleLeap();
        break;
    }
    case State::Jump:
    case State::Fall:
        if (s_.state == State::Jump && s_.jumpQuery == 54 && s_.clip.starts_with("grapple_rappel_free_jumpoff") && !s_.clip.ends_with("_inair")) {
            ropeTakeoff(dt);
            break;
        }
        if (s_.state == State::Jump && s_.clip.starts_with("grapple_rappel_jumpoff_")) {
            rappelTakeoff(dt);
            break;
        }
        if (s_.clip == "Wall_Hug_attach_bad_fall" && !clipDone()) {
            // S1246 -> T270: the clip carries her off the shelf before the free fall starts.
            s_.pos += advanceRoot(dt);
            break;
        }
        // A free leap off a hang: the take-off clip carries her (root motion, turn), then the stored velocity launches.
        if (s_.state == State::Jump && hangTakeOff(s_.clip) && s_.takeOffWait > 0) { s_.takeOffWait -= dt; break; }
        if (s_.state == State::Jump && hangTakeOff(s_.clip) && !clipDone()) {
            s_.pos += advanceRoot(dt);
            break;
        }
        // the half / quarter turns of a jump back from a ledge / ladder / pillar / pole top; air clips have no root motion
        if (s_.clip == "ledgeb_jump_back" || s_.clip == "ladder_jump_back" || s_.clip == "pillar_jump_back" ||
            s_.clip == "hpole_perch_Jump_back" || s_.clip == "hpole_perch_Jump_left" || s_.clip == "hpole_perch_Jump_right")
            advanceRoot(dt);
        else advanceClip(dt);
        // Swan dive (controls: moving forward, Jump then Crouch at once): crouch pressed while a forward ground jump
        // still rises [I: the chart's window is not decoded] turns it into ng_inair_swan_stage1 -> _stage2 -> the
        // _stage3 hold (lara.drm requests 67 / 69 / 68); the flight stays the jump's. It ends in land() (roll) or
        // enterWater() (swim_swan_land).
        if (s_.state == State::Jump && dropPressed && s_.vel.z > 0 && glm::length(xy(s_.vel)) > 1.0f &&
            s_.clip.starts_with("NG_InAir_Feet_Forward") && anims_.find("ng_inair_swan_stage1") && anims_.find("ng_inair_swan_stage3"))
            play("ng_inair_swan_stage1", false);
        if (swanClip(s_.clip)) {
            if (clipDone() && s_.clip == "ng_inair_swan_stage1" && anims_.find("ng_inair_swan_stage2")) play("ng_inair_swan_stage2", false);
            else if (clipDone() && s_.clip != "ng_inair_swan_stage3") play("ng_inair_swan_stage3", true);
        } else if (s_.state == State::Jump && clipDone() &&
                   // Request 73 starts on key 1 and holds its final key until the aimed catch.
                   !(s_.jumpQuery == 17 && s_.jumpAimed && s_.flight > 0) &&
                   // 814/815 have no queued successor. Keep the pose to contact; if the catch
                   // is missed, resume the falling animation at the hard-fall threshold [I].
                   !(s_.jumpQuery == 54 && s_.clip.ends_with("_inair") && s_.fallStartZ - s_.pos.z < t_.landHardFall))
            play(s_.clip == "NG_InAir_Feet_Forward_stage2" ? "NG_InAir_Feet_Forward_stage3" : "NG_InAir_Feet_Forward_stage2",
                 s_.clip == "NG_InAir_Feet_Forward_stage2");
        else if (s_.state == State::Fall && clipDone()) play("NG_InAir_Feet_Forward_stage3", true); // after a let-go clip
        if (s_.state == State::Jump && s_.clip.starts_with("NG_InAir") && tryPoleLeap()) break;
        if (aimedDrop(s_)) {
            // 0x764D80: attach when the time left is within half a tick.
            // Keep the swept fall if blocked or the target has moved away.
            if (s_.aimLeft <= dt * 0.5f) {
                if (size_t(s_.aimMarkup) < col_.markup.size() && size_t(s_.aimSeg) + 1 < col_.markup[size_t(s_.aimMarkup)].points.size() &&
                    col_.markup[size_t(s_.aimMarkup)].type == 1 && glm::distance(s_.pos, s_.climbFrom) <= t_.grabWindow &&
                    glm::distance(pointOn(col_.markup[size_t(s_.aimMarkup)], s_.aimSeg, s_.aimT), s_.climbTo) < kSkin) {
                    s_.ledge = s_.aimMarkup;
                    s_.ledgeSeg = s_.aimSeg;
                    s_.ledgeT = s_.aimT;
                    s_.ledgeSide = s_.aimSide;
                    s_.aimLeft = 0;
                    s_.regrabCooldown = 0;
                    // Pattern 1461's last pose uses the previous velocity; 952
                    // takes the impact velocity (0x7508E3 -> 0x744710).
                    const auto weight = [](float vz) { return std::clamp(-vz / (30 * kDropDownSpeed), 0.0f, 1.0f); };
                    const vec2 offset = bracedOffset(glm::length(xy(s_.vel)) / 30, weight(s_.vel.z + t_.gravity * dt));
                    playMix("ledgeb_attach_M", "ledgeb_attach_D", weight(s_.vel.z));
                    s_.vel = vec3(0);
                    s_.state = State::Hang;
                    const auto [to, yaw] = attachPose(s_.ledge, s_.ledgeSeg, s_.ledgeT, s_.ledgeSide);
                    s_.climbFrom = to + rotYaw(yaw, vec3(0, offset.x - kBracedDepth, kBracedHeight - offset.y));
                    s_.climbYawFrom = s_.yaw;
                    s_.pos = bracedCatch(anims_, s_, to, yaw, dt);
                    break;
                }
                s_.aimMarkup = -1;
            } else s_.aimLeft -= dt;
        }
        // A pole fling onto a platform's ledge (poleFling): down on the ledge's point when its flight time runs out
        // (tru.exe: the tick before the floor, 3.3 short of it, then on the line [O]).
        if (s_.state == State::Jump && s_.jumpAimed && s_.flight > 0) {
            s_.flight -= dt;
            if (s_.flight < 1e-4f) {
                s_.flight = 0;
                s_.pos = s_.climbTo;
                land(move);
                break;
            }
        }
        {
            // tru.exe's chart tests the wall jump every game frame (half a 30 Hz frame apart at the 60 Hz of the Wine
            // traces, as ours' ticks: chimney4-wine.txt h1 takes the walls 6.0 and 5.5 frames into the rebounds). A jump
            // back off a wall (77.27 up a frame) comes inside the attach's zVel window (<= 9 x 5.72443) 4.5 frames in.
            // 0x7594C0 WallJump_Probe first asks the jump query in effect (player +0xA84 -> 0x6F1950 Player_GetQueryProfile): flag 0x80 of its +0x2C flags means no
            // wall jump at all. The queries that carry it are the falls and the jumps launched straight up (q2 the
            // standing jump, q10 hang up, q23 ladder up, q31 DICE up, q35 pole top up, q55 the wall hug's twist), none
            // of the ones with a horizontal launch [O-data]; tru.exe under Wine: a standing jump 111 from l2_junglehub's
            // unflagged column face is a plain 201.6 jump [O-runtime, docs/REFERENCE_COMPARISON.md].
            if (s_.state == State::Jump && s_.jumpTime == 0 && glm::length(xy(s_.vel)) < 1.0f) s_.jumpAimed = true, s_.flight = 0;
            if (s_.state == State::Jump) airBrake(move);
            // 0x73EDC0 only updates a live target. The static sill keeps the solved velocity.
            if (rappelToLip(s_)) {
                if (size_t(s_.aimMarkup) < col_.markup.size() && col_.markup[size_t(s_.aimMarkup)].velocity.empty())
                    s_.aimLeft -= dt;
                else reaimJump(dt);
                if (rappelLanding(dt)) break;
            } else if (s_.state == State::Jump && s_.jumpAimed) reaimJump(dt);
            if (s_.state != State::Jump && s_.state != State::Fall) break; // the aim ended on a pillar
            if (s_.state == State::Jump) s_.jumpTime += dt;
            const bool test = s_.state == State::Jump && !s_.jumpAimed;
            // tru.exe under Wine: an aimed jump at a pillar flies through its column's collision (the root reaches 158 from the axis, the capsule
            // 63 + the shaft 101 would stop it at 164); a plain ballistic step
            if (s_.state == State::Jump && s_.aimMarkup >= 0 && col_.markup[size_t(s_.aimMarkup)].type == 15) {
                const float step = s_.aimLeft < 0 ? dt + s_.aimLeft : dt; // the last step is the flight's remaining time, not a whole tick
                s_.pos += s_.vel * step + vec3(0, 0, -0.5f * t_.gravity * step * step);
                s_.vel.z -= t_.gravity * step;
                // the flight's end (S304 -> S1187 on the tick of its last step): the pillar's air attach (aimAtPillar)
                if (s_.aimLeft <= 1e-4f) attachPillar(size_t(s_.aimMarkup), true, s_.climbFrom.z);
            } else
            airMove(dt, move);
            if (test && s_.state == State::Jump && tryWallJump()) break;
        }
        if ((s_.state == State::Jump || s_.state == State::Fall) && s_.vel.z <= 0) enterWater();
        break;
    case State::HangJump: {
        if (s_.ledge < 0) { startFall(s_.vel); break; } // target lost (loaded mid-flight)
        if (s_.jumpQuery == 37 && s_.clip == "perch_jump_forward") {
            const vec3 delta = advanceRoot(dt);
            if (!clipDone()) {
                s_.pos += delta;
                break;
            }
            // S296 begins on the terminal sample. In the PC capture 663 runs from
            // 50 to 950 time units, with the launch position held on the next tick.
            const vec3 hit = pointOn(col_.markup[size_t(s_.ledge)], s_.ledgeSeg, s_.ledgeT);
            const auto* p = anims_.traversalQuery(37);
            // +0xA50 is the grip offset from the root at the start of the attach.
            // At 805, PC reads (-222.59,-11.531,429.91) at yaw -178.258 degrees,
            // giving +0x77C = 16.2958 chart frames for initial vz 42.5355. [I]
            // Use that local offset until the attach blend weights are decoded.
            const vec3 catchPoint = hit - rotYaw(s_.yaw, vec3(4.76f, -222.84f, 429.91f));
            const float vz = p ? p->velocity.z * 30 : t_.runJumpVz;
            const float dz = catchPoint.z - s_.pos.z, disc = vz * vz - 2 * t_.gravity * dz;
            s_.flight = disc < 0 ? std::sqrt(2 * dz / t_.gravity) : (vz + std::sqrt(disc)) / t_.gravity;
            s_.flight = std::max((p ? p->flight.minFrames : 8.0f) / 30, s_.flight);
            const vec3 goal = catchPoint + markupVelocity(s_.ledge, s_.ledgeSeg, hit) * s_.flight;
            s_.vel = aimVelocity(s_.vel, s_.pos, goal, s_.flight, t_.gravity);
            play("NG_InAir_Feet_Forward_stage1", false);
            break;
        }
        // S666 T1225 releases the parallel fling at AnimationEnded (0x783840).
        const bool parallelFling = s_.jumpQuery == 32 && s_.clip == "hpole_para_fling";
        const bool perchJump = (s_.jumpQuery == 33 || s_.jumpQuery == 34) &&
                               (s_.clip == "hpole_perch_Jump_forward" || s_.clip == "hpole_perch_Jump_back");
        if (s_.vel == vec3(0) && (parallelFling || perchJump)) {
            if (parallelFling) s_.pos += toWorld(advanceClip(dt));
            else s_.pos += advanceRoot(dt);
            if (clipDone()) {
                // [I] As for a ground jump, use the hit frame for the flight. Wine q33 at 864
                // spends 37 ticks in S296 (the query hit is 18.8 frames at 30 Hz).
                const vec3 target = attachPose(s_.ledge, s_.ledgeSeg, s_.ledgeT, s_.ledgeSide, parallelFling).first;
                s_.vel = aimVelocity(s_.vel, s_.pos, target, s_.flight, t_.gravity);
                if (parallelFling) play("NG_InAir_Feet_Forward_stage1", false);
            }
            break;
        }
        const bool takeOff = hangTakeOff(s_.clip);
        if (takeOff && s_.takeOffWait > 0) { s_.takeOffWait -= dt; break; }
        if (takeOff && s_.vel == vec3(0)) { // the take-off clip's root motion (and turn), then the launch
            s_.pos += advanceRoot(dt);
            if (clipDone()) launchHangJump();
            break;
        }
        if (takeOff || s_.clip == "hpole_perch_Jump_back" || s_.clip == "ladder_jump_back") advanceRoot(dt);
        else advanceClip(dt);
        // Node 153 queues 46 -> 47 for q32, including 1309 with a live pole target.
        if (s_.jumpQuery == 32 && s_.clip == "NG_InAir_Feet_Forward_stage1" && clipDone())
            play("NG_InAir_Feet_Forward_stage2", false);
        const float step = std::min(dt, s_.flight);
        // Pattern 1403 turns 150 degrees. Finish facing the ledge in flight
        // rather than rotating her whole body on contact [I: linear residual].
        if (s_.clip == "Wall_hug_Jump_Up_Twist" && col_.markup[size_t(s_.ledge)].type == 1 && s_.flight > 0) {
            const vec2 dir = segDir(col_.markup[size_t(s_.ledge)], s_.ledgeSeg);
            const float facing = yawOf(vec2(dir.y, -dir.x) * s_.ledgeSide);
            s_.yaw = wrapAngle(s_.yaw + wrapAngle(facing - s_.yaw) * (step / s_.flight));
        }
        // tryPoleLeap, the running jump's rush, the DICE jump up onto a ledge: no gravity
        // Although they share the air clip, the wall (q12) and beam (q102) pole jumps use aimVelocity's gravity arc.
        const bool ballistic = s_.jumpQuery == 12 || s_.jumpQuery == 17 || s_.jumpQuery == 32 ||
                               s_.jumpQuery == 37 || s_.jumpQuery == 44 || s_.jumpQuery == 102;
        const bool straight = (s_.clip.starts_with("NG_InAir") && !ballistic) ||
                              (s_.clip == "bbeam_jump_vertical_stage2" && (s_.aimFlags & 4)) ||
                              (s_.clip.starts_with("DICE_") && s_.clip.ends_with("jump_up"));
        s_.pos += s_.vel * step + vec3(0, 0, straight ? 0.0f : -0.5f * t_.gravity * step * step);
        if (!straight) s_.vel.z -= t_.gravity * step;
        s_.flight -= step;
        if (s_.flight > 0) break;
        const auto& target = col_.markup[size_t(s_.ledge)];
        if (target.type == 9) { catchLadder(); break; } // a ladder jump onto a ladder
        if (target.type == 13) {
            // Keep the aimed segment and landing heading, as on S829. A fresh
            // proximity search here can reverse her or pick a different perch.
            s_.pos = pointOn(target, s_.ledgeSeg, s_.ledgeT);
            s_.vel = vec3(0);
            s_.state = State::Perch;
            const bool saving = badAttach(s_.pos.z);
            s_.savingGrab = saving ? t_.savingGrabSeconds : 0.0f;
            play(saving ? "perch_attach_air_bad" : "perch_attach_air", false);
            break;
        }
        const bool pole = isPole(target);
        const std::string_view attach = pole ? (s_.polePara ? "Hpole_para_attach_S" : "Hpole_perp_attach_M")
                                        : s_.jumpQuery == 37 ? "ledgeb_attach_M"
                                        : s_.clip.ends_with("jump_up") || s_.clip == "Wall_hug_Jump_Up_Twist" ? "ledgeb_attach_U" // also DICE_<s>_jump_up (Climb.cpp)
                                        : s_.clip == "ledgeb_jump_back" || s_.clip == "ladder_jump_back" ? "ledgeb_attach_F"
                                                                         : "ledgeb_attach_S";
        // a ledge far under where the leap began: the saving grab (Player::badAttach)
        const bool saving = !pole && badAttach(pointOn(target, s_.ledgeSeg, s_.ledgeT).z - anims_.hangHandOffset.z);
        s_.vel = vec3(0);
        s_.state = pole ? State::PoleHang : State::Hang;
        s_.takeOffWait = 0;
        s_.savingGrab = saving ? t_.savingGrabSeconds : 0.0f;
        play(saving ? "ledgeb_bad_attach_M" : attach, false);
        if (s_.jumpQuery == 37 && s_.clip == "ledgeb_attach_M")
            s_.climbFrom = s_.pos, s_.climbYawFrom = s_.yaw;
        else placeOnLedge();
        break;
    }
    case State::Hang:
    case State::Shimmy: {
        const vec2 right(std::sin(s_.yaw), -std::cos(s_.yaw));
        const float lateral = glm::dot(move, right);
        // The saving grab (chart S528 with action 2101: enter 0x75E5C0 PSCAF_GrabHelperObject_Enter, exit 0x75E6E0 PSCAF_GrabHelperObject_Exit; S565 -> S566 / S567
        // ledgeb_bad_attach_*): the Interact press pulls her up (input action 75 = virtual button 0, message 0x200004B
        // -> 0x768C90 Player_BadAttachRecover: result 2 -> T734 / T736, ledgeb_bad_attach_recover); when player timer 2 (the difficulty's frames,
        // 0x75E5EC in PSCAF_GrabHelperObject_Enter; counted down at 0x6EE24E in Player_UpdateTimers) runs out, message 0x9E -> 0x768CC0 Player_BadAttachTimeout: result 3 -> T735, she falls; Crouch
        // lets go (T553); Jump does nothing [O]. The press may come one chart frame early (ButtonTime::buffer [I]).
        if (s_.savingGrab > 0) {
            s_.savingGrab = std::max(0.0f, s_.savingGrab - dt);
            if (b.interact.buffered()) b.interact.take(), s_.savingGrab = 0, play("ledgeb_bad_attach_recover", false);
            else if (s_.savingGrab <= 0 || dropPressed) {
                s_.savingGrab = 0;
                s_.pos -= forward() * 20.0f;
                s_.regrabCooldown = 0.4f;
                startFall(vec3(0));
                break;
            }
            if (!clipDone()) advanceClip(dt);
            placeOnLedge();
            break;
        }
        if (dropPressed) {
            // T553 -> S522, action 423, property 541 = q44 (lara.drm). Both a
            // horizontal pole and a lower handhold can be targets. At l2_hubhall
            // 755 -> 751, the hands cross the lower ledge before the usual
            // re-grab delay expires. PC uses S1037 then S533 after 22 ticks.
            // Outside straight braced drops, let the falling hands test actual
            // contact upon entering the next grip's vertical window [I].
            // A settled q44 grip already has the clearance of the released root.
            const vec3 offWall = aimedDrop(s_) && bracedIdle(s_.clip) ? s_.pos : s_.pos - forward() * 20.0f;
            s_.aimMarkup = -1; // a new release can interrupt S533
            float lockout = 0.4f;
            vec3 release(0);
            if (const auto* p = anims_.traversalQuery(44)) {
                const auto found = markupSearch(*p, false, s_.yaw, false);
                if (jumpToPole(found, 44, "NG_InAir_Feet_Forward_stage3")) break;
                const auto& hit = found.target;
                if (found.known && hit.markup >= 0 && hit.markup != s_.ledge && col_.markup[size_t(hit.markup)].type == 1) {
                    const vec3 from = pointOn(col_.markup[size_t(s_.ledge)], s_.ledgeSeg, s_.ledgeT);
                    const vec3 to = pointOn(col_.markup[size_t(hit.markup)], hit.seg, hit.t);
                    const float dz = from.z - to.z;
                    if (dz > 2 * t_.grabWindow) {
                        // The legacy root is offset laterally from the grip. Project the
                        // released grip, not the root, onto the selected segment.
                        const auto& next = col_.markup[size_t(hit.markup)];
                        const auto along = segDir(next, hit.seg);
                        const float gripT = hit.t + glm::dot(xy(from - to), along);
                        const vec3 grip = pointOn(next, hit.seg, gripT);
                        if (!found.uncertain && gripT >= 0 && gripT <= segLen(next, hit.seg) &&
                            glm::length(xy(grip - from)) < kSkin && markupVelocity(hit.markup, hit.seg, grip) == vec3(0) &&
                            glm::dot(xy(forward()), vec2(along.y, -along.x) * hit.side) >= 0.5f &&
                            from.z - grip.z < t_.badAttachFall && !hangFree() && !hangFreeAt(hit.markup, hit.seg, gripT, hit.side)) {
                            const auto flight = bracedDrop(*p, from.z - grip.z, forward(), t_.gravity);
                            s_.pos = offWall;
                            startFall(flight.velocity);
                            s_.jumpQuery = 44;
                            s_.aimMarkup = hit.markup;
                            s_.aimSeg = hit.seg;
                            s_.aimT = gripT;
                            s_.aimSide = hit.side;
                            s_.aimLeft = flight.seconds - dt;
                            s_.regrabCooldown = flight.seconds;
                            s_.climbTo = grip;
                            s_.climbFrom = s_.pos + s_.vel * flight.seconds -
                                vec3(0, 0, 0.5f * t_.gravity * flight.seconds * flight.seconds);
                            airMove(dt, move); // S1037 already integrates on the release tick
                            break;
                        }
                        lockout = std::min(lockout, std::sqrt(2 * (dz - t_.grabWindow) / t_.gravity));
                        // A projecting rim can deflect a vertical fall before the hands get there. AirborneUpdate
                        // aims at the attach pose using the time left (tru.exe 0x7525ff..0x75261a). [I] Seed that
                        // velocity once at release; keep the normal swept fall and hand contact, not a forced attach.
                        if (hit.frames > 0 && glm::dot(from - to, forward()) > t_.grabReach) {
                            const auto goal = attachPose(hit.markup, hit.seg, hit.t, hit.side).first;
                            const float time = hit.frames / 30.0f;
                            release = aimVelocity(release, offWall, goal, time, t_.gravity);
                            lockout = std::min(lockout, time);
                        }
                    }
                }
            }
            s_.pos = offWall;
            s_.regrabCooldown = lockout;
            startFall(release);
            // A balance beam below is a target: tru.exe under Wine (l1_ship_sinking_hall, Crouch on bar 238 60 beside
            // beam 233's line) flies onto the beam's line, 116 down, in 0.25 s from a start 5.55 up a frame, a
            // jump-to-target solve (0x73EDC0 Player_ReaimJumpToTarget re-aims at MUD 0x10000 markup) [O-runtime]. Ours: the beam point nearest her
            // root within 150 horizontally and 0..600 down [I], reached at the free fall's time for that drop [I];
            // tryBeam catches her on arrival.
            bool found = false;
            OnLine on;
            for (const auto& m : col_.markup)
                if (m.type == 14)
                    if (const OnLine o = closestOn(m, s_.pos);
                        o.seg >= 0 && o.dist <= 150.0f && s_.pos.z - o.q.z > 0 && s_.pos.z - o.q.z <= 600.0f && (!found || o.dist < on.dist))
                        on = o, found = true;
            if (found) s_.vel = vec3(xy(on.q - s_.pos) / std::sqrt(2.0f * (s_.pos.z - on.q.z) / t_.gravity), 0);
            break;
        }
        if (hangHold(glm::dot(move, xy(forward())), jumpPressed, dt)) break;
        if (hangCorner(lateral, glm::dot(move, xy(forward())), jumpPressed, dt)) break;
        if (hangReach(lateral, jumpPressed, dt)) break;
        // Leaning into a jump while the stick points that way (lara.drm hang group: S435 up with the up-jump query q10,
        // S449 / S450 sideways at the ledge's end (LookaheadResult 642) with q7 / q8, S436 / S457 back with q9 / q110 [O-data]):
        // ledgeb_idle_to_jump_<way>_antic, the ledgeb_jump_<way>_antic loop, released ledgeb_jump_<way>_antic_to_idle
        // (left: the right ones mirrored). ledgeb_jump_back starts in the back lean's pose and ledgeb_jump_right_from_antic
        // in the side one's [O: clip poses]. tru.exe under Wine (l3_main_bedroom ledge 973, a climbable top): the stick held
        // up keeps her in S434 (no climb), right in S457 -> S449, until released (back to S444) [O]; which clip each
        // lean state's request plays is [I: by name] (the group's requests are not decoded).
        const float fw = glm::dot(move, xy(forward()));
        const auto& lm = col_.markup[size_t(s_.ledge)];
        const float along = glm::dot(right, segDir(lm, s_.ledgeSeg)) * lateral; // > 0: toward the polyline's end
        // On PC, the grip centre (+0xCA0) at the end of 870/872/874/876 stops 79 units
        // from the vertex, including the take-off for the wide gap and the final pull-up.
        const bool open = lm.type == 1 && !(collision::mud(lm) & 4u) && anims_.traversalQuery(86) && anims_.traversalQuery(87);
        const float stop = open ? std::min(kLedgeInset, 0.5f * segLen(lm, s_.ledgeSeg)) : 1.0f;
        const bool atEnd = along > 0 ? size_t(s_.ledgeSeg) + 2 >= lm.points.size() && s_.ledgeT >= segLen(lm, s_.ledgeSeg) - stop
                                     : s_.ledgeSeg == 0 && s_.ledgeT <= stop;
        // The lean plays only when the hang jump query has a target (the anim graph natives 1/78 = player +0xBF4, the query's target markup,
        // != 0, and 1/81 = it is the attached ledge itself; docs/re/PLAYER_CHART.md): nodes 23 (up lean S434 / S435) and 32 (side lean S449 /
        // S450) play ledgeb_idle without one, node 23 also when the target is the ledge she hangs from; node 27 (back lean S436 / S457)
        // loops ledgeb_untargeted_jump_back_antic (request 977) with none, straight from and back to the idle [O: decomp of the nodes' programs
        // + Wine l3_main_bedroom ledge 973, w2/Sweep19Ledge ledge19/up_hold, back_hold, right_end: S435 plays 954 although +0xBF4 = the attached
        // ledge, S457 plays 977, S450 plays 954 for 550 ticks].
        const bool sideEnd = std::abs(lateral) > 0.5f && atEnd;
        if (sideEnd && open && !jumpPressed && !(s_.clip.contains("attach") && !clipDone()) &&
            startHangCorner(s_.ledgeSeg, along, lateral))
            break;
        std::string_view way = sideEnd ? "right" : std::abs(lateral) > 0.5f ? "" : fw < -0.5f ? "back" : fw > 0.5f ? "up" : "";
        // Free hang: no side jump (T573..T580 need cond 691); node 27's back lean is the untargeted loop 1005.
        const bool fh = hangFree();
        bool untargetedBack = false;
        if (fh) {
            untargetedBack = way == "back";
            if (way == "right") way = "";
        } else if (way == "right" && hangJumpTarget(lateral > 0 ? 1 : -1).markup < 0) way = "";
        else if (way == "up") {
            if (const int t = hangJumpTarget(0).markup; t < 0 || t == s_.ledge) way = "";
        } else if (way == "back") untargetedBack = hangJumpTarget(2).markup < 0;
        const bool leaning = s_.clip.starts_with("ledgeb_idle_to_jump_") || s_.clip == "ledgeb_untargeted_jump_back_antic" || s_.clip == "ledgeu_drop_antic_untargeted" ||
                             (s_.clip.starts_with("ledgeb_jump_") && s_.clip.ends_with("_antic") && !s_.clip.ends_with("from_antic"));
        // The braced pull-up is request 957 `ledgeb_jumpuptostand` (0.832 s) [O: anim node 26's program (class 2 -> 957) and Wine w2/Batch20LedgeHang mid_pullup: S456's pattern
        // is 957 for its 49 ticks, 231 in and 494 up]; ledgeb_climbup_fast (request 1002) is the quick one out of a catch (T558), not ported. The old name stays for a library without it.
        const std::string_view pullUp = anims_.find("ledgeb_jumpuptostand") ? "ledgeb_jumpuptostand" : "ledgeb_climbup_fast";
        // A climb-up clip (State::ClimbUp): started where it expects the ledge - its hands (at the start time) on the
        // ledge in x/y, its root at the clip's end on the ledge top (end - start rise); nothing to snap at the end.
        // The start frame is where the blend ends. Starting 1003 at frame 5 would skip 133 units of rise.
        const auto climb = [&](std::string_view clip) {
            s_.state = State::ClimbUp;
            play(hangClip(clip), false);
            const anim::Clip* c = anims_.find(s_.clip);
            if (const auto h = c ? anims_.handsAt(*c, s_.clipTime) : std::nullopt) {
                const float rise = rootTranslation(*c, c->durationSeconds(), false).z - rootTranslation(*c, s_.clipTime, false).z;
                const vec3 hang = fh ? anims_.hangFreeHandOffset : anims_.hangHandOffset;
                s_.pos += toWorld({hang.x - h->x, hang.y - h->y, hang.z - rise});
                reseated_ = true;
            }
            // S456 samples its first half-frame on entry (Wine hang_jump_up).
            s_.pos += toWorld(advanceClip(dt));
        };
        // Pulling up (chart S439, entered by the Jump press with a top to climb onto; tru.exe under Wine, l4_temple ledge
        // 1155): Jump let go -> S456, the pull-up (T608; Wine: it starts 13 ms after the release and she stands 0.82 s
        // later, 231 in and 494 up); Jump held longer than the buttons' 15 frames, with the stick up or neutral (T567: cond
        // 0x65 mode 0x65, state time >= 10) -> S440, the handstand `ledgeb_climbupflair` (Wine: 0.50 s after the press,
        // 2.47 s long, the same 228.5 in and 494 up). Crouch lets go as from any hang. [I]: the waiting pose (ours keeps
        // the hang's idle).
        if (s_.pullWait >= 0 && !jumpPressed) {
            s_.pullWait += dt;
            const bool flair = b.jump.down && b.jump.heldLong(t_.holdLongFrames) && s_.pullWait * 30.0f >= 10.0f &&
                               std::abs(lateral) <= 0.5f && fw >= -0.5f;
            if (!b.jump.down || flair) {
                s_.pullWait = -1;
                if (hangClearance() != 2) break; // the top got blocked meanwhile
                if (flair) climb("ledgeb_climbupflair");
                else climb(pullUp);
                break;
            }
            s_.state = State::Hang;
            play(hangClip("ledgeb_idle"), true);
            advanceClip(dt);
            placeOnLedge();
            break;
        }
        if (jumpPressed) {
            const int kind = std::abs(lateral) > 0.5f ? (lateral > 0 ? 1 : -1) : fw < -0.5f ? 2 : 0;
            const bool fromLean = leaning && kind != 0 && kind != 2; // the side lean's own take-off
            const int cls = kind == 0 ? hangClearance() : 0;
            // A top to climb onto: Jump pressed goes to the chart's S439, which waits on the button (below).
            // With the stick up she is in the lean S435, whose Jump press pulls up at once (T613; Wine).
            if (cls == 2 && fw <= 0.5f && anims_.find("ledgeb_climbupflair")) { s_.pullWait = 0; break; }
            if (cls == 2) climb(pullUp);
            else if (cls == 5) climb("ledgeb_jumpuptocrouch"); // S439 T615 -> S455 -> crouch_Idle [O-data; clip by name I]
            else if (cls == 8) startHangToWallHug();          // S439 T697 -> S1251 shelf pull-up
            else if (kind == 0 && tryHangToBeam()) {
            } else if (fh) { // the free hang has no jump: she stays hanging [O: no transition from S439 for it in the chart]
            } else if (startHangJump(kind)) {
                if (fromLean) play("ledgeb_jump_right_from_antic", false, 1, kind == -1);
            } else if (kind == 0 && hangJumpToHold()) { // no ledge over her, but a free-climb hold in the up-jump's reach
            } else if (kind != 0) { // nothing there: a free leap, launched when the take-off clip ends (State::Jump)
                const vec2 dir = kind == 2 ? -xy(forward()) : glm::vec2(right * float(kind));
                s_.vel = vec3(dir * (kind == 2 ? t_.hangLeapBack : t_.hangLeapSide), t_.hangLeapVz);
                s_.ledge = -1;
                s_.regrabCooldown = 0.55f; // take-off clip (0.23 s) + 0.3
                s_.state = State::Jump;
                s_.jumpQuery = kind == 2 ? 9 : kind < 0 ? 7 : 8; // the leap's query still runs [I: its record's heights]
                s_.fallStartZ = s_.pos.z;
                play(kind == 2 ? "ledgeb_jump_back" : fromLean ? "ledgeb_jump_right_from_antic" : "ledgeb_jump_right", false, 1, kind == -1);
            } // else: no top to climb onto, no beam and nothing to jump to: she stays hanging (the chart's S439 has no
              // way on for class 1) [I: what tru.exe shows]
            break;
        }
        if (s_.state == State::Hang && (s_.clip.starts_with("ledgeb_attach") || s_.clip.starts_with("ledgeu_attach") || s_.clip.starts_with("ledgeb_bad_attach") ||
                                        s_.clip.ends_with("_antic_to_idle")) && !clipDone()) {
            advanceClip(dt);
            if ((s_.jumpQuery == 37 || aimedDrop(s_)) && s_.clip == "ledgeb_attach_M") {
                // Both catches align the heading in 8 ticks. Only the jump (q37)
                // uses the approximate 18-tick ease onto the moving grip.
                const float ticks = float(s_.clipTime - s_.clipStart) * 60;
                const auto [to, yaw] = attachPose(s_.ledge, s_.ledgeSeg, s_.ledgeT, s_.ledgeSide);
                s_.pos = s_.jumpQuery == 44 ? bracedCatch(anims_, s_, to, yaw, dt)
                                           : glm::mix(s_.climbFrom, to, glm::smoothstep(0.0f, 18.0f, ticks));
                s_.yaw = wrapAngle(s_.climbYawFrom + wrapAngle(yaw - s_.climbYawFrom) * std::min(1.0f, ticks / 8));
            }
            break;
        }
        // T554 -> S434, node 23. Native 1/82 (0x6EA5A0) tests raw clearance, not hangClearance's folded 11.
        // With a target, release or clip end plays S446/958 before a tick of idle (Wine ch_hang_right_hold).
        if (fh && (way == "up" || s_.clip == "ledgeu_climbup_to_idle" ||
                   (s_.clip == "ledgeu_climbup_antic" && way.empty() && std::abs(lateral) <= 0.3f))) {
            s_.state = State::Hang;
            if (way.empty()) play("ledgeu_climbup_to_idle", false);
            else if (s_.clip != "ledgeu_climbup_to_idle" && s_.clip != "ledgeu_climbup_antic" &&
                     s_.clip != "ledgeu_climbup_antic_untargeted") {
                const int cls = hangClearanceClass();
                const bool target = cls != 0 && cls != 11;
                play(target ? "ledgeu_climbup_antic" : "ledgeu_climbup_antic_untargeted", !target);
            }
            advanceClip(dt);
            if (clipDone()) {
                if (s_.clip == "ledgeu_climbup_antic") play("ledgeu_climbup_to_idle", false);
                else play("ledgeu_idle", true);
            }
            placeOnLedge();
            break;
        }
        if (!way.empty()) {
            const bool mirror = way == "right" && lateral < 0;
            s_.state = State::Hang;
            if (untargetedBack) { // request 977: the loop from the idle at once, no entry clip
                play(hangClip("ledgeb_untargeted_jump_back_antic"), true);
            } else {
                const std::string in = "ledgeb_idle_to_jump_" + std::string(way) + "_antic", loop = "ledgeb_jump_" + std::string(way) + "_antic";
                if (s_.clip == in && clipDone()) play(loop, true, 1, mirror);
                else if (s_.clip != in && s_.clip != loop) play(in, false, 1, mirror);
            }
            advanceClip(dt);
            placeOnLedge();
            break;
        }
        if (leaning) { // released: back to the idle hang
            if (s_.clip == "ledgeb_untargeted_jump_back_antic" || s_.clip == "ledgeu_drop_antic_untargeted") {
                play(hangClip("ledgeb_idle"), true); // Wine back_hold: 977 -> 954 at the release, no _antic_to_idle
            } else {
                const std::string w = s_.clip.substr(s_.clip.starts_with("ledgeb_idle_to_jump_") ? 20 : 12);
                play("ledgeb_jump_" + w.substr(0, w.find('_')) + "_antic_to_idle", false, 1, s_.mirror);
            }
            advanceClip(dt);
            placeOnLedge();
            break;
        }
        // Hustle: Interact pressed while the stick shimmies (chart T581 / T582 from the hang's S427 and the shimmy states
        // S432 / S431, not at the ledge's end: !LookaheadResult 640 / 642) plays one faster hand-over-hand move, S441 / S442
        // = request 34 (node 34: `ledgeb_right_hustle2` (18 frames: Wine 36 ticks) from the shimmy's `ledgeb_idlertol` / `ledgeb_right_2` / `_3`,
        // `ledgeb_right_hustle` (17) from `ledgeb_right`, after a hustle the other one [O: Wine hustle_inside: 967 then 968]; 384 aside in 0.6 s
        // against 200 per 0.73 s), mirrored to the left (state property 201 / 202). A press in the clip's last 8 frames (T621 /
        // T624: cond 0xD7 AnimFramesRemaining_AtMost 8, transition flags 1 | 4) is queued and starts the move over when the clip
        // ends, not at the press (Wine hustle_inside: a press 14 ticks before the end chains the next move, hustle_outside: 24 ticks
        // before the end does nothing); with none the clip's end goes back to the shimmy (T622 / T623). The stick reversed in the move
        // (T548 from S441, T550 from S442) turns her into the shimmy the other way at once; released, the move still runs out [O-data].
        const bool stickOn = std::abs(lateral) > 0.3f, sameWay = stickOn && (lateral < 0) == s_.mirror;
        const bool onHustle = s_.clip == "ledgeb_right_hustle2" || s_.clip == "ledgeb_right_hustle" || s_.clip == "ledgeu_right_hustle";
        const bool running = onHustle && !clipDone(), hustling = running && !(stickOn && !sameWay);
        const anim::Clip* hc = onHustle ? anims_.find(s_.clip) : nullptr;
        // Node 34 (braced; programs dumped from lara.drm, tool: Ghidra decomp_all.c 0x448320 cdc::RandomTarget::PlayRandomEntry + the graph dump): after a hustle (IsPlaying 968 or 967) a RANDOM entry of
        // [968 ledgeb_right_hustle, 967 ledgeb_right_hustle2] (shimmyPick); from ledgeb_right (966) 968; from anything else 967. The free hang plays ledgeu_right_hustle.
        const auto nextHustle = [&]() -> std::string {
            if (fh) return hangClip("ledgeb_right_hustle");
            if (onHustle) return shimmyPick() ? "ledgeb_right_hustle" : "ledgeb_right_hustle2";
            return s_.clip == "ledgeb_right" ? "ledgeb_right_hustle" : "ledgeb_right_hustle2";
        };
        // The end of the ledge with the stick on (S448 / S450 / S449 without a lean target): the idle. Node 30 plays ledgeb_right_end (request 962, 16 frames) only
        // when ledgeb_right_hustle (968) was playing, so after the first hustle (967) and after a plain shimmy it is the idle at once [O: node 30 pc 245..302 +
        // Wine w2/Batch20LedgeHang mid_*_chain: S441 / S442 967 -> S448 / S451 954; Wine hustle_inside 968 -> 962]; the free hang's node 30 plays ledgeu_rightend
        // (requests 992..1004, one clip) after any ledgeu_right / hustle [O: node 30 free branch].
        const bool freeStep = fh && (s_.clip == "ledgeu_right" || s_.clip == "ledgeu_right_hustle");
        const bool stopping = s_.clip == "ledgeu_rightend" || s_.clip == "ledgeb_right_end";
        if ((stickOn && atEnd) || (!stickOn && !hustling && (freeStep || stopping || s_.clip == "ledgeb_right_hustle"))) {
            s_.state = State::Hang, s_.fastAgain = false, shimmyHustled_ = false;
            if (freeStep || (s_.clip == "ledgeb_right_hustle" && anims_.find("ledgeb_right_end"))) {
                // Node 30 selects a later key of the same stop clip for an interrupted hustle.
                const bool hustle = s_.clip == "ledgeu_right_hustle";
                const double frame = s_.clipTime * 30;
                play(hangClip("ledgeb_right_end"), false, 1.0f, s_.mirror);
                if (hustle && anims_.patterns.size() > 1004) {
                    const auto& pattern = anims_.patterns[frame < 13 ? 1000 : frame < 20 ? 994 : frame < 29 ? 992 : 1004];
                    s_.clipTime = s_.clipStart = (pattern.start - pattern.blend) / 30.0;
                }
            } else if (!stopping || clipDone()) play(hangClip("ledgeb_idle"), true);
            advanceClip(dt);
            placeOnLedge();
            break;
        }
        const bool press = stickOn && !atEnd && b.interact.buffered() && anims_.find("ledgeb_right_hustle");
        const bool again = onHustle && !running && s_.fastAgain; // the queued press fires on the clip's end
        if (hustling && press && sameWay && hc && (hc->durationSeconds() - s_.clipTime) * 30.0 <= t_.hustleQueueFrames)
            b.interact.take(), s_.fastAgain = true;
        if (!hustling) s_.fastAgain = false;
        const auto startHustle = [&](bool mirror) {
            s_.state = State::Shimmy;
            s_.fastAgain = false;
            const std::string next = nextHustle(); // reads the clip that plays now
            s_.clip.clear(); // from the request's start frame again
            shimmyHustled_ = true;
            play(next, false, 1.0f, mirror);
        };
        if (again || (press && !hustling)) {
            b.interact.take();
            startHustle(again ? s_.mirror : lateral < 0);
        } else if (hustling) {
            s_.state = State::Shimmy;
        } else if (stickOn) {
            const bool fromIdle = s_.clip == "ledgeb_idle" || s_.clip == "ledgeB_idleB" || s_.clip == "ledgeu_idle";
            s_.state = State::Shimmy;
            // S432 / S431 = request 33 (node 33). Its program (graph dump of lara.drm) and Wine w2/Batch20LedgeHang mid_left / mid_right: the LEFT shimmy (the stick's mirror
            // differs from the idle's) plays `ledgeb_idlertol` (956, 14 frames, accelerating) and then ledgeb_right (966) looping; the RIGHT one plays ledgeb_right_3 (964) at once,
            // one pass (0.73 s), then 966 (mid_right: 101 964, 144 966); after a hustle (IsPlaying 967 / 968) ledgeb_right_3 stays (Wine hustle_outside, hustle_stop: 64 ticks) and
            // with Interact held at the end of its pass becomes ledgeb_right_2 (965) (Wine hustle_held). The left one is the right clip mirrored, not played backwards.
            // [I]: the mechanism of the 964 -> 966 / 965 switch (a queue write one tick before the pass ends, its caller is not decoded); ours decides at the end of the pass.
            // The free hang plays ledgeu_right (984 / 985) at once, no idlertol.
            const bool mir = lateral < 0;
            const bool rtol = s_.clip == "ledgeb_idlertol", pass = s_.clip == "ledgeb_right" || s_.clip == "ledgeb_right_2" || s_.clip == "ledgeb_right_3" || s_.clip == "ledgeu_right";
            const std::string_view after3 = b.interact.down ? "ledgeb_right_2" : shimmyHustled_ ? "ledgeb_right_3" : "ledgeb_right";
            std::string pick = hangClip(onHustle ? "ledgeb_right_3" : rtol ? "ledgeb_right" : s_.clip == "ledgeb_right_3" ? after3 : pass ? std::string_view(s_.clip) : mir ? "ledgeb_right" : "ledgeb_right_3");
            if (!anims_.find(pick)) pick = "ledgeb_right_3"; // a library without the other variants
            // ledgeb_idlertol (right to left) moves her LEFT unmirrored (measured on the clip), so the left shimmy plays it mirrored-as-the-request does (956)
            const bool useRtol = mir && anims_.find("ledgeb_idlertol") != nullptr && !fh, rtolMir = !mir;
            if (s_.mirror != (rtol ? rtolMir : mir) || !(rtol || pass || onHustle)) {
                shimmyHustled_ = onHustle;
                play(useRtol ? "ledgeb_idlertol" : pick, false, 1.0f, useRtol ? rtolMir : mir);
            } else if (clipDone()) {
                if (s_.clip == pick) s_.clip.clear(); // a new pass, not a change of request
                play(pick, false, 1.0f, mir);
            }
            // S458/S459 take the first stick tick before node 33 moves the grip
            // (Wine mid_left/right 100 -> 101, ch_hang_left_recover 60 -> 61).
            if (fromIdle) {
                placeOnLedge();
                break;
            }
        } else {
            s_.state = State::Hang;
            shimmyHustled_ = false;
            // The idle variant ledgeB_idleB (request 953, 4.0 s once, then 954 again): Wine idle_long (2600 ticks): 954 for 504 / 264 / 68 / 136 / 546 ticks between 953s, i.e. one
            // of the idle's 60-tick passes picks it about one in five [I: the writer of that queue entry is not decoded; the share is measured]
            if (s_.clip == "ledgeB_idleB" && !clipDone()) {
            } else {
                const bool idling = s_.clip == "ledgeb_idle";
                const anim::Clip* ic = idling ? anims_.find(s_.clip) : nullptr;
                const bool wrapped = ic && std::floor((s_.clipTime + dt) / ic->durationSeconds()) > std::floor(s_.clipTime / ic->durationSeconds());
                if (wrapped && anims_.find("ledgeB_idleB") && shimmyDraw() % 5 == 0) play("ledgeB_idleB", false);
                else play(hangClip("ledgeb_idle"), true);
            }
        }
        const vec3 d = toWorld(advanceClip(dt));
        if (s_.state == State::Shimmy) {
            // Move along the polyline by the root motion's component along the ledge; its ends stop the shimmy, a corner
            // joint takes her round it (startHangCorner).
            const float ds = glm::dot(xy(d), segDir(lm, s_.ledgeSeg));
            if (((ds > 0 && s_.ledgeT + ds > segLen(lm, s_.ledgeSeg)) || (ds < 0 && s_.ledgeT + ds < 0)) &&
                startHangCorner(s_.ledgeSeg, ds, hustling ? (s_.mirror ? -1.0f : 1.0f) : lateral))
                break;
            moveAlong(lm, s_.ledgeSeg, s_.ledgeT, ds);
            if (open) {
                const float len = segLen(lm, s_.ledgeSeg), inset = std::min(kLedgeInset, 0.5f * len);
                if (s_.ledgeSeg == 0 && ds < 0) s_.ledgeT = std::max(inset, s_.ledgeT);
                if (size_t(s_.ledgeSeg) + 2 == lm.points.size() && ds > 0) s_.ledgeT = std::min(len - inset, s_.ledgeT);
            }
            // T621/T624: the outgoing move owns this tick's displacement, but the queued
            // request is already at frame zero (Wine hustle_inside 141), before a corner
            // can consume the new move's first step.
            if (s_.fastAgain && hustling && clipDone()) startHustle(s_.mirror);
        }
        placeOnLedge();
        break;
    }
    case State::PoleHang:
        pole(move, jumpPressed, dropPressed, dt);
        break;
    case State::ClimbUp: {
        // Full root motion, no collision: the clip lifts her over the edge (ledgeb_climbup_fast placed by climb()).
        if (s_.clip.starts_with("hurdle_")) {
            if (!hurdleTick(move, dt)) break;
        } else if (s_.clip == "ledge_attach_bad") {
            const bool exit = wantsMove && anims_.settleReleased(s_.clip, s_.clipTime); // T729 on event 0x14
            const auto* clip = anims_.find(s_.clip);
            if (!exit && clip) {
                advanceClip(dt);
                alignRappelLanding(s_, *clip);
                if (!clipDone()) break;
            }
        } else {
            // S456 / S440 T244 reads event 0x14 before the next root step. Without input T274 plays the tail.
            const bool pullUp = s_.clip == "ledgeb_jumpuptostand" || s_.clip == "ledgeu_climbupground" ||
                                s_.clip == "ledgeb_climbupflair" || s_.clip == "ledgeu_climbupflair";
            if (!(wantsMove && pullUp && anims_.settleReleased(s_.clip, s_.clipTime))) {
                s_.pos += toWorld(advanceClip(dt));
                if (!clipDone()) break;
            }
        }
        const bool hurdle = s_.clip.starts_with("hurdle_");
        s_.ledge = -1;
        if (auto g = col_.groundProbe(s_.pos + vec3(0, 0, t_.stepUp + 100.0f), t_.stepUp + 100.0f + t_.stepDown + 100.0f)) {
            s_.pos.z = g->point.z;
            // tru.exe (Wine): running on, she runs off the hurdle without stopping.
            if ((hurdle || s_.clip == "ledge_attach_bad") && wantsMove && !wantsWalk) {
                s_.state = State::Run;
                play(hurdle ? "ng_run" : "ng_run_start", hurdle);
            }
            else if (s_.clip == "ledgeb_jumpuptocrouch" || s_.clip == "ledgeu_climbupcrouch") { s_.state = State::Crouch; play("crouch_Idle", true); }
            else { s_.state = State::Idle; play("ng_idle", true); }
        } else {
            startFall(vec3(0));
        }
        break;
    }
    case State::SwimSplash:
    case State::SwimTread:
    case State::SwimSurface:
    case State::SwimDive:
    case State::SwimUnder:
    case State::Surfacing:
    case State::SwimClimbOut:
    case State::SwimDodge:
        swim(move, a, jumpPressed, dropPressed, dt);
        break;
    case State::Hit: // hit reaction clip with its root motion, then back to idle / the swim state
        if (s_.water >= 0) {
            s_.pos = swimSlide(s_.pos, toWorld(advanceClip(dt)));
            if (clipDone()) {
                s_.state = s_.pos.z < surfaceZ() - 1 ? State::SwimUnder : State::SwimTread;
                play(s_.state == State::SwimUnder ? "swim_submerged_idle" : "swim_surfaceidle", true);
            }
        } else {
            groundMove(toWorld(advanceClip(dt)), dt);
            if (s_.state == State::Hit && clipDone()) { s_.state = State::Idle; play("ng_idle", true); }
        }
        break;
    case State::Dead: // the death clip plays out where she fell; World respawns her (Combat.cpp)
        advanceClip(dt);
        break;
    case State::Vehicle: // World drives her from the bike (Vehicle.cpp) and does not tick the player
        break;
    case State::Melee: // close combat / carried-object clips (Melee.cpp)
    case State::Knocked:
        actTick(dt);
        break;
    case State::Use: // input locked
        if (walkUp_.phase == 1) { walkUpTick(dt); break; }
        if (walkUp_.phase == 3) { swimApproachTick(dt); break; }
        if (walkUp_.phase == 2) { endApproach(); break; }
        if (s_.water >= 0) { swimUseTick(dt); break; }
        if (settle_.left > 0) { // use()'s slide onto the stand point (S1411: linear over the record's frames, Wine 4525)
            const float k = std::min(dt / settle_.left, 1.0f);
            s_.pos += (settle_.to - s_.pos) * k, s_.yaw = wrapAngle(s_.yaw + wrapAngle(settle_.yaw - s_.yaw) * k);
            settle_.left = std::max(0.0f, settle_.left - dt);
        }
        advanceClip(dt);
        if (clipDone()) { clearUse(); s_.state = State::Idle; play("ng_idle", true); }
        break;
    case State::Block: // World moves her with the block (Script.cpp carried) and drives the clips through grip()
        advanceClip(dt);
        break;
    }
}

// Balance beam: the stick along the walking direction walks (bbeam_walk root motion projected on the line),
// against it turns round (bbeam_walk_turn180); joints of the polyline are followed. At an end: another beam
// starting there takes over, a floor beyond is stepped onto, else she stops. Jump = standing jump (assisted
// back onto the beam), drop = falls off to her right [I]. The stick held across the beam tips her into the
// about-to-fall state (beamAboutFall), which can end in a fall off it (startBeamFall).
// Jump on the beam (chart S921 / S895 / S896 T1539 .. T1542, T1541 [O chart]): the stick neutral, or along with the beam's end near (the
// lookahead's end bit, T1539), bbeam_jumpup_rftfwd (request 178, 0.4 s) then straight up at 1611.8 (S914 -> S295, Wine s19_sprint /
// b20_jump_along) or onto a high grip (S914 -> S535, q104). The stick otherwise (except back, T1540 needs !MoveDir 411) turns her to the stick at once and plays
// bbeam_jumpfwd_rftfwd (request 179, 0.267 s), then the running jump's 1275.9 up with the jump assist's aim at a beam / landing line within
// reach (Wine s19_jump_walk: launch (-10.8, -1921.2, 1276), landing on the beam 952 on) [O-runtime]. Without a target the horizontal speed is the
// running jump's 1974.9 [I]. JumpPrep launches it when the clip ends. false: no jump (stick back).
Player::MarkupFound Player::beamLanding(float heading) const {
    const auto* p = anims_.traversalQuery(102);
    if (!p) return {};
    const auto found = markupSearch(*p, false, heading, true);
    const int id = found.target.markup;
    if (id < 0 || id == s_.ledge) return {};
    const auto type = col_.markup[size_t(id)].type;
    // [I] A grip also reached by the straight-up search is overhead, not
    // across a gap. 641 -> 791 and 1031 -> 1076 have the same q102 and
    // q104 hit, and the PC stops at the earlier wobble before S914.
    if (type == 1) {
        if (const auto* up = anims_.traversalQuery(104);
            up && markupSearch(*up, false, heading, false).target.markup == id) return {};
    }
    // A pole also supports walking on top. At the end of 6049, q102 hits 6048 across the pit:
    // allow S913 and retain the query timing for the parallel grasp, not a vertical jump back to 6049.
    if (isPole(col_.markup[size_t(id)]) && found.known && !found.uncertain && found.target.frames > 0) return found;
    // PC l2_hubhall 767 -> 764, standing at the inset: Forward + Jump
    // gives S913 -> S296 -> S533. q102 can also select a ladder at an
    // open end (l7_arctic_sea 2038 -> 2046).
    return type == 1 || type == 2 || type == 9 || type == 13 || type == 14 ? found : MarkupFound{};
}

bool Player::startBeamJump(vec2 move, float remain) {
    const bool stick = glm::length(move) > 0.1f;
    const vec2 dir = segDir(col_.markup[size_t(s_.ledge)], s_.ledgeSeg) * s_.ledgeSide;
    const float along = stick ? glm::dot(glm::normalize(move), dir) : 0.0f;
    if (stick && along < -0.5f) return false;
    const bool up = !stick || (along > 0.5f && remain < kBeamStopDist && beamLanding(yawOf(move)).target.markup < 0);
    s_.balance = {};
    s_.ledge = -1;
    s_.runJump = false;
    s_.state = State::JumpPrep;
    s_.prepTime = 0, s_.prepInPlace = true;
    if (!up) s_.yaw = yawOf(move);
    play(up ? "bbeam_jumpup_rftfwd" : "bbeam_jumpfwd_rftfwd", false);
    return true;
}

// Something takes her on from the beam's end e walking along d: another beam ending within 60, or a standable floor 80 beyond.
bool Player::beamContinues(vec3 e, vec2 d) const {
    for (size_t j = 0; j < col_.markup.size(); ++j) {
        const auto& o = col_.markup[j];
        if (o.type != 14 || int(j) == s_.ledge || o.points.size() < 2) continue;
        if (glm::distance(o.points.front(), e) <= 60.0f || glm::distance(o.points.back(), e) <= 60.0f) return true;
    }
    const auto g = col_.groundProbe(e + vec3(d * 80.0f, t_.stepUp), t_.stepUp + t_.stepDown);
    // A footing beyond the end must support a step in that direction. The general
    // standable() seam test also accepts a side probe back on the beam itself.
    // That let her walk off the end of 793 onto a steep face (normal.z 0.607)
    // where the PC instead stops and accepts a forward jump to the broken pillar.
    return g && floorKind(*g) == Floor::Stand;
}

void Player::beam(vec2 move, bool jumpPressed, bool dropPressed, bool sprint, float dt) {
    if (beamFalling(dt)) return;
    const auto& m = col_.markup[size_t(s_.ledge)];
    if (s_.clip == "bbeam_somersault_forward" && !clipDone()) {
        advanceOnBeam(m, dt);
        return;
    }
    if (s_.clip == "bbeam_ledgeu_climbup" && !clipDone()) { // up from the hang (tryHangToBeam): no root motion, no input
        advanceClip(dt);
        return;
    }
    if (s_.balance.aboutFall) {
        beamAboutFall(move, jumpPressed, dt);
        return;
    }
    if (jumpPressed && startBeamJump(move, beamRemaining(m, s_.ledgeSeg, s_.ledgeT, s_.ledgeSide))) {
        advanceClip(dt); // S913 and S914 sample the first tick on entry
        return;
    }
    if (dropPressed) {
        // Crouch on the beam (tru.exe under Wine, l3_chapel beam 1031, openunderworld-work/w2/Sweep19Upright s19_crouch_*, w2/Batch20Beam):
        // with the stick along her facing bbeam_somersault_forward (S938 or S942, request 161), otherwise the drop
        // to her right (the stick to her right or none: S902; chart S888 T1580 / T1581 by the stick, T1573 / T1574 else the unbalanced side)
        // with the ledge search of action 416 (PSCAF_BeamFallSearchLedge, the fall's): a ledge beside the beam is caught by
        // bbeam_drop_right (request 166, 0.367 s, Wine crouch_idle S902 -> S527 the hang 21 ticks on), none: bbeam_drop_right_no_ledge (S901) then the fall.
        // The stick to her left drops her to the left the same way [I: Wine stepped back (S920) instead in two takes]. Stick back during the
        // turn (S939 bbeam_turn180_to_Somersault) is not ported [I].
        const bool fwd = glm::length(move) > 0.5f && glm::dot(glm::normalize(move), xy(forward())) > 0.5f;
        const float acrossSide = glm::length(move) > 0.5f ? glm::dot(glm::normalize(move), vec2(forward().y, -forward().x)) : 0.0f;
        if (!fwd) {
            s_.regrabCooldown = 0.4f;
            startBeamFall(acrossSide < -0.5f, true);
            return;
        }
        // T1687 tests 700 units of clearance before T1686 tests 30. Both reject a wall ahead.
        // 0x7327F0 Markup_BeamHurdleLookahead, S873 property 561 and lara.drm +0xE90.
        const float room = std::min(790.1391f, beamRemaining(m, s_.ledgeSeg, s_.ledgeT, s_.ledgeSide, true));
        if (std::round(room) < 30 || col_.raycast(s_.pos + vec3(0, 0, 316.05563f), forward(), std::max(room, 126.42f))) return;
        s_.balance = {};
        s_.vel = vec3(0);
        play("bbeam_somersault_forward", false);
        s_.clipTime = s_.clipStart = 0; // b20_sprint_crouch tick 275 has already sampled half a frame
        if (std::round(room) >= 700) {
            advanceOnBeam(m, dt); // S938 keeps its grip and returns to the walk or idle on this beam.
        } else {
            s_.ledge = -1; // S942 detaches (action 407).
            s_.regrabCooldown = 0.4f;
            s_.fallStartZ = s_.pos.z;
            s_.climbFrom = s_.pos, s_.climbYawFrom = s_.yaw;
            beamFalling(dt);
        }
        return;
    }
    if (s_.clip == "bbeam_walk_turn180") {
        s_.balance.build = 0;
        if (!clipDone()) advanceRoot(dt);
        if (!clipDone()) return;
        s_.ledgeSide = -s_.ledgeSide;
        s_.beamStopped = false; // she can walk away from the end she stopped at
        play("bbeam_idle", true);
    }
    const vec2 dir = segDir(m, s_.ledgeSeg) * s_.ledgeSide;
    const float along = glm::length(move) > 0.1f ? glm::dot(glm::normalize(move), dir) : 0.0f;
    if (along < -0.5f) {
        s_.balance.build = 0;
        play("bbeam_walk_turn180", false);
        return;
    }
    // Off balance with the stick across the beam [I: the weight and the threshold]: walking blends in
    // bbeam_unbalance_walk_left / _right (lara.drm anim request 192: the walk's blend space with them [O]); standing she
    // wobbles (bbeam_idle_wobble_fwd, requests 158 / 159 [O]). Held across like that (beyond 30 degrees off the line) for
    // kBeamTipFrames she tips into the about-to-fall state [I: tru.exe's walk enters it (chart S934 -> S897) on
    // conditions of kind 1000 that are not decoded; its walk balance tuning (objdata +0xE98 walkBalanceTuning: a fall angle of 180
    // degrees) never sets the fall flag].
    const float side = glm::length(move) > 0.1f ? glm::dot(glm::normalize(move), vec2(dir.y, -dir.x)) : 0.0f;
    const bool landing = (s_.clip == "bbeam_walk_attach" || s_.clip == "bbeam_jumpland") && !clipDone();
    s_.balance.build = !landing && std::abs(side) > 0.5f ? s_.balance.build + dt * 30.0f : 0.0f;
    if (s_.balance.build >= kBeamTipFrames) {
        auto& b = s_.balance;
        b = {};
        b.aboutFall = true;
        b.grace = kAboutFall.grace;
        b.period = (2.0f - kAboutFall.smooth) * kAboutFall.period; // 0x742330 BalanceController_Enter: +0x58 = (2 - rec[7]) * rec[8]
        b.stickYaw = yawOf(move);
        play("bbeam_aboutfall_center", true);
        return;
    }
    // Sprint (chart S935 -> S932, T1655 [O chart]: the stick along, Sprint held; the walk plays the first tick, Wine s19_sprint ticks 260 / 261):
    // bbeam_sprint (request 171, blend space with bbeam_unbalance_sprint_left / _right) at rate 0.8064 [O-runtime: the layer's rate, Wine
    // c0 +0x50], Sprint released -> the walk (T1652). Walking and sprinting end in the wobble stand S917 (clip 159, 0.97 s) once the beam's end is
    // within kBeamStopDist, the stick held on does not walk her further [O-runtime: Wine walked to 98.11 / 96.79 from the end (ch_beam_jump_along,
    // b20_crouch_diag; one tick before 102.16 / 100.84) and sprinted to 98.95 (s19_sprint; 113.86 before), a walk begun inside it stops after its
    // first tick (ch_beam_crouch_walk, 75.18); the exe's lookahead 0x7327F0 Markup_BeamHurdleLookahead is +0x9A = 48 there, the extra ~51 is
    // not explained [I: the threshold 100]]. Only where nothing takes her on from the end (another beam, a floor): those are walked to.
    const bool sprinting = s_.clip == "bbeam_sprint";
    const float remain = beamRemaining(m, s_.ledgeSeg, s_.ledgeT, s_.ledgeSide);
    if ((sprinting || s_.clip == "bbeam_walk") && along > 0.3f && remain < kBeamStopDist) {
        const bool fwd = s_.ledgeSide > 0;
        const vec3 e = fwd ? m.points.back() : m.points.front();
        // [I] At a forward landing, use the class inset instead of the earlier
        // open-end stop. The PC walk on 793 stops 47.8 from its first point
        // before S896 -> S913. The beam's start and end insets are both 48.
        float stop = kBeamStopDist;
        if (const auto* p = anims_.traversalQuery(102); p && beamLanding(s_.yaw).target.markup >= 0)
            stop = float(p->beamInset[fwd ? 1 : 0]);
        if (remain < stop && !beamContinues(e, segDir(m, fwd ? int(m.points.size()) - 2 : 0) * s_.ledgeSide)) {
            s_.beamStopped = true;
            play("bbeam_idle_wobble_fwd", false);
            return;
        }
    }
    if (s_.clip == "bbeam_idle_wobble_fwd" && !s_.loop && !clipDone() && (along <= 0.3f || s_.beamStopped)) {
        advanceClip(dt);
        return;
    }
    if (s_.beamStopped) {
        play("bbeam_idle", true);
        return;
    }
    if (along > 0.3f) {
        if (sprint && (sprinting || s_.clip == "bbeam_walk") && std::abs(side) <= 0.5f) {
            play("bbeam_sprint", true, kBeamSprintRate);
        } else {
            play("bbeam_walk", true);
            s_.clipMix = std::abs(side) > 0.3f ? (side > 0 ? "bbeam_unbalance_walk_right" : "bbeam_unbalance_walk_left") : "";
            s_.mix = s_.clipMix.empty() ? 0.0f : 1.0f;
        }
    } else if (!landing) {
        play(std::abs(side) > 0.5f ? "bbeam_idle_wobble_fwd" : "bbeam_idle", true);
    }
    advanceOnBeam(m, dt);
}

void Player::advanceOnBeam(const collision::Markup& m, float dt) {
    const float ds = -advanceClip(dt).y; // model -Y = forward along the beam
    const bool end = moveAlong(m, s_.ledgeSeg, s_.ledgeT, ds * s_.ledgeSide) && ds > 0;
    s_.pos = pointOn(m, s_.ledgeSeg, s_.ledgeT);
    const vec2 d = segDir(m, s_.ledgeSeg) * s_.ledgeSide;
    s_.yaw = yawOf(d);
    if (!end) return;
    for (size_t j = 0; j < col_.markup.size(); ++j) {
        const auto& o = col_.markup[j];
        if (o.type != 14 || int(j) == s_.ledge || o.points.size() < 2) continue;
        for (const bool first : {true, false}) {
            const vec3 e = first ? o.points.front() : o.points.back();
            if (glm::distance(e, s_.pos) > 60.0f) continue;
            s_.ledge = int(j);
            s_.ledgeSeg = first ? 0 : int(o.points.size()) - 2;
            s_.ledgeT = first ? 0 : segLen(o, s_.ledgeSeg);
            s_.ledgeSide = first ? 1.0f : -1.0f; // walk away from the joint
            s_.pos = e;
            s_.yaw = yawOf(segDir(o, s_.ledgeSeg) * s_.ledgeSide);
            return;
        }
    }
    if (auto g = col_.groundProbe(s_.pos + vec3(d * 80.0f, t_.stepUp), t_.stepUp + t_.stepDown); g && standable(s_.pos + vec3(d * 80.0f, 0), *g)) {
        s_.ledge = -1;
        s_.regrabCooldown = 0.5f; // no re-attach while stepping off the end
        s_.state = State::Walk;
        play("ng_walk", true);
        return;
    }
    play("bbeam_idle", true);
}

// About to fall (chart S895 / S896, bbeam_aboutfall_center blended with _left / _right: request 177 [O]): tru.exe's
// balance controller update 0x742770 BalanceController_Update on the about-to-fall tuning (kAboutFall), in 30 Hz frames [O]. Its error is the
// stick's heading against hers (the record has no sway); with the stick released the last stick heading holds
// (+0x5C lastStickHeading). Within the tolerance she is balanced; beyond it the weight (error - tolerance) / (fall angle - tolerance)
// leans her to that side (stick to her left: left), the unbalanced time runs and, with the side lock (flag 2), the stick
// swung over to the other side counts as balanced. Balanced for more than kAboutFall.recover frames after leaning she
// has recovered [O], and goes back to the beam idle (ours: the chart leaves on the fall flag clear, which it is from
// entry [I]). The fall flag: a full lean (|lean| >= 0.99, held kAboutFall.full frames while the stick is pushed) and
// then the error past the fall angle, not improving for more than kAboutFall.notImprove frames, or leaning longer than
// kAboutFall.unbal frames [O]; she falls to her side (startBeamFall). A quick stick wiggle (flips less than
// kAboutFall.period frames apart on average) narrows the tolerance and shortens the limits [O]. Jump = the beam's jump
// (T1540 / T1541 [O-data]).
void Player::beamAboutFall(vec2 move, bool jumpPressed, float dt) {
    auto& b = s_.balance;
    const BalanceTuning& k = kAboutFall;
    if (jumpPressed && startBeamJump(move, beamRemaining(col_.markup[size_t(s_.ledge)], s_.ledgeSeg, s_.ledgeT, s_.ledgeSide))) return;
    const float f = dt * 30.0f, mag = glm::length(move);
    b.clock += f;
    const bool grace = b.grace > 0;
    if (grace) b.grace -= f;
    else b.notImprove += f;
    if (mag > 0.1f) b.stickYaw = yawOf(move);
    const float err = wrapAngle(b.stickYaw - s_.yaw), off = std::abs(err);
    float lean = 0;
    int8_t side = 0;
    bool recovered = false;
    if (!grace) {
        if (off < std::abs(b.ref) || b.notImprove < b.unbal) b.notImprove = 0;
        const float d = wrapAngle(err - b.ref);
        bool flip = false;
        if (d < -0.1f) flip = b.osc == 1, b.osc = 2, b.ref = err;
        else if (d > 0.1f) flip = b.osc == 2, b.osc = 1, b.ref = err;
        const float since = b.clock - b.lastFlip;
        if (flip) b.period = b.period * k.smooth + (1 - k.smooth) * since, b.lastFlip = b.clock;
        float tol = k.tol, fall = k.fall, unbalLimit = k.unbal, fullLimit = k.full;
        if (b.period < k.period && since < k.period) {
            const float pen = (k.period - b.period) / k.period * k.penalty;
            unbalLimit *= 1 - pen, fullLimit *= 1 - pen;
            tol = std::clamp(tol - pen, k.tol * 0.25f, k.tol);
            fall = std::clamp(fall - pen, tol, k.fall);
        }
        if (off <= tol) {
            b.bal += f;
        } else {
            lean = std::clamp((off - tol) / (fall > tol ? fall - tol : kPi), 0.0f, 1.0f);
            if (err > tol) side = 1, lean = -lean;
            else if (err < -tol) side = 2;
            if (k.sideLock && fall > off && b.side != 0 && side != b.side) lean = 0, b.bal += f, side = b.side;
            else b.bal = 0;
            b.unbal += f;
            const bool partial = std::abs(b.blend) < 0.99f;
            bool held = true;
            if (!partial) {
                b.full += f;
                if (mag > 0.1f && b.full < fullLimit) held = false;
            }
            if (fall < off || k.notImprove < b.notImprove || unbalLimit < b.unbal) b.fall = !partial && held;
        }
    } else {
        b.bal += f;
    }
    if (b.bal > 0) {
        if (b.bal > k.recover && b.unbal > 0) b.unbal = 0, b.side = 0, b.full = 0, b.fall = false, recovered = true;
        b.notImprove = 0;
    }
    if (side != 0) b.side = side;
    b.lean = lean;
    const float sign = lean < 0 ? -1.0f : lean > 0 ? 1.0f : 0.0f;
    const float target = std::clamp(2 * lean + 2 * sign * b.unbal / k.leanTime, -1.0f, 1.0f);
    b.blend += std::clamp(target - b.blend, -k.leanRate * f, k.leanRate * f);
    if (b.fall) {
        startBeamFall(b.side == 1 || (b.side == 0 && b.blend < 0));
        return;
    }
    if (recovered) {
        s_.balance = {};
        play("bbeam_idle", true);
        return;
    }
    play("bbeam_aboutfall_center", true);
    s_.clipMix = b.blend < 0 ? "bbeam_aboutfall_left" : "bbeam_aboutfall_right";
    s_.mix = anims_.find(s_.clipMix) ? std::abs(b.blend) : 0.0f;
    advanceClip(dt);
}

// Falling off a beam to her left / right: query 64 from her root moved kBeamFallOffset to that side (falling, cone 90
// degrees about the side, the ledges' capsule round its arc [O]) looks for a ledge (markup 1) to catch: one whose hang
// faces that side with room under it, met within kBeamCatchFrames and kBeamCatchReach of her [I: q64's class record
// 0x31C40 is not decoded; ours: the hang on her side instead of the wall-side test, which a fall from the top refuses].
// Caught: bbeam_fall_<side> (0.33 s; ends in the ledge hang pose facing the beam, the hands 146.6 in front of the root,
// 25.6 to her side of the line and 12.9 over it [O: clip]) carries her onto the hang, then the hang idle; none:
// bbeam_fall_<side>_no_ledge (172 aside, 458 down, facing on) then the fall.
void Player::startBeamFall(bool left, bool drop) {
    const vec2 fw = xy(forward()), out = left ? vec2(-fw.y, fw.x) : vec2(fw.y, -fw.x);
    const vec3 start = s_.pos + vec3(out * kBeamFallOffset, 0), v(out * kBeamFallQueryV, kBeamFallQueryV);
    int bestLi = -1, bestSeg = 0;
    float bestT = 0, bestSide = 1, bestFrame = 1e9f;
    for (size_t li = 0; li < col_.markup.size(); ++li) {
        const auto& m = col_.markup[li];
        if (m.type != 1) continue;
        for (size_t si = 0; si + 1 < m.points.size(); ++si) {
            const vec3 p0 = m.points[si], p1 = m.points[si + 1];
            const float len = glm::length(p1 - p0);
            if (len < 1e-3f) continue;
            const vec2 sd = segDir(m, int(si)), n(-sd.y, sd.x);
            const float side = glm::dot(n, out) >= 0 ? 1.0f : -1.0f;
            for (float t = 1.001f; t <= kBeamCatchFrames && t < bestFrame; t += 0.25f) {
                const vec3 a = start + v * t - vec3(0, 0, 0.5f * kQueryG * t * t);
                const vec3 c = a - vec3(out * kCapsuleBack, kCapsuleDown);
                const float along = std::clamp(glm::dot(c - p0, p1 - p0) / len, 0.0f, len);
                const vec3 h = p0 + (p1 - p0) * (along / len);
                constexpr float hh = 0.5f * kCapsuleHeight;
                const float d = h.z > c.z + hh ? glm::distance(h, c + vec3(0, 0, hh))
                                : h.z < c.z - hh ? glm::distance(h, c - vec3(0, 0, hh))
                                                 : glm::length(xy(h - c));
                if (d > kCapsuleRadius) continue;
                const vec2 to = xy(h - s_.pos);
                if (glm::dot(to, out) < -10.0f || glm::length(to) > kBeamCatchReach || h.z > s_.pos.z + 50.0f) break;
                if (!openBelow(col_, m, int(si), along, side)) break;
                bestLi = int(li), bestSeg = int(si), bestT = along, bestSide = side, bestFrame = t;
                break;
            }
        }
    }
    s_.balance = {};
    s_.vel = vec3(0);
    s_.fallStartZ = s_.pos.z;
    s_.climbFrom = s_.pos, s_.climbYawFrom = s_.yaw;
    if (bestLi >= 0) {
        s_.ledge = bestLi, s_.ledgeSeg = bestSeg, s_.ledgeT = bestT, s_.ledgeSide = bestSide, s_.polePara = false;
        const auto [hang, hangYaw] = attachPose(bestLi, bestSeg, bestT, bestSide);
        s_.climbTo = hang, s_.climbYawTo = s_.yaw + wrapAngle(hangYaw - s_.yaw);
        if (drop) play("bbeam_drop_right", false, 1.0f, left); // request 166 (S900 / S902 catch), the right drop mirrored for the left
        else play(left ? "bbeam_fall_left" : "bbeam_fall_right", false);
    } else {
        s_.ledge = -1;
        s_.climbTo = s_.pos, s_.climbYawTo = s_.yaw;
        if (drop) play("bbeam_drop_right_no_ledge", false, 1.0f, left); // S901
        else play(left ? "bbeam_fall_left_no_ledge" : "bbeam_fall_right_no_ledge", false);
        if (const anim::Clip* c = anims_.find(s_.clip)) // the request starts past frame 0: no jump at the start
            s_.climbFrom -= rotYaw(s_.yaw, rootTranslation(*c, s_.clipTime, false) - rootTranslation(*c, 0, false));
    }
}

bool Player::beamFalling(float dt) {
    if (s_.clip == "bbeam_fall_left" || s_.clip == "bbeam_fall_right" || s_.clip == "bbeam_drop_right") {
        if (warpStep(dt)) {
            s_.state = State::Hang;
            s_.savingGrab = 0;
            play("ledgeb_idle", true);
            placeOnLedge();
        }
        return true;
    }
    if (s_.clip != "bbeam_fall_left_no_ledge" && s_.clip != "bbeam_fall_right_no_ledge" && s_.clip != "bbeam_drop_right_no_ledge" &&
        (s_.clip != "bbeam_somersault_forward" || s_.ledge >= 0))
        return false;
    // its root motion off the beam (no collision but the floor under her), then the fall with the clip's last speed
    const anim::Clip* c = anims_.find(s_.clip);
    advanceClip(dt);
    const auto root = [&](double t) {
        if (c && s_.clip == "bbeam_somersault_forward") return rootDelta(anims_, s_, *c, 0, t);
        vec3 r = c ? rootTranslation(*c, t, false) - rootTranslation(*c, 0, false) : vec3(0);
        if (s_.mirror) r.x = -r.x; // a mirrored request (the drop to her left)
        return r;
    };
    const vec3 prev = s_.pos;
    s_.pos = s_.climbFrom + rotYaw(s_.climbYawFrom, root(s_.clipTime));
    if (prev.z > s_.pos.z) {
        if (const auto g = col_.groundProbe(vec3(xy(s_.pos), prev.z + 1), prev.z - s_.pos.z + 1)) {
            s_.pos.z = g->point.z;
            s_.vel = vec3(0);
            land(vec2(0));
            return true;
        }
    }
    if (!clipDone()) return true;
    const double end = c ? c->durationSeconds() : 0;
    const vec3 last = c ? (root(end) - root(std::max(0.0, end - 1.0 / 30))) * 30.0f : vec3(0);
    s_.regrabCooldown = 0.2f; // ours [I]: not back onto the beam she fell off
    startFall(rotYaw(s_.climbYawFrom, last));
    return true;
}

// ---- water ----------------------------------------------------------------------------------
// 0x710A20 Player_FindWaterVolume compares signed priority, surface height and current strength, in that order.
int Player::waterAt(vec3 feet) const {
    const vec3 c = feet + vec3(0, 0, t_.waterProbeCenterZ), h = t_.waterProbeHalf;
    int best = -1;
    auto rank = std::tuple{-9999.0f, -16384000.0f, -1.0f};
    for (size_t i = 0; i < col_.markup.size(); ++i) {
        const auto& m = col_.markup[i];
        if (m.type != 10 || !insideWater(m, c, h)) continue;
        const auto candidate = std::tuple{m.points.size() > kWaterIds ? m.points[kWaterIds].z : 0.0f, m.points[1].z,
                                          m.points.size() > kWaterFlow ? m.points[kWaterFlow].x : 0.0f};
        if (candidate > rank) rank = candidate, best = int(i);
    }
    return best;
}

// The swimming root's level at the surface: the wave surface less swimSurfaceDepth.
float Player::surfaceZ() const {
    return waterSurface(col_.markup[size_t(s_.water)], vec2(s_.pos), waveSeconds_) - t_.swimSurfaceDepth;
}

bool Player::enterWater() {
    const int w = waterAt(s_.pos);
    if (w < 0) return false;
    const auto& vol = col_.markup[size_t(w)];
    const float surf = waterSurface(vol, vec2(s_.pos), waveSeconds_);
    const bool airborne = s_.state == State::Jump || s_.state == State::Fall;
    // From the air she is in once her root is under the volume's top: tru.exe 0x5D77E0 Water_ClassifyInstanceDepth classes the depth (0x5D3860 Water_GetDepthClass:
    // class 0x400 = dry while z - top > 0) against the volume's +0x58 surfaceZ top without the waves [O]; Wine (l2_cliffclimb
    // sea): the entry state S104 / S105 began the frame after her root passed the top, up to 356 over a wave trough.
    if (s_.pos.z > (airborne ? vol.points[1].z : surf)) return false;
    // Supported by a moving solid (a floating boat's deck: Scene loose bodies are collision dynamics) - standing on it,
    // or coming down onto it within a step - she is not in the water, whatever the static top or the waves say: the
    // hull keeps its deck dry. With the drawn swell in the sim's sea (game::setSeaSwell) l2_cliffclimb's motorboat
    // heaves its deck to 78, under the volume's top 108; tru.exe's decks never sit under the top [I], so it needs no
    // such rule. Off the deck's edge (no floor under her, or the hull's side) the entry fires as before. Only while her
    // feet are over the wave surface (which carries the swell the boat rides): a platform or crate sunk or lowered under
    // it (a flooding ship, a water-level puzzle) is under water, and she swims off it.
    if (const auto deck = col_.groundProbe(s_.pos + vec3(0, 0, t_.stepUp), t_.stepUp + (airborne ? t_.stepDown : 20.0f));
        s_.pos.z > surf && deck && deck->dynamic >= 0 && deck->normal.z >= t_.minFloorNormalZ)
        return false;
    // Shallow (a floor within swimDepth under the surface): walk. Feet already deeper than that are swimming (placed under
    // l7_arctic_sea's ice by 275_hel_explosion, where the probe from the surface would hit the ice).
    if (s_.pos.z > surf - t_.swimDepth)
        if (auto floor = col_.groundProbe(vec3(s_.pos.x, s_.pos.y, surf), t_.swimDepth); floor) return false;
    s_.water = w;
    s_.pitch = 0;
    s_.ledge = -1;
    if (airborne) { // the entry keeps her velocity (waterEntry)
        const bool swan = swanClip(s_.clip) && anims_.find("swim_swan_land");
        s_.state = State::SwimSplash;
        play(swan ? "swim_swan_land" : "swim_jump_land", false);
        s_.clipTime = s_.clipStart = 0; // both play from their first frame for their whole length (Tuning "Water entry")
    } else if (s_.pos.z <= surf - t_.swimDepth) { // placed deep (275_hel_explosion's end): stays under, swimming
        s_.vel = vec3(0);
        s_.state = State::SwimUnder;
        play("swim_submerged_idle", true);
    } else {
        s_.vel = vec3(0);
        s_.state = State::Surfacing;
        play("swim_sub_up", true);
    }
    return true;
}

// Sphere (swimRadius) around the swimming root, slid along contacts; never above the water surface unless the entry
// from the air (waterEntry) asks for it.
vec3 Player::swimSlide(vec3 pos, vec3 delta, bool clampToSurface) const {
    pos = swimSweep(col_, pos, delta, t_.swimRadius);
    if (clampToSurface) pos.z = std::min(pos.z, surfaceZ());
    return pos;
}

// The entry from the air (tru.exe SwimSplashDownState; Tuning "Water entry", docs/GAMEPLAY.md "Water entry"). Each
// 60 Hz frame (timeMult tm = 30 dt) the chart's actions move the root first, then her velocity, which shrinks by
// 1 - waterDrag x tm, moves her by its trapezoid (as the instance integrator 0x5DB370 Instance_IntegrateVelocity with that deceleration), then the
// clip's root motion. Measured in tru.exe under Wine (l2_cliffclimb sea; her root's deepest under the wave surface, the
// rest level being 44.1 under it): a fall from 762 over the volume's top 119, from 3000 367, from 6000 783; a running
// jump off the yacht's bow 66; the swan dive off the bow 1170 after 1 s. The jump entry ends after swim_jump_land
// (1.1 s) treading, or floating up (Surfacing) when still under; the swan dive after swim_swan_land under water (S154,
// the submerged swim). Touching something under her ends either at once floating up (T895 PSCCF_CheckProxySupport ->
// S115 [O chart]; Wine: a swan dive onto a rock 300 under went to the surface group and rose).
void Player::waterEntry(float dt) {
    const float tm = 30.0f * dt;
    const float wave = waterSurface(col_.markup[size_t(s_.water)], vec2(s_.pos), waveSeconds_), rest = wave - t_.swimSurfaceDepth;
    const bool swan = s_.clip == "swim_swan_land";
    const double t0 = s_.clipTime;
    if (t0 <= 0) { // the state's first frame moves her by her velocity alone (Wine: v unchanged, no gravity, no actions)
        advanceClip(dt);
        s_.clipTime = std::max(s_.clipTime, double(dt)); // (no clip: still past the first frame)
        s_.pos = swimSlide(s_.pos, s_.vel * dt, false);
        return;
    }
    float z = s_.pos.z;
    if (swan) { // action 1302 (0x75DC20 PSCAF_SinkToWaterDepth_Update), S105 prop 1307 = -100, no target: 12 frames from the second (Wine: 12, 13)
        if (t0 < t_.swanSinkSeconds + 0.5 * dt) z -= t_.swanSink * tm;
    } else {
        if (z > wave) z += std::max(wave - z, -t_.splashRise * tm); // action 1302: down to the wave surface
        const float dl = rest - z;                                   // action 1301 (0x76D710 PSCAF_FloatAtWaterSurface_Update): to the rest level
        z += dl >= 0 ? std::min(t_.splashRise * tm, dl) : std::max(dl, -t_.splashSinkCap / tm);
    }
    const vec3 v0 = s_.vel, v1 = v0 * (1.0f - t_.waterDrag * tm);
    s_.vel = v1;
    const vec3 delta = vec3(0, 0, z - s_.pos.z) + (v0 + v1) * (0.5f * dt) + toWorld(advanceClip(dt));
    const vec3 want = s_.pos + delta;
    s_.pos = swimSlide(s_.pos, delta, false);
    if (delta.z < 0 && s_.pos.z > want.z + 1.0f) { // held up by the floor or a rock: float up
        s_.vel = vec3(0), s_.pitch = 0;
        s_.state = State::Surfacing;
        play("swim_surfaceidle", true);
        return;
    }
    if (!clipDone()) return;
    s_.vel = vec3(0), s_.pitch = 0;
    const bool under = s_.pos.z < rest - 1;
    s_.state = swan ? (under ? State::SwimUnder : State::SwimTread) : (under ? State::Surfacing : State::SwimTread);
    play(s_.state == State::SwimUnder ? "swim_submerged_idle" : "swim_surfaceidle", true);
}

// At the surface, facing a wall whose top is 50..400 above the water: swim_climbout. Its root rises 172.8
// and moves 308.7 forward; the start is placed so its hands (at the start time) reach the edge and its
// root ends on the top.
bool Player::tryClimbOut(float reach) {
    const anim::Clip* c = anims_.find("swim_climbout");
    if (!c) return false;
    const float surf = surfaceZ() + t_.swimSurfaceDepth;
    const auto wall = col_.sweepSphere(s_.pos, t_.swimRadius, forward() * reach);
    if (!wall || std::abs(wall->normal.z) > 0.5f || glm::dot(xy(wall->normal), xy(forward())) > -0.5f) return false;
    const vec3 edge = wall->point;
    const auto top = col_.groundProbe(vec3(xy(edge) + xy(forward()) * 50.0f, surf + 400.0f), 400.0f);
    if (!top || top->normal.z < t_.minFloorNormalZ || top->point.z - surf < 50.0f) return false;
    // The lip can be a thin sliver below a ramp. The collision-free clip must
    // finish on a floor reachable by the same ground probe used when it ends.
    const double start = clipBlend(s_.clip, "swim_climbout").startSeconds;
    const vec3 hands = anims_.handsAt(*c, start).value_or(vec3(0, -205.4f, 164.1f));
    const vec3 motion = rootTranslation(*c, c->durationSeconds(), false) - rootTranslation(*c, start, false);
    const vec3 from(xy(edge) + xy(forward()) * hands.y, top->point.z - motion.z);
    const vec3 end = from + toWorld(motion);
    const auto floor = col_.groundProbe(end + vec3(0, 0, t_.stepUp), t_.stepUp + t_.stepDown);
    if (!floor || !standable(end, *floor)) return false;
    play("swim_climbout", false);
    s_.pos = from;
    s_.climbWarp = false;
    s_.state = State::SwimClimbOut;
    s_.vel = vec3(0);
    return true;
}

bool Player::lowClimbStep(float dt) {
    const auto* clip = anims_.find(s_.clip);
    if (!clip) return true;
    advanceClip(dt);
    const auto blend = clipBlend({}, s_.clip);
    const float u = blend.blendSeconds > 0 ? float(std::clamp((s_.clipTime - blend.startSeconds) / blend.blendSeconds, 0.0, 1.0)) : 1.0f;
    s_.yaw = wrapAngle(s_.climbYawFrom + u * wrapAngle(s_.climbYawTo - s_.climbYawFrom));
    const auto remaining = rootTranslation(*clip, clip->durationSeconds(), false) - rootTranslation(*clip, s_.clipTime, false);
    const auto aligned = s_.climbTo - toWorld(remaining);
    s_.pos = glm::mix(s_.climbFrom, aligned, u);
    s_.pos.z = glm::mix(s_.climbFrom.z, aligned.z, u * u * u);
    // S242 leaves on the final root movement with forward held (key 38 in
    // the 47-key clip), before the settling tail.
    return clipDone() || (u >= 1 && glm::length(remaining) < 0.01f);
}

// Under-water evasive dodge. lara.drm chart [O]: from the submerged combat idle S185 the roll button (cond 0x98 = 51)
// enters S167, the jump button (52) S196; there the stick's quadrant as on screen (cond 0x195: 450 up, 451 down, 452 /
// 453 the sides) picks the state: up -> swim_submerged_dodge_up (request 878; root 883 up in 30 frames), down ->
// _dodge_down (864; 881 down in 20), a side -> _dodge_side (876 / 877; 792 sideways in 30, mirrored for the other
// side), no stick -> up (T996 / T1060); with cond 0x218 set (a flag of the aim controller, 0xFADFB0 g_PlayerControl + 0x50 + 0x195) the
// sides are _dodge_forward (863; 468 ahead in 26) and _dodge_backward (875; 450 back). [I] 0x218 = she is side-on to
// the camera (heading more than 45 deg off its view line), so the stick's side that runs along her heading is ahead.
bool Player::startDodge(vec2 stick) {
    std::string clip = "swim_submerged_dodge_up";
    bool mirror = false;
    if (glm::length(stick) > 0.3f) {
        if (std::abs(stick.y) >= std::abs(stick.x)) clip = stick.y > 0 ? "swim_submerged_dodge_up" : "swim_submerged_dodge_down";
        else {
            // the stick's side in her own frame: the view line is yaw_cam; her right is (sin yaw, -cos yaw)
            const float rel = wrapAngle(s_.yaw - cameraYaw_); // her heading from the camera's view line (+ = to its left)
            const bool sideOn = std::abs(std::sin(rel)) > std::sin(glm::radians(45.0f));
            if (sideOn) clip = (stick.x > 0) == (rel < 0) ? "swim_submerged_dodge_forward" : "swim_submerged_dodge_backward";
            else {
                clip = "swim_submerged_dodge_side";
                const anim::Clip* c = anims_.find(clip);
                if (!c) return false;
                const bool wantRight = (stick.x > 0) == (std::cos(rel) > 0); // facing the camera swaps the sides
                const vec3 d = rootTranslation(*c, c->durationSeconds(), false) - rootTranslation(*c, 0, false);
                const bool clipRight = d.x < 0; // model frame: -y ahead, +x her left
                mirror = wantRight != clipRight;
            }
        }
    }
    if (!anims_.find(clip)) return false;
    s_.state = State::SwimDodge;
    s_.vel = vec3(0);
    play(clip, false, 1, mirror);
    return true;
}

void Player::swim(vec2 move, const Actions& a, bool jumpPressed, bool dropPressed, float dt) {
    // The surface sea and the ruins are separate volumes. A climb-out keeps the ledge it already caught.
    if (s_.state != State::SwimClimbOut) {
        s_.water = waterAt(s_.pos);
        if (s_.water < 0) {
            s_.pitch = 0;
            startFall(s_.vel);
            return;
        }
    }
    const float mag = std::min(1.0f, glm::length(move));
    const bool wantsMove = mag > 0.1f;
    const float target = wantsMove ? std::atan2(move.y, move.x) : s_.yaw;
    auto standUp = [&](float floorZ) {
        s_.pos.z = floorZ;
        s_.water = -1;
        s_.pitch = 0;
        s_.vel = vec3(0);
        s_.state = State::Idle;
        s_.fallStartZ = floorZ;
        play("ng_idle", true);
        if (wading() && anims_.find("swim_to_wade")) s_.state = State::Land, play("swim_to_wade", false); // [I] its use
    };
    const float surf = surfaceZ();
    // The water left her: tru.exe classes her water every frame (0x5D77E0 Water_ClassifyInstanceDepth -> 0x5D3860 Water_GetDepthClass) from her volume's surface as it
    // is now, and the class is 0x400 (dry) as soon as her root is over it (+0x20 = z - surface > 0, +0x24 likewise) [O].
    // A scripted level that drops away faster than she floats down with it (l7_yggdrasil_end's 8309 is set to its marker
    // 13 986 below at once by its constructor) therefore leaves her in the air: she falls from where she is [I: the
    // chart's swim states leave by that class; the fall is the plain one, no clip of its own found].
    // The entry from the air begins over the wave surface (up to the volume's top, enterWater) and pushes her down.
    const float dryAbove = s_.state == State::SwimSplash ? col_.markup[size_t(s_.water)].points[1].z : surf + t_.swimSurfaceDepth;
    if (s_.state != State::SwimClimbOut && s_.pos.z > dryAbove) {
        s_.water = -1;
        s_.pitch = 0;
        startFall(vec3(0));
        return;
    }
    // Stroke of a swim that moves: at the surface swim_surface_fast_forward, under water swim_sub; with Shift held the
    // sprint stroke at swimSprintFactor (tru.exe under Wine, l2_cliffclimb sea: 53.94 vs 44.95 units per frame at the
    // surface and under water; request 896 / 934 clips, the surface pose fits swim_surface_sprint_forward). The surface
    // strokes are lara.drm's 3-way surface blends, request 881 (normal) and 896 (sprint): tru.exe's surface-swim pose
    // fits swim_surface_fast_forward at body rms 10.7 vs swim_sub 30.0 (docs/GAMEPLAY.md). The sprint stamina is the
    // run sprint's: after sprintSeconds the exhaustion clip plays once at normal speed, then she sprints again once
    // sprintResume is refilled (Wine: 9.95 s sprint, then 2.13 s normal / 0.95 s sprint while Shift stays held).
    // Returns the speed factor.
    auto stroke = [&](bool surface) {
        const std::string_view normal = surface ? "swim_surface_fast_forward" : "swim_sub",
                               fast = surface ? "swim_surface_sprint_forward" : "swim_submerged_sprint";
        if (swimSprintClip(s_.clip)) {
            if (s_.sprintUsed >= t_.sprintSeconds) play(surface ? "swim_surface_exhausted" : "swim_submerged_exhausted", false);
            else play(a.sprint ? fast : normal, true);
        } else if (swimExhaustedClip(s_.clip)) {
            if (clipDone()) play(normal, true);
        } else {
            play(a.sprint && s_.sprintUsed <= t_.sprintSeconds - t_.sprintResume ? fast : normal, true);
        }
        return swimSprintClip(s_.clip) ? t_.swimSprintFactor : 1.0f;
    };
    // Swim velocity (tru.exe 0x755A00 PSCAF_AnalogLocomotionVelocity_Update): the swim speed ramps to `swimSpeed * wish` at swimAccel (swimDecel when
    // slowing), and the velocity moves kSwimVelocityBlend of the way to `dir * speed` each 30 Hz frame, so it trails her
    // heading in a turn and eases into the ramp's ends.
    if (s_.state != State::SwimSurface && s_.state != State::SwimTread && s_.state != State::SwimUnder) s_.swimSpeed = -1;
    auto swimTowards = [&](vec3 dir, float wish) {
        const float speed = glm::length(s_.vel), want = t_.swimSpeed * wish;
        float& sp = s_.swimSpeed;
        if (sp < 0) sp = speed; // entering the swim: from the velocity it has
        sp = want > sp ? std::min(want, sp + t_.swimAccel * dt) : std::max(want, sp - t_.swimDecel * dt);
        if (wish <= 0 && speed > 1e-4f) dir = s_.vel / speed; // coasting keeps its heading
        s_.vel += (dir * sp - s_.vel) * (1.0f - std::pow(1.0f - kSwimVelocityBlend, dt * 30.0f));
        // plus the volume's current (0x755A00 PSCAF_AnalogLocomotionVelocity_Update adds 0x6ACB60 WaterVolume_GetFlow to the swim velocity it steers to [I: added straight on])
        s_.pos = swimSlide(s_.pos, (s_.vel + waterFlow(col_.markup[size_t(s_.water)], s_.pos)) * dt);
    };
    // Turning toward the stick (kSwimTurnRate): her heading's angle off the camera's view line runs to the stick's at
    // kSwimTurnRate, so a turning camera carries her with it; in the world she turns at most kSwimTurnAccel / speed.
    auto swimTurn = [&](float speed) {
        const float held = approachAngle(s_.yaw + wrapAngle(cameraYaw_ - prevCameraYaw_), target, kSwimTurnRate * dt);
        s_.yaw = approachAngle(s_.yaw, held, std::min(t_.turnRate, kSwimTurnAccel / std::max(speed, 1.0f)) * dt);
    };
    switch (s_.state) {
    case State::SwimSplash: // tru.exe SwimSplashDownState: the entry from the air (waterEntry)
        waterEntry(dt);
        break;
    case State::Surfacing: { // drop takes control under water
        // Floating up to the surface: action 1301 at the entry's prop 1307 = 30 a 30 Hz frame (tru.exe under Wine: after
        // a deep entry the surface group S111 rises 15.0 a 60 Hz frame until the root is swimSurfaceDepth under the waves).
        advanceClip(dt);
        const float rise = std::min(t_.splashRise * 30.0f * dt, std::max(0.0f, surf - s_.pos.z));
        s_.pos = swimSlide(s_.pos, vec3(0, 0, rise));
        if (s_.pos.z >= surf - 1e-3f) { s_.state = State::SwimTread; play("swim_surfaceidle", true); }
        else if (dropPressed) { s_.state = State::SwimUnder; }
        break;
    }
    case State::SwimTread:
    case State::SwimSurface: {
        s_.pos.z = surf, s_.vel.z = 0; // held at the surface: what is left of a rise does not carry on (or into a dive)
        s_.pitch += std::clamp(-s_.pitch, -t_.turnRate * dt, t_.turnRate * dt); // level out after surfacing
        // Turning on the spot (chart surface group S115 -> S145 / S144 [O]: the stick to a side quadrant, MoveDir 412 /
        // 413, plays swim_surface_idle_turn_90, request 832; behind her, 411, swim_surface_idle_turn_180, request 833;
        // one of each pair mirrored, transition flags 2 / 5): the clip's root turn (a quarter right / a half left in 15
        // frames, mirrored for the other way) turns her, then the stroke starts.
        if (s_.clip == "swim_surface_idle_turn_90" || s_.clip == "swim_surface_idle_turn_180") {
            if (!clipDone()) {
                advanceRoot(dt);
                s_.vel = vec3(0), s_.swimSpeed = 0;
                s_.pos = swimSlide(s_.pos, waterFlow(col_.markup[size_t(s_.water)], s_.pos) * dt);
                s_.pos.z = surf;
                break;
            }
            play("swim_surfaceidle", true);
        }
        if (wantsMove && s_.state == State::SwimTread && glm::length(xy(s_.vel)) < 1.0f) {
            const float off = wrapAngle(target - s_.yaw);
            if (std::abs(off) >= glm::radians(135.0f) && anims_.find("swim_surface_idle_turn_180")) {
                play("swim_surface_idle_turn_180", false, 1, off < 0);
                break;
            }
            if (std::abs(off) >= glm::radians(45.0f) && anims_.find("swim_surface_idle_turn_90")) {
                play("swim_surface_idle_turn_90", false, 1, off > 0);
                break;
            }
        }
        // Climb out: swimming at an edge with the stick held toward it she climbs out by herself (controls; no button).
        // [I] once the wall is within the clip's reach (its hands start 205.4 ahead of the root) and the stick points
        // within 45 deg of her heading. A ledge 90 or more over her root: swim_climbout_A / _B / _C (requests 890 / 889 /
        // 888, Player::tryClimbOutToLedge), else the single swim_climbout (891). The chart's climb-out into a wall hug
        // (S237 T1110, request 887 on clearance result 8) is not ported: the swim query's target rule is not decoded
        // and tru.exe never takes it at the one shelf over open water our survey found (l2_cliffclimb 936; Wine,
        // OU-PLY-003).
        if (wantsMove && std::abs(wrapAngle(target - s_.yaw)) < glm::radians(45.0f) &&
            (tryClimbOutToLedge(dt) || tryClimbOut(t_.swimRadius + 130.0f))) break;
        // Surface dive (chart S115 -> S106, T887: the crouch button, cond 0x98 = 118, with the water's depth class
        // 0x325, cond 0x323 = 805): only where the water is at least diveDepth (player data +0xB2 = 948) deep.
        if (dropPressed && !col_.groundProbe(vec3(xy(s_.pos), surf + t_.swimSurfaceDepth), t_.diveDepth)) {
            s_.state = State::SwimDive;
            s_.pitch = 0;
            play("swim_surfacedive", false);
            break;
        }
        float speed = 1;
        if (wantsMove) {
            swimTurn(glm::length(xy(s_.vel)));
            // tru.exe has one SwimState for surface and under water; the surface strokes are its surface blends (stroke).
            s_.state = State::SwimSurface;
            speed = stroke(true);
        } else if (s_.state == State::SwimSurface) {
            s_.state = State::SwimTread;
            play("swim_surfaceidle", true);
        }
        advanceClip(dt);
        swimTowards(forward(), s_.state == State::SwimSurface ? mag * speed : 0.0f);
        s_.pos.z = surf;
        // Water_GetDepthClass (0x5D3860) measures from the water top, not the floating root.
        // At swimDepth she must stay afloat, as in enterWater and wading.
        const vec3 top(xy(s_.pos), surf + t_.swimSurfaceDepth);
        if (auto floor = col_.groundProbe(top, t_.swimDepth);
            floor && top.z - floor->point.z < t_.swimDepth && floor->normal.z >= t_.minFloorNormalZ)
            standUp(floor->point.z);
        break;
    }
    case State::SwimDive: // swim_surfacedive root motion: 112 forward, 667 down
        s_.pos = swimSlide(s_.pos, toWorld(advanceClip(dt)));
        if (clipDone()) { s_.state = State::SwimUnder; s_.pitch = 0; play("swim_submerged_idle", true); }
        break;
    case State::SwimUnder: {
        // Stick swims horizontally (camera-relative), jump / drop held swim up / down; the swim direction's
        // pitch turns towards the wish at turnRate. [I] the original's under-water control scheme. The model is
        // pitched by the swim pitch (Player::modelMatrix), so the level stroke swim_sub plays at every pitch:
        // its body is level (8.8 deg), swim_sub_up / _down tilt it +35 / -39 deg themselves and would double it.
        // Evasive dodge (chart S185 -> S167 / S196: in combat mode, the roll or the jump button, cond 0x98 = 51 / 52).
        if (a.aim && (dropPressed || jumpPressed) && startDodge(a.move)) break;
        const float h = wantsMove ? mag : 0.0f, v = float(a.jump) - float(a.drop);
        if (h > 0 || v != 0) {
            if (wantsMove) swimTurn(glm::length(s_.vel));
            // The stick's forward share swims along the camera's view line (controls: Forward + the camera steer her),
            // back against it. tru.exe under Wine (l2_cliffclimb sea: a dive, then forward and sprint held;
            // openunderworld-work/scratch/swimsprint/under1.txt, velocity at player +0x2A0, camera position): with the
            // camera looking down at her after the dive (root-to-camera pitch p) her velocity's pitch is p + 9.2 deg
            // for p below -14 deg (-28.8 at -36.8, -21.3 at -30.5, -13.4 at -22.5, -5.5 at -13.9), and the lead shrinks
            // to nothing at p = +8.5 (0.9 at -6.4, 5.7 at -0.3, 7.8 at 3.7, 8.2 at 7.5): she goes on down, levels out
            // as the camera trails behind her and ends rising gently. Fitted: lead x sqrt((hi - p) / (hi - lo)) [I form].
            const float along = wantsMove ? a.move.y / std::max(glm::length(a.move), 1e-4f) : 0.0f;
            const float lead = kSwimSteerLead * std::sqrt(std::clamp((kSwimSteerHi - cameraPitch_) / (kSwimSteerHi - kSwimSteerLo), 0.0f, 1.0f));
            const float view = cameraPitch_ + lead;
            const float steer = view * along;
            const float wish = std::atan2(v + h * std::sin(steer), h * std::cos(steer));
            s_.pitch += std::clamp(wish - s_.pitch, -t_.turnRate * dt, t_.turnRate * dt);
            const float k = stroke(false);
            swimTowards(forward() * std::cos(s_.pitch) + vec3(0, 0, std::sin(s_.pitch)), std::min(1.0f, std::hypot(h, v)) * k);
        } else {
            s_.pitch += std::clamp(-s_.pitch, -t_.turnRate * dt, t_.turnRate * dt);
            swimTowards(forward(), 0.0f);
            play("swim_submerged_idle", true);
        }
        advanceClip(dt);
        if (s_.pos.z >= surf) {
            s_.state = State::SwimTread;
            play("swim_surfaceidle", true);
        }
        break;
    }
    case State::SwimDodge: // the dodge clip's root motion, slid along walls; then she idles where it left her
        s_.pos = swimSlide(s_.pos, toWorld(advanceClip(dt)));
        if (clipDone()) {
            s_.vel = vec3(0), s_.pitch = 0;
            s_.state = s_.pos.z < surf - 1 ? State::SwimUnder : State::SwimTread;
            play(s_.state == State::SwimUnder ? "swim_submerged_idle" : "swim_surfaceidle", true);
        }
        break;
    case State::SwimClimbOut: // full root motion, no collision (as ClimbUp)
        if (s_.clip == "swim_climbout_A") { // the grab: carried square to the ledge into the hang (Player::tryClimbOutToLedge)
            advanceClip(dt);
            const double dur = std::max(1e-3, anims_.find(s_.clip)->durationSeconds());
            s_.pos = glm::mix(s_.climbFrom, s_.climbTo, float(std::clamp(s_.clipTime / dur, 0.0, 1.0)));
            if (clipDone()) s_.pos = s_.climbTo, play("swim_climbout_B", false);
            break;
        }
        if (s_.clip == "swim_climbout_B") { // the hang: one cycle, then up [I: cond 0xDA not decoded]
            advanceClip(dt);
            if (clipDone()) play("swim_climbout_C", false);
            break;
        }
        if (s_.clip == "swim_climbout" && s_.climbWarp) {
            if (lowClimbStep(dt)) {
                s_.climbWarp = false;
                standUp(s_.pos.z);
            }
            break;
        }
        s_.pos += toWorld(advanceClip(dt));
        if (clipDone()) {
            if (auto g = col_.groundProbe(s_.pos + vec3(0, 0, t_.stepUp), t_.stepUp + t_.stepDown)) standUp(g->point.z);
            else standUp(s_.pos.z);
        }
        break;
    default: break;
    }
}

// ---- chart drive (docs/re/PLAYER_CHART.md "Drive mode") ----------------------------------------------------------
// Lara's chart (ChartShadow.cpp Drive) decided the state; this applies it with her collision. The clip stands where the
// chart's clock has it (ChartRuntime::animFrames, 30 Hz frames / 30 = clip seconds), so its root motion is the clip's
// between the previous tick's time and this one's (a fresh clip: from where it started). Clips that turn the root turn
// her and carry their translation in the frame they started in (advanceRoot's rule).
void Player::drive(const DriveStep& d, float dt) {
    if (d.proxy) proxy_.approach(*d.proxy, dt); // 0x490E60 runs every frame, whatever the state
    s_.fallHeight = 0;
    s_.regrabCooldown = std::max(0.0f, s_.regrabCooldown - dt);
    advanceGrappleUpper(dt);
    // Sprint stamina as Player::tick runs it (the chart reads it through condition 0x205 and nodes 46 / 99) [I: tru.exe's
    // stamina actions 0x74FD70 SprintStamina_CanSprint are not ported].
    if (s_.clip == "sprint_loop") s_.sprintUsed += dt;
    else if (s_.clip != "ng_sprint_to_exhaust" && s_.clip != "ng_run_exhaust") s_.sprintUsed = std::max(0.0f, s_.sprintUsed - dt);
    double t0 = s_.clipTime, t1 = t0;
    vec3 tail(0); // the ending clip's last step on the tick the chart leaves it (below)
    if (!d.clip.empty()) {
        const bool fresh = d.restart || s_.clip != d.clip || s_.mirror != d.mirror;
        if (fresh) {
            t0 = s_.clipStart = d.start;
            ++s_.clipSerial;
            // The crossfade (tru.exe 0x441FB0 AnimLayer_StartClip at the new request, over the pattern's blend frames): the window holds the
            // new clip's lead at its first frame and moves her by the pattern's window mode (+0x18 -> channel +0x64 ->
            // +0x60, 0x4428A0 AnimLayer_PlayPattern / 0x441FB0 AnimLayer_StartClip) each step of 0x43B870 AnimCrossfade_StepWindowMotion (via 0x43C8E0 AnimChannel_GetWindowStepMotion), w linear at each step's midpoint (0x4332C0 AnimCurve_Evaluate
            // without a curve); the clip's own root motion counts after the window [O decomp]:
            // - 1: along her forward axis (0x8C9F30 g_AnimCrossfadeForwardAxis) at lerp(|outgoing root speed| r+0x50, |incoming root speed at its
            //   start| r+0x60, w) [O: WineChartTrace, W/chart/wine/README.md "Drive-mode findings"; S245: 0 -> 85.05 per
            //   frame over 4 frames = 170.1]. Mode 3 (a carried global velocity, 0x8C7020 g_AnimAlignPendingDisplacement) is taken as 1 [U].
            // - 2: the same lerp of the two root velocities as vectors.
            // - 0: the incoming clip's root displacement from the window's start to its end (r+0x10 / r+0x20 = 0x4358E0 Anim_GetRootDisplacement
            //   from 0 to start - blend / start, the time before the clip counting as the origin), times each step's
            //   share of the window: a constant speed (Wine ch_beam_walk_back S943 bbeam_stepback, start 5 blend 5: 4.356
            //   a tick backward for 10 ticks = its root at 500 time units, 43.56, then the clip's last 27.0) [O-runtime].
            const anim::Clip* oc = anims_.find(s_.clip);
            const anim::Clip* nc = anims_.find(d.clip);
            // A once clip that ends on this tick (the change by AnimationEnded): tru.exe's anim update moves her root
            // through the clip's last step before the chart switches on that frame, and the new clip's first step
            // comes on the next frame (Wine ch_beam_walk_back_rng S943 bbeam_stepback -> S944 at t254: +13.51 on t253
            // and again on t254, the clip's last 27.0; ours dropped the second half and stayed 13.5 behind on the beam).
            if (oc && !s_.loop) {
                const double dur = oc->durationSeconds();
                const double a = std::max(s_.clipTime, rootLead_.start + double(rootLead_.hold));
                const double b = std::min(dur, s_.clipTime + double(s_.clipRate) * dt);
                if (b >= dur - 1e-6 && b > a) {
                    const vec3 r = rootDelta(anims_, s_, *oc, a, b);
                    const float k = s_.mirror ? -1.0f : 1.0f;
                    if (std::abs(rootYaw(*oc, dur, false) - rootYaw(*oc, 0, false)) > 1e-3f) {
                        const float base = s_.yaw - k * rootYaw(*oc, a, false);
                        tail = rotYaw(base, r);
                        s_.yaw = wrapAngle(base + k * rootYaw(*oc, b, false));
                    } else {
                        tail = toWorld(r);
                    }
                }
            }
            if (d.crossfade > 0 && oc && nc) {
                constexpr double h = 1.0 / 60.0;
                const auto velocity = [&](const anim::Clip& c, double t, bool loop, bool mirror) {
                    const double a = loop ? t : std::clamp(t, 0.0, std::max(0.0, c.durationSeconds() - h));
                    vec3 v = (rootTranslation(c, a + h, loop) - rootTranslation(c, a, loop)) / float(h);
                    if (mirror) v.x = -v.x;
                    return v;
                };
                // the outgoing clip still in its own fade-in window has not moved her root yet: what carries out is
                // the window's own speed (her actual motion), not the held clip's nominal root speed (a one-tick S65
                // between a walk and S39 carried ng_run_start's 20 units a tick into the stop; Wine's walk stop
                // jh_ledge2_walk S75 -> S39 stands dead, its run stop at a crawl lad_a234_climb_up_stick slides ~1 a
                // tick) [O-runtime]
                const bool held = s_.clipTime < rootLead_.start + double(rootLead_.hold) - 1e-6;
                const float heldOut = fade_.left > 0 ? glm::mix(fade_.vOut, fade_.vIn, 1.0f - fade_.left / fade_.total) : 0.0f;
                fade_ = {s_.clip, s_.clipTime, s_.loop, s_.mirror, d.crossfade, d.crossfade};
                fade_.mode = d.window == 0 || d.window == 2 ? d.window : uint8_t(1);
                // Out of the flight (a landing) the key-0 offset does not count: Wine runjump/t1204_stick_jump_stick
                // lands at 5.31 then 15.92 a tick after 20.0 in the air, below the flight speed, where the origin rule
                // gave ng_running_land 85 a frame (jump_brake peaked at 2229 vs the flight's 1975; ChartBlend) [O-runtime]
                const bool landing = s_.state == State::Jump || s_.state == State::Fall || s_.state == State::HangJump;
                // the incoming clip's root from the origin: nothing before its start (but for a landing, above)
                const auto at = [&](double t) {
                    vec3 r = t < -1e-4 && !landing ? vec3(0) : rootTranslation(*nc, std::max(t, 0.0), d.loop);
                    if (d.mirror) r.x = -r.x;
                    return r;
                };
                // r+0x60: the incoming clip's root velocity over the last frame of the window, the root before the
                // clip's first key counting as the origin: S245's window ends at ng_planted_jump_forward's frame 1, its
                // frame 0 root is 85.05 forward of the origin -> 85.05 per frame (WineChartTrace; ChartA's key-0 offset) [O]
                const double frame = 1.0 / 30.0, ts = t0 + fade_.total - frame;
                fade_.vInV = (at(ts) - at(ts - frame)) / float(frame), fade_.vIn = glm::length(fade_.vInV);
                // a once clip at its last frame (the chart's AnimationEnded rounds the length to whole keys) has no root
                // speed left to carry out (Wine b973_top_run_fwd S57 -> S40: 3.3 on the change's tick, then 0; ours
                // drifted ~50 units through ng_idle's 25-frame window) [O-runtime]
                const bool ended = !s_.loop && s_.clipTime >= oc->durationSeconds() - 1.0 / 30.0;
                // (a held outgoing clip carries the window's own speed along her forward axis, above)
                fade_.vOutV = held ? vec3(0, -heldOut, 0) : ended ? vec3(0) : velocity(*oc, s_.clipTime, s_.loop, s_.mirror);
                fade_.vOut = glm::length(fade_.vOutV);
                // mode 0: 0x4358E0 Anim_GetRootDisplacement from 0 to t sums the root's motion from the origin (0 at t <= 0)
                const auto fromOrigin = [&](double t) { return t <= 1e-6 ? vec3(0) : at(t); };
                fade_.disp = fromOrigin(t0 + fade_.total) - fromOrigin(t0);
                // mode 3 with an alignment taken from the context (a ported AnimTarget setter); without one ours keeps
                // mode 1 (the families not ported yet, docs "Mode-3 port plan")
                if (d.window == 3 && d.align)
                    fade_.mode = 3, fade_.disp = vec3(*d.align), fade_.turn = d.align->w, fade_.baseYaw = s_.yaw;
            } else {
                fade_ = {};
            }
            // The new clip's lead holds its first frame while the fade runs (0x433D40 AnimLayer_SetFade's layer fade): its root motion
            // starts once the fade is done (Wine S432: 6 ticks of ~0.2 units, then the shimmy clip from its start;
            // ours ran the clip at once and led Wine by those 6 ticks, reaching S448 early) [O-runtime].
            rootLead_ = {t0, fade_.total};
        }
        s_.clip = d.clip, s_.loop = d.loop, s_.mirror = d.mirror, s_.clipRate = 1;
        s_.clipMix.clear(), s_.mix = 0;
        // the anim layer blend's sub-layers and this tick's weights (tru.exe writes +0x84 animBlendWeights each tick, 0x437BA0 AnimLayer_ComputeBlendWeights)
        s_.blendClips = d.blendClips, s_.blendWeights = d.blendWeights;
        t1 = d.time;
    } else if (const anim::Clip* c = anims_.find(s_.clip)) {
        t1 = t0 + double(d.rate) * dt;
        if (!s_.loop) t1 = std::clamp(t1, std::min(t0, 0.0), c->durationSeconds());
    }
    s_.clipTime = t1;
    vec3 root(0), world(0);
    if (const anim::Clip* c = anims_.find(s_.clip)) {
        const float k = s_.mirror ? -1.0f : 1.0f;
        // root motion counts from the window's end on the clip's own clock (the window spans the blend length before
        // the start frame; the clip runs on from there)
        const auto lead = [&](double t) { return std::max(t, rootLead_.start + double(rootLead_.hold)); };
        const double r0 = lead(t0), r1 = lead(t1);
        root = rootDelta(anims_, s_, *c, r0, r1);
        const bool turns = std::abs(rootYaw(*c, c->durationSeconds(), false) - rootYaw(*c, 0, false)) > 1e-3f;
        if (turns) {
            // the root's turn runs on the clip's own clock through the crossfade window (Wine tr_pole_hoh_right, S637
            // Hpole_PerptoPara: yaw 90 -> 58.8 five ticks in, 0 by 25, while the translation holds) [O-runtime]; the
            // translation is in the clip's origin frame
            const float base = s_.yaw - k * rootYaw(*c, t0, s_.loop);
            world = rotYaw(base, root);
            s_.yaw = wrapAngle(base + k * rootYaw(*c, t1, s_.loop));
        } else {
            world = toWorld(root);
        }
    }
    world += tail;
    if (fade_.left > 0) {
        const float step = std::min(dt, fade_.left);
        const float w = 1.0f - (fade_.left - 0.5f * step) / fade_.total; // the step's midpoint
        fade_.left = std::max(0.0f, fade_.left - dt);
        if (fade_.mode == 0) world += toWorld(fade_.disp * (step / fade_.total)); // 0x43B870 AnimCrossfade_StepWindowMotion case 0
        else if (fade_.mode == 2) world += toWorld(glm::mix(fade_.vOutV, fade_.vInV, w) * step); // case 2
        else if (fade_.mode == 3) { // case 3: the alignment's share of the step, in the frame the window began in
            world += rotYaw(fade_.baseYaw, fade_.disp * (step / fade_.total));
            s_.yaw = wrapAngle(s_.yaw + fade_.turn * (step / fade_.total));
        } else world += toWorld(vec3(0, -1, 0) * (glm::mix(fade_.vOut, fade_.vIn, w) * step)); // case 1
    }
    world += d.hurdleAlign;
    if (d.steer) s_.yaw = approachAngle(s_.yaw, *d.steer, d.steerRate * dt);
    s_.state = d.coarse;
    switch (d.motion) {
    case DriveStep::Motion::Ground: {
        if (!d.hover) s_.pos = depenetrate(s_.pos, t_.stepUp);
        world.z = 0;
        vec3 p = slide(s_.pos, world, t_.stepUp, true);
        // the floor within the snap window keeps her on it; without one she keeps her height (the chart's ground check
        // finds no floor and its states take her into the air: S11 / S13 hold her height, tru.exe [O-data]); a hover
        // (the wall jump's hold) keeps her height over any floor
        if (!d.hover)
            if (const auto g = col_.groundProbe(p + vec3(0, 0, t_.stepUp), t_.stepUp + t_.stepDown); g && g->normal.z >= t_.slideMinNormalZ)
                p.z = g->point.z;
        s_.vel = vec3(xy(p - s_.pos) / std::max(dt, 1e-6f), 0);
        s_.pos = p;
        s_.ledge = -1;
        break;
    }
    case DriveStep::Motion::Slide: {
        // the chart's slope states (S801..S821): legacy State::Slide's integration down the fall line. Off the slide's end
        // (no floor) she keeps her slide velocity, so she leaves the edge and the chart's ground check takes her into the
        // fall (self-test ch20_yggdrasil_hall_eitr_pit stopped at the edge in the slide); on a standable floor she stops
        // (the stumble-off state).
        const auto g = col_.groundProbe(s_.pos + vec3(0, 0, t_.stepUp), t_.stepUp + t_.stepDown);
        const float dl = g ? glm::length(xy(g->normal)) : 0.0f;
        if (g && !standable(s_.pos, *g) && dl >= 1e-4f) slideStep(*g, dl, dt);
        else if (!g) s_.pos = slide(s_.pos, vec3(xy(s_.vel) * dt, 0), t_.stepUp, true);
        else s_.vel = vec3(0);
        s_.fallStartZ = s_.pos.z;
        s_.ledge = -1;
        break;
    }
    case DriveStep::Motion::Air: {
        s_.pos = depenetrate(s_.pos, kProxyBottom, false, true); // the proxy's resolve runs in every state (Player::tick)
        // tru.exe integrator 0x5DB370 Instance_IntegrateVelocity (airMove's); a floor stops the descent (the chart's landing comes from its ground
        // check, event 455). A wall or overhang the capsule meets moves only her position: the flight's velocity keeps
        // pushing into it, so she slides along a leaning face [O-runtime: Wine jh_stick_jump_rebound ticks 90..105, vx
        // 1404.2 on every row while column B's overhang (normal -0.98, 0, -0.18) holds her and carries her 37 out as she
        // falls; ours, clipping it, stopped dead and fell straight; I: ceilings taken alike]. Floor-like contacts clip it.
        vec3 dd = s_.vel * dt + vec3(0, 0, -0.5f * t_.gravity * dt * dt) + vec3(xy(world), 0);
        s_.vel.z -= t_.gravity * dt;
        vec3 p = s_.pos;
        driveLanded_ = false;
        // the proxy's shape in this chart state (proxyShape): the walls stop it at radius + offset - 2 (Wine hang_jump_right S294: root 76.2 off
        // the wall at its end); the floor is the final ground probe's (the capsule's bottom is up in the air)
        const auto shape = airCapsule(proxy_);
        const float R = shape ? shape->radius - 2.0f : t_.radius;
        const vec3 shift = shape ? vec3(xy(forward()) * shape->fwd, 0) : vec3(0);
        for (int iter = 0; iter < 4 && glm::dot(dd, dd) > 1e-8f; ++iter) {
            const vec3 bottom = shift + vec3(0, 0, shape ? shape->bottom + R : t_.radius);
            const auto hit = col_.sweepCapsule(p + bottom,
                                               p + shift + vec3(0, 0, (shape ? shape->top : capHeight()) - R), R, dd);
            if (!hit || (hit->t == 0 && glm::dot(dd, hit->normal) >= 0)) { p += dd; break; }
            const vec3 n = hit->normal;
            p += dd * hit->t + n * kSkin;
            if (n.z >= t_.slideMinNormalZ && s_.vel.z <= 0) {
                const float above = std::max(t_.radius, bottom.z);
                const float below = supportDepth(floorKind(*hit) == Floor::Slide, n, bottom, R);
                if (const auto g = col_.groundProbe(p + vec3(0, 0, above), above + below)) {
                    p.z = g->point.z, s_.vel.z = 0, driveLanded_ = true;
                    break;
                }
            }
            const vec3 rest = dd * (1 - hit->t);
            dd = rest - n * std::min(0.0f, glm::dot(rest, n));
            if (n.z >= t_.slideMinNormalZ) s_.vel -= n * std::min(0.0f, glm::dot(s_.vel, n));
        }
        if (s_.vel.z <= 0)
            if (const auto g = col_.groundProbe(p + vec3(0, 0, t_.radius), t_.radius + kSkin + 2); g && p.z <= g->point.z + 1)
                p.z = g->point.z, s_.vel.z = 0, driveLanded_ = true;
        s_.pos = p;
        s_.ledge = -1;
        s_.jumpTime += dt; // the flight's time for the wall probe (setFlight)
        break;
    }
    case DriveStep::Motion::Hang: {
        s_.vel = world / std::max(dt, 1e-6f);
        if (d.markup < 0 || size_t(d.markup) >= col_.markup.size() || col_.markup[size_t(d.markup)].points.size() < 2) {
            s_.pos += world;
            break;
        }
        const auto& m = col_.markup[size_t(d.markup)];
        s_.ledge = d.markup, s_.ledgeSeg = std::clamp(d.seg, 0, int(m.points.size()) - 2), s_.ledgeSide = d.side;
        // the grip's measure along the segment: x/y as the ledges have it, 3-D on a vertical one (pillars: their height)
        const auto gripLen = [&](int seg) {
            const float h = segLen(m, seg);
            return h > 1e-3f ? h : glm::length(m.points[size_t(seg) + 1] - m.points[size_t(seg)]);
        };
        s_.ledgeT = std::clamp(d.t, 0.0f, gripLen(s_.ledgeSeg));
        if (!d.snap) {
            if (d.pin) {
                // 0x708830 Chart_AttachUpdate_Hold flag +0x47 (0x708210 HangGrip_ProjectRootMotion): the root motion's part along the markup moves the grip (to the
                // segment end, then the next); flag +0x46 (0x6FDC90 PlayerAttach_PinRootToGrip): the root is the point at the grip minus her
                // rotation x the offset +0xCE0 gripRootOffset. Nothing else of the root motion moves her (l2_hubhall beam 759 S935:
                // y stays on the line in Wine h759) [O].
                if (d.pinFollow) {
                    if (segLen(m, s_.ledgeSeg) > 1e-3f)
                        moveAlong(m, s_.ledgeSeg, s_.ledgeT, glm::dot(xy(world), segDir(m, s_.ledgeSeg)));
                    else { // a vertical segment (pillar): moveAlong's x/y measure is 0 there and clamped the grip to the top
                        const vec3 e = m.points[size_t(s_.ledgeSeg) + 1] - m.points[size_t(s_.ledgeSeg)];
                        const float el = glm::length(e);
                        if (el > 1e-4f) s_.ledgeT = std::clamp(s_.ledgeT + glm::dot(world, e / el), 0.0f, el);
                    }
                }
                // flag +0x41 / +0x40 (property 425): her yaw onto / toward the markup's heading (0x701FA0 Player_TurnTowardYawClamped)
                if (d.pinYaw)
                    s_.yaw = d.pinTurn < 0 ? wrapAngle(*d.pinYaw) : approachAngle(s_.yaw, *d.pinYaw, d.pinTurn * dt * 30.0f);
                const float len = gripLen(s_.ledgeSeg);
                const vec3 a = m.points[size_t(s_.ledgeSeg)], b = m.points[size_t(s_.ledgeSeg) + 1];
                const vec3 q = glm::mix(a, b, len > 1e-4f ? s_.ledgeT / len : 0.0f);
                const vec3 p = q - rotYaw(s_.yaw, d.pinOffset);
                s_.vel = (p - s_.pos) / std::max(dt, 1e-6f);
                s_.pos = p;
                break;
            }
            // a take-off or the pull up: the clip carries her off the hang pose, no collision (as ClimbUp)
            s_.pos += world;
            break;
        }
        // hands on the markup: in the shimmy (d.slide) the root motion's part along it moves the grip; otherwise the
        // grip stays (tru.exe +0xC98) and the rest of the clip's motion is the hang pose
        if (d.slide) moveAlong(m, s_.ledgeSeg, s_.ledgeT, glm::dot(xy(world), segDir(m, s_.ledgeSeg)));
        else if (d.follow)
            // 0x708830 Chart_AttachUpdate_Hold -> 0x708210 HangGrip_ProjectRootMotion [O]: the root's displacement this frame (instance +0x20 position - +0xC0 oldPosition, the clip having
            // placed its root off the projected hang root) along the markup moves the grip; past the room to the end
            // (no next segment, 0x6FE790 Markup_NextSegmentIndex) it clamps there. Wine l3_chapel S447: (79.7, -303, 41.7) a frame, grip
            // 0.898 -> 0.9999 on the first frame. Ours: the clip's root translation at its time in her frame [I].
            if (const anim::Clip* c = anims_.find(s_.clip)) {
                vec3 r = rootTranslation(*c, s_.clipTime, s_.loop);
                if (s_.mirror) r.x = -r.x;
                moveAlong(m, s_.ledgeSeg, s_.ledgeT, glm::dot(xy(rotYaw(s_.yaw, r)), segDir(m, s_.ledgeSeg)));
            }
        placeOnLedge();
        s_.vel = vec3(0);
        break;
    }
    case DriveStep::Motion::Blend: {
        const float f = std::clamp(d.blend, 0.0f, 1.0f);
        s_.pos = glm::mix(d.blendFrom, d.blendTo, f);
        s_.yaw = wrapAngle(d.yawFrom + wrapAngle(d.yawTo - d.yawFrom) * f);
        s_.vel = vec3(0);
        if (d.markup >= 0 && size_t(d.markup) < col_.markup.size())
            s_.ledge = d.markup, s_.ledgeSeg = d.seg, s_.ledgeT = d.t, s_.ledgeSide = d.side;
        break;
    }
    }
    // The water entry hands her to the swim controller (the chart's swim states are its boundary): from the air once
    // her root passes the volume's top, on foot past swimDepth (enterWater, tru.exe 0x5D77E0 Water_ClassifyInstanceDepth's depth class [O]); the
    // next drive tick sees SwimSplash / SwimTread and parks the chart (self-test ch20_yggdrasil_hall_eitr_pit fell
    // through the eitr without entering it).
    if (d.motion == DriveStep::Motion::Air || d.motion == DriveStep::Motion::Ground || d.motion == DriveStep::Motion::Slide) enterWater();
}

} // namespace ou::game
