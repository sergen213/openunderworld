// Group J of Lara's chart: the jump / air conditions, the jump-target markup class, the combat / carry / grapple /
// water-depth edges of the ground states and the jump / air / landing / camera actions (docs/re/PLAYER_CHART.md
// "Conditions", "Actions"; ownership openunderworld-work/chart/conditions_owner.json / actions_owner.json, by_group J).
// Behaviour after tru.exe; addresses cited per function, evidence [O] read in the exe / data, [I] inferred. Conditions
// return the raw truth (the runtime applies the negation) except the side-effect conditions 0x8FC / 0x8FE / 0x900,
// which tru.exe makes true whatever their negation (handled at registration: their negate bit is never set in
// lara.drm, catalog usage). A condition whose game state the context cannot give returns unported().
//
// Not registered (they stay counted unported in ChartRuntime::stats), with the reason:
//   0x2C4 (global 0xFAE440 g_GrappleGlobalFlag),
//   0x2D7 (grapple rope geometry ours does not keep), 0x2AF (markup move vector +0x6F0 markupMoveVector), 0x32F (anim root
//   offset), 0x591 / 0x60F (engagement context +0x854), 0x5DE / 0x5DF (portable data +0x18), 0x7D3 / 0x7D7 / 0x7D8 /
//   0x7DA / 0x7DB (targeting slots 5 / 6), 0x8A0 (tru.exe inventory slot index). Registered but answered by the
//   context, nullopt in shadow mode: 0x217 (the wall probe), 0x385 / 0x386 (combat object +0x50), 0x403 (combat flag
//   bit 10), 0x401 / 0x404 / 0x408 (the upper chart is not run beside Lara's).
#include "game/Game.hpp"
#include "game/Chart.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <numbers>

namespace ou::game::chart {

namespace {

using JEffect = ChartContext::JEffect;
constexpr float kPi = std::numbers::pi_v<float>;

int mode(const Cond& c) { return c.fromVariable() ? 1000 : c.value; } // 0x781FF0 SCCond_GetMode

// 0x783BD0 ChartCond_CompareFloat: float compare of the condition's value (a variable's for group 1000) against x: mode 1 value <= x, mode 2
// value >= x, else |x - value| <= 1e-8.
bool cmpF(ChartContext& ctx, const Cond& c, float x, int m) {
    const float v = ctx.chart().valueF(c);
    if (m == 1) return v <= x;
    if (m == 2) return v >= x;
    return std::fabs(x - v) <= 1e-8f;
}
// 0x782B40 SCCond_CompareInt: int compare: mode 1 value <= x, mode 2 x <= value, else ==.
bool cmpI(ChartContext& ctx, const Cond& c, int x, int m) {
    const int v = ctx.chart().value(c);
    if (m == 1) return v <= x;
    if (m == 2) return x <= v;
    return x == v;
}
// 0/1 boolean test of the PSCCF_* family: value 0 -> !b, 1 -> b, any other ("unhandled condition") -> false.
bool flag01(const Cond& c, bool b) {
    switch (mode(c)) {
    case 0: return !b;
    case 1: return b;
    default: return false;
    }
}

// 0x782D70 (SCCondTest_DeferStatusCheck): the predicate once per chart update, kept with the previous update's value:
// cache = (old & 1) << 1 | now. Value 0 !now, 1 now, 2 falling edge, 3 rising edge; group 1000 / other -> false.
template <class F>
bool edge(ChartContext& ctx, const Cond& c, F pred) {
    ChartRuntime& rt = ctx.chart();
    auto& cache = rt.cache(c.id);
    if (cache.frame != rt.frame()) {
        const std::optional<bool> now = pred();
        if (!now) return rt.unported(c);
        cache = {rt.frame(), ((cache.value & 1) << 1) | (*now ? 1 : 0)};
    }
    const int bits = cache.value & 3;
    switch (mode(c)) {
    case 0: return !(bits & 1);
    case 1: return bits & 1;
    case 2: return bits == 2;
    case 3: return bits == 1;
    default: return false;
    }
}

// Player +0xA64 jumpTarget as the chart sees it: the target its own actions set (ChartContext::chartTarget), else the game's.
// A game target the chart handed on (handedTarget) no longer counts.
ChartContext::MarkupSlot gameTarget(ChartContext& ctx) {
    const auto t = ctx.jumpTarget();
    if (ctx.handedTarget >= 0 && t.markup != ctx.handedTarget) ctx.handedTarget = -1;
    return ctx.handedTarget >= 0 ? ChartContext::MarkupSlot{} : t;
}
ChartContext::MarkupSlot jt(ChartContext& ctx) { return ctx.chartTarget.target ? ctx.chartTarget.target : gameTarget(ctx); }
} // namespace

ChartContext::MarkupSlot chartJumpTarget(ChartContext& ctx) { return jt(ctx); }
void clearChartTarget(ChartContext& ctx) {
    if (const auto t = jt(ctx)) ctx.targetPoint = t.point;
    ctx.chartTarget = {};
}
glm::vec3 chartTargetPoint(ChartContext& ctx) {
    const auto t = jt(ctx);
    return t ? t.point : ctx.targetPoint;
}

namespace {
std::optional<uint32_t> jtFlags(ChartContext& ctx) {
    if (ctx.chartTarget.target) return ctx.chartTarget.flags;
    return gameTarget(ctx) ? ctx.jumpQueryFlags() : std::optional<uint32_t>(0u);
}
std::optional<int> jtType(ChartContext& ctx) {
    if (ctx.chartTarget.target) return ctx.chartTarget.type;
    return gameTarget(ctx) ? ctx.jumpTargetType() : std::optional<int>(0);
}

// ---- conditions ----

// 0x1F (0x76F5D0 PSCCF_BoneZDelta): bone 0 z of the current matrices (instance +0x90 segmentMatrices +0x38) minus the previous ones' (+0x94 prevBoneMatrices) >= value
// (0x783BD0 ChartCond_CompareFloat mode 1; all uses are variables 378..381).
bool boneZDelta(ChartContext& ctx, const Cond& c) {
    const auto d = ctx.boneRise();
    if (!d) return ctx.chart().unported(c);
    return cmpF(ctx, c, *d, 1);
}

// 0x1F8 (0x762C60, PSCCF_IsFalling; 0x1F6 shares it): instance +0x14 flags_14 bit 19, which the ground check 0x5DCE20 Instance_GroundCheck clears and
// sets when it finds no floor (posting message 0x1CC).
bool isFalling(ChartContext& ctx, const Cond& c) {
    const auto b = ctx.noFloor();
    if (!b) return ctx.chart().unported(c);
    return flag01(c, *b);
}

// 0x20A (0x762FC0 PSCCF_IsFalling_762FC0): agent byte +0x3EC. Cleared when the chart starts (0x768B60 StateControlState::Start); set by message 0x1CC's handler
// 0x759900 RollState::HandleMessage when the ground check lost the floor with velocity z under player data short +0x256 fallVelocityThreshold (then player state
// 0x13), and by 0x71FFE0 Player_HandleMessage. Ours posts no 0x1CC: it stays 0 [O read; ours never sets it].
bool fastFall(ChartContext& ctx, const Cond& c) { return flag01(c, ctx.chart().field(0x3EC) != 0); }

// 0x20C (0x763910 PSCCF_VelocityDownward): instance velocity +0x2A0 not ~0 (0x49AFA0 Vec3_IsZero) and pointing down.
bool velocityDown(ChartContext& ctx, const Cond& c) {
    const auto v = ctx.velocity();
    if (!v) return ctx.chart().unported(c);
    const bool b = glm::dot(*v, *v) > 1e-12f && glm::normalize(*v).z < 0;
    return flag01(c, b);
}

// 0x217 (0x763490 PSCCF_WallJumpCollide -> 0x759800 WallJump_ProbeIsCollide): the wall probe 0x7594C0 WallJump_Probe answered 1 (a wall met that is no wall jump), cached per update.
bool wallJumpCollide(ChartContext& ctx, const Cond& c) {
    ChartRuntime& rt = ctx.chart();
    auto& cache = rt.cache(c.id);
    if (cache.frame != rt.frame()) {
        const auto r = ctx.wallJumpProbe();
        if (!r) return rt.unported(c);
        cache = {rt.frame(), *r == 1};
    }
    return flag01(c, cache.value != 0);
}

// 0x20B (0x763330, PSCCF_WallJumpAnticipate; group A's id, handed over): cached per update, 0x759260 WallJump_Anticipate = false when the
// jump query in effect (+0xA84 jumpQuery) has +0x2C flag 0x80, else the wall rays with player data byte +0x820 ledgeGrabProbes frames' lookahead.
bool wallJumpAnticipate(ChartContext& ctx, const Cond& c) {
    ChartRuntime& rt = ctx.chart();
    auto& cache = rt.cache(c.id);
    if (cache.frame != rt.frame()) {
        const auto r = ctx.wallJumpAnticipate(float(rt.charts().data<uint8_t>(0x820)));
        if (!r) return rt.unported(c);
        cache = {rt.frame(), *r ? 1 : 0};
    }
    return flag01(c, cache.value != 0);
}

// 0x21A (0x765FB0 PSCCF_ScriptContextualAnimAllowed_765FB0 -> 0x782D70 SCCondTest_DeferStatusCheck, cb 0x765FA0 PSCCF_WeaponFlag22_Callback -> 0x6E66C0 Combat_IsHeadShotLatched): (player +0x504 combatObject) +0x1FC flags bit 22, the head-shot latch.
bool headShotLatch(ChartContext& ctx, const Cond& c) { return edge(ctx, c, [&] { return ctx.combatFlag(22); }); }
// 0x403 (0x765530 PSCCF_WeaponFlag10, cb 0x765510 PSCCF_WeaponFlag10_Callback): bit 10 of the same flags.
bool combatFlag10(ChartContext& ctx, const Cond& c) { return edge(ctx, c, [&] { return ctx.combatFlag(10); }); }
// 0x417 (0x765620 PSCCF_CombatFlag27, cb 0x765600 PSCCF_CombatFlag27_Callback): bit 27 (focused fire / adrenaline mode).
bool combatFlag27(ChartContext& ctx, const Cond& c) { return edge(ctx, c, [&] { return ctx.combatFlag(27); }); }
// 0x385 (0x763BA0 PSCCF_InCombatMode_Deferred, cb 0x763B80 PSCCF_InCombatMode_Callback): (player +0x504) +0x50 mode != 0. 0x386 (0x763BE0 PSCCF_CombatMode4, cb 0x763BC0 PSCCF_CombatMode4_Pred): == 4.
bool combatMode(ChartContext& ctx, const Cond& c) {
    return edge(ctx, c, [&]() -> std::optional<bool> {
        const auto m = ctx.combatObjectMode();
        if (!m) return std::nullopt;
        return c.id == 0x385 ? *m != 0 : *m == 4;
    });
}
// 0x401 / 0x404 / 0x408 (0x765420 PSCCF_UpperStateProp401 / 0x7654F0 PSCCF_UpperStateProp404 / 0x765470 PSCCF_UpperStateProp408): the upper-body chart's current state's bool property of the
// same id (0x6EEF00 Chart_GetCurrentStateBoolProp on player +0xF14 upperBodyChart), false when absent.
bool upperProp(ChartContext& ctx, const Cond& c) { return edge(ctx, c, [&] { return ctx.upperProp(uint16_t(c.id)); }); }

// 0x741670 Markup_IsSegment0NearUpright: a pole's first segment (0x5C3AA0 MarkUp_GetSegmentEnds ends, 0x49F0B0 Vector_AngleFromHorizontal angle from the horizontal) within the global markup
// settings' +0x180 degrees of upright [I: +0x180 not read; taken as +0x184 levelAngle's 40 degrees (markupLevel)].
bool markupUpright(ChartContext& ctx, const ChartContext::MarkupSlot& m) {
    if (!m || !(m.flags & 0xC000000)) return false;
    const auto s = ctx.markupSegment(m.markup, 0);
    if (!s) return false;
    const glm::vec3 d = s->first - s->second;
    const float pitch = std::abs(std::atan2(-d.z, glm::length(glm::vec2(d))));
    return std::abs(pitch - glm::radians(90.0f)) <= glm::radians(40.0f);
}

// 0x6EC440 Markup_GetClassWord: the class word of a markup (what 0x770240 JumpTarget_SetFromCandidate stores in the jump target's +0xA6C targetClassWord): 0x8000000 when 0x5D5770 Markup_IsPoleUprightOrLevel
// passes (flags & 0xE000000 and 0x741720 Markup_IsSegment0Upright / 0x733F60 Markup_IsLevelEnough: segment 0 near upright / near level), else the first of the flag
// bits 0x1000000, 0x800000, 0x20000000, 0x400000, 0x40000000, 0x80000, 0x40000, 0x20000, 0x10, 0x8000 it carries, else
// flags & 0x10000 [O: disassembly; 0x741720 Markup_IsSegment0Upright as markupUpright, I].
uint32_t markupClassWord(ChartContext& ctx, const ChartContext::MarkupSlot& m) {
    const uint32_t f = m.flags;
    if ((f & 0xE000000u) && (markupUpright(ctx, m) || markupLevel(ctx, m))) return 0x8000000u;
    for (const uint32_t b : {0x1000000u, 0x800000u, 0x20000000u, 0x400000u, 0x40000000u, 0x80000u, 0x40000u, 0x20000u,
                             0x10u, 0x8000u})
        if (f & b) return b;
    return f & 0x10000u;
}

// 0x264 (0x7641D0 PSCCF_DropDownTargetFound -> 0x74C850 Player_DropDownTargetSearch): query profile 27 (0x6F1950 Player_GetQueryProfile(0x1B); 0x744310 Player_ComputeStickRelativeVelocity's stick-relative direction into +0xA40 searchControlYaw is
// the search's control yaw, Player::markupSearch) through 0x7296C0 Player_MarkupSearch on player +0x980 moveQueryResult; with a target (+0xA64) r = its
// class word +0xA6C (0x770240 JumpTarget_SetFromCandidate = 0x6EC440 Markup_GetClassWord) & 0xFFFFFC10, else 0. value 0: r == 0 or r < 0; 1: r != 0 and r >= 0; else
// false [O: decomp]. The search sets the chart's jump target as 0x7296C0 Player_MarkupSearch does.
// 0x744310 Player_ComputeStickRelativeVelocity (profile `p`'s velocity +0x10 = s): with a = the stick record's angle +0xC (wrapped, 0x431D70 Math_WrapAnglePi; 0 = pad up,
// + = left), s * (cos a * her up axis + sin a * her model X axis), the matrix rows of her instance +0x90 normalized
// (0x49D420 Vec_Normalized); y negated at the end, as 0x76FFC0 JumpQuery_ComputeVelocity's own velocity sources do (ours: world, unnegated) [O: decomp]. Then
// the attached markup's surface term: 0x6EBEF0 MarkUp_ComputeBox's box of +0xC94 attachTarget (axes u = z x n and w = n x u, n the box normal
// 0x5C3CC0 MarkUpBox_GetNormal, each scaled by the points' extent along it) adds (clamp(cos a, +-data +0xE50 surfaceSideClampCos) / 2 * w - clamp(sin a, +-data
// +0xE54 surfaceSideClampSin) / 2 * u) / profile +0xA4 [O: decomp]. Ours for a free-climb hold, n = -unit(cross(p1 - p0, p2 - p0)) [O-runtime:
// Wine cc_dice_right t100, profile 27 on hold 898 with the stick right: (30.09, -46.79, 0) = the side term 5.06 along
// the hold's horizontal axis over her own 50.57]; other markups add none [I: their box normal not decoded]. Pad: (x
// right, y down), a = atan2(-x, -y); at rest 0 [I].
std::optional<glm::vec3> stickQueryVelocity(ChartContext& ctx, float s, int frames) {
    const auto pad = ctx.pad();
    if (!pad) return std::nullopt;
    const float a = glm::dot(*pad, *pad) > 1e-12f ? std::atan2(-pad->x, -pad->y) : 0.0f;
    const float h = ctx.heading();
    const glm::vec3 up(0, 0, 1), modelX(-std::sin(h), std::cos(h), 0); // model X = her left (she faces model -Y)
    glm::vec3 v = s * (std::cos(a) * up + std::sin(a) * modelX);
    if (const auto m = ctx.attachedMarkup(); m && (m.flags & 0x8000) && frames > 0)
        if (const auto s0 = ctx.markupSegment(m.markup, 0), s1 = ctx.markupSegment(m.markup, 1); s0 && s1) {
            const glm::vec3 p0 = s0->first, p1 = s0->second, p2 = s1->second;
            glm::vec3 n = glm::cross(p1 - p0, p2 - p0);
            if (glm::length(n) > 1e-6f) {
                n = -glm::normalize(n);
                const glm::vec3 u(-n.y, n.x, 0), w = glm::cross(n, u);
                float uLo = 0, uHi = 0, wLo = 0, wHi = 0;
                for (const glm::vec3& p : {p1, p2}) {
                    glm::vec3 r = p - p0;
                    r -= glm::dot(r, n) * n;
                    uLo = std::min(uLo, glm::dot(r, u)), uHi = std::max(uHi, glm::dot(r, u));
                    wLo = std::min(wLo, glm::dot(r, w)), wHi = std::max(wHi, glm::dot(r, w));
                }
                const Charts& d = ctx.chart().charts();
                const float cu = d.data<float>(0xE50), su = d.data<float>(0xE54);
                const float fc = std::clamp(std::cos(a), -cu, cu) * 0.5f, fs = -std::clamp(std::sin(a), -su, su) * 0.5f;
                v += (fc * (wHi - wLo) * w + fs * (uHi - uLo) * u) / float(frames);
            }
        }
    return v;
}

bool dropDownTarget(ChartContext& ctx, const Cond& c) {
    // 0x74C850 Player_DropDownTargetSearch: player +0xA40 carrierVelocity = 0x744310 Player_ComputeStickRelativeVelocity(profile 27, its +0x10: 50.5689) before the search
    if (const auto p = decodeProfile(ctx.chart().charts(), 0x1B))
        ctx.queryVelocity = stickQueryVelocity(ctx, p->velocity.z, p->frames);
    const auto found = chartMarkupSearch(ctx, 0x1B);
    ctx.queryVelocity.reset();
    if (!found) return ctx.chart().unported(c);
    int32_t r = 0;
    if (*found && ctx.chartTarget.target) {
        ctx.chartTarget.target.result = int(markupClassWord(ctx, ctx.chartTarget.target));
        r = int32_t(uint32_t(ctx.chartTarget.target.result) & 0xFFFFFC10u);
    }
    switch (mode(c)) {
    case 0: return r == 0 || r < 0;
    case 1: return r != 0 && r >= 0;
    default: return false;
    }
}

// 0x782810 SCCondTest_MarkupType (via 0x782AD0 SCCond_MarkupClassWrapper / 0x763EB0 PSCCF_Markup_JumpTargetClass for 0x262): the class test of markup flags F (+0x28 flags_28; 0 without a valid markup).
bool markupClass(ChartContext& ctx, const Cond& c, const ChartContext::MarkupSlot& m) {
    const int32_t f = m ? int32_t(m.flags) : 0;
    const uint32_t u = uint32_t(f);
    switch (mode(c)) {
    case 0: return f == 0 || f < 0;
    case 1: return f != 0 && f >= 0;
    case 600: return u & 0x10;
    case 601: // F & 0x4000000, or F & 0x8000000 and 0x741720 Markup_IsSegment0Upright(M): segment 0 near upright (0x741670 Markup_IsSegment0NearUpright)
        if (u & 0x4000000) return true;
        return (u & 0x8000000) && markupUpright(ctx, m);
    case 602: { // F & 0x400000 and 0x735000 Markup_PlayerAbovePoint0: her z above markup point 0's z - 101.136
        if (!(u & 0x400000)) return false;
        const auto s = ctx.markupSegment(m.markup, 0);
        if (!s) return ctx.chart().unported(c);
        return s->first.z - 101.136f < ctx.position().z;
    }
    case 603: // F & 0x2000000, or F & 0x8000000 and 0x733F60 Markup_IsLevelEnough(M): segment 0 within 40 degrees of level (markupLevel)
        if (u & 0x2000000) return true;
        return (u & 0x8000000) && markupLevel(ctx, m);
    case 610: return u & 0x40000000;
    case 611: return u & 0x400000;
    case 612: return u & 0x8000000;
    case 613: return u & 0x80000;
    case 614: return u & 0x1000000;
    case 615: case 626: return u & 0x800000;
    case 616: return u & 0x20200000;
    case 617: return u & 0x100000;
    case 618: return u & 0x8000;
    case 620: return u & 0x4F48FC10;
    case 623: return u & 0x40000;
    case 624: return u & 0x20000;
    case 625: return u & 0x10000;
    case 628: // F & 0x40000000 and the beam test 0x751230 Ledge_TestWallHugShelf (not ported)
        return (u & 0x40000000) ? ctx.chart().unported(c) : false;
    default: return false;
    }
}
// 0x262 (0x763EB0 PSCCF_Markup_JumpTargetClass): the class of the jump-target markup (player +0xA64 jumpTargetMarkup / +0xA68). Registry name
// "JumpTargetSameAsAttached" belongs to a neighbour; this is the class test.
bool jumpTargetClass(ChartContext& ctx, const Cond& c) { return markupClass(ctx, c, jt(ctx)); }

// 0x26D (0x762410 PSCCF_Markup_ModifierThunk_JumpTarget -> 0x7622D0 PSCCF_Markup_Modifier on M = player +0xA64): bits {0 M has an owning object (M +0xC owner_C -> +0x10), 1 player +0xED4
// == 0, 2 +0xED4 != +0xED8 prevAttachSurfaceClass, 3 the owner's class flags & 0x100, 4 M valid}; value 690..694 tests bit value - 690.
bool jumpTargetBits(ChartContext& ctx, const Cond& c) {
    const auto m = jt(ctx);
    switch (mode(c)) {
    case 690: return m && m.live; // [I] ours: markup moved by an object = owned by one
    case 691: return ctx.playerInt(0xED4) == 0;
    case 692: return ctx.playerInt(0xED4) != ctx.playerInt(0xED8);
    case 693: return m ? ctx.chart().unported(c) : false; // owner class flags not in ours
    case 694: return bool(m);
    default: return false;
    }
}

// 0x294 (0x7649A0 PSCCF_MarkupGeometry_guess): group 661 -> player +0xA80 jumpTargetType (jump target type) == value; else by value: 660..663 agent +0x340 agentState ==
// 0..3, 673 / 674 / 675 +0xA80 == 2 / 1 / 4, 670 / 671 / 672 / 676 the segment-junction probe 0x737040 Markup_SegmentJunctionProbe (not ported).
bool markupGeometry(ChartContext& ctx, const Cond& c) {
    const int a80 = jtType(ctx).value_or(jt(ctx) ? jt(ctx).type : 0);
    if (c.group == 0x295) return a80 == c.value;
    switch (mode(c)) {
    case 660: case 661: case 662: case 663: return ctx.chart().field(0x340) == mode(c) - 660;
    case 673: return a80 == 2;
    case 674: return a80 == 1;
    case 675: return a80 == 4;
    case 670: case 671: case 672: case 676: return ctx.chart().unported(c);
    default: return false;
    }
}

// 0x2A2 / 0x2A3 (0x76ED20 PSCCF_MarkupAngle): inclination (degrees from horizontal) of the attached markup's segment round(+0xC98 gripParam), else
// the jump target's round(+0xA68 jumpTargetParam); no markup -> false. Cached rounded to int (0x814D20 ftol); 0x2A2 value <= angle (mode 1),
// 0x2A3 value >= angle (mode 2).
bool segmentPitch(ChartContext& ctx, const Cond& c) {
    ChartRuntime& rt = ctx.chart();
    auto& cache = rt.cache(c.id);
    if (cache.frame != rt.frame()) {
        auto m = ctx.attachedMarkup();
        if (!m) m = jt(ctx);
        if (!m) return false;
        const auto s = ctx.markupSegment(m.markup, int(std::lround(m.param)));
        if (!s) return rt.unported(c);
        const glm::vec3 d = s->second - s->first;
        const float h = glm::length(glm::vec2(d)), l = glm::length(d);
        const float deg = l > 0 ? glm::degrees(std::acos(std::clamp(h / l, -1.0f, 1.0f))) : 0.0f;
        cache = {rt.frame(), int(std::lround(deg))};
    }
    return cmpF(ctx, c, float(cache.value), c.id == 0x2A2 ? 1 : c.id == 0x2A3 ? 2 : 0);
}

// 0x2BA (0x76F760 PSCCF_MarkupQueryFlag): bit `value` of the u16 array at player +0x980 +0x140 = +0xAC0 jumpTargetFlags, the jump-target query's result
// flags (cleared with the target by 0x707500 Player_ClearJumpTarget): the context's, else the chart-side store.
bool queryFlag(ChartContext& ctx, const Cond& c) {
    const int v = ctx.chart().value(c);
    // a bit the chart's own search could not settle (Aim::uncertain: its result entry's tests not modelled)
    if (ctx.chartTarget.target && v >= 0 && v < 32 && ((ctx.chartTarget.uncertain >> v) & 1)) return ctx.chart().unported(c);
    if (const auto f = jtFlags(ctx); f && v >= 0 && v < 32) return (*f >> v) & 1;
    const int word = ctx.playerInt(0xAC0 + (v >> 4) * 2);
    return (word >> (v & 15)) & 1;
}

// 0x2BE (0x72CEC0 PSCCF_GrappleAttached): grapple component (query 0x175) answering query 0x17C (the rope attached).
bool grappleAttached(ChartContext& ctx, const Cond& c) {
    const auto g = ctx.grapple();
    if (!g) return ctx.chart().unported(c);
    return flag01(c, g->component && g->attached);
}
// 0x2C6 (0x739C80, PlayerSC_Grapple::IsBelowAttachPoint): attached and the attach point z (0x4D8D90 RigidBody_GetPosition +0x88) above her
// z ((instance +0x90 segmentMatrices) +0x78, bone 1).
bool belowAttach(ChartContext& ctx, const Cond& c) {
    const auto g = ctx.grapple();
    if (!g) return ctx.chart().unported(c);
    return flag01(c, g->attached && g->anchor.z > ctx.rootBone().z);
}
// 0x72D2E0 compares consecutive lengths. 0x6A4BF5 saves +0xC8 to +0xCC before replacing it.
bool ropeExtending(ChartContext& ctx, const Cond& c) {
    const auto g = ctx.grapple();
    if (!g) return ctx.chart().unported(c);
    return flag01(c, g->component && g->previous < g->rope);
}
bool grappleGround(ChartContext& ctx, const Cond& c) {
    const auto ground = ctx.grappleGround();
    if (!ground) return ctx.chart().unported(c);
    return flag01(c, *ground);
}
bool grappleSupport(ChartContext& ctx, const Cond& c) {
    const auto hit = ctx.grappleSupport();
    if (!hit) return ctx.chart().unported(c);
    return flag01(c, *hit);
}
bool grappleEdge(ChartContext& ctx, const Cond& c) {
    const auto g = ctx.grapple();
    if (!g) return ctx.chart().unported(c);
    const auto target = ctx.jumpTarget();
    return flag01(c, g->component && target && grappleBeyondEdge(ctx.position(), g->anchor, target.normal));
}
bool grappleWall(ChartContext& ctx, const Cond& c) {
    const auto wall = ctx.grappleSideWall();
    if (!wall) return ctx.chart().unported(c);
    return flag01(c, *wall);
}
bool grappleCanPull(ChartContext& ctx, const Cond& c) {
    const auto g = ctx.grapple();
    if (!g) return ctx.chart().unported(c);
    return flag01(c, g->component && g->attached && g->canPull);
}
bool ropeAtMinimum(ChartContext& ctx, const Cond& c) {
    const auto g = ctx.grapple();
    if (!g) return ctx.chart().unported(c);
    return flag01(c, g->component && g->rope <= g->minimum);
}

// 0x322 / 0x323 (0x764340 PSCCF_WaterDepthClass): water depth class: no water block 800; depth >= data +0xB2 diveDepth (948) 805, >= +0xB0 depthClass2 (391) 804,
// >= +0xAE depthClass1 (391) 803, >= +0xAC wadeDepth (154) 802, > 0 801, else 800. 0x321 equal, 0x322 class <= value (800 counts as 807),
// 0x323 value <= class.
int depthClass(const Charts& d, float depth) {
    if (depth >= float(d.data<int16_t>(0xB2))) return 805;
    if (depth >= float(d.data<int16_t>(0xB0))) return 804;
    if (depth >= float(d.data<int16_t>(0xAE))) return 803;
    if (depth >= float(d.data<int16_t>(0xAC))) return 802;
    return depth > 0 ? 801 : 800;
}
bool waterDepth(ChartContext& ctx, const Cond& c) {
    ChartRuntime& rt = ctx.chart();
    auto& cache = rt.cache(0x321); // one node for the three ids (shared fn)
    if (cache.frame != rt.frame()) {
        const auto w = ctx.water();
        if (!w) return rt.unported(c);
        cache = {rt.frame(), w->inWater ? depthClass(rt.charts(), w->depth) : 800};
    }
    int k = cache.value;
    if (c.id == 0x322) return cmpI(ctx, c, k == 800 ? 807 : k, 2);
    if (c.id == 0x323) return cmpI(ctx, c, k, 1);
    return cmpI(ctx, c, k, 0);
}
// 0x325 (0x764550 PSCCF_WaterDepthClassOwn): swim depth class: player +0x918 waterFlags & 0x400 -> 800; 805 needs -player +0x910 waterHeight >= 948 as well as the
// depth; else as 0x764340 PSCCF_WaterDepthClass. Class <= value (mode 2). [I] ours has no +0x910 head height: 805 is not decided.
bool swimDepth(ChartContext& ctx, const Cond& c) {
    ChartRuntime& rt = ctx.chart();
    const auto w = ctx.water();
    if (!w) return rt.unported(c);
    int k = w->inWater ? depthClass(rt.charts(), w->depth) : 800;
    if (k == 805) return rt.unported(c);
    return cmpI(ctx, c, k, 2);
}

// 0x5DD (0x7301C0 PSCCF_HasCarriedObject, cb 0x730120 PSCCF_HasCarriedObject_Pred): player +0x858 carriedPortable (the carried portable) != 0.
bool carrying(ChartContext& ctx, const Cond& c) { return edge(ctx, c, [&] { return ctx.carrying(); }); }
// 0x5DE / 0x5DF (0x7301E0 PSCCF_CarriedPortableFlag18): b = the carried portable (player +0x858) has its object data byte +0x18 set (+0x858 ->
// +0x50 data -> +0x18: the portable encumbers her, PortableDef::encumbers); value 0 -> !b, 1 -> b, else false [O]. The
// chart's carrying set (S1318 portable_encumbered_idle from S3 T33, S705 T1328) waits on it.
bool carriedEncumbers(ChartContext& ctx, const Cond& c) {
    const auto b = ctx.carriedEncumbers();
    if (!b) return ctx.chart().unported(c);
    const int v = ctx.chart().value(c);
    return v == 0 ? !*b : v == 1 ? *b : false;
}

// 0x1EB (0x764FD0 PSCCF_MoveSweepValue_1EA_guess) / 0x1F0 (0x764E00 PSCCF_MoveSweepValue_1EF_guess): an s16 of the move sweep's record (player +0x31C adrenalineModeScale, Chart.hpp moveSweepRecord) by
// state int property 532 (0x214) i, the grapple's handle (owner messages 0x175 -> 0x176 -> +100: ours the grapple
// attached [I]) and 0x6F2800 Combat_IsInCombatMode (combatMode). The record test passes on +0x31C alone (the "+0x320 sweepFresh fresh" byte is asked
// only for the function's other ids). 0x1EB: grapple {+0x5C, +0x5A, +0x58}; else by byte +0x2C5 sweepCand (sweepCandidates) and
// combat: {+0x3C, +0x3A, +0x38} / {+0x4C, +0x4A, +0x48} with a candidate, {+0x44, +0x42, +0x40} / {+0x54, +0x52,
// +0x50} without (for i = 1 / 0 / 2). 0x1F0: grapple {+0x74, +0x72, +0x70}, combat {+0x6C, +0x6A, +0x68}, else {+0x64,
// +0x62, +0x60}; then unless 0x759850 JumpCandidate_IsRecent holds for either candidate slot (+0x3A0 candidateMarkup / +0x3E0 jumpCandidateB: one found within data float
// +0x624 = 7 of game time; ours a candidate now [I]) 2 -> 0 and 9 -> 7. No record: 0. Equal to the value [O].
std::optional<int16_t> sweepSlot(ChartContext& ctx, const std::array<uint16_t, 3>& offs) {
    const auto rec = ctx.moveSweepRecord();
    if (!rec) return std::nullopt;
    if (*rec < 0) return int16_t(0);
    const Charts& d = ctx.chart().charts();
    const auto base = d.pointer(d.dataOffset + 0x630);
    const int i = ctx.chart().propInt(0x214).value_or(0);
    if (!base || i < 0 || i > 2) return int16_t(0);
    int16_t v = 0;
    const size_t at = size_t(*base) + size_t(*rec) * 0x84 + offs[size_t(i == 1 ? 0 : i == 0 ? 1 : 2)];
    if (at + 2 <= d.bytes.size()) std::memcpy(&v, d.bytes.data() + at, 2);
    return v;
}
using Offs = std::array<uint16_t, 3>;
bool sweepAnimSlot(ChartContext& ctx, const Cond& c) { // 0x1EB
    const auto g = ctx.grapple();
    const auto w = ctx.combatMode();
    const auto cv = ctx.sweepCandidates();
    if (!g || !w || !cv) return ctx.chart().unported(c);
    const Offs offs = g->attached ? Offs{0x5C, 0x5A, 0x58}
                      : *cv       ? (*w ? Offs{0x4C, 0x4A, 0x48} : Offs{0x3C, 0x3A, 0x38})
                                  : (*w ? Offs{0x54, 0x52, 0x50} : Offs{0x44, 0x42, 0x40});
    const auto s = sweepSlot(ctx, offs);
    if (!s) return ctx.chart().unported(c);
    return *s == ctx.chart().value(c);
}
bool sweepArmedSlot(ChartContext& ctx, const Cond& c) { // 0x1F0
    const auto g = ctx.grapple();
    const auto w = ctx.combatMode();
    if (!g || !w) return ctx.chart().unported(c);
    const Offs offs = g->attached ? Offs{0x74, 0x72, 0x70} : *w ? Offs{0x6C, 0x6A, 0x68} : Offs{0x64, 0x62, 0x60};
    auto s = sweepSlot(ctx, offs);
    if (!s) return ctx.chart().unported(c);
    if (*s == 2 || *s == 9) {
        const auto cand = ctx.jumpCandidates();
        if (!cand) return ctx.chart().unported(c);
        if (!cand->a && !cand->b) s = int16_t(*s == 2 ? 0 : 7);
    }
    return *s == ctx.chart().value(c);
}
// 0x2BD (0x72CE20 PSCCF_HoldingItemType1to7): b = the item type of owner message 0x175's component (+0x2D0 -> [0] -> +0x2EC -> +0x74 -> +4) lies
// in 1..7; value 0 -> !b, 1 -> b, else false [O: disassembly]. Ours: that type is not modelled; with nothing in her
// hands (no weapon drawn or aimed, combatMode false, and no carried portable) b is false [I: Wine
// ch_beam_roll_walk_crouch_birth: a walk with nothing held takes T51 (value 0) to S86], otherwise unknown.
bool holdingItemType(ChartContext& ctx, const Cond& c) {
    const auto w = ctx.combatMode();
    const auto carry = ctx.carrying();
    if (!w || !carry || *w || *carry) return ctx.chart().unported(c);
    const int v = ctx.chart().value(c);
    return v == 0;
}
// 0x5E0 (0x730250 PSCCF_Prop1501, cb 0x730140 PSCCF_Prop1501_Pred): bool property 1501 of the current state (0x6EEF00 Chart_GetCurrentStateBoolProp mode 2), false when absent.
bool prop1501(ChartContext& ctx, const Cond& c) {
    return edge(ctx, c, [&]() -> std::optional<bool> { return ctx.chart().propBool(1501).value_or(false); });
}
// 0x7D1 (0x765290 PSCCF_MeleeAllowed, cb 0x765270 PSCCF_MeleeAllowed_Callback -> 0x786E50 ChartState_GetBoolProperty): bool property 1002 (melee allowed) of the current state.
bool meleeAllowed(ChartContext& ctx, const Cond& c) {
    return edge(ctx, c, [&]() -> std::optional<bool> { return ctx.chart().propBool(1002).value_or(false); });
}

// 0x8FC (0x766340 PSCCF_Do_PostPortable156): posts 0x156 to the carried portable if any; true.
bool postCarried(ChartContext& ctx, const Cond&) {
    if (ctx.carrying().value_or(false)) ctx.effect(JEffect::CarriedPost, 0x156);
    return true;
}
// 0x8FE (0x7663D0 PSCCF_SetWeaponFlag): (player +0x504 weaponData) +0x1FC |= 0x10000000, 0xFAE8D8 g_WeaponHeadShotFlag = 1, HUD flag 1 (0x77DA80 HUD_SetFlag); true.
bool setWeaponFlag(ChartContext& ctx, const Cond&) {
    ctx.effect(JEffect::WeaponFlag, 28);
    return true;
}
// 0x900 (0x766400 PSCCF_Do_FireAnimEvent38): dispatches the current clip's anim events 0x38 (0x718780 Anim_DispatchCurrentClipEvents); true.
bool fireEvent38(ChartContext& ctx, const Cond&) {
    ctx.effect(JEffect::AnimEvent, 0x38);
    return true;
}

// Properties 541 / 546 (handler 0x766EC0 PSCPF_SetSearchProfile, Lara's property table 0x8B2280 kLaraChartPropertyTable) [O: disassembly]: a value > 0 becomes the
// search profile id of action 423's primary search (player +0xB00 searchSlotProp) / its secondary (+0xC90 pullBackAngle), kept until another state
// names one (the jump container S282 names none: its search takes the profile the take-off state set, S662's 17 for
// the pole fling); 0x13 also sets the jump query +0xA84 jumpQuery = 0x13.
void searchProfileProp(ChartContext& ctx, const Property& p) {
    const int v = ctx.chart().charts().propInt(p);
    if (v <= 0) return;
    ctx.chart().field(p.id == 0x222 ? 0xC90 : 0xB00) = v;
    if (v == 0x13) ctx.playerInt(0xA84) = 0x13;
}

// Property 566 (0x236, handler 0x7684C0 LaraChartProp_MoveSweep_Handler in Lara's property table 0x8B2280 kLaraChartPropertyTable) [O: disassembly]: a bool; true turns the
// move sweep on (collision mask 0xFADA74 g_PlayerCollisionMask |= 0xA00: 0x7002D0 Player_MoveSweepRun runs 0x5D7FA0 Player_MoveSweep, its +0x2C1 / +0x2C0 from bits 9 / 11) and
// clears player bytes +0x2C4 sweepByte2C4 / +0x2C3 sweepByte2C3 / +0x2C7 sweepByte2C7, +0x2C2 sweepGrapple = (int property 532 == 1); false clears the bits and sets
// +0x2C4 = 1.
void moveSweepProp(ChartContext& ctx, const Property& p) {
    if (p.type != 2) return;
    if (ctx.chart().charts().propBool(p)) {
        ctx.effect(JEffect::CollisionMask, 0xA00);
        ctx.playerInt(0x2C4) = 0, ctx.playerInt(0x2C3) = 0, ctx.playerInt(0x2C7) = 0;
        ctx.playerInt(0x2C2) = ctx.chart().propInt(0x214).value_or(0) == 1;
    } else {
        ctx.effect(JEffect::CollisionMask, -0xA00);
        ctx.playerInt(0x2C4) = 1;
    }
}

// ---- actions ----

// Process functions step by gameTracker_timeMult (ctx.timeMult, 30 Hz frames), as tru.exe's.

// 504 (enter 0x76BD30 PSCAF_JumpTakeoffHeading_Enter, update 0x76BF00 PSCAF_JumpTakeoffHeading_Update, exit 0x75BD00 PSCAF_JumpTakeoffHeading_Exit): take-off. Chart-side: agent +0x98 breathLowSound air time from 0, collision
// mask 0xFADA74 g_PlayerCollisionMask = 0x49; jump type +0xA84 == 0x12 forces the end counter +0x24 = 1 (not representable: recorded).
// [U] the take-off heading (0x76B210 PSCAF_TurnToJumpHeading_Enter / 0x76B380 PSCAF_TurnToJumpHeading_Update) needs the anim root-rotation flag: not ported.
// The take-off state's query kind (the states that run q2 / q43 / q26 in lara.drm's chart: S248 standing, S245 / S247
// with the stick, S249 / S280 / S281 running) [O-data, Player::aimGroundJump]; -1 none.
int takeoffKind(int state) {
    switch (state) {
    case 248: return 0;
    case 245: case 247: return 1;
    case 249: case 280: case 281: return 2;
    default: return -1;
    }
}
// The take-off state's query, every frame of the take-off as tru.exe's 0x6C0800 PlayerJump_TakeoffQuery runs it (through a pointer, from her
// mode's process), so the target follows her while the take-off clip carries her (stick_jump_open: she moves ~250
// along the stick in S245 and the hit comes within 448 of her, flag 2 -> S289 T323 -> S535, as under Wine).
void takeoffQuery(ChartContext& ctx) {
    clearChartTarget(ctx);
    if (const int k = takeoffKind(ctx.chart().state()); k >= 0) {
        // 0x6C0800 PlayerJump_TakeoffQuery runs the take-off state's own profile (player +0xB00, property 541: S248 2, S245 / S247 43, S249 26)
        // through 0x7296C0 Player_MarkupSearch; the data-driven search answers where it can (a pole for the standing jump, Wine
        // tr_pole_drop_birth: S248 -> S305 at 29), else the take-off states' modelled queries.
        const int profile = ctx.chart().field(0xB00);
        if (!(profile > 0 && chartMarkupSearch(ctx, profile)))
            if (const auto a = ctx.takeoffAim(k)) ctx.chartTarget = *a;
    }
    // Player +0x77C jumpTimeLeft, the flight time to the target (30 Hz frames; 0x751FC0 Jump_RefineTargetAim / 0x73EDC0 Player_ReaimJumpToTarget time the re-aim by it, cond 0x2B0
    // tests it) [O]; ours from the query's hit frame.
    ctx.playerFloat(0x77C) = ctx.chartTarget.target ? ctx.chartTarget.frames : 0.0f;
}
void takeoffEnter(ChartContext& ctx, uint16_t) {
    ctx.agentFloat(0x98) = 0;
    takeoffQuery(ctx);
    ctx.effect(JEffect::CollisionMask, 0x49);
}
void takeoffUpdate(ChartContext& ctx, uint16_t) {
    ctx.agentFloat(0x98) += ctx.timeMult;
    takeoffQuery(ctx);
}

// 510 (enter / reenter 0x7522A0 PlayerChart_AirborneEnter, update 0x752410 PlayerChart_AirborneUpdate, exit 0x72FB90 PSCAF_Airborne_Exit): airborne. Enter: detach the attached markup
// (0x6FDBE0 Player_DetachMarkup: +0xEA0 releasedMarkup keeps it), agent +0x3E8 airTime = 0, mask 0xC9 (0x81 rising); falling with a jump target of flags
// 0x20800000 clears it (0x707500 Player_ClearJumpTarget). Update: +0x3E8 += timeMult, mask &~0x48 rising else |= 0x48; the target cleared when
// falling onto flags 0x20830000 & 0x20800000.
void airEnter(ChartContext& ctx, uint16_t) {
    if (const auto a = ctx.attachedMarkup()) {
        ctx.playerInt(0xEA0) = a.markup + 1; // non-zero = kept (ours: index + 1)
        ctx.effect(JEffect::DetachMarkup, float(a.markup));
    } else {
        ctx.playerInt(0xEA0) = 0;
    }
    ctx.agentFloat(0x3E8) = 0;
    const auto v = ctx.velocity();
    const bool rising = v && v->z > 0;
    ctx.effect(JEffect::CollisionMask, rising ? 0x81 : 0xC9);
    if (const auto t = jt(ctx); t && !rising && (t.flags & 0x20800000)) clearChartTarget(ctx), ctx.effect(JEffect::ClearJumpTarget);
}
// Action 510's exit 0x72FB90 PSCAF_Airborne_Exit keeps the jump target [O]: tru.exe clears +0xA64 jumpTarget in 510's enter / update (0x7522A0 PlayerChart_AirborneEnter /
// 0x752410 PlayerChart_AirborneUpdate -> 0x707500 Player_ClearJumpTarget, ported in airEnter / airUpdate) and when an attach takes it (0x707730 PlayerAttach_SetMarkup / 0x707530 MarkUpAttach_SetTargetAndClearJump: +0xA64 = 0
// after +0xC94 attachTarget = it; attachChartMarkup hands it on), so the attach state S613 still sees the flight's target.
void airExit(ChartContext&, uint16_t) {}
void airUpdate(ChartContext& ctx, uint16_t) {
    ctx.agentFloat(0x3E8) += ctx.timeMult;
    // 0x752410 PlayerChart_AirborneUpdate re-solves the flight with the time left +0x77C (0x73EDC0 Player_ReaimJumpToTarget); it runs down with the flight [I: the decrement's
    // site is not found in the decomp]. With a jump target and more time left than object data short +0xC24 jumpRefineMinTime, it
    // refines: 0x751FC0 Jump_RefineTargetAim runs short +0xC20 jumpRefinePasses passes of 0x72B5C0 Chart_RefineJumpAim aiming the instance's velocity (0x70E050 Instance_SetGravityAndVelocity, gravity 5.724)
    // at the target over the time left, +0x77C kept (its 3rd argument 0) [O: decomp]. ReAim(left) asks the driver for
    // that velocity (drive mode: Shadow aimAt); the shadow's controller keeps its own (Player::reaimJump).
    if (jt(ctx)) {
        float& left = ctx.playerFloat(0x77C);
        left = std::max(0.0f, left - ctx.timeMult);
        const auto& c = ctx.chart().charts();
        if (left > float(c.data<int16_t>(0xC24)) && c.data<int16_t>(0xC20) > 0) ctx.effect(JEffect::ReAim, left);
    }
    const auto v = ctx.velocity();
    const bool rising = v && v->z > 0;
    ctx.effect(JEffect::CollisionMask, rising ? -0x48 : 0x48);
    if (const auto t = jt(ctx); t && !rising && (t.flags & 0x20830000 & 0x20800000)) clearChartTarget(ctx), ctx.effect(JEffect::ClearJumpTarget);
}

// 511 (enter 0x73ECE0 PlayerChart_AirSteerEnter, update 0x750040 PlayerChart_AirSteerUpdate): free-jump steering. Enter keeps the stick heading (agent +0x448 steerStickHeading / +0x424 steerStick424 /
// +0x420 steerStick420), the take-off velocity (+0x430..), the heading (+0x44C steerHeading), steer time +0x440 steerTime = 0, +0x444 steer444 = -1, +0x450 steerJumpTarget = the
// jump target. Update (only without a jump target) advances +0x440; the brake itself is Player::airBrake's.
void steerEnter(ChartContext& ctx, uint16_t) {
    const glm::vec2 st = ctx.stick();
    const float h = glm::dot(st, st) > 0 ? std::atan2(st.y, st.x) : ctx.heading();
    ctx.agentFloat(0x448) = h, ctx.agentFloat(0x424) = h, ctx.agentFloat(0x420) = h;
    const glm::vec3 v = ctx.velocity().value_or(glm::vec3(0));
    ctx.agentFloat(0x430) = v.x, ctx.agentFloat(0x434) = v.y, ctx.agentFloat(0x438) = v.z;
    float y = ctx.heading();
    while (y > kPi) y -= 2 * kPi;
    while (y < -kPi) y += 2 * kPi;
    ctx.agentFloat(0x44C) = y;
    ctx.agentFloat(0x440) = 0;
    ctx.chart().field(0x444) = -1;
    ctx.chart().field(0x450) = jt(ctx).markup + 1;
}
void steerUpdate(ChartContext& ctx, uint16_t) {
    if (jt(ctx)) return;
    ctx.agentFloat(0x440) += ctx.timeMult;
}

// 572 (enter 0x76DCD0 PSCAF_YawConstraintFrame_Enter, exit 0x75E7F0 PSCAF_YawConstraintFrame_Exit): pushes a yaw limit (prop 993 degrees, default player data short +0x74C unk74C) onto the
// look constraint stack for the frame chosen by prop 481; exit pops it.
void yawLimitEnter(ChartContext& ctx, uint16_t) {
    const float lim = ctx.chart().propFloat(993).value_or(float(ctx.chart().charts().data<int16_t>(0x74C)));
    ctx.effect(JEffect::YawLimit, lim);
}
void yawLimitExit(ChartContext& ctx, uint16_t) { ctx.effect(JEffect::YawLimit, -1); }

// 802 (enter 0x75E2F0 PSCAF_AirMeter_Enter, reenter 0x75E300 PSCAF_AirMeter_Reenter, exit 0x75E310 PSCAF_AirMeter_Exit, update 0x75E320 PSCAF_AirMeter_Update): the air meter player +0x920 airCounter. Enter: full
// (player data float +0xF8 breathMax). Update: prop 802 true drains timeMult x 1 a frame, every -data short +0xFE breathDelayFrames (20) costs data
// short +0xFC breathLowPercent % health (recorded); else it refills max x dt / data short +0xFA breathRefillFrames.
void airMeterEnter(ChartContext& ctx, uint16_t) {
    ctx.playerFloat(0x920) = ctx.chart().charts().data<float>(0xF8);
}
void airMeterReenter(ChartContext& ctx, uint16_t) {
    if (ctx.playerFloat(0x920) < 0) ctx.playerFloat(0x920) = 0;
}
void airMeterUpdate(ChartContext& ctx, uint16_t) {
    const Charts& d = ctx.chart().charts();
    const float dt = ctx.timeMult;
    const float max = d.data<float>(0xF8);
    float& air = ctx.playerFloat(0x920);
    if (ctx.chart().propBool(802).value_or(false)) {
        air -= dt;
        if (air <= -float(d.data<int16_t>(0xFE))) {
            air += float(d.data<int16_t>(0xFE));
            ctx.effect(JEffect::AirMeter, float(d.data<int16_t>(0xFC)));
        }
    } else if (const int16_t fill = d.data<int16_t>(0xFA); fill > 0) {
        air = std::min(max, air + max * dt / float(fill));
    }
}

// 917 (enter / reenter 0x75E350 PSCAF_CountChain917_Enter, exit 0x75E390 PSCAF_CountChain917_Exit): chain counter agent +0x4EC wallJumpChain (wall jumps in a row) += 1 when prop 917.
void chainEnter(ChartContext& ctx, uint16_t) {
    if (ctx.chart().propBool(917).value_or(false)) ++ctx.chart().field(0x4EC);
}
void chainExit(ChartContext& ctx, uint16_t) { ctx.chart().field(0x4EC) = 0; }

// 1002 (enter 0x72FA00 PSCAF_AcrobaticCombo_Enter, reenter 0x72FA70 PSCAF_AcrobaticCombo_Reenter, exit 0x72FAE0 PSCAF_AcrobaticCombo_Exit): acrobatic combo. Prop 1010 (type 0xE) not 0 / 1 appends to
// agent +0x46C[agent +0x484 comboCount] (max 6) and 0x72F920 AcrobaticCombo_MatchBuffer matches the buffer against player data +0xFE0[+0xFDC comboEntryCount] (0x14 bytes:
// float mult, int enabled, int length, -> s16 move ids, stride 0x18): a match raises the meter to mult x max.
void comboMatch(ChartContext& ctx) {
    ChartRuntime& rt = ctx.chart();
    const Charts& d = rt.charts();
    const uint32_t n = d.data<uint32_t>(0xFDC);
    const auto table = d.pointer(d.dataOffset + 0xFE0);
    if (!table) return;
    const int len = rt.field(0x484);
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t e = *table - d.dataOffset + i * 0x14;
        if (d.data<int32_t>(e + 4) == 0 || d.data<int32_t>(e + 8) != len) continue;
        const auto seq = d.pointer(d.dataOffset + e + 0xC);
        bool same = true;
        for (int k = 0; k < len && same; ++k)
            same = seq && d.data<int16_t>(*seq - d.dataOffset + uint32_t(k) * 0x18) == rt.field(0x46C + k * 4);
        if (same) ctx.effect(JEffect::ComboMeter, d.data<float>(e));
    }
}
void comboAppend(ChartContext& ctx, int v) {
    ChartRuntime& rt = ctx.chart();
    if (rt.field(0x484) < 6) rt.field(0x46C + rt.field(0x484) * 4) = v, ++rt.field(0x484);
    comboMatch(ctx);
}
void comboEnter(ChartContext& ctx, uint16_t) {
    ChartRuntime& rt = ctx.chart();
    rt.field(0x484) = 0;
    const Property* p = rt.property(0x3F2);
    if (p && p->type == 0xE && p->raw != 0 && p->raw != 1) comboAppend(ctx, int(p->raw));
}
void comboReenter(ChartContext& ctx, uint16_t) {
    ChartRuntime& rt = ctx.chart();
    const Property* p = rt.property(0x3F2);
    if (!p || p->type != 0xE || p->raw == 0) rt.field(0x484) = 0;
    else if (p->raw != 1) comboAppend(ctx, int(p->raw));
}
void comboExit(ChartContext& ctx, uint16_t) { ctx.chart().field(0x484) = 0; }

// 1011 (enter / reenter 0x75E100 PSCAF_SetTuningValue1023_Enter): prop 1023 selects player +0x588 = data byte +0x27C comboExitByte8 (8) or +0x58C = byte +0x294 comboExitByte9 /
// +0x295 comboExitByte10 / +0x296 comboExitByte11 (9 / 10 / 11).
void tuningValue(ChartContext& ctx, uint16_t) {
    const Property* p = ctx.chart().property(1023);
    if (!p) return;
    const Charts& d = ctx.chart().charts();
    switch (p->raw & 0xFFFF) {
    case 8: ctx.playerFloat(0x588) = float(d.data<uint8_t>(0x27C)); break;
    case 9: ctx.playerFloat(0x58C) = float(d.data<uint8_t>(0x294)); break;
    case 10: ctx.playerFloat(0x58C) = float(d.data<uint8_t>(0x295)); break;
    case 11: ctx.playerFloat(0x58C) = float(d.data<uint8_t>(0x296)); break;
    default: break;
    }
}

// 1053 (enter 0x75E750 PSCAF_SpawnWrestleHelper_Enter, exit 0x75E7D0 PSCAF_SpawnWrestleHelper_Exit): births the helper object data +0x70C hudButtonIcon over her (0x70CC50 PlayerHelperObject_Spawn); exit releases it
// (0x70CDE0 Player_ReleaseHelperObject) and clears player +0x74C timer2.
void wrestleEnter(ChartContext& ctx, uint16_t) { ctx.effect(JEffect::WrestleHelper, float(ctx.chart().charts().data<int16_t>(0x70C))); }
void wrestleExit(ChartContext& ctx, uint16_t) {
    ctx.effect(JEffect::WrestleHelper, -1);
    ctx.playerInt(0x74C) = 0;
}

// 1304 (enter 0x75D230 PSCAF_ApplyLandingFallDamage_Enter, update 0x75D290 PSCAF_ApplyLandingFallDamage_Update, exit 0x75D2F0 PSCAF_ApplyLandingFallDamage_Exit): landing damage. agent +0x3EE landDamageApplied = applied; prop 911 (seconds,
// >= 0.0001) defers it until the state time passes it; exit applies it if still pending. The damage (0x75D080 PSCAF_ApplyLandingDamage) is
// recorded with the fall height player +0x6DC fallStartZ + +0x6E0 fallStartZOffset - z.
void landDamage(ChartContext& ctx) {
    ctx.effect(JEffect::LandDamage, ctx.fallDistance() + ctx.playerFloat(0x6E0));
    ctx.chart().field(0x3EE) = 1;
}
void landEnter(ChartContext& ctx, uint16_t) {
    ctx.chart().field(0x3EE) = 0;
    if (const auto d = ctx.chart().propFloat(911); d && *d >= 0.0001f) return;
    landDamage(ctx);
}
void landUpdate(ChartContext& ctx, uint16_t) {
    const auto d = ctx.chart().propFloat(911);
    if (d && *d < ctx.chart().stateTime() && !ctx.chart().field(0x3EE)) landDamage(ctx);
}
void landExit(ChartContext& ctx, uint16_t) {
    if (!ctx.chart().field(0x3EE)) landDamage(ctx);
    ctx.chart().field(0x3EE) = 0;
    ctx.playerInt(0x70) = 0;
}

// 1800 (enter 0x75F910 PSCAF_StateMessage_Enter, update 0x75F960 PSCAF_StateMessage_Update, exit 0x75F9B0 PSCAF_StateMessage_Exit): state message prop 2100 (queued when prop 2102 == 1). Prop
// 2101: 0 / 1 send on entry, 1 also every frame while player +0x11C8 stateMessageGate == 0, 2 on exit.
void stateMessage(ChartContext& ctx) {
    const int msg = ctx.chart().propInt(2100).value_or(0);
    ctx.effect(JEffect::StateMessage, float(ctx.chart().propInt(2102).value_or(0) == 1 ? -msg : msg));
}
void messageEnter(ChartContext& ctx, uint16_t) {
    const int m = ctx.chart().propInt(2101).value_or(0);
    if (m == 0 || m == 1) stateMessage(ctx);
}
void messageUpdate(ChartContext& ctx, uint16_t) {
    if (ctx.chart().propInt(2101).value_or(0) == 1 && ctx.playerInt(0x11C8) == 0) stateMessage(ctx);
}
void messageExit(ChartContext& ctx, uint16_t) {
    if (ctx.chart().propInt(2101).value_or(0) == 2) stateMessage(ctx);
}

// 230 PreAnimEntry / PreAnimReentry 0x772CA0 (PSCPF_MarkUpAttach_SetAnimTarget; group A's id, handed over). The target
// class: prop 0x1A4 (type 0x23, "alt") else prop 0x19A. With bool prop 0x199 and no jump target (player +0xA64 jumpTarget) it
// promotes the candidate slot +0x3A0 candidateSlot0, or when +0x3E0 candidateSlot1 is filled too the one whose direction (+0x20) lies more along her
// heading (0x4320A0 Vec3_Dot dot of 0x49F5D0 Vec_DirFromYaw(yaw)), into the target (+0xA64 markup, +0xA68 fallDamageMax param, +0x9F0 jumpTargetPoint point; +0xA6C targetClassWord =
// 0x6EC440 Markup_GetClassWord(markup), +0xA74 jumpTargetScale = 2.0), kept as ChartContext::chartTarget. Prop 400 / 401 (0x75F2D0 PlayerChart_SetAttachSurfaceClass) and the per-class anim-target functions
// (0x74FDF0 Player_CheckBadAttach, 0x74ED30 Chart_LedgeHangTarget_Set ...) belong to the attach families: recorded with the class, not run. [O] prop 0x199 is true only
// in the hang attach states S542..S544, so no free flight promotes a candidate.
void markupAttachTarget(ChartContext& ctx, uint16_t) {
    ChartRuntime& rt = ctx.chart();
    int cls = 0;
    bool alt = false; // 0x772CA0 PSCPF_MarkUpAttach_SetAnimTarget's setter argument: the class came from property 0x1A4
    if (const Property* p = rt.property(0x1A4); p && p->type == 0x23) cls = int(p->raw), alt = true;
    else if (const Property* q = rt.property(0x19A); q && q->type == 0x23) cls = int(q->raw);
    const bool promote = rt.propBool(0x199).value_or(false);
    if (promote && !jt(ctx)) {
        if (const auto cand = ctx.jumpCandidates(); cand && cand->a) {
            const ChartContext::MarkupSlot* pick = &cand->a;
            if (cand->b) {
                const glm::vec2 h(std::cos(ctx.heading()), std::sin(ctx.heading()));
                if (glm::dot(h, glm::vec2(cand->a.normal)) < glm::dot(h, glm::vec2(cand->b.normal))) pick = &cand->b;
            }
            ctx.chartTarget = {*pick, 0, 0}; // [I] the promoted slot carries no query flags / type
            ctx.playerFloat(0xA74) = 2.0f;
            ctx.effect(JEffect::TargetPromote, float(pick->markup));
        }
    }
    if (cls) ctx.effect(JEffect::AttachTarget, float(cls)); // the class handler that would run (not ported here)
    // the setters of these classes detach the old markup and attach the jump target (0x74ED30 Chart_LedgeHangTarget_Set ...: 0x6FDBE0 Player_DetachMarkup, 0x707B90 Player_AttachJumpTargetMarkup);
    // 602 / 611's 0x74DCD0 LadderRungAlignAnimTarget only a ladder (+0xA64 MUD & 0x400000), with +0xCDC ladderAttachParam = 0
    const bool ladderOnly = cls == 602 || cls == 611;
    if (cls == 603) poleAttachSetter(ctx, alt); // 0x74C8D0 Chart_PoleAttachSetter (group B)
    else if (cls == 625) beamAttachSetter(ctx); // 0x74C110 Chart_BeamAttachSetter (group B)
    else if (cls == 618 || cls == 619) holdAttachSetter(ctx, cls == 619); // 0x752870 PlayerAttach_HoldGripSetter (0x772CA0 PSCPF_MarkUpAttach_SetAnimTarget cases 0x26A / 0x26B)
    else if (attachTargetClass(cls) && (!ladderOnly || (jt(ctx) && (jt(ctx).flags & 0x400000)))) {
        const ChartContext::MarkupSlot slot = jt(ctx);
        attachChartMarkup(ctx, slot);
        // 0x74DCD0 LadderRungAlignAnimTarget's kind-1 branch (request +2 == 1): the rung root and the ladder facing, through 0x702D20 AnimTarget_AlignToPointLessClipOffset, become
        // 0x437120 AnimAlign_SetPending's alignment for the request's mode-3 window [O decomp]
        if (ladderOnly && ctx.chartAttached && *ctx.chartAttached) ctx.alignToHold(*ctx.chartAttached);
        // 0x74ED30 Chart_LedgeHangTarget_Set's kind-2 branch (a graph-node request): 0x74BF90's PrimAirAttachAnimTarget, whose slot 1 0x750780 PrimAirAttachAnimTarget::Apply
        // aims the node's next clip at the hang root through 0x741130 AnimTarget_SetAlignmentTarget [O decomp]
        if (cls == 610 && ctx.chartAttached && *ctx.chartAttached) ctx.ledgeHangAlign();
    }
}

// 2001 (0x75EF70 PSCAF_CameraSuspendResume_Enter_guess: camera vfunc +0xB0 (0)), 2002 (0x75EF90 PSCAF_CameraMode1_Enter_guess: +0xB0 (1)), 2005 (enter and exit 0x75EF50 PSCAF_CameraModePop_Exit_guess: +0xB4); 2001 /
// 2002 exit 0x75EF50.
void cameraHold(ChartContext& ctx, uint16_t) { ctx.effect(JEffect::CameraPush, 0); }
void cameraMode1(ChartContext& ctx, uint16_t) { ctx.effect(JEffect::CameraPush, 1); }
void cameraRelease(ChartContext& ctx, uint16_t) { ctx.effect(JEffect::CameraPop); }

// 2101 (enter 0x75EED0 PSCAF_PlayEffectResource_Enter): plays resource prop 1112 (type 5) through pool 0xE80020 g_CameraShakeSlots (0x5EE7F0 EffectPool_PlayResource).
void playResource(ChartContext& ctx, uint16_t) {
    const Property* p = ctx.chart().property(1112);
    if (p && p->type == 5) ctx.effect(JEffect::PlayResource, float(p->raw));
}

} // namespace

void registerJump(Registry& player, Registry&) {
    const char* fam = "jump";
    player.condition(0x1F, boneZDelta, "BoneZDelta", fam);
    player.condition(0x1F8, isFalling, "IsFalling", fam);
    player.condition(0x20A, fastFall, "IsFalling(+0x3EC)", fam);
    player.condition(0x20C, velocityDown, "VelocityDownward", fam);
    player.condition(0x20B, wallJumpAnticipate, "WallJumpAnticipate", fam);
    player.condition(0x217, wallJumpCollide, "WallJumpCollide", fam);
    player.condition(0x21A, headShotLatch, "CombatFlag22", fam);
    player.condition(0x262, jumpTargetClass, "Markup_JumpTargetClass", fam);
    player.condition(0x26D, jumpTargetBits, "Markup_JumpTargetBits", fam);
    player.condition(0x294, markupGeometry, "MarkupGeometry", fam);
    player.condition(0x2A2, segmentPitch, "MarkupPitchAtLeast", fam);
    player.condition(0x2A3, segmentPitch, "MarkupPitchAtMost", fam);
    player.condition(0x2BA, queryFlag, "MarkupQueryFlag", fam);
    player.condition(0x2BE, grappleAttached, "GrappleAttached", fam);
    player.condition(0x2C6, belowAttach, "Grapple_IsBelowAttachPoint", fam);
    player.condition(0x2D0, grappleGround, "Grapple_GroundDetected", fam);
    player.condition(0x2D3, grappleSupport, "Grapple_SupportDetected", fam);
    player.condition(0x2D4, grappleEdge, "Grapple_BeyondEdge", fam);
    player.condition(0x2D6, grappleWall, "Grapple_SideWallDetected", fam);
    player.condition(0x2C7, ropeExtending, "GrappleRopeExtending", fam);
    player.condition(0x2E4, grappleCanPull, "GrappleCanPull", fam);
    player.condition(0x2FE, ropeAtMinimum, "GrappleAtMinimumLength", fam);
    player.condition(0x322, waterDepth, "WaterDepthClass_AtMost", fam);
    player.condition(0x323, waterDepth, "WaterDepthClass_AtLeast", fam);
    player.condition(0x325, swimDepth, "SwimDepthClass_AtMost", fam);
    player.condition(0x385, combatMode, "InCombatMode", fam);
    player.condition(0x386, combatMode, "CombatMode4", fam);
    for (const int16_t id : {0x401, 0x404, 0x408}) player.condition(id, upperProp, "UpperStateProp", fam);
    player.condition(0x403, combatFlag10, "CombatFlag10", fam);
    player.condition(0x417, combatFlag27, "CombatFlag27", fam);
    player.condition(0x5DD, carrying, "HasCarriedObject", fam);
    player.condition(0x1EB, sweepAnimSlot, "PSCCF_ContextAnimSlot", fam);
    player.condition(0x2BD, holdingItemType, "PSCCF_HoldingItemType1to7", fam);
    player.condition(0x264, dropDownTarget, "PSCCF_DropDownTargetFound", fam);
    player.condition(0x1F0, sweepArmedSlot, "PSCCF_ArmedStateSelect", fam);
    player.condition(0x5DE, carriedEncumbers, "PSCCF_CarriedObjectFlag18", fam);
    player.condition(0x5DF, carriedEncumbers, "PSCCF_PortableFlag18", fam);
    player.condition(0x5E0, prop1501, "Prop1501", fam);
    player.condition(0x7D1, meleeAllowed, "MeleeAllowed", fam);
    player.condition(0x8FC, postCarried, "Do_PostPortable156", fam);
    player.condition(0x8FE, setWeaponFlag, "SetWeaponFlag", fam);
    player.condition(0x900, fireEvent38, "Do_FireAnimEvent38", fam);

    player.property(0x21D, searchProfileProp, "SearchProfileB00", fam);
    player.property(0x236, moveSweepProp, "MoveSweepEnable", fam);
    player.property(0x222, searchProfileProp, "SearchProfileC90", fam);
    player.action(230, {nullptr, nullptr, markupAttachTarget, markupAttachTarget, nullptr, nullptr}, "MarkUpAttach_SetAnimTarget", fam);
    player.action(504, {takeoffEnter, nullptr, nullptr, nullptr, nullptr, takeoffUpdate}, "JumpTakeoffHeading", fam);
    player.action(510, {airEnter, airEnter, nullptr, nullptr, airExit, airUpdate}, "Airborne", fam);
    player.action(511, {steerEnter, nullptr, nullptr, nullptr, nullptr, steerUpdate}, "AirSteer", fam);
    player.action(572, {yawLimitEnter, nullptr, nullptr, nullptr, yawLimitExit, nullptr}, "YawConstraintFrame", fam);
    player.action(802, {airMeterEnter, airMeterReenter, nullptr, nullptr, airMeterReenter, airMeterUpdate}, "AirMeter", fam);
    player.action(917, {chainEnter, chainEnter, nullptr, nullptr, chainExit, nullptr}, "CountChain917", fam);
    player.action(1002, {comboEnter, comboReenter, nullptr, nullptr, comboExit, nullptr}, "AcrobaticCombo", fam);
    player.action(1011, {tuningValue, tuningValue, nullptr, nullptr, nullptr, nullptr}, "SetTuningValue1023", fam);
    player.action(1053, {wrestleEnter, nullptr, nullptr, nullptr, wrestleExit, nullptr}, "SpawnWrestleHelper", fam);
    player.action(1304, {landEnter, nullptr, nullptr, nullptr, landExit, landUpdate}, "ApplyLandingFallDamage", fam);
    player.action(1800, {messageEnter, nullptr, nullptr, nullptr, messageExit, messageUpdate}, "StateMessage", fam);
    player.action(2001, {cameraHold, nullptr, nullptr, nullptr, cameraRelease, nullptr}, "CameraSuspendResume", fam);
    player.action(2002, {cameraMode1, nullptr, nullptr, nullptr, cameraRelease, nullptr}, "CameraMode1", fam);
    player.action(2005, {cameraRelease, nullptr, nullptr, nullptr, cameraRelease, nullptr}, "CameraModeRestore", fam);
    player.action(2101, {playResource, nullptr, nullptr, nullptr, nullptr, nullptr}, "PlayEffectResource", fam);
}

} // namespace ou::game::chart
