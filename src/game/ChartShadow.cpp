// Shadow mode: Lara's chart beside the controller (Chart.hpp Shadow; docs/re/PLAYER_CHART.md "Shadow mode").
#include "game/Chart.hpp"
#include "cdc/Cdc.hpp"
#include "game/Game.hpp"
#include "game/ObjData.hpp"
#include "anim/Anim.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <unordered_map>

namespace ou::game::chart {

namespace {

std::string lower(std::string_view s) {
    std::string o(s);
    for (char& ch : o) ch = char(std::tolower(uint8_t(ch)));
    return o;
}

// The support-foot events (commands 0x34 / 0x35 / 0x36, handler 0x716F30 Player_HandleAnimEvent) of every clip of lara.drm's animation list
// (object DTP +0x54 animCount count, +0x58 animList -> 12-byte entries {s16 anim, u32 event DTP id, -> name}); an event DTP is a run of
// records {u16 info, u16 frame, ...} of 8 + (info >> 12) x 4 bytes, info & 3 == 2 a command with its id at +8,
// ended by info 0xFFFF [O, openunderworld-work/gameplaygoal/melee/ev.cpp]. Frames are 30 Hz keys.
struct FootClip {
    float frames = 0; // clip length in 30 Hz frames
    std::vector<std::pair<float, int>> events; // (frame, command), by frame
};
std::unordered_map<std::string, FootClip> footEvents(const cdc::BigfileSet& bf) {
    std::unordered_map<std::string, FootClip> out;
    auto bytes = bf.read("pc-w\\lara.drm");
    if (!bytes) return out;
    const auto d = cdc::parseDrm(std::move(*bytes));
    const auto rd16 = [](std::span<const uint8_t> v, size_t o) { uint16_t x = 0; if (o + 2 <= v.size()) std::memcpy(&x, v.data() + o, 2); return x; };
    const auto rd32 = [](std::span<const uint8_t> v, size_t o) { uint32_t x = 0; if (o + 4 <= v.size()) std::memcpy(&x, v.data() + o, 4); return x; };
    uint32_t base = 0;
    for (const auto& s : d.sections)
        if (s.type == cdc::SectionType::Object) { base = rd32(s.data, 0); break; }
    for (uint32_t i = 0; i < d.sections.size(); ++i) {
        const auto& s = d.sections[i];
        if (s.type != cdc::SectionType::DtpData || s.id != base) continue;
        const auto ptrs = cdc::sectionPointers(d, i);
        const auto list = ptrs.find(0x58);
        if (list == ptrs.end()) break;
        const auto& ls = d.sections[list->second.section];
        const auto lptrs = cdc::sectionPointers(d, list->second.section);
        const uint32_t n = rd32(s.data, 0x54);
        for (uint32_t k = 0; k < n; ++k) {
            const uint32_t e = list->second.offset + 12 * k;
            const auto name = lptrs.find(e + 8);
            if (name == lptrs.end()) continue;
            std::string nm;
            const auto& nd = d.sections[name->second.section].data;
            for (size_t c = name->second.offset; c < nd.size() && nd[c]; ++c) nm += char(nd[c]);
            const int16_t animId = int16_t(rd16(ls.data, e));
            const uint32_t evId = rd32(ls.data, e + 4);
            FootClip fc;
            for (const auto& x : d.sections)
                if (x.type == cdc::SectionType::Animation && x.id == uint32_t(animId)) {
                    fc.frames = float(anim::decodeClip(x.data).durationSeconds() * 30.0);
                    break;
                }
            for (const auto& x : d.sections) {
                if (x.type != cdc::SectionType::DtpData || x.id != evId) continue;
                for (size_t at = 4; at + 8 <= x.data.size();) {
                    const uint16_t info = rd16(x.data, at);
                    if (info == 0xFFFF) break;
                    if ((info & 3) == 2)
                        if (const int cmd = int16_t(rd16(x.data, at + 8)); cmd >= 0x34 && cmd <= 0x36) fc.events.emplace_back(float(rd16(x.data, at + 2)), cmd);
                    at += 8 + size_t(info >> 12) * 4;
                }
                break;
            }
            std::ranges::stable_sort(fc.events, {}, &std::pair<float, int>::first);
            out.emplace(lower(nm), std::move(fc));
        }
        break;
    }
    return out;
}


bool sameClip(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return std::tolower(x) == std::tolower(y); });
}

} // namespace

// The contract's input bitmask: 1 Fwd, 2 Back, 4 Left, 8 Right, 0x10 Jump, 0x20 Interact, 0x40 Crouch, 0x80 Sprint,
// 0x100 Walk, 0x200 Grapple, 0x400 Fire, 0x800 Aim (the stick against the camera, 0.3 dead zone).
unsigned inputMask(const Actions& a) {
    unsigned m = 0;
    if (a.move.y > 0.3f) m |= 1;
    if (a.move.y < -0.3f) m |= 2;
    if (a.move.x < -0.3f) m |= 4;
    if (a.move.x > 0.3f) m |= 8;
    if (a.jump) m |= 0x10;
    if (a.interact) m |= 0x20;
    if (a.drop) m |= 0x40;
    if (a.sprint) m |= 0x80;
    if (a.walk) m |= 0x100;
    if (a.grapple) m |= 0x200;
    if (a.fire) m |= 0x400;
    if (a.aim) m |= 0x800;
    return m;
}

// The chart's view of World / Player: input actions timed here from the same Actions the world got.
struct Shadow::Impl : ChartContext, PlayerDriver {
    enum Button { Jump, Crouch, Sprint, Interact, Grapple, ManualAim, Grenade, ReAim, Shoot, TargetLock, kButtons };
    std::array<ButtonTime, kButtons> buttons;
    // Seconds since each button's last press (never pressed: as long ago as tru.exe's zeroed press time can be).
    std::array<float, kButtons> sincePressed = [] { std::array<float, kButtons> t; t.fill(1e9f); return t; }();
    const World* w = nullptr;
    glm::vec2 stickWorld{0};
    float stickLen = 0;
    std::ofstream trace;
    bool log = false, started = false, lastMatch = true;
    uint64_t ticks = 0, matched = 0, diverged = 0, divergences = 0, lastChanges = 0;
    int lastState = -1, stateTicks = 0;
    // ---- group B ---- the controller clip bridging kind-2 requests' animation end (Shadow::tick)
    std::string ctlClip;
    bool ctlLoop = true;
    uint64_t ctlClipSince = 0, kind2Since = 0;
    int kind2State = -1;

    int button(int id) const {
        switch (id) { // generalbank action map DTP 47 (docs/GAMEPLAY.md "Button timing", "Rope inputs", Melee.cpp)
        // 136 (context 8) and 115 (context 9) share control 0 with 52, 135 (context 12) and 72 (context 19) control 1
        // with 50 (am.txt A0 / A1 / A86 / A126) [O]; contexts not modelled [I].
        // 119 / 118 (context 10): control 0 (button 3, Jump) / control 1 (button 2, Crouch) (am.txt A77 / A76) [O].
        case 52: case 47: case 136: case 115: case 119: return Jump;
        case 50: case 51: case 101: case 135: case 72: case 118: return Crouch;
        case 42: return Sprint;
        // 112 (context 14), 34 (context 17), 79 (context 0): control 2 = virtual button 0, Interact
        // (openunderworld-work/gameplaygoal/melee/am.txt A89 / A103 / A119) [O]; the contexts are not modelled [I].
        // A125: 41 (context 19, hand over hand on a pole) also uses control 2.
        case 99: case 32: case 44: case 48: case 75: case 112: case 34: case 79: case 41: return Interact;
        case 46: return Grapple;
        case 25: case 37: return ManualAim;
        case 102: return Grenade;
        // 33 (context 17): control 4 = button 5, Shoot (context 18: control 46 = button 21, the vehicle's; ours folds
        // contexts); 35 (context 17): control 22 = button 4, Target Lock (am.txt A100 / A102 / A111; control records B4 /
        // B22 / B46 code 5 / 4 / 0x15) [O]; contexts not modelled [I].
        case 33: return Shoot;
        case 35: return TargetLock;
        // 28 (context 0): control 29 = virtual button 8 (ours "recenter", Q / pad left stick click), second control 9 =
        // virtual button 9 (Manual Aim) (am.txt A118) [O].
        case 28: return ReAim;
        default: return -1;
        }
    }
    Action action(int id) const override {
        const int b = button(id);
        if (b < 0) return {};
        const ButtonTime& t = buttons[size_t(b)];
        return {true, t.down, t.edge, t.time};
    }
    // The walk modifier (input 0x220 / the device's walk button, which tru.exe folds into the stick magnitude it hands
    // the chart, 0xFADFB0 g_PlayerControl -> +0xB0 -> +0x18 magnitude [U: the fold]) holds a full stick in the walk zone: the middle of the
    // state's 0x20A..0x20B band (SCCTest_MoveSpeed's walk zone) [I].
    float stickLevel() const override {
        if (!walkHeld || !rt) return stickLen;
        const auto t0 = rt->propFloat(0x20A), t1 = rt->propFloat(0x20B);
        return t0 && t1 ? std::min(stickLen, 0.5f * (*t0 + *t1)) : stickLen;
    }
    bool walkHeld = false;
    glm::vec2 stick() const override { return stickWorld; }
    // The stick record's angle (0xFADFB0 g_PlayerControl -> +0xB0 -> +0x10 relAngle), 0x6F7C10 PlayerStick_UpdateAngles in single precision (D3D9 leaves the x87 in
    // 24-bit precision, so every step rounds to float): a = atan2(pad y, pad x) with the pad y down; v = frac((pi/2 - a)
    // / 2pi) * 2pi; on the ground the record's mode byte +0xB0 is 3 [O-runtime: Wine STICKDUMP, t1204 run jumps], so
    // +0x8 = frac((C + v) / 2pi) * 2pi with C the camera yaw (0x5E78F0 Camera_GetYaw), and +0x10 = 0x431D70 Math_WrapAnglePi(+0x8 - Y), Y the yaw
    // 0x6F7F40 PlayerStick_SetReferenceYaw stored at 0xFADF90 g_PlayerStickReferenceYaw (her instance +0x38 yaw) [O: decomp]: the stick against her heading through the live
    // camera. Wine j50 / j55 (identical keys, her yaw 0x40490FD0 both): C + v = 3.14563 / 2.87339, so Forward read
    // +0.004 (T151) / -0.268 (T149): the sign of a straight Forward is the camera's, which the corpus's CAMFOLLOW does
    // not pin (it moves the camera, not its yaw). The keyboard's pad is (cos t, -sin t) of the key direction t
    // [O-runtime: Forward (-4.371e-8, -1), Left (-1, 8.742278e-8)]. Ours: C = World::stickYaw - pi/2 and Y = heading +
    // pi/2 in tru.exe's convention (a camera along her heading reads C = Y - pi) [I: our camera's bits are not
    // tru.exe's]; the +0xEC bit 1 lock branch is not modelled [I].
    glm::vec2 moveIn{0}; // this tick's move input (x right, y forward)
    float ctrlYaw = 0;
    std::optional<float> stickRelative() const override {
        if (glm::dot(moveIn, moveIn) < 1e-12f) return 0.0f;
        const auto frac2pi = [](float x) {
            const float t = x / 6.2831855f;
            return (t - std::floor(t)) * 6.2831855f;
        };
        const float t = std::atan2(moveIn.y, moveIn.x); // the key / stick direction, right 0, forward pi/2
        const float px = std::cos(t), py = -std::sin(t);
        const float a = std::atan2(py, px);
        const float v = frac2pi(1.5707964f - a);
        const float c = ctrlYaw - 1.5707964f;
        const float y = w->player().state().yaw + 1.5707964f;
        const float s = frac2pi(c + v);
        const float u = (s - y) / 6.2831855f;
        float r = (u - std::floor(u)) * 6.2831854820251465f;
        if (r > 3.1415927410125732f) r -= 6.2831854820251465f;
        return r;
    }
    // The live camera's axes as tru.exe's g_camera +0x10 matrix rows (0x5E0900 Matrix_BuildLookAt: look = position -> look point, right = down x
    // look with down the world's -z, then orthonormal; row 1 = the camera's down), and the pad from the move input as
    // the keyboard path builds it [O-runtime: Wine stick dumps].
    std::optional<CameraAxes> cameraAxes() const override {
        if (const auto& p = w->cameraRowsPin()) return CameraAxes{(*p)[0], (*p)[1], (*p)[2]}; // a take's var_cam38 rows
        return cameraRows(w->camera());
    }
    static std::optional<CameraAxes> cameraRows(const CameraState& c) {
        glm::vec3 f = c.target - c.position;
        if (glm::dot(f, f) < 1e-6f) return std::nullopt;
        f = glm::normalize(f);
        glm::vec3 r = glm::cross(f, glm::vec3(0, 0, 1));
        if (glm::dot(r, r) < 1e-8f) return std::nullopt;
        r = glm::normalize(r);
        return CameraAxes{r, glm::cross(f, r), f};
    }
    std::optional<glm::vec2> pad() const override {
        if (glm::dot(moveIn, moveIn) < 1e-12f) return glm::vec2(0);
        const float t = std::atan2(moveIn.y, moveIn.x);
        return glm::vec2(std::cos(t), -std::sin(t));
    }
    // Before a posed case's start tick she stands pinned at the case start (driveTick) [I: harness only]
    bool pinned() const { return enterState >= 0 && enterPose.has_value(); }
    // ... and the case does not begin in a hold (its chain runs no 420 / 230, the states seedAttach seeds): tru never stood
    // pinned there, so the chart runs no markup search and keeps what it holds. A hold start keeps the pinned searches:
    // the Wine take began held, and the freeclimb cc_dice_* cases (S600 from a ledge hang) need that hang's history.
    bool pinFrozen() const {
        return pinned() && !rt->chainHasAction(enterState, 420) && !rt->chainHasAction(enterState, 230);
    }
    // 0x7296C0 Player_MarkupSearch on a decoded profile (Player::markupSearch) against her live pose and the control yaw. 0x6EBA90 PlayerInput_GetControlYaw (not in
    // stick mode 3): input record +0xC (the stick's angle) + input +0x190 angleOffset + her instance's heading (+0x38) [O: decomp];
    // a neutral stick adds no angle [I: +0xC and +0x190 taken as 0 then], so her heading; pushed, the stick's world yaw.
    std::optional<Aim> markupSearch(const MarkupProfile& p) const override {
        if (pinFrozen()) return Aim{}; // no search while pinned before a non-hold start (driveTick's pin)
        const float yaw = stickLen > 0.0f ? std::atan2(stickWorld.y, stickWorld.x) : heading();
        std::optional<glm::vec3> lift;
        if (p.bone > 0)
            if (const auto b = w->boneWorld(p.bone), r = w->boneWorld(0); b && r) lift = *b - *r;
        // player +0xEA0 detachedMarkup (action 510's enter, chart/Jump.cpp airEnter: markup index + 1, 0 none)
        const int released = const_cast<Impl*>(this)->playerInt(0xEA0) - 1;
        // property 499 (0x1F3) of the state asking: the ledge class table's junction shelf test (0x74BB50 Ledge_JunctionShelfTest -> 0x784BC0 ChartState_GetPropertyBool)
        const int moveZone = rt->propInt(0x1F3).value_or(-1);
        const auto f = w->player().markupSearch(p, rt->mirrored(), yaw, stickLen > 0.0f, lift, released,
                                                p.velocityMode == 1 ? queryVelocity : std::nullopt, searchAttach(), moveZone);
        if (!f.known) return std::nullopt;
        if (f.target.markup < 0) return Aim{};
        const Aim aim{slot(f.target.markup, f.target.seg, f.target.t), f.flags, f.cls, f.target.frames, f.uncertain};
        if (const auto& mk = w->collision().markup[size_t(f.target.markup)];
            mk.type >= 16 && mk.type <= 20 && mk.points.size() == 3 && !attachedMarkup())
            const_cast<Impl*>(this)->grabbedHold = aim.target;
        return aim;
    }
    // ---- group A ----
    std::optional<float> sincePress(int id) const override {
        const int b = button(id);
        return b < 0 ? std::nullopt : std::optional<float>(sincePressed[size_t(b)]);
    }
    std::optional<bool> lowCeiling() const override { return !w->player().roomToStand(); }
    // 0x1FD: drive mode reads the floor under her (a slide face, Player::slideUnder); the shadow the controller's Slide
    // (the input-sources table: circular in drive mode).
    std::optional<bool> onSlideFloor() const override {
        if (!driving) return std::nullopt;
        // a launched flight off the slope (slope_jump*) is not on it: the jump leaves +0x11D0 slopeSlideKind cleared until a landing
        // contact sets it again, else T12 (OnSlopeSlide) took her straight back into slope_landfront on the take-off
        // frame (self-test ch20_yggdrasil_hall_slide) [I: which action clears +0x11D0 is not decoded]
        if (launched && w->player().state().vel.z > 0) return false;
        return w->player().slideUnder();
    }
    // 0x6F2800 Combat_IsInCombatMode [I]: ours a weapon in hand (or being drawn) or the target lock held (input 33, Target Lock).
    std::optional<bool> combatMode() const override { return w->combat().drawn || aimHeld; }
    // 0x74FD70 SprintStamina_CanSprint [I]: ours the run's sprint rule (Player.cpp: stamina spent within sprintSeconds - sprintResume).
    std::optional<bool> canSprint() const override {
        const auto& t = w->player().tuning();
        return w->player().state().sprintUsed <= t.sprintSeconds - t.sprintResume;
    }
    // 0x7633E0 PSCCF_WallJumpAttach asks the wall probe itself (0x7594C0 WallJump_Probe == 2) [O]; drive mode does so (no controller wall-jump state to
    // read), the shadow keeps reading our controller's wall [I].
    std::optional<bool> wallJumpAttach() const override {
        if (driving) {
            const auto p = wallJumpProbe();
            return p ? std::optional<bool>(*p == 2) : std::nullopt;
        }
        return w->player().wallJumpWall().has_value();
    }
    // Agent +0x90: game ms of the last too-steep ground contact (message 0x1C9 from the ground check 0x5DCE20 Instance_GroundCheck; ours the
    // shadow's own ground check, `ground.steep`).
    std::optional<bool> wallSlideRecent() const override { return lastSteepMs > 0 && nowMs - lastSteepMs <= 99; }
    bool aimHeld = false;
    uint32_t nowMs = 0, lastSteepMs = 0;
    // Player +0xF3C supportFoot from the support-foot events of the clip Lara's anim layer plays (0x716F30 Player_HandleAnimEvent handles that layer's
    // events): the chart's clip on the runtime's clip clock (0x783470 ChartRuntime_EnterAnim) [O], for a kind-2 request the pattern its anim
    // graph node plays (ChartRuntime::resolveRequest; stick_jump_open: S39 ng_1foot_idle sets foot 1, S40's node plays its
    // idle, whose 0x36 / 0x35 leave foot 0, and S246 falls to T295 under Wine [O-runtime]). Only while a request resolves
    // to no pattern does ours take our controller's clip and time [I]. Fired as the clock passes them (the anim update's
    // order against the chart tick [U]: ours after it).
    std::unordered_map<std::string, FootClip> footClips;
    uint64_t footChanges = ~0ull;
    std::string footClip;
    float footFrame = 0;
    int foot = 0;
    std::optional<int> supportFoot() const override { return footClips.empty() ? std::nullopt : std::optional<int>(foot); }
    void updateFoot(const ChartRuntime& rt, const PlayerState& s) {
        const Request* p = rt.pattern();
        const float len = rt.animLengthFrames();
        const bool pattern = p && len > 0;
        const std::string name = lower(pattern ? std::string_view(p->clip) : std::string_view(s.clip));
        const auto it = footClips.find(name);
        if (it == footClips.end()) return;
        const FootClip& fc = it->second;
        const float total = pattern ? len : fc.frames;
        float f = pattern ? rt.animFrames() : float(s.clipTime * 30.0);
        if ((pattern ? rt.animLoops() : s.loop) && total > 0) f = std::fmod(f, total);
        const bool mirror = pattern ? rt.mirrored() : s.mirror;
        const auto fire = [&](float lo, bool loInclusive, float hi) {
            for (const auto& [at, cmd] : fc.events)
                if ((loInclusive ? at >= lo : at > lo) && at <= hi)
                    foot = cmd == 0x35 ? 0 : ((cmd == 0x34) != mirror ? 1 : 2); // 0x716F30 Player_HandleAnimEvent with 0x6EDD00 Anim_IsMirrored
        };
        // A chart clip restarts when the runtime starts it (clipStarts); the controller's clip only when it changes.
        if ((pattern && rt.clipStarts() != footChanges) || name != footClip) {
            fire(pattern ? rt.clipStartFrame() : 0.0f, true, f);
        } else if (f >= footFrame) {
            fire(footFrame, false, f);
        } else {
            fire(footFrame, false, total), fire(0, true, f); // looped
        }
        footChanges = pattern ? rt.clipStarts() : ~0ull, footClip = name, footFrame = f;
    }
    // The upper-body chart (agent 1, player +0xF14 upperBodyChart_F14), ticked after Lara's as 0x768C50 StateControlState::Update does: conditions 0x401 / 0x404 /
    // 0x408 read its current state's bool property (0x6EEF00 Chart_GetCurrentStateBoolProp mode 1, false when absent; ours the value in force [I]).
    const ChartRuntime* upper = nullptr;
    std::optional<bool> upperProp(uint16_t id) const override {
        if (!upper) return std::nullopt;
        return upper->propBool(id).value_or(false);
    }
    // ---- end group A ----
    // Player +0x6DC - z. +0x6DC is the chart's own store (playerFloat): actions 515 Entry (0x72FBF0 PSCAF_RecordJumpRefHeight_Entry, Ground.cpp) /
    // 508 Exit (0x75C550 PSCAF_FallExit_StoreFallStartZ) write her root z, and the player mode's message 0x2A (0x71FFE0 Player_HandleMessage -> 0x700060 Player_ResetHealthFull) on placement,
    // which the shadow does at its start.
    float fallDistance() const override { return const_cast<Impl*>(this)->playerFloat(0x6DC) - w->player().state().pos.z; }
    // The ground check (tru.exe 0x71B910 Player_GroundCheck -> 0x5DCE20 Instance_GroundCheck), run here on her root each tick, independent of the controller's
    // state. The ray starts half her height (player data +0x10 x 0.5) over her feet [O: 0x71B910 Player_GroundCheck's first span, at least
    // that]; a face counts as floor only within the second span under her feet: half her height while she stands on an
    // instance (support handle +0x610 carrierHandle, set when the last check's hit was an instance, result 2) and 0 on the terrain
    // [O: 0x71B910 Player_GroundCheck / 0x5DCE20]. Ours: an instance = a dynamic body; 1 unit instead of 0 for float error; the +0x11CC groundOverrideA /
    // +0x11D8 groundOverrideB overrides and move mode 0x14's quarter height are not modelled [I]. So a walk off a step lower than her
    // feet finds no floor at once, as tru.exe's does.
    game::Player::GroundCheck ground;
    bool supportBody = false;
    // 0x71B910 Player_GroundCheck runs the check only while collision mask 0xFADA74 g_PlayerCollisionMask has bit 8 (0x768B60 StateControlState::Start starts it at 0x48; the flight's
    // actions 503 / 510 set 0x49 / 0x81 / 0xC9 and clear 0x48 while she rises, Jump.cpp's CollisionMask effects); a
    // skipped check drops her support (0x5D76B0 Player_ClearSupport: +0x610 = 0), posts nothing and finds no floor.
    uint32_t collisionMask = 0x48;
    std::optional<bool> stairsByte = false; // Lara +0x11D4 (ChartContext::onStairs), kept while the check is skipped
    // The last free-climb hold a markup search found while nothing was attached (a falling grab's +0xA64 jumpTarget): the hold a
    // Wine case that began in a free-climb state had been grabbed onto (seedAttach) [I: harness only]
    MarkupSlot grabbedHold;
    // Lara +0x600 supportNormal: the support normal, written by 0x71B910 Player_GroundCheck from the check's hit (+0x20) when 0x5DCE20 Instance_GroundCheck reports ground
    // (result bit 0), kept otherwise [O]. +0x5F0 steepNormal: written only by the player message handler 0x76FC30 StateControlState::HandleMessage on 0x1C9 (too
    // steep) / 0x1CA, from +0x600 for a terrain face (an object's own +0x20 otherwise [U]; ours takes the face normal),
    // kept otherwise [O].
    glm::vec3 supportNormal{0}, steepNormal{0};
    void groundCheck(const Charts& c) {
        if (!(collisionMask & 8)) {
            ground = {}, supportBody = false;
            return;
        }
        const float half = c.data<float>(0x10) * 0.5f;
        const glm::vec3 feet = w->player().state().pos;
        ground = w->player().groundCheck(feet, w->player().groundCheckAbove(half), supportBody ? half : 1.0f);
        supportBody = ground.floor && ground.onBody;
        stairsByte = ground.stairs;
        if (ground.floor || ground.steep) supportNormal = ground.normal;
        if (ground.steep) steepNormal = ground.normal;
    }
    std::optional<bool> onStairs() const override { return stairsByte; }
    std::optional<glm::vec3> steepFaceNormal() const override { return steepNormal; }
    std::optional<glm::vec3> supportFaceNormal() const override { return supportNormal; }
    const PlayerState* player() const override { return &w->player().state(); }
    const World* world() const override { return w; }

    // ---- group B ----
    const ChartRuntime* upperChart() const override { return upper; }
    // The live controller's markup state as tru.exe's player slots: the attached markup (+0xC94 attachTarget) while she hangs /
    // shimmies / climbs up / is on a pole, beam, ladder, perch, pillar or hold (Player::attachedMarkup), the jump target
    // (+0xA64) of an aimed ground jump (PlayerState::aimMarkup) or of a hang jump in flight (its ledge).
    MarkupSlot slot(int m, int seg, float t) const {
        const auto& col = w->collision();
        if (m < 0 || size_t(m) >= col.markup.size()) return {};
        const auto& mk = col.markup[size_t(m)];
        MarkupSlot r;
        r.markup = m;
        r.flags = collision::mud(mk); // MarkUp +0x28
        r.live = !mk.velocity.empty();
        if (mk.points.empty()) return r;
        const int n = int(mk.points.size());
        const int s = std::clamp(seg, 0, std::max(0, n - 2));
        const glm::vec3 a = mk.points[size_t(s)], b = mk.points[size_t(std::min(s + 1, n - 1))];
        // The controller's ledge t is an x/y distance along the segment (Player.cpp segLen / pointOn), so the fraction
        // divides by the x/y length; the 3-D one made it short on a sloped ledge: bedroom 973 (13.2 drop over 852.9)
        // caught 79 in from its end gave 0.90728, tru.exe's +0xC98 gripParam 0.90739 (Wine probe) = the end inset in the
        // segment's own measure, as ours' hit is (Player::ledgeOnArcIn insets along the 3-D line) [O].
        // A vertical segment (pillars 15, vertical poles) has no x/y length: there t is the 3-D distance along it (the
        // grip's height on the column; a fraction of 0 put every pillar grip at the top point, Wine t1194 holds 0.267).
        const float len2 = glm::length(glm::vec2(b - a)), len = len2 > 1e-3f ? len2 : glm::length(b - a);
        const float f = len > 0 ? std::clamp(t / len, 0.0f, 1.0f) : 0.0f;
        r.param = float(s) + f;
        r.point = a + (b - a) * f;
        const float yaw = w->player().state().yaw;
        r.normal = -glm::vec3(std::cos(yaw), std::sin(yaw), 0); // [I] outward: she faces the markup
        if (r.flags & 0x10000) { // beams: 0x6FE7E0 Markup_GetNormal (0x6FEBD9 branch) n = unit cross(p1 - p0, up) (0x432120 Vec4_Cross) [O decomp]
            const glm::vec3 n = glm::cross(b - a, glm::vec3(0, 0, 1));
            if (glm::length(n) > 0) r.normal = glm::normalize(n);
        }
        return r;
    }
    // The game's attached markup (Player::attachedMarkup) as a slot.
    MarkupSlot gameAttached() const {
        const PlayerState& s = w->player().state();
        const int m = w->player().attachedMarkup();
        if (m < 0 || s.state == game::State::HangJump) return {};
        if (s.state == game::State::Climb) return slot(m, 0, 0);
        return slot(m, s.ledgeSeg, s.ledgeT);
    }
    // +0xC94 attachedMarkup is the chart's own (chartAttached, attached by its actions): the controller attaches on its own frame
    // (a caught ledge is hung from the tick the flight meets it), tru.exe only in the attach state's action 230. Its
    // geometry (param, point) follows the controller while both hold the same markup.
    // +0xC94 for Player::markupSearch: the chart's attached markup (drive mode: the chart's own)
    game::Player::SearchAttach searchAttach() const {
        const MarkupSlot a = attachedMarkup();
        if (!a) return {};
        return {a.markup, int(a.param), a.point};
    }
    MarkupSlot attachedMarkup() const override {
        if (driving) return chartAttached ? *chartAttached : MarkupSlot{};
        if (!chartAttached) return gameAttached();
        const MarkupSlot& c = *chartAttached;
        if (!c) return {};
        const MarkupSlot g = gameAttached();
        return g.markup == c.markup ? g : c;
    }
    MarkupSlot jumpTarget() const override {
        // +0xA64 jumpTargetMarkup is the chart's own in drive mode (chartTarget, chartJumpTarget): the conditions and actions that read it
        // through jumpTarget() see it too (action 210's height blend read none, so the prologue slab's hurdle_low_onto
        // played its 158-high sub-layer alone and she fell back off the 253-high slab)
        if (driving) return chartTarget.target;
        const PlayerState& s = w->player().state();
        if (s.aimMarkup >= 0) return slot(s.aimMarkup, s.aimSeg, s.aimT);
        if (s.state == game::State::HangJump) return slot(s.ledge, s.ledgeSeg, s.ledgeT);
        return {};
    }
    // 0x702D20 AnimTarget_AlignToPointLessClipOffset -> 0x702BA0 AnimAlign_SetTargetRelative -> 0x437120 AnimAlign_SetPending for the state's kind-1 request [O decomp]: the root before the clip's own root
    // motion is the hold pose less the clip header's alignment (0x435EC0 AnimClip_GetAlignPosMirrored / 0x435F20 AnimClip_GetAlignRotMirrored: the whole clip's root motion from
    // frame 0, `Player::clipAlign`, not from the frame the request starts on) turned into the hold's frame; v = that root
    // less hers in her frame, yaw = the turn onto it. [I: the clip motion's turn is applied at the window's end.]
    void alignToHold(const MarkupSlot& m) override {
        if (!driving || !pm || !m) return;
        const State* sd = rt->charts().player.state(rt->state());
        if (!sd || sd->requestKind != 1 || sd->request < 0 || size_t(sd->request) >= rt->charts().requests.size()) return;
        const Request& r = rt->charts().requests[size_t(sd->request)];
        if (r.window != 3) return;
        const PlayerState& s = w->player().state();
        const bool mirror = rt->mirrored() != r.mirror;
        const auto span = pm->clipAlign(r.clip, mirror);
        if (!span) return;
        // a ladder's 0x7350B0 Ladder_GetAttachRungRoot runs on player +0x9F0 jumpTargetPoint, the jump target's point (0x74DCD0 LadderRungAlignAnimTarget reads it before the attach; ours
        // the attached slot's point: lad_a234 940.25 where Wine's is 1507.2, both past the lowest rung), its floor ray
        // from her root
        const auto& mk = w->collision().markup;
        const bool ladder = size_t(m.markup) < mk.size() && mk[size_t(m.markup)].type == 9;
        const auto pose = pm->familyPose(m.markup, ladder ? m.point : s.pos, s.yaw, r.clip, s.pos);
        if (!pose) return;
        const float yawBefore = pose->second - span->second;
        const glm::vec3 before = pose->first - rotYawWorld(yawBefore, span->first);
        align.v = worldToModel(s.yaw, before - s.pos), align.yaw = wrapRad(yawBefore - s.yaw), align.pending = true;
    }
    void ladderRungAlign() override { if (driving) align.ladderRung = true; }
    void ladderRungSnap() override { if (driving) rungSnap = true; }
    void ledgeHangAlign() override {
        const State* sd = driving ? rt->charts().player.state(rt->state()) : nullptr;
        if (sd && sd->requestKind == 2) align.ledgeHang = true;
    }
    // model space (-Y forward) by yaw into world (as Player's rotYaw) and back
    static glm::vec3 rotYawWorld(float yaw, glm::vec3 m) {
        const float c = std::cos(yaw + 1.5707963f), sn = std::sin(yaw + 1.5707963f);
        return {c * m.x - sn * m.y, sn * m.x + c * m.y, m.z};
    }
    static glm::vec3 worldToModel(float yaw, glm::vec3 v) {
        const float c = std::cos(yaw + 1.5707963f), sn = std::sin(yaw + 1.5707963f);
        return {c * v.x + sn * v.y, -sn * v.x + c * v.y, v.z};
    }
    static float wrapRad(float a) { return std::remainder(a, 6.2831853f); }
    std::optional<std::pair<glm::vec3, glm::vec3>> markupSegment(int m, int seg) const override {
        const auto& col = w->collision();
        if (m < 0 || size_t(m) >= col.markup.size()) return {};
        const auto& p = col.markup[size_t(m)].points;
        // 0x5C3AA0 MarkUp_GetSegmentEnds takes an index past the last segment as the last one (with a debug print)
        if (seg < 0 || p.size() < 2) return {};
        const size_t s = std::min(size_t(seg), p.size() - 2);
        return std::pair{p[s], p[s + 1]};
    }
    int markupSegmentCount(int m) const override {
        const auto& col = w->collision();
        if (m < 0 || size_t(m) >= col.markup.size()) return 0;
        return std::max(0, int(col.markup[size_t(m)].points.size()) - 1);
    }
    std::optional<float> playerRay(glm::vec3 a, glm::vec3 b) const override {
        const float d = glm::length(b - a);
        if (d <= 0) return {};
        if (const auto h = w->collision().playerRay(a, (b - a) / d, d, true)) return h->t;
        return {};
    }
    bool hasCollision() const override { return w != nullptr; }
    glm::vec3 position() const override { return w->player().state().pos; }
    // instance +0x90 segmentMatrices -> +0x70: skeleton segment 1's matrix translation, ours World::boneWorld(1) [O-runtime: Wine
    // cc_dice_up_hold t100 +0x70 = ours (-24546.7, -3071.5, 2451.2), boneWorld(1) (-24544.4, -3069.1, 2449.9) on the
    // same hold pose; boneWorld(0) is her root]
    glm::vec3 rootBone() const override { return w->boneWorld(1).value_or(position()); }
    float heading() const override { return w->player().state().yaw; }
    // The anim layer (instance +0x280 animComponent_280 -> +0x14) the beam balance 0x743900 BeamController_BalanceSteer drives: its blend type +0xF9 = the playing
    // pattern's +0x17 (0x4428A0 AnimLayer_PlayPattern; an unresolved kind-2 node keeps the last pattern's), its parameters +0x8C / +0x90
    // (animBlend, weighed into the sub-layers by anim::layerBlendWeights in driveTick) [O]. Heading: instance +0x38
    // outright, in drive mode only (shadow mode records the chart's effects without moving her).
    std::optional<int> layerBlendType() const override {
        if (const Request* p = rt ? rt->pattern() : nullptr) return int(p->blendType);
        return lastLayerType;
    }
    void setLayerBlend(float p8C, float p90) override { animBlend = glm::vec2(p8C, p90); }
    void setHeading(float yaw) override {
        if (driving && pm) pm->setYaw(yaw);
    }
    float controlYaw() const override { return w->stickYaw(); }
    uint32_t gameMs() const override { return uint32_t(double(w->ticks()) * kTickSeconds * 1000.0); }
    int ledgeClearanceClass() const override {
        const PlayerState& s = w->player().state();
        if (s.ledge < 0 || size_t(s.ledge) >= w->collision().markup.size() || w->collision().markup[size_t(s.ledge)].type != 1) return 0;
        return w->player().hangClearanceClass();
    }
    std::optional<bool> ledgeShelf(int m, float param) const override {
        const auto& col = w->collision();
        if (m < 0 || size_t(m) >= col.markup.size() || col.markup[size_t(m)].points.size() < 2) return {};
        const auto& p = col.markup[size_t(m)].points;
        const int seg = std::clamp(int(param), 0, int(p.size()) - 2);
        const float t = (param - float(seg)) * glm::length(glm::vec2(p[size_t(seg) + 1] - p[size_t(seg)]));
        return w->player().ledgeShelf(m, seg, t);
    }
    std::optional<int> hurdlePastClass(glm::vec3 q, glm::vec2 f) const override { return game::hurdlePastClass(w->collision(), q, f); }
    // ---- end group B ----

    // ---- group J ----
    // 0x5DCE20 Instance_GroundCheck clears bit 19 every check and sets it when it finds no floor (posting 0x1CC): the shadow's ground check.
    std::optional<bool> noFloor() const override { return !ground.floor; }
    // Instance velocity +0x2A0 per 30 Hz frame [I: her displacement this 60 Hz tick x 2, root motion included].
    std::optional<glm::vec3> velocity() const override {
        if (driving) return w->player().state().vel / 30.0f; // instance +0x2A0 per 30 Hz frame: the drive's own velocity
        return (w->player().state().pos - w->previous().pos) * 2.0f;
    }
    // Bone 0 z now minus previous frame's (+0x90 / +0x94 prevBoneMatrices, docs/re/CAMERA.md) [I: bone 0 moves with her root].
    std::optional<float> boneRise() const override {
        if (driving) return lastRise;
        return w->player().state().pos.z - w->previous().pos.z;
    }
    std::optional<bool> combatFlag(int bit) const override {
        if (bit == 22) return w->combat().headShotReady; // 0x400000 (0x6E6630 Combat_LatchHeadShot), Combat.hpp
        if (bit == 27) return w->combat().adrenalineMode; // 0x8000000 (focused fire)
        return {};
    }
    std::optional<bool> carrying() const override { return w->heldPortable() != 0; }
    std::optional<bool> carriedEncumbers() const override { return w->heldPortable() != 0 && w->player().state().encumbered; }
    // 0x759260 WallJump_Anticipate / 0x7594C0 WallJump_Probe answer no wall while the jump query in effect (player +0xA84 jumpQuery, 0x6F1950 Player_GetQueryProfile) has +0x2C flag 0x80
    // [O: decomp]; ours: the profile chartMarkupSearch last ran (0 none: the rays run).
    bool queryComingDown() const {
        const int id = const_cast<Impl*>(this)->playerInt(0xA84);
        if (id <= 0) return false;
        const auto p = decodeProfile(chart().charts(), id);
        return p && (p->flags & 0x80);
    }
    std::optional<bool> wallJumpAnticipate(float frames) const override {
        return !ground.floor && !queryComingDown() && w->player().wallJumpAnticipate(frames);
    }
    // 0x710380 Player_QueryJumpCandidates over ours' markup: ledges and hurdles (MUD 0x40010000) whose nearest point to P = her root + forward x
    // player data float +0x61C markupProbeForward lies (vertically) |dz| in [short +0xC44 markupDzMin, short +0xC46 markupDzMax) of her z, nearest two by horizontal
    // distance under short +0xC48 markupMaxHorizDist [O: decomp; the nearest point per polyline is ours, 0x709500 Ledge_FindNearestPoints's second point not ported].
    // The low bound is inclusive: 0x710380 Player_QueryJumpCandidates tests (float)C44 < dz != ((float)C44 == dz), i.e. C44 <= dz, so a ledge level
    // with her root (dz 0) is a candidate [O: decomp; Wine maproom_south_run_birth keeps +0x2C5 sweepCand = 1 at ticks 81-93 with
    // her z equal to the slot point's z (4683.89) through S11 -> S542].
    std::optional<Candidates> jumpCandidates() const override {
        const Charts& d = chart().charts();
        const PlayerState& s = w->player().state();
        const glm::vec2 fwd(std::cos(s.yaw), std::sin(s.yaw));
        const glm::vec3 p = s.pos + glm::vec3(fwd * d.data<float>(0x61C), 0);
        const float lo = float(d.data<int16_t>(0xC44)), hi = float(d.data<int16_t>(0xC46));
        float best[2] = {float(d.data<int16_t>(0xC48)), float(d.data<int16_t>(0xC48))};
        Candidates c;
        const auto& col = w->collision();
        for (size_t m = 0; m < col.markup.size(); ++m) {
            const auto& mk = col.markup[m];
            if (!(collision::mud(mk) & 0x40010000u) || mk.points.size() < 2) continue;
            float bd = 1e30f, bt = 0;
            int bs = 0;
            glm::vec3 bp{0};
            for (size_t i = 0; i + 1 < mk.points.size(); ++i) {
                const glm::vec3 a = mk.points[i], b = mk.points[i + 1];
                const glm::vec2 ab(b - a);
                const float l2 = glm::dot(ab, ab);
                const float t = l2 > 0 ? std::clamp(glm::dot(glm::vec2(p - a), ab) / l2, 0.0f, 1.0f) : 0.0f;
                const glm::vec3 q = a + (b - a) * t;
                const float dd = glm::length(glm::vec2(q - p));
                if (dd < bd) bd = dd, bt = t * std::sqrt(l2), bs = int(i), bp = q;
            }
            const float dz = std::abs(s.pos.z - bp.z);
            if (!(dz >= lo && dz < hi)) continue;
            MarkupSlot slot = this->slot(int(m), bs, bt);
            const glm::vec3 seg = mk.points[size_t(bs) + 1] - mk.points[size_t(bs)];
            const glm::vec2 n = glm::length(glm::vec2(seg)) > 0 ? glm::normalize(glm::vec2(-seg.y, seg.x)) : glm::vec2(0);
            slot.normal = glm::vec3(n, 0);
            if (bd < best[0]) best[1] = best[0], c.b = c.a, best[0] = bd, c.a = slot;
            else if (bd < best[1]) best[1] = bd, c.b = slot;
        }
        return c;
    }
    std::optional<Aim> takeoffAim(int kind) const override {
        const auto a = w->player().groundJumpAim(kind);
        if (a.target.markup < 0) return Aim{};
        return Aim{slot(a.target.markup, a.target.seg, a.target.t), a.flags, a.cls, a.target.frames};
    }
    // 0x7594C0 WallJump_Probe (Player::wallJumpProbe), asked while the ground check finds no floor (ours keeps no launch velocity on
    // the ground) [I].
    std::optional<int> wallJumpProbe() const override { return !ground.floor && !queryComingDown() ? w->player().wallJumpProbe() : 0; }
    // The aimed jump's +0xAC0 jumpTargetFlags / +0xA80 jumpTargetType (PlayerState::aimFlags / aimClass, set by Player::aimGroundJump) while a jump
    // target is held.
    std::optional<uint32_t> jumpQueryFlags() const override { return jumpTarget() ? w->player().state().aimFlags : 0u; }
    std::optional<int> jumpTargetType() const override { return jumpTarget() ? int(w->player().state().aimClass) : 0; }
    std::optional<ChartContext::Grapple> grapple() const override {
        const PlayerState& s = w->player().state();
        const game::State st = s.state;
        const bool on = st == game::State::GrappleThrow || st == game::State::GrappleSwing || st == game::State::GrapplePull ||
                        st == game::State::GrappleRappel || s.grappleUid != 0;
        if (!on) return ChartContext::Grapple{};
        return ChartContext::Grapple{true, s.grappleContact() != 0, ropePivot(s), s.ropeLength, s.previousRope,
                                     w->anims().grapple.minRope, w->player().canPullGrapple()};
    }
    std::optional<bool> grappleGround() const override { return w->player().grappleGround(rootBone()); }
    std::optional<bool> grappleSupport() const override { return w->player().grappleSupport(rootBone()).has_value(); }
    std::optional<bool> grappleSideWall() const override { return w->player().grappleSideWall(rootBone()).has_value(); }
    std::optional<Water> water() const override {
        const PlayerState& s = w->player().state();
        const int m = w->player().waterAt(s.pos);
        if (m < 0) return Water{};
        return Water{true, waterSurface(w->collision().markup[size_t(m)], glm::vec2(s.pos), double(w->ticks()) * kTickSeconds) - s.pos.z};
    }
    // Player +0x31C adrenalineModeScale / +0x2C5: the move sweep's record and jump-candidate byte (moveSweep, run each tick while collision
    // mask bits 0xA00 are set: property 566).
    int sweepRecord = -1;
    bool sweepCand = false;
    std::optional<bool> sweepFreshNow = false; // byte +0x320 (Chart.hpp sweepFresh)
    void moveSweep();
    std::optional<int> moveSweepRecord() const override { return sweepRecord; }
    std::optional<bool> sweepCandidates() const override { return sweepCand; }
    std::optional<bool> sweepFresh() const override { return sweepFreshNow; }
    std::array<uint32_t, size_t(JEffect::kCount)> effects{};
    void stateEntered(int from, int to) override;
    void effect(JEffect e, float v) override {
        ++effects[size_t(e)];
        if (e == JEffect::CollisionMask) { // +-0x48 / +-0xA00: or / clear (0x752410 PlayerChart_AirborneUpdate, property 566); else the new mask
            const int x = int(v);
            collisionMask = x == 0x48 || x == 0xA00     ? collisionMask | uint32_t(x)
                            : x == -0x48 || x == -0xA00 ? collisionMask & ~uint32_t(-x)
                                                        : uint32_t(x);
        }
        // 0x752410 PlayerChart_AirborneUpdate's refine (0x751FC0 Jump_RefineTargetAim -> 0x72B5C0 Chart_RefineJumpAim -> 0x70E050 Instance_SetGravityAndVelocity): drive mode aims her velocity at the chart's jump target
        // over the time left; the shadow leaves our controller's flight alone.
        if (e == JEffect::ReAim && driving && pm && chartTarget.target) aimAt(chartJumpTarget(*this), v);
    }
    // ---- end group J ----

    // ---- group CD ----
    // Player +0x8EC waterClass: 0x400 outside a water volume (ours Player::waterAt at her feet); inside one 0x5D3860 Water_GetDepthClass's class from
    // her root (+0x20) and the floor under her (+0x24) against the wave surface, lara.drm +0xAC / +0xAE / +0xB0 / +0xB2.
    // [I] +0x20 / +0x24 = root z / floor z minus the surface; the in-volume test also takes the floor when player +0x8DC
    // (the volume) is set, which it is here. [U] the volume-extent bits 0x800..0x4000 (+0x2C against volume +0x28 /
    // +0xC8 and the bone matrices) are not computed: values 2 / 3 of 0x1F5 read them.
    std::optional<uint32_t> waterFlags() const override {
        const PlayerState& s = w->player().state();
        const int m = w->player().waterAt(s.pos);
        if (m < 0) return 0x400u;
        const float surface = waterSurface(w->collision().markup[size_t(m)], glm::vec2(s.pos), double(w->ticks()) * kTickSeconds);
        const float root = s.pos.z - surface;
        const auto g = w->collision().groundProbe(s.pos + glm::vec3(0, 0, 50), 50 + 4000);
        const float floor = g ? g->point.z - surface : -1e9f;
        const Charts& d = chart().charts();
        const float ac = d.data<int16_t>(0xAC), ae = d.data<int16_t>(0xAE), b0 = d.data<int16_t>(0xB0), b2 = d.data<int16_t>(0xB2);
        if (!(root <= 0 || floor <= 0)) return 0x400u;
        if (!(floor <= -ac)) return 0x200u;
        if (!(floor <= -ae)) return 0x100u;
        if (!(floor <= -b0)) return 0x80u;
        if (-b2 < floor || -b0 < root) return 0x40u;
        return root <= -b2 ? 0x10u : 0x20u;
    }
    // (player +0x500 inventorySlots) +0x134: the drawn weapon's slot (weapon data +0xDC weaponId: 0 pistols, 2 Thor's hammer, 1 the rest), -1
    // with empty hands; carrying a portable the slot is not known [U: 3?].
    std::optional<int> gearSlot() const override {
        const CombatState& c = w->combat();
        if (c.drawn) return c.weapon == Weapon::Pistols ? 0 : c.weapon == Weapon::ThorHammer ? 2 : 1;
        if (w->heldPortable() != 0) return std::nullopt;
        return -1;
    }
    bool tracksCriticalSection() const override { return true; }
    std::optional<RayHit> rayHit(glm::vec3 a, glm::vec3 b, uint32_t) const override {
        const float d = glm::length(b - a);
        if (d <= 0) return {};
        const auto h = w->collision().playerRay(a, (b - a) / d, d, true); // [I] one ray mask for every tru.exe flag set
        if (!h) return {};
        RayHit r;
        r.point = h->point, r.normal = h->normal;
        if (h->dynamic >= 0) r.kind = 2; // stillBody / flag8000000 unknown for ours
        return r;
    }
    // The chart clip's command events (lara.drm anim list) and how far its clock had run.
    std::map<std::string, ClipEvents, std::less<>> clipCommands;
    uint64_t clipChanges = ~0ull;
    float clipFrame = 0;
    std::string clipName; // the clip whose events ran last tick, its length (30 Hz frames), loop flag and rate
    float clipLen = 0, clipRate = 1;
    bool clipLoops = false;
    // --chart-state N@T: the chart enters state N at world tick T (Shadow::enterAt); -1 none.
    int enterState = -1;
    std::optional<glm::vec4> enterPose; // --chart-state N@T@x,y,z,yaw: her case start for seedAttach
    uint64_t enterTick = 0;
    float enterElapsed = 0; // --chart-state N@T@pose@F: F frames of the state already run under Wine
    std::optional<glm::vec4> grabPose; // --chart-state ...@F@x,y,z,yaw: the spawn hold's pose (Shadow::grabAt, seedAttach)
    // ---- end group CD ----

    // ---- drive (--traversal chart; docs/re/PLAYER_CHART.md "Drive mode") ----
    // The chart decides; its effects are applied to Lara (Player::drive). The reads above that came from our controller
    // (the input-sources table) come from the drive's own state instead: velocity = the integrated instance velocity
    // (PlayerState::vel), bone rise = the last move's, attach = the chart's own +0xC94 attachedMarkup only, jump target = the chart's own
    // +0xA64 jumpTargetMarkup only (the controller's aim is gone).
    bool driving = false;
    int seededOffset = -1; // the markup whose grab offset +0xCE0 grabOffset seedAttach wrote (a pillar case's start)
    Player* pm = nullptr;
    std::optional<int> lastLayerType; // the anim layer's +0xF9 blendType as the last played pattern left it (layerBlendType)
    uint32_t placements = ~0u;
    uint32_t reindexes = 0;     // Player::reindexes() seen
    bool parked = false;        // the controller holds her (a boundary state): the chart restarts when she comes back
    float lastRise = 0;         // the last drive move's root z rise (bone 0 [I])
    int attachedBefore = -1;    // +0xC94's markup as the tick began (an attach made by this tick's change starts a blend)
    bool rungSnap = false;      // action 505's exit (0x734920 PSCAF_LadderRungAlign_Exit) ran in this change: stateEntered puts her on the rung
    bool launched = false;      // this flight was launched by a take-off (Jump) rather than walked off (Fall)
    int takeoffState = -1;      // the take-off state (action 504) the chart left last, and on which world tick
    uint64_t takeoffTick = ~0ull;
    struct Blend {
        bool on = false; int state = -1; glm::vec3 from{0}, to{0}; float yawFrom = 0, yawTo = 0, frames = 1, t = 0;
        std::string clip; bool mirror = false; float f0 = 0, f1 = 0; // when set: paced by the clip's root motion over [f0, f1]
    } blend;
    // Action 231's alignment onto a hurdle's AnimTarget (0x73DD70 Player_AnimTargetHurdleAlign): x/y (and the yaw unless prop 285) approach `to` by
    // the share of the gap each step leaves on top of the clip's root motion, over `frames` (prop 283).
    struct HurdleAlign { bool on = false; int state = -1; glm::vec3 to{0}; float yawTo = 0; bool yaw = false; float left = 0; } hurdleAlign;
    struct HoldTurn { float to = 0, left = 0; } holdTurn; // action 231's rotation blend onto a hold's +0x1270
    ChartRuntime* rt = nullptr;   // Lara's chart (agent 0) and the upper body's (agent 1), Shadow's
    ChartRuntime* up = nullptr;
    const Charts* ch = nullptr;
    // ---- end drive ----

    // The tick's input timing (the chart's action records), stick and ground check: shadow and drive alike.
    void inputs(const World& world, const Actions& a, glm::vec2 stickW, float stickL) {
        w = &world;
        const float dt = float(kTickSeconds); // [I] real time: the chart's timeMult ignores the combat time scale here
        const bool down[kButtons] = {a.jump, a.drop, a.sprint, a.interact, a.grapple, a.manualAim, a.grenade, a.recenter || a.manualAim,
                                     a.fire, a.aim};
        for (size_t i = 0; i < kButtons; ++i) {
            buttons[i].update(down[i], dt, 0.0f);
            sincePressed[i] = buttons[i].pressed() ? 0.0f : sincePressed[i] + dt;
        }
        aimHeld = a.aim;
        nowMs = uint32_t(double(world.ticks()) * kTickSeconds * 1000.0);
        groundCheck(*ch);
        if (ground.steep) lastSteepMs = std::max<uint32_t>(nowMs, 1);
        if (rt) moveSweep();
        stickWorld = stickW, stickLen = stickL, walkHeld = a.walk;
        moveIn = a.move, ctrlYaw = world.stickYaw();
    }
    // 0x768C50 StateControlState::Update: agent 0 (Lara), then agent 1 (the upper body); --chart-state's entry.
    void chartTick() {
        const float dt = float(kTickSeconds);
        if (!started) {
            playerFloat(0x6DC) = w->player().state().pos.z; // placement: message 0x2A -> 0x700060 Player_ResetHealthFull
            rt->start(*this), up->start(*this), started = true;
        } else {
            rt->tick(*this, dt * 30.0f);
            up->tick(*this, dt * 30.0f);
        }
        // Wine corpus cases that begin in the previous case's state (case.json start.state): put the chart there at the
        // given world tick, as a change would (ChartRuntime::enter), without a transition.
        if (enterState >= 0 && w->ticks() >= enterTick) {
            // Drive mode: a hold state (its chain runs action 420) needs +0xC94; the Wine case began attached (a hold
            // survives the corpus' teleport), so the markup nearest her hands is attached as the state's actions would
            // have [I: harness only, W/chart/wine/README.md "Harness limits"].
            // A state whose chain attaches the jump target in its PreAnim actions (230's class setters, S619's pole air
            // grab) began held as well.
            if (driving && (rt->chainHasAction(enterState, 420) || rt->chainHasAction(enterState, 230))) seedAttach();
            rt->enter(*this, enterState), enterState = -1;
            if (enterElapsed > 0) rt->fastForward(enterElapsed); // the Wine case's state time at its start (t30)
            if (seedHold) { // hold the seeded hang pose over what is left of the attach clip
                const PlayerState& s = w->player().state();
                blend = {true, rt->state(), s.pos, s.pos, s.yaw, s.yaw, std::max(1.0f, rt->remainingFrames()), 0};
                seedHold = false;
            }
        }
    }
    // ---- group B ---- A kind-2 request (an anim-graph node, 0x443720 AnimComponent_SelectGraphNode -> 0x43E250 AnimGraph_SelectNode) that ChartRuntime::resolveRequest
    // cannot resolve has no clip on the chart's clock (docs Runtime "Anim request"). [I] Its end (0x768CF0 Chart_AnimEnded from the anim
    // controller) is then taken from our controller: the one-shot clips it plays from the chart's state on ending in a
    // loop (the controller settles: ledgeb_attach_M -> ledgeb_idle). A resolved node ends on the chart's own clip clock.
    // Shadow mode only: in drive mode the clip playing is the chart's, so there is no controller to bridge from.
    void kind2Bridge() {
        const PlayerState& ps = w->player().state();
        const int st = rt->state();
        if (st != kind2State) kind2State = st, kind2Since = w->ticks();
        if (ps.clip != ctlClip) {
            const State* cs = rt->data().state(st);
            if (started && cs && cs->requestKind == 2 && !rt->resolved() && !ctlClip.empty() && !ctlLoop && ps.loop && ctlClipSince + 1 >= kind2Since)
                rt->animEnded(*this);
            ctlClip = ps.clip, ctlLoop = ps.loop, ctlClipSince = w->ticks();
        }
    }
    // ---- group CD ---- 0x768C50 StateControlState::Update after the chart tick: agent +0x6C criticalSection = player +0x78 regenDelay. Then the chart clip's events over the
    // frames its clock ran this tick (0x716F30 Player_HandleAnimEvent): command 0x13 opens the critical section (+0x78 = 1, agent +0x53C criticalSectionOpen = 1),
    // 0x14 closes it. [I] the anim update runs after the chart tick (the order is not pinned, docs Runtime "Open").
    void clipCommandsRun() {
        rt->field(0x6C) = playerInt(0x78);
        // Commands 0x13 / 0x14 of `clip` with lo < frame <= hi, in frame order.
        auto apply = [&](const std::string& clip, float lo, float hi) {
            const auto ev = clipCommands.find(clip);
            if (ev == clipCommands.end()) return;
            std::vector<std::array<int, 3>> hits;
            for (const auto& e : ev->second.commands)
                if ((e[0] == 0x13 || e[0] == 0x14) && float(e[2]) > lo && float(e[2]) <= hi) hits.push_back(e);
            std::ranges::stable_sort(hits, {}, [](const std::array<int, 3>& e) { return e[2]; });
            for (const auto& e : hits) playerInt(0x78) = e[0] == 0x13, rt->deferFlag7 = e[0] == 0x13;
        };
        const bool fresh = rt->clipStarts() != clipChanges;
        // The clip a change replaced played to its end (its clock ran out this tick, or the transition taken tests
        // AnimationEnded 0xC9 v1): its remaining events run first, as the anim update reaches them; events lie inside
        // the clip, so every one past the playhead counts. wall_jump_attach_air's 0x14 sits on frame 6, its last, while
        // the chart's clock leaves S1291 at 2.5 frames [core: clip clock]; without the 0x14 agent +0x53C stays set and
        // every flag-7 exit of S1294 waits forever (Wine jh_stick_jump_rebound). [I] a change mid-clip runs none.
        if (fresh && !clipName.empty() && !clipLoops) {
            bool ended = clipLen > 0 && clipFrame + timeMult * clipRate >= clipLen;
            const int t = rt->lastTransition();
            if (t >= 0 && size_t(t) < rt->data().transitions.size())
                for (const Cond& c : rt->data().transitions[size_t(t)].conds) ended |= c.id == 0xC9 && c.value == 1 && !c.negate();
            if (ended) apply(clipName, clipFrame, 1e9f);
        }
        clipName.clear();
        if (const Request* p = rt->pattern()) {
            const float len = rt->animLengthFrames();
            // A fresh clip's playhead starts at its start frame, start - blend, which may lie before frame 0 (S48
            // ng_run_start_180: -0.268). Its frame-0 events run on the clip's first update, before the next chart tick
            // [O-Wine: S48 opens its critical section with 0x13 at frame 0 and dwells 12 ticks (T147 !0xCA waits); a
            // playhead still short of 0 would leave 0xCA false and T147 firing at once] [I: as if the lead only weighted
            // the crossfade].
            const float cur = fresh ? std::max(rt->animFrames(), 0.0f) : rt->animFrames();
            const float prev = fresh ? std::min(rt->clipStartFrame(), 0.0f) - 1e-4f : clipFrame;
            if (cur > prev) {
                if (rt->animLoops() && len > 0) {
                    for (float k = std::floor(prev / len); k <= std::floor(cur / len); k += 1)
                        apply(p->clip, std::max(prev - k * len, -1.0f), std::min(cur - k * len, len));
                } else {
                    apply(p->clip, prev, cur);
                }
            }
            clipFrame = cur, clipName = p->clip, clipLen = len, clipLoops = rt->animLoops(), clipRate = p->rate;
        }
        clipChanges = rt->clipStarts();
    }
    // ---- group J ---- Message 0x1C7 = chart event 455, posted by every ground check that finds a floor (0x5DCE20 Instance_GroundCheck with
    // flag 2; the player's message handler 0x76FC30 StateControlState::HandleMessage zeroes agent +0x8C groundFound and passes it to the chart, 0x787CD0 ChartRuntime_PostEvent). Only
    // flight / landing states handle it (S288, S1004, S1292, ...), so on the ground it does nothing. [I] the player call's
    // flag 2 and the check's place in the frame against the chart tick (ours after it).
    // Message 0x1C9 (too-steep ground, the same check) = event 457: 0x76FC30 StateControlState::HandleMessage stamps agent +0x90 (wallSlideRecent) and
    // +0x5F0 wallSlideStamp, and passes it on through 0x787CD0 ChartRuntime_PostEvent like every message [O: decomp]; the air states take it into the wall
    // slide (S288 / S1004 event 457 -> S1015; Wine jh_stick_jump_rebound S294 -> S1033 at 106). [I] its order against 455.
    void postFloor() {
        if (ground.steep) rt->post(*this, 457);
        if (!ground.floor) return;
        rt->field(0x8C) = 0;
        rt->post(*this, 455);
    }
    glm::vec2 traceKeys{0}; // the move keys before the filter (Shadow::tick `keys`), for the inputs column
    void traceRow(const Actions& a) {
        if (rt->state() != lastState || rt->stats.changes != lastChanges) stateTicks = 0;
        else ++stateTicks;
        lastState = rt->state(), lastChanges = rt->stats.changes;
        const PlayerState& s = w->player().state();
        const int r = rt->request();
        const std::string& chartClip = r >= 0 && size_t(r) < ch->requests.size() ? ch->requests[size_t(r)].clip : std::string();
        const bool match = sameClip(chartClip, s.clip);
        (match ? matched : diverged)++;
        if (match != lastMatch || ticks == 0) {
            if (!match) ++divergences;
            if (log) // tick = the frame's index (the input script's tick, tru.exe's frame counter during the frame)
                std::fprintf(stderr, "ou-game: chart tick %llu %s S%d (parent %d, req %d %s, T%d) | ours %s clip %s\n",
                             (unsigned long long)(w->ticks() - 1), match ? "matches" : "DIVERGES", rt->state(), rt->parent(), r, chartClip.c_str(),
                             rt->lastTransition(), std::string(stateName(s.state)).c_str(), s.clip.c_str());
        }
        lastMatch = match;
        if (trace) {
            char row[1024];
            int n = std::snprintf(row, sizeof row, "%llu\t%d\t%d\t%d\t%d\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%x\tt30=%.3f\tvar_anim=%.3f",
                                  (unsigned long long)(w->ticks() - 1), rt->state(), rt->parent(), r, stateTicks, s.pos.x, s.pos.y, s.pos.z, s.vel.x,
                                  s.vel.y, s.vel.z, glm::degrees(s.yaw), inputMask([&] { Actions k = a; k.move = traceKeys; return k; }()), rt->stateTime(), rt->animFrames());
            // The camera the chart read this tick (last tick's), as the Wine corpus' CAMDUMP var_cam38: rows right, down,
            // look (cameraRows), then the position, our frame.
            const CameraState& c = w->camera();
            if (const auto ax = cameraRows(c); ax && n > 0 && size_t(n) < sizeof row) {
                const vec3 pv = w->cameraPivot(); // the orbit's pivot (focus after clearance), last tick's
                n += std::snprintf(row + n, sizeof row - size_t(n), "\tvar_cam38=0:%g,%g,%g,0,%g,%g,%g,0,%g,%g,%g,0,%g,%g,%g,1\tvar_piv=%g,%g,%g",
                                   ax->right.x, ax->right.y, ax->right.z, ax->down.x, ax->down.y, ax->down.z, ax->look.x, ax->look.y,
                                   ax->look.z, c.position.x, c.position.y, c.position.z, pv.x, pv.y, pv.z);
            }
            if (n > 0 && size_t(n) < sizeof row) { // distance state, camera mode, active trigger volumes (uids)
                n += std::snprintf(row + n, sizeof row - size_t(n), "\tvar_camdist=%g\tvar_cammode=%d\tvar_camtrig=", w->cameraDistance(), w->cameraMode());
                const auto& tl = w->cameraTriggerList();
                for (size_t i = 1; i < tl.size() && n > 0 && size_t(n) < sizeof row; ++i)
                    n += std::snprintf(row + n, sizeof row - size_t(n), i > 1 ? ",%d" : "%d", tl[i]);
            }
            if (n > 0 && size_t(n) < sizeof row) { // the anim layer's blend parameters and the grip, as the Wine corpus logs them
                const float c98 = chartAttached && *chartAttached ? chartAttached->param : 0.0f;
                n += std::snprintf(row + n, sizeof row - size_t(n), "\tvar_l8c=%g\tvar_l90=%g\tvar_c98=%g\tvar_f0=%x", animBlend.x, animBlend.y, c98,
                                   unsigned(rt->field(0xF0) & 0x3F));
            }
            trace << row << '\n';
        }
        ++ticks;
    }

    // ---- drive ----
    bool isBoundary(int st) const;
    void restartChart();
    bool driveTick(World& world, Player& player, glm::vec2 move, const Actions& a, float dt);
    void launch(int from);
    void aimAt(const MarkupSlot& target, float frames);
    float turnRateGoal() const;
    float steerRate(float desired);
    bool turning601 = false; // in action 601's control mode (0x6ED910 PlayerTurn_SetMode mode 1)
    float turnRate = 0;      // player +0x240, 1/4096 turn per 30 Hz frame
    float turnPrev = 0;      // action 601's +0x2C: the last wrapped yaw difference
    game::State coarse(Player::DriveStep::Motion motion, const std::string& driveClip) const;
    float hangSide(int m, int seg, glm::vec3 point) const;
    void seedAttach();
    bool seedHold = false; // seedAttach placed her on a hang pose: hold it through the entered state's clip
    float damagedFallStart = std::numeric_limits<float>::quiet_NaN(); // the +0x6DC fallStartZ whose fall already hurt her
    uint64_t driveClipStarts = ~0ull; // the chart's clip starts the drive last applied
    // PlayerDriver
    bool drive(World& world, Player& player, glm::vec2 move, const Actions& a, float dt) override;
    nlohmann::json save() const override;
    void load(const nlohmann::json& j) override;
    void applyLoad(const nlohmann::json& j);
    nlohmann::json pendingLoad;
    bool loadDue = false;
    // State property 1102 (0x44E): the camera mode a state asks for on entry; the last one holds.
    int cameraModeRequest() const override {
        if (!driving || !rt || !ch) return -1;
        if (const int st = rt->state(); st != camReqState) {
            camReqState = st;
            if (const State* sr = ch->player.state(st))
                for (const auto& p : sr->props)
                    if (p.id == 1102) camReq = ch->propInt(p);
        }
        return camReq;
    }
    mutable int camReqState = -2, camReq = -1;
    // the controller keeps her past the chart boundary (isBoundary): World maps its state instead
    int chartState() const override { return driving && rt && !isBoundary(rt->state()) ? rt->state() : -1; }
};

// Traversal chart boundary [I]: states whose request plays a swim / grapple / death / bike / carried-portable clip
// (docs/re/PLAYER_CHART.md "Traversal subgraph": the boundary families) hand Lara to the controller.
bool Shadow::Impl::isBoundary(int st) const {
    // The carrying set (portable_encumbered_*, S1313..S1328) is the chart's own (0x5DD / 0x5DE / 0x5DF); the swim
    // carry clips stay with the swim boundary, the pickup / put-down are World's interaction clips (controller Use).
    static constexpr std::string_view kPrefix[] = {"swim", "grapple", "rope", "death", "die_", "dead", "bike", "moto", "carry"};
    const auto bad = [](std::string_view clip) {
        const std::string c = lower(clip);
        for (const auto p : kPrefix)
            if (c.starts_with(p)) return true;
        return false;
    };
    if (const Request* p = rt->pattern(); p && st == rt->state() && bad(p->clip)) return true;
    const State* s = rt->data().state(st);
    if (!s || s->requestKind == 2 || s->request < 0 || size_t(s->request) >= ch->requests.size()) return false;
    return bad(ch->requests[size_t(s->request)].clip);
}

// --chart-state into a hold state in drive mode: +0xC94 attachedMarkup = the markup nearest her grip, by family: a ledge (type 1),
// cover (12) or beam (14, the hang under it) by the hang hands (lara.drm ledgeb_idle), a horizontal pole (4 / 6) by
// the pole hang's hands (HPole_idleHangPerp), a vertical pole, ladder, perch or pillar (5 / 9 / 13 / 15) by her root;
// within 900 units (the corpus pins her up to 600 over a hang root: its own air grab took the ledge during the hold).
// The move sweep (tru.exe 0x7002D0 Player_MoveSweepRun -> 0x5D7FA0 Player_MoveSweep -> 0x5D7A80 MoveSweep_PickRecord) on our collision (Jolt-backed CollisionMesh casts, no
// new physics): run while collision mask bits 0xA00 are set (property 566). 0x7002D0 Player_MoveSweepRun sizes the down probe by the
// enabled records (+0x630 regenClock, count +0x62C sweepRecordCount): depth 10 x the largest drop +4; its top over her feet is a level global's
// s16 (*(0xE7F094 g_PlayerInstance) +0x50 +0x254) [U], ours Lara data +0x610 carrierInstance (the probe's highest height, 331.86) [I]. 0x5D7FA0 Player_MoveSweep: +0x2C5
// = the jump-candidate query (0x710380 Player_QueryJumpCandidates, ours jumpCandidates) found one; the ground under her (cast down from the top);
// probe directions (data s16 +0x600 groundNormalAlt = 1 -> step pi; +0x628 health bit 0x4000 adds the stick probe first: from heading - pi,
// the control yaw (0x6EBA90 PlayerInput_GetControlYaw) when it lies within (heading - pi, heading), else her heading); per direction: the
// forward casts at data s16 +0x620 forwardCastHeights = 2 heights (local_21c = +0x610 over her instance z, local_204 = +0x60C probeLowHeight over
// instance +0x90 matrix +0x78 [O: decomp 0x5D7FA0], skeleton segment 1 = ours World::boneWorld(1) [O-runtime: Wine
// cc_dice_up_hold t100, 0x76F630 PSCCF_VerticalClearance's +0x70 = ours boneWorld(1) within 3 units; boneWorld(0), her root, is 129 lower]) to
// +0x5F0 groundNormal = 252.85 ahead (a wall moves the probe point to the hit + 63.21 (+0x618 carrierSegment) along the direction); the down cast
// there; a drop below her by more than +0x5FC dropThreshold = 64 casts back at that height toward her (+0x5F8 backCastShort = 16 short) for the
// edge face, a step above her casts from her at the step height for the riser; then 0x5D7A80 MoveSweep_PickRecord picks a record; the
// direction whose point lies most ahead of her (local_330: [I] the horizontal unit direction to the point . her
// facing, > 0) keeps its record in +0x31C adrenalineModeScale (+0x320 sweepFresh = 1). Not ported [I]: surface material flags (0x5D3AF0 Collision_GetHitSurfaceFlags bits 0x44 /
// 0x20 -> 0x2000 / 0x1000: none ours), the climb records' ledge-top fields (+0x330..+0x35C) and 0x710380 Player_QueryJumpCandidates (+0x2C5 sweepCand),
// the carried-object branch (+0x8DC waterVolume), cast mask 0x442C11E3 | 0x100000 (ours kSolidMask).
void Shadow::Impl::moveSweep() {
    // +0x320: 0x7002D0 Player_MoveSweepRun clears it when mask bits 0xA00 are clear (+0x2C1 collisionMask200 / +0x2C0 collisionMask800 = bits 0x200 / 0x800, no sweep).
    if (!(collisionMask & 0xA00)) { sweepFreshNow = false; return; }
    sweepFreshNow = std::nullopt;
    if (!ch) return;
    const Charts& c = *ch;
    const auto base = c.pointer(c.dataOffset + 0x630);
    const int n = c.data<int32_t>(0x62C);
    if (!base || n <= 0 || size_t(*base) + size_t(n) * 0x84 > c.bytes.size()) return;
    const auto rec = [&](int i) { return c.bytes.data() + *base + size_t(i) * 0x84; };
    const auto f = [](const uint8_t* r, int off) { float v; std::memcpy(&v, r + off, 4); return v; };
    float maxDrop = 0, maxLedge = 0; // the caller's sweep block (0x5D93F3 (in Player_MoveSweep) caller): +0x24 = the largest enabled +0x1C
    for (int i = 0; i < n; ++i)
        if (rec(i)[0]) maxDrop = std::max(maxDrop, f(rec(i), 4)), maxLedge = std::max(maxLedge, f(rec(i), 0x1C));
    const auto cand = jumpCandidates();
    sweepCand = cand && (cand->a || cand->b);
    const PlayerState& s = w->player().state();
    const auto& col = w->collision();
    const glm::vec3 p = s.pos;
    const float z = p.z, top = z + c.data<float>(0x610), bottom = z - maxDrop * 10.0f;
    // Every cast here is 0x493330 COLLIDE_RayQuery with local_2b0 = 0x2C19E7, the player ray flags (the mode-6 caller sets
    // 0xE7F14D g_PlayerRayFlagsActive = 1 around the call) [O]: player rays skip the groups flagged kSkipPlayerRays (l2_puzzleroom: the
    // wall behind ledge 476 that Wine's ph476_enter walks past).
    const auto cast = [&](glm::vec3 a, glm::vec3 b) -> std::optional<collision::Hit> {
        const glm::vec3 d = b - a;
        const float len = glm::length(d);
        if (len < 1e-4f) return std::nullopt;
        return col.playerRay(a, d / len, len, true); // [I] object front faces, as rayHit
    };
    float groundZ = z; // local_2c8
    if (const auto g = cast({p.x, p.y, top}, {p.x, p.y, bottom})) groundZ = g->point.z;
    const glm::vec2 fwd(std::cos(s.yaw), std::sin(s.yaw));
    // the directions (0x5D7FA0 Player_MoveSweep's loop, count 1: i from -1 with the stick flag, step pi)
    std::vector<float> dirs;
    {
        const float step = 3.14159265f, h = s.yaw;
        const bool stickFlag = c.data<uint16_t>(0x628) & 0x4000;
        bool overridden = false;
        for (int i = stickFlag ? -1 : 0; i < std::max<int>(1, c.data<int16_t>(0x600)); ++i) {
            float a = float(i) * step + h;
            if (stickFlag && !overridden) {
                float d = (ctrlYaw - a) / 6.2831855f;
                d = (d - std::floor(d)) * 6.2831855f;
                if (d == 0.0f) ++i, a += step;
                else if (step <= d) a += step;
                else overridden = true, a = ctrlYaw;
            }
            dirs.push_back(a);
        }
    }
    const float ahead = c.data<float>(0x5F0), lip = c.data<float>(0x5FC), back = c.data<float>(0x5F8);
    const float wallIn = c.data<float>(0x618);
    int best = -1;
    float bestScore = 0;
    for (const float a : dirs) {
        const glm::vec2 dir(std::cos(a), std::sin(a));
        glm::vec3 probe(glm::vec2(p) + dir * ahead, z);
        std::optional<glm::vec3> wall; // local_1d0: the forward casts' hit (argument 4), else none
        glm::vec3 wallNrm(0);          // local_200: that hit's normal (argument 7), else the zero vector
        const int heights = c.data<int16_t>(0x620);
        const auto root = w->boneWorld(1);
        const float hTop = z + c.data<float>(0x610), hLow = (root ? root->z : z) + c.data<float>(0x60C);
        for (int k = 0; k < heights && !wall; ++k) {
            const float hz = heights < 2 ? hLow : hTop + float(k) * (hLow - hTop) / float(heights - 1);
            if (const auto hit = cast({p.x, p.y, hz}, {probe.x, probe.y, hz})) {
                wall = hit->point, wallNrm = hit->normal;
                probe = glm::vec3(glm::vec2(hit->point) + dir * wallIn, z);
            }
        }
        glm::vec3 pt(probe.x, probe.y, top), nrm(0, 0, 1);
        bool dynamic = false;
        const auto down = cast({probe.x, probe.y, top}, {probe.x, probe.y, bottom});
        if (down) pt = down->point, nrm = down->normal, dynamic = down->dynamic >= 0;
        // ---- group A: 0x5D7A80 MoveSweep_PickRecord's 8th argument (local_2a0, 100000 = 0x47C35000 by default) [O: decomp 0x5D7FA0 Player_MoveSweep] ----
        // after a wall (local_329) and a down hit (local_260), the ledge-top re-cast: from the down hit moved by the
        // wall normal x local_40 (= -1) x data +0x614 ledgeTopRecastOffset, at its height + 0x618, down to its height - the caller's +0x24;
        // a hit gives (start - hit z) - 0x618 = the down hit's z - the re-cast hit's z.
        float ledgeDepth = 100000.0f;
        if (wall && down) {
            const glm::vec2 xy = glm::vec2(pt) - glm::vec2(wallNrm) * c.data<float>(0x614);
            if (const auto h = cast({xy.x, xy.y, pt.z + wallIn}, {xy.x, xy.y, pt.z - maxLedge})) ledgeDepth = pt.z - h->point.z;
        }
        // ---- end group A ----
        std::optional<glm::vec3> face; // local_160 (argument 5 without a candidate)
        if (pt.z <= z + lip + 1.0f) {
            if (pt.z < z - lip) { // the drop: back toward her at the lip height for the edge face
                const glm::vec3 from(probe.x, probe.y, z - lip);
                const glm::vec3 to(glm::vec2(p) + dir * back, std::min(z - lip, groundZ - lip));
                if (const auto e = cast(from, to)) face = e->point, pt = glm::vec3(e->point.x, e->point.y, pt.z);
                else pt = to;
            }
        } else if (const auto r = cast({p.x, p.y, pt.z - lip}, {probe.x, probe.y, pt.z - lip})) { // a step: its riser
            face = r->point;
            pt = glm::vec3(r->point.x, r->point.y, pt.z);
            nrm = r->normal, dynamic = r->dynamic >= 0;
        }
        std::optional<glm::vec3> p5 = face;
        if (sweepCand) p5 = cand->a ? cand->a.point : cand->b.point; // +0x3B0
        const uint16_t flags = dynamic ? 0x8000 : 0; // [I] an instance hit as object type 2
        // 0x5D7A80 MoveSweep_PickRecord: the points' distances from her (a missing one is the zero vector, tru.exe's local_e0)
        const float drop = pt.z - z;
        const float slope = glm::degrees(std::acos(std::clamp(nrm.z, -1.0f, 1.0f)));
        const float d4 = glm::length(glm::vec2(wall.value_or(glm::vec3(0)) - p));
        const float d5 = glm::length(glm::vec2(p5.value_or(glm::vec3(0)) - p));
        const float wz = wall.value_or(glm::vec3(0)).z - z;
        // ---- group A: 0x5D7A80 MoveSweep_PickRecord's 7th argument (call 0x5D93F3 (in Player_MoveSweep) pushes eight; ChartJ agreed) and its zero-vector gates ----
        // arg 7 = &local_200, the forward cast's wall normal: 0x49F530 Vector_AngleBetween takes its angle (degrees) against her instance's
        // segment-0 matrix row +0x10 when the normal is not the zero vector (0x49AFA0 Vec3_IsZero), else 0. That row is minus her
        // facing [O: decomp 0x5D7FA0 Player_MoveSweep]: a probe at tru angle a runs along (sin a, -cos a) (local_130 / fStack_12c), the
        // stick override writes (-sin c, cos c) into local_180 for the control yaw c, and the "most ahead" score
        // multiplies local_180 by local_40 = -1. So a wall met head on (normal back toward her) reads 0 deg, and record
        // 5 (class 11, wall within 158, cap 20) is a wall straight ahead (Wine: cc_block939_run reaches S987).
        // Record +0x14 caps that angle; +0x18 reads acos(normal z) (0x431CA0 Math_Acos(arg7 +8)), the wall's own slope [O].
        // Each record test first checks its vector with 0x49AFA0 Vec3_IsZero [O: asm, ecx before every call]: +0x20 / +0x1C the
        // wall point (arg 4), +0x24 arg 5, +0x14 the normal, +0xC / +0x18 / +0x10 / +4 / +8 the point (arg 3, never
        // the zero vector here); without a wall +0xC / +0x18 are skipped and a +0x10 record fails.
        const glm::vec3 faceAxis(-std::cos(s.yaw), -std::sin(s.yaw), 0.0f); // row +0x10 = -facing
        const bool hasNrm = glm::dot(wallNrm, wallNrm) > 1e-8f;
        const float wallAngle = hasNrm ? glm::degrees(std::acos(std::clamp(glm::dot(faceAxis, glm::normalize(wallNrm)), -1.0f, 1.0f))) : 0.0f;
        const float wallSlope = glm::degrees(std::acos(std::clamp(wallNrm.z, -1.0f, 1.0f)));
        const bool hasP5 = p5 && glm::dot(*p5, *p5) > 1e-8f;
        // ---- end group A ----
        int pick = -1;
        for (int i = 0; i < n; ++i) {
            const uint8_t* r = rec(i);
            if (!r[0]) continue;
            uint16_t need;
            std::memcpy(&need, r + 0x30, 2);
            need = uint16_t((need & 0xFFFB) * 0x1000);
            if ((need & flags) != need) continue;
            if (f(r, 0x20) > 0 && !(wall && d4 <= f(r, 0x20))) continue;
            if (f(r, 0x24) > 0 && !(hasP5 && d5 <= f(r, 0x24))) continue;
            if (f(r, 0x14) > 0 && !(hasNrm && wallAngle <= f(r, 0x14))) continue;
            if (wall) {
                if (!(f(r, 0xC) <= 0 || (drop > 0 && f(r, 0xC) < drop))) continue;
                if (f(r, 0x18) > 0 && wz <= drop && !(drop > 0 && f(r, 0x18) <= wallSlope)) continue;
                if (!(f(r, 0x10) <= 0 || (wz < drop && drop > 0 && drop <= f(r, 0x10)))) continue;
            } else if (f(r, 0x10) > 0) continue;
            if (f(r, 0x1C) > 0 && !(wall && f(r, 0x1C) < ledgeDepth)) continue;
            if (f(r, 4) > 0 && !(drop < -f(r, 4))) continue;
            if (f(r, 8) > 0 && !(f(r, 8) <= slope)) continue;
            if (r[0x2E]) { // the side of the surface normal the point lies on, less its part along her up axis
                const glm::vec3 v(pt.x - p.x, pt.y - p.y, 0.0f);
                if ((r[0x2E] == 1) != (glm::dot(v, nrm) < 0)) continue;
            }
            if (pick < 0) {
                pick = i;
                continue;
            }
            const uint8_t* q = rec(pick);
            int16_t pr, pq;
            std::memcpy(&pr, r + 0x34, 2), std::memcpy(&pq, q + 0x34, 2);
            if (pq < pr) pick = i;
            else if (pr == pq) { // ties: the larger +0x0C, then +0x1C, then +0x04, then (equal +0x04) +0x08
                if (f(r, 0xC) > f(q, 0xC)) pick = i;
                else if (f(r, 0x1C) > f(q, 0x1C)) pick = i;
                else if (f(r, 4) > f(q, 4)) pick = i;
                else if (f(q, 4) == f(r, 4) && f(q, 8) < f(r, 8)) pick = i;
            }
        }
        const glm::vec2 to(pt - p);
        const float score = glm::length(to) > 1e-4f ? glm::dot(glm::normalize(to), fwd) : 0.0f;
        if (pick >= 0 && score > bestScore) best = pick, bestScore = score;
    }
    sweepFreshNow = best >= 0; // 0x5D7FA0 Player_MoveSweep: a stored record sets +0x320 sweepFresh = 1, none leaves it 0 (LAB_005d988e)
    if (best >= 0) sweepRecord = best;
}

// The corpus spawns her in the held pose (case start.ours), so she stays put unless the grip is a ledge hang more than
// 60 units off: then she goes to its hang pose (attachPose).
void Shadow::Impl::seedAttach() {
    if (enterPose && pm) { // the Wine case's start: the hold it began in is the markup nearest her hands there
        PlayerState ps = w->player().state();
        ps.pos = glm::vec3(*enterPose), ps.yaw = glm::radians(enterPose->w), ps.vel = glm::vec3(0);
        pm->restore(ps);
        placements = pm->placements(); // ours, not a placement that restarts the chart
    }
    const PlayerState& s = w->player().state();
    const float c = std::cos(s.yaw + 1.5707964f), sn = std::sin(s.yaw + 1.5707964f);
    const auto at = [&](const glm::vec3& h) { return s.pos + glm::vec3(c * h.x - sn * h.y, sn * h.x + c * h.y, h.z); };
    const glm::vec3 hangHands = at(w->anims().hangHandOffset), poleHands = at(w->anims().poleHandOffset);
    const auto& col = w->collision();
    float best = 900;
    MarkupSlot pick;
    bool hangGrip = false;
    // A free-climb state (S570's chain) holds a hold (16..20, live with 3 points): the one the case's own air grab took
    // (the chart's attached hold, else its jump target +0xA64 jumpTargetMarkup, else the last hold a search found unattached: Wine
    // cc_dice_* fall onto hold 898's point 0, which profile 45 meets), which 0x707C60 FreeClimb_RootFromHold grips with her root 158.025 under
    // its point 0 [I: ChartCD's reading]; without one, the hold whose point 0 lies nearest that grip.
    bool freeClimb = false;
    for (const auto* st = ch->player.state(enterState); st; st = st->parent >= 0 ? ch->player.state(st->parent) : nullptr)
        if (st == ch->player.state(570)) { freeClimb = true; break; }
    const auto isHold = [&](const MarkupSlot& h) {
        if (!h || size_t(h.markup) >= col.markup.size()) return false;
        const auto& mk = col.markup[size_t(h.markup)];
        return mk.type >= 16 && mk.type <= 20 && mk.points.size() == 3;
    };
    if (freeClimb) {
        // A start pose already hung from a hold (her root 158.025 under its point 0, within 5 units) names it: the Wine
        // take began after the grab had moved on (cc_dice_up_hold: S571 1.7 off hold 894's, while the spawn grab took
        // 898) [I: harness only]
        for (size_t m = 0; m < col.markup.size() && !pick; ++m)
            if (isHold(slot(int(m), 0, 0)) && glm::length(col.markup[m].points[0] - (s.pos + glm::vec3(0, 0, 158.025f))) < 5.0f)
                pick = slot(int(m), 0, 0), best = 0;
        // The spawn hold's falling grab: tru.exe runs profile 45 once, on the hold's first frame, from the spawn pose
        // (Wine cc_dice_right: one 0x70F300 JumpQuery_TestArcMarkup arc from spawn.ours' hang height, 6.78 frames down at -0.01; it takes hold
        // 898) [O-runtime]; ours runs that search from Shadow::grabAt's pose, then she goes back to the case start
        // [I: harness only]
        if (!pick && grabPose && pm)
            if (const auto prof = decodeProfile(*ch, 45)) {
                const PlayerState was = w->player().state();
                PlayerState ps = was;
                ps.pos = glm::vec3(*grabPose), ps.yaw = glm::radians(grabPose->w), ps.vel = glm::vec3(0);
                pm->restore(ps);
                const std::optional<Aim> g = markupSearch(*prof);
                pm->restore(was);
                placements = pm->placements();
                if (g && isHold(g->target)) pick = slot(g->target.markup, 0, 0), best = 0;
            }
        if (!pick) {
            if (chartAttached && isHold(*chartAttached)) pick = slot(chartAttached->markup, 0, 0), best = 0;
            else if (const MarkupSlot t = jumpTarget(); isHold(t)) pick = slot(t.markup, 0, 0), best = 0;
            else if (isHold(grabbedHold)) pick = slot(grabbedHold.markup, 0, 0), best = 0;
        }
    }
    const bool chosen = bool(pick);
    for (size_t m = 0; freeClimb && !chosen && m < col.markup.size(); ++m) {
        const auto& mk = col.markup[m];
        if (mk.type < 16 || mk.type > 20 || mk.points.size() != 3) continue;
        const float d = glm::length(mk.points[0] - (s.pos + glm::vec3(0, 0, 158.025f)));
        if (d < best) best = d, pick = slot(int(m), 0, 0);
    }
    for (size_t m = 0; !freeClimb && m < col.markup.size(); ++m) {
        const uint8_t type = col.markup[m].type;
        const bool hang = type == 1 || type == 12, pole = type == 4 || type == 6;
        // a beam (14) is held overhead: her hands straight above the root at the hang height (Wine l3_chapel ch_hang_*:
        // the S447 root lies under the beam line), where the ledge probe's forward reach found a ledge 137 higher
        // A pillar (15) is gripped at her hands, Lara data +0x7F6 handHeight (316) over the root bone: the height 0x753D30 Ledge_PillarLookahead's
        // lookahead casts from. Wine t1194: the case's root 338 under the top, and S1198 -> S1201 -> S1207 (lookahead
        // 642 = grab point over the top, less +0x98 22) on the first frames, so +0xCA8 pushDetachHeading0 sits at the top, not at the root.
        const glm::vec3 probe = hang ? hangHands : pole ? poleHands : type == 14 ? s.pos + glm::vec3(0, 0, hangHands.z - s.pos.z)
                              : type == 15 ? s.pos + glm::vec3(0, 0, float(ch->data<int16_t>(0x7F6))) : s.pos;
        const auto& p = col.markup[m].points;
        for (size_t i = 0; i + 1 < p.size(); ++i) {
            const glm::vec3 ab = p[i + 1] - p[i];
            const float l2 = glm::dot(ab, ab);
            // A seed at a segment end grips 0.0001 inside it, as tru.exe's catch does (Wine ch_beam_walk: +0xC98 gripParam 0.0001 at
            // loop 1009's corner on every tick; at 0.0 the wall-under-hang ray grazed face 8762's edge and braced her) [O-runtime].
            const float t = l2 > 0 ? std::clamp(glm::dot(probe - p[i], ab) / l2, 0.0001f, 0.9999f) : 0.0f;
            const float d = glm::length(probe - (p[i] + ab * t));
            const float hl = glm::length(glm::vec2(ab)), along = t * (hl > 1e-3f ? hl : glm::length(ab)); // slot()'s measure
            if (d < best) best = d, pick = slot(int(m), int(i), along), hangGrip = type == 1;
        }
    }
    if (!pick) return;
    // the hold is gripped as 0x752870 PlayerAttach_HoldGripSetter grips it (the higher of points 1 / 2, the root offset +0xCE0 grabOffset / +0xCE8 landImpulseDuration that keeps
    // her root 158.025 under point 0 through the pin) [O: Ledge.cpp holdGrip]
    if (freeClimb) holdGrip(*this, pick, false), seededOffset = pick.markup;
    chartAttached = pick, attachedBefore = pick.markup;
    // the pin (0x6FDC90 PlayerAttach_PinRootToGrip: root = grip point - her rotation x +0xCE0) keeps the root under a pillar grip [I: the seed
    // has no attach action to write +0xCE0; the offset is the root's own, so it stays where the case began]
    if (col.markup[size_t(pick.markup)].type == 15)
        playerFloat(0xCE0) = 0, playerFloat(0xCE4) = 0, playerFloat(0xCE8) = pick.point.z - s.pos.z, seededOffset = pick.markup;
    {
        const auto& mk = col.markup[size_t(pick.markup)];
        std::fprintf(stderr, "ou-game: chart seed attach markup %d id %u type %d param %.3f best %.1f p0 %.1f %.1f %.1f p1 %.1f %.1f %.1f\n",
                     pick.markup, unsigned(mk.id), int(mk.type), pick.param, best, mk.points[0].x, mk.points[0].y, mk.points[0].z,
                     mk.points.back().x, mk.points.back().y, mk.points.back().z);
    }
    // A seeded ledge hang starts on its hang pose and holds it through the attach clip, as 0x741130 AnimTarget_SetAlignmentTarget's alignment target
    // (+0x1260 alignTarget) warps the S533 / S535 clip onto it (Wine ch_hang_*: the root stays at the pose while S533 plays; ours
    // drifted 59 out and 139 up by the clip's root motion, which flipped the camera clamp's side at tick 60) [O-runtime].
    // Only for a state that hangs from the ledge (its request's clip: ledgeb_ / ledgeu_ / trans_pose, the catch S533 /
    // S535 and the hang family): a hurdle attach (S480 hurdle_ground_attach_mid_100, ch_beam_across_*) keeps her where the
    // case starts (ChartB: moving her 210 to ledge 1009's hang pose lost the beam jump at t120).
    const auto hangsFromLedge = [&] {
        const auto* st = ch->player.state(enterState);
        if (!st) return false;
        const int r = st->request;
        if (r < 0 || size_t(r) >= ch->requests.size()) return rt->chainHasAction(enterState, 420);
        const std::string c = lower(ch->requests[size_t(r)].clip);
        return c.starts_with("ledgeb_") || c.starts_with("ledgeu_") || c.starts_with("trans_pose");
    };
    if (pm && hangGrip && hangsFromLedge()) {
        const auto& p = col.markup[size_t(pick.markup)].points;
        const int seg = std::clamp(int(pick.param), 0, int(p.size()) - 2);
        const float t = (pick.param - float(seg)) * glm::length(glm::vec2(p[size_t(seg) + 1] - p[size_t(seg)]));
        const auto [root, yaw] = pm->hangPose(pick.markup, seg, t, hangSide(pick.markup, seg, pick.point));
        PlayerState ps = s;
        ps.pos = root, ps.yaw = yaw, ps.vel = glm::vec3(0);
        pm->restore(ps);
        placements = pm->placements(); // ours, not a placement that restarts the chart
        seedHold = true;
    }
}

// The chart (re)starts with her where she is (0x787E00 ChartAgent_Start from the root, which settles in the idle by itself).
void Shadow::Impl::restartChart() {
    started = false, parked = false, launched = false;
    blend = {}, hurdleAlign = {}, holdTurn = {};
    chartAttached = MarkupSlot{}, chartTarget = {}, targetPoint = glm::vec3(0), align = {}, handedTarget = -1;
    collisionMask = 0x48;
}


// The side of markup m's segment `seg` she hangs on: the one her root is on (attachPose: root = point - the hands'
// offset, facing the markup) [I: tru.exe takes the markup normal +0xCC0 markupNormal].
float Shadow::Impl::hangSide(int m, int seg, glm::vec3 point) const {
    const auto& p = w->collision().markup[size_t(m)].points;
    const int s = std::clamp(seg, 0, int(p.size()) - 2);
    const glm::vec2 d = glm::vec2(p[size_t(s) + 1] - p[size_t(s)]);
    const glm::vec2 n = glm::length(d) > 0 ? glm::vec2(-d.y, d.x) / glm::length(d) : glm::vec2(0);
    return glm::dot(n, glm::vec2(w->player().state().pos - point)) >= 0 ? 1.0f : -1.0f;
}

// 0x75B330 PlayerChart_GetTurnRateCap: the turn rate's goal, in 1/4096 turn per 30 Hz frame: the tuning default (short *0xFAD764 g_PlayerTuningData + 0x234 targetHeading, Lara's
// object data = the chart's player data block), prop 605 instead when the state chain has it; prop 601 when 0 < it < that
// [O: decomp].
float Shadow::Impl::turnRateGoal() const {
    float base = float(rt->charts().data<int16_t>(0x234));
    if (const auto p605 = rt->propFloat(605)) base = *p605;
    const float p601 = rt->propFloat(601).value_or(0.0f);
    return p601 > 0 && p601 < base ? p601 : base;
}

// Action 601's turn (PSCAF_GroundTurnToStick) as rad/s for Player::drive. Entry: control mode 1 (0x6ED910 PlayerTurn_SetMode clears the
// rate +0x240), then +0x240 = 0x75B330 PlayerChart_GetTurnRateCap (the sibling updates 0x76B6A0 PSCAF_TurnAwayFromStick_Update / 0x76B640 (PSCAF_TurnAwayFromStick_Enter_guess+0x30) show the pattern [I: 0x75B430 PSCAF_GroundTurnToStick_Enter itself
// not in the export]). Update 0x76A860 PlayerTurn_StepTowardGoal against the stick's world yaw: with prop 643 (0x283) > 0, +0x240 eases toward
// the goal by (1 - p643) per update while the turn keeps its sign (player +0x2C lastTurnDiff, the last wrapped difference), else
// resets to 1.0 [O]. Mode 1's turn (0x6ED710 Player_TurnTowardControlYaw, every tick the stick is off rest): a zero +0x240 turnRate takes the tuning
// default; her yaw approaches the control yaw by +0x240 x timeMult / 4096 turns (0x4A0190 Math_ApproachAngle) [O].
float Shadow::Impl::steerRate(float desired) {
    if (!turning601) turning601 = true, turnRate = turnRateGoal(), turnPrev = 0;
    const float diff = std::remainder(desired - w->player().state().yaw, 6.2831855f);
    if (const float p643 = rt->propFloat(643).value_or(0.0f); p643 > 0)
        turnRate = diff * turnPrev >= 0 ? (1.0f - p643) * turnRateGoal() + turnRate * p643 : 1.0f;
    turnPrev = diff;
    const float r = turnRate == 0 ? float(rt->charts().data<int16_t>(0x234)) : turnRate;
    return r / 4096.0f * 6.2831855f * 30.0f;
}

// driveClip: the clip the chart requests this tick (empty: an unresolved node, the playing clip runs on), so the
// family is known on the tick the chart enters it, not a tick later (self-test ch20's slide began on its first tick).
game::State Shadow::Impl::coarse(Player::DriveStep::Motion motion, const std::string& driveClip) const {
    using M = Player::DriveStep::Motion;
    using GS = game::State;
    const std::string clip = lower(driveClip.empty() ? w->player().state().clip : driveClip);
    const auto has = [&](std::string_view s) { return clip.find(s) != std::string::npos; };
    // The traversal families by the clip set the chart plays (lara.drm prefixes bbeam_, hpole_, ladder_, perch_,
    // pillar_, DICE_, wall_hug), so World's subsystems (camera, interactions) see the family [I: mapping].
    if (clip.starts_with("bbeam")) return GS::Beam;
    if (clip.starts_with("hpole")) return motion == M::Air ? GS::HangJump : GS::PoleHang;
    if (clip.starts_with("ladder")) return GS::Ladder;
    if (clip.starts_with("perch")) return GS::Perch;
    if (clip.starts_with("pillar")) return GS::Pillar;
    if (has("slide_stumble_off")) return GS::Land; // S821, the slide's run-out onto standable floor (legacy Land)
    if (clip.starts_with("slope") && motion != M::Air) return GS::Slide; // slope_landfront / _transitionto / _slidefront (S801..S812); off its end she falls
    if (clip.starts_with("dice")) return GS::Climb;
    // the chimney wall jump (S1291 wall_jump_attach_air, S1294 wall_jump_idle, the jump back off the wall) as the
    // legacy controller's State::WallJump (WallJump.cpp); its detach (S1296 wall_jump_detach_fall) falls through to the
    // air states [I: mapping]
    if (clip.starts_with("wall_jump") && !has("detach")) return GS::WallJump;
    if (has("drop_to_ledgeb")) return GS::DropToHang;
    if (motion == M::Air) return clip.starts_with("ledgeb_jump") ? GS::HangJump : launched ? GS::Jump : GS::Fall;
    if (motion == M::Hang || motion == M::Blend) {
        if (has("climb")) return GS::ClimbUp;
        // S542: the run off the edge into the hang (T122 from S11, node 21) [I: mapping]
        if (rt && rt->state() == 542) return GS::DropToHang;
        // held on a pole (markup type 4, the horizontal poles' type) whatever the clip: the attach's lead-in plays
        // node 44's trans_pose_U before Hpole_perp_attach_U
        if (chartAttached && *chartAttached && size_t(chartAttached->markup) < w->collision().markup.size() &&
            w->collision().markup[size_t(chartAttached->markup)].type == 4)
            return GS::PoleHang;
        const int st = rt ? rt->state() : -1; // the shimmy states (the grip moves: S459, S432, S441)
        return has("shimmy") || st == 459 || st == 432 || st == 441 ? GS::Shimmy : GS::Hang;
    }
    if (clip.find("land") != std::string::npos) return GS::Land;
    if (clip.find("crouch") != std::string::npos) return GS::Crouch;
    if (clip.find("roll") != std::string::npos) return GS::Roll;
    // a take-off on the ground (ng_running_jump_forwards_lft, ng_standing_jump...) before run / walk: the running jump's
    // clip names hold "run" too
    if (clip.find("jump") != std::string::npos) return GS::JumpPrep;
    if (has("running_stop") || has("walk_stop")) return GS::Stop; // S57 ng_running_stop (legacy State::Stop)
    if (clip.find("walk") != std::string::npos) return GS::Walk;
    if (clip.find("run") != std::string::npos || clip.find("sprint") != std::string::npos) return GS::Run;
    if (clip.find("turn") != std::string::npos) return GS::Turn;
    return GS::Idle;
}

// 0x73EDC0 Player_ReaimJumpToTarget's solve [O: it re-aims the flight at the target with the time left, 0x752410 PlayerChart_AirborneUpdate]: the velocity that brings her
// root onto the target's hang root after `frames` 30 Hz frames under gravity. The hang root: attachPose of the target
// point on the side she flies from [I: tru.exe aims the query's arc start for the target type, 0x771830 JumpQuery_BuildArc].
void Shadow::Impl::aimAt(const MarkupSlot& target, float frames) {
    if (!target || frames <= 0.5f) return;
    const auto& col = w->collision();
    if (size_t(target.markup) >= col.markup.size() || col.markup[size_t(target.markup)].points.size() < 2) return;
    const int seg = std::clamp(int(target.param), 0, int(col.markup[size_t(target.markup)].points.size()) - 2);
    const auto& p = col.markup[size_t(target.markup)].points;
    const float t = (target.param - float(seg)) * glm::length(glm::vec2(p[size_t(seg) + 1] - p[size_t(seg)]));
    const glm::vec3 root = pm->hangPose(target.markup, seg, t, hangSide(target.markup, seg, target.point)).first;
    const float T = frames / 30.0f, g = pm->tuning().gravity;
    glm::vec3 v = (root - w->player().state().pos) / T;
    v.z += 0.5f * g * T;
    pm->setVelocity(v);
}

// The flight's launch, on the change into a state whose chain runs action 510 from one that did not (stateEntered)
// [I: tru.exe's launch call (0x7726D0 Player_LaunchFromJumpQuery -> 0x76FFC0 JumpQuery_ComputeVelocity, the state's jump query prop 541) is not found among the chart's
// actions; Wine shows the take-off velocity on the flight state's first row]. The take-off states (action 504) launch
// by their query: S248 standing q2 (straight up), S245 / S247 with the stick q43, S249 / S280 / S281 running q26 / q1
// (Tuning's launch speeds, measured under Wine); with a jump target the flight is aimed at it over its hit frame
// (player +0x77C jumpTimeLeft). The hang take-offs launch as the controller's free leaps (Tuning::hangLeap*, Wine ledge 973):
// ledgeb_jump_back out from the wall, ledgeb_jump_right(_from_antic) to her right (mirrored: left), ledgeb_jump_up up.
// Anything else (walking off an edge) keeps her velocity.
void Shadow::Impl::launch(int from) {
    const Tuning& t = pm->tuning();
    const PlayerState& s = w->player().state();
    const glm::vec3 f(std::cos(s.yaw), std::sin(s.yaw), 0);
    launched = true;
    if (from >= 0 && rt->chainHasAction(from, 504)) {
        glm::vec3 v(0, 0, t.jumpVz);
        switch (from) {
        case 245: case 247:
            if (stickLen > 0.1f) pm->setYaw(std::atan2(stickWorld.y, stickWorld.x));
            v = glm::vec3(std::cos(w->player().state().yaw), std::sin(w->player().state().yaw), 0) * t.standJumpSpeed + glm::vec3(0, 0, t.standMoveJumpVz);
            break;
        case 249: case 280: case 281: v = f * t.runJumpSpeed + glm::vec3(0, 0, t.runJumpVz); break;
        default: break;
        }
        pm->setFlight(v);
        if (const MarkupSlot tg = chartJumpTarget(*this); tg && chartTarget.target) aimAt(tg, chartTarget.frames);
        return;
    }
    const std::string clip = lower(s.clip);
    const MarkupSlot at = chartAttached ? *chartAttached : MarkupSlot{};
    glm::vec2 out = -glm::vec2(f);
    if (at) {
        out = glm::length(glm::vec2(s.pos - at.point)) > 1 ? glm::normalize(glm::vec2(s.pos - at.point)) : out;
        // The take-off clip's root motion (the turn, the step aside) has moved her by the launch: the leap goes out along the ledge's own
        // normal toward her, as at the hang (Wine hang_jump_right: -2123.9, 0.0 along the ledge, not turned with her root)
        if (const auto sg = markupSegment(at.markup, int(std::floor(at.param))); sg && at.flags & 0x40000000u) {
            const glm::vec2 d(sg->second - sg->first);
            if (glm::length(d) > 1e-3f) {
                glm::vec2 n = glm::normalize(glm::vec2(-d.y, d.x));
                if (glm::dot(n, glm::vec2(s.pos - at.point)) < 0) n = -n;
                out = n;
            }
        }
    }
    if (clip == "ledgeb_jump_back") {
        pm->setFlight(glm::vec3(out * t.hangLeapBack, t.hangLeapVz));
    } else if (clip.starts_with("ledgeb_jump_right")) {
        const glm::vec2 face = -out, right(face.y, -face.x);
        pm->setFlight(glm::vec3(right * (s.mirror ? -1.0f : 1.0f) * t.hangLeapSide, t.hangLeapVz));
    } else if (clip == "ledgeb_jump_up") {
        pm->setFlight(glm::vec3(0, 0, t.hangJumpUpVz));
        if (const MarkupSlot tg = chartJumpTarget(*this); tg && chartTarget.target) aimAt(tg, chartTarget.frames);
    } else if (clip.starts_with("slope_jump")) {
        // The slope jumps (S805 slope_jumpF; slope_jumpL / R / U from slope_transitionto): launch 0x7726D0 Player_LaunchFromJumpQuery -> 0x76FFC0 JumpQuery_ComputeVelocity with
        // the state's jump query (prop 541) +8 / +0xC / +0x10 = right / forward / up per 30 Hz frame in her frame,
        // unscaled, nothing of the slide's velocity kept: q3 (0, 69.53, 34.77), q40 (-48, 30, 53) left, q41 its mirror,
        // q39 (0, 30, 70) [O chart + lara.drm query table; the values legacy State::Slide uses]
        glm::vec3 q(0.0f, 69.53f, 34.77f);
        if (clip == "slope_jumpl") q = glm::vec3(-48.0f, 30.0f, 53.0f);
        else if (clip == "slope_jumpr") q = glm::vec3(48.0f, 30.0f, 53.0f);
        else if (clip == "slope_jumpu") q = glm::vec3(0.0f, 30.0f, 70.0f);
        const glm::vec3 r(f.y, -f.x, 0);
        pm->setFlight((r * q.x + f * q.y + glm::vec3(0, 0, q.z)) * 30.0f);
        if (const MarkupSlot tg = chartJumpTarget(*this); tg && chartTarget.target) aimAt(tg, chartTarget.frames);
    } else if (clip == "wall_jump_jump_back") {
        // S1295 (prop 541 = 12): the same launch from its jump query's fixed velocity (right / forward / up per 30 Hz frame
        // in her frame): q12 (0, 46.81, 77.27) [O-data lara.drm q12; O-runtime Wine jh_stick_jump_rebound: S294's
        // first rows (1404.2, -4.6, 2146.3) per s = q12 x 30 less two frames of gravity]
        const auto q = decodeProfile(*ch, rt->field(0xB00));
        if (q && q->fixedVelocity) {
            const glm::vec3 r(f.y, -f.x, 0);
            pm->setFlight((r * q->velocity.x + f * q->velocity.y + glm::vec3(0, 0, q->velocity.z)) * 30.0f);
        } else {
            launched = false;
        }
    } else {
        launched = false;
    }
}

void Shadow::Impl::stateEntered(int from, int to) {
    if (!driving || !pm) return;
    const bool flyFrom = from >= 0 && rt->chainHasAction(from, 510), flyTo = rt->chainHasAction(to, 510);
    // A take-off (action 504's chain) left this tick: the flight may come through a link state in the same frame's 0x65
    // chaining (S248 -> S289 -> S294), so the launch reads the take-off state, not the link.
    if (from >= 0 && rt->chainHasAction(from, 504) && !rt->chainHasAction(to, 504)) takeoffState = from, takeoffTick = w->ticks();
    if (flyTo && !flyFrom) launch(from >= 0 && !rt->chainHasAction(from, 504) && takeoffTick == w->ticks() ? takeoffState : from);
    else if (!flyTo && flyFrom) pm->setVelocity(glm::vec3(0)), launched = false;
    // OU_CHART_CHANGES=1: every drive state change with its transition (triage of self-tests, which run without the
    // shadow's divergence log)
    static const bool logChanges = std::getenv("OU_CHART_CHANGES") != nullptr;
    if (logChanges)
        std::fprintf(stderr, "ou-game: chart change tick %llu S%d -> S%d T%d at %.1f %.1f %.1f lowCeiling %d sinceJump %.2f floor %d fall %.1f (v344 %g v345 %g v346 %g)\n",
                     (unsigned long long)w->ticks(), from, to, rt->lastTransition(), w->player().state().pos.x, w->player().state().pos.y,
                     w->player().state().pos.z, int(playerRay(w->player().state().pos + glm::vec3(0, 0, 51.2f), w->player().state().pos + glm::vec3(0, 0, 512.0f)).value_or(-1.0f)),
                     sincePressed[Jump], int(ground.floor), fallDistance(),
                     ch->variables[344].asFloat(), ch->variables[345].asFloat(), ch->variables[346].asFloat());
    // Action 505's exit (0x734920 PSCAF_LadderRungAlign_Exit) set her root on the nearest rung root as the state left; the 0x708830 Chart_AttachUpdate_Hold hold puts the
    // fitted offset on it from the next frame (Wine climb_up: S1085 at 1155.15, S1087 at 1161.40) [O; offset I]
    if (rungSnap) {
        rungSnap = false;
        const PlayerState& s = w->player().state();
        if (chartAttached && *chartAttached)
            if (const auto pose = pm->familyPose(chartAttached->markup, s.pos, s.yaw))
                blend = {true, to, s.pos, pose->first + pm->ladderHoldFit(chartAttached->markup), s.yaw, pose->second, 0.01f, 0}; // at once
    }
    // An attach made by this change's PreAnim actions (230 / 232: +0xC94 attachedMarkup = the jump target) starts the attach clip's
    // root alignment onto the hang pose (action 236 PSCAF_AlignRootMotionToTarget, unported: [I] a blend over the clip
    // and what its node queued, ChartRuntime::remainingFrames).
    const int now = chartAttached && *chartAttached ? chartAttached->markup : -1;
    // a ported AnimTarget setter (alignToHold) left a mode-3 alignment: the request's window carries her (docs
    // "Mode-3 port plan"), not this blend (a ledge-hang target replaces it in driveTick when the node's clip is mode 3)
    if (now >= 0 && now != attachedBefore && !align.pending) {
        MarkupSlot& a = *chartAttached;
        const auto& p = w->collision().markup[size_t(a.markup)].points;
        if (p.size() >= 2) {
            int seg = std::clamp(int(a.param), 0, int(p.size()) - 2);
            const float t = (a.param - float(seg)) * glm::length(glm::vec2(p[size_t(seg) + 1] - p[size_t(seg)]));
            const PlayerState& s = w->player().state();
            // a ladder / pillar / perch has its own hold pose (rung, axis, point: Player::familyPose); a ledge, cover or
            // beam hang the ledge pose
            const Request* rq = rt->pattern();
            const auto fam = pm->familyPose(a.markup, s.pos, s.yaw, rq ? std::string_view(rq->clip) : std::string_view{});
            // Action 230's target class (0x772CA0 PSCPF_MarkUpAttach_SetAnimTarget): prop 420 (type 0x23), else prop 410. 0x273 (627, the hurdle
            // attaches S955..S960, S997) goes to 0x73DD70 Player_AnimTargetHurdleAlign, not to the ledge hang root 0x74ED30 Chart_LedgeHangTarget_Set (0x262 = 610): target
            // x/y = the jump target point + prop 281 x the markup's direction, z = her own z + prop 282, yaw = the
            // direction's heading reversed + prop 284 (degrees) [O decomp]. It only moves her where the state runs
            // action 231 (0x75F550 PSCAF_AlignToTargetOverAnim_Enter: over prop 283 frames, prop 285 = position only); S958 (no 231) and S974's root warp
            // (236) keep the root motion (Wine cc_step941_run_d0: S974 rises 3011 -> 3172 by hurdle_low_onto alone) [O].
            // The hang pose here put her 498 under the edge in one tick (the prologue's slab and steps).
            const Property* cls = rt->property(420);
            if (!cls || cls->type != 0x23) cls = rt->property(410);
            if (!fam && cls && cls->type == 0x23 && cls->raw == 0x273) {
                // [I] the direction (0x6FE7E0 Markup_GetNormal at the point): the segment normal on her side; tru.exe's points to the
                // hurdle's low side, which the down states (S997) turn by prop 284 = 180, so both face the line from
                // her side
                const glm::vec2 e = glm::vec2(p[size_t(seg) + 1] - p[size_t(seg)]);
                glm::vec2 n = glm::length(e) > 1e-4f ? glm::vec2(-e.y, e.x) / glm::length(e) : glm::vec2(0);
                n *= hangSide(a.markup, seg, a.point);
                const float p284 = rt->propFloat(284).value_or(0.0f);
                const glm::vec2 dir = std::abs(p284 - 180.0f) < 1.0f ? -n : n;
                const glm::vec2 xy = glm::vec2(a.point) + rt->propFloat(281).value_or(0.0f) * dir;
                const glm::vec3 tgt(xy, s.pos.z + rt->propFloat(282).value_or(0.0f));
                const float yawTo = std::atan2(-dir.y, -dir.x) + glm::radians(p284);
                hurdleAlign = {};
                if (rt->chainHasAction(to, 231)) {
                    const Property* p283 = rt->property(283);
                    float frames = rt->remainingFrames();
                    if (p283 && !(p283->type == 0x23 && p283->raw == 225)) frames = float(rt->propInt(283).value_or(0));
                    if (frames >= 1) hurdleAlign = {true, to, tgt, yawTo, !rt->propBool(285).value_or(false), frames};
                }
                std::fprintf(stderr, "ou-game: chart attach S%d markup %d hurdle target %.1f %.1f %.1f yaw %.1f align %.0f\n", to, a.markup,
                             xy.x, xy.y, tgt.z, glm::degrees(yawTo), hurdleAlign.on ? hurdleAlign.left : 0.0f);
            } else {
                auto [root, yaw] = fam ? *fam : pm->hangPose(a.markup, seg, t, hangSide(a.markup, seg, a.point));
                if (!fam && (a.flags & 0x10000)) {
                    // a beam (markup flag 0x10000): the pose its attach update holds (0x708830 Chart_AttachUpdate_Hold +0x46 at the grip, offset 0 on
                    // the beam states) facing along it, +0xCDC beamFacing2 = 0 / pi by her heading against the segment (0x72A5F0 BeamController_InitFacing); Wine
                    // h759 S878: yaw -165.6 -> -180 over the mount [O-runtime; I: a linear blend over the mount clip]
                    const glm::vec2 e(p[size_t(seg) + 1] - p[size_t(seg)]);
                    const float len = glm::length(e);
                    root = glm::mix(p[size_t(seg)], p[size_t(seg) + 1], len > 1e-4f ? t / len : 0.0f);
                    yaw = std::atan2(e.y, e.x);
                    if (glm::dot(e, glm::vec2(std::cos(s.yaw), std::sin(s.yaw))) < 0) yaw += 3.14159265f;
                }
                blend = {true, to, s.pos, root, s.yaw, yaw, std::max(1.0f, rt->remainingFrames()), 0};
                std::fprintf(stderr, "ou-game: chart attach S%d markup %d type %d clip %s from %.1f %.1f %.1f to %.1f %.1f %.1f over %.0f\n",
                             to, a.markup, int(w->collision().markup[size_t(a.markup)].type), rq ? rq->clip.c_str() : "-",
                             s.pos.x, s.pos.y, s.pos.z, root.x, root.y, root.z, rt->remainingFrames());
                pm->setVelocity(glm::vec3(0));
            }
        }
    }
    attachedBefore = now;
}

bool Shadow::Impl::driveTick(World& world, Player& player, glm::vec2 move, const Actions& a, float dt) {
    using M = Player::DriveStep::Motion;
    w = &world, pm = &player;
    // A ledge hang's root (tru.exe 0x74ED30 Chart_LedgeHangTarget_Set, S533 / S535 action 230 with prop 410 = 610): T = P + d*n - h*z, P the
    // segment point (+0xCA0 attachPoint), n the hang side's normal (+0xCC0 markupNormal), d = -(s16) player data +0x250 hangDepth = 160 (+0xCE4 landImpulseScale, prop 421
    // overrides), h = (s16) +0x252 hangHeight = 498 (+0xCE8 landImpulseDuration, prop 422); 0x741130 AnimTarget_SetAlignmentTarget makes T the alignment target +0x1260 alignTarget. The hang
    // clips' root motion after the alignment adds 1.19 out and 4.16 up: settled S445 161.19 out, 493.84 under at both
    // ledges (WineChartTrace, W/chart/wine/README.md "Drive-mode findings") [O]. No sideways offset.
    {
        const float d = -float(ch->data<int16_t>(0x250)), h = float(ch->data<int16_t>(0x252));
        player.setLedgeHang(glm::vec3(0.0f, -(d + 1.19f), h - 4.16f));
    }
    const PlayerState& s0 = player.state();
    // The controller keeps what lies outside the traversal chart (swimming, the rope, the bike, death, hit reactions,
    // interactions, close combat); a placement (spawn, load, teleport) restarts the chart.
    switch (s0.state) {
    using GS = game::State;
    case GS::SwimSplash: case GS::SwimTread: case GS::SwimSurface: case GS::SwimDive: case GS::SwimUnder:
    case GS::Surfacing: case GS::SwimClimbOut: case GS::SwimDodge: case GS::Dead: case GS::GrappleThrow:
    case GS::GrappleSwing: case GS::GrapplePull: case GS::GrappleRappel: case GS::Hit: case GS::Vehicle:
    case GS::Use: case GS::Block: case GS::Melee: case GS::Knocked:
        parked = true;
        return false;
    default: break;
    }
    if (player.placements() != placements || parked) {
        // a placement (spawn, load, teleport) a little over a floor stands on it: our spawn heights are the legacy
        // controller's (self-test l1_ship_sinking_hall's ladder spawn 38.6 over the floor), and a drop there would make the
        // chart's landing read the low ceiling over the spot (0x1F7, player ray 447 up) and take the hard landing [I]
        if (!parked && !(chartAttached && *chartAttached) && enterState < 0)
            if (const auto f = player.floorBelow(64.0f); f && *f < player.state().pos.z) {
                PlayerState ps = player.state();
                ps.pos.z = *f, ps.vel = glm::vec3(0);
                player.restore(ps);
            }
        restartChart(), placements = player.placements();
    }
    // A collision rebuild renumbered the markup (Player::reindex: streaming, a script terrain-group toggle): the chart
    // keeps running, its attached markup follows her ledge's new index (gone: detached) [I: tru.exe keeps markup
    // pointers, so it has nothing to remap].
    if (player.reindexes() != reindexes) {
        reindexes = player.reindexes();
        if (const auto [from, to] = player.lastReindex(); chartAttached && chartAttached->markup >= 0 && chartAttached->markup == from) {
            if (to >= 0) chartAttached->markup = to;
            else *chartAttached = MarkupSlot{};
        }
    }
    if (loadDue) applyLoad(pendingLoad), loadDue = false, pendingLoad = nullptr;
    inputs(world, a, move, std::min(1.0f, glm::length(move)));
    attachedBefore = chartAttached && *chartAttached ? chartAttached->markup : -1;
    const std::optional<MarkupSlot> attachedAtPin = chartAttached;
    chartTick();
    // A case that begins in a hold (--chart-state with a pose) keeps her in that pose until the state is entered: the
    // Wine take began there pinned [I: harness only]; the chart's idle start would otherwise drop her from a pole pose
    // into the hall below (mh_pole_airgrab: a fatal fall, respawn and chart restart at tick ~100).
    // While pinned before a non-hold start (pinFrozen) the chart neither searches for markup (markupSearch answers none)
    // nor changes what it holds (+0xC94 put back): a pinned grab would otherwise carry into the case as the attached
    // markup the searches skip (lad_a234_attach took the ladder at zero speed and missed Wine's S1066 at the start).
    if (pinned()) {
        if (pinFrozen()) chartAttached = attachedAtPin;
        PlayerState ps = player.state();
        ps.pos = glm::vec3(*enterPose), ps.yaw = glm::radians(enterPose->w), ps.vel = glm::vec3(0);
        player.restore(ps);
        placements = player.placements();
        return true;
    }
    // Action 231 (0x75F550 PSCAF_AlignToTargetOverAnim_Enter) blends her rotation onto +0x1270 targetRotation over its frames (mode 3, prop 285 clear). Ours turns her
    // linearly onto it on a free-climb hold, whose grip 0x752870 PlayerAttach_HoldGripSetter / 0x7512A0 Ledge_HoldAttach wrote it (Ledge.cpp holdGrip) [O-runtime:
    // Wine cc_dice_right S600 36.48 -> 32.753 in steps of 0.3727 over its 10 frames]; its position part is the hold
    // pin's there [I]; other markups keep the drive's own alignment (align) [I].
    if (anim.align.active) {
        anim.align.active = false;
        const auto& mk = world.collision().markup;
        if (!anim.align.positionOnly && chartAttached && *chartAttached && size_t(chartAttached->markup) < mk.size() &&
            mk[size_t(chartAttached->markup)].type >= 16 && mk[size_t(chartAttached->markup)].type <= 20)
            holdTurn = {playerFloat(0x1270), anim.align.duration};
    }
    if (holdTurn.left > 0) {
        const float yaw = player.state().yaw;
        player.setYaw(yaw + std::remainder(holdTurn.to - yaw, 6.2831853f) * std::min(1.0f, timeMult / holdTurn.left));
        holdTurn.left -= timeMult;
    }
    if (isBoundary(rt->state())) { // the chart hands her over at its boundary edge: the controller decides from here
        player.setVelocity(s0.vel);
        parked = true;
        return false;
    }
    // What the chart decided -> Player::drive.
    Player::DriveStep d;
    // property 1301 in force (0x515: the state chain's capsule block, 0x766C50 PSCPF_ProxyShapeBlock_Apply -> 0x6F1270 Player_SetProxyShapeFromBlock); ids no state sets keep their last value
    if (const Property* pp = rt->property(1301))
        if (const auto b = ch->proxyBlock(*pp))
            d.proxy = ProxyTarget::block(b->radius, b->cylinder, vec3(b->offset[0], b->offset[1], b->offset[2]),
                                         vec3(b->euler[0], b->euler[1], b->euler[2]));
    if (const Request* p = rt->pattern()) {
        // The clip's mirror: the agent's bit (+0xF4 0x20, transition flags 2 / 5), reflected again by a mirrored request
        // (pattern +0x20 flags bit 0x80); bool props 201 / 202 of the shimmy states (S432 left 201, S431 right 202) set / clear
        // it [I: their handlers are not decoded; Wine's left shimmy S432 plays ledgeb_right_3 moving to her left].
        bool mirror = rt->mirrored();
        if (rt->propBool(201).value_or(false)) mirror = true;
        else if (rt->propBool(202).value_or(false)) mirror = false;
        d.clip = p->clip, d.loop = rt->animLoops(), d.mirror = mirror != p->mirror;
        d.start = rt->clipStartFrame() / 30.0, d.time = rt->animFrames() / 30.0;
        d.restart = rt->clipStarts() != driveClipStarts;
        if (d.restart && std::getenv("OU_CHART_CHANGES"))
            std::fprintf(stderr, "ou-game: chart clip tick %llu S%d req %d pattern %td %s%s start %.1f\n", (unsigned long long)w->ticks(),
                         rt->state(), rt->request(), p - ch->requests.data(), p->clip.c_str(), d.mirror ? " (mirrored)" : "",
                         rt->clipStartFrame());
        // the blend the clip started with: its lead before the pattern's start frame (Request::startFrame = start - blend)
        if (d.restart) {
            d.crossfade = std::max(0.0f, float(p->start) - rt->clipStartFrame()) / 30.0f;
            // the pattern's window mode for a state's own request (kind 1); a graph node's play keeps mode 1: its clip
            // starts at -blend in tru.exe (Wine hang_shimmy_left S432 ledgeb_right_3: ~1 unit through the window, then
            // the clip from frame 0) where ours starts it at start - blend = 0, so mode 0 would carry the clip's first
            // frames' root [U: the node Play's start / blend (0x444F30 AnimNode_Play -> 0x441FB0 AnimLayer_StartClip) is not decoded].
            const State* sd = rt->charts().player.state(rt->state());
            d.window = sd && sd->requestKind == 1 ? p->window : uint8_t(1);
            // mode 3 takes the pending alignment (0x441FB0 AnimLayer_StartClip case 3 reads 0x437120 AnimAlign_SetPending's and clears it); no window (blend 0)
            // leaves it pending as tru.exe's crossfade-less start does
            if (d.window == 3 && align.pending && d.crossfade > 0)
                d.align = glm::vec4(align.v, align.yaw), align.pending = false;
            // a graph node's clip under action 505's LadderRungAlignAnimTarget (0x744B70 LadderRungAlignAnimTarget::Apply): the rung root nearest her
            // root (0x72B8C0 Ladder_NearestRungRootToRoot: round((top - (z + +0x784)) / +0x770), at most the lowest; +0x770 x rung + +0x784 down,
            // half the width along, -+0x778 ladderWallOffset_778 out, facing the wall) through 0x702D20 AnimTarget_AlignToPointLessClipOffset into the pattern's mode-3 window
            // (ladder_climb_up R1169 / _down R1168 are mode 3) [O decomp]. [I] The clip offset 0x702D20 AnimTarget_AlignToPointLessClipOffset takes off
            // is left at 0: with ladder_climb_up's header alignment (110.62 up) every cycle would sink back a rung;
            // Wine S1055 dips ~4 at the start (the hold over the rung root) and then rises continuously.
            if (align.ladderRung && sd && sd->requestKind == 2 && p->window == 3 && d.crossfade > 0 && chartAttached && *chartAttached) {
                const PlayerState& s = w->player().state();
                if (const auto pose = pm->familyPose(chartAttached->markup, s.pos, s.yaw)) {
                    d.window = 3, d.align = glm::vec4(worldToModel(s.yaw, pose->first - s.pos), wrapRad(pose->second - s.yaw));
                    align.ladderRung = false;
                }
            }
            // a graph node's clip under 0x74ED30 Chart_LedgeHangTarget_Set's PrimAirAttachAnimTarget (slot 1 0x750780 PrimAirAttachAnimTarget::Apply -> 0x741130 AnimTarget_SetAlignmentTarget): the node's next
            // mode-3 clip (drop_to_ledgeb R1069, drop_to_ledgeu R1070, ledgeb_attach_down R951, ledgeu_runoff) is aimed
            // at the hang root [O decomp]. The attach hold (Motion::Hang) pins her to the hang pose, so ours carries her
            // there paced by that clip's own root motion instead of stateEntered's blend over the node's clips [I: the
            // window's V and the clip's motion as one blend onto hangPose; the 0x702D20 AnimTarget_AlignToPointLessClipOffset header alignment folded into it].
            // Wine b973_top_back_run / maproom_south_run_birth: the drop clip's descent lands on the hang [O-runtime].
            if (align.ledgeHang && sd && sd->requestKind == 2) {
                const MarkupSlot* a = chartAttached && *chartAttached ? &*chartAttached : nullptr;
                const PlayerState& s = w->player().state();
                // the ledge hang pose only: a beam (flag 0x10000) and the ladder / pillar / perch holds keep stateEntered's
                // blend [I: their 0x741130 AnimTarget_SetAlignmentTarget targets are not ported]
                const bool ledge = a && !(a->flags & 0x10000) && !pm->familyPose(a->markup, s.pos, s.yaw);
                if (ledge && p->window == 3 && d.crossfade > 0 && w->collision().markup[size_t(a->markup)].points.size() >= 2) {
                    const auto& mp = w->collision().markup[size_t(a->markup)].points;
                    const int seg = std::clamp(int(a->param), 0, int(mp.size()) - 2);
                    const float t = (a->param - float(seg)) * glm::length(glm::vec2(mp[size_t(seg) + 1] - mp[size_t(seg)]));
                    const auto [root, yaw] = pm->hangPose(a->markup, seg, t, hangSide(a->markup, seg, a->point));
                    // paced by the clip's root motion from its start frame (ledgeb_runoff descends from frame 1: Wine
                    // maproom_south_run_birth), or over the window (30 Hz frames) when the clip holds still past it
                    // (ledgeu_runoff drops at frames 7-10 but Wine ch_beam_recover reaches the hang 6 ticks after S542)
                    // [O-runtime; I: the pacing rule]
                    blend = {true, rt->state(), s.pos, root, s.yaw, yaw, d.crossfade * 30.0f, 0};
                    const float f0 = float(p->start), f1 = rt->animLengthFrames();
                    const auto total = f1 > f0 ? pm->rootSpan(p->clip, f0 / 30.0, f1 / 30.0, d.mirror) : std::nullopt;
                    const auto lead = f1 > f0 ? pm->rootSpan(p->clip, f0 / 30.0, std::min(f0 + 2.0f, f1) / 30.0, d.mirror) : std::nullopt;
                    if (total && lead && glm::dot(lead->first, total->first) > 0.01f * glm::dot(total->first, total->first))
                        blend.clip = p->clip, blend.mirror = d.mirror, blend.f0 = f0, blend.f1 = f1;
                }
                align.ledgeHang = false; // the target is used up by the node's next start (0x4428A0 AnimLayer_PlayPattern clears layer +0x3C alignTarget)
            }
        }
        // The anim layer blend (0x4428A0 AnimLayer_PlayPattern: layer +0xF9 blendType = pattern +0x17 blendType, one sub-layer per anim; 0x437BA0 AnimLayer_ComputeBlendWeights each tick weighs
        // them by +0x8C blendX / +0x90 blendY = animBlend, which the state's actions wrote this tick) [O].
        lastLayerType = int(p->blendType);
        if (p->clips.size() > 1) {
            d.blendClips.assign(p->clips.begin() + 1, p->clips.end());
            d.blendWeights = anim::layerBlendWeights(p->blendType, animBlend.x, animBlend.y, p->clips.size());
        }
    } else {
        d.rate = animRate;
    }
    driveClipStarts = rt->clipStarts();
    const int st = rt->state();
    const MarkupSlot att = chartAttached ? *chartAttached : MarkupSlot{};
    if (blend.on && (blend.state != st || !att)) blend.on = false;
    if (blend.on) {
        blend.t += timeMult;
        d.motion = M::Blend;
        d.blendFrom = blend.from, d.blendTo = blend.to, d.yawFrom = blend.yawFrom, d.yawTo = blend.yawTo;
        d.blend = blend.t / blend.frames;
        if (!blend.clip.empty() && blend.f1 > blend.f0) {
            const auto total = player.rootSpan(blend.clip, blend.f0 / 30.0, blend.f1 / 30.0, blend.mirror);
            const float now = std::clamp(rt->animFrames(), blend.f0, blend.f1);
            const auto done = player.rootSpan(blend.clip, blend.f0 / 30.0, now / 30.0, blend.mirror);
            const float len2 = total ? glm::dot(total->first, total->first) : 0.0f;
            if (len2 > 1.0f && done) d.blend = std::clamp(glm::dot(done->first, total->first) / len2, 0.0f, 1.0f);
        }
    } else if (att && (rt->chainHasAction(st, 420) || pm->familyPose(att.markup, player.state().pos, player.state().yaw))) {
        // a ladder / pillar / perch keeps her held too (ChartCD: in perch S827 she fell to z -1758) [I: their hold
        // actions are not ported]
        d.motion = M::Hang;
        const std::string c = lower(d.clip.empty() ? player.state().clip : d.clip);
        // the wall hang (ledgeb_) and the free hang without a wall under it (ledgeu_, l3_chapel's S533 / S447) alike
        d.snap = (c.starts_with("ledgeb_") || c.starts_with("ledgeu_")) && c.find("jump") == std::string::npos && c.find("climb") == std::string::npos;
        // The grip (+0xC98 gripParam) moves only with the shimmy (S459 start, S432 shimmy, S441 hustle): the attach and idle
        // clips' sideways root motion leaves it where it is, and the ledge end S448 stops her dead (ChartB, Wine 973:
        // +0xC98 0.907 stays until the stick press, so the end bit 642 holds and S458 -> S450) [O-runtime].
        d.slide = st == 459 || st == 432 || st == 441;
        // 0x770ED0 PSCAF_MarkupAttachFrameCallback fills 0x708830 Chart_AttachUpdate_Hold's record from the state's properties (ChartBlend's decode [O]): +0x47 gripProject = bool 418
        // (0x1A2), +0x48 = bool 434 (0x1B2); 0x708210 HangGrip_ProjectRootMotion runs with +0x48, or +0x47 without it. [I] +0x48's source, player
        // +0x940 rappelWalkSpeedCap instead of the root displacement, is not modelled: both use the root here.
        d.follow = !d.slide && (rt->propBool(418).value_or(false) || rt->propBool(434).value_or(false));
        // 0x770ED0 PSCAF_MarkupAttachFrameCallback builds 0x708830 Chart_AttachUpdate_Hold's record from the state's properties [O]: 412 (0x19C) enum 0x298 -> +0x46 rootSet (the root
        // set on the attached point, 0x6FDC90 PlayerAttach_PinRootToGrip; the beams' S873: 412 = 664), 418 (0x1A2) -> +0x47 (the grip projection
        // 0x708210 HangGrip_ProjectRootMotion). The offset is player +0xCE0..+0xCE8 (property 421 / 422 grab offsets, attachTick).
        // the seeded pillar offset belongs to that grip: another markup's attach starts from none (Wine t1194 perch S865
        // stays at the perch height; it kept the pillar's 316 and sank under the perch) [I]
        if (seededOffset >= 0 && (!att || att.markup != seededOffset))
            playerFloat(0xCE0) = 0, playerFloat(0xCE4) = 0, playerFloat(0xCE8) = 0, seededOffset = -1;
        if (!d.snap)
            if (const Property* p = rt->property(0x19C); p && p->type == 0x23 && p->raw == 0x298) {
                d.pin = true;
                d.pinFollow = rt->propBool(0x1A2).value_or(false);
                d.pinOffset = glm::vec3(playerFloat(0xCE0), playerFloat(0xCE4), playerFloat(0xCE8));
                // property 425 (0x1A9): 0x29D -> +0x41 yawAlongSegment, her yaw = atan2(+0xCB0) + +0xCDC beamFacing2; 0x29C -> +0x40 yawToward, toward it
                // (0x701FA0 Player_TurnTowardYawClamped) at min(6, 3 + 3 |d| / pd+0x708 turnRateDivisor) degrees per frame [O]; +0xCB0 markupDownhill = the segment's direction
                // (0x6FECA0 MarkUp_GetSegmentDirection) [I: 0x5BE390 GAMELOOP_GetGlobal_DB94CC_unk's line test taken as true on every markup with a segment]
                if (const Property* h = rt->property(0x1A9); h && h->type == 0x23 && (h->raw == 0x29C || h->raw == 0x29D))
                    if (const auto s = markupSegment(att.markup, int(std::floor(att.param)))) {
                        const glm::vec2 e(s->second - s->first);
                        if (glm::length(e) > 1e-4f) {
                            const float target = std::atan2(e.y, e.x) + playerFloat(0xCDC);
                            d.pinYaw = target;
                            if (h->raw == 0x29C) {
                                float diff = std::remainder(heading() - target, 6.2831853f);
                                const float lim = float(ch->data<int16_t>(0x708)) * 0.017453292f;
                                d.pinTurn = std::min(0.10471976f, (lim > 0 ? std::abs(diff) / lim : 0.0f) * 0.05235988f + 0.05235988f);
                            }
                        }
                    }
            }
    } else if (rt->chainHasAction(st, 510)) {
        d.motion = M::Air;
        // 0x752410 PlayerChart_AirborneUpdate: the flight re-aimed at its target with the time left (+0x77C jumpTimeLeft, action 510's update) [O]
        if (const MarkupSlot tg = chartJumpTarget(*this); tg && chartTarget.target) aimAt(tg, playerFloat(0x77C));
    }
    if (att) {
        const auto& p = world.collision().markup[size_t(att.markup)].points;
        if (p.size() >= 2) {
            d.markup = att.markup, d.seg = std::clamp(int(att.param), 0, int(p.size()) - 2);
            const glm::vec3 ab = p[size_t(d.seg) + 1] - p[size_t(d.seg)];
            const float hl = glm::length(glm::vec2(ab));
            d.t = (att.param - float(d.seg)) * (hl > 1e-3f ? hl : glm::length(ab)); // 3-D along a vertical segment (pillars)
            d.side = hangSide(att.markup, d.seg, att.point);
        }
    }
    // Action 601 (PSCAF_GroundTurnToStick, 0x76AB20 PSCAF_TurnToControlYaw_Update [O]: toward the camera-relative stick heading 0x6EBA90 PlayerInput_GetControlYaw, at the rate
    // steerRate ports); a clip that turns the root turns her instead (player +0x23C turnFlag, prop 602) [I: not modelled, both
    // run]. [I] off rest only: the rate's update also runs at rest in tru.exe, against the stick record's resting yaw.
    if (d.motion == M::Ground && rt->chainHasAction(st, 601)) {
        if (stickLen > 0.0f) {
            const float yaw = std::atan2(stickWorld.y, stickWorld.x);
            d.steer = yaw, d.steerRate = steerRate(yaw);
        }
    } else {
        turning601 = false;
    }
    // The slope states (S801..S821, the slope_ clips) slide her down the fall line (tru.exe's slide controller 0x73FF50 Player_AnimTargetWalkOntoSlope_Apply_guess
    // runs there [O]; ours legacy's integration, Player::slideStep [I]); their jumps fly (action 510, Motion::Air).
    if (d.motion == M::Ground) {
        const std::string lc = lower(d.clip.empty() ? player.state().clip : d.clip);
        if (lc.starts_with("slope") && lc.find("jump") == std::string::npos) d.motion = M::Slide;
    }
    // The chimney wall jump's hold (wall_jump_attach_air / _idle / _jump_back): her height held at the wall, the clip's
    // root motion only (DriveStep::hover); the detach falls by the chart's air states
    if (d.motion == M::Ground) {
        const std::string lc = lower(d.clip.empty() ? player.state().clip : d.clip);
        d.hover = lc.starts_with("wall_jump") && lc.find("detach") == std::string::npos;
    }
    // Action 231's alignment onto the hurdle target (0x43B870 AnimCrossfade_StepWindowMotion moves a step / (end - t) share of the gap, on top of the
    // clip's root motion) [O decomp; I: the gap taken from her root, not less the clip's remaining root motion]
    if (hurdleAlign.on && (hurdleAlign.state != st || !(d.motion == M::Ground || (d.motion == M::Hang && !d.snap && !d.pin))))
        hurdleAlign.on = false;
    if (hurdleAlign.on) {
        const float share = std::min(1.0f, timeMult / hurdleAlign.left);
        const PlayerState& s = player.state();
        d.hurdleAlign = glm::vec3((glm::vec2(hurdleAlign.to) - glm::vec2(s.pos)) * share, 0.0f);
        if (hurdleAlign.yaw) pm->setYaw(s.yaw + std::remainder(hurdleAlign.yawTo - s.yaw, 6.2831853f) * share);
        hurdleAlign.left -= timeMult;
        if (hurdleAlign.left <= 0) hurdleAlign.on = false;
    }
    const float z0 = player.state().pos.z;
    d.coarse = coarse(d.motion, d.clip);
    player.drive(d, dt);
    lastRise = player.state().pos.z - z0;
    // A landing hurts by the fall the chart measured (player +0x6DC fallStartZ - z, the store its entry actions 515 keep; the
    // landing's damage tru.exe 0x75D080 PSCAF_ApplyLandingDamage -> 0x702FC0 Health_ApplyFallDamage -> 0x702F10 Player_ApplyFallDamage [O]): World::tickCombat reads PlayerState::fallHeight,
    // which drive() clears every tick [I: the landing hook is ours' Air floor contact].
    // Once per fall: +0x6DC stays until the next fall's entry action stores it, and the capsule can touch down again
    // (a bounce, a slope) within the same fall [I].
    if (player.driveLanded() && playerFloat(0x6DC) != damagedFallStart) {
        player.setFallHeight(std::max(0.0f, fallDistance()));
        damagedFallStart = playerFloat(0x6DC);
    }
    // The air motion's capsule set her down on a floor that the chart's ground check missed (its ray masked off in the
    // flight, or an object floor): the landing still reaches the chart (event 455), else she slid on through the level
    // in the flight state (ch02_serpent_door: S294 for 700 ticks) [I].
    if (d.motion == M::Air && player.driveLanded() && !ground.floor) ground.floor = true;
    // +0xC94 attachedMarkup's geometry follows her grip (shimmy)
    // only when this tick's motion held her on it (Hang / Blend set PlayerState::ledgeT from d.t): a tick in another
    // motion leaves ledgeT stale and wrote grip 0 back (t1194 pillar: 0.267 -> 0 at S1202 tick 211, the top point)
    if (att && (d.motion == M::Hang || d.motion == M::Blend) && player.state().ledge == att.markup) {
        MarkupSlot n = slot(att.markup, player.state().ledgeSeg, player.state().ledgeT);
        n.normal = att.normal;
        chartAttached = n;
    }
    clipCommandsRun();
    updateFoot(*rt, player.state());
    postFloor();
    return true;
}

bool Shadow::Impl::drive(World& world, Player& player, glm::vec2 move, const Actions& a, float dt) {
    return driveTick(world, player, move, a, dt);
}

nlohmann::json Shadow::Impl::save() const {
    if (!started || parked) return nullptr;
    const ChartRuntime::Snapshot s = rt->snapshot(), u = up->snapshot();
    const auto snap = [](const ChartRuntime::Snapshot& x) {
        nlohmann::json f = nlohmann::json::object();
        for (const auto& [k, v] : x.fields) f[std::to_string(k)] = v;
        return nlohmann::json{{"state", x.state}, {"queued", x.queued}, {"last", x.lastTransition}, {"counter", x.animCounter},
                              {"time", x.stateTime}, {"total", x.totalTime}, {"clip", x.animFrames}, {"mirror", x.mirror},
                              {"defer7", x.deferFlag7}, {"fields", f}};
    };
    const auto map = [](const auto& m) {
        nlohmann::json j = nlohmann::json::object();
        for (const auto& [k, v] : m) j[std::to_string(k)] = v;
        return j;
    };
    nlohmann::json j{{"version", 1}, {"lara", snap(s)}, {"upper", snap(u)}, {"playerInt", map(storedInts())},
                     {"playerFloat", map(storedFloats())}, {"agentFloat", map(storedAgentFloats())}, {"launched", launched},
                     {"mask", collisionMask}};
    if (chartAttached && *chartAttached) j["attach"] = {{"markup", chartAttached->markup}, {"param", chartAttached->param}};
    return j;
}

// A load restores Lara (Player::restore, a placement) before the next tick: the chart state waits for that tick's drive,
// where the placement's restart would otherwise wipe it.
void Shadow::Impl::load(const nlohmann::json& j) { pendingLoad = j, loadDue = true; }

void Shadow::Impl::applyLoad(const nlohmann::json& j) {
    restartChart();
    if (!j.is_object() || j.value("version", 0) != 1) return; // older saves (no chart state): the chart starts afresh
    const auto snap = [](const nlohmann::json& x) {
        ChartRuntime::Snapshot s;
        s.state = x.value("state", -1), s.queued = x.value("queued", -1), s.lastTransition = x.value("last", -1);
        s.animCounter = x.value("counter", 0), s.stateTime = x.value("time", 0.0f), s.totalTime = x.value("total", 0.0f);
        s.animFrames = x.value("clip", 0.0f), s.mirror = x.value("mirror", false), s.deferFlag7 = x.value("defer7", false);
        if (const auto f = x.find("fields"); f != x.end())
            for (const auto& [k, v] : f->items()) s.fields[std::stoi(k)] = v.get<int>();
        return s;
    };
    for (const auto& [k, v] : j.value("playerInt", nlohmann::json::object()).items()) playerInt(std::stoi(k)) = v.get<int>();
    for (const auto& [k, v] : j.value("playerFloat", nlohmann::json::object()).items()) playerFloat(std::stoi(k)) = v.get<float>();
    for (const auto& [k, v] : j.value("agentFloat", nlohmann::json::object()).items()) agentFloat(std::stoi(k)) = v.get<float>();
    // +0xC94: the markup the save resolved (its ledge reference, unit-relative: PlayerState::ledge), at the saved param
    if (const auto at = j.find("attach"); at != j.end() && pm) {
        const int m = pm->state().ledge;
        const float param = at->value("param", 0.0f);
        if (m >= 0 && size_t(m) < w->collision().markup.size() && w->collision().markup[size_t(m)].points.size() >= 2) {
            const auto& p = w->collision().markup[size_t(m)].points;
            const int seg = std::clamp(int(param), 0, int(p.size()) - 2);
            chartAttached = slot(m, seg, (param - float(seg)) * glm::length(glm::vec2(p[size_t(seg) + 1] - p[size_t(seg)])));
        }
    }
    launched = j.value("launched", false), collisionMask = j.value("mask", 0x48u);
    rt->restore(*this, snap(j.at("lara"))), up->restore(*this, snap(j.at("upper")));
    started = true, placements = pm ? pm->placements() : placements, reindexes = pm ? pm->reindexes() : reindexes;
}

Shadow::Shadow(const cdc::BigfileSet& bigfile, std::optional<std::filesystem::path> trace, bool log, bool drive)
    : impl_(std::make_unique<Impl>()) {
    auto c = loadCharts(bigfile);
    if (!c) throw std::runtime_error("chart shadow: lara.drm player data not found");
    charts_ = std::make_unique<Charts>(std::move(*c));
    rt_ = std::make_unique<ChartRuntime>(*charts_, charts_->player, Registry::player());
    upper_ = std::make_unique<ChartRuntime>(*charts_, charts_->upper, Registry::upper());
    impl_->rt = rt_.get(), impl_->up = upper_.get(), impl_->ch = charts_.get();
    impl_->upper = upper_.get();
    impl_->log = log;
    impl_->driving = drive;
    rt_->layerRate = drive;
    impl_->chartAttached = ChartContext::MarkupSlot{}; // +0xC94 is the chart's own (Impl::attachedMarkup)
    impl_->footClips = footEvents(bigfile);
    if (trace) {
        impl_->trace.open(*trace);
        if (!impl_->trace) throw std::runtime_error("chart shadow: cannot write " + trace->string());
        impl_->trace << "tick\tstate\tparent\trequest\tstateTicks\tpx\tpy\tpz\tvx\tvy\tvz\tyaw\tinputs\n";
    }
    if (const auto o = objData(bigfile, "lara")) impl_->clipCommands = clipEvents(*o); // group CD: critical sections
}
void Shadow::enterAt(int state, uint64_t tick, std::optional<glm::vec4> at, float elapsed) {
    impl_->enterState = state, impl_->enterTick = tick, impl_->enterPose = at, impl_->enterElapsed = elapsed;
}
void Shadow::grabAt(glm::vec4 grab) { impl_->grabPose = grab; }
void Shadow::feedRng(std::vector<uint32_t> draws) { impl_->rngFeed.assign(draws.begin(), draws.end()); }
Shadow::~Shadow() = default;
PlayerDriver* Shadow::driver() { return impl_->driving ? impl_.get() : nullptr; }

void Shadow::tick(const World& world, const Actions& a, std::optional<glm::vec2> keys) {
    Impl& m = *impl_;
    m.w = &world;
    m.traceKeys = keys.value_or(a.move);
    if (m.driving) { // the chart ran in World::tick's player slot (Impl::driveTick); here only the trace
        if (m.started) m.traceRow(a);
        return;
    }
    const float yaw = world.stickYaw();
    const glm::vec2 fwd(std::cos(yaw), std::sin(yaw)), right(std::sin(yaw), -std::cos(yaw));
    m.inputs(world, a, right * a.move.x + fwd * a.move.y, std::min(1.0f, glm::length(a.move)));
    m.chartTick();
    m.kind2Bridge();
    m.clipCommandsRun();
    m.updateFoot(*rt_, world.player().state());
    m.postFloor();
    m.traceRow(a);
}

std::string Shadow::summary() const {
    const Impl& m = *impl_;
    std::ostringstream o;
    o << "chart shadow: " << m.ticks << " ticks, clip matches " << m.matched << ", diverges " << m.diverged << " (" << m.divergences
      << " runs), " << rt_->stats.changes << " state changes, final S" << rt_->state() << " | unported conditions:";
    std::vector<std::pair<uint64_t, int16_t>> top;
    for (const auto& [id, n] : rt_->stats.unportedConds) top.emplace_back(n, id);
    std::ranges::sort(top, std::greater<>());
    char b[32];
    for (size_t i = 0; i < std::min<size_t>(top.size(), 12); ++i) {
        std::snprintf(b, sizeof b, " 0x%x:%llu", unsigned(uint16_t(top[i].second)), (unsigned long long)top[i].first);
        o << b;
    }
    o << " (" << top.size() << " ids), unported actions " << rt_->stats.unportedActions.size();
    return o.str();
}

} // namespace ou::game::chart
