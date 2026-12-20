// Grapple: throw at a *_ei_grapple_* anchor (World::grappleTarget selects it); roped she stands, walks and jumps on
// the ground, off an edge or into a gap she hangs on the rope: a rope-constrained pendulum driven by tru.exe's swing
// law (0x746F60 PlayerGrapple_UpdateFreeSwing: the stick along her facing pushes her the way she is moving), Interact + forward / back climbs the
// rope, left / right turns her; Jump leaps off. Feet on a wall it becomes a rappel (Interact + forward / back, run
// along the wall with left / right, Jump leaps left / right / back off it; 0x745FA0 PlayerGrapple_UpdateWallRappel), and from the ground a sideways
// start runs onto the anchor's wall.
// The rope bends round geometry and straightens again as tru.exe's (wrapRope: 0x6C8840 GrappleRope_UpdatePerFrame per frame -> 0x6C5490 GrappleRope_WrapBends); it
// swings her on its last bend. Overhangs: off a wall that recedes below her feet she drops into a free swing, and
// climbing the rope beside a wall below the pivot she gets onto it (PlayerSC_Grapple::OverhangDetected 0x73AB70 PlayerSC_Grapple_OverhangDetected).
// The original runs the swing on a [GrappleRope] rigid body held by a rope joint; ours too, on Jolt (physics::stepRopeSwing).
#include "game/Game.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>

namespace ou::game {

namespace {
vec2 xy(vec3 v) { return {v.x, v.y}; }
float yawOf(vec2 d) { return std::atan2(d.y, d.x); }
constexpr float kHandZ = 400.0f; // rope attaches this far above the root [I]
constexpr float kBodyZ = 325.7f, kBodyRadius = 30.0f; // the rope body: at her root segment (below), a radius-30 sphere
// Rope inputs and swing law [O lara.drm player data, read by tru.exe 0x746F60 PlayerGrapple_UpdateFreeSwing (hanging free) / 0x745FA0 PlayerGrapple_UpdateWallRappel (on a wall) /
// 0x73C640 PlayerGrapple_JumpOff (jump-offs); per 30 Hz frame in the data, per second here]. Stick: dead below +0x9C8 ropeStickDeadZone, "along her facing"
// = |cos| of its angle from her facing over 1 - sin(+0x9CC unk9CC = 12.5 deg), climbing / turning over 1 - sin(32.5 deg).
constexpr float kStickDead = 0.35f, kPumpAxis = 0.78356f, kClimbAxis = 0.46270f;
constexpr float kPumpHold = 10.0f / 30.0f;   // +0x9D8 swingDriveHoldFrames: the swing stays driven this long after the stick leaves the axis
constexpr float kPumpBackCut = 150.0f / 30.0f; // +0x9DC swingStopFrames: the stick held back this long stops driving it
constexpr float kRopeShort = 948.16693f, kRopeLong = 2844.50073f; // +0x8E4 ropeShortLength / +0x8E8 ropeLongLength: the force table's rope lengths
// Drive acceleration along her facing by free rope length (0 -> short, short -> long, long -> longest), units/frame^2:
// moving forward +0xA10.. / moving backward +0xA18..
constexpr float kPumpFwd[3][2] = {{3.00253f, 3.16056f}, {3.00253f, 3.16056f}, {4.26675f, 4.42478f}};
constexpr float kPumpBack[3][2] = {{3.00253f, 3.00253f}, {3.31858f, 3.47661f}, {4.42478f, 4.74083f}};
constexpr float kWallRun[3][2] = {{1.89633f, 2.52845f}, {3.16056f, 3.95070f}, {5.53097f, 6.32111f}}; // on a wall, x the stick sideways: +0x95C..
constexpr float kWallMaxAngle = 0.9599311f, kWallMaxSpeed = 97.97725f * 30.0f; // +0x944 rappelWalkMaxAngle = 55 deg, +0x940
// A force table's value for the free rope length `len` of a rope `longest` long, units/s^2.
float ropeTable(const float (&tab)[3][2], float len, float longest) {
    const int seg = len < kRopeShort ? 0 : len < kRopeLong ? 1 : 2;
    const float lo = seg == 0 ? 0.0f : seg == 1 ? kRopeShort : kRopeLong, hi = seg == 0 ? kRopeShort : seg == 1 ? kRopeLong : std::max(longest, kRopeLong + 1.0f);
    return glm::mix(tab[seg][0], tab[seg][1], std::clamp((len - lo) / (hi - lo), 0.0f, 1.0f)) * 900.0f;
}
constexpr float kSwingMaxAngle = 0.7853982f; // +0xA04 swingMaxAngle = 45 deg from straight down: beyond it, going out, no drive but a brake
constexpr float kClimbLockAngle = 0.6981317f; // +0x9EC ropeClimbParam2 = 40 deg: no rope climbing swung out farther
constexpr float kOverBrake = 2.5f, kRestBrake = 1.0f, kSideBrake = 3.5f; // +0xA08 swingOverBrake / +0x9E0 swingOutBrake / +0xA0C ropeSideBrake: forces per velocity
constexpr float kBodyMass = 55.0f;  // +0x8D8 ropeBodyMass: the rope body's mass (0x72EA00 PlayerSC_EnterGrappleSwing -> 0x6A48B0 Rope_CreateBodyAtTarget -> 0x6A4570 Rope_CreateBody); the brakes divide by it
constexpr float kBodyDamp = 0.022f; // +0x8DC ropeBodyDamping: the body's own damping (0x4D8D00 RigidBody_SetLinearDamping), per frame [I time base]
// Hanging on the rope the body falls at +0x8D4 ropeGravity = 8.5 units / frame^2: world gravity 3 (0x496360 Physics_InitWorld) plus the
// force -(8.5 - 3) x mass that 0x745D70 Grapple_UpdateSupportForces (chart action 712) adds each frame (states whose bool property 0x2DA
// is set instead get +3 x mass, no gravity: not taken [I]). Under Wine (l3_chapel ring 4744, free decay) the swing fits 7813 units/s^2.
constexpr float kRopeGravity = 8.5f * 900.0f;
constexpr float kFreeMaxSpeed = 379.26675f * 30.0f;                         // +0xA00
constexpr float kFreeAscend = 23.70417f * 30.0f, kFreeDescend = 41.08723f * 30.0f; // +0x9E4 ropeClimbParam0 / +0x9E8 ropeClimbParam1, x stick
// Her body after the rope's length (the hang, below): spring-damper stiffness paying out / taking in, damping ratio [O Wine fit].
constexpr float kRopeFollowOut = 8.75f, kRopeFollowIn = 11.0f, kRopeFollowZeta = 1.5f;
constexpr float kWallAscend = 34.76612f * 30.0f, kWallDescend = 44.24779f * 30.0f; // +0x924 rappelAscendSpeed / +0x928 rappelDescendSpeed, x stick
constexpr float kTurnRate = 3.5f * 30.0f * 0.017453292f, kTurnRamp = 50.0f / 30.0f; // +0x9F4 ropeTurnRate deg / frame, eased in over +0x9FC ropeTurnTime frames
// Jump-offs (state chart S406 / S322 / S327 / S326, property 710 = 734 / 730 / 731): hanging free max(+0xA48 rappelJumpoffParams, +0xA50 ropeFreeJumpKeep x
// her horizontal speed) along her facing and max(+0xA4C ropeFreeJumpUp, +0xA54 ropeFreeJumpKeepUp x her vertical speed) up; off a wall to its left /
// right +0x994 wallJumpParams along it, +0x998 wallJumpSideUp up; back off it +0x9A4 wallJumpBackOut out, +0x9A8 wallJumpBackUp up.
constexpr float kFreeJumpFwd = 63.21113f * 30.0f, kFreeJumpUp = 47.40834f * 30.0f, kFreeJumpKeep = 0.45f, kFreeJumpKeepUp = 0.85f;
constexpr float kWallJumpSide = 45.82807f * 30.0f, kWallJumpBack = 53.72946f * 30.0f, kWallJumpUp = 44.24779f * 30.0f;
constexpr float kHangClear = 316.0f; // her jump becomes a hang with no floor this near under her feet [I: 0x739D70 PlayerSC_Grapple::GroundDetected not decoded; over a standing jump's 202]
constexpr float kRopedWalk = 300.0f; // roped on the ground she moves in the ordinary ground set (chart S705 / S722) [I speed]
// Wine, l3_main_hall ring 4089, Up held from the roped stand (chart S725, ticks 136..176): 285 units in 16 ticks (17.8 a tick, 1070 units/s) once
// under way, then over the ledge into the hang S382 (tick ~176) [O runtime: GrappleVisual14-wine/out/s4-cam-t*.txt, positions read at the pause ticks
// 124 / 140 / 156]; ours a fixed 1070 units/s with the stick over 0.7 (ng_run), a walk below [I: no ramp].
constexpr float kRopedRun = 1070.0f, kRopedRunAfter = 0.25f;
// The roped stick jump (chart S752 combat_jumpf_takeoff, T1363 at its end -> S753 combat_jumpf_inair_grapple_attached,
// T1387 -> the hang). tru.exe under Wine (chart/wine/grapple/chapel_swing_jump_off_birth_hp, l3_chapel column top, Up +
// Jump at tick 204, 60 Hz): S752 runs her on level (z -3139.53 throughout, past the column's edge) at 797 + 5650 t
// units/s up to 1408 (23.47 a tick: the clip's root, 46.94 a 30 Hz frame) and launches on its 14th tick with 1043.0 along
// her facing and 1441.2 up (the standing jump's) [O Wine fit]; S753 becomes the hang once she has come down 80 below the
// launch (FallDistance 0x1E >= 80 in T1387; Wine: 90.9 under it, the tick after 62.6), on the rope then as long as her
// distance [O Wine].
constexpr float kTakeoffTime = 14.0f / 60.0f, kTakeoffV0 = 797.0f, kTakeoffAcc = 5650.0f, kTakeoffSpeed = 46.94f * 30.0f;
constexpr float kRopedJumpSpeed = 1043.0f, kRopedHangFall = 80.0f;
// The throw from the ground (upper-body chart, g_grapple +0x160 anim table): S70 plays g_grapple pattern P3 lara_equip at
// rate 2.197 (its event 0x3A at frame 0 posts 0x104: the grapple targets), S72 the lara_target0..8 aim grid until 0x6C8B50 Projectile_UpdateState_guess
// Projectile_UpdateState case 2 launches the hook (0x6C85C0 Grapple_LaunchHook: Projectile_Create at g_grapple +0xFC = 1580.28
// units / frame toward the target [I time base: per 30 Hz frame, as the rest of the data]), S78 the lara_idle0..8 grid
// holding the rope once it holds. The main chart stands her in S723 grapple_idle meanwhile. Under Wine (l3_chapel ring 4744,
// rope 3149): press at tick 12, S72 at 19, attached at 30 (60 Hz); with the hook's 4 ticks of flight the aim lasts 7 [O, fitted].
constexpr float kEquipRate = 2.197f, kAimTime = 7.0f / 60.0f, kHookSpeed = 1580.28f * 30.0f;
constexpr const char* kUpperEquip = "g_grapple:lara_equip";
constexpr const char* kUpperAim = "g_grapple:lara_target4";  // the aim grid's middle cell [I: the grid is not blended by aim]
constexpr const char* kUpperHold = "g_grapple:lara_idle4";   // the holding grid's middle cell [I]
// The hook leaving her hand plays the recoil reaction on her second animation layer: 0x6C85C0 Grapple_LaunchHook calls
// 0x6F1030 Instance_PlaySecondaryAnimRequest(player, player data +0x89C = request 1478) -> lara.drm reaction_grapple_fire_recoil
// (0.4 s). Letting go of the rope sends the upper-body chart event 271 (T141 from S72 / S74 / S76..S78) into S73 lara_unequip
// (g_grapple anim 11, 0.267 s), then S0. Ours lays both over the upper body like the throw's clips [I: layer masks and
// fades; the unequip's pattern rate (1) and which of our release paths post event 271].
constexpr const char* kRecoil = "reaction_grapple_fire_recoil";
constexpr const char* kUpperUnequip = "g_grapple:lara_unequip";
// One-shot clips the hang plays out before going on: the swing's turning points (S400 / S401 / S403), the climb's stops.
bool ropeOneShot(std::string_view c) {
    return c == "grapple_rappel_free_swing_forward_end" || c == "grapple_rappel_free_swing_backward_end" ||
           c == "grapple_rappel_free_ascend_stop" || c == "grapple_rappel_free_descend_stop" || c == "grapple_rappel_free_descend_start";
}
constexpr float kTugTime = 0.215f;   // one tug per Interact press (Wine: the pull state lasts 0.2 .. 0.215 s however long E is held)
constexpr float kSteep = 0.35f;  // |normal.z| of a wall Lara can rappel on (as free climbing)
constexpr float kWallRunSpeed = 700.0f, kWallRunLift = 350.0f; // sideways start from the ground [I]
constexpr float kWallReach = 400.0f;     // ground start: the anchor's wall within this of Lara's capsule [I]
bool wallLand(std::string_view c) {
    return c.starts_with("grapple_rappel_wall_land") || c.starts_with("ng_ground_to_wallrun") || c == "grapple_rappel_free_overhang_ascend";
}
bool overhangDrop(std::string_view c) { return c.starts_with("grapple_rappel_overhang_descend"); }
// Rope bends [O tru.exe]: segments are tested shortened at both ends by min(9.4815, 0.45 x length) (0x6B2CC0 GrappleRope_TestSegmentTrimmed), a
// new bend sits 7.90125 off the surface it touched, none within 15.8 (sqrt 249.719, 0x6A50B0 GrappleRope_IsBendPointFree) of another; a clear
// bend slides toward its neighbours' line by 15 x the clear ticks (15..200) and goes once nearer than that (0x6B3570 RopeBend_UpdateAndRepin).
constexpr float kRopeTrim = 9.481501f, kBendRadius = 4.74075f, kBendLift = 7.90125f, kBendApart2 = 249.719f;
// OverhangDetected [O lara.drm player data]: on a wall, nothing within +0x984 overhangWallDepth (553.1) into it +0x980 grappleOverhangParams (-110.6) below
// her feet; hanging free, a wall within +0xA44 overhangHangWallDist (63.2) at +0xA40 carrierVelocity (316.1) over her root, 60..120 degrees from up, whose
// lip is more than 158.025 under the pivot.
constexpr float kOverhangDrop = -110.6195f, kOverhangReach = 553.0974f, kOverhangUp = 316.0556f, kOverhangNear = 63.2111f;

// 0x6991C0 filters the terrain groups. 0x78C600 uses the closest pair on the
// rope and the triangle edge, with the normal facing out of the triangle.
std::optional<collision::Hit> ropeEdgeContact(const collision::CollisionMesh& mesh, vec3 a, vec3 b, float radius, int32_t uid) {
    std::optional<collision::Hit> best;
    for (auto h : mesh.overlapCapsule(a, b, radius)) {
        const auto* moving = h.dynamic >= 0 ? &mesh.dynamics[size_t(h.dynamic)] : nullptr;
        if (moving && moving->id == uid) continue;
        const auto& body = moving ? *moving->shape : mesh;
        if (body.faces[h.face].rays & collision::kSkipPlayerRays) continue;
        // shortcut: the native BVH visits faces in a different order. Prefer the nearer contact until
        // the original face order for simultaneous hits is known.
        const float distance = glm::distance(a, h.point);
        if (best && best->t <= distance) continue;
        vec3 normal = body.faceNormal(h.face);
        if (moving) normal = glm::mat3(moving->transform) * normal;
        if (h.t * h.t < std::numeric_limits<float>::epsilon()) h.normal = normal;
        else if (glm::dot(h.normal, normal) < 0) h.normal = -h.normal;
        h.t = distance;
        best = h;
    }
    return best;
}

// The rope segment a -> b (shortened as above) runs into geometry; the grapple target's own body never counts. `solids`:
// object collision met by the rope only (Player::setRopeSolids). `on` = the object hit (0: the terrain).
struct RopeContact { collision::Hit hit; int32_t on = 0; };
std::optional<RopeContact> ropeHit(const collision::CollisionMesh& col, const std::vector<collision::Dynamic>* solids,
                                   vec3 a, vec3 b, int32_t uid, float radius = 0) {
    vec3 d = b - a;
    const float len = glm::length(d);
    if (len < 1e-3f) return std::nullopt;
    d /= len;
    const float trim = radius > 0 ? 0 : std::min(kRopeTrim, 0.45f * len);
    const vec3 from = a + d * trim;
    auto h = radius > 0 ? ropeEdgeContact(col, a, b, radius, uid) : col.raycast(from, d, len - 2 * trim);
    // A hook can start inside its own housing. In that case the first ray
    // hit says nothing about the rest of the line. Test the trimmed capsule
    // with the target excluded so the rope can still wrap over a lip.
    if (h && h->dynamic >= 0 && col.dynamics[size_t(h->dynamic)].id == uid)
        h = ropeEdgeContact(col, from, b - d * trim, kBendRadius, uid);
    std::optional<RopeContact> best;
    if (h) best = RopeContact{*h, h->dynamic >= 0 ? col.dynamics[size_t(h->dynamic)].id : 0};
    if (solids)
        for (const auto& s : *solids) {
            if (!s.shape || s.id == uid) continue;
            const glm::mat4 inv = glm::inverse(s.transform);
            const vec3 local = vec3(inv * glm::vec4(from, 1));
            auto sh = radius > 0 ? ropeEdgeContact(*s.shape, local, local + glm::mat3(inv) * (b - a), radius, uid)
                                 : s.shape->raycast(local, glm::mat3(inv) * d, best ? best->hit.t : len - 2 * trim);
            if (!sh || (best && sh->t >= best->hit.t)) continue;
            sh->point = vec3(s.transform * glm::vec4(sh->point, 1)), sh->normal = glm::mat3(s.transform) * sh->normal, sh->dynamic = -1;
            best = RopeContact{*sh, s.id};
        }
    return best;
}

// 0x6B1B10, 0x6B1CC0: shorten both arms around the bend, then sweep from
// each end toward the opposite arm. At a corner both faces guide the rope.
std::optional<RopeContact> bendContact(const collision::CollisionMesh& col, const std::vector<collision::Dynamic>* solids,
                                      vec3 a, vec3 bend, vec3 b, int32_t uid) {
    const vec3 line = b - a;
    const float l2 = glm::dot(line, line);
    if (!(l2 > 1e-6f)) return std::nullopt;
    const vec3 off = a + line * (glm::dot(bend - a, line) / l2) - bend;
    const float scale = std::min(1.0f, 15.8025f / std::max(1e-5f, glm::length(off)));
    a = glm::mix(bend, a, scale);
    b = glm::mix(bend, b, scale);
    const auto fan = [&](vec3 from, vec3 end) -> std::optional<RopeContact> {
        const float span = glm::distance(bend, end);
        if (!std::isfinite(span)) return std::nullopt;
        const int steps = 1 + int(std::min(span / (2 * kBendRadius), 512.0f));
        for (int i = 0; i <= steps; ++i)
            if (auto h = ropeHit(col, solids, from, glm::mix(bend, end, float(i) / float(steps)), uid, kBendRadius)) return h;
        return std::nullopt;
    };
    auto first = fan(a, b);
    const auto last = fan(b, a);
    if (!first) return last;
    if (last && first->on == last->on) {
        auto& h = first->hit;
        h.point = last->hit.point - h.normal * glm::dot(last->hit.point - h.point, h.normal);
        h.normal = (h.normal + last->hit.normal) * 0.5f;
    }
    return first;
}
} // namespace

// Seconds from the press to the hook holding: equip, aim, the hook's flight from her hand.
static float throwTime(const AnimLibrary& anims, const PlayerState& s, float* equip = nullptr, float* fly = nullptr) {
    // [O Wine: S70 lasts 7 ticks (l3_chapel and l3_main_hall throws, 60 Hz)]; lara_equip's 0.167 s at rate 2.197 ends ours after 4.6 [U]
    const anim::Clip* c = anims.find(kUpperEquip);
    const float e = c ? float(c->durationSeconds()) / kEquipRate : 7.0f / 60.0f;
    const float f = glm::distance(s.grappleAnchor, s.pos + vec3(0, 0, kHandZ)) / kHookSpeed;
    if (equip) *equip = e;
    if (fly) *fly = f;
    return e + kAimTime + f;
}

vec3 Player::hookAt() const {
    if (s_.state != State::GrappleThrow) return s_.grappleAnchor;
    float fly = 0;
    const float t0 = throwTime(anims_, s_, nullptr, &fly) - fly;
    return glm::mix(s_.pos + vec3(0, 0, kHandZ), s_.grappleAnchor, std::clamp((s_.flight - t0) / std::max(fly, 1e-4f), 0.0f, 1.0f));
}

// The g_grapple clips are 3 x 3 grids (rows up / level / down, columns left / ahead / right) blended by where the anchor lies from her hand
// [I: the cells' angles, +-90 deg across and +75 / -60 deg up / down, from where the clips put the hands]; `mid` is the middle cell.
Player::UpperClip Player::aimGrid(const char* prefix, const char* mid, double t, float w) const {
    const anim::Clip* c = anims_.find(mid);
    UpperClip u{c, c ? std::fmod(t, c->durationSeconds()) : 0.0, w};
    const vec3 d = s_.grappleAnchor - (s_.pos + vec3(0, 0, kHandZ));
    const float side = std::remainder(std::atan2(d.y, d.x) - s_.yaw, 6.2831853f), up = std::atan2(d.z, glm::length(xy(d)));
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 3; ++k) u.cell[r][k] = anims_.find(prefix + std::to_string(r * 3 + k));
    u.grid = u.cell[1][1] != nullptr;
    u.col = 1, u.colB = side >= 0 ? 0 : 2, u.u = std::clamp(std::abs(side) / glm::radians(90.0f), 0.0f, 1.0f);
    u.rowB = up >= 0 ? 0 : 2, u.v = std::clamp(up >= 0 ? up / glm::radians(75.0f) : -up / glm::radians(60.0f), 0.0f, 1.0f);
    return u;
}

Player::UpperClip Player::grappleUpper() const {
    const auto oneShot = [&](float t, const char* name) -> UpperClip {
        const anim::Clip* c = t >= 0 ? anims_.find(name) : nullptr;
        if (!c || t >= c->durationSeconds()) return {};
        return {c, double(t), std::clamp(float(std::min(double(t), c->durationSeconds() - t)) / 0.1f, 0.0f, 1.0f)}; // [I] 0.1 s fades
    };
    if (auto u = oneShot(s_.grappleRecoil, kRecoil); u.clip) return u.additive = true, u; // 181 of 226 channels keyed: as a full pose she stood in the T-pose
    if (const auto u = oneShot(s_.grappleUnequip, kUpperUnequip); u.clip) return u;
    if (!s_.grappleUid) return {};
    if (s_.state == State::GrappleThrow) {
        float equip = 0;
        throwTime(anims_, s_, &equip);
        const float w = std::min(1.0f, s_.flight / 0.1f); // [I] fade in
        if (s_.flight < equip) return {anims_.find(kUpperEquip), double(s_.flight) * kEquipRate, w};
        return aimGrid("g_grapple:lara_target", kUpperAim, std::fmod(double(s_.flight - equip), 1e9), w);
    }
    if ((s_.state == State::GrappleSwing || s_.state == State::GrapplePull) &&
        (s_.clip.starts_with("grapple_idle") || s_.clip == "ng_walk" || s_.clip == "ng_run" || s_.clip == "combat_runback")) { // roped on the ground (S78)
        return aimGrid("g_grapple:lara_idle", kUpperHold, s_.clipTime, 1.0f);
    }
    return {};
}

// Where the grapple device hangs, against tru.exe under Wine (l3_main_hall ring 4089 thrown from the ground, 60 Hz; the g_grapple
// instance's +0x20 position against her segment matrices each tick): at the hip (marker 9: 44.3 from segment 3) from the
// press through S70's equip (+0..+6), in her hand (marker 30: 40.3 from segment 80) from S72's aim (+7) through the hook's
// flight, and back at the hip 9 ticks after the upper body takes up the rope (S78 at +17, the hip at +26). Ours keys the
// same phases: from the end of our equip (shorter than S70: throwTime) to 9 ticks after the hold. Standing on the
// rope, swinging, letting go and falling it stays at the hip [O]. [U] what moves it back in tru.exe (the marker switch
// itself was not traced); [I] the in-air throw and pull targets (Mounted) follow the same window.
bool Player::grappleInHand() const {
    constexpr float kStowAfterHold = 9.0f / 60.0f;
    if (!s_.grappleUid) return false;
    if (s_.state == State::GrappleThrow) {
        float equip = 0;
        throwTime(anims_, s_, &equip);
        return s_.flight >= equip;
    }
    if (s_.grappleRecoil < 0) return false; // the recoil clock runs from the hook's launch; the rope held `fly` after it
    float fly = 0;
    throwTime(anims_, s_, nullptr, &fly);
    return s_.grappleRecoil < fly + kStowAfterHold;
}

void Player::advanceGrappleUpper(float dt) {
    for (float* t : {&s_.grappleRecoil, &s_.grappleUnequip})
        if (*t >= 0 && (*t += dt) > 1.0f) *t = -1; // both clips are under 0.5 s
}

const glm::mat4* Player::ropeBody(int32_t uid) const {
    for (const auto& d : col_.dynamics)
        if (d.id == uid) return &d.transform;
    if (ropeSolids_)
        for (const auto& d : *ropeSolids_)
            if (d.id == uid) return &d.transform;
    return nullptr;
}

bool Player::ropeTugging() const { return s_.state == State::GrappleSwing && s_.grappleUid && s_.clip.starts_with("grapple_pull_") && s_.flight > 0; }

vec3 ropePivot(const PlayerState& s) { return s.ropeBends ? s.ropeBend[s.ropeBends - 1u] : s.grappleAnchor; }

// 0x72D4F0 PSCCF_Grapple_BeyondEdge. 0x72D5A0 reads the player's instance
// position, 0x72D5CC the last bend body (or the hook if there is no bend).
bool grappleBeyondEdge(vec3 feet, vec3 pivot, vec3 edgeNormal) {
    const vec2 normal = xy(edgeNormal);
    if (glm::length(normal) < 1e-5f) return false;
    const vec2 dir = glm::normalize(normal);
    return glm::dot(xy(pivot) - (xy(feet) + 316.05002f * dir), dir) < 0;
}

float ropeBentLength(const PlayerState& s) {
    float l = 0;
    vec3 p = s.grappleAnchor;
    for (int i = 0; i < s.ropeBends; ++i) l += glm::distance(p, s.ropeBend[size_t(i)]), p = s.ropeBend[size_t(i)];
    return l;
}

// Rope left over between her hand and the hook: 0 taut (swinging, hanging), else it hangs in a slack curve.
float ropeSlack(const PlayerState& s) {
    if (!s.grappleUid) return 0;
    return std::max(0.0f, s.ropeLength - ropeBentLength(s) - glm::distance(s.pos + vec3(0, 0, kHandZ), ropePivot(s)));
}

// [I] the shape (the original's rope strip is not decoded): each straight piece of `path` with its share of the slack hangs as a
// parabola of sag sqrt(3 c s / 8) (chord c, slack s), and a travelling wave of `waveAmp` units (decaying with `waveAge` seconds, 2.4 Hz,
// one half wave per 600 units) runs along it, sideways to the piece. Samples are spread evenly along the rope, the bends always included.
std::vector<vec3> ropeCurve(std::span<const vec3> path, float slack, float waveAmp, float waveAge, size_t maxPoints) {
    std::vector<vec3> out;
    if (path.size() < 2 || maxPoints < path.size() * 2) return out;
    std::vector<float> start(path.size(), 0.0f);
    for (size_t i = 1; i < path.size(); ++i) start[i] = start[i - 1] + glm::distance(path[i - 1], path[i]);
    const float total = start.back();
    if (total < 1e-3f) return {path.front(), path.back()};
    std::vector<float> at(start.begin(), start.end());
    const size_t n = maxPoints - path.size();
    for (size_t k = 1; k < n; ++k) at.push_back(total * float(k) / float(n));
    std::sort(at.begin(), at.end());
    at.erase(std::unique(at.begin(), at.end(), [](float a, float b) { return b - a < 1e-3f; }), at.end());
    const float decay = waveAmp * std::exp(-waveAge / 0.6f);
    size_t j = 0;
    for (const float a : at) {
        while (j + 2 < path.size() && a > start[j + 1]) ++j;
        const float len = start[j + 1] - start[j];
        if (len < 1e-3f) continue;
        const float t = std::clamp((a - start[j]) / len, 0.0f, 1.0f);
        const vec3 d = (path[j + 1] - path[j]) / len;
        vec3 p = path[j] + d * (a - start[j]);
        const float sag = std::sqrt(3.0f * len * slack * (len / total) / 8.0f);
        p.z -= sag * 4.0f * t * (1.0f - t);
        vec3 side = glm::cross(d, vec3(0, 0, 1));
        side = glm::length(side) > 1e-4f ? glm::normalize(side) : vec3(1, 0, 0);
        const float halves = std::max(1.0f, std::round(len / 600.0f));
        p += side * (decay * std::sin(3.14159265f * halves * t) * std::cos(6.2831853f * 2.4f * waveAge));
        out.push_back(p);
    }
    return out;
}

// tru.exe 0x6C5490 GrappleRope_WrapBends [O rules; one ray per segment instead of its 4.74-radius sphere casts, I]: first straighten from
// the hand side (each bend whose neighbours see each other slides off, then goes), then bend the pivot -> hand segment
// where it first touched between last tick's hand and this one. The total rope length stays: the free part between
// the pivot and the hand takes up what the bends add or give back.
// A bend on an object rides it (PlayerState::ropeBendOn): 0x6B3570 RopeBend_UpdateAndRepin re-pins a touching bend body to the instance it
// touches each frame (0x4E1260 Joint_BindBodies with the instance's body +0x274) and a clear one to the world (0x4E1260 Joint_BindBodies with body 0).
void Player::wrapRope(vec3 oldHand, vec3 hand) {
    auto& s = s_;
    for (size_t k = 0; k < s.ropeBends; ++k)
        if (s.ropeBendOn[k]) {
            if (const glm::mat4* f = ropeBody(s.ropeBendOn[k])) s.ropeBend[k] = vec3(*f * glm::vec4(s.ropeBendLocal[k], 1));
            else s.ropeBendOn[k] = 0; // its collision is gone: a point in the world
        }
    vec3 next = hand;
    for (int i = s.ropeBends - 1; i >= 0; --i) {
        const auto k = size_t(i);
        const vec3 prev = i ? s.ropeBend[k - 1] : s.grappleAnchor;
        if (ropeHit(col_, ropeSolids_, prev, next, s.grappleUid)) {
            // 0x6B3570 repeats the cast up to twice after the first hit.
            for (int pass = 0; pass < 3; ++pass) {
                // 0x6C5560 passes the anchor body as the second neighbour.
                const auto h = bendContact(col_, ropeSolids_, next, s.ropeBend[k], prev, s.grappleUid);
                if (!h) break;
                const vec3 pin = h->hit.point + h->hit.normal * kBendLift;
                if (pin == s.ropeBend[k]) break;
                s.ropeBend[k] = pin;
                s.ropeBendOn[k] = 0;
                if (const auto* f = h->on ? ropeBody(h->on) : nullptr)
                    s.ropeBendOn[k] = h->on, s.ropeBendLocal[k] = vec3(glm::inverse(*f) * glm::vec4(pin, 1));
            }
            s.ropeBendClear[k] = 0, next = s.ropeBend[k];
            continue;
        }
        s.ropeBendOn[k] = 0;
        s.ropeBendClear[k] = uint8_t(std::min(255, s.ropeBendClear[k] + 1));
        const float step = std::clamp(15.0f * s.ropeBendClear[k], 15.0f, 200.0f);
        const vec3 d = next - prev;
        const float l2 = glm::dot(d, d);
        const vec3 off = (l2 > 1e-6f ? prev + d * (glm::dot(s.ropeBend[k] - prev, d) / l2) : prev) - s.ropeBend[k];
        if (const float dist = glm::length(off); dist >= step) {
            s.ropeBend[k] += off * (step / dist);
            next = s.ropeBend[k];
            continue;
        }
        for (size_t j = k; j + 1 < s.ropeBends; ++j)
            s.ropeBend[j] = s.ropeBend[j + 1], s.ropeBendClear[j] = s.ropeBendClear[j + 1], s.ropeBendOn[j] = s.ropeBendOn[j + 1], s.ropeBendLocal[j] = s.ropeBendLocal[j + 1];
        --s.ropeBends;
    }
    if (oldHand == hand) return;
    while (s.ropeBends < std::min(anims_.grapple.bends, kRopeBends)) {
        const vec3 pivot = ropePivot(s);
        if (!ropeHit(col_, ropeSolids_, pivot, hand, s.grappleUid) || ropeHit(col_, ropeSolids_, pivot, oldHand, s.grappleUid)) break; // [I] blocked already: left
        float lo = 0, hi = 1; // where between the two hands the segment first touches
        for (int it = 0; it < 10; ++it) {
            const float mid = 0.5f * (lo + hi);
            (ropeHit(col_, ropeSolids_, pivot, glm::mix(oldHand, hand, mid), s.grappleUid) ? hi : lo) = mid;
        }
        const auto h = ropeHit(col_, ropeSolids_, pivot, glm::mix(oldHand, hand, hi), s.grappleUid);
        if (!h) break;
        const vec3 bend = h->hit.point + h->hit.normal * kBendLift;
        bool apart = true;
        for (int i = 0; i < s.ropeBends && apart; ++i) apart = glm::dot(bend - s.ropeBend[size_t(i)], bend - s.ropeBend[size_t(i)]) >= kBendApart2;
        if (!apart) break;
        const size_t k = s.ropeBends;
        s.ropeBend[k] = bend, s.ropeBendClear[k] = 0, s.ropeBendOn[k] = 0;
        if (const glm::mat4* f = h->on ? ropeBody(h->on) : nullptr) s.ropeBendOn[k] = h->on, s.ropeBendLocal[k] = vec3(glm::inverse(*f) * glm::vec4(bend, 1));
        ++s.ropeBends;
        oldHand = glm::mix(oldHand, hand, lo); // the rest of the sweep from the new pivot
    }
}

// The hand (root + kHandZ) may not get farther from the pivot than the rope's free part; the rope takes the outward
// velocity.
static void ropeConstrain(const PlayerState& s, vec3& p, vec3& vel) {
    const vec3 pivot = ropePivot(s);
    const float free = std::max(1.0f, s.ropeLength - ropeBentLength(s));
    const vec3 d = p + vec3(0, 0, kHandZ) - pivot;
    if (const float dist = glm::length(d); dist > free && dist > 1e-4f) {
        const vec3 r = d / dist;
        p = pivot + r * free - vec3(0, 0, kHandZ);
        if (const float radial = glm::dot(vel, r); radial > 0) vel -= r * radial;
    }
}

// The taut hand positions on the wall form a circle. Project onto its near edge.
// Coming off a swing, the hand's vertical offset can put the entire stance plane
// beyond reach. There is then no tangential solution: keep the contact and let
// ropeConstrain take up the normal error on the next step, not launch her past the pivot.
static void ropeOnWall(const PlayerState& s, vec3& p, vec3 n) {
    const float free = std::max(1.0f, s.ropeLength - ropeBentLength(s));
    const vec3 d = ropePivot(s) - (p + vec3(0, 0, kHandZ));
    const float normal = glm::dot(d, n);
    const float radius2 = free * free - normal * normal;
    if (radius2 < 0) return;
    const vec3 along = d - n * normal;
    const float distance2 = glm::dot(along, along);
    if (distance2 > radius2) p += along * (1.0f - std::sqrt(radius2 / distance2));
}

// Thrown in the air at an anchor that is not a pull target, the throw does not stop her: tru.exe under Wine
// (l2_maproom, a running jump off the bridge stub toward wall ring 2595, Grapple near the apex) keeps her on her jump's
// arc, and the rope, slack at first, takes up its slack until it comes taut at the least distance she reached (2280
// from the ring, then onto the wall). The roped standing jump there does the same (taut at the least distance, 2690):
// the jump with the rope (Player::grapple, `jumping`) [O: wine-ref rec traces, OU-GRP-004].
void Player::attachGrapple(vec3 anchor, int32_t uid, GrappleKind kind, float ropeMax) {
    const bool inAir = (s_.state == State::Jump || s_.state == State::Fall) && kind != GrappleKind::Mounted;
    s_.grappleUid = uid;
    s_.grappleAnchor = anchor;
    s_.grappleHitOffset = vec3(0);
    s_.grappleKind = kind;
    s_.stroke = {};
    mountedOrigin_ = s_.pos + vec3(0, 0, kHandZ);
    mountedSpeed_ = 0;
    mountedPullable_ = true;
    s_.ropeMax = ropeMax;
    s_.previousRope = s_.ropeLength = glm::distance(anchor, mountedOrigin_);
    s_.ledge = -1, s_.ropeBends = 0;
    s_.flight = 0, s_.savingGrab = 0, s_.wallTime = 0; // the swing drive's timers (PlayerState)
    if (inAir) {
        s_.state = State::GrappleSwing;
        s_.grappleRecoil = 0; // the hook leaves her hand (Grapple_LaunchHook) [I: ours attaches at the throw]
        play("grapple_rappel_free_jumpon", false);
        return;
    }
    s_.vel = vec3(0);
    s_.state = State::GrappleThrow;
    play("grapple_idle", true); // S723 while the upper body throws (grappleUpper)
}

// Let go of the rope standing (on the ground: after a pull, or rappelled down onto a floor) [I].
void Player::standUp() {
    if (s_.grappleUid) s_.grappleUnequip = 0;
    s_.stroke = {};
    s_.grappleUid = 0;
    s_.grappleKind = GrappleKind::Ceiling;
    s_.ropeLength = 0, s_.ropeBends = 0, s_.ropeMax = 0;
    s_.flight = 0, s_.savingGrab = 0, s_.wallTime = 0;
    s_.state = State::Idle;
    s_.vel = vec3(0);
    play("ng_idle", true);
}

void Player::releaseGrapple(bool jump) {
    if (s_.state == State::GrapplePull ||
        (s_.state == State::GrappleThrow && s_.grappleKind == GrappleKind::Mounted)) { standUp(); return; }
    if (jump) { jumpOffRope(vec2(0)); return; }
    if (s_.state == State::GrappleRappel && s_.grappleKind == GrappleKind::Mounted) s_.vel = vec3(0); // T drop -> S39
    s_.grappleUid = 0, s_.grappleUnequip = 0;
    s_.grappleKind = GrappleKind::Ceiling;
    s_.ropeLength = 0, s_.ropeBends = 0, s_.ropeMax = 0;
    s_.flight = 0, s_.savingGrab = 0, s_.wallTime = 0;
    s_.state = State::Jump;
    s_.fallStartZ = s_.pos.z;
    play("NG_InAir_Feet_Forward_stage3", true);
}

// Jump on the rope [O tru.exe 0x73C640 PlayerGrapple_JumpOff, chart S406 hanging free / S320 -> S322 / S327 / S326 on a wall]: she leaps off
// with a launch of her own (the swing's speed counts only where 0.45 / 0.85 of it is more), hanging free along her
// facing, on a wall to the side the stick is held (she turns to it and leaps along the wall) or back off it. The rope
// is let go [I: the chart's jump-off states are outside its rope states; a kept rope would catch her again, T291].
void Player::jumpOffRope(vec2 move) {
    // S406 node 201: only 801/803 select 813/812. The reversal clips (800/802) use 816.
    std::string_view clip = s_.clip == "grapple_rappel_free_swing_forward"    ? "grapple_rappel_free_jumpoff_swing_forward"
                            : s_.clip == "grapple_rappel_free_swing_backward" ? "grapple_rappel_free_jumpoff_swing_backward"
                                                                              : "grapple_rappel_free_jumpoff";
    vec3 vel;
    s_.aimMarkup = -1;
    // S321 and S406 both schedule action 423 after 0x73C640 sets the launch velocity.
    const auto search = [&](int query, float heading, bool stickOn) {
        const auto* profile = anims_.traversalQuery(query);
        if (!profile) return;
        const auto found = markupSearch(*profile, false, heading, stickOn, {}, -1, vel / 30.0f);
        // S406 -> S289: bit 2 is a close catch (S535), not an S296 re-aimed arc.
        // Leave these to the direct airborne grab.
        if (query == 54 && (found.flags & 4)) return;
        const auto& j = found.target;
        if (found.known && j.markup >= 0 && j.frames > 0 && col_.markup[size_t(j.markup)].type == 1 &&
            !(found.flags & 8) && (found.cls == 0 || found.cls == 2 || found.cls == 12)) {
            s_.jumpQuery = query;
            s_.aimMarkup = j.markup, s_.aimSeg = j.seg, s_.aimT = j.t, s_.aimSide = j.side;
            s_.aimFlags = found.flags, s_.aimClass = found.cls;
            s_.aimPerch = found.cls == 2;
            s_.aimLeft = j.frames / 30.0f;
        }
    };
    if (s_.state == State::GrappleRappel) {
        const vec3 n = s_.climbNormal, right(-n.y, n.x, 0);
        const float side = glm::dot(move, xy(right)), away = glm::dot(move, xy(n));
        const int dir = glm::length(move) >= kStickDead && std::abs(side) > std::abs(away) ? (side > 0 ? 1 : -1) : 0; // [I] 90 degree sectors
        const vec3 out = dir ? right * float(dir) : n;
        vel = out * (dir ? kWallJumpSide : kWallJumpBack) + vec3(0, 0, kWallJumpUp);
        clip = dir > 0 ? "grapple_rappel_jumpoff_right" : dir < 0 ? "grapple_rappel_jumpoff_left" : "grapple_rappel_jumpoff_back";
        s_.jumpQuery = 53; // S321 action 423, after 0x73C640 supplies the local launch velocity
        if (!anims_.find(clip)) {
            clip = "grapple_rappel_free_jumpoff";
            s_.yaw = yawOf(xy(out));
        } else {
            // Properties 543 of S322 / S327 / S326 give q53 its heading (right / left / back).
            search(53, yawOf(xy(out)), dir != 0);
        }
    } else {
        vel = forward() * std::max(kFreeJumpFwd, kFreeJumpKeep * glm::length(xy(s_.vel))) + vec3(0, 0, std::max(kFreeJumpUp, kFreeJumpKeepUp * s_.vel.z));
        // S406 property 541, schedule 596 (PreAnimEntry), heading source 10.
        s_.jumpQuery = 54;
        // Carry is separate from the sampled launch. Keep both ends as points so
        // a carrier transform rotates the difference without adding its translation.
        s_.climbTo = ropePivot(s_);
        s_.climbFrom = s_.climbTo + s_.vel;
        const bool stick = glm::length(move) >= kStickDead;
        search(54, stick ? yawOf(move) : s_.yaw, stick);
    }
    s_.grappleUid = 0, s_.grappleUnequip = 0;
    s_.grappleKind = GrappleKind::Ceiling;
    s_.ropeLength = 0, s_.ropeBends = 0, s_.ropeMax = 0;
    s_.flight = 0, s_.savingGrab = 0, s_.wallTime = 0;
    s_.jumpStart = s_.pos, s_.jumpAimed = s_.aimMarkup >= 0;
    s_.state = State::Jump;
    s_.vel = vel;
    s_.fallStartZ = s_.pos.z;
    play(clip, false);
    if (s_.jumpQuery == 54) ropeTakeoff(float(kTickSeconds)); // S406 samples on the press, including releaseGrapple(true)
}

// S406 -> T256 (AnimationEnded) -> S289. The release clips have no root translation.
// GOG l3_chapel 1548..1561 and l3_main_hall 172..185: carried until frame 2,
// then held through the last pose. Only S294 starts the ballistic clock.
void Player::ropeTakeoff(float dt) {
    advanceClip(dt);
    if (s_.clipTime <= 2.0 / 30 + 1e-6) {
        physics::RopeSwing body{s_.climbTo, glm::distance(s_.pos, s_.climbTo), s_.pos, s_.climbFrom - s_.climbTo,
                                kBodyMass, kRopeGravity, kBodyDamp * 30.0f};
        physics::stepRopeSwing(body, dt);
        const vec3 step = body.pos - s_.pos;
        if (const auto hit = col_.sweepSphere(s_.pos + vec3(0, 0, kBodyZ), kBodyRadius, step)) {
            body.pos = s_.pos + step * hit->t;
            body.vel -= hit->normal * std::min(0.0f, glm::dot(body.vel, hit->normal));
        }
        s_.pos = body.pos;
        s_.climbFrom = s_.climbTo + body.vel;
    }
    if (!clipDone()) return;
    if (s_.jumpAimed) reaimJump(0);
    setFlight(s_.vel);
    s_.fallStartZ = s_.pos.z;
    play(s_.clip == "grapple_rappel_free_jumpoff" ? "grapple_rappel_free_jumpoff_inair" : "grapple_rappel_free_jumpoff_swing_inair", false);
}

// 0x739465..499: the player ray's support may be terrain or an object.
// 0x5D3AF0 tests terrain flag 0x200 or primitive flag 0x40 (mapped by solidShape).
static bool excludesRappel(const collision::CollisionMesh& mesh, const collision::Hit& hit) {
    const auto& faces = hit.dynamic < 0 ? mesh.faces : mesh.dynamics[size_t(hit.dynamic)].shape->faces;
    return (faces[hit.face].clientFlags & 0x0200) != 0;
}

// S380 T466/T467, 0x739F60 -> 0x7396E0: first cast toward the point
// directly below the pivot, then test four directions from that point.
static std::optional<collision::Hit> freeRappelWall(const collision::CollisionMesh& mesh, vec3 root, vec3 pivot, vec3 dir) {
    constexpr float depth = 316.05002f;
    const vec3 below = pivot - vec3(0, 0, glm::distance(pivot, root));
    if (const float d = glm::distance(root, below); d > 0) {
        auto hit = mesh.playerRay(root, (below - root) / d, d, true);
        if (hit && !excludesRappel(mesh, *hit)) {
            if (std::abs(hit->normal.z) >= 0.5f) return {};
            return hit;
        }
    }
    for (int i = 0; i < 4; ++i, dir = vec3(-dir.y, dir.x, 0)) {
        auto hit = mesh.playerRay(below, dir, 1.5f * depth, true);
        if (hit && !excludesRappel(mesh, *hit) && std::abs(hit->normal.z) < 0.5f &&
            std::abs(glm::dot(hit->point - below, hit->normal)) <= depth)
            return hit;
    }
    return {};
}

// Feet onto wall `h` (outward normal): rappel state facing it, sideways velocity kept in the wall plane.
void Player::rappelOnto(const collision::Hit& h, vec3 vel, std::string_view clip) {
    const vec3 n = glm::normalize(vec3(h.normal.x, h.normal.y, 0));
    s_.state = State::GrappleRappel;
    s_.aimMarkup = -1;
    s_.flight = 0, s_.savingGrab = 0, s_.wallTime = 0;
    s_.climbNormal = n;
    s_.yaw = yawOf(xy(-n));
    s_.vel = vel - n * glm::dot(vel, n);
    vec3 p = h.point + n * t_.wallOffset;
    p.z = s_.pos.z;
    ropeOnWall(s_, p, n); // the step onto the wall
    s_.pos = p;
    play(clip, false);
}

// 0x6A41F0 measures the angle in the support plane from the last bend. 0x745FA0 arms
// flag 0x40000, counts past +0x954, then blocks only the outward side (0x4000/0x8000).
void Player::driveWallRun(vec3 line, float side, float dt, vec3& velocity) {
    const auto& t = anims_.grapple;
    const vec3 n = s_.climbNormal, right(-n.y, n.x, 0);
    const float lateral = glm::dot(line, right);
    const float angle = std::atan2(std::abs(lateral), -line.z);
    const bool pushingOut = side * lateral > 0;
    const bool movingOut = glm::dot(xy(line), xy(velocity)) > 0;
    const uint32_t blocked = t.wallReversalDelay + 2;
    if (angle < glm::radians(t.wallResetDeg)) s_.wallDriveTicks = 0;
    else if (angle > kWallMaxAngle) s_.wallDriveTicks = blocked;
    else if (s_.wallDriveTicks) s_.wallDriveTicks = std::min(s_.wallDriveTicks + 1, blocked);
    else if (angle > glm::radians(t.wallReversalDeg) && pushingOut && movingOut) s_.wallDriveTicks = 1;
    if (angle > kWallMaxAngle && movingOut) velocity -= velocity * std::min(1.0f, kOverBrake / kBodyMass * 30 * dt);
    if (const float speed = glm::length(velocity); speed > kWallMaxSpeed) velocity *= kWallMaxSpeed / speed;
    const float len = glm::length(line);
    if (side && len > 1 && !(pushingOut && s_.wallDriveTicks == blocked)) {
        const vec3 tangent = glm::cross(n, line) / len;
        velocity += tangent * (side * ropeTable(kWallRun, len, maxRope()) * dt);
    }
}

// On the wall [O inputs and climb rates, tru.exe 0x745FA0 PlayerGrapple_UpdateWallRappel]: with Interact held the stick into the wall climbs (the rope
// shortens), away descends (where it is more up / down than sideways); without it the stick sideways runs along the
// wall; gravity keeps the pendulum in the wall plane. Jump leaps off (jumpOffRope), drop lets go, a floor underfoot
// ends it standing.
// S311 after T462. Unlike a wall landing off a swing, the bend above the
// sill pays rope out to the wall as the post moves. The user body (climbFrom)
// leads the displayed pose by one physics step.
void Player::rappelFromLedge(float up, float side, float dt) {
    const vec3 body = s_.climbFrom;
    const vec3 n = s_.climbNormal, right(-n.y, n.x, 0);
    const vec3 pivot = ropePivot(s_);
    const auto* clip = anims_.find(s_.clip);
    const auto marker = clip ? anims_.boneAt(*clip, s_.clipTime, 107) : std::nullopt;
    const float reach = marker && glm::length(xy(*marker)) > 1 ? glm::length(xy(*marker)) : 316.05002f;
    auto wall = grappleSupport(mountedOrigin_);
    const bool supported = wall.has_value();
    if (!wall) {
        // T381 / T467 can lose foot contact during the turn while the
        // forward wall probe still finds the surface for S420.
        wall = col_.playerRay(body, -n, anims_.grapple.wallRayLength, true);
        if (wall && std::abs(wall->normal.z) >= 0.5f) wall.reset();
    }
    if (!wall) {
        s_.aimMarkup = -1;
        s_.state = State::GrappleSwing;
        play("grapple_rappel_free_swing_forward", true);
        return;
    }
    float hip = mountedOrigin_.z - s_.pos.z;
    const float blend = clipBlend({}, "grapple_rappel_idle").blendSeconds;
    if (s_.flight < blend)
        if (const auto* last = anims_.find("grapple_rappel_ledge_runoff_back"))
            if (auto start = anims_.boneAt(*last, last->durationSeconds() - dt, 1))
                hip = glm::mix(start->z, hip, s_.flight / blend);
    s_.pos = body - vec3(0, 0, hip);
    s_.flight += dt;
    if (up > kStickDead && size_t(s_.aimMarkup) < col_.markup.size()) {
        const auto& points = col_.markup[size_t(s_.aimMarkup)].points;
        const auto* step = anims_.find("grapple_rappel_ledge_stepon");
        const auto foot = step ? anims_.boneAt(*step, 0, 107) : std::nullopt;
        if (foot && size_t(s_.aimSeg) + 1 < points.size()) {
            const vec3 a = points[s_.aimSeg], edge = points[s_.aimSeg + 1] - a;
            const float t = glm::dot(s_.pos - a, edge) / std::max(1.0f, glm::dot(edge, edge));
            const vec3 lip = a + edge * t;
            if (t >= 0 && t <= 1 && lip.z > s_.pos.z && lip.z <= s_.pos.z + foot->z) {
                s_.climbFrom = s_.pos;
                s_.climbTo = lip;
                s_.climbYawFrom = s_.climbYawTo = s_.yaw;
                s_.flight = 0;
                s_.vel = vec3(0);
                play("grapple_rappel_ledge_stepon", false); // T377
                return;
            }
        }
    }
    s_.ropeLength = std::clamp(s_.ropeLength - up * (up > 0 ? kWallAscend : kWallDescend) * dt, anims_.grapple.minRope, maxRope());
    const float free = std::max(1.0f, s_.ropeLength - ropeBentLength(s_));
    const vec3 line = body - pivot;
    const float across = glm::dot(line, n);
    const vec3 along = line - n * across;
    const float radius = glm::length(along);
    vec3 vel = s_.vel - n * glm::dot(s_.vel, n);
    // 0x73BD30 / 0x73BFC0 / 0x73C330, +934..93C. The speed bands are in the
    // support plane along and across the line, in units per 30 Hz frame.
    const vec3 dir = along / std::max(radius, 1.0f);
    const float lateral = glm::dot(vel, glm::cross(n, dir)) / 30;
    const float vertical = -glm::dot(vel, dir) / 30;
    const float speed = glm::length(vel) / 30;
    constexpr float still = 2.370417f, walk = 15.80278f, run = 31.60556f;
    const bool turningLeft = s_.clip == "grapple_rappel_right_turn_left";
    const bool turning = turningLeft || s_.clip == "grapple_rappel_left_turn_right";
    const bool stopping = s_.clip == "grapple_rappel_stop_left" || s_.clip == "grapple_rappel_stop_right";
    const bool runningLeft = s_.clip == "grapple_rappel_left";
    const bool running = runningLeft || s_.clip == "grapple_rappel_right";
    const double age = s_.clipTime - s_.clipStart;
    const bool finished = (turning || stopping) && (!clip || s_.clipTime + dt >= clip->durationSeconds());
    const bool rightward = lateral > 0;
    // The chart updates support forces before T440 / T434. S358/359 cancel
    // gravity (0x745D70, prop 2DA). They and S349 disable drive (prop 2BF).
    const float gravity = turning ? 0.0f : kRopeGravity;
    driveWallRun(line, turning || stopping ? 0.0f : side, dt, vel);
    // 0x745FA0 +0x92C / +0x930: only brake outward motion after the idle delay.
    const auto& tuning = anims_.grapple;
    s_.wallTime = up != 0 || side != 0 ? 0 : s_.wallTime + dt;
    float damping = 0.02f;
    if (s_.wallTime - dt > float(tuning.wallIdleTicks) / 60 && glm::dot(line, right) * glm::dot(vel, right) > 0)
        damping = 0.05f + tuning.wallIdleBrake / kBodyMass;
    // 0x4EC530: the unilateral velocity bias is 0.1 per 30 Hz frame.
    // Project the free length onto the wall plane for the Jolt distance row.
    const float target = std::sqrt(std::max(1.0f, free * free - across * across));
    const float radial = (target - radius) * 3.0f;
    const float retained = 1 - damping * 30 * dt;
    if (retained > 0) {
        const float outward = glm::dot(vel - vec3(0, 0, gravity * dt), dir) * retained;
        if (outward > radial) vel -= dir * ((outward - radial) / retained);
    }
    physics::RopeSwing swing{pivot + n * across, std::max(radius + 1, target), body, vel, kBodyMass, gravity, damping * 30};
    physics::stepRopeSwing(swing, dt);
    const float gap = reach - glm::dot(body - wall->point, n);
    const float normalSpeed = glm::mix(glm::dot(s_.vel, n), gap / 0.1f, std::min(1.0f, dt * 10));
    s_.climbFrom = swing.pos + n * (normalSpeed * dt);
    s_.vel = swing.vel + n * normalSpeed;
    wrapRope(body, s_.climbFrom);
    s_.climbNormal = glm::normalize(vec3(xy(wall->normal), 0));
    s_.yaw = yawOf(xy(-s_.climbNormal));
    // 0x73B570 compares velocity to the rope, with 60 degree cones (+8EC, +8F0).
    const bool alongWall = std::abs(vertical) <= 0.5f * speed;
    const float angle = std::atan2(std::abs(glm::dot(along, right)), -along.z);
    if ((turning || stopping) && !finished) {
        advanceClip(dt);
        return;
    }
    if (!supported && age >= 3.0 / 30) {
        play("grapple_rappel_free_wall_land_prepareL", true);
    } else if (turning) { // T440 -> T452 / T453
        play(turningLeft ? "grapple_rappel_left" : "grapple_rappel_right", true);
    } else if (running && alongWall && speed >= still && runningLeft == rightward) { // T441 / T442
        play(runningLeft ? "grapple_rappel_left_turn_right" : "grapple_rappel_right_turn_left", false);
    } else if (running && age >= 4.0 / 30 && angle < glm::radians(25.0f) &&
               (runningLeft ? side > kStickDead : side < -kStickDead)) { // T443 / T444
        play(runningLeft ? "grapple_rappel_stop_left" : "grapple_rappel_stop_right", false);
    } else if (supported && (finished || age >= 3.0 / 30 || s_.clip != "grapple_rappel_idle")) {
        if (speed < still) {
            if (!running && age >= 3.0 / 30 && angle < glm::radians(5.0f)) play("grapple_rappel_idle", true);
        } else if (!alongWall) {
            if (!running || age >= 8.0 / 30) play(vertical > 0 ? "grapple_rappel_up" : "grapple_rappel_down", true);
        } else if (std::abs(lateral) >= run) {
            play(rightward ? "grapple_rappel_right" : "grapple_rappel_left", true);
        } else if (std::abs(lateral) >= walk) {
            if (!running || (angle < glm::radians(15.0f) && age >= 8.0 / 30))
                play(rightward ? "grapple_rappel_walk_right" : "grapple_rappel_walk_left", true);
        } else if (finished || (angle < glm::radians(10.0f) && (!running || age >= 8.0 / 30))) {
            play(rightward ? "grapple_rappel_shuffle_right" : "grapple_rappel_shuffle_left", false);
        }
    }
    advanceClip(dt);
}

void Player::rappel(vec2 move, bool climb, bool jumpPressed, bool dropPressed, float dt) {
    const bool stepOn = s_.clip == "grapple_rappel_ledge_stepon";
    if (stepOn || s_.clip == "grapple_rappel_ledge_runoff_back") {
        const auto* c = anims_.find(s_.clip);
        advanceClip(dt);
        const auto marker = c ? anims_.boneAt(*c, s_.clipTime, 107) : std::nullopt;
        if (!marker) {
            s_.aimMarkup = -1;
            releaseGrapple(false);
            return;
        }
        // S335 actions 740 / 236. At the first moving key the marker has
        // settled on the lip. Earlier frames still take up the initial gap.
        s_.flight += dt;
        const float blend = clipBlend({}, s_.clip).blendSeconds;
        const float weight = s_.clipTime >= double(c->timePerKey) / anim::kTimeUnitsPerSecond - 1e-6
                                 ? 1.0f : std::min(1.0f, s_.flight / (2 * blend));
        s_.yaw = s_.climbYawFrom + weight * std::remainder(s_.climbYawTo - s_.climbYawFrom, 6.283185307f);
        const vec3 previousFeet = s_.pos;
        s_.pos = glm::mix(s_.climbFrom, s_.climbTo - toWorld(*marker), weight);
        const vec3 root = s_.pos + toWorld(anims_.boneAt(*c, s_.clipTime, 1).value_or(vec3(0, 0, kHandZ)));
        wrapRope(mountedOrigin_, root);
        s_.ropeLength = std::min(maxRope(), ropeBentLength(s_) + glm::distance(root, ropePivot(s_)));
        if (!clipDone()) return;
        s_.flight = 0;
        if (stepOn) {
            s_.aimMarkup = -1;
            s_.vel = vec3(0);
            s_.state = State::GrapplePull;
            play("grapple_idle", true); // T460
        } else if (auto wall = grappleSupport(root)) {
            s_.climbNormal = wall->normal;
            // 0x6A48B0 creates the user body at the previous feet XY and
            // segment 1 Z. The last runoff key gives its tangential speed.
            s_.climbFrom = vec3(xy(previousFeet), mountedOrigin_.z);
            const vec3 line = s_.climbFrom - ropePivot(s_);
            s_.ropeLength = std::min(maxRope(), ropeBentLength(s_) + glm::length(line));
            s_.vel = dt > 0 ? vec3(xy(s_.pos - previousFeet), 0) / dt : vec3(0);
            if (line.z < -1) s_.vel.z = -glm::dot(s_.vel, line) / line.z;
            s_.wallTime = 0;
            play("grapple_rappel_idle", true); // T462
        } else {
            s_.aimMarkup = -1;
            s_.state = State::GrappleSwing; // T461
            play("grapple_rappel_free_swing_forward", true);
        }
        return;
    }
    const vec3 n = s_.climbNormal;
    const vec3 right(-n.y, n.x, 0); // facing -n: (cos yaw, sin yaw) = -n.xy, right = (sin yaw, -cos yaw)
    if (jumpPressed) {
        // T256 queries from this tick's wall pose. The mounted body already
        // integrated the last step, just as on a continuing wall run.
        if (s_.grappleKind == GrappleKind::Mounted && s_.aimMarkup >= 0)
            s_.pos = s_.climbFrom - vec3(0, 0, mountedOrigin_.z - s_.pos.z);
        jumpOffRope(move);
        if (s_.clip.starts_with("grapple_rappel_jumpoff_")) s_.pos += advanceRoot(dt);
        return;
    }
    if (dropPressed) { s_.aimMarkup = -1; releaseGrapple(false); return; }
    if (glm::length(move) < kStickDead) move = vec2(0);
    float up = glm::dot(move, xy(-n)), side = glm::dot(move, xy(right));
    if (climb) side = 0, up = std::abs(up) > std::abs(glm::dot(move, xy(right))) ? up : 0.0f; // Interact: the rope only
    else up = 0; // no Interact: the wall run only
    if (s_.grappleKind == GrappleKind::Mounted && s_.aimMarkup >= 0) {
        rappelFromLedge(up, side, dt);
        return;
    }
    s_.ropeLength = std::clamp(s_.ropeLength - up * (up > 0 ? kWallAscend : kWallDescend) * dt, anims_.grapple.minRope, maxRope());
    vec3 vel = s_.vel;
    driveWallRun(s_.pos + vec3(0, 0, kHandZ) - ropePivot(s_), side, dt, vel);
    // Turning round on the wall (S358 grapple_rappel_left_turn_right / S359 grapple_rappel_right_turn_left) the states' bool
    // property 0x2DA makes 0x745D70 Grapple_UpdateSupportForces (their parent S338's action 712) push +3 x mass up instead of
    // -(+0x8D4 - 3) x mass: world gravity 3 cancelled, she does not sink while she turns.
    const bool turning = (s_.clip == "grapple_rappel_left_turn_right" || s_.clip == "grapple_rappel_right_turn_left") && !clipDone();
    if (!turning) vel.z -= t_.gravity * dt;
    vel -= n * glm::dot(vel, n);
    if (std::abs(side) < 0.2f) vel *= std::exp(-3.0f * dt); // [I] feet friction on the wall when not running
    vec3 p = s_.pos + vel * dt;
    ropeConstrain(s_, p, vel);
    const vec3 oldHand = s_.pos + vec3(0, 0, kHandZ);
    // Overhang (OverhangDetected on the wall): climbing down, the wall recedes below her feet -> she drops off it under
    // the overhang (grapple_rappel_overhang_descend_begin, then _descend) into a free swing.
    if (up < -0.2f && !col_.raycast(p + vec3(0, 0, kOverhangDrop), -n, kOverhangReach)) {
        s_.state = State::GrappleSwing;
        s_.pos = p, s_.vel = vel;
        wrapRope(oldHand, p + vec3(0, 0, kHandZ));
        play("grapple_rappel_overhang_descend_begin", false);
        return;
    }
    // Stay on the wall (following its steps and recesses); where it ends, step onto a floor at the feet (the far
    // ledge of a wall run) or swing free again.
    const auto h = col_.playerRay(p + n * 50.0f, -n, t_.wallOffset + 200.0f, true); // steps up to 150 deep [I]
    if (!h || std::abs(h->normal.z) > kSteep || excludesRappel(col_, *h)) {
        if (const auto g = col_.groundProbe(p + vec3(0, 0, 50.0f), 60.0f); g && standable(p, *g)) {
            s_.pos = vec3(xy(p), g->point.z);
            standUp();
            return;
        }
        s_.state = State::GrappleSwing;
        s_.pos = p, s_.vel = vel;
        wrapRope(oldHand, p + vec3(0, 0, kHandZ));
        play("grapple_rappel_idle", true);
        return;
    }
    const vec3 hn = glm::normalize(vec3(h->normal.x, h->normal.y, 0));
    p = vec3(xy(h->point + hn * t_.wallOffset), p.z);
    ropeOnWall(s_, p, hn); // into a recess
    s_.climbNormal = hn;
    s_.yaw = yawOf(xy(-hn));
    // A floor underfoot while descending, or reached running along the wall (chart T378: WallLedgeDetected ->
    // grapple_rappel_ledge_stepon), ends it standing, except running toward the point below the anchor: then the
    // feet run along the floor too (starting from a ledge beside the anchor) [I].
    if (const bool running = std::abs(side) > std::abs(up); vel.z < 0 || running)
        if (const auto g = col_.groundProbe(p + vec3(0, 0, 50.0f), running && vel.z > 0 ? 110.0f : 60.0f); g && standable(p, *g)) { // rising past a ledge: up to 60 under her [I]
            if (running && side * glm::dot(right, s_.grappleAnchor - p) > 0) {
                if (vel.z < 0) {
                    p.z = std::max(p.z, g->point.z);
                    vel.z = 0;
                    s_.ropeLength = std::min(s_.ropeLength, ropeBentLength(s_) + glm::distance(p + vec3(0, 0, kHandZ), ropePivot(s_))); // reel in the slack
                }
            } else {
                s_.pos = vec3(xy(p), g->point.z);
                standUp();
                return;
            }
        }
    s_.pos = p;
    wrapRope(oldHand, p + vec3(0, 0, kHandZ));
    s_.vel = vel;
    if ((turning || wallLand(s_.clip)) && !clipDone()) { advanceClip(dt); return; }
    if (std::abs(up) < 0.2f && std::abs(side) < 0.2f) {
        if (!wallLand(s_.clip)) play("grapple_rappel_wall_land", false);
        return; // [I] holding still keeps the landing pose
    }
    std::string clip;
    const bool wasLeft = s_.clip == "grapple_rappel_left" || s_.clip == "grapple_rappel_walk_left";
    const bool wasRight = s_.clip == "grapple_rappel_right" || s_.clip == "grapple_rappel_walk_right";
    if (std::abs(side) > std::abs(up) && (side > 0 ? wasLeft : wasRight)) {
        // Stick reversed while running along the wall: S356 T442 / S351 T441 (stick 724 / 723) turn her round first; when
        // the clip ends S353 takes the run the other way. Both play lara.drm section 456 (the data shares it) [I: no mirror].
        play(side > 0 ? "grapple_rappel_left_turn_right" : "grapple_rappel_right_turn_left", false);
        advanceClip(dt);
        return;
    }
    if (std::abs(side) > std::abs(up)) // run / walk along the wall (the wall run), by stick deflection [I]
        clip = std::string(std::abs(side) > 0.6f ? "grapple_rappel_" : "grapple_rappel_walk_") + (side > 0 ? "right" : "left");
    else {
        clip = up >= 0 ? "grapple_rappel_up" : "grapple_rappel_down";
        if (side > 0.3f) clip += "_right_45";
        else if (side < -0.3f) clip += "_left_45";
    }
    play(clip, true);
    advanceClip(dt);
}

// 0x73CB40, action 711. The stroke uses the old counter, including the last tick
// before the slow-speed guard sends the chart back to S723.
float GrappleTuning::pullForce(int tick) const {
    const float phase = std::clamp(float(tick) / float(std::max(pullTicks, 1)), 0.0f, 1.0f);
    return glm::mix(pullEnd, pullStart, 0.5f + 0.5f * std::cos(glm::pi<float>() * phase));
}

void PlayerState::blendGrapplePull() {
    if (blendClips.empty())
        for (const char* partner : {"mid_light", "down_light", "up_heavy", "mid_heavy", "down_heavy"})
            blendClips.push_back(std::string("grapple_pull_") + partner + (loop ? "" : "_begin"));
    blendWeights = anim::layerBlendWeights(22, stroke.pitch, stroke.effort, 6);
}

// 0x739D70 casts straight down from segment 1 with the player ray mask.
bool Player::grappleGround(vec3 rootBone) const {
    const auto hit = col_.playerRay(rootBone, {0, 0, -1}, anims_.grapple.groundProbeLength, true);
    return hit && hit->normal.z > 0.5f; // strictly under 60 degrees
}

// 0x73A030 -> 0x739240, T462/T461. The support test casts into the
// recorded wall. Its reach comes from the current pose interaction bone.
std::optional<collision::Hit> Player::grappleSupport(vec3 rootBone) const {
    const vec3 normal(xy(s_.climbNormal), 0);
    if (!s_.grappleContact() || glm::length(normal) < 1e-5f) return {};
    float reach = 0;
    if (const auto* c = anims_.find(s_.clip))
        if (auto point = anims_.boneAt(*c, s_.clipTime, 107)) reach = glm::length(xy(*point));
    if (reach < 1.1920929e-7f) reach = 316.05002f;
    reach += 47.4075f;
    auto hit = col_.playerRay(rootBone, -glm::normalize(normal), reach * 1.5f, true);
    if (!hit || std::abs(hit->normal.z) >= 0.5f || excludesRappel(col_, *hit)) return {};
    hit->normal = glm::normalize(vec3(xy(hit->normal), 0));
    reach -= std::max(0.0f, glm::dot(ropePivot(s_) - rootBone, hit->normal));
    if (glm::distance(xy(hit->point), xy(rootBone)) >= reach) return {};
    return hit;
}

// 0x73A490 samples yaw -45 then +45 degrees. The last rope pivot must
// lie behind the plane one metre in front of the wall.
std::optional<collision::Hit> Player::grappleSideWall(vec3 rootBone) const {
    if (!s_.grappleContact()) return {};
    const float reach = anims_.grapple.wallRayLength;
    const vec3 heading = forward(), left(-heading.y, heading.x, 0);
    constexpr float cos45 = 0.70710678f;
    for (const float side : {-1.0f, 1.0f}) {
        auto hit = col_.playerRay(rootBone, (heading + side * left) * cos45, 1.5f * reach, true);
        if (!hit || std::abs(hit->normal.z) >= 0.5f) continue;
        const vec3 n = glm::normalize(vec3(xy(hit->normal), 0));
        if (std::abs(glm::dot(heading, n)) >= cos45 ||
            glm::dot(ropePivot(s_) - hit->point, n) >= 316.05002f ||
            std::abs(glm::dot(rootBone - hit->point, n)) >= reach) continue;
        hit->normal = n;
        return hit;
    }
    return {};
}

// S731, pattern 548. PC window95, displacement during the blend out of
// grapple_idle, sampled at 35 animation units. The loop runs at prop 225.
static float backStep(const anim::Clip& clip, double t) {
    static constexpr float lead[] = {0, -0.35f, -1.15f, -2.08f, -2.92f, -3.47f, -3.57f, -3.10f,
        -1.96f, -0.09f, 2.59f, 6.10f, 10.48f, 15.74f, 21.91f, 28.99f, 36.97f, 45.87f,
        55.66f, 66.36f, 77.94f, 90.40f, 103.74f, 118.17f};
    constexpr double period = 35.0 / anim::kTimeUnitsPerSecond;
    const double start = clipBlend({}, "combat_runback").startSeconds;
    const double sample = std::max(0.0, (t - start) / period);
    constexpr size_t last = std::size(lead) - 1;
    if (sample >= last)
        return lead[last] + rootTranslation(clip, t, true).y - rootTranslation(clip, start + period * last, true).y;
    const size_t i = size_t(sample);
    return glm::mix(lead[i], lead[i + 1], float(sample - i));
}

void Player::grapple(vec2 move, const Actions& a, bool jumpPressed, bool dropPressed, float dt) {
    s_.previousRope = s_.ropeLength;
    if (!s_.grappleUid || s_.ropeLength <= 0) { startFall(s_.vel); return; } // loaded without an anchor
    bool mountedTakeoff = false;
    if (s_.state == State::GrapplePull && jumpPressed) {
        // S722 T1407, StepOnDetected (0x73A920): measured from segment 1 to
        // the last bend. The line must have room for a jump and be nearly
        // vertical; both sides of the PC distance test include the root lift.
        constexpr float clearance = 379.26f, margin = 15.8025f;
        const vec3 line = ropePivot(s_) - mountedOrigin_;
        if (line.z > anims_.grapple.minRope + clearance &&
            glm::length(line) - line.z < clearance - anims_.grapple.groundProbeLength - margin) {
            s_.stroke = {};
            s_.vel = vec3(0);
            s_.state = State::GrappleSwing;
            play("grapple_rappel_free_jumpon", false);
        } else if (!a.interact && !s_.stroke.ticks && line.z > 0 && glm::dot(move, xy(forward())) > 0.2f) {
            // S723 T1438 (pull) precedes S722 T1336 -> S751 T1357 (forward jump).
            // Check support below before switching to the common S752 takeoff.
            mountedTakeoff = true;
        }
    }
    if (s_.grappleKind == GrappleKind::Mounted && s_.clip == "grapple_rappel_free_jumpon") {
        // S384 climbs by the clip's root motion, not a ballistic jump.
        // T540 enables the free hang only when the clip has finished.
        if (dropPressed) { releaseGrapple(false); return; }
        const vec3 step = advanceRoot(dt);
        s_.pos += step;
        wrapRope(mountedOrigin_, mountedOrigin_ + step);
        s_.ropeLength = std::clamp(ropeBentLength(s_) + glm::distance(s_.pos + vec3(0, 0, kHandZ), ropePivot(s_)),
                                   anims_.grapple.minRope, maxRope());
        if (clipDone()) play("grapple_rappel_free_swing_forward", true);
        return;
    }
    if (s_.state == State::GrapplePull && !mountedTakeoff) {
        if (jumpPressed) { releaseGrapple(true); return; }
        if (dropPressed) { releaseGrapple(false); return; }
        auto& stroke = s_.stroke;
        const auto& tuning = anims_.grapple;
        // 0x6C8863 wraps before 0x6A4B74 measures segment 1 to the last bend
        // plus the chain back to the hook. A moving bend can clear mid-stroke.
        const bool walking = !a.interact && glm::length(move) > 0.2f;
        // S722 T1408/T1409 check loss of support independently of stick input.
        bool unsupported = false;
        if (!walking) {
            // Test the footprint, not a step up. A tilted block pulled to her
            // toes can put its side above the tread that still supports her.
            const auto foot = col_.groundProbe(s_.pos + vec3(0, 0, 20), 20 + t_.stepDown);
            // tickObjects carries a rider on any dynamic contact within 40
            // below the feet, even while the ray crosses a moving bevel.
            const bool riding = foot && foot->dynamic >= 0 && foot->point.z >= s_.pos.z - 40;
            unsupported = !riding && (!foot || !standable(s_.pos, *foot));
        }
        if (!walking && s_.ropeBends) wrapRope(mountedOrigin_, mountedOrigin_);
        const auto reach = [&](vec3 root) { return ropeBentLength(s_) + glm::distance(root, ropePivot(s_)); };
        s_.ropeLength = reach(mountedOrigin_);
        if (!a.interact) stroke.ticks = stroke.slow = 0; // 0x73CA10 clears flag 0x400
        else if (stroke.ticks)
            stroke.slow = std::max(mountedSpeed_, stroke.carrierSpeed) <= tuning.restSpeed ? stroke.slow + 1 : 0;
        if (a.interact && !unsupported && canPullGrapple()) {
            // Requests 823 -> 822, blend 22. 0x7483D0 slews pitch and effort on
            // subsequent ticks. Keep the phase when the playback rate changes.
            const vec3 to = ropePivot(s_) - mountedOrigin_; // 0x748472 -> 0x699300
            const bool entering = !stroke.ticks;
            const bool begin = entering || (!s_.loop && !clipDone());
            if (entering || (!begin && !s_.loop))
                play(begin ? "grapple_pull_up_light_begin" : "grapple_pull_up_light", !begin);
            s_.vel = vec3(0);
            if (glm::length(xy(to)) > 1) s_.yaw = std::atan2(to.y, to.x);
            if (!entering) {
                const float speed = std::clamp(mountedSpeed_ / tuning.speedFast, 0.0f, 1.0f);
                const float pitch = -std::atan2(to.z - 63.21f, glm::length(xy(to))) / glm::radians(tuning.pullPitch);
                const auto slew = [&](float& v, float target) {
                    v += std::clamp(target - v, -tuning.blendStep, tuning.blendStep);
                };
                slew(stroke.pitch, std::clamp(pitch, -1.0f, 1.0f));
                slew(stroke.effort, 1.0f - speed);
                advanceClip(dt * glm::mix(tuning.rateSlow, tuning.rateFast, speed));
            }
            s_.blendGrapplePull();
            stroke.ticks = std::min(stroke.ticks + 1, tuning.pullTicks + 1);
            return;
        }
        stroke.ticks = 0;
        // A mounted grapple still allows locomotion (the Baldr gate's plate).
        // Backing out of a window keeps Lara facing into the room.
        if (walking || unsupported) {
            constexpr float kRopedWalk = 350.0f; // units/s [I]: a walk
            const vec2 dir = walking ? glm::normalize(move) : vec2(0);
            const auto* back = !a.walk && glm::dot(dir, xy(forward())) < -0.70710678f ? anims_.find("combat_runback") : nullptr;
            vec3 step = vec3(dir, 0) * (kRopedWalk * dt);
            if (back) {
                play("combat_runback", true, 0.7f);
                const double t = s_.clipTime;
                advanceClip(dt);
                step = vec3(dir, 0) * (backStep(*back, s_.clipTime) - backStep(*back, t));
            }
            const float longest = maxRope();
            if (unsupported || reach(mountedOrigin_ + step) <= longest) {
                if (walking && !back) s_.yaw = std::atan2(dir.y, dir.x);
                const vec3 before = s_.pos;
                groundMove(step, dt);
                if (s_.state == State::GrappleRappel) return;
                const vec3 root = mountedOrigin_ + (s_.pos - before);
                wrapRope(mountedOrigin_, root);
                s_.ropeLength = std::min(reach(root), longest);
                if (s_.state != State::GrapplePull) {
                    // S722, leaving the floor without a jump target. A mounted
                    // point can support a hang while the post keeps moving.
                    s_.stroke = {};
                    if (s_.state == State::Fall && ropePivot(s_).z > root.z) {
                        if (const auto wall = grappleSideWall(root)) { // T1408
                            rappelOnto(*wall, s_.vel, "grapple_rappel_wall_land");
                            return;
                        }
                        if (s_.ropeLength > s_.previousRope && s_.ropeLength > tuning.minRope && !grappleGround(root)) { // T1409
                            if (const auto wall = freeRappelWall(col_, root, ropePivot(s_), forward())) {
                                rappelOnto(*wall, s_.vel, "grapple_rappel_wall_land");
                                return;
                            }
                            s_.state = State::GrappleSwing;
                            play("grapple_rappel_free_swing_forward", true);
                            return;
                        }
                    }
                    s_.grappleUid = 0, s_.ropeBends = 0, s_.ropeLength = 0, s_.ropeMax = 0, s_.grappleUnequip = 0;
                    s_.grappleKind = GrappleKind::Ceiling;
                    return;
                }
                if (walking && !back) {
                    play("ng_walk", true);
                    advanceClip(dt);
                }
                return;
            }
            if (s_.ropeBends) {
                wrapRope(mountedOrigin_, mountedOrigin_);
                s_.ropeLength = reach(mountedOrigin_);
            }
        }
        s_.vel = vec3(0);
        play("grapple_idle", true);
        advanceClip(dt);
        return;
    }
    if (s_.state == State::GrappleRappel) { // on the wall the stick is read in its own frame (below): forward = into the wall
        const vec3 n = s_.climbNormal;
        rappel(vec2(-n.y, n.x) * a.move.x - xy(n) * a.move.y, a.interact, jumpPressed, dropPressed, dt);
        return;
    }
    // Wall run from the ground [I]: on a floor, roped to a wall anchor, with the anchor's wall (the surface closest to
    // the anchor; anchors sit a little in front of or inside it) within reach, a stick along that wall toward the point
    // below the anchor runs onto it (away from it the rope would only drag her back).
    const auto groundWallRun = [&] {
        if (s_.grappleKind != GrappleKind::Wall || glm::length(move) < 0.5f || s_.grappleAnchor.z < s_.pos.z + kHandZ) return false;
        const auto g = col_.groundProbe(s_.pos + vec3(0, 0, 50.0f), 80.0f);
        if (!g || !standable(s_.pos, *g)) return false;
        const auto a = col_.closestPoint(s_.grappleAnchor, 300.0f);
        if (!a || std::abs(a->normal.z) > kSteep) return false;
        vec3 an = glm::normalize(vec3(a->normal.x, a->normal.y, 0)); // out of the wall, on Lara's side
        if (glm::dot(an, s_.pos - a->point) < 0) an = -an;
        const auto h = col_.raycast(s_.pos + vec3(0, 0, 150.0f), -an, t_.wallOffset + kWallReach);
        if (!h || h->dynamic >= 0 || std::abs(h->normal.z) > kSteep) return false;
        const vec3 n = glm::normalize(vec3(h->normal.x, h->normal.y, 0)), right(-n.y, n.x, 0);
        const float side = glm::dot(move, xy(right));
        if (std::abs(side) < 0.5f || side * glm::dot(xy(right), xy(s_.grappleAnchor - s_.pos)) <= 0) return false;
        rappelOnto(*h, right * (side > 0 ? kWallRunSpeed : -kWallRunSpeed) + vec3(0, 0, kWallRunLift),
                   side > 0 ? "ng_ground_to_wallrun_right" : "ng_ground_to_wallrun_left");
        return true;
    };
    if (s_.state == State::GrappleThrow) {
        float fly = 0;
        const float launch = throwTime(anims_, s_, nullptr, &fly) - fly;
        if (s_.flight < launch && s_.flight + dt >= launch) s_.grappleRecoil = s_.flight + dt - launch;
        s_.flight += dt;
        advanceClip(dt);
        if (s_.flight < throwTime(anims_, s_) || groundWallRun()) return; // the hook still on its way
        s_.flight = 0;
        s_.state = s_.grappleKind == GrappleKind::Mounted ? State::GrapplePull : State::GrappleSwing;
        play("grapple_idle", true);
        return;
    }
    if (dropPressed) { releaseGrapple(false); return; }
    if (groundWallRun()) return;

    const vec3 oldHand = s_.pos + vec3(0, 0, kHandZ);
    // On a floor with the rope in hand (chart S705 / S722 grapple_idle: the ordinary ground set, the rope kept): she
    // walks with the stick, the rope following her taut [I speed, rope take-up]. Off an edge under the anchor she is
    // on the rope (T1409), and Jump takes her into the gap with it (T1407 at an edge, else the jump S752 -> S753 that
    // T1387 turns into the hang on its way down; the standing jump as the free one [I]).
    const auto takeoff = [&] { // S752, then S753's launch (kTakeoffTime)
        advanceClip(dt);
        s_.prepTime += dt;
        const vec3 step = forward() * (std::min(kTakeoffSpeed, kTakeoffV0 + kTakeoffAcc * s_.prepTime) * dt), level = s_.pos + step;
        if (const auto g = col_.groundProbe(level + vec3(0, 0, 20.0f), 30.0f); g && standable(level, *g)) groundMove(step, dt);
        else s_.pos = level; // past the edge, level
        s_.vel = vec3(0);
        wrapRope(oldHand, s_.pos + vec3(0, 0, kHandZ));
        s_.ropeLength = std::clamp(ropeBentLength(s_) + glm::distance(s_.pos + vec3(0, 0, kHandZ), ropePivot(s_)), anims_.grapple.minRope, maxRope());
        if (s_.prepTime < kTakeoffTime - 1e-4f) return;
        s_.vel = forward() * kRopedJumpSpeed + vec3(0, 0, t_.jumpVz);
        s_.fallStartZ = s_.pos.z;
        play("combat_jumpf_inair_grapple_attached", false);
    };
    if (s_.clip == "combat_jumpf_takeoff") { takeoff(); return; }
    const auto feet = col_.groundProbe(s_.pos + vec3(0, 0, 20.0f), 30.0f);
    const bool grounded = feet && s_.vel.z <= 0 && standable(s_.pos, *feet);
    if (mountedTakeoff) {
        if (!grounded || !roomToStand()) { releaseGrapple(true); return; }
        s_.stroke = {};
        s_.state = State::GrappleSwing;
    }
    if (grounded) {
        // S399 T471: after eight chart frames, ground contact lands even on the
        // return arc. Don't let the roped walk pay out line before that landing.
        if (s_.clip.starts_with("grapple_rappel_free_swing_") && s_.clipTime >= 8.0 / 30.0) {
            s_.pos.z = feet->point.z;
            standUp();
            return;
        }
        const float tugLeft = ropeTugging() ? s_.flight : 0.0f; // on the ground `flight` times her tug (ropeTugging)
        s_.flight = 0, s_.savingGrab = 0, s_.wallTime = 0;
        const float m = glm::length(move);
        const vec2 dir = m > 0.2f ? move / m : xy(forward());
        if (jumpPressed) {
            s_.yaw = yawOf(dir);
            if (m > 0.2f) { // the take-off moves her on the press's own tick (Wine: 14.85 at tick 204)
                s_.prepTime = 0;
                play("combat_jumpf_takeoff", false);
                takeoff();
                return;
            }
            s_.vel = vec3(0, 0, t_.jumpVz);
            play("grapple_rappel_free_jumpon", false);
            return;
        }
        s_.vel = vec3(0);
        // Interact pressed: she braces and tugs the rope toward her last bend for kTugTime (tru.exe under Wine, l4_temple
        // east ledge roped to post 4951: the pull state, 0.2 s for a 0.2 s tap and 0.215 s with E held 6 s, then the
        // roped idle; she stays where she is); World::stepPhysics pulls the rope's bends on loose bodies meanwhile [I:
        // the clip, the mounted pulls' set].
        if (s_.flight = tugLeft > 0 ? tugLeft - dt : s_.buttons.interact.pressed() ? kTugTime : 0.0f; s_.flight > 0) {
            const vec3 to = ropePivot(s_) - s_.pos;
            if (glm::length(xy(to)) > 1.0f) s_.yaw = yawOf(xy(to));
            play(to.z > 400 + kHandZ ? "grapple_pull_up_light_begin" : to.z < kHandZ - 400 ? "grapple_pull_down_light_begin" : "grapple_pull_mid_light_begin", false);
            wrapRope(oldHand, s_.pos + vec3(0, 0, kHandZ));
            return;
        }
        s_.flight = 0;
        // Roped idle, the stick pushed off the line to the anchor first plays a step on the spot (S722 T1417 / T1418 ->
        // S720 grapple_idle_lfoot, T1420 / T1421 -> S719 _rfoot, T1425 / T1426 -> S721 _turn): condition 0x192 values
        // 0x19E..0x1A1 sort the stick's world yaw minus the heading to the target point (0x7612D0 PSCCF_MoveDir) into
        // the ahead / behind / left / right sectors of 0x785FB0 PSCCF_MoveDir_ClassifySector [I: sector bounds +-45 / +-135 deg, the rope's pivot as
        // the target point, the yaw turned at once].
        if (s_.clip.starts_with("grapple_idle_") && !clipDone()) { advanceClip(dt); return; }
        if (const vec2 to = xy(ropePivot(s_) - s_.pos); m > 0.2f && s_.clip == "grapple_idle" && glm::length(to) > 1.0f) {
            const float a = std::remainder(yawOf(dir) - yawOf(to), 6.2831853f), q = std::abs(a);
            if (q > 0.7853982f) {
                s_.yaw = yawOf(dir);
                play(q > 2.3561945f ? "grapple_idle_turn" : a > 0 ? "grapple_idle_lfoot" : "grapple_idle_rfoot", false);
                advanceClip(dt);
                return;
            }
        }
        // Held, the stick walks first and runs once the clip has run 0.25 s (the ordinary ground set's walk-then-run) [I: the delay; the take of
        // the chapel's stick jump holds Forward 12 ticks before the jump over a walk's 60 units and rope 3456, the hall's run 17.8 a tick later]
        const bool run = m > 0.7f && (s_.clip == "ng_run" || (s_.clip == "ng_walk" && s_.clipTime >= kRopedRunAfter));
        const float speed = run ? kRopedRun : kRopedWalk;
        if (m > 0.2f && ropeBentLength(s_) + glm::distance(s_.pos + vec3(dir * (speed * dt), kHandZ), ropePivot(s_)) <= maxRope()) {
            s_.yaw = yawOf(dir);
            groundMove(vec3(dir, 0) * (speed * dt), dt);
            if (s_.state != State::GrappleSwing) { // off an edge
                if (s_.state == State::Fall && ropePivot(s_).z > s_.pos.z + kHandZ) {
                    s_.state = State::GrappleSwing;
                    play("grapple_rappel_free_swing_forward", true);
                } else {
                    s_.grappleUid = 0, s_.ropeBends = 0, s_.ropeLength = 0, s_.ropeMax = 0, s_.grappleUnequip = 0;
                    s_.grappleKind = GrappleKind::Ceiling;
                }
                return;
            }
            play(run ? "ng_run" : "ng_walk", true);
            advanceClip(dt); // the gait plays (its clock also times the walk-then-run)
        } else {
            play("grapple_idle", true); // S723
        }
        wrapRope(oldHand, s_.pos + vec3(0, 0, kHandZ));
        s_.ropeLength = std::clamp(ropeBentLength(s_) + glm::distance(s_.pos + vec3(0, 0, kHandZ), ropePivot(s_)), anims_.grapple.minRope, maxRope());
        return;
    }
    const bool stickJump = s_.clip == "combat_jumpf_inair_grapple_attached"; // S753: no rope state (no jump off, no stick)
    if (jumpPressed && !stickJump) { jumpOffRope(move); return; }

    // Hanging on the rope [O tru.exe 0x746F60 PlayerGrapple_UpdateFreeSwing]. The stick is read against her facing, which stays while she swings.
    vec3 vel = s_.vel;
    const bool jumping0 = stickJump || s_.clip == "grapple_rappel_free_jumpon"; // her own jump, not yet a hang (below)
    const vec3 pivot = ropePivot(s_);
    // Hanging, the rope runs from the pivot to the rope body at her position (below): its hand end is kHandZ up that line,
    // not straight over her root (the same where she hangs straight down).
    const auto onRope = [&](vec3 root) {
        const vec3 d = root - pivot;
        const float l = glm::length(d);
        return jumping0 || l <= kHandZ ? root + vec3(0, 0, kHandZ) : pivot + d * (1.0f - kHandZ / l);
    };
    const vec3 hand0 = onRope(s_.pos), ropeV = hand0 - pivot;
    const float ropeNow = glm::length(ropeV);
    const float angle = ropeNow > 1.0f ? std::acos(std::clamp(-ropeV.z / ropeNow, -1.0f, 1.0f)) : 0.0f; // from straight down
    const bool outward = glm::dot(xy(ropeV), xy(vel)) > 0; // getting farther from under the pivot
    const vec2 f = xy(forward());
    // The stick in its own frame, not the camera's (tru.exe reads the pad's angle and deflection, input +0x10 stickAngle / +0x18 stickDeflection):
    // forward = along her facing, `side` > 0 = left.
    const float m = stickJump || glm::length(a.move) < kStickDead ? 0.0f : std::min(1.0f, glm::length(a.move));
    const float fwd = m > 0 ? a.move.y / glm::length(a.move) : 0.0f, side = m > 0 ? -a.move.x / glm::length(a.move) : 0.0f;
    const bool wasDriven = s_.flight > 0;
    std::string_view ropeClip;
    if (a.interact) { // Interact held: the stick climbs the rope (chart S391 -> S395 / S392), never drives the swing
        s_.flight = 0, s_.savingGrab = 0;
        if (m > 0 && std::abs(fwd) > kClimbAxis && angle <= kClimbLockAngle) {
            if (fwd > 0) {
                // climbing beside a wall under the pivot she gets onto it (grapple_rappel_free_overhang_ascend, then
                // the rappel; S421 -> S314). OverhangDetected hanging free: probes at kOverhangUp over her root, front
                // then 90 degrees round each time; the lip is the top found by a ray up from 31.6 inside and 158 below
                // the contact (else the contact).
                const vec3 o = s_.pos + vec3(0, 0, kOverhangUp);
                vec2 d = f;
                for (int k = 0; k < 4; ++k, d = vec2(-d.y, d.x)) {
                    const auto h = col_.raycast(o, vec3(d, 0), kOverhangNear);
                    if (!h || h->dynamic >= 0 || std::abs(h->normal.z) >= 0.5f) continue; // 60..120 degrees from up
                    float lip = h->point.z;
                    if (const auto top = col_.raycast(h->point - h->normal * 31.605f - vec3(0, 0, 158.025f), {0, 0, 1}, 173.8275f)) lip = top->point.z;
                    if (lip < pivot.z - 158.025f) { rappelOnto(*h, vec3(0), "grapple_rappel_free_overhang_ascend"); return; }
                }
                s_.ropeLength = std::max(anims_.grapple.minRope, s_.ropeLength - kFreeAscend * fwd * m * dt);
                ropeClip = "grapple_rappel_free_ascend";
            } else {
                s_.ropeLength = std::min(maxRope(), s_.ropeLength - kFreeDescend * fwd * m * dt);
                ropeClip = "grapple_rappel_free_descend";
            }
        }
    } else {
        // The swing is driven while the stick is along her facing, forward or back, and kPumpHold after it left; from
        // rest only forward starts it; held back for kPumpBackCut it stops.
        const bool onAxis = m > 0 && std::abs(fwd) > kPumpAxis, back = onAxis && fwd < 0;
        s_.savingGrab = back ? s_.savingGrab + dt : 0.0f;
        if (onAxis && (wasDriven || !back)) s_.flight = kPumpHold;
        else s_.flight = std::max(0.0f, s_.flight - dt);
        if (s_.savingGrab > kPumpBackCut) s_.flight = 0;
    }
    const bool driven = s_.flight > 0;
    const bool over = angle > kSwingMaxAngle && outward;
    if (over) vel -= vel * std::min(1.0f, kOverBrake / kBodyMass * 30.0f * dt);
    if (driven) {
        s_.wallTime = 0;
        if (!over) { // the push follows her motion: forward while she swings forward (or hangs still), back while she swings back
            const bool goingFwd = glm::dot(xy(vel), f) >= 0;
            const float acc = ropeTable(goingFwd ? kPumpFwd : kPumpBack, ropeNow, maxRope());
            vel += vec3(f, 0) * ((goingFwd ? acc : -acc) * m * dt);
        }
        // motion across her swing is braked (a force of kSideBrake x that share of her motion)
        if (const vec3 across = glm::cross(ropeV, vec3(f, 0)); glm::length(across) > 1e-3f && glm::length(vel) > 1e-3f) {
            const vec3 s = glm::normalize(across);
            const float share = glm::dot(glm::normalize(vel), s), dv = kSideBrake / kBodyMass * 900.0f * dt * std::abs(share);
            vel -= s * std::clamp(glm::dot(vel, s), -dv, dv);
        }
    } else {
        // Not swinging: left / right turns her on the rope (grapple_rappel_free_rotate_*), eased in; going outward she is braked.
        if (m > 0 && std::abs(side) > kClimbAxis) {
            s_.wallTime += dt;
            const float ease = 0.5f * (1.0f - std::cos(3.1415927f * std::min(1.0f, s_.wallTime / kTurnRamp)));
            s_.yaw += (side > 0 ? kTurnRate : -kTurnRate) * ease * dt;
            if (const std::string_view turn = side > 0 ? "grapple_rappel_free_rotate_left" : "grapple_rappel_free_rotate_right"; ropeClip.empty() && anims_.find(turn)) ropeClip = turn;
        } else {
            s_.wallTime = 0;
        }
        if (outward) vel -= vel * std::min(1.0f, kRestBrake / kBodyMass * 30.0f * dt);
    }
    if (stickJump) vel = s_.vel, s_.flight = 0; // Wine: 1043.0 along held from the launch to the hang, unbraked
    if (const float sp = glm::length(vel); sp > kFreeMaxSpeed) vel *= kFreeMaxSpeed / sp;
    vec3 p;
    if (jumping0) { // her own jump: the rope still slack, Lara's flight gravity
        // S753 moves on the tick's mean speed (Wine chapel take, ticks 217 -> 218: 23.30 up from 1441.2 = (1441.2 - 85.9 / 2) / 60)
        p = s_.pos + (stickJump ? vel - vec3(0, 0, 0.5f * t_.gravity * dt) : vel - vec3(0, 0, t_.gravity * dt)) * dt;
        vel.z -= t_.gravity * dt;
    } else {
        // Hanging: the rope body on Jolt (physics::stepRopeSwing) under the rope's gravity, damped. tru.exe's body sits at
        // her position (0x6A4570 Rope_CreateBody: z = her root bone's) and its rope joint holds that, not the hand: under Wine (l3_chapel ring
        // 4744, free decay) a pendulum about the fitted pivot through her position (radius 2960 .. 2993) needs 7813 units/s^2,
        // the data's 8.5 / frame^2 (7650) within 2%; one 400 shorter would need 6760. Ours keeps the rope's length to the
        // hand (kHandZ above her position: bends, walls, the jump's slack), so the body's rope is that plus kHandZ: the same
        // where she hangs straight down, and the pendulum as long as tru.exe's.
        const float bodyRope = std::max(1.0f, s_.ropeLength - ropeBentLength(s_)) + kHandZ;
        // The rope's length changes at the data's rates (0x746F60 PlayerGrapple_UpdateFreeSwing sets +0xC0 = stick x +0x9E4 / +0x9E8; 0x6A4A40
        // GrappleRope_UpdateLength takes it off joint +0x90 x timeMult each frame), but her body follows that length softly:
        // under Wine (l3_chapel ring 4744, chapel_swing_jump_off_birth_hp) Interact + back for 0.8 s dropped her 611 while the
        // rope paid out 986 (970 in all, most of it after the stick) and Interact + forward for 1 s raised her 505 while it
        // took in 711 (674 in all), peaking at 1017 / 525 units/s. A spring-damper on the length, damping ratio 1.5, gives
        // those with w 8.75 rad/s paying out and 11 taking in in ours [O Wine fit per direction; the joint's own law is not
        // decoded [I]]. Its state is her distance from the pivot and her speed along the rope: nothing kept beside them.
        const vec3 out0 = s_.pos - pivot;
        const float d0 = glm::length(out0), rd = d0 > 1.0f ? glm::dot(vel, out0) / d0 : 0.0f;
        const float w = bodyRope < d0 ? kRopeFollowIn : kRopeFollowOut;
        const float rdNext = rd + (w * w * (bodyRope - d0) - 2.0f * kRopeFollowZeta * w * rd) * dt;
        // Both ways (climbing she hangs below the shortened rope a while), never further out than the rope or where she is.
        const float hold = std::clamp(d0 + rdNext * dt, 1.0f, std::max(bodyRope, d0));
        physics::RopeSwing body{pivot, hold, s_.pos, vel, kBodyMass, kRopeGravity, kBodyDamp * 30.0f};
        physics::stepRopeSwing(body, dt);
        p = body.pos, vel = body.vel;
        if (const vec3 d = p - pivot; glm::length(d) > hold) { // what Jolt's position step left over (a shortened rope)
            const vec3 r = glm::normalize(d);
            p = pivot + r * hold;
            if (const float radial = glm::dot(vel, r); radial > rdNext) vel -= r * (radial - rdNext);
        }
    }
    // Her jump with the rope is no hang until it comes down with no ground under her (chart T1387 / T291: velocity
    // downward, GroundDetected 0): until then the rope still follows her.
    // Coming down, the rope takes up its slack as long as she gets nearer the pivot and is taut at the least distance
    // she reached (attachGrapple: tru.exe under Wine, both l2_maproom jumps toward ring 2595).
    const float reach = ropeBentLength(s_) + glm::distance(p + vec3(0, 0, kHandZ), pivot);
    const bool jumping = jumping0 && (vel.z > 0 || col_.groundProbe(p + vec3(0, 0, 50.0f), 50.0f + kHangClear) ||
                                      (stickJump ? s_.fallStartZ - p.z < kRopedHangFall : reach < s_.ropeLength - 0.5f));
    if (jumping || stickJump) s_.ropeLength = std::clamp(reach, anims_.grapple.minRope, maxRope()); // S753: her distance, the hang's tick too
    const float free = std::max(1.0f, s_.ropeLength - ropeBentLength(s_));
    if (jumping0) ropeConstrain(s_, p, vel); // hanging, the rope body's joint held her
    // Feet onto a wall: rappel on it; coming down onto a floor lands her (off a taut rope she lets go; her own jump
    // with the rope slack keeps it); other contacts (overhangs, objects) stop the motion into them. Objects block her
    // too, by the rope body (0x6A4570 Rope_CreateBody: a radius-30 sphere, shape flags 0xF) at her root segment (0x7455C0 Grapple_UpdateSwingOrientation_guess
    // hangs her under it: lara.drm segment 1, 325.7 up): under Wine (chapel take, tick 792 -> 796) the forward swing hits
    // the closed stairhall door 4835 (its face at x -10813.4), her position at x -10832, drops from 4371 to 2411 units/s and
    // slides up it, still swinging free; ours stops the sphere at the face, her at -10783.4 [O Wine; rappel / landing on
    // objects not seen: terrain only].
    const bool goingOut = glm::dot(xy(vel), xy(p - pivot)) >= 0.0f; // swinging outward, not coming in over a step on the way down
    if (const vec3 step = p - s_.pos; glm::length(step) > 1e-4f) {
        auto h = col_.sweepSphere(s_.pos + vec3(0, 0, t_.wallOffset), t_.wallOffset, step);
        if (h && h->dynamic >= 0 && !jumping0) h = col_.sweepSphere(s_.pos + vec3(0, 0, kBodyZ), kBodyRadius, step);
        if (h) {
            if (h->dynamic < 0 && std::abs(h->normal.z) <= kSteep && glm::dot(vel, h->normal) < 0) {
                const vec3 n = glm::normalize(vec3(h->normal.x, h->normal.y, 0)), right(-n.y, n.x, 0);
                const float along = glm::dot(vel, right);
                rappelOnto(*h, vel, along > 150.0f ? "grapple_rappel_wall_land_right"
                                    : along < -150.0f ? "grapple_rappel_wall_land_left" : "grapple_rappel_wall_land");
                return;
            }
            if (const vec3 at = s_.pos + step * h->t; h->dynamic < 0 && h->normal.z >= t_.minFloorNormalZ && vel.z < -300.0f) // [I] landing speed
                if (const auto g = col_.groundProbe(at + vec3(0, 0, 50.0f), 80.0f); g && standable(at, *g)) {
                    const vec3 foot(xy(at), g->point.z);
                    const bool kept = jumping || glm::distance(foot + vec3(0, 0, kHandZ), pivot) < free - 20.0f; // her jump, or slack: the rope is kept
                    // A taut swing passes a step mid-arc (tru.exe under Wine swings on from the prologue balcony's run-off); only out at the end of the arc it lands, as below [I]
                    if (kept || (goingOut && glm::length(xy(foot - pivot)) > 0.3f * free)) {
                        s_.pos = foot;
                        if (kept) s_.vel = vec3(0);
                        else standUp();
                        return;
                    }
                }
            const vec3 rest = step * (1.0f - h->t);
            p = s_.pos + step * h->t + h->normal * 0.5f + rest - h->normal * glm::dot(rest, h->normal); // slide [I]
            vel -= h->normal * std::min(0.0f, glm::dot(vel, h->normal));
        }
    }
    // Out at the end of the arc (not hanging under the anchor), coming down from the air just over a floor while going out, or rising
    // past its level over it: lands on it, e.g. the far ledge of a wall run (chart T471: GroundDetected) [I window]. Coming in
    // down the arc she swings on over a step, as tru.exe does (the run-off from the prologue balcony).
    if (!jumping && glm::length(xy(p - pivot)) > 0.3f * free)
        if (const auto g = col_.groundProbe(p + vec3(0, 0, 50.0f), 90.0f);
            g && g->normal.z >= t_.minFloorNormalZ && (vel.z <= 0 ? goingOut && s_.pos.z > g->point.z + 2.0f : p.z >= g->point.z - 20.0f) && standable(p, *g)) {
            s_.pos = vec3(xy(p), g->point.z);
            standUp();
            return;
        }
    s_.pos = p;
    s_.vel = vel;
    wrapRope(hand0, onRope(p));

    // Off an overhang: its drop clips play out (_begin, then _descend; state chart S379 -> S378) as she swings.
    if (overhangDrop(s_.clip)) {
        if (!clipDone()) { advanceClip(dt); return; }
        if (s_.clip == "grapple_rappel_overhang_descend_begin") { play("grapple_rappel_overhang_descend", false); return; }
    }
    if (jumping) { advanceClip(dt); return; } // the jump into the gap
    const bool holdOneShot = ropeOneShot(s_.clip) && !clipDone();
    if (ropeClip == "grapple_rappel_free_descend") { // S392 _descend_start, then S396 _descend
        if (s_.clip != ropeClip && !(s_.clip == "grapple_rappel_free_descend_start" && !clipDone()))
            play(s_.clip == "grapple_rappel_free_descend_start" ? ropeClip : "grapple_rappel_free_descend_start", s_.clip == "grapple_rappel_free_descend_start");
    } else if (!ropeClip.empty()) {
        play(ropeClip, true);
    } else if (a.interact && m > 0 && std::abs(fwd) > kClimbAxis &&
               (s_.clip == "grapple_rappel_free_descend" || s_.clip == "grapple_rappel_free_descend_start" ||
                s_.clip == "grapple_rappel_free_ascend")) {
        // still climbing, held only by the swing's angle (kClimbLockAngle): the climb clip runs on [I]
        if (s_.clip == "grapple_rappel_free_descend_start" && clipDone()) play("grapple_rappel_free_descend", true);
    } else if (s_.clip == "grapple_rappel_free_descend" || s_.clip == "grapple_rappel_free_descend_start") { // S393 / S394: the climb stops
        play("grapple_rappel_free_descend_stop", false);
    } else if (s_.clip == "grapple_rappel_free_ascend") {
        play("grapple_rappel_free_ascend_stop", false);
    } else if (holdOneShot) {
    } else if (driven || glm::length(xy(vel)) > 80.0f) {
        // S404 / S405 forward, S402 backward; turning back she plays the swing's end (S400 / S401 / S403) [I: when]
        const bool fwd = glm::dot(xy(vel), f) >= 0;
        if (s_.clip == "grapple_rappel_free_swing_forward" && !fwd) play("grapple_rappel_free_swing_forward_end", false);
        else if (s_.clip == "grapple_rappel_free_swing_backward" && fwd) play("grapple_rappel_free_swing_backward_end", false);
        else play(fwd ? "grapple_rappel_free_swing_forward" : "grapple_rappel_free_swing_backward", true);
    } else {
        play("grapple_rappel_free_active_middle", true); // hanging still: S382 / S391 node 198's middle anim [I: not blended]
    }
    advanceClip(dt);
}

} // namespace ou::game
