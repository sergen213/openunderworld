// Free climbing on climbable rock (lara.drm DICE_* clips): attach from the ground or the air, move hold to hold with
// the stick, jump to far holds, leap up to a ledge, step off at the foot, jump off or drop. Rock is climbable only where
// the level places free-climb holds (markup types 16-20, docs/GAMEPLAY.md "Free climbing"). Lara's root sits at a hold;
// each move plays DICE_<from>_to_<to>_<dir>, whose root motion is the step to the next hold, ending in the new stance's
// idle; a jump launches, flies to a catch point below the hold and air-attaches onto it.
#include "game/Game.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <map>
#include <unordered_map>

namespace ou::game {

uint8_t holdStance(uint8_t markupType) { return uint8_t(markupType - 16); }

namespace {
vec2 xy(vec3 v) { return {v.x, v.y}; }
float yawOf(vec2 d) { return std::atan2(d.y, d.x); }
constexpr float kReach = 90.0f;        // attach probe past the capsule radius [I]
constexpr float kAttachError = 300.0f; // hold anchor within this of where the attach clip ends [I]

// Which hold a move or jump goes to: lara.drm's markup-detection queries [O] (object data +0xDE4 queryProfiles count, +0xDE8 queryProfileCount table of
// (id, record), tru.exe 0x6F1950 Player_GetQueryProfile; fields as 0x771830 JumpQuery_BuildArc reads them, per 30 Hz frame). A query launches a point and takes
// the first markup box it enters between frame +0x20 frameStart and +0xA4 frameEnd (0x70F300 JumpQuery_TestArcMarkup / 0x70EC60 JumpQuery_CheckLedgeHit; 0x710100 JumpQuery_KeepFirstAccepted keeps the first accepted):
// - DICE moves q73 sideways (+0xA0 start 5: the stick), q80 / q81 up / down: 15.80 units a frame sideways or 19.28 vertically
//   (+0x08..+0x10) from the chest (bone 16, +0xC8), no gravity (flag 0x400: -0.001), frames 1..10, within 90 degrees of
//   the stick (+0x24 coneAngle, 0x6FC530 JumpQuery_CheckDirectionCone).
// - DICE jumps q28 / q29 sideways (+0xA0 17 / 15: along the attached hold), q31 up (16): 63.21 sideways + 34.77 up /
//   74.12 up a frame from the root under gravity 5.72443 / frame^2, frames 1..40 (+0xA4 lastFrame -1: object +0xBDE), sideways
//   only to holds more than 410 away horizontally (+0x28 minHorizDistance, 0x6EC360 JumpQuery_CheckHorizontalReach) within 120 degrees (+0x24). Their start offsets
//   (+0x58 startOffsetDown: -316.06 / -158.03 down, +0x5C startOffsetOut: 63.21 out) equal their offsets for target type 1 (+0x8C targetTypeOffset).
// The player state chart (lara.drm objdata +0x12508 playerStateChart) pairs them per stick quadrant: up q80 / q31, down q81 / q30, left
// q82 / q28, right q83 / q29 (states S575..S578; seen live in tru.exe at player+0xB00 / +0xC90); the jump button runs
// the quadrant's jump query (neutral or down: q30) and jumps even without a target (S601..S605).
// Ours [I]: sweepHit() approximates the 3D sweep in 2D (docs/GAMEPLAY.md "Free climbing").
constexpr float kJumpSide = 63.21f, kJumpSideUp = 34.77f, kJumpUp = 74.12f;              // q28 / q29 / q31
constexpr float kJumpGravity = 5.72443f, kJumpFrames = 40.0f, kJumpSideMin = 410.0f;     // q28 / q29 +0x28
constexpr float kJumpOut = 63.21f;                                                      // +0x5C / +0x8C
constexpr float kJumpBack = 50.57f;                                                     // q30 out from the rock
constexpr float kJumpSideCone = 0.5f;                                                   // cos 120 degrees
// +0x6C boxMargin: 25 (jumps; the move search's hold boxes are profile 27's, Player::ledgeOnArcIn); taken as the swept point's radius [I: no reader of it traced].
constexpr float kJumpRadius = 25.0f;

// Hand stance per hold markup type 16..20 [I]: each hold is a triangle whose points 1 and 2 sit, relative to point 0,
// (right, up) = 16: (-67, 144) (69, 174) both hands high; 17: (-75, 174) (41, 16) left high; 18: (-134, 143) (136, 16)
// left high, wide; 19: (-72, 14) (70, 143) right high; 20: (-96, 20) (125, 169) right high, wide (means over all 336
// holds in 8 units, 2026-10-29) -> DICE stances B, L, LW, R, RW. Checked against the idle poses (GameReal.ClimbPoseDiceHoldStances): with the hold's
// outward side taken from the rock, the left hand lands on point 1 and the right on point 2, about 25 units off, in every one of these stances.
constexpr std::array<std::string_view, 5> kStance = {"b", "l", "lw", "r", "rw"};
// The 12 direction suffixes lara.drm's DICE_<from>_to_<to>_<dir> clips use (clockwise from up in 30-degree steps).
constexpr std::array<std::string_view, 12> kDir = {"up",    "upr",   "updiagr", "right", "downdiagr", "downr",
                                                   "down",  "downl", "downdiagl", "left", "updiagl",  "upl"};

// Exact DICE clip name (kLaraClipNames spells them as lara.drm does) for a lower-case key, or "" if lara.drm has none.
std::string_view dice(const std::string& key) {
    static const std::map<std::string, std::string_view> table = [] {
        std::map<std::string, std::string_view> t;
        for (const auto n : kLaraClipNames) {
            std::string k(n);
            for (char& c : k) c = char(std::tolower(static_cast<unsigned char>(c)));
            if (k.starts_with("dice_")) t.emplace(std::move(k), n);
        }
        return t;
    }();
    const auto it = table.find(key);
    return it == table.end() ? std::string_view{} : it->second;
}
std::string_view stanceClip(uint8_t stance, std::string_view what) {
    if (what == "air_attach") what = stance == 0 ? "air_attach_m" : "air_attach_mid";
    return dice("dice_" + std::string(kStance[stance]) + "_" + std::string(what));
}
// Bad attach (caught falling too fast): the stance's air_attach_bad start (hands slip ~115 down the hold), its loop,
// then its end back to the idle pose (lara.drm DICE_<B/LW/R/Rw>_air_attach_bad_start / _loop / _end; L has
// DICE_L_air_attach_bad, ending in the low pose, and DICE_L_air_attach_bad_recovery). "" = none.
std::string_view badClip(uint8_t stance, std::string_view part) {
    if (stance == 1) return part == "start" ? dice("dice_l_air_attach_bad") : part == "end" ? dice("dice_l_air_attach_bad_recovery") : "";
    return stanceClip(stance, "air_attach_bad_" + std::string(part));
}

// Free-climb holds [O]: markup types 16-20 (MUD 0x8000 + one of 0x4000..0x400), 3-point triangles 20-35 units off the
// rock. tru.exe disables 0x8000 markup unless it has exactly 3 points (0x5D6F00 Markup_DisableBadPointCount) and puts Lara's root at point 0
// - 158.025 z on one (0x707C60 FreeClimb_RootFromHold). The holds sit on a 158-unit grid and every DICE_<from>_to_<to>_<dir> clip's root
// motion is one grid step (Up = (0, 157), Left = (159, -29) in Lara's frame, wide stances 236 sideways): Lara moves
// from hold to hold, the transition clip's root motion carrying her, not along the rock at a fixed speed.
bool isHold(const collision::Markup& m) { return m.type >= 16 && m.type <= 20 && m.points.size() == 3; }
vec3 holdAnchor(const collision::Markup& m) { return m.points[0] - vec3(0, 0, 158.025f); }
// The rock's outward normal at a hold: its triangle lies parallel to the rock; oriented toward `ref`.
vec3 holdNormal(const collision::Markup& m, vec3 ref) {
    vec3 c = glm::cross(m.points[2] - m.points[0], m.points[1] - m.points[0]);
    c.z = 0;
    if (glm::dot(c, c) < 1e-6f) return ref;
    c = glm::normalize(c);
    return glm::dot(c, ref) < 0 ? -c : c;
}
// Model-space vector -> world for heading `yaw` (model -Y = forward; as Player.cpp's rotYaw) and back.
vec3 rotYaw(float yaw, vec3 m) {
    const float c = std::cos(yaw + 1.57079633f), s = std::sin(yaw + 1.57079633f);
    return {c * m.x - s * m.y, s * m.x + c * m.y, m.z};
}
vec3 unrotYaw(float yaw, vec3 w) {
    const float c = std::cos(yaw + 1.57079633f), s = std::sin(yaw + 1.57079633f);
    return {c * w.x + s * w.y, -s * w.x + c * w.y, w.z};
}
float lerpYaw(float a, float b, float t) { return a + std::remainder(b - a, 6.28318531f) * t; }
vec3 rootAt(const anim::Clip& c, double t) { return rootTranslation(c, t, false) - rootTranslation(c, 0, false); }

// First frame in [tMin, tMax] at which Lara's root, launched from her hold's anchor `here` with `v` a frame (right, up)
// falling `g` a frame^2, is in hold m's box: around its anchor, half its points' extent in its own plane plus `radius`.
// -1 if she is in it before tMin or never gets there. [I] tru.exe sweeps its start point
// (chest / root + offsets) in 3D against the markup boxes; here the start and target offsets are taken to cancel.
float sweepHit(const collision::Markup& m, vec3 here, vec3 right, vec2 v, float g, float tMin, float tMax, float radius) {
    const vec3 own = glm::normalize(glm::cross(-holdNormal(m, glm::cross(right, vec3(0, 0, 1))), vec3(0, 0, 1)));
    vec2 lo(1e9f), hi(-1e9f);
    for (const vec3& p : m.points) {
        const vec2 q(glm::dot(p, own), p.z);
        lo = glm::min(lo, q), hi = glm::max(hi, q);
    }
    const vec3 d = holdAnchor(m) - here;
    const vec2 c(glm::dot(d, right), d.z), h = (hi - lo) * 0.5f + radius;
    for (float t = 0; t <= tMax; t += 0.25f) {
        const vec2 p = v * t - vec2(0, 0.5f * g * t * t) - c;
        if (std::abs(p.x) <= h.x && std::abs(p.y) <= h.y) return t >= tMin ? t : -1.0f;
    }
    return -1.0f;
}
} // namespace

// Attach to the free-climb holds on a wall ahead of Lara (chest-height probe, facing it, nearly vertical): the hold
// where the stance's attach clip would put her (ground: its root motion from her feet; air: where she is), which that
// clip then carries her to.
bool Player::tryClimb(bool fromAir) {
    if (s_.regrabCooldown > 0) return false;
    // Up to twice a ledge grab's fall speed she still catches, as a ledge [I]; a bad attach by the height she came down
    // (Player::badAttach: tru.exe 0x74FDF0 Player_CheckBadAttach runs on every markup attach [O]).
    if (fromAir && s_.vel.z < 2 * t_.grabMinVz) return false;
    if (fromAir) { // a ledge in grab range wins: do not preempt the arc onto it
        const vec3 hand = s_.pos + toWorld(anims_.hangHandOffset);
        for (const auto& m : col_.markup) {
            if (m.type != 1) continue;
            for (size_t si = 0; si + 1 < m.points.size(); ++si) {
                const vec3 p0 = m.points[si], p1 = m.points[si + 1];
                const vec2 seg = xy(p1 - p0);
                const float len2 = glm::dot(seg, seg);
                if (len2 < 1e-4f) continue;
                const float u = std::clamp(glm::dot(xy(hand - p0), seg) / len2, 0.0f, 1.0f);
                const vec3 q = glm::mix(p0, p1, u);
                // only a ledge tryGrab can still take on this fall: still below her hands' height, in its reach and
                // in front of her (Wine cc_dice_attach: a DICE hold beside ledge 45 attaches from 165 out)
                const vec2 dir = seg / std::sqrt(len2), n0(-dir.y, dir.x);
                const vec2 out = glm::dot(xy(s_.pos - q), n0) < 0 ? -n0 : n0;
                if (hand.z >= q.z - t_.grabWindow && hand.z - q.z < 600.0f && glm::dot(xy(hand - q), -out) >= -t_.grabReach &&
                    std::abs(glm::dot(xy(hand - q), dir)) <= t_.grabReach && glm::dot(xy(forward()), -out) >= 0.5f)
                    return false;
            }
        }
    }
    const vec3 fwd = forward();
    const auto h = col_.raycast(s_.pos + vec3(0, 0, 300), fwd, t_.wallOffset + kReach);
    if (!h || h->dynamic >= 0) return false;
    if (std::abs(h->normal.z) > 0.35f || glm::dot(fwd, -h->normal) < 0.6f) return false;
    int32_t best = -1;
    float bestErr = kAttachError;
    for (size_t i = 0; i < col_.markup.size(); ++i) {
        const auto& m = col_.markup[i];
        if (!isHold(m) || glm::length(m.points[0] - h->point) > 700.0f) continue;
        const vec3 a = holdAnchor(m), n = holdNormal(m, h->normal);
        if (std::abs(glm::dot(a - h->point, h->normal)) > 120.0f || glm::dot(n, h->normal) < 0.5f) continue; // this wall
        const anim::Clip* c = anims_.find(stanceClip(holdStance(m.type), fromAir ? "air_attach" : "ground_attach"));
        if (!c) continue;
        const float err = glm::length(a - (s_.pos + rotYaw(yawOf(xy(-n)), rootAt(*c, c->durationSeconds()))));
        if (err < bestErr) best = int32_t(i), bestErr = err;
    }
    // The hold an air attach takes is the one lara.drm's profile 45 (the falling grab) meets from her pose, not the nearest by the
    // attach clip's root (tru.exe under Wine, l2_cliffclimb cc_dice_attach: hold 9, a stance R hold whose attach clip has no root motion,
    // over the nearer hold 5)
    if (fromAir && anims_.holdGrab) {
        const MarkupFound f = markupSearch(*anims_.holdGrab, false, s_.yaw, false);
        if (f.target.markup >= 0 && isHold(col_.markup[size_t(f.target.markup)])) best = f.target.markup;
    }
    if (best < 0) return false;
    const auto& m = col_.markup[size_t(best)];
    const bool bad = fromAir && badAttach(holdAnchor(m).z);
    s_.climbHold = best;
    s_.climbStance = holdStance(m.type);
    s_.climbNormal = holdNormal(m, h->normal);
    s_.vel = vec3(0);
    s_.ledge = -1;
    s_.state = State::Climb;
    s_.climbWarp = true;
    s_.climbFrom = s_.pos, s_.climbTo = holdAnchor(m);
    s_.climbYawFrom = s_.yaw, s_.climbYawTo = yawOf(xy(-s_.climbNormal));
    play(bad ? badClip(s_.climbStance, "start") : stanceClip(s_.climbStance, fromAir ? "air_attach" : "ground_attach"), false);
    s_.savingGrab = bad ? t_.savingGrabSeconds : 0.0f;
    return true;
}

// The wall may continue above an unbraced lip. Up alone runs q84 in S434,
// not the q10 jump. In l2_puzzleroom the PC stays on 715 in S520 for
// 47 ticks before T702 switches the attachment to hold 740. The reverse
// path from a hold uses S587 / q81 and enters the settle on the new lip.
bool Player::hangHold(float up, bool jumpPressed, float dt) {
    const bool settling = s_.clip == "ledgeb_reach_settle_up" || s_.clip == "ledgeu_reach_settle_down" ||
                          s_.clip == "ledgeb_reach_settle_down";
    if (settling) {
        // R1055 can settle into the back lean on held Down after 12 chart
        // frames (743 -> 706, Wine tick 39 S536 -> tick 63 S436).
        if (clipDone() || (anims_.settleReleased(s_.clip, s_.clipTime) && (jumpPressed || std::abs(up) > 0.5f))) {
            placeOnLedge();
            play(hangClip("ledgeb_idle"), true);
            return false;
        }
        advanceClip(dt);
        const auto [to, yaw] = attachPose(s_.ledge, s_.ledgeSeg, s_.ledgeT, s_.ledgeSide);
        const float blend = clipBlend({}, s_.clip).blendSeconds;
        const float f = blend > 0 ? std::clamp(float(s_.clipTime - s_.clipStart) / blend, 0.f, 1.f) : 1.f;
        s_.pos = glm::mix(s_.climbFrom, to, f);
        s_.yaw = lerpYaw(s_.climbYawFrom, yaw, f);
        return true;
    }
    const bool reaching = s_.clip == "ledgeu_reach_up" || s_.clip == "ledgeb_reach_up";
    if (reaching && !clipDone()) {
        advanceClip(dt);
        return true;
    }
    if (!reaching && (jumpPressed || up <= 0.5f || s_.state != State::Hang ||
                      (!clipDone() && (s_.clip.contains("attach") || s_.clip.contains("reach"))))) return false;
    const auto* p = anims_.traversalQuery(84);
    if (!p) return false;
    const auto hit = markupSearch(*p, false, s_.yaw, true);
    const int i = hit.target.markup;
    if (!hit.known || i < 0 || !isHold(col_.markup[size_t(i)])) {
        if (reaching) play(hangClip("ledgeb_idle"), true);
        return false;
    }
    const auto& hold = col_.markup[size_t(i)];
    const auto reach = hangFree() ? "ledgeu_reach_up" : "ledgeb_reach_up";
    const auto settle = stanceClip(holdStance(hold.type), "settle_up");
    if (!anims_.find(reach) || !anims_.find(settle)) return false;
    if (!reaching) {
        play(reach, false);
        advanceClip(dt);
        return true;
    }
    return settleOnHold(i, 0);
}

bool Player::settleOnHold(int i, int side) {
    const auto& hold = col_.markup[size_t(i)];
    if (!isHold(hold)) return false;
    const auto settle = stanceClip(holdStance(hold.type), side == 0 ? "settle_up" : side > 0 ? "settle_right" : "settle_left");
    if (!anims_.find(settle)) return false;
    s_.climbNormal = holdNormal(hold, -forward());
    s_.climbHold = i, s_.climbStance = holdStance(hold.type);
    s_.climbFrom = s_.pos, s_.climbTo = holdAnchor(hold);
    s_.climbYawFrom = s_.yaw, s_.climbYawTo = yawOf(xy(-s_.climbNormal));
    s_.climbWarp = true;
    s_.ledge = -1;
    s_.state = State::Climb;
    s_.vel = vec3(0);
    s_.flight = 0;
    play(settle, false);
    return true;
}

// The jump up from a ledge hang onto a free-climb hold (l1_ship_sinking_hall: from the grating's edge, ledge 250, to
// the valve wheels; both escape shafts need it). The hang's up-jump query q10 lifts the attach point
// 75.85^2 / (2 x 5.72443) = 502.5 over the ledge [O lara.drm]; a hold on her wall counts as met when its root point
// (point 0 - 158.025, where tru.exe 0x707C60 FreeClimb_RootFromHold places her [O]) lies within that rise and within one hold-grid step
// (158.025) aside [I: how tru.exe tests hold boxes against q10 is not decoded; the ship's lowest wheel 227 has its
// root point 491 over the grating's edge, 11 under the apex]. The jump-up clip carries her onto the hold (warpStep)
// [I: the clip tru.exe plays for this move is not decoded].
bool Player::hangJumpToHold() {
    if (s_.ledge < 0 || size_t(s_.ledge) >= col_.markup.size() || col_.markup[size_t(s_.ledge)].points.size() < 2) return false;
    const auto& ledge = col_.markup[size_t(s_.ledge)];
    // the ledge point she hangs from: the nearest of her segment to her root
    const size_t si = std::min(size_t(std::max(s_.ledgeSeg, 0)), ledge.points.size() - 2);
    const vec3 p0 = ledge.points[si], p1 = ledge.points[si + 1];
    const float len2 = glm::dot(xy(p1 - p0), xy(p1 - p0));
    const vec3 at = glm::mix(p0, p1, len2 > 1e-4f ? std::clamp(glm::dot(xy(s_.pos - p0), xy(p1 - p0)) / len2, 0.0f, 1.0f) : 0.0f);
    const vec3 f = forward(), r(std::sin(s_.yaw), -std::cos(s_.yaw), 0);
    constexpr float kApex = 75.85f * 75.85f / (2.0f * 5.72443f), kAside = 158.025f, kDepth = 120.0f;
    int32_t best = -1;
    float bestDist = 1e9f;
    for (size_t i = 0; i < col_.markup.size(); ++i) {
        const auto& m = col_.markup[i];
        if (!isHold(m)) continue;
        const vec3 d = holdAnchor(m) - at;
        if (d.z <= 0 || d.z > kApex || std::abs(glm::dot(d, r)) > kAside || std::abs(glm::dot(d, f)) > kDepth) continue;
        if (glm::dot(holdNormal(m, -f), -f) < 0.5f) continue; // a hold of the wall she faces
        if (const float dist = glm::length(d); dist < bestDist) best = int32_t(i), bestDist = dist;
    }
    if (best < 0) return false;
    const auto& m = col_.markup[size_t(best)];
    s_.climbHold = best;
    s_.climbStance = holdStance(m.type);
    s_.climbNormal = holdNormal(m, -f);
    s_.vel = vec3(0);
    s_.ledge = -1;
    s_.state = State::Climb;
    s_.climbWarp = true;
    s_.climbFrom = s_.pos, s_.climbTo = holdAnchor(m);
    s_.climbYawFrom = s_.yaw, s_.climbYawTo = yawOf(xy(-s_.climbNormal));
    play("ledgeb_jump_up", false);
    return true;
}

// The playing clip carries Lara from climbFrom to climbTo: its root motion, in the frame she started in (heading
// climbYawFrom), scaled per axis to the actual offset (the residual eased in where the clip has no such motion); the
// heading turns to climbYawTo with it (corners). True once the clip is done (she is at climbTo).
bool Player::warpStep(float dt) {
    const anim::Clip* c = anims_.find(s_.clip);
    const bool shelfPull = s_.clip.starts_with("Wall_Hug_Ledge_");
    if (shelfPull) advanceRoot(dt); // use the clip's signed turn, not the shortest path between opposite headings
    else advanceClip(dt);
    const double dur = c ? c->durationSeconds() : 0;
    // A DICE hold-to-hold move (S592) ends where its root motion ends, not at the clip's end: tru.exe under Wine (l1_ship_sinking_hall, Up held from hold 11) starts the next hop 1 tick after the
    // root reaches hold 12 (z 9562.00 at tick 152, 9562.58 at 154) and 52 ticks later is on hold 25, where the clip's settling tail (8 ticks, no root motion) used to stand her still at every hold
    // [O-runtime]. The turn and the residual finish by then too. The diagonal clips (6 -> 26) have root motion to their last frame here, while Wine leaves S592 8 ticks earlier and snaps the last
    // 21 units in one tick (z 10529.00 at 154, 10550.38 at 155): not ported, ending every hop 4 frames early fits all three measured hops but pops the chest 48 units on the cliff's chain [I].
    double eff = dur;
    if (shelfPull) { // S1250 T2046: event 0x14 frees her before the balancing tail ends.
        if (auto end = anims_.criticalEndFrames.find(s_.clip); end != anims_.criticalEndFrames.end()) eff = end->second / 30.0;
    }
    if (c && s_.clip.starts_with("DICE_") && s_.clip.find("_to_") != std::string::npos) {
        static thread_local std::unordered_map<const anim::Clip*, double> settle;
        auto [it, fresh] = settle.try_emplace(c, dur);
        if (fresh)
            for (double t = dur; t > 0; t -= 1.0 / 60.0) {
                const vec3 d = rootAt(*c, t) - rootAt(*c, dur);
                if (std::abs(d.x) > 0.5f || std::abs(d.y) > 0.5f || std::abs(d.z) > 0.5f) break;
                it->second = t;
            }
        eff = it->second;
    }
    const float u = eff > 0 ? float(std::clamp(s_.clipTime / eff, 0.0, 1.0)) : 1.0f, ease = u * u * (3 - 2 * u);
    const vec3 want = unrotYaw(s_.climbYawFrom, s_.climbTo - s_.climbFrom);
    vec3 end = c ? rootAt(*c, dur) : vec3(0), now = c ? rootAt(*c, std::min<double>(s_.clipTime, eff)) : vec3(0);
    if (s_.mirror) end.x = -end.x, now.x = -now.x; // a mirrored request's root x negated (tru.exe 0x441FB0 AnimLayer_StartClip, rootDelta)
    vec3 p;
    for (int a = 0; a < 3; ++a) {
        const float r = std::abs(end[a]) > 20.0f ? want[a] / end[a] : 0.0f;
        p[a] = r > 0.33f && r < 3.0f ? now[a] * r : now[a] + (want[a] - end[a]) * ease;
    }
    s_.pos = s_.climbFrom + rotYaw(s_.climbYawFrom, p);
    if (!shelfPull) s_.yaw = lerpYaw(s_.climbYawFrom, s_.climbYawTo, ease);
    if (!(clipDone() || s_.clipTime >= eff)) return false;
    s_.pos = s_.climbTo, s_.yaw = s_.climbYawTo;
    return true;
}

// Use the first accepted hit's time (0x710100) for a jump to rock, whether
// the take-off clip starts on a grip or a ledge.
void Player::beginHoldFlight(int32_t target, float frames, vec3 outward) {
    const auto& m = col_.markup[size_t(target)];
    s_.climbFrom = s_.pos, s_.climbTo = holdAnchor(m);
    s_.climbYawFrom = s_.yaw;
    s_.climbNormal = holdNormal(m, outward);
    s_.climbYawTo = yawOf(xy(-s_.climbNormal));
    s_.vel = vec3(0);
    s_.flight = frames / 30.0f;
    s_.climbHold = target;
    s_.climbStance = holdStance(m.type);
    s_.climbWarp = false;
    s_.ledge = -1;
    s_.state = State::Climb;
}

void Player::climb(vec2 stick, bool jumpPressed, bool dropPressed, float dt) {
    if (s_.climbHold < 0 || size_t(s_.climbHold) >= col_.markup.size()) { startFall(s_.vel); return; }
    static constexpr std::array<std::string_view, 4> kSide = {"up", "right", "down", "left"};
    // Where a jump catches the hold: DICE_attach_M's root motion before it (168 out, 161 down; tru.exe under Wine,
    // l2_cliffclimb 16 -> 1: caught 167 out, 163 down, then carried in over 0.8 s).
    const auto attachRoot = [&] {
        const anim::Clip* a = anims_.find("DICE_attach_M");
        return a ? rootAt(*a, a->durationSeconds()) : vec3(0);
    };
    // S575..578 test for a nearby ledge or ladder independently of the leap on Jump.
    // In the PC run, held Right from 739 reaches the edge of the handholds
    // in S577 and stays there. A q29 leap instead lands badly on 706.
    const auto reachTarget = [&](size_t direction) -> JumpTarget {
        constexpr std::array<int, 4> queries = {80, 83, 81, 82};
        const auto* p = anims_.traversalQuery(queries[direction]);
        if (!p) return {};
        const auto& m = col_.markup[size_t(s_.climbHold)];
        if (!isHold(m)) return {};
        // q80 / 81 start at the higher / lower hand. q82 / 83 use points 1 / 2.
        const SearchAttach at{s_.climbHold, 1, holdAnchor(m)};
        const auto hit = markupSearch(*p, false, s_.yaw, true, {}, -1, {}, at);
        const auto& j = hit.target;
        if (!hit.known || j.markup < 0) return {};
        const auto type = col_.markup[size_t(j.markup)].type;
        if (type == 1 || (type == 9 && (direction == 1 || direction == 3))) return j;
        return {};
    };
    // T824 allows a jump during the reach. Without it S586 transfers via
    // S614 to S538 as the reach finishes (cc_dice_up_hold, ticks 100..122).
    static constexpr std::array<std::string_view, 4> kReach = {"reach_up", "reach_right", "reach_down", "reach_left"};
    size_t reaching = 0;
    if (s_.climbWarp)
        while (reaching < kReach.size() && s_.clip != stanceClip(s_.climbStance, kReach[reaching])) ++reaching;
    if (s_.climbWarp && reaching < kReach.size() && reaching != 2 && jumpPressed) s_.climbWarp = false;
    if (s_.climbWarp && reaching < kReach.size()) {
        advanceClip(dt);
        if (!clipDone()) return;
        s_.climbWarp = false;
        const bool reachingUp = reaching == 0, sideways = reaching == 1 || reaching == 3;
        const auto j = reachTarget(reaching);
        if (j.markup < 0 || (sideways && col_.markup[size_t(j.markup)].type != 9)) {
            play(stanceClip(s_.climbStance, "idle"), true);
            return;
        }
        if (sideways) {
            // S584/585 -> S614, T869 (class 611) -> S1068 -> S1072/1071. Align the settle
            // to the hand's contact on the rail (0x74DCD0), not the rung nearest her feet.
            const auto& m = col_.markup[size_t(j.markup)];
            const vec3 grip = m.points[0] + glm::normalize(m.points[1] - m.points[0]) * j.t;
            const auto settle = reaching == 1 ? "ladder_settle_right" : "ladder_settle_left";
            const auto pose = familyPose(j.markup, grip, s_.yaw, settle, s_.pos);
            s_.climbFrom = s_.pos, s_.climbYawFrom = s_.yaw;
            s_.climbTo = pose->first, s_.climbYawTo = pose->second;
            s_.climbNormal = ladderOut(m);
            s_.ledge = j.markup, s_.ledgeSeg = j.seg, s_.ledgeT = j.t, s_.ledgeSide = j.side;
            s_.climbHold = -1;
            s_.state = State::Ladder;
            s_.vel = vec3(0);
            play(settle, false);
            return;
        }
        s_.climbFrom = s_.pos, s_.climbYawFrom = s_.yaw;
        s_.ledge = j.markup, s_.ledgeSeg = j.seg, s_.ledgeSide = j.side, s_.ledgeT = j.t;
        s_.climbHold = -1;
        s_.state = State::Hang;
        s_.vel = vec3(0);
        s_.polePara = false;
        if (reachingUp) {
            play("ledgeb_reach_settle_up", false);
            hangHold(0, false, dt);
        } else play(hangFree() ? "ledgeu_reach_settle_down" : "ledgeb_reach_settle_down", false);
        return;
    }
    if (s_.climbWarp && s_.clip == stanceClip(s_.climbStance, "settle_up")) {
        // PC R515 follows the ten-tick blend into the L hold, then T805
        // permits another move at frame 15. Each stance supplies its own
        // blend length and release event (0x14).
        advanceClip(dt);
        const float blend = clipBlend({}, s_.clip).blendSeconds;
        const float f = blend > 0 ? std::clamp(float(s_.clipTime - s_.clipStart) / blend, 0.f, 1.f) : 1.f;
        s_.pos = glm::mix(s_.climbFrom, s_.climbTo, f);
        s_.yaw = lerpYaw(s_.climbYawFrom, s_.climbYawTo, f);
        if (!clipDone() && (!anims_.settleReleased(s_.clip, s_.clipTime) ||
                            (glm::length(stick) <= 0.3f && !jumpPressed && !dropPressed))) return;
        s_.climbWarp = false;
        play(stanceClip(s_.climbStance, "idle"), true);
    }
    if (s_.flight > 0) { // a DICE jump: the launch clip, the flight to the catch point, then the air attach onto the hold
        advanceClip(dt);
        const anim::Clip* c = anims_.find(s_.clip);
        if (s_.vel == vec3(0) && c && !clipDone()) { // the launch clip carries her off the rock with its root motion
            vec3 root = rootAt(*c, s_.clipTime);
            if (s_.mirror) root.x = -root.x; // q7 mirrors ledgeb_jump_right
            s_.pos = s_.climbFrom + rotYaw(s_.climbYawFrom, root);
            s_.flight = std::max(s_.flight - dt, 1.0f / 30.0f);
            return;
        }
        const vec3 catchAt = s_.climbTo - rotYaw(s_.climbYawTo, attachRoot());
        if (s_.vel == vec3(0)) { // launched: the rest of the query's flight time to the catch point
            const float time = s_.flight;
            s_.vel = (catchAt - s_.pos) / time + vec3(0, 0, 0.5f * t_.gravity * time);
        }
        const float step = std::min(dt, s_.flight);
        s_.pos += s_.vel * step + vec3(0, 0, -0.5f * t_.gravity * step * step);
        s_.vel.z -= t_.gravity * step;
        s_.flight -= step;
        const vec3 span = catchAt - s_.climbFrom;
        const float u = glm::dot(span, span) > 1 ? std::clamp(glm::dot(s_.pos - s_.climbFrom, span) / glm::dot(span, span), 0.0f, 1.0f) : 1.0f;
        s_.yaw = lerpYaw(s_.climbYawFrom, s_.climbYawTo, u);
        if (s_.flight > 0) return;
        s_.pos = catchAt, s_.yaw = s_.climbYawTo, s_.vel = vec3(0), s_.flight = 0;
        s_.climbWarp = true; // the stance's air attach carries her the rest of the way, as an attach from a fall does
        s_.climbFrom = s_.pos, s_.climbYawFrom = s_.yaw;
        play(stanceClip(s_.climbStance, "air_attach"), false);
        return;
    }
    // Bad attach: the Interact press pulls her back up to the idle pose (the bad end clip, then the idle); else she
    // lets go when the saving-grab time (difficulty "TIME FOR SAVING GRABS") runs out, or on Crouch (the ledge's rule,
    // Player::tick State::Hang: tru.exe's saving-grab action is shared by the bad-attach states [O]). The time runs
    // from the catch, through the start clip.
    if (s_.savingGrab > 0) {
        s_.savingGrab = std::max(0.0f, s_.savingGrab - dt);
        if (s_.buttons.interact.buffered()) {
            s_.buttons.interact.take();
            s_.savingGrab = 0;
            s_.climbWarp = true;
            s_.climbFrom = s_.pos, s_.climbYawFrom = s_.yaw; // climbTo / climbYawTo: the hold, as the attach set them
            play(badClip(s_.climbStance, "end"), false);
            return;
        }
        if (s_.savingGrab <= 0 || dropPressed) {
            const vec3 out = s_.climbNormal;
            s_.savingGrab = 0;
            s_.climbHold = -1;
            s_.regrabCooldown = 0.4f;
            play(stanceClip(s_.climbStance, "drop"), false);
            startFall(out * 150.0f);
            return;
        }
        if (!s_.climbWarp) { advanceClip(dt); return; } // hanging low on the hold: nothing else to do
    }
    // Attach / transition / step-off clips carry her to their target (warpStep); the idle / reach / antic
    // clips have no root motion: she stays at her hold.
    bool arrived = false;
    if (s_.climbWarp) {
        if (!warpStep(dt)) return;
        s_.climbWarp = false;
        if (s_.clip.find("step_off") != std::string::npos) { // down off the rock onto the floor
            s_.climbHold = -1;
            s_.state = State::Idle;
            play("ng_idle", true);
            return;
        }
        arrived = s_.clip.find("_to_") != std::string::npos;
        if (s_.savingGrab > 0) { // a bad attach: hanging low on the hold (the loop, or the start's last frame)
            if (const auto loop = badClip(s_.climbStance, "loop"); !loop.empty()) play(loop, true);
            return;
        }
        if (!arrived) play(stanceClip(s_.climbStance, "idle"), true); // attached
    } else {
        advanceClip(dt);
    }

    const vec3 n = s_.climbNormal;
    const uint8_t stance = s_.climbStance;
    // `stick`: the raw stick (x right, y up the rock), whichever way the camera looks.
    const vec3 right = glm::normalize(glm::cross(-n, vec3(0, 0, 1)));
    const vec2 dir = stick;
    const bool held = glm::length(dir) > 0.3f;
    // The stick's direction class (cond 0x195 = the input controller's +0x24, 1 up / 2 down / 3 left / 4 right; 0x764270 PSCCF_StickDirClass): tru.exe's controller keeps the angle
    // atan2(x, y) of its stick (Wine vl6_stickdump: Up pi, Right pi / 2, Left 3 pi / 2, Down 0) and the class changes at the odd multiples of pi / 4, the
    // boundary itself belonging to the class ABOVE it: exactly diagonal keys gave Up + Right = Up, Up + Left = Left, Down + Left = Down, Down + Right = Right
    // (Wine vl_j_ur S578, vl_j_ul S576, cc20_dl S575, cc20_dr S577; the camera 4 degrees off her heading on l2_cliffclimb turned Up + Right into Right: ours has no
    // camera term [I]).
    const size_t verb = [&] {
        const float a = std::atan2(dir.x, -dir.y) + (dir.x < 0 ? 6.2831855f : 0.0f); // 0 down, pi / 2 right, pi up, 3 pi / 2 left
        const int k = int(std::floor((a + 0.7853982f + 1e-3f) / 1.5707964f)) & 3; // 0 down, 1 right, 2 up, 3 left
        return k == 2 ? size_t(0) : k == 1 ? size_t(1) : k == 0 ? size_t(2) : size_t(3);
    }();
    const vec3 here = holdAnchor(col_.markup[size_t(s_.climbHold)]);
    // The first hold on this rock [I: within 150 of its plane, facing the same way] the query's sweep enters, if
    // `accept` takes it.
    const auto firstHold = [&](vec2 v, float g, float tMin, float tMax, float radius, auto accept) {
        int32_t best = -1;
        float bestT = 1e9f;
        for (size_t i = 0; i < col_.markup.size(); ++i) {
            const auto& m = col_.markup[i];
            if (!isHold(m) || int32_t(i) == s_.climbHold) continue;
            const vec3 d = holdAnchor(m) - here;
            if (std::abs(glm::dot(d, n)) > 150.0f || glm::dot(holdNormal(m, n), n) < 0.5f || !accept(d)) continue;
            const float hit = sweepHit(m, here, right, v, g, tMin, tMax, radius);
            if (hit < 0) continue; // adding the distance tie-break to a miss admits holds over 10000 away
            const float t = hit + glm::length(d) * 1e-4f;
            if (t < bestT) best = int32_t(i), bestT = t;
        }
        return std::pair{best, bestT};
    };
    // The next hold that way: the chart's move target for a pushed stick (S568 -> S592 on c264 = 0x74C850 Player_DropDownTargetSearch [O: decomp]), 0x7296C0
    // Player_MarkupSearch on lara.drm profile 27 from her chest (bone 17, +126.4 out), its velocity the stick's (0x744310 Player_ComputeStickRelativeVelocity:
    // 50.57 a frame for 10 frames in her up / right frame, plus the hold's surface term: half its extent along the stick's side scaled by the clamped
    // cos / sin, per frame) and the class record's hold entries (types 16..20) picking which hold the arc meets [O-runtime: Wine cc_dice_right t100]. Which of
    // several accepted holds wins is Player::ledgeOnArc's [I]. The query is the original's, so up, down and sideways all use it (the old +-0.2 rad fan is gone).
    const auto stickHold = [&](vec2 sd) -> int32_t {
        const MarkupProfile& p = *anims_.holdMove;
        std::optional<vec3> lift;
        if (const anim::Clip* c = anims_.find(s_.clip)) {
            const auto b = anims_.boneAt(*c, s_.clipTime, p.bone), r = anims_.boneAt(*c, s_.clipTime, 0);
            if (b && r) {
                vec3 m = *b - *r;
                if (s_.mirror) m.x = -m.x;
                lift = toWorld(m);
            }
        }
        const collision::Markup& hm = col_.markup[size_t(s_.climbHold)];
        vec3 v = p.velocity.z * (sd.y * vec3(0, 0, 1) + sd.x * right);
        if (hm.points.size() == 3 && p.frames > 0) {
            const vec3 p0 = hm.points[0];
            const vec3 hn = glm::cross(hm.points[1] - p0, hm.points[2] - p0);
            if (glm::length(hn) > 1e-6f) {
                const vec3 nn = -glm::normalize(hn), u(-nn.y, nn.x, 0), w = glm::cross(nn, u);
                float uLo = 0, uHi = 0, wLo = 0, wHi = 0;
                for (const vec3& q : {hm.points[1], hm.points[2]}) {
                    vec3 r = q - p0;
                    r -= glm::dot(r, nn) * nn;
                    uLo = std::min(uLo, glm::dot(r, u)), uHi = std::max(uHi, glm::dot(r, u));
                    wLo = std::min(wLo, glm::dot(r, w)), wHi = std::max(wHi, glm::dot(r, w));
                }
                // a = the pad's angle (0 up, + left): cos a = sd.y, sin a = -sd.x
                const float fc = std::clamp(sd.y, -anims_.holdSideClamp.x, anims_.holdSideClamp.x) * 0.5f,
                            fs = -std::clamp(-sd.x, -anims_.holdSideClamp.y, anims_.holdSideClamp.y) * 0.5f;
                v += (fc * (wHi - wLo) * w + fs * (uHi - uLo) * u) / float(p.frames);
            }
        }
        const MarkupFound f = markupSearch(p, s_.mirror, s_.yaw, true, lift, -1, v,
                                           SearchAttach{s_.climbHold, 0, hm.points[0]});
        return f.target.markup >= 0 && f.target.markup != s_.climbHold && isHold(col_.markup[size_t(f.target.markup)]) ? f.target.markup : -1;
    };
    // DICE jump target that way (verb 0 up, 1 right, 3 left): q31 / q28 / q29, from the hold point (its first point,
    // 158.03 over her root `here` [I: 0x72AD10 Markup_GetBoxCentre's point on it]) 63.21 out (+0x5C) and 158.03 / 316.06 down (+0x58): q31
    // starts at her root's height, q28 / q29 158.03 under it; their ledge target type 3 arcs from 110.62 / 0 over the
    // hold point, type 1 from the start (+0x8C); q31 only coming down (+0x2C flags bit 0x80) [O]. Ledges as Player::ledgeOnArc
    // tests them by the class records: q28 / q29 0x2AA4C (from a hold its entry 3: the hit 410 (+0x28) or more from the
    // hold point, the capsule round the target type's arc, cone 120 degrees, wall side, no class table), q31 0x2AE2C
    // (entry 1: capsule, cone 180 degrees, wall side, depth; its attach list is not gated, so a hold does not keep it from
    // ledges) [O-data]. 0x710100 JumpQuery_KeepFirstAccepted keeps the first one met.
    struct Target { int32_t hold = -1; JumpTarget ledge; float frames = 0; bool any() const { return hold >= 0 || ledge.markup >= 0; } };
    const auto jumpTarget = [&](size_t way) {
        Target r;
        if (way == 2) return r;
        const float side = way == 1 ? 1.0f : way == 3 ? -1.0f : 0.0f;
        const vec2 v = way == 0 ? vec2(0, kJumpUp) : vec2(side * kJumpSide, kJumpSideUp);
        const vec3 start = here + n * kJumpOut;
        const auto sideways = [&](vec3 to) { // q28 / q29: beyond 410 horizontally, within 120 degrees
            const vec2 h = xy(to - start);
            return glm::length(h) > kJumpSideMin && glm::dot(glm::normalize(h), xy(right) * side) >= kJumpSideCone;
        };
        // q31 starts at the hold's box centre (base 3, 0x771989 -> 0x72AD10).
        // Its first accepted hit can be a grip (entry 0) or a ledge (entry 1).
        // Starting another ledge search at the bottom vertex misses high lips.
        const auto* up = way == 0 ? anims_.traversalQuery(31) : nullptr;
        if (up) {
            const auto hit = markupSearch(*up, false, s_.yaw, true, {}, -1, {}, SearchAttach{s_.climbHold, 1, here});
            if (hit.known && hit.target.markup >= 0) {
                const auto& m = col_.markup[size_t(hit.target.markup)];
                if (m.type == 1) return Target{-1, hit.target, hit.target.frames};
                if (isHold(m) && holdAnchor(m).z > here.z)
                    return Target{hit.target.markup, {}, hit.target.frames};
            }
        } else {
            const auto [hold, frames] = firstHold(v, kJumpGravity, 1.0f, kJumpFrames, kJumpRadius, [&](vec3 d) {
                return way == 0 ? d.z > 0 : sideways(here + d);
            });
            if (hold >= 0) r.hold = hold, r.frames = frames;
        }
        JumpQuery lq;
        const vec3 holdPoint = start + vec3(0, 0, 158.025f);
        lq.start = holdPoint - vec3(0, 0, way == 0 ? 158.03f : 316.06f), lq.root = lq.start;
        lq.hang = holdPoint + vec3(0, 0, way == 0 ? 110.62f : 0.0f);
        lq.v = right * v.x + vec3(0, 0, v.y), lq.dir = way == 0 ? xy(-n) : xy(right) * side, lq.falling = way == 0;
        lq.base = here + vec3(0, 0, 158.025f), lq.attach = col_.markup[size_t(s_.climbHold)].type;
        if (way != 0) // q28 / q29
            lq.record = JumpRecord::Side, lq.classify = true, lq.minDist = kJumpSideMin, lq.cone = glm::radians(120.0f);
        else lq.record = JumpRecord::DiceUp; // q31: cone 180 degrees, no class table (+0x2C 0x3890)
        JumpTarget l = ledgeOnArc(lq);
        if (l.markup >= 0) { // up: not below one hold step under her (the arc's fall would meet any) [I]
            const vec3 to = attachPose(l.markup, l.seg, l.t, l.side).first;
            if (way == 0 && to.z < here.z - 158.0f) l = {};
        }
        if (l.markup >= 0 && (r.hold < 0 || l.frames < r.frames)) return Target{-1, l, l.frames};
        return r;
    };
    // q30 (jump with the stick neutral or down): 50.57 out from the rock + 34.77 up a frame, gravity 5.72443, frames
    // 1..40, to a hold on rock facing back at her (in 3D: the arc within half the hold's extent + the radius of it).
    const auto backTarget = [&] {
        int32_t best = -1;
        float bestT = 1e9f;
        for (size_t i = 0; i < col_.markup.size(); ++i) {
            const auto& m = col_.markup[i];
            if (!isHold(m) || int32_t(i) == s_.climbHold) continue;
            const vec3 hn = holdNormal(m, -n);
            if (glm::dot(hn, n) > -0.5f) continue;
            const vec3 own = glm::normalize(glm::cross(-hn, vec3(0, 0, 1)));
            vec2 lo(1e9f), hi(-1e9f);
            for (const vec3& p : m.points) lo = glm::min(lo, vec2(glm::dot(p, own), p.z)), hi = glm::max(hi, vec2(glm::dot(p, own), p.z));
            const vec2 h = (hi - lo) * 0.5f + kJumpRadius;
            for (float t = 1; t <= kJumpFrames && t < bestT; t += 0.25f) {
                const vec3 d = holdAnchor(m) - (here + n * (kJumpBack * t) + vec3(0, 0, kJumpSideUp * t - 0.5f * kJumpGravity * t * t));
                if (std::abs(glm::dot(d, own)) <= h.x && std::abs(d.z) <= h.y && std::abs(glm::dot(d, hn)) <= kJumpRadius) {
                    best = int32_t(i), bestT = t;
                    break;
                }
            }
        }
        return std::pair{best, bestT};
    };

    // Jump (tru.exe player chart, hold idle S571 / lean S583..S587 on the jump button): the stick's quadrant picks the
    // jump query — up q31, right q29, left q28, neutral or down q30. The lean goes on by itself: S583's T702 takes her to
    // S614 (on to the target by its markup flags) once the lean clip is done (cond 0xC9) while the reach query
    // still has a target that is not a beam (cond 0x262 1, not 625) [O chart]. tru.exe under Wine (l1_ship_sinking_hall,
    // Left held on hold 209): the lean, then 0.66..0.72 s after it began the transfer onto bar 238 without the jump button
    // [O-runtime; ours waits for the antic clip's end, 0.80 s].
    const std::string antic(held && verb != 2 ? stanceClip(stance, "antic_" + std::string(kSide[verb])) : std::string_view{});
    const bool leanDone = !antic.empty() && s_.clip == antic && clipDone();
    // q28/29/30 share 0x2AA4C entry 3: the source must be a hold, not the destination.
    // Keep the established hold / lip choice unless a pillar is met first (0x710100).
    const auto firstHit = [&](int query, float otherFrames) -> JumpTarget {
        const auto* profile = anims_.traversalQuery(query);
        if (!profile) return {};
        const auto hit = markupSearch(*profile, false, s_.yaw, held, {}, -1, {}, SearchAttach{s_.climbHold, 1, here});
        const auto& j = hit.target;
        if (!hit.known || j.markup < 0 || (otherFrames != 0 && j.frames >= otherFrames)) return {};
        return j;
    };
    const auto aimPillar = [&](const JumpTarget& j) {
        return j.markup >= 0 && col_.markup[size_t(j.markup)].type == 15 && aimAtPillar(j, false);
    };
    if ((jumpPressed || leanDone) && held && verb != 2) {
        const std::string launch(stanceClip(stance, "jump_" + std::string(kSide[verb])));
        const Target j = jumpPressed ? jumpTarget(verb) : Target{-1, reachTarget(verb)};
        const auto hit = jumpPressed && verb != 0 ? firstHit(verb == 3 ? 28 : 29, j.frames) : JumpTarget{};
        const bool pillar = aimPillar(hit);
        // The flat hold sweep misses perpendicular faces. Use a confirmed grip from the
        // same side query when the sweep found no grip or lip (Razor House, west corner).
        if (!j.any() && hit.markup >= 0 && hit.frames > 0 && isHold(col_.markup[size_t(hit.markup)])) {
            const auto& hold = col_.markup[size_t(hit.markup)];
            beginHoldFlight(hit.markup, hit.frames, here - holdAnchor(hold));
            play(launch, false);
            return;
        }
        if (!pillar && j.hold >= 0) {
            beginHoldFlight(j.hold, j.frames, n);
            play(launch, false);
            return;
        } else if (!pillar && j.ledge.markup >= 0 && col_.markup[size_t(j.ledge.markup)].type == 1) { // HangJump, ledgeb_attach_U / _S
            s_.ledge = j.ledge.markup, s_.ledgeSeg = j.ledge.seg, s_.ledgeT = j.ledge.t, s_.ledgeSide = j.ledge.side;
            s_.polePara = false;
            s_.climbHold = -1;
            s_.state = State::HangJump;
            s_.fallStartZ = s_.pos.z;
            play(launch, false);
            // a straight rush, 11 ticks at a constant speed onto the hang (S605 -> S289 -> S535), no ballistic arc: tru.exe
            // under Wine up (hold 5 -> ledge 45) and sideways (l1_ship_sinking_hall hold 209 -> bar 238's end, 394 left
            // and 331 down, in 0.18 s on a straight line)
            constexpr float kRush = 11.0f / 60.0f;
            s_.vel = (attachPose(s_.ledge, s_.ledgeSeg, s_.ledgeT, s_.ledgeSide).first - s_.pos) / kRush;
            s_.flight = kRush;
            return;
        }
        if (!jumpPressed) return; // the lean's target went away: she stays [I]
        // A free leap uses q31 / q28 / q29's launch (74.12 up; 63.21 sideways, 34.77 up a frame).
        s_.climbHold = -1;
        s_.state = State::Jump;
        s_.jumpAimed = pillar;
        if (!pillar) s_.vel = (verb == 0 ? vec3(0, 0, kJumpUp) : right * (verb == 1 ? kJumpSide : -kJumpSide) + vec3(0, 0, kJumpSideUp)) * 30.0f;
        s_.fallStartZ = s_.pos.z;
        s_.regrabCooldown = 0.4f;
        play(launch, false);
        return;
    }
    if (jumpPressed && (!held || verb == 2)) {
        const auto [target, frames] = backTarget();
        const bool pillar = aimPillar(firstHit(30, target < 0 ? 0 : frames));
        if (!pillar && target >= 0) {
            beginHoldFlight(target, frames, n);
            play(stanceClip(stance, "jump_back"), false);
            return;
        }
        // Leap away from the wall with q30's launch: 50.57 out, 34.77 up a frame (tru.exe under Wine, l2_cliffclimb hold
        // 1: 1517 units/s out, apex 0.2 s after leaving, g 5100 measured).
        s_.climbHold = -1;
        s_.state = State::Jump;
        s_.jumpAimed = pillar;
        if (!pillar) s_.vel = (n * kJumpBack + vec3(0, 0, kJumpSideUp)) * 30.0f;
        s_.fallStartZ = s_.pos.z;
        s_.regrabCooldown = 0.4f;
        play(stanceClip(stance, "jump_back"), false);
        return;
    }
    if (dropPressed) {
        s_.climbHold = -1;
        s_.regrabCooldown = 0.4f;
        play(stanceClip(stance, "drop"), false);
        startFall(n * 150.0f);
        return;
    }

    // A finished step ends in the new stance's idle pose (DICE_B_to_B_Up's last frame has the chest within 4 units of
    // DICE_B_Idle's): the next step follows straight on, or she idles. The DICE_<s>_settle_<dir> clips are not for this:
    // they start far off idle (DICE_R_settle_right: chest 211 to her left).
    if (arrived) play(stanceClip(stance, "idle"), true);

    if (held) {
        // The next hold that way: the profile-27 search along the stick (stickHold), then the
        // DICE_<stance>_to_<its stance>_<dir> clip whose root motion fits best. No diagonal fallback: tru.exe under Wine
        // on l2_cliffclimb hold 11 stays put pushing up or right alone and goes to hold 38 (159 right, 160 up) only with
        // up + right held.
        const vec2 sd = glm::normalize(dir);
        int32_t best = anims_.holdMove ? stickHold(sd) : -1;
        const auto reach = best < 0 ? reachTarget(verb) : JumpTarget{};
        if (reach.markup >= 0 && (col_.markup[size_t(reach.markup)].type == 9 || (verb == 0 && anims_.find("ledgeb_reach_settle_up")))) {
            s_.climbWarp = true;
            play(stanceClip(stance, kReach[verb]), false);
            return;
        }
        // The second query can still offer a jump even when the ledge is
        // beyond the hand's reach. Keep that lean while waiting for Jump.
        if (best < 0 && !antic.empty() && (reach.markup >= 0 || jumpTarget(verb).any())) {
            if (s_.clip != antic) play(antic, false);
            return;
        }
        std::string_view bestClip;
        if (best >= 0) {
            const auto& m = col_.markup[size_t(best)];
            const vec3 d = holdAnchor(m) - here;
            const std::string prefix = "dice_" + std::string(kStance[stance]) + "_to_" + std::string(kStance[holdStance(m.type)]) + "_";
            float bestErr = 1e9f;
            for (const auto k : kDir) {
                const auto name = dice(prefix + std::string(k));
                const anim::Clip* c = name.empty() ? nullptr : anims_.find(name);
                if (!c) continue;
                vec3 e = rotYaw(s_.yaw, rootAt(*c, c->durationSeconds())) - d;
                e -= n * glm::dot(e, n);
                if (glm::length(e) < bestErr) bestClip = name, bestErr = glm::length(e);
            }
        }
        if (!bestClip.empty()) {
            const auto& m = col_.markup[size_t(best)];
            s_.climbWarp = true;
            s_.climbFrom = s_.pos, s_.climbTo = holdAnchor(m);
            s_.climbYawFrom = s_.yaw;
            s_.climbNormal = holdNormal(m, n);
            s_.climbYawTo = yawOf(xy(-s_.climbNormal));
            s_.climbHold = best;
            s_.climbStance = holdStance(m.type);
            play(bestClip, false);
            return;
        }
        if (verb == 2) { // a ledge below, then a floor within the step-off clip's drop
            if (reach.markup >= 0) {
                s_.climbWarp = true;
                play(stanceClip(stance, "reach_down"), false);
                return;
            }
            const auto name = stanceClip(stance, "step_off_ground");
            const anim::Clip* c = name.empty() ? nullptr : anims_.find(name);
            if (c) {
                const vec3 end = rotYaw(s_.yaw, rootAt(*c, c->durationSeconds()));
                if (const auto f = col_.groundProbe(s_.pos + vec3(end.x, end.y, 100.0f), 600.0f);
                    f && f->normal.z >= t_.minFloorNormalZ && std::abs(s_.pos.z + end.z - f->point.z) < 200.0f) {
                    s_.climbWarp = true;
                    s_.climbFrom = s_.pos, s_.climbTo = f->point;
                    s_.climbYawFrom = s_.climbYawTo = s_.yaw;
                    play(name, false);
                    return;
                }
            }
        }
        // Nothing that way: reach for it (DICE_<stance>_reach_<dir>, held at its last frame).
        if (const auto clip = stanceClip(stance, kReach[verb]); !clip.empty()) play(clip, false);
        return;
    }
    play(stanceClip(stance, "idle"), true);
}


} // namespace ou::game
