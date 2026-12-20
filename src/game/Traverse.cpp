// Ladders (markup 9), pillars (15) and perches (13) with the clips of lara.drm's anim requests for them: ladder_*
// 1158-1198, pillar_* 616-646, perch_* 647-676 [O]. Layout observed: ladder points = {top, bottom, the bottom's other
// corner (ladderOut)}, pillar points = {top, bottom}; perches are a short segment, 13 of the 29 pillars with one on their top
// (docs/GAMEPLAY.md "Ladders, pillars and perches").
#include "game/Game.hpp"

#include <algorithm>
#include <cmath>

namespace ou::game {

namespace {
constexpr float kPi = 3.14159265f;
vec2 xy(vec3 v) { return {v.x, v.y}; }
float yawOf(vec2 d) { return std::atan2(d.y, d.x); }
float wrapAngle(float a) { return std::remainder(a, 2 * kPi); }
vec3 unitXY(vec3 v, vec3 fallback) {
    const float l = glm::length(xy(v));
    return l > 1e-4f ? vec3(v.x / l, v.y / l, 0) : fallback;
}
vec3 rotYaw(float yaw, vec3 m) { // model -Y = forward (as Player.cpp)
    const float c = std::cos(yaw + kPi / 2), s = std::sin(yaw + kPi / 2);
    return {c * m.x - s * m.y, s * m.x + c * m.y, m.z};
}
// A clip's whole root translation (model space); zero without the clip (synthetic libraries).
vec3 clipMove(const AnimLibrary& a, std::string_view clip) {
    const anim::Clip* c = a.find(clip);
    return c ? rootTranslation(*c, c->durationSeconds(), false) - rootTranslation(*c, 0, false) : vec3(0);
}

// Ladder rungs from lara.drm's player data, as tru.exe places Lara on them (0x734B70 Ladder_GetRungCount rung count, 0x72B920 Ladder_GetCurrentRung current
// rung, 0x74DCD0 the LadderRungAlignAnimTarget) [O]: rung r's root lies kRungTop + r * kRungSpacing below the top
// point, half the ladder's width along it plus kLadderBack out from the wall; rungs 0 .. trunc(trunc(length) / spacing) + 1 -
// kRungMargin (the lowest one has her feet at the bottom point: l1_ship_sinking_hall 234, 933.6 vs 940).
constexpr float kRungSpacing = 110.619f; // +0x770 ladderRungSpacing (35 x 3.1605)
constexpr float kRungTop = 575.221f;     // +0x784 ladderRungTopOffset (ladder_detach_ground_top rises 575.4 onto the top)
constexpr float kLadderBack = 110.619f;  // -(+0x778 ladderWallOffset_778)
constexpr int kRungMargin = 6;           // byte +0x774
int lowestRung(const collision::Markup& m) {
    const float len = glm::length(m.points[1] - m.points[0]);
    return std::max(0, int(std::trunc(std::trunc(len) / kRungSpacing)) + 1 - kRungMargin);
}
vec3 rungPos(const collision::Markup& m, int r, vec3 out) {
    const vec3 hint = m.points.size() >= 3 ? m.points[2] - m.points[1] : vec3(0);
    return m.points[0] - vec3(0, 0, kRungTop + kRungSpacing * float(r)) + vec3(xy(hint) * 0.5f, 0) + out * kLadderBack;
}
// The rung nearest to root height z (0x72B920 Ladder_GetCurrentRung rounds the same way; its half-rung bias toward the motion is dropped).
int rungAt(const collision::Markup& m, float z) {
    return std::clamp(int(std::floor((m.points[0].z - z - kRungTop) / kRungSpacing + 0.5f)), 0, lowestRung(m));
}

// Pillars: the root on the axis, the clips holding her body round the shaft (tru.exe under Wine, l4_temple 1189 / 1194:
// Lara's instance stays on the axis while on a pillar) [O]; she attaches within kPillarReach of it [I]; from the floor
// she lands kPillarGroundRise up the shaft (player data short +0x7EE pillarAttachGroundHeight, the PillarAttachGroundAnimTarget 0x753F80; Wine:
// 198.6) [O]; climbing stops where pillar_detach_perch (rise 341.8) lifts her onto the top and where
// pillar_detach_ground (drop 193) sets her on the floor [I]. Wine (1194): she climbs a steady kPillarClimbSpeed and goes
// round the shaft a steady kPillarRoundRate while the stick is held.
constexpr float kPillarReach = 200.0f, kPillarGroundRise = 199.0f, kPillarGroundAlign = 8.16f / 60.0f;
constexpr float kPillarClimbSpeed = 10.40f * 30.0f, kPillarRoundRate = 1.5708f; // units/s, rad/s
// Jumps off (state S1213): query q48, 55.63 out and 28.45 up a 30 Hz frame (lara.drm query table) [O].
constexpr float kPillarJumpSpeed = 55.63f * 30.0f, kPillarJumpVz = 28.45f * 30.0f;
// Sliding down (Wine, 1194, from idle): pillar_slide_down_start is its root motion (8.9, 26.8 then 39.9 a 30 Hz frame,
// 237 in 0.33 s); the slide loop then runs 10 a 60 Hz frame for three frames and a steady 15 (900 units/s) after [O].
constexpr float kPillarSlideFirst = 600.0f, kPillarSlideSpeed = 900.0f, kPillarSlideRamp = 2.5f / 60.0f;
constexpr float kPillarTopDrop = 341.8f, kPillarFootRise = 193.0f;
// An aimed jump at a pillar (tru.exe under Wine, l3_caverns_start pillar 963; w2/PillarJump21 chart/pillar a_run_d*, chart2/pillar c_run_s*: running jumps from the
// floor, nine take-off distances 244 .. 896 out of the axis): S304 flies her ballistically onto the pillar, then pillar_attach_M (S1187, 10 ticks) takes her
// to the axis, `idle` above where she took off (pillar_idle). The flight time is Jump_SolveGravityFlight's [O: decomp, as the ledges' rush]: 8 frames
// (jumpMinFrames) when the flat reach is under jumpMaxFlatDistance 474.08 (Wine: every take-off up to 707 out, 16 ticks), else the later root of the rise at the
// launch speed 63.2111 a frame (Wine: 790 .. 896 out, 35 / 36 ticks = 17.6 / 18 frames; this rule gives 17.8 .. 18.2). Where it ends (distance from the axis,
// rise over the take-off root) and the height of the idle are an interpolation of those takes, one table per time rule [I: the rule that picks the point is not
// decoded; the kPillarNear rows are the take-off distance's straight line to within 3: end = 0.19 d + 120 or so].
struct PillarFit { float from, end, rise; };
constexpr PillarFit kPillarNear[] = {{244.0f, 172.9f, 76.7f}, {343.9f, 190.4f, 110.3f}, {458.3f, 210.8f, 140.5f},
                                     {494.8f, 217.4f, 149.4f}, {606.4f, 237.9f, 170.3f}, {707.3f, 256.3f, 184.7f}};
constexpr PillarFit kPillarFar[] = {{790.6f, 220.0f, 203.8f}, {846.7f, 240.3f, 219.3f}, {896.0f, 239.0f, 209.6f}};
// A stick jump's aimed flight (S245's take-off clip, then S304), the same measures against the launch distance (Wine, chart3 d_stick_s700, chart4 g_stick_s550 and
// h_stick_s500 / s700 on the second pillar, l1_baldrs_tomb 14: both pillars on one line): end, rise and idle fall / rise by a straight line each way [I: four takes].
struct StickFit { float from, end, rise, idle; };
constexpr StickFit kPillarStick[] = {{472.7f, 209.2f, 194.1f, 383.4f}, {487.8f, 213.2f, 186.5f, 373.8f}, {585.0f, 234.1f, 160.7f, 334.9f}, {623.2f, 242.5f, 146.2f, 314.4f}};
StickFit stickFit(float d) {
    constexpr size_t n = std::size(kPillarStick);
    if (d <= kPillarStick[0].from) return kPillarStick[0];
    for (size_t i = 1; i < n; ++i) {
        if (d > kPillarStick[i].from) continue;
        const auto &a = kPillarStick[i - 1], &b = kPillarStick[i];
        const float u = (d - a.from) / (b.from - a.from);
        return {d, glm::mix(a.end, b.end, u), glm::mix(a.rise, b.rise, u), glm::mix(a.idle, b.idle, u)};
    }
    return kPillarStick[n - 1];
}
constexpr float kPillarIdle[][2] = {{244.0f, 271.1f}, {343.9f, 300.5f}, {458.3f, 324.1f}, {494.8f, 330.8f}, {606.4f, 343.5f},
                                    {707.3f, 349.6f}, {790.6f, 348.3f}, {846.7f, 344.0f}, {896.0f, 339.5f}};
template <size_t N> PillarFit pillarFit(const PillarFit (&t)[N], float d) {
    if (d <= t[0].from) return t[0];
    for (size_t i = 1; i < N; ++i) {
        if (d > t[i].from) continue;
        const float u = (d - t[i - 1].from) / (t[i].from - t[i - 1].from);
        return {d, glm::mix(t[i - 1].end, t[i].end, u), glm::mix(t[i - 1].rise, t[i].rise, u)};
    }
    return t[N - 1];
}
float pillarIdleRise(float d) {
    constexpr size_t n = std::size(kPillarIdle);
    if (d <= kPillarIdle[0][0]) return kPillarIdle[0][1];
    for (size_t i = 1; i < n; ++i)
        if (d <= kPillarIdle[i][0]) return glm::mix(kPillarIdle[i - 1][1], kPillarIdle[i][1], (d - kPillarIdle[i - 1][0]) / (kPillarIdle[i][0] - kPillarIdle[i - 1][0]));
    return kPillarIdle[n - 1][1];
}
constexpr float kPillarAirAlign = 10.0f / 60.0f, kPillarAirAlignShare = 0.66f; // the air attach's S1187: 10 ticks of root motion, then the idle's snap
constexpr float kPillarLetGoTime = 25.0f / 60.0f;
constexpr float kPillarAimVz = 63.2111f, kPillarJumpMaxFlat = 474.083f, kPillarJumpMinFrames = 8.0f, kJumpG = 5.72443f; // per 30 Hz frame
float pillarMaxZ(const collision::Markup& m) { return std::max(m.points[0].z - kPillarTopDrop, m.points[1].z + kPillarFootRise); }
float pillarMinZ(const collision::Markup& m) { return m.points[1].z + kPillarFootRise; }
// The perch (13) on a pillar's top, or -1, and the point on it nearest the axis.
int perchOnTop(const collision::CollisionMesh& col, const collision::Markup& p, vec3& at, int& seg, float& t) {
    for (size_t j = 0; j < col.markup.size(); ++j) {
        const auto& m = col.markup[j];
        if (m.type != 13) continue;
        for (size_t s = 0; s + 1 < m.points.size(); ++s) {
            const vec3 a = m.points[s], b = m.points[s + 1];
            const vec2 d = xy(b - a);
            const float len2 = glm::dot(d, d);
            const float u = len2 > 1e-4f ? std::clamp(glm::dot(xy(p.points[0] - a), d) / len2, 0.0f, 1.0f) : 0.0f;
            const vec3 q = glm::mix(a, b, u);
            if (glm::length(xy(q - p.points[0])) < 150.0f && std::abs(q.z - p.points[0].z) < 60.0f) {
                at = q, seg = int(s), t = u * std::sqrt(len2);
                return int(j);
            }
        }
    }
    return -1;
}
} // namespace
// A ladder's outward direction; zero without a third point. The third point is the bottom's other corner: points[2] -
// points[1] runs across the ladder (158 .. 243 wide in the seven real ladders) and the wall faces (width x up) [O data:
// l1_ship_sinking_hall 234 / 236 / 235 lie in their valve walls' planes (y = 29, -1247) whose open side is -Y; l7_arctic_sea's
// 2044 / 2045 (wall y = -47421, width -X) and 2046 / 2047 (wall y = -45082, width +X) face each other across their
// chamber]. The rungs' middle is half the width from the line (rungPos).
vec3 ladderOut(const collision::Markup& m) {
    if (m.points.size() < 3) return vec3(0);
    const vec3 w = m.points[2] - m.points[1];
    return unitXY(vec3(w.y, -w.x, 0), vec3(0));
}

// Attach to a ladder (9) or pillar (15) within reach, facing it; climbNormal = outward from it. On the ground at a
// ladder's top, facing out over it: ladder_attach_ground_top turns her round onto the top rung.
bool Player::tryLadder(bool fromAir) {
    if (s_.regrabCooldown > 0) return false;
    const vec3 fwd = forward();
    for (size_t i = 0; i < col_.markup.size(); ++i) {
        const auto& m = col_.markup[i];
        if ((m.type != 9 && m.type != 15) || m.points.size() < 2) continue;
        const vec3 top = m.points[0], bottom = m.points[1];
        vec3 out = m.points.size() >= 3 ? ladderOut(m) : unitXY(s_.pos - top, vec3(0));
        if (glm::length(out) < 0.5f) out = unitXY(s_.pos - top, vec3(1, 0, 0));
        if (m.type == 9) {
            const vec3 rung0 = rungPos(m, 0, out);
            const vec3 mid = top + (m.points.size() >= 3 ? vec3(xy(m.points[2] - bottom) * 0.5f, 0) : vec3(0)); // the top's middle
            const float fromLine = glm::dot(xy(s_.pos - mid), xy(out));
            const bool atTop = !fromAir && std::abs(s_.pos.z - top.z) < 120.0f && glm::dot(fwd, out) > 0.7f && fromLine < 0 &&
                               fromLine > -250.0f && std::abs(glm::dot(xy(s_.pos - mid), vec2(-out.y, out.x))) < 100.0f;
            const bool facing = glm::dot(fwd, -out) >= 0.5f && s_.pos.z >= bottom.z - 100.0f && s_.pos.z <= rung0.z + 200.0f &&
                                glm::length(xy(s_.pos - rung0)) <= 220.0f;
            if (!atTop && !facing) continue;
            s_.ledge = int(i);
            s_.climbNormal = out;
            s_.climbFrom = s_.pos, s_.climbYawFrom = s_.yaw;
            s_.climbTo = rungPos(m, atTop ? 0 : fromAir || s_.pos.z > bottom.z + 200.0f ? rungAt(m, s_.pos.z) : lowestRung(m), out);
            // ladder_attach_ground_top turns her half round the way its root does (-180) [O]
            s_.climbYawTo = atTop ? s_.yaw + wrapAngle(yawOf(-xy(out)) - s_.yaw - 0.01f) : yawOf(-xy(out));
            if (atTop && s_.climbYawTo > s_.yaw) s_.climbYawTo -= 2 * kPi;
            // Caught too far under where the fall began: the ladder's bad attach (Player::badAttach; chart S1117 / S1118
            // ladder_attach_air_bad, the states whose property 0x1F2 raises the bad-attach flag [O]).
            const bool bad = fromAir && badAttach(s_.climbTo.z);
            s_.vel = vec3(0);
            s_.state = State::Ladder;
            s_.savingGrab = bad ? t_.savingGrabSeconds : 0.0f;
            play(atTop ? "ladder_attach_ground_top" : bad ? "ladder_attach_air_bad" : fromAir ? "ladder_attach_M" : "ladder_attach_ground_bottom", false);
            return true;
        }
        if (glm::dot(fwd, -out) < 0.5f) continue;
        if (s_.pos.z < bottom.z - 100.0f || s_.pos.z > top.z + 200.0f) continue;
        if (glm::length(xy(s_.pos - top)) > kPillarReach) continue;
        // On, or in the air over, a floor that lies above the pillar's top (a column carrying a ledge:
        // l1_baldrs_sideroom pillar 33 under ledge 35): the pillar is under that floor, not in reach [I].
        if (s_.pos.z > top.z && (!fromAir || col_.groundProbe(s_.pos + vec3(0, 0, 10.0f), s_.pos.z - top.z + 10.0f))) continue;
        s_.climbNormal = out;
        attachPillar(i, fromAir);
        return true;
    }
    return false;
}

// A ground jump whose arc met pillar `j`: flies her onto it the way tru.exe's S304 does (kPillarJumpFit); reaimJump holds the aim, the pillar's attach takes her on arrival.
// climbTo is the flight's goal, climbFrom.z the root's height on the shaft after the attach (neither is used by a free jump otherwise).
bool Player::aimAtPillar(const JumpTarget& j, bool stick) {
    const auto& m = col_.markup[size_t(j.markup)];
    const vec2 axis = xy(m.points[0]), way = axis - xy(s_.pos);
    const float d = glm::length(way);
    if (d < 1.0f) return false;
    // A stick jump (S245's take-off clip, then S304) takes the pillar only from far: launch 473 .. 623 out yes (kPillarStick), 433 and under no (aimGroundJump's kStickPillarMinD)
    const StickFit sf = stickFit(d);
    PillarFit f = stick ? PillarFit{d, sf.end, sf.rise} : pillarFit(kPillarNear, d);
    const bool near = d - f.end < kPillarJumpMaxFlat; // the time rule's flat reach, taken on the near table's end
    if (!near && !stick) f = pillarFit(kPillarFar, d);
    const vec3 goal(axis - way / d * std::min(f.end, d), s_.pos.z + f.rise);
    if (goal.z > m.points[0].z + 200.0f || goal.z < m.points[1].z - 100.0f) return false; // a catch the shaft's own limits (tryLadder's) refuse
    const float g = kJumpG, disc = kPillarAimVz * kPillarAimVz - 2 * g * f.rise;
    const float frames = disc < 0 ? std::sqrt(2 * f.rise / g) : near && kPillarAimVz > std::sqrt(disc) ? (kPillarAimVz - std::sqrt(disc)) / g
                                                                                                         : (kPillarAimVz + std::sqrt(disc)) / g;
    const float time = std::max(frames, kPillarJumpMinFrames) / 30.0f;
    s_.aimMarkup = j.markup, s_.aimSeg = j.seg, s_.aimT = j.t, s_.aimSide = j.side, s_.aimPerch = true, s_.aimLeft = time;
    s_.climbTo = goal, s_.climbFrom = vec3(0, 0, s_.pos.z + (stick ? sf.idle : pillarIdleRise(d)));
    const vec3 delta = goal - s_.pos; // the velocity that carries the root there in `time` under gravity (what reaimJump keeps solving)
    s_.vel = vec3(xy(delta), delta.z + 0.5f * t_.gravity * time * time) / time;
    return true;
}

// Onto pillar `i` from the floor (pillar_attach_ground) or the air (pillar_attach_M), her root going to its axis, her heading to face it. A caller that
// knows where the air attach ends (an aimed jump, aimAtPillar) gives rootZ; else the root keeps its height (from the floor: rises kPillarGroundRise).
void Player::attachPillar(size_t i, bool fromAir, std::optional<float> rootZ) {
    const auto& m = col_.markup[i];
    const vec3 top = m.points[0];
    vec3 out = unitXY(s_.pos - top, vec3(0));
    if (glm::length(out) < 0.5f) out = s_.climbNormal;
    const float z = rootZ.value_or(s_.pos.z + (fromAir ? 0.0f : kPillarGroundRise));
    s_.ledge = int(i);
    s_.climbNormal = out;
    s_.climbFrom = s_.pos, s_.climbYawFrom = s_.yaw, s_.climbYawTo = yawOf(-xy(out));
    s_.climbTo = vec3(xy(top), std::clamp(z, pillarMinZ(m), pillarMaxZ(m)));
    s_.aimMarkup = -1;
    s_.vel = vec3(0);
    s_.state = State::Pillar;
    // Caught too far under where the fall began: S1189 / S1230 / S1231 `pillar_attach_air_bad`, the states under the saving-grab
    // action 411 (Player::badAttach, the same test as the ladder's) [O: chart T1986 / T1987 / T1994].
    const bool bad = fromAir && badAttach(s_.climbTo.z);
    s_.savingGrab = bad ? t_.savingGrabSeconds : 0.0f;
    play(fromAir ? (bad ? "pillar_attach_air_bad" : "pillar_attach_M") : "pillar_attach_ground", false);
}

namespace {
// Jumping up a ladder (tru.exe player chart, ladder group: jump with the stick up, T1871 / T1872 [O-data]): from the
// top kJumpUpRung + 1 rungs (0x72B920 Ladder_GetCurrentRung's rung <= chart variable 195 = 2; [U] the LookaheadResult 642 they exclude),
// with nothing within kJumpUpHeadroom over her (cond 0x20: variable 396 = 325 x 3.1605). With the
// top clear (cond 0x28A: player +0xEDC clearanceResult == 2, two 0x4935F0 Collision_CastSegment sweeps: up to the ladder top + 110.62 (+0x770), then 297
// (+0x788 ladderOverTop) on over the top, both clear) ladder_jump_up_at_top leaps her off the top onto the floor up there, else
// ladder_jump_up leaps with query q23 (80.15 up a 30 Hz frame, gravity 5.72443, lara.drm query table) onto the ledge its
// arc meets, or straight up. Climbing off the top (T1817) needs the same clear top [O-data]; with it blocked, the stick
// up on the top rung leans into the jump (ladder_idle_to_jump_up_prepare, the ladder_jump_up_prepare loop, released:
// ladder_jump_up_prepare_to_idle) [I: which ladder-group request plays them is not decoded].
constexpr int kJumpUpRung = 2;
constexpr float kJumpUpHeadroom = 325.0f * 3.1605f, kTopOver = 297.0f, kLadderJumpVz = 80.15f;
bool topClear(const collision::CollisionMesh& col, const collision::Markup& m, vec3 root, vec3 out) {
    const float z = m.points[0].z + kRungSpacing;
    return !col.raycast(root, {0, 0, 1}, std::max(z - root.z, 1.0f)) && !col.raycast(vec3(xy(root), z), -out, kTopOver);
}
// Jumping off a ladder to the side or back (tru.exe player chart, ladder group S1049 [O-data]): the jump button with the
// stick's quadrant left / right (cond 0x195 = 452 / 453) takes T1869 / T1870 to S1113 / S1115, with it neutral or down
// T1868 to S1111 — all under S1109, whose query is q22 (prop 541; prop 543 = 412 / 413 / 411 the way) and whose take-off
// clips are ladder_jump_left / ladder_jump_right (0.17 s: 60 / 70 aside and 47 / 85 up of root motion, a quarter turn
// toward the jump) and ladder_jump_back (a half turn). q22 (lara.drm query table): 47.41 that way + 60.05 up a 30 Hz
// frame, gravity 5.72443, frames 1..40 (object +0xBDE jumpMaxFrames). At the end of the take-off, S289 flies her onto what the query met
// by its markup class (ledge, ladder 611, balance beam 625, ...), else the free leap at q22's launch [O-data]. Ours: the
// first ledge (ledgeOnArc: q22 starts at the attach point 568.9 down and 63.21 out, its ledge target type 3 at the
// attach point's height (+0x8C); taken as her root and 568.9 over it [I]), ladder or beam the root's arc meets [I: the
// ladder / beam reaches below].
constexpr float kLeapFrames = 40.0f;
constexpr float kLadderCatch = 220.0f; // the root within this of a rung's (tryLadder's air reach) [I]
constexpr float kLadderHands = 568.9f; // q22 / q23: the attach point over the query's start for q22 [O-data, I: root]
constexpr float kBeamCatch = 252.84f;  // lara.drm's balance-beam markup record +0x58 polyLine (its use as a reach is [I])
// Leaning to the side (S1083 left / S1082 right, entered on the stick's quadrant from the ladder idle S1084): their move
// queries q91 / q90 (lara.drm: from the hand, bones 53 / 78, 15.80 a 30 Hz frame sideways for frames 1..10, beyond 158
// (+0x28) horizontally [O-data]) finding a ladder (class 611, T1858 / T1859: not a beam, 625) take her to the reach states
// S1093 / S1094 (ladder_reach_left / _right), whose end goes through S614 onto it (S1068 -> S1070..S1073: the settle
// clips, ladder_settle_left / _right) [O-data]. Without one she leans (ladder_jump_<side>_prepare, the take-off's first
// pose, when the jump query has a target; _prepare_untargeted, the idle pose, otherwise [I: by the clip poses]) until the
// stick lets go. Our reach: a ladder parallel to hers, on her wall, kReachMin..kReachMax aside with a rung at her height
// [I: ladder_reach_<side> carries the hand 138 that way and ladder_settle_<side> starts with it 173 off the new root, a
// 311 hand-over; + the query's 30 box].
constexpr float kReachMin = 158.0f, kReachMax = 138.3f + 172.6f + 30.0f;
constexpr float kG = 5.72443f;
} // namespace

Player::JumpTarget Player::ladderJumpTarget(vec3 from, vec3 v, vec2 dir) const {
    JumpQuery q;
    q.start = from, q.root = from, q.hang = from + vec3(0, 0, kLadderHands), q.v = v, q.dir = dir, q.cone = glm::radians(90.0f);
    q.base = q.hang, q.attach = 9, q.record = JumpRecord::HangLadder, q.classify = true; // record 0x2A9EC, +0x2C 0x1860
    const JumpTarget ledge = ledgeOnArc(q);
    JumpTarget best;
    best.frames = 1e9f;
    const auto arc = [&](float f) { return from + v * f - vec3(0, 0, 0.5f * kG * f * f); };
    for (size_t i = 0; i < col_.markup.size(); ++i) {
        const auto& m = col_.markup[i];
        if (int(i) == s_.ledge || m.points.size() < 2) continue;
        if (m.type == 9) {
            const vec3 out = ladderOut(m);
            if (glm::length(out) < 0.5f) continue;
            for (float f = 1; f <= kLeapFrames && f < best.frames; f += 0.25f) {
                const vec3 p = arc(f);
                const int r = rungAt(m, p.z);
                const vec3 rp = rungPos(m, r, out);
                if (glm::length(xy(p - rp)) > kLadderCatch || std::abs(p.z - rp.z) > kRungSpacing) continue;
                best = {int(i), r, 0, 1, f};
                break;
            }
        } else if (m.type == 14) { // landed on: the arc coming down through the beam's height within kBeamCatch of it
            for (int si = 0; size_t(si) + 1 < m.points.size(); ++si) {
                const vec3 a = m.points[size_t(si)], b = m.points[size_t(si) + 1];
                const float len = glm::length(xy(b - a));
                if (len < 1e-2f) continue;
                const vec2 d = xy(b - a) / len;
                for (float f = 1; f <= kLeapFrames && f < best.frames; f += 0.25f) {
                    if (v.z - kG * f > 0) continue; // still rising
                    const vec3 p = arc(f);
                    const float t = std::clamp(glm::dot(xy(p - a), d), 0.0f, len);
                    const vec3 q = glm::mix(a, b, t / len);
                    if (p.z > q.z) continue;
                    if (glm::length(xy(p - q)) <= kBeamCatch) best = {int(i), si, t, 1, f};
                    break; // the arc is below the beam from here on
                }
            }
        }
    }
    // Only a beam's own side ledges should lose to its landing. In l7_arctic_sea
    // 2065/2066 flank 2042 by 47, but from the top of ladder 2044 the first
    // contact is shelf 2075 at frame 16.8, well before the lower beam 2043 (32).
    if (ledge.markup >= 0 && ledge.frames < best.frames) {
        const auto point = [&](const JumpTarget& j) {
            const auto& m = col_.markup[size_t(j.markup)];
            const vec3 a = m.points[size_t(j.seg)], b = m.points[size_t(j.seg) + 1];
            return glm::mix(a, b, std::clamp(j.t / std::max(glm::length(xy(b - a)), 1e-3f), 0.0f, 1.0f));
        };
        if (best.markup < 0 || col_.markup[size_t(best.markup)].type != 14 ||
            glm::distance(point(ledge), point(best)) > kBeamCatch) best = ledge;
    }
    if (best.frames >= 1e9f) best = {};
    return best;
}

vec3 Player::ladderCatch(int markup, int rung) const {
    const auto& m = col_.markup[size_t(markup)];
    const vec3 out = ladderOut(m);
    return rungPos(m, rung, out) - rotYaw(yawOf(-xy(out)), clipMove(anims_, "ladder_attach_M"));
}

// The chart drive's hold pose on a ladder, pillar or perch it attached (nullopt for other markup). A ladder with an
// attach clip `clip`: 0x74DCD0 LadderRungAlignAnimTarget's target, the rung root 0x7350B0 Ladder_GetAttachRungRoot gives for the point `from` (player +0x9F0 jumpTargetPoint, the jump
// target's point) [O decomp]: 0x734C00 Ladder_NearestRungPoint takes the rung point nearest the point's projection on the ladder line (rounded;
// rung count from 0x734B70 Ladder_GetRungCount), at most the lowest (count - byte +0x774); when her root `body` (instance +0x20 position) is a rung
// or more under the top it first casts a ray from 20.54 above her down +0x784 + 20.54 (0x493330 COLLIDE_RayQuery flags 0x187) and a
// hit's point +0x784 up, if higher up the ladder, becomes that lowest; a point beyond the lowest takes it unrounded.
// The root is the rung point less +0x784 ladderRungTopOffset (575.221) down and +0x780 ladderWallOffset_780 (-110.619) along the normal, centred on the width,
// facing the ladder (the player data values in lara.drm) [O]. Wine lad_a234_attach (WineChartTrace-2, ladray.txt): the
// 0x187 ray from her root + 20.54 misses (the hallway floor she stands on included), +0x9F0 jumpTargetPoint = (1401.3, 29.43, 1507.2):
// the lowest rung, root z 933.91 [O-runtime]; the ray here meets terrain only [I: 0x187 lacks the object-filter bit
// 0x40 of the player rays, and the miss over the hallway box agrees]. Wine then holds at 940.24, 6.33 higher and 6.33
// further out: the attach / hold clips' own motion after the alignment, as on ledges [U]. Without a clip the rung
// nearest her root. A pillar's axis at her height (the instance stays on the axis, Wine l4_temple) keeping her heading
// [O-runtime]; a perch's point [I].
std::optional<std::pair<vec3, float>> Player::familyPose(int markup, vec3 from, float yaw, std::string_view clip,
                                                         std::optional<vec3> body) const {
    if (markup < 0 || size_t(markup) >= col_.markup.size()) return std::nullopt;
    const auto& m = col_.markup[size_t(markup)];
    if (m.points.empty()) return std::nullopt;
    if (m.type == 9 && m.points.size() >= 2) {
        const vec3 out = ladderOut(m);
        if (clip.empty()) return std::pair{rungPos(m, rungAt(m, from.z), out), yawOf(-xy(out))};
        // 0x734C00 Ladder_NearestRungPoint works on the rung points (the root lies +0x784 under them): drops under the top point
        const vec3 top = m.points[0], axis = glm::normalize(m.points[1] - m.points[0]);
        const int count = int(std::trunc(std::trunc(glm::length(m.points[1] - m.points[0])) / kRungSpacing)) + 1; // 0x734B70 Ladder_GetRungCount
        const float at = top.z - from.z;
        float lowest = kRungSpacing * float(lowestRung(m));
        const vec3 root = body.value_or(from);
        if (root.z <= top.z - kRungSpacing) {
            constexpr float kLead = 20.543251f;
            if (const auto hit = col_.raycast(root - axis * kLead, axis, kRungTop + 2.0f * kLead, collision::kTerrainMask))
                lowest = std::min(lowest, top.z - (hit->point.z + kRungTop));
        }
        const float drop = at > lowest ? lowest : kRungSpacing * float(std::clamp(int(std::lround(at / kRungSpacing)), 0, count - 1));
        const vec3 hint = m.points.size() >= 3 ? m.points[2] - m.points[1] : vec3(0);
        return std::pair{top - vec3(0, 0, drop + kRungTop) + vec3(xy(hint) * 0.5f, 0) + out * kLadderBack + ladderHoldFit(markup),
                         yawOf(-xy(out))};
    }
    if (m.type == 15 && m.points.size() >= 2) {
        const float lo = std::min(m.points[0].z, m.points[1].z), hi = std::max(m.points[0].z, m.points[1].z);
        return std::pair{vec3(xy(m.points[0]), std::clamp(from.z, lo, hi)), yaw};
    }
    if (m.type == 13) return std::pair{m.points[0], yaw};
    return std::nullopt;
}

// The ladder hold's offset over the rung root. WineChartTrace-2 ladwatch (lad_a234_attach t28, climb_up t177): from the
// attach window's end on, every frame, 0x708830 Chart_AttachUpdate_Hold (action 420's attach update, from 0x771267 in PSCAF_MarkupAttachFrameCallback) sets her root through its
// record +0x4D branch [O decomp]: root = the attached point +0xCA0 attachPoint (on the ladder's edge line at the grip +0xC98 ledgeGrip)
// - R x +0xCF0 ladderHalfWidth (0x74DCD0 LadderRungAlignAnimTarget: half the width along) - (bone [player data +0x214 ladderBone] = 107, less her root, in the current
// pose). So the hold puts bone 107 on the ladder's centre at the rung point. Ours takes bone 107 from ladder_idle's
// first frame [I: tru re-places her every frame from the playing pose] and returns that root less the rung root
// (+0x784 under, +0x778 ladderWallOffset_778 out). Wine lad_a234: (-78.77, 117.11, 568.90) from the edge point, 6.33 up / 6.32 out over the
// rung root.
vec3 Player::ladderHoldFit(int markup) const {
    if (markup < 0 || size_t(markup) >= col_.markup.size()) return vec3(0);
    const auto& m = col_.markup[size_t(markup)];
    if (m.type != 9 || m.points.size() < 3) return vec3(0);
    const anim::Clip* idle = anims_.find("ladder_idle");
    const auto bone = idle ? anims_.boneAt(*idle, 0, 107) : std::nullopt;
    if (!bone) return vec3(0);
    const vec3 out = ladderOut(m);
    // bone 107 in the hold frame: facing the wall (-out), model -Y forward
    const vec3 b = rotYaw(yawOf(-xy(out)), *bone);
    return -b + vec3(0, 0, kRungTop) - out * kLadderBack;
}

void Player::catchLadder() {
    const auto& m = col_.markup[size_t(s_.ledge)];
    const vec3 out = ladderOut(m);
    s_.climbNormal = out;
    s_.climbFrom = s_.pos, s_.climbYawFrom = s_.yaw;
    s_.climbTo = rungPos(m, std::clamp(s_.ledgeSeg, 0, lowestRung(m)), out);
    s_.climbYawTo = s_.yaw + wrapAngle(yawOf(-xy(out)) - s_.yaw);
    s_.vel = vec3(0);
    s_.state = State::Ladder;
    play("ladder_attach_M", false);
}

void Player::ladderLeap(int way) {
    const vec2 f = xy(forward()), right(std::sin(s_.yaw), -std::cos(s_.yaw));
    const vec2 dir = way == 2 ? -f : right * float(way);
    const std::string_view clip = way == 2 ? "ladder_jump_back" : way > 0 ? "ladder_jump_right" : "ladder_jump_left";
    // the sideways take-off carries her with its root motion before the launch (State::Jump / HangJump take-off)
    const vec3 from = way == 2 ? s_.pos : s_.pos + rotYaw(s_.yaw, clipMove(anims_, clip));
    const vec3 v(dir * (t_.ladderJumpOut / 30.0f), t_.ladderJumpVz / 30.0f);
    const JumpTarget j = ladderJumpTarget(from, v, dir);
    s_.fallStartZ = s_.pos.z;
    s_.regrabCooldown = 0.3f;
    play(clip, false);
    // Wine (a234 l1_ship_sinking_hall, chart/wine/ladder lad_a234_*_jump / _jump_back): the clip's root keys reach her 6 (back) / 10 (sides)
    // ticks after the press and the flight starts 13 / 17 ticks after it; ours (clip start frame 1) would take 2 ticks to the first key,
    // so she holds the clip's first pose 4 / 8 ticks first [I: what the original waits for is not decoded]
    s_.takeOffWait = (way == 2 ? 3.5f : 7.5f) / 60.0f; // 4 / 8 ticks
    const int type = j.markup >= 0 ? col_.markup[size_t(j.markup)].type : -1;
    if (type == 1 || type == 9) { // onto a ledge's hang / a ladder's rung: the take-off, then the flight aimed at it
        s_.ledge = j.markup, s_.ledgeSeg = j.seg, s_.ledgeT = j.t, s_.ledgeSide = j.side, s_.polePara = false;
        s_.state = State::HangJump;
        s_.vel = vec3(0);
        if (way == 2) launchHangJump(t_.ladderJumpVz);
        return;
    }
    s_.ledge = -1;
    s_.state = State::Jump;
    s_.vel = vec3(dir * t_.ladderJumpOut, t_.ladderJumpVz);
    if (type == 14) { // onto the beam point it met, timed by the hit frame (the beam landing stands her on it)
        const auto& m = col_.markup[size_t(j.markup)];
        const vec3 a = m.points[size_t(j.seg)], b = m.points[size_t(j.seg) + 1];
        const vec3 to = glm::mix(a, b, j.t / std::max(glm::length(xy(b - a)), 1e-3f));
        const float time = j.frames / 30.0f;
        s_.vel = (to - from) / time + vec3(0, 0, 0.5f * t_.gravity * time);
    }
}

int Player::adjacentLadder(int side) const {
    if (s_.ledge < 0) return -1;
    const auto& cur = col_.markup[size_t(s_.ledge)];
    const vec3 out = s_.climbNormal;
    const vec2 way = vec2(std::sin(s_.yaw), -std::cos(s_.yaw)) * float(side);
    for (size_t i = 0; i < col_.markup.size(); ++i) {
        const auto& m = col_.markup[i];
        if (int(i) == s_.ledge || m.type != 9 || m.points.size() < 3) continue;
        const vec3 o = ladderOut(m);
        const vec2 d = xy(m.points[0] - cur.points[0]);
        if (glm::dot(o, out) < 0.9f || std::abs(glm::dot(d, xy(out))) > 60.0f) continue; // parallel, on her wall
        const float aside = glm::dot(d, way);
        if (aside <= kReachMin || aside > kReachMax) continue;
        const float z = rungPos(m, rungAt(m, s_.pos.z), o).z;
        if (std::abs(z - s_.pos.z) <= kRungSpacing * 0.5f) return int(i);
    }
    return -1;
}

// On a ladder: rung to rung (ladder_climb_up / _down, one rung per clip, carried onto the rung as the exe's rung-align
// anim target does), off the top / bottom rung onto the floor, jump up / to the side / back, reach across to the next
// ladder, let go. The stick's quadrant (cond 0x195: its dominant axis) picks the way.
void Player::ladder(vec2 move, bool jumpPressed, bool dropPressed, float dt) {
    if (s_.ledge < 0 || size_t(s_.ledge) >= col_.markup.size()) { startFall(s_.vel); return; }
    const auto& m = col_.markup[size_t(s_.ledge)];
    const vec3 out = s_.climbNormal;
    const std::string clip = s_.clip;
    // Letting go (Crouch: T1823, ladder_detach_drop with query q22, then the fall S1006) and catching the ladder again
    // lower down needs no key in tru.exe: the fall states' air grab takes it, as ours [O: no chart transition onto a
    // ladder reads Interact]. Interact comes in when that catch is a bad attach: S1117 / S1118 hold her on
    // ladder_attach_air_bad under the saving-grab action; the Interact press -> T1829 ladder_bad_attach_recover, the
    // time running out -> T1830, the fall; Crouch lets go (T1820) [O].
    if (s_.savingGrab > 0) {
        s_.savingGrab = std::max(0.0f, s_.savingGrab - dt);
        if (s_.buttons.interact.buffered()) {
            s_.buttons.interact.take();
            s_.savingGrab = 0;
            s_.climbFrom = s_.pos, s_.climbYawFrom = s_.yaw;
            play("ladder_bad_attach_recover", false);
        } else if (s_.savingGrab <= 0 || dropPressed) {
            s_.savingGrab = 0;
            s_.regrabCooldown = 0.3f;
            startFall(out * 100.0f);
            play("ladder_detach_drop", false);
        } else if (!clipDone()) {
            warpStep(dt);
        }
        return;
    }
    // Faster with Interact (chart S1055 -> S1057, T1808; Jump does the same, T1814): the stick up and the press, more than
    // chart variable 194 = 4 rungs under the top (cond 0x2B3), plays `ladder_climb_up_fast`: four rungs (its root rises
    // 429 in 0.47 s; ladder_climb_up: one rung, 110.6, in 0.30 s). Pressed again in the clip's last 10 frames (T1809, cond
    // 0xD7 AnimFramesRemaining_AtMost, chart variable 193; transition flags 1 | 4) the press is queued and the move
    // starts over from where she is when the clip ends; else its end is the rung's idle (T1806) [O-data].
    const auto fastUp = [&](int from) {
        s_.buttons.interact.take();
        s_.fastAgain = false;
        s_.climbFrom = s_.pos, s_.climbTo = rungPos(m, from - t_.ladderFastRungs, out), s_.climbYawFrom = s_.yaw, s_.climbYawTo = s_.yaw;
        s_.clip.clear();
        play("ladder_climb_up_fast", false);
    };
    const bool stickUp = glm::dot(vec3(move, 0), -out) > 0.5f && std::abs(glm::dot(move, vec2(std::sin(s_.yaw), -std::cos(s_.yaw)))) <= 0.5f;
    if (clip != "ladder_climb_up_fast") s_.fastAgain = false;
    // S1055, the state the presses are read in, is the rung-to-rung climb: a press in the middle of a rung goes on fast.
    if (!clipDone() && stickUp && rungAt(m, s_.pos.z) > t_.ladderFastRungs && anims_.find("ladder_climb_up_fast")) {
        if (clip == "ladder_climb_up" && (jumpPressed || s_.buttons.interact.buffered())) {
            fastUp(rungAt(m, s_.pos.z));
            return;
        }
        const anim::Clip* fast = clip == "ladder_climb_up_fast" ? anims_.find(clip) : nullptr;
        if (fast && s_.buttons.interact.buffered() && (fast->durationSeconds() - s_.clipTime) * 30.0 <= t_.ladderFastQueueFrames)
            s_.buttons.interact.take(), s_.fastAgain = true;
    }
    if (clip == "ladder_bad_attach_recover" || clip == "ladder_attach_M" || clip == "ladder_attach_ground_bottom" || clip == "ladder_attach_ground_top" ||
        clip == "ladder_climb_up" || clip == "ladder_climb_up_fast" || clip == "ladder_climb_down" || clip == "ladder_detach_ground_top" ||
        clip == "ladder_detach_ground_bottom" || clip == "ladder_jump_up_at_top" || clip == "ladder_settle_left" ||
        clip == "ladder_settle_right") {
        if (!warpStep(dt)) return;
        if (clip.starts_with("ladder_detach") || clip == "ladder_jump_up_at_top") {
            s_.ledge = -1;
            s_.regrabCooldown = 0.3f;
            if (clip == "ladder_jump_up_at_top" && !col_.groundProbe(s_.pos + vec3(0, 0, 50), 100)) { startFall(vec3(0)); return; }
            s_.state = State::Idle;
            play("ng_idle", true);
            return;
        }
        // the press queued in its last frames fires now (shortcut: not past the top, where the chart's 0x2B3 would have held it back)
        if (clip == "ladder_climb_up_fast" && s_.fastAgain && rungAt(m, s_.pos.z) > t_.ladderFastRungs) {
            fastUp(rungAt(m, s_.pos.z));
            return;
        }
        s_.fastAgain = false;
        play("ladder_idle", true);
    }
    const int r = rungAt(m, s_.pos.z);
    const auto start = [&](std::string_view c, vec3 to, float yawTo) {
        s_.climbFrom = s_.pos, s_.climbTo = to, s_.climbYawFrom = s_.yaw, s_.climbYawTo = yawTo;
        play(c, false);
    };
    if (clip == "ladder_reach_left" || clip == "ladder_reach_right") { // committed: across to the chosen ladder or hold
        advanceClip(dt);
        if (!clipDone()) return;
        const int to = s_.ledgeSeg;
        if (to < 0 || size_t(to) >= col_.markup.size()) { play("ladder_idle", true); return; }
        const auto& n = col_.markup[size_t(to)];
        if (n.type != 9) {
            if (!settleOnHold(to, clip == "ladder_reach_right" ? 1 : -1)) play("ladder_idle", true);
            return;
        }
        const vec3 o = ladderOut(n);
        s_.ledge = to;
        s_.climbNormal = o;
        start(clip == "ladder_reach_left" ? "ladder_settle_left" : "ladder_settle_right", rungPos(n, rungAt(n, s_.pos.z), o),
              s_.yaw + wrapAngle(yawOf(-xy(o)) - s_.yaw));
        return;
    }
    const vec2 right(std::sin(s_.yaw), -std::cos(s_.yaw));
    const float climb = glm::dot(vec3(move, 0), -out), lateral = glm::dot(move, right);
    const bool sideways = std::abs(lateral) > 0.5f && std::abs(lateral) > std::abs(climb);
    const bool up = !sideways && climb > 0.5f, down = !sideways && climb < -0.5f;
    const int side = lateral > 0 ? 1 : -1;
    if (up && r > t_.ladderFastRungs && (jumpPressed || s_.buttons.interact.buffered()) && anims_.find("ladder_climb_up_fast")) {
        fastUp(r);
        return;
    }
    if (jumpPressed && up) { // jump up, else nothing (no jump back, T1868)
        if (r > kJumpUpRung || col_.raycast(s_.pos, {0, 0, 1}, kJumpUpHeadroom)) return;
        s_.regrabCooldown = 0.3f;
        if (topClear(col_, m, s_.pos, out)) { // onto the floor at the top: the clip's root motion, its end on the floor
            vec3 to = s_.pos + rotYaw(s_.yaw, clipMove(anims_, "ladder_jump_up_at_top"));
            if (const auto g = col_.groundProbe(vec3(xy(to), m.points[0].z + 300.0f), 600.0f)) to.z = g->point.z;
            start("ladder_jump_up_at_top", to, s_.yaw);
            return;
        }
        // q23: from 63.21 over the attach point (+0x58 upOffset), its ledge target type 3 at it, coming down only (+0x2C flags bit
        // 0x80), from frame 0 (+0x20 startFrame) [O-data]
        JumpQuery q;
        q.start = s_.pos + vec3(0, 0, kLadderHands + 63.21f), q.root = q.start, q.hang = s_.pos + vec3(0, 0, kLadderHands);
        q.base = q.hang, q.attach = 9, q.record = JumpRecord::HangLadder, q.classify = true; // 0x2A9EC, +0x2C 0x18D0
        q.v = vec3(0, 0, kLadderJumpVz), q.dir = xy(-out), q.cone = glm::radians(90.0f), q.falling = true, q.minT = 0;
        const JumpTarget j = ledgeOnArc(q);
        s_.fallStartZ = s_.pos.z;
        play("ladder_jump_up", false);
        if (j.markup >= 0) {
            s_.ledge = j.markup, s_.ledgeSeg = j.seg, s_.ledgeT = j.t, s_.ledgeSide = j.side, s_.polePara = false;
            s_.state = State::HangJump;
            launchHangJump(kLadderJumpVz * 30.0f);
            return;
        }
        s_.ledge = -1;
        s_.state = State::Jump;
        s_.vel = vec3(0, 0, kLadderJumpVz * 30.0f);
        return;
    }
    if (jumpPressed) { // to the side (T1869 / T1870) or back (T1868), q22
        ladderLeap(sideways ? side : 2);
        return;
    }
    if (dropPressed) {
        s_.regrabCooldown = 0.3f;
        startFall(out * 100.0f);
        play("ladder_detach_drop", false);
        return;
    }
    // Leans: up on a blocked top rung (ladder_idle_to_jump_up_prepare / _prepare loop / _prepare_to_idle), to the side
    // (above), down on the lowest rung with no floor to step off onto (S1086 -> S1088 on LookaheadResult 642 rather than
    // 640: ladder_idle_to_jump_back_antic, the ladder_jump_back_prepare loop, released ladder_jump_back_antic_to_idle
    // [O-data; the clip of each state by name, I]).
    const vec3 offBottom = s_.pos + rotYaw(s_.yaw, clipMove(anims_, "ladder_detach_ground_bottom"));
    const bool bottomOpen = r >= lowestRung(m) && !col_.groundProbe(offBottom + vec3(0, 0, 150.0f), 300.0f);
    struct Lean { std::string_view in, loop, release; };
    const bool targeted = sideways && ladderJumpTarget(s_.pos + rotYaw(s_.yaw, clipMove(anims_, side > 0 ? "ladder_jump_right" : "ladder_jump_left")),
                                                       vec3(right * float(side) * (t_.ladderJumpOut / 30.0f), t_.ladderJumpVz / 30.0f),
                                                       right * float(side)).markup >= 0;
    const std::string sideLoop = std::string(side > 0 ? "ladder_jump_right_prepare" : "ladder_jump_left_prepare") + (targeted ? "" : "_untargeted");
    const Lean lean = up && r == 0 && !topClear(col_, m, s_.pos, out)
                          ? Lean{"ladder_idle_to_jump_up_prepare", "ladder_jump_up_prepare", "ladder_jump_up_prepare_to_idle"}
                      : down && bottomOpen ? Lean{"ladder_idle_to_jump_back_antic", "ladder_jump_back_prepare", "ladder_jump_back_antic_to_idle"}
                      : sideways           ? Lean{sideLoop, sideLoop, ""}
                                           : Lean{};
    // T1858/1859 allow a non-beam result: S614 routes a hold (class 618) to S599 via T842.
    // q90/91 sweep from the left/right arm, not the ladder centre (0x771830 JumpQuery_BuildArc).
    const auto reachTarget = [&]() -> int {
        if (const int ladder = adjacentLadder(side); ladder >= 0) return ladder;
        const auto* p = anims_.traversalQuery(side > 0 ? 91 : 90);
        const auto* c = anims_.find(s_.clip);
        if (!p || !c) return -1;
        const auto hand = anims_.boneAt(*c, s_.clipTime, p->bone), root = anims_.boneAt(*c, s_.clipTime, 0);
        if (!hand || !root) return -1;
        const auto hit = markupSearch(*p, false, s_.yaw, true, rotYaw(s_.yaw, *hand - *root));
        if (!hit.known || hit.target.markup < 0) return -1;
        const auto type = col_.markup[size_t(hit.target.markup)].type;
        return type >= 16 && type <= 20 ? hit.target.markup : -1;
    };
    if (sideways && !clip.starts_with("ladder_jump_")) {
        if (const int to = reachTarget(); to >= 0) {
            s_.ledgeSeg = to;
            play(side > 0 ? "ladder_reach_right" : "ladder_reach_left", false);
            return;
        }
    }
    const bool leaning = clip == "ladder_idle_to_jump_up_prepare" || clip == "ladder_jump_up_prepare" ||
                         clip == "ladder_idle_to_jump_back_antic" || clip == "ladder_jump_back_prepare" ||
                         (clip.starts_with("ladder_jump_") && clip.find("_prepare") != std::string::npos && clip.find("up") == std::string::npos);
    if (!lean.loop.empty()) {
        if (clip != lean.in && clip != lean.loop) play(lean.in, lean.in == lean.loop);
        else if (clip == lean.in && clip != lean.loop && clipDone()) play(lean.loop, true);
        advanceClip(dt);
        return;
    }
    if (leaning || ((clip == "ladder_jump_up_prepare_to_idle" || clip == "ladder_jump_back_antic_to_idle") && !clipDone())) {
        if (leaning) {
            const bool sideLean = clip.find("_left_") != std::string::npos || clip.find("_right_") != std::string::npos;
            if (sideLean) { play("ladder_idle", true); s_.pos = rungPos(m, r, out); return; } // no clip back from a side lean
            play(clip.find("back") != std::string::npos ? "ladder_jump_back_antic_to_idle" : "ladder_jump_up_prepare_to_idle", false);
        }
        advanceClip(dt);
        return;
    }
    if (up) {
        if (r > 0) start("ladder_climb_up", rungPos(m, r - 1, out), s_.yaw);
        else start("ladder_detach_ground_top", s_.pos + rotYaw(s_.yaw, clipMove(anims_, "ladder_detach_ground_top")), s_.yaw);
        return;
    }
    if (down) {
        if (r < lowestRung(m)) start("ladder_climb_down", rungPos(m, r + 1, out), s_.yaw);
        else start("ladder_detach_ground_bottom", offBottom, s_.yaw - kPi);
        return;
    }
    play("ladder_idle", true);
    advanceClip(dt);
    s_.pos = rungPos(m, r, out);
}

// On a pillar: climb up (pillar_climb_up), slide down (pillar_slide_down_start / _down / _stop), round the shaft
// (pillar_climb_right, mirrored to the left: requests 623 / 624 [O]), onto a perch on its top (pillar_detach_perch),
// off at its foot (pillar_detach_ground), jump back (pillar_jump_back), let go (pillar_detach_drop).
void Player::pillar(vec2 move, vec2 stick, bool jumpPressed, bool dropPressed, float dt) {
    if (s_.ledge < 0 || size_t(s_.ledge) >= col_.markup.size()) { startFall(s_.vel); return; }
    const auto& m = col_.markup[size_t(s_.ledge)];
    const vec3 axis(xy(m.points[0]), 0);
    const std::string clip = s_.clip;
    // Letting go (Crouch, S1194 pillar_detach_drop): tru.exe under Wine (w2/PillarJump21 chart/pillar b_letgo_*) plays the clip with its root motion and no
    // input for its 25 ticks, from the idle at any height alike: out 154.6 from the axis and 110.9 down (nothing of gravity), then the fall
    // begins from rest horizontally, the shaft's collision pushing her root out to 164 (its radius 101 + her 63) [O-runtime]. The old drop left her root
    // on the axis with the clip's pose still round the shaft and fell at 100 units/s sideways inside the column.
    const auto letGo = [&] {
        s_.savingGrab = 0;
        // The clip's way out is aligned to the shaft: Wine's root ends 154.6 out on the caverns pole (collision radius 53.6 in ours) and 193 on l1_baldrs_tomb 14 (radius ~88),
        // chart4 h_letgo_attach: the shaft's radius + 101 on both [I: two pillars; the radius read as the surface ours' rays meet at waist height]
        vec3 way = clipMove(anims_, "pillar_detach_drop");
        const vec2 flat = xy(rotYaw(s_.yaw, way));
        std::optional<vec2> endXY;
        if (glm::length(flat) > 1.0f) {
            const vec2 dir = flat / glm::length(flat);
            // The clip's way out against the shaft's radius (ours' rays at the waist): Wine ends 154.6 out on the caverns pole (ours' radius 53.6) and 192.8 on l1_baldrs_tomb 14
            // (77.7; chart4 h_letgo_attach, no push-out there). A line through those two points: 1.59 x radius + 69.4 [I: two pillars, no third to check the line]
            const auto ring = [&](float k) {
                const auto hit = col_.raycast(vec3(xy(axis) + dir * 500.0f, s_.pos.z + capHeight() * k), vec3(-dir, 0), 500.0f);
                return hit ? 500.0f - hit->t : 53.6f;
            };
            const float len = 1.59f * ring(0.5f) + 69.4f;
            const float scale = len / glm::length(vec2(way));
            way.x *= scale, way.y *= scale;
            endXY = xy(axis) + dir * len; // Wine measures the way out from the axis: her idle root is on it there, ours' is a few units off
        }
        s_.climbFrom = s_.pos, s_.climbTo = s_.pos + rotYaw(s_.yaw, way);
        if (endXY) s_.climbTo.x = endXY->x, s_.climbTo.y = endXY->y;
        s_.climbYawFrom = s_.climbYawTo = s_.yaw;
        const anim::Clip* c = anims_.find("pillar_detach_drop");
        // S1194 lasts 25 ticks in Wine (8 still, then 17 of motion) where the clip is shorter: the clip is stretched to fit [I: the motion's shape inside it]
        play("pillar_detach_drop", false, c ? float(c->durationSeconds()) / kPillarLetGoTime : 1.0f);
    };
    if (clip == "pillar_detach_drop") {
        if (!warpStep(dt)) return;
        startFall(vec3(0));
        // Wine's shaft collision pushes her root out to 164 (radius 101 + her 63) when the clip ends nearer, as on the caverns pole (154.6 -> 164, chart/pillar b_letgo_*);
        // ours' shaft is thinner (53.6 against 101) and pushes nothing, so the floor is applied here [I: not measured on a thinner pole; Baldr's tomb ended at 193, no push]
        if (const vec2 off = xy(s_.pos) - xy(axis); glm::length(off) > 1.0f && glm::length(off) < 164.0f) s_.pos += vec3(off / glm::length(off) * (164.0f - glm::length(off)), 0);
        // on Baldr's tomb she is 203.5 out at the first fall tick (Wine stays at 192.9): 10.5 further than the clip's end. Probably ours' column is wider than Wine's at that height and
        // this depenetrate pushes her [I: the step that adds it was not isolated]. Not clamped back: that would leave her capsule inside the column [open, see DISABLED_BaldrsTombLetGoEndsWhereWineDoes]
        s_.pos = depenetrate(s_.pos, t_.stepUp, false);
        // Not caught again on the way down: she still faces the shaft within its reach, and a catch at its foot put her back on it (Wine g_letgo_high: 236 down to the
        // floor, no catch; its plain falls past a pillar are not caught either, the saving grab needs Interact [O: batch 20]) [I: that rule ours does not have is the real fix]
        const auto ground = col_.raycast(s_.pos, {0, 0, -1}, 20000.0f);
        s_.regrabCooldown = ground ? std::sqrt(2.0f * ground->t / t_.gravity) + 0.1f : 1.0f;
        return;
    }
    // A bad attach (pillar_attach_air_bad): Interact recovers to the idle (T1987 -> S1202, no clip of its own), Crouch lets go
    // (T1994, pillar_detach_drop), the time running out falls (T1986 -> S1012) [O: chart].
    if (s_.savingGrab > 0) {
        s_.savingGrab = std::max(0.0f, s_.savingGrab - dt);
        if (s_.buttons.interact.buffered()) {
            s_.buttons.interact.take();
            s_.savingGrab = 0;
            play("pillar_idle", true);
        } else if (s_.savingGrab <= 0 || dropPressed) {
            letGo();
            return;
        } else {
            if (!clipDone()) warpStep(dt);
            return;
        }
    }
    // Faster with Interact (chart S1197 / S1198 -> S1197, T1980 / T1981: the press with the stick up; node 202 plays
    // `pillar_climb_up_fast_init` then `pillar_climb_up_fast`, or the fast clip again when either already plays): 151 up
    // in 5 frames, then 457 in 16 (a normal climb_up is 205 in 26). Needs the whole move's height under the top (the chart's
    // lookahead 641 / 642 on the top; shortcut: a press nearer the top is an ordinary climb). A press queued behind the
    // fast clip (T1981, flags 1) is not modelled [U: what tru.exe does with it, no Wine take].
    const auto fastClimb = [&](std::string_view c) {
        s_.climbFrom = s_.pos, s_.climbTo = vec3(xy(s_.pos), s_.pos.z + clipMove(anims_, c).z), s_.climbYawFrom = s_.yaw, s_.climbYawTo = s_.yaw;
        play(c, false);
    };
    if (clip == "pillar_climb_up_fast_init") {
        if (!warpStep(dt)) return;
        fastClimb("pillar_climb_up_fast");
        return;
    }
    // Wine (l4_temple 1194, chart/wine/pillar t1194_climb_up_t1; l3_caverns_start, w2/Batch20PolesLadders chart3): from the floor the attach carries her root
    // in a straight line at one speed to its place on the shaft (199 up, 200 along: 24.4 a 60 Hz tick each, 8.16 ticks = 0.136 s) and
    // she hangs there for the remaining 0.7 s of the clip. The clip's body hangs below its root, so a root that rose slowly over the
    // whole clip (the eased warp) left her legs under the floor for half a second [O-runtime; why 0.136 s: the alignment record's
    // end time, 0x43E480 AnimLayer_SetAlignTargetPosRot, not decoded].
    if (clip == "pillar_attach_ground") {
        advanceClip(dt);
        const float u = std::min(1.0f, float(s_.clipTime - s_.clipStart) / kPillarGroundAlign);
        s_.pos = glm::mix(s_.climbFrom, s_.climbTo, u);
        s_.yaw = s_.climbYawFrom + wrapAngle(s_.climbYawTo - s_.climbYawFrom) * u;
        if (!clipDone()) return;
        s_.pos = s_.climbTo, s_.yaw = s_.climbYawTo;
        play("pillar_idle", true);
    } else
    // Wine (chart2/pillar c_run_s560_j10): the air attach's S1187 carries her root toward the shaft for 10 ticks (201 -> 71 out, 17 up of its 57 [I: straight
    // line over 2/3 of the way]), then the idle state S1202 puts it on the axis at its height in one tick [O-runtime]; the clip's body is the idle's from there.
    if (clip == "pillar_attach_M") {
        advanceClip(dt);
        const float u = std::min(1.0f, float(s_.clipTime - s_.clipStart) / kPillarAirAlign);
        s_.pos = glm::mix(s_.climbFrom, s_.climbTo, u * kPillarAirAlignShare);
        s_.yaw = s_.climbYawFrom + wrapAngle(s_.climbYawTo - s_.climbYawFrom) * u;
        if (u < 1.0f) return;
        s_.pos = s_.climbTo, s_.yaw = s_.climbYawTo;
        play("pillar_idle", true);
    } else
    if (clip == "pillar_attach_perch" || clip == "pillar_climb_up" ||
        clip == "pillar_climb_up_fast" || clip == "pillar_detach_perch" || clip == "pillar_detach_ground") {
        if (!warpStep(dt)) return;
        if (clip == "pillar_detach_ground") {
            s_.state = State::Idle;
            s_.ledge = -1;
            s_.regrabCooldown = 0.3f;
            play("ng_idle", true);
            return;
        }
        if (clip == "pillar_detach_perch") {
            vec3 at{0};
            int seg = 0;
            float t = 0;
            const int p = perchOnTop(col_, m, at, seg, t);
            s_.state = State::Perch;
            s_.ledge = p, s_.ledgeSeg = seg, s_.ledgeT = t;
            play("perch_idle", true);
            return;
        }
        play("pillar_idle", true);
    }
    vec3 out = s_.climbNormal;
    if (jumpPressed) {
        // The stick's angle from straight out picks the jump (state S1213, conds 0x1A9 / 0x1AA in degrees): within 22
        // pillar_jump_forward, to 78 the same mirrored on the left, to 112 pillar_jump_right, to 155
        // pillar_jump_back_45R (left: mirrored), beyond or no stick pillar_jump_back (S1215) [O]; which side mirrors
        // is [I]. She leaves along the stick (no stick: straight out) at q48's speeds.
        const float mag = glm::length(move);
        const vec2 dir = mag > 0.5f ? move / mag : xy(out);
        const float a = glm::degrees(std::atan2(xy(out).x * dir.y - xy(out).y * dir.x, glm::dot(xy(out), dir)));
        const float deg = std::abs(a);
        const bool back = mag <= 0.5f || deg > 155.0f;
        // S1209 schedules q48 on entry (action 423, property 479=596).
        // Its base 1 is the live attachment on the shaft, not the top or
        // the ledgeT of a previous grip. A free jump overshoots low perches.
        s_.jumpAimed = false;
        if (const auto* q = anims_.traversalQuery(48)) {
            const auto hit = markupSearch(*q, false, yawOf(dir), mag > 0.5f, {}, -1, {}, SearchAttach{s_.ledge, 0, s_.pos});
            const auto& j = hit.target;
            if (hit.known && j.markup >= 0 && j.frames > 0 && col_.markup[size_t(j.markup)].type == 13) {
                s_.jumpQuery = 48;
                s_.aimMarkup = j.markup, s_.aimSeg = j.seg, s_.aimT = j.t, s_.aimSide = j.side;
                s_.aimPerch = s_.jumpAimed = true;
                s_.aimLeft = j.frames / 30.0f;
            }
        }
        // Her root is on the shaft's axis while the clips hold her body outside it (above). The flight starts outside
        // a solid shaft, where tru.exe's take-off clip has carried her [I: the distance is found on the collision:
        // rays from kPillarClear out back toward the axis at foot / waist / head height meet the shaft's surface on
        // the jump's side; her capsule starts just beyond it]. Without it the flight's sweep begins inside the column
        // and she drops back onto it (l1_baldrs_tomb pillar 14, l1_baldrs_sideroom's columns).
        constexpr float kPillarClear = 300.0f;
        const vec3 along(dir, 0);
        float clear = 0;
        for (const float h : {t_.radius, capHeight() * 0.5f, capHeight() - t_.radius})
            if (const auto hit = col_.raycast(s_.pos + vec3(0, 0, h) + along * kPillarClear, -along, kPillarClear))
                clear = std::max(clear, kPillarClear - hit->t + t_.radius + 1.0f);
        s_.pos += along * clear;
        s_.ledge = -1;
        s_.state = State::Jump;
        s_.vel = vec3(dir * kPillarJumpSpeed, kPillarJumpVz);
        if (s_.jumpAimed) reaimJump(0);
        s_.fallStartZ = s_.pos.z;
        s_.regrabCooldown = 0.3f;
        if (back) {
            play("pillar_jump_back", false); // its root turns her half round in the air
        } else {
            s_.yaw = yawOf(dir);
            play(deg <= 78.0f ? "pillar_jump_forward" : deg <= 112.0f ? "pillar_jump_right" : "pillar_jump_back_45R", false, 1, a > 22.0f);
        }
        return;
    }
    if (dropPressed) {
        // At the foot, after a slide, Crouch is the same state as Down there (S1192, request 163 = pillar_detach_ground: Wine b_letgo_slide_274 / 278 / 284,
        // the root going down to the floor 150 out in 24 ticks, turning half round) [O-runtime: after a slide; I: from any other idle at the foot]
        if (s_.pos.z <= pillarMinZ(m) + 1.0f) {
            s_.climbFrom = s_.pos, s_.climbTo = s_.pos + rotYaw(s_.yaw, clipMove(anims_, "pillar_detach_ground"));
            s_.climbYawFrom = s_.yaw, s_.climbYawTo = s_.yaw + kPi;
            play("pillar_detach_ground", false);
            return;
        }
        letGo();
        return;
    }
    // Screen-relative like tru.exe's stick quadrant (cond 0x195): up climbs, down slides, right / left go round
    // (Wine, l4_temple's fixed camera: W climbed whichever way she faced) [O].
    const float climb = stick.y, side = stick.x;
    const float maxZ = pillarMaxZ(m), minZ = pillarMinZ(m);
    // the clips at the measured rates: pillar_climb_up rises clipMove per clip, pillar_climb_right turns 1.19 in 0.7 s
    const anim::Clip* up = anims_.find("pillar_climb_up");
    const float kClimbRate = up ? float(up->durationSeconds()) * kPillarClimbSpeed / clipMove(anims_, "pillar_climb_up").z : 1.0f;
    constexpr float kRoundRate = kPillarRoundRate * 0.7f / 1.19f;
    const auto warp = [&](std::string_view c, vec3 to, float yawTo) {
        s_.climbFrom = s_.pos, s_.climbTo = to, s_.climbYawFrom = s_.yaw, s_.climbYawTo = yawTo;
        play(c, false, c == "pillar_climb_up" ? kClimbRate : 1.0f);
    };
    if (clip == "pillar_climb_right") { // round the shaft: the clip's root turn, Lara kept facing the axis
        s_.pos.z += advanceRoot(dt).z;
        out = -vec3(std::cos(s_.yaw), std::sin(s_.yaw), 0);
        s_.climbNormal = out;
        s_.pos = vec3(xy(axis), s_.pos.z);
        if (!clipDone()) return;
    }
    const bool sliding = clip == "pillar_slide_down_start" || clip == "pillar_slide_down" || clip == "pillar_slide_down_stop";
    if (sliding) {
        if (clip == "pillar_slide_down_stop") {
            if (!clipDone()) {
                s_.pos.z = std::max(minZ, s_.pos.z + advanceClip(dt).z);
                return;
            }
        } else {
            if (climb < -0.5f && s_.pos.z > minZ) {
                if (clip == "pillar_slide_down_start" && clipDone()) play("pillar_slide_down", true);
                if (s_.clip == "pillar_slide_down") { // the loop's speed is the code's, not its root motion (18.3 a frame)
                    const double t0 = clipBlend("", "pillar_slide_down").startSeconds; // the loop starts at its frame 3
                    const float v = s_.clipTime < t0 + kPillarSlideRamp ? kPillarSlideFirst : kPillarSlideSpeed;
                    advanceClip(dt);
                    s_.pos.z = std::max(minZ, s_.pos.z - v * dt);
                } else {
                    s_.pos.z = std::max(minZ, s_.pos.z + advanceClip(dt).z);
                }
            } else {
                play("pillar_slide_down_stop", false);
            }
            return;
        }
    }
    if (climb > 0.5f) {
        if (s_.buttons.interact.buffered() && anims_.find("pillar_climb_up_fast_init") && anims_.find("pillar_climb_up_fast") &&
            s_.pos.z + clipMove(anims_, "pillar_climb_up_fast_init").z + clipMove(anims_, "pillar_climb_up_fast").z < maxZ - 1.0f) {
            s_.buttons.interact.take();
            fastClimb("pillar_climb_up_fast_init");
            return;
        }
        if (s_.pos.z < maxZ - 1.0f) {
            warp("pillar_climb_up", vec3(xy(s_.pos), std::min(maxZ, s_.pos.z + clipMove(anims_, "pillar_climb_up").z)), s_.yaw);
            return;
        }
        vec3 at{0};
        int seg = 0;
        float t = 0;
        if (perchOnTop(col_, m, at, seg, t) >= 0) {
            warp("pillar_detach_perch", at, s_.yaw);
            return;
        }
    } else if (climb < -0.5f) {
        if (s_.pos.z > minZ + 1.0f) {
            play("pillar_slide_down_start", false);
            s_.pos.z = std::max(minZ, s_.pos.z + advanceClip(dt).z);
            return;
        }
        warp("pillar_detach_ground", s_.pos + rotYaw(s_.yaw, clipMove(anims_, "pillar_detach_ground")), s_.yaw + kPi);
        return;
    } else if (std::abs(side) > 0.5f) {
        play("pillar_climb_right", false, kRoundRate, side < 0);
        return;
    }
    play("pillar_idle", true);
    advanceClip(dt);
    s_.pos = vec3(xy(axis), s_.pos.z);
}

// Perch (13): a short segment to balance on, from the air or a standing jump next to it.
bool Player::tryPerch(bool fromAir) {
    if (s_.regrabCooldown > 0) return false;
    const bool targeted = fromAir && s_.jumpQuery == 48 && s_.jumpAimed && s_.aimMarkup >= 0;
    for (size_t li = 0; li < col_.markup.size(); ++li) {
        const auto& m = col_.markup[li];
        if (m.type != 13 || (targeted && s_.aimMarkup != int(li))) continue;
        for (size_t si = 0; si + 1 < m.points.size(); ++si) {
            const vec3 p0 = m.points[si], p1 = m.points[si + 1];
            const vec2 seg = xy(p1 - p0);
            const float len2 = glm::dot(seg, seg);
            if (len2 < 1e-4f) continue;
            const bool aimed = targeted || (fromAir && s_.jumpQuery == 102 && s_.jumpAimed && s_.aimMarkup == int(li));
            if (aimed && (s_.aimSeg != int(si) || s_.aimLeft > 1e-4f)) continue;
            const float u = aimed ? s_.aimT / std::sqrt(len2) : std::clamp(glm::dot(xy(s_.pos - p0), seg) / len2, 0.0f, 1.0f);
            const vec3 q = glm::mix(p0, p1, u);
            if (glm::length(xy(s_.pos - q)) > 90.0f || s_.pos.z < q.z - 600.0f || s_.pos.z > q.z + 200.0f) continue;
            const vec2 dir = seg / std::sqrt(len2);
            vec2 out(-dir.y, dir.x);
            if (glm::dot(xy(s_.pos - q), out) < 0) out = -out;
            s_.ledge = int(li), s_.ledgeSeg = int(si), s_.ledgeT = u * std::sqrt(len2);
            s_.pos = q;
            if (!aimed) s_.yaw = yawOf(-out); // PC S829 keeps the landing heading on a targeted jump
            s_.vel = vec3(0);
            s_.state = State::Perch;
            // S872 perch_attach_air_bad: the same saving grab (Player::badAttach) as the other holds [O: chart T1465 / T1466]
            const bool bad = fromAir && badAttach(q.z);
            s_.savingGrab = bad ? t_.savingGrabSeconds : 0.0f;
            play(fromAir ? (bad ? "perch_attach_air_bad" : "perch_attach_air") : "perch_attach_ground", false);
            return true;
        }
    }
    return false;
}

// On a perch: turn on the spot toward the stick (perch_turn_right_45 / _90 / _180, requests 668-670; to the left the
// same clips mirrored, requests 671-673 [O]; the angle bands are [I]), jump, step down onto a pillar under it
// (pillar_attach_perch), or drop. Jumps as lara.drm's chart [O]: with the stick (S849 T1484 -> S850, !cond 0x191 = 401)
// perch_jump_forward on query q37 (74.32 out + 42.54 up a 30 Hz frame from the root, cone 90, the ground jumps' class
// record but for one entry: 0x2A98C vs 0x2AB8C), re-aimed at a ledge its arc meets as the ground jumps (aimGroundJump),
// else the jump assist; without it (S848 -> S846 / S847) perch_jump_up on q36 (63.21 straight up), which comes back
// down onto the perch (tryPerch from the air).
void Player::perch(vec2 move, bool jumpPressed, bool dropPressed, float dt) {
    const std::string clip = s_.clip;
    // A bad attach: Interact recovers to the perch (T1466), the time running out falls (T1465 perch_detach_fall), Crouch drops.
    if (s_.savingGrab > 0) {
        s_.savingGrab = std::max(0.0f, s_.savingGrab - dt);
        if (s_.buttons.interact.buffered()) {
            s_.buttons.interact.take();
            s_.savingGrab = 0;
            play("perch_idle", true);
        } else if (s_.savingGrab <= 0 || dropPressed) {
            s_.savingGrab = 0;
            s_.ledge = -1;
            s_.regrabCooldown = 0.3f;
            startFall(vec3(0));
            play("perch_detach_drop", false);
            return;
        } else {
            if (!clipDone()) advanceClip(dt);
            return;
        }
    }
    if (clip.starts_with("perch_turn_right")) {
        advanceRoot(dt);
        if (!clipDone()) return;
        play("perch_idle", true);
    }
    if ((clip == "perch_attach_air" || clip == "perch_attach_ground") && !clipDone()) {
        advanceClip(dt);
        return;
    }
    if (jumpPressed) {
        const bool stick = glm::length(move) > 0.5f;
        s_.jumpQuery = stick ? 37 : 36;
        s_.fallStartZ = s_.pos.z;
        if (stick) {
            if (const auto* p = anims_.traversalQuery(37)) {
                const auto found = markupSearch(*p, false, yawOf(move), true);
                const auto& j = found.target;
                if (j.markup >= 0 && col_.markup[size_t(j.markup)].type == 1) {
                    // S850 holds the result over request 663's root motion. With the
                    // old free jump the wall probe took over one tick before the grip.
                    s_.ledge = j.markup, s_.ledgeSeg = j.seg, s_.ledgeT = j.t, s_.ledgeSide = j.side;
                    s_.aimFlags = found.flags, s_.aimClass = found.cls, s_.polePara = false;
                    s_.state = State::HangJump;
                    s_.vel = vec3(0);
                    s_.yaw = yawOf(move);
                    play("perch_jump_forward", false);
                    s_.pos += advanceRoot(dt); // request 663 already moves on its first tick
                    return;
                }
            }
        }
        s_.ledge = -1;
        s_.state = State::Jump;
        if (stick) {
            s_.vel = forward() * (74.32f * 30.0f) + vec3(0, 0, 42.54f * 30.0f);
            s_.jumpAimed = aimGroundJump({74.32f, 42.54f}, 0.0f, false, glm::radians(90.0f));
            play("perch_jump_forward", false);
        } else {
            s_.vel = vec3(0, 0, 63.21f * 30.0f);
            play("perch_jump_up", false);
        }
        return;
    }
    if (dropPressed) {
        for (size_t i = 0; i < col_.markup.size(); ++i) { // a pillar under the perch: down onto its top
            const auto& p = col_.markup[i];
            vec3 at{0};
            int seg = 0;
            float t = 0;
            if (p.type != 15 || p.points.size() < 2 || perchOnTop(col_, p, at, seg, t) != s_.ledge) continue;
            const vec3 out = -forward();
            s_.ledge = int(i);
            s_.climbNormal = out;
            s_.climbFrom = s_.pos, s_.climbYawFrom = s_.climbYawTo = s_.yaw;
            s_.climbTo = vec3(xy(p.points[0]), std::max(pillarMinZ(p), s_.pos.z + clipMove(anims_, "pillar_attach_perch").z));
            s_.state = State::Pillar;
            play("pillar_attach_perch", false);
            return;
        }
        s_.ledge = -1;
        startFall(vec3(0));
        play("perch_detach_drop", false);
        return;
    }
    const float a = glm::length(move) > 0.5f ? wrapAngle(yawOf(move) - s_.yaw) : 0.0f;
    if (std::abs(a) > 0.4f) {
        const float m = std::abs(a);
        play(m < 1.18f ? "perch_turn_right_45" : m < 2.36f ? "perch_turn_right_90" : "perch_turn_right_180", false, 1, m < 2.36f && a > 0);
        return;
    }
    play("perch_idle", true);
    advanceClip(dt);
}

namespace {
// Ledge (markup 1) segment helpers (x/y geometry, as Player.cpp's).
vec2 ledgeDir(const collision::Markup& m, int seg) {
    const vec2 d = xy(m.points[size_t(seg) + 1] - m.points[size_t(seg)]);
    const float l = glm::length(d);
    return l > 1e-4f ? d / l : vec2(1, 0);
}
float ledgeLen(const collision::Markup& m, int seg) { return glm::length(xy(m.points[size_t(seg) + 1] - m.points[size_t(seg)])); }
vec3 ledgePoint(const collision::Markup& m, int seg, float t) {
    const float len = ledgeLen(m, seg);
    return glm::mix(m.points[size_t(seg)], m.points[size_t(seg) + 1], len > 1e-4f ? t / len : 0.0f);
}
bool ledgeMove(const collision::Markup& m, int& seg, float& t, float ds) { // true if it stopped at an end
    t += ds;
    while (t > ledgeLen(m, seg) && size_t(seg) + 2 < m.points.size()) t -= ledgeLen(m, seg++);
    while (t < 0 && seg > 0) t += ledgeLen(m, --seg);
    const float len = ledgeLen(m, seg);
    const bool end = t < 0 || t > len;
    t = std::clamp(t, 0.0f, len);
    return end;
}
// The wall-hug shelf test, tru.exe 0x74B920 WallHug_ShelfClass with lara.drm player data [O]: in the segment frame (0x737D60 Markup_GetSegmentFrame: X = the
// horizontal of p[i] - p[i+1], Z up, Y = Z x X) rays at +0x6F0 markupMoveVector = 252 above the line from +0x6E8 clearanceRayBack = 100 on the hang
// side toward -Y (the ledge's top, the left normal of p[i] -> p[i+1]) must hit a wall within +0x6EA clearanceRayOver = 139 behind the
// line but not within +0x71C shelfDepth = 88.496, and floor must lie 30 below to 40 above the line 88.496 behind it (0x72BAE0 Ledge_FloorWithinClearanceBand).
constexpr float kShelfRayZ = 252.0f, kShelfRayBack = 100.0f, kShelfWall = 139.0f, kShelfDepth = 88.496f;
// Stepping onto a shelf: within 30 vertically and 200 horizontally of the ledge, the stick along it (query 96's rule
// 0x2BD80) [O]; "along" as within 45 degrees of the line is [I].
constexpr float kHugReachZ = 30.0f, kHugReach = 200.0f;
} // namespace

// 0x74B920 WallHug_ShelfClass's answer: 0 no wall within 139 over the top, 2 a wall within 88.496 or no floor at ledge height there, 1 the
// shelf [O: decomp, disasm 0x74B920 WallHug_ShelfClass..0x74BB3C].
int Player::shelfClass(int markup, int seg, float t) const {
    const auto& m = col_.markup[size_t(markup)];
    const vec2 d = ledgeDir(m, seg);
    const vec3 shelf(-d.y, d.x, 0), q = ledgePoint(m, seg, t);
    const vec3 from = q - shelf * kShelfRayBack + vec3(0, 0, kShelfRayZ);
    const auto wall = col_.raycast(from, shelf, kShelfRayBack + kShelfWall);
    if (!wall) return 0;
    if (wall->t <= kShelfRayBack + kShelfDepth) return 2;
    const auto floor = col_.raycast(q + shelf * kShelfDepth + vec3(0, 0, kShelfRayZ), vec3(0, 0, -1), kShelfRayZ + 30.0f);
    const float dz = floor ? floor->point.z - q.z : -30.0f;
    return dz > -30.0f && dz < 40.0f ? 1 : 2;
}
bool Player::shelfAt(int markup, int seg, float t) const { return shelfClass(markup, seg, t) == 1; }

// Walking onto a shelf along it: bbeam_walk_turn180 (request 193) turns her back to the wall, Wall_Hug_Idle (1421)
// [O: the chart's S11 / S61 / S63 / S64 -> S1249 -> S1235]. She stands kShelfDepth in from the line [I].
bool Player::tryWallHug(vec2 move) {
    const float mag = glm::length(move);
    if (s_.regrabCooldown > 0 || mag < 0.1f) return false;
    const vec2 md = move / mag;
    for (size_t li = 0; li < col_.markup.size(); ++li) {
        const auto& m = col_.markup[li];
        if (m.type != 1) continue;
        for (int si = 0; size_t(si) + 1 < m.points.size(); ++si) {
            const vec2 d = ledgeDir(m, si);
            if (std::abs(glm::dot(md, d)) < 0.7f) continue;
            const float u = glm::dot(xy(s_.pos - m.points[size_t(si)]), d), len = ledgeLen(m, si);
            if ((u < 0 && glm::dot(md, d) < 0) || (u > len && glm::dot(md, d) > 0)) continue; // walking away from its end
            const float t = std::clamp(u, 0.0f, len);
            const vec3 q = ledgePoint(m, si, t);
            if (std::abs(q.z - s_.pos.z) > kHugReachZ || glm::length(xy(q - s_.pos)) > kHugReach || !shelfAt(int(li), si, t)) continue;
            const vec3 shelf(-d.y, d.x, 0);
            s_.ledge = int(li), s_.ledgeSeg = si, s_.ledgeT = t;
            s_.climbFrom = s_.pos, s_.climbTo = q + shelf * kShelfDepth;
            s_.climbYawFrom = s_.yaw, s_.climbYawTo = s_.yaw + wrapAngle(yawOf(-xy(shelf)) - s_.yaw);
            s_.vel = vec3(0);
            s_.state = State::WallHug;
            play("bbeam_walk_turn180", false);
            return true;
        }
    }
    return false;
}

// S439 T697 -> S1251 names graph node 175, not pattern 175 (a forward beam flip).
// Native 1/7 selects the brace; 1/100 and 1/101 test the vertex turn (0x752790 -> 0x723540).
void Player::startHangToWallHug() {
    const auto& m = col_.markup[size_t(s_.ledge)];
    const vec2 d = ledgeDir(m, s_.ledgeSeg);
    const vec3 shelf(-d.y, d.x, 0), q = ledgePoint(m, s_.ledgeSeg, s_.ledgeT);
    s_.climbFrom = s_.pos, s_.climbTo = q + shelf * kShelfDepth;
    s_.climbYawFrom = s_.yaw, s_.climbYawTo = s_.yaw + wrapAngle(yawOf(-xy(shelf)) - s_.yaw);
    s_.vel = vec3(0);
    s_.state = State::WallHug;
    const int seg = s_.ledgeSeg;
    const float length = ledgeLen(m, seg);
    const int joint = s_.ledgeT < 0.05f * length ? seg : s_.ledgeT > 0.95f * length ? seg + 1 : -1;
    float turn = 0;
    if (joint > 0 && size_t(joint + 1) < m.points.size()) {
        const vec2 a = ledgeDir(m, joint - 1), b = ledgeDir(m, joint);
        turn = a.x * b.y - a.y * b.x;
    }
    constexpr float threshold = 0.8660254f; // sin(60 degrees)
    const bool free = hangFree();
    if (turn < -threshold)
        play(free ? "Wall_Hug_Ledge_Unbraced_Pullup_concave_90" : "Wall_Hug_Ledge_Braced_Pullup_concave_90", false);
    else if (turn > threshold)
        play(free ? "Wall_Hug_Ledge_Unbraced_Pullup_convex_90" : "Wall_Hug_Ledge_Braced_Pullup_convex_90", false);
    else
        play(free ? "Wall_Hug_Ledge_Unbraced_Pullup" : "Wall_Hug_Ledge_Braced_Pullup", false);
}

// Climbing out of the water onto a higher ledge: the chart's S237 plays swim_climbout_A (request 890: the grab, no root
// motion) -> swim_climbout_B (889: the hang, a loop) -> swim_climbout_C (888: up and in, root 123.2 forward and 172.8
// up) when the ledge point is 90 or more over her root (cond 0x32F, 0x756FF0 Player_GetClimbOutTargetHeight against player data +0x138 climbOutMinHeight = 90; under it
// the single swim_climbout, request 891) [O: lara.drm chart, requests, clips]. The target is the swim markup query's
// ledgegrab (cond 0x262 = 610). tru.exe under Wine (2026-11-20, l2_cliffclimb ledge 936, treading 180..214 out facing
// it, Forward held; w2/WineCheck10/a, c, d): requests 890 -> 889 -> 888, her heading set square to the ledge, carried to
// the hang 61..63 out during _A, _C ending 62 in from the line at its height, still facing the wall [O-runtime]. Not
// decoded: the query's reach and its point rule (from 30 / 50 / 64 / 72 along it attached at 79.0, never inside the
// notch at 48..80; from 90 / 110 at 93.9 / 109.1) [U]. Ours: the nearest ledge point within kLedgeOutReach of her root,
// she on its hang side facing it within 45 degrees, 90..kLedgeOutHigh over her root (the line point over her root [I:
// 0x756FF0 Player_GetClimbOutTargetHeight's reference points], the upper bound and the 45 degrees [I]); her heading square to it, carried linearly over
// _A into the hang, put so that _C from its start frame ends 62 in; one _B cycle [I: cond 0xDA].
constexpr float kLedgeOutReach = 250.0f; // [I] tru.exe attached from 214 out
constexpr float kLedgeOutIn = 62.0f;     // [O-runtime] her root's distance in from the line after _C
constexpr float kLedgeOutHigh = 500.0f;  // [I] the band's top: 936 lies 94..464 over a treading root as the swell runs
bool Player::tryClimbOutToLedge(float dt) {
    const anim::Clip* c = anims_.find("swim_climbout_C");
    const bool high = c && anims_.find("swim_climbout_A") && anims_.find("swim_climbout_B");
    const auto* low = anims_.find("swim_climbout");
    if (!high && !low) return false;
    const vec2 fwd = xy(forward());
    int bestL = -1, bestS = 0;
    // PC S242 at l1_kraken_entrance 186 starts 298 units from the line.
    constexpr float lowReach = 300.0f;
    float bestT = 0, bestD = std::max(kLedgeOutReach, lowReach);
    for (size_t li = 0; li < col_.markup.size(); ++li) {
        const auto& m = col_.markup[li];
        if (m.type != 1) continue;
        for (int si = 0; size_t(si) + 1 < m.points.size(); ++si) {
            const vec2 d = ledgeDir(m, si), in(-d.y, d.x);
            if (glm::dot(fwd, in) < std::cos(glm::radians(45.0f))) continue;
            const float len = ledgeLen(m, si);
            const float t = std::clamp(glm::dot(xy(s_.pos - m.points[size_t(si)]), d), 0.0f, len);
            const vec3 q = ledgePoint(m, si, t);
            const float h = q.z - s_.pos.z, side = glm::dot(xy(q - s_.pos), in), dist = glm::length(xy(q - s_.pos));
            if (h < t_.swimSurfaceDepth || h > kLedgeOutHigh || side <= 0 || dist >= bestD) continue;
            if (h < 90.0f ? !low || dist >= lowReach : !high || dist >= kLedgeOutReach) continue;
            bestL = int(li), bestS = si, bestT = t, bestD = dist;
        }
    }
    if (bestL < 0) return false;
    const auto& m = col_.markup[size_t(bestL)];
    const vec2 d = ledgeDir(m, bestS), in(-d.y, d.x);
    const vec3 q = ledgePoint(m, bestS, bestT);
    s_.climbFrom = s_.pos;
    if (q.z - s_.pos.z < 90.0f) {
        // S242, request 891. The root lands 95 units in, with the hands on
        // the lip at frames 6..16. Blend the approach during the clip lead.
        s_.climbTo = q + vec3(in * 95.0f, 0);
        s_.climbYawFrom = s_.yaw;
        s_.climbYawTo = yawOf(in);
        s_.climbWarp = true;
        s_.vel = vec3(0);
        s_.state = State::SwimClimbOut;
        play("swim_climbout", false);
        lowClimbStep(dt);
        return true;
    }
    const double start = clipBlend("swim_climbout_B", "swim_climbout_C").startSeconds;
    const vec3 cRoot = rootTranslation(*c, c->durationSeconds(), false) - rootTranslation(*c, start, false);
    const float cIn = -cRoot.y, cUp = cRoot.z; // model -Y is ahead
    s_.climbTo = q + vec3(in * (kLedgeOutIn - cIn), -cUp);
    s_.yaw = yawOf(in);
    s_.vel = vec3(0);
    s_.state = State::SwimClimbOut;
    play("swim_climbout_A", false);
    return true;
}

namespace {
// Corners [O: lara.drm chart S1236 / S1237 T2076 / T2078 / T2079 / T2081; tru.exe 0x764AA0 PSCCF_AttachAngleAtLeast -> 0x733E00 WallHug_CornerAngle (the angle,
// radians x 57.29578) compared by 0x783BD0 ChartCond_CompareFloat (mode 1: >=, mode 2: <=)]: while shimmying with the stick held, a corner
// angle of 70..110 plays Wall_Hug_Shimmy_to_Concave_left_* (request 1400), 250..290 Wall_Hug_Shimmy_to_Convex_left_*
// (1399); the right-hand shimmy's transitions carry flag 2 (mirrored [I]). Ours measures the angle on the wall side
// between the segment she leaves and the one she goes onto (a straight line 180, a 90 degree inside corner 90, an
// outside one 270) [I: 0x733E00 WallHug_CornerAngle takes it from the lookahead's point, 0x74BCF0 Ledge_WallHugShelfLookahead not decoded].
constexpr float kConcaveLo = 70.0f, kConcaveHi = 110.0f, kConvexLo = 250.0f, kConvexHi = 290.0f;
// The clip of the request's three (blended by the angle in the original) nearest to the corner: concave _70 / _90 /
// _110 at that angle, convex at 360 minus it (Convex_left_70 turns 55 degrees, _110 35: a 290 / 250 corner) [O: clip
// root yaws; I: nearest instead of blended].
std::string cornerClip(float angle) {
    const bool concave = angle < 180.0f;
    const float a = concave ? angle : 360.0f - angle;
    const int n = a < 80.0f ? 70 : a > 100.0f ? 110 : 90;
    return std::string(concave ? "Wall_Hug_Shimmy_to_Concave_left_" : "Wall_Hug_Shimmy_to_Convex_left_") + std::to_string(n);
}
// Jumps off the wall hug [O: lara.drm chart S1232 T2070 / T2066 / T2067 -> S272 Wall_Hug_Jump_Forward (1416), S273
// Wall_Hug_jump_left (1410), S274 the same with property 201 (mirrored: right); all under S275, whose jump query is
// q68 (prop 541): from the attach point (+0xCA0, +0xCC attachFlag 1) 63.21 out along the jump, 74.32 that way + 42.54 up a 30 Hz
// frame, cone 90, +0x28 unk28 20, +0x2C 0x1850 (the ledge classes), class record 0x2A9EC, target types 1 from that start
// and 3 from 505.7 over it (+0x8C targetTypeOffsets); then S289 flies her onto what it met. Jump with the stick neutral or back
// (T2060: not MoveDir 410 / 412 / 413) -> S1261 (query q55, prop 546: straight up 50.82 a frame from the attach
// point, frames 1..17, cone 180, +0x28 -1, +0x2C 0x38A0 (coming down), record 0x2A9EC, types 1 / 3 at 0 / 505.7)
// -> S1258 Wall_hug_Jump_Up_Twist (1403: up 63, a 150 degree turn) -> S1256 in the air onto the target; with none
// (T2056, JumpTargetSameAsAttached 0) S1257 bbeam_somersault_forward (161, property 425 = 0: no root motion [I]) back
// to Wall_Hug_Idle.] Ours: the stick's dominant axis relative to her picks the way [I: MoveDir 426 / 427 / 428].
constexpr float kHugQueryOut = 63.21f, kHugQueryHang = 505.7f, kTwistFrames = 17.0f;
// Drop to water [O: chart T2069 c66:1 (input 0x32) + c32d:1 -> S1270 Wall_Hug_Drop_to_Water (1377, mirrored) -> S1012
// (the fall); c32d = tru.exe 0x7420D0 Player_WallHugWaterBelow: a ray from 15 (+0x72C waterProbeHeight) over her root and 47.41 (+0x730 waterProbeForward) in front of it down
// 632.11 (+0x734 waterProbeDepth) whose first hit is water]. c66 as the drop button is [I].
constexpr float kDropProbeUp = 15.0f, kDropProbeOut = 47.408f, kDropProbeDown = 632.111f;
} // namespace

// The decoded jump queries off the wall hug from the attach point (the ledge point she is at): way 0 forward (out
// from the wall), +1 left, -1 right (q68), 2 the twist up (q55).
Player::JumpQuery Player::wallHugQuery(int way) const {
    const auto& m = col_.markup[size_t(s_.ledge)];
    const vec3 at = ledgePoint(m, s_.ledgeSeg, s_.ledgeT);
    const vec2 f = xy(forward()), left = xy(rotYaw(s_.yaw, vec3(1, 0, 0)));
    JumpQuery q;
    q.base = at, q.attach = 1, q.record = JumpRecord::HangLadder;
    if (way == 2) {
        q.start = q.root = at, q.hang = at + vec3(0, 0, kHugQueryHang);
        q.v = vec3(0, 0, 50.82f), q.dir = f, q.cone = kPi, q.frames = kTwistFrames, q.minDist = -1, q.falling = true;
        return q;
    }
    const vec2 dir = way == 0 ? f : left * float(way);
    q.start = q.root = at + vec3(dir * kHugQueryOut, 0), q.hang = q.start + vec3(0, 0, kHugQueryHang);
    q.v = vec3(dir * (t_.wallHugJumpOut / 30.0f), t_.wallHugJumpVz / 30.0f), q.dir = dir, q.cone = glm::radians(90.0f);
    q.classify = true;
    return q;
}

void Player::wallHugJump(vec2 move) {
    const float mag = glm::length(move);
    const vec2 f = xy(forward()), left = xy(rotYaw(s_.yaw, vec3(1, 0, 0)));
    const float fw = mag > 0.5f ? glm::dot(move, f) / mag : 0.0f, lf = mag > 0.5f ? glm::dot(move, left) / mag : 0.0f;
    const int way = std::abs(lf) > 0.5f && std::abs(lf) >= fw ? (lf > 0 ? 1 : -1) : fw > 0.5f ? 0 : 2;
    // q55's class record also accepts horizontal poles. The ledge-only sweep can
    // otherwise twist her back onto the adjacent shelf under a passing pole.
    if (way == 2) {
        if (const auto* up = anims_.traversalQuery(55); up &&
            jumpToPole(markupSearch(*up, false, s_.yaw, false), 55, "Wall_hug_Jump_Up_Twist")) return;
    }
    const JumpTarget j = ledgeOnArc(wallHugQuery(way));
    if (way == 2 && j.markup < 0) { // nothing to catch: the somersault on the spot
        play("bbeam_somersault_forward", false);
        return;
    }
    s_.fallStartZ = s_.pos.z;
    s_.regrabCooldown = 0.3f;
    play(way == 2 ? "Wall_hug_Jump_Up_Twist" : way == 0 ? "Wall_Hug_Jump_Forward" : "Wall_Hug_jump_left", false, 1, way == -1);
    if (j.markup >= 0) { // the take-off clip (root motion, turn), then the flight aimed at its hang (State::HangJump)
        // S1258 -> S1256: pattern 1403 starts at 4 - 4, not key 4. Skipping
        // the first four keys loses 60 degrees of the twist before take-off.
        if (way == 2) s_.clipTime = s_.clipStart = 0;
        s_.ledge = j.markup, s_.ledgeSeg = j.seg, s_.ledgeT = j.t, s_.ledgeSide = j.side, s_.polePara = false;
        s_.state = State::HangJump;
        s_.vel = vec3(0);
        return;
    }
    // the free leap at q68's launch after the take-off clip (State::Jump)
    const vec2 dir = way == 0 ? f : left * float(way);
    s_.ledge = -1;
    s_.state = State::Jump;
    s_.vel = vec3(dir * t_.wallHugJumpOut, t_.wallHugJumpVz);
}

// Water within the drop probe's reach under the point in front of her, the probe meeting nothing solid first.
bool Player::wallHugWaterBelow() const {
    const vec3 p = s_.pos + forward() * kDropProbeOut + vec3(0, 0, kDropProbeUp);
    float surf = -1e30f;
    for (const auto& w : col_.markup) {
        if (w.type != 10 || w.points.size() < 2) continue;
        const float z = waterSurface(w, xy(p), waveSeconds_);
        if (z <= p.z && z >= p.z - kDropProbeDown && z > surf && insideWater(w, vec3(xy(p), z - 1.0f))) surf = z;
    }
    return surf > -1e29f && !col_.raycast(p, vec3(0, 0, -1), p.z - surf);
}

// Back to the wall on a shelf: shuffle along it (Wall_Hug_Shimmy_Left, request 1402; to the right mirrored [I: the
// chart's two shimmy states differ only in property 201]), round its corners, walk off where the shelf ends
// (Wall_Hug_Walk_Off, 1378, mirrored) [O], jump (wallHugJump), drop into water below.
void Player::wallHug(vec2 move, bool jumpPressed, bool dropPressed, float dt) {
    if (s_.ledge < 0 || size_t(s_.ledge) >= col_.markup.size()) { startFall(s_.vel); return; }
    const auto& m = col_.markup[size_t(s_.ledge)];
    const std::string clip = s_.clip;
    const float mag = glm::length(move);
    const float left = mag > 0.5f ? glm::dot(move, xy(rotYaw(s_.yaw, vec3(1, 0, 0)))) / mag : 0.0f; // model +X = her left
    // A live save made mid-pull on older builds finishes its saved flip and warp.
    if (clip == "bbeam_walk_turn180" || clip == "bbeam_flip_foward" || clip.starts_with("Wall_Hug_Ledge_")) {
        if (!warpStep(dt)) return;
        play("Wall_Hug_Idle", true);
    } else if (clip.starts_with("Wall_Hug_Shimmy_to_")) { // round a corner: the clip carries her onto the next segment
        if (!warpStep(dt)) return;
        if (std::abs(left) > 0.5f) play("Wall_Hug_Shimmy_Left", true, 1, left < 0);
        else play("Wall_Hug_Idle", true);
        return;
    } else if (clip == "bbeam_somersault_forward") {
        advanceClip(dt);
        if (!clipDone()) return;
        play("Wall_Hug_Idle", true);
        return;
    } else if (clip == "Wall_Hug_Drop_to_Water") {
        s_.pos += advanceRoot(dt);
        if (!clipDone()) return;
        s_.ledge = -1;
        s_.regrabCooldown = 0.4f;
        startFall(vec3(0));
        return;
    } else if (clip == "Wall_Hug_Walk_Off") {
        s_.pos += advanceRoot(dt);
        if (!clipDone()) return;
        s_.state = State::Idle;
        s_.ledge = -1;
        play("ng_idle", true);
        return;
    }
    if (jumpPressed) {
        wallHugJump(move);
        return;
    }
    if (dropPressed && wallHugWaterBelow()) {
        play("Wall_Hug_Drop_to_Water", false, 1, true);
        return;
    }
    if (std::abs(left) > 0.5f) {
        play("Wall_Hug_Shimmy_Left", true, 1, left < 0);
        const vec3 d = rotYaw(s_.yaw, advanceClip(dt));
        const float ds = glm::dot(xy(d), ledgeDir(m, s_.ledgeSeg));
        if (wallHugCorner(ds)) return;
        int seg = s_.ledgeSeg;
        float t = s_.ledgeT;
        if (ledgeMove(m, seg, t, ds) || !shelfAt(s_.ledge, seg, t)) {
            s_.regrabCooldown = 0.5f;
            play("Wall_Hug_Walk_Off", false, 1, left > 0); // it walks off to her right
            return;
        }
        s_.ledgeSeg = seg, s_.ledgeT = t;
    } else {
        play("Wall_Hug_Idle", true);
        advanceClip(dt);
    }
    const vec2 dir = ledgeDir(m, s_.ledgeSeg);
    const vec3 shelf(-dir.y, dir.x, 0);
    s_.pos = ledgePoint(m, s_.ledgeSeg, s_.ledgeT) + shelf * kShelfDepth;
    s_.yaw = yawOf(-xy(shelf));
}

// Shimmying `ds` along the segment toward a joint whose corner angle lies in a band: the corner clip from where her
// path round it starts. Her stand line (kShelfDepth in from each segment) turns at the point D tan(phi / 2) before
// the joint (phi the turn toward the wall, D = kShelfDepth); the clip carries her from s before that point on the
// segment she leaves to s past it on the next, s such that the chord between them is the clip's own travel [I: the
// clip's root motion is off in the original (property 425 = 0) and the lookahead's trigger point is not decoded].
bool Player::wallHugCorner(float ds) {
    const auto& m = col_.markup[size_t(s_.ledge)];
    const bool fwd = ds > 0;
    const int segA = s_.ledgeSeg, segB = fwd ? segA + 1 : segA - 1;
    if (ds == 0 || segB < 0 || size_t(segB) + 1 >= m.points.size()) return false;
    const float lenA = ledgeLen(m, segA), lenB = ledgeLen(m, segB);
    if (lenA < 1.0f || lenB < 1.0f) return false;
    const vec2 ta = ledgeDir(m, segA) * (fwd ? 1.0f : -1.0f), tb = ledgeDir(m, segB) * (fwd ? 1.0f : -1.0f);
    // the turn toward the wall: the wall lies left of p[i] -> p[i+1], so right of her travel when going backward
    const float phi = std::atan2(ta.x * tb.y - ta.y * tb.x, glm::dot(ta, tb)) * (fwd ? 1.0f : -1.0f);
    const float angle = 180.0f + glm::degrees(phi);
    if (!((angle >= kConcaveLo && angle <= kConcaveHi) || (angle >= kConvexLo && angle <= kConvexHi))) return false;
    const std::string clip = cornerClip(angle);
    const float chord = glm::length(xy(clipMove(anims_, clip)));
    const float turn = kShelfDepth * std::tan(0.5f * phi), s = chord / (2.0f * std::cos(0.5f * std::abs(phi)));
    const float startA = std::clamp(-turn - s, -lenA, 0.0f); // from the joint along her travel (<= 0: before it)
    const float endB = std::clamp(turn + s, 0.0f, lenB);      // past the joint on the next segment
    const float toJoint = fwd ? lenA - s_.ledgeT : s_.ledgeT;
    if (toJoint - std::abs(ds) > -startA) return false; // not there yet
    const float tB = fwd ? endB : lenB - endB;
    if (!shelfAt(s_.ledge, segB, tB)) return false;
    const vec2 dB = ledgeDir(m, segB);
    const vec3 shelfB(-dB.y, dB.x, 0);
    s_.climbFrom = s_.pos, s_.climbYawFrom = s_.yaw;
    s_.climbTo = ledgePoint(m, segB, tB) + shelfB * kShelfDepth;
    s_.climbYawTo = s_.yaw + wrapAngle(yawOf(-xy(shelfB)) - s_.yaw);
    s_.ledgeSeg = segB, s_.ledgeT = tB;
    play(clip, false, 1, !fwd);
    return true;
}

namespace {
// Rail distances are fully 3D (unlike the mostly-horizontal ledge helpers in Player.cpp).
float railLen(const collision::Markup& m, int seg) { return glm::length(m.points[size_t(seg) + 1] - m.points[size_t(seg)]); }
vec3 railDir(const collision::Markup& m, int seg) {
    const vec3 d = m.points[size_t(seg) + 1] - m.points[size_t(seg)];
    const float l = glm::length(d);
    return l > 1e-4f ? d / l : vec3(1, 0, 0);
}
vec3 railPoint(const collision::Markup& m, int seg, float t) {
    const float len = railLen(m, seg);
    return glm::mix(m.points[size_t(seg)], m.points[size_t(seg) + 1], len > 1e-4f ? t / len : 0.0f);
}
bool moveRail(const collision::Markup& m, int& seg, float& t, float ds) {
    t += ds;
    while (t > railLen(m, seg) && size_t(seg) + 2 < m.points.size()) t -= railLen(m, seg++);
    while (t < 0 && seg > 0) t += railLen(m, --seg);
    const float len = railLen(m, seg);
    const bool end = t < 0 || t > len;
    t = std::clamp(t, 0.0f, len);
    return end;
}
} // namespace

// Rail slide (markup 8): attach near the line and follow it downhill. Reach and heading tolerance are [I].
bool Player::tryRail(bool fromAir) {
    if (s_.regrabCooldown > 0 || (fromAir && s_.vel.z > 0)) return false;
    int best = -1, bestSeg = 0;
    float bestT = 0, bestSide = 1, bestDist = fromAir ? 160.0f : 120.0f; // [I]
    vec3 bestQ(0), bestDirection(0);
    for (size_t li = 0; li < col_.markup.size(); ++li) {
        const auto& m = col_.markup[li];
        if (m.type != 8 || m.points.size() < 2) continue;
        for (int si = 0; size_t(si) + 1 < m.points.size(); ++si) {
            const vec3 segment = railDir(m, si);
            const float side = m.points[size_t(si) + 1].z <= m.points[size_t(si)].z ? 1.0f : -1.0f;
            const vec3 direction = segment * side;
            if (!fromAir && glm::dot(forward(), unitXY(direction, vec3(1, 0, 0))) < 0.5f) continue;
            const float len = railLen(m, si);
            if (len < 1e-4f) continue;
            const float projected = glm::dot(s_.pos - m.points[size_t(si)], segment);
            // The slide follows the supporting face (PC 0x7402A1, slopeSlideKind). [I] Do not let the
            // air-attach radius pull her back up a rail once she has passed its downhill end.
            if (fromAir && (side > 0 ? projected > len : projected < 0)) continue;
            const float t = std::clamp(projected, 0.0f, len);
            const vec3 q = railPoint(m, si, t), delta = s_.pos - q;
            const float dist = glm::length(delta);
            if (dist < bestDist) {
                bestDist = dist, best = int(li), bestSeg = si, bestT = t, bestSide = side, bestQ = q, bestDirection = direction;
            }
        }
    }
    if (best < 0) return false;
    s_.ledge = best, s_.ledgeSeg = bestSeg, s_.ledgeT = bestT, s_.ledgeSide = bestSide;
    s_.pos = bestQ;
    s_.yaw = yawOf(xy(bestDirection));
    s_.vel = bestDirection * std::max(0.0f, glm::dot(s_.vel, bestDirection));
    s_.state = State::RailSlide;
    s_.fallStartZ = s_.pos.z;
    play("slope_slidefront", true); // [I] original slide clip; lara.drm has no rail-specific clip name
    return true;
}

void Player::rail(bool jumpPressed, bool dropPressed, float dt) {
    if (s_.ledge < 0 || size_t(s_.ledge) >= col_.markup.size()) { startFall(s_.vel); return; }
    const auto& m = col_.markup[size_t(s_.ledge)];
    if (m.type != 8 || s_.ledgeSeg < 0 || size_t(s_.ledgeSeg) + 1 >= m.points.size()) { startFall(s_.vel); return; }
    const vec3 direction = railDir(m, s_.ledgeSeg) * s_.ledgeSide;
    advanceClip(dt);
    s_.fallStartZ = s_.pos.z; // the slide itself is not a damaging fall
    if (jumpPressed) { // [I] jump keeps rail momentum and adds the normal standing-jump vertical speed
        s_.ledge = -1;
        s_.regrabCooldown = 0.3f;
        s_.vel += vec3(0, 0, t_.jumpVz);
        s_.state = State::Jump;
        s_.fallStartZ = s_.pos.z;
        play("NG_InAir_Feet_Forward_stage1", false);
        return;
    }
    if (dropPressed) { // [I] drop lets go with the current rail velocity
        s_.regrabCooldown = 0.4f;
        startFall(s_.vel);
        return;
    }
    // Tangential gravity: downhill accelerates, uphill decelerates, level rail preserves speed.
    const float speed = std::max(0.0f, glm::dot(s_.vel, direction) - t_.gravity * direction.z * dt);
    s_.vel = direction * speed;
    const bool end = moveRail(m, s_.ledgeSeg, s_.ledgeT, speed * dt);
    s_.pos = railPoint(m, s_.ledgeSeg, s_.ledgeT);
    s_.yaw = yawOf(xy(direction));
    if (end) { // [I] detach with a short regrab cooldown; normal collision handles the floor or the drop
        s_.regrabCooldown = 0.4f;
        startFall(s_.vel);
    }
}

} // namespace ou::game
