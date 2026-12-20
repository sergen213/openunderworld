// Gameplay: world state, Lara's controller, follow camera and input mapping. No renderer types here;
// apps turn World state into draw calls. Evidence, numbers and deviations: docs/GAMEPLAY.md.
// Frame: Z-up game units in the render-terrain frame (as ou_collision and the level intros).
#pragma once

#include "anim/Anim.hpp"
#include "collision/Collision.hpp"
#include "config/Config.hpp"
#include "platform/Input.hpp"
#include "physics/Physics.hpp"
#include "formats/Formats.hpp"
#include "formats/Uber.hpp"
#include "game/Bend.hpp"
#include "game/Breakables.hpp"
#include "game/Combat.hpp"
#include "game/Ik.hpp"
#include "game/Progress.hpp"
#include "game/Water.hpp"
#include "game/Feedback.hpp"
#include "game/Vehicle.hpp"
#include "script/Script.hpp"
#include "game/ai/Enemy.hpp"
#include "game/JointSound.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ou::audio { struct DecodedWaves; }
namespace ou::cdc { class BigfileSet; }
namespace ou::locale { class Strings; }

namespace ou::game {

using glm::vec2;
using glm::vec3;
using glm::vec4;

inline constexpr double kTickSeconds = 1.0 / 60.0; // fixed simulation step (engine::FrameClock default)

// One tick of player intent, already mapped from devices or an input script.
struct Actions {
    vec2 move{0};      // camera-relative stick: x = right, y = forward, length <= 1
    vec2 look{0};      // camera orbit rate, rad/s: x = yaw (positive turns the camera left), y = pitch
    bool walk = false; // walk modifier (Left Alt; a light stick walks too)
    bool jump = false; // held; the controller reacts to the press edge
    bool drop = false; // held; let go of a ledge / pole; on the ground: crouch (held), roll (running), drop to hang
    bool interact = false; // held; switches/levers react to the press edge, push blocks while held (src/script)
    bool save = false, load = false; // held; ou-game quicksaves / quickloads on the press edge (F5 / F9)
    // combat (Combat.cpp): draw toggles the weapon on the press edge; fire / aim held draw first; aim held = hard
    // lock-on (target lock); switchTarget press edge cycles the lock; weapon press edge swaps pistols <-> the
    // secondary; heal press edge uses a health pack. Adrenaline: interact while the meter is full and close to a hard lock.
    bool draw = false, fire = false, aim = false, switchTarget = false, weapon = false, heal = false;
    // Manual Aim (tru.exe virtual button 9: Z / right stick click; scripts: "manual"): on the press edge, without the
    // target lock the precision-aim view toggles; with a lock and adrenaline it toggles focused fire (Combat.cpp).
    bool manualAim = false;
    bool pause = false; // held; ou-game opens the pause menu on the press edge (Esc / pad Start; scripts: "pause")
    bool grapple = false; // held; the grapple reacts to the press edge (Q / pad X; scripts: "grapple")
    bool sprint = false;  // held (Left Shift / pad left shoulder; scripts: "sprint")
    bool pda = false;  // held; ou-game opens the PDA on the press edge (Tab / pad Back; scripts: "pda")
    bool hint = false, answer = false; // held; ou-game plays the help-on-demand hint / answer line on the press edge (F2 / F3)
    bool light = false;   // held; the flashlight toggles on the press edge (F / pad d-pad left; scripts: "light")
    bool grenade = false; // held; a sticky grenade is thrown on the press edge (Caps Lock / pad RB; scripts: "grenade")
    bool recenter = false;    // held; the orbit camera turns behind Lara on the press edge (Q / pad LS click; "recenter")
    bool fieldCamera = false; // held; the field camera view toggles on the press edge (T / pad d-pad down; "camera")
};

struct MarkupProfile;

// Lara's proxy shape, from property 1301 (0x766C50 PSCPF_ProxyShapeBlock_Apply).
struct ProxyTarget {
    float radius = 79.0139f, cylinder = 189.633f;
    vec3 offset{0};
    bool upright = true; // tilted blocks still use the standing capsule [I]
    static ProxyTarget block(float radius, float cylinder, vec3 offset, vec3 eulerDeg) {
        return {radius, cylinder, offset, std::abs(eulerDeg.x) + std::abs(eulerDeg.y) + std::abs(eulerDeg.z) < 0.5f};
    }
    void approach(const ProxyTarget& target, float dt); // 0x490E60 PlayerProxy_Resize
};

// ---- animations -------------------------------------------------------------------------------
// Lara's clips the controller uses (the full mapping table is in docs/GAMEPLAY.md).
struct AnimLibrary {
    scene::Skeleton skeleton;
    std::map<std::string, anim::Clip, std::less<>> clips; // by animation-list name
    // Hands (bones 55 and 80) relative to the root in the ledgeb_idle pose, model space; places the
    // root under a grabbed ledge.
    vec3 hangHandOffset{6.3f, -141.7f, 495.6f};
    // The free hang's hands (ledgeu_idle at t = 0): the hang without a wall under it (tru.exe 0x74F480 Ledge_ProbeBraceWall finds none, player +0xED4 = 1) plays the `ledgeu_*` clip set.
    vec3 hangFreeHandOffset{6.3f, -141.7f, 495.6f};
    // Lara data +0x6E4 - +0x252 (the probe ray's height against the ledge point), +0x6E6 (how far behind the ledge line it reaches); 0 = no probe (no free hang)
    float braceRayH = 0, braceRayBack = 0;
    // Hands relative to the root hanging from a horizontal pole (HPole_idleHangPerp at t = 0).
    vec3 poleHandOffset{-3.4f, 17.0f, 619.4f};
    vec3 poleParaHandOffset{-0.8f, -16.0f, 609.6f}; // hanging along the pole (hpole_IdleHangPara at t = 0)
    std::optional<ProxyTarget> runningJumpProxy;
    // Indexed by the query number in lara.drm chart property 541. Synthetic libraries can omit these.
    std::vector<std::shared_ptr<const MarkupProfile>> traversalQueries;
    const MarkupProfile* traversalQuery(size_t id) const {
        return id < traversalQueries.size() ? traversalQueries[id].get() : nullptr;
    }
    // lara.drm query profile 45 (decoded): the falling grab of a free-climb hold, Player::tryClimb's rule for which hold an air attach takes
    std::shared_ptr<const MarkupProfile> holdGrab;
    // lara.drm query profile 27 (decoded) and the surface clamps data +0xE50 / +0xE54: the hold-to-hold move (chart S568's c264 DropDownTargetSearch), Player::climb's rule for the next hold
    std::shared_ptr<const MarkupProfile> holdMove;
    vec2 holdSideClamp{0};
    std::map<std::string, uint16_t, std::less<>> criticalEndFrames;
    bool settleReleased(std::string_view clip, double time) const {
        auto it = criticalEndFrames.find(clip);
        return it != criticalEndFrames.end() && time * 30 >= it->second;
    }
    anim::HairRig hair; // Lara's hair particles + constraints (anim::decodeHair); empty = rigid hair
    // Weapons (index = Weapon): stats (loadWeapon) and Lara's clips from each weapon's DRM (weaponClipNames), kept in
    // `clips` as "<object>:<clip>" (the DRMs reuse names). Defaults keep synthetic libraries usable without them.
    std::array<WeaponDef, kWeaponCount> weapons{weaponDefaults(Weapon::Pistols), weaponDefaults(Weapon::Uzi),
                                                weaponDefaults(Weapon::Shotgun), weaponDefaults(Weapon::Speargun),
                                                weaponDefaults(Weapon::ThorHammer), weaponDefaults(Weapon::AssaultRifle),
                                                weaponDefaults(Weapon::Tranquilizer)};
    BikeTuning bike; // motorcycle.drm (loadBikeTuning); its riding clips are in `clips` as "motorcycle:<name>"
    GrenadeTuning grenade; // g_grenade_thrower + pr_grenade (loadGrenadeTuning); throw clip "g_grenade_thrower:combat_grenade_Throw1"
    GrappleTuning grapple; // g_grapple data (loadGrappleTuning): throw range, rope limits, bend pool
    AdrenalineTuning adrenaline; // Lara data +0x2C8..+0x31C (loadAdrenalineTuning): meter, drains, time scales
    IkTuning ik; // Lara data +0x5C8 limbLockCount limb locks, head look-at limits (loadIkTuning; Ik.hpp)
    DifficultyTable difficulty; // generalbank's (loadDifficulty): PLAYER TAILORING health / saving grab levels
    // Lara's HInfo markers (lara.drm model): id -> (segment, frame in it, R = Rx * Ry * Rz); weapons mount there.
    std::map<int, std::pair<int, glm::mat4>> markers;
    // Her death ragdoll (the outfit's ObjectBase +0x7C, physics::loadRagdoll: 15 bones, 55 kg) and each segment's bind
    // position (model space).
    std::optional<physics::RagdollDef> ragdoll;
    std::vector<vec3> bind;

    MeleeTuning melee; // Lara's attack records, melee target classes and hit windows (Melee.cpp)
    // lara.drm's anim patterns (object DTP +0x60, anim::animPatterns) by index, as script anim requests name them
    // (larabase 21 / 22: World::tickFlinch): the first animation's clip (empty when it is not in `clips`), rate, mode
    // (1 once, 2 loop), crossfade / start frames and the next request's crossfade override (0xFF none), 30 Hz frames.
    struct Pattern {
        std::string clip;
        float rate = 1;
        uint8_t mode = 1, blend = 0, start = 0, nextBlend = 0xFF;
    };
    std::vector<Pattern> patterns;
    const anim::Clip* find(std::string_view name) const;
    std::string_view nameOf(const anim::Clip* clip) const {
        if (clip)
            for (const auto& [name, value] : clips)
                if (&value == clip) return name;
        return {};
    }
    const anim::Clip* weaponClip(Weapon w, std::string_view name) const; // find("<object>:<name>")
    // Mean of the hand bones (55, 80) relative to the root segment in `clip` at `t` (model space, root
    // translation removed); nullopt without a full skeleton.
    std::optional<vec3> handsAt(const anim::Clip& clip, double t) const;
    // Bone `bone`'s position relative to the root in `clip` at `t` (model space, the root segment's own track included);
    // nullopt without that bone.
    std::optional<vec3> boneAt(const anim::Clip& clip, double t, size_t bone) const;
};
// Lara's script flinch overlay (World::tickFlinch; docs/GAMEPLAY.md "Script flinch overlay"). tru.exe: her upper-body
// chart (player data +0x12530 upperBodyChart_12530) in state S90 plays chart +0x488 scriptPattern (the pattern larabase 21 / 22 stored) on anim section 1;
// the section's weight +0xA4 steps toward its target +0xAC targetWeight by +0xA8 weightStep per 30 Hz frame.
struct FlinchState {
    bool playing = false; // the chart in S90 (else S0)
    uint32_t pattern = 0; // the last posted pattern (lara.drm anim pattern index; AnimLibrary::patterns)
    uint32_t playingPattern = 0; // the pattern S90's entry action (0x760530 PSCPF_PlayScriptUpperBodyAnim) started
    float weight = 0, target = 0, step = 0;
};
// Anim section 1's bone mask (lara.drm ObjectBase +0xC0 masks mask 1, globalaniminfo id 1; Wine: section +0xD8 runs
// {0, 0..13} {1, 14..106} {0, 107..152}).
inline constexpr int kUpperSectionFirst = 14, kUpperSectionLast = 106;
// World::ik(): the limb-lock passes of one tick (docs/GAMEPLAY.md "Animation layers and IK").
struct IkReport {
    bool feet = false, hands = false, look = false; // the pass ran (its gate held)
    FootPlant plant;                    // feet: floors found, what is left of the error, the pelvis drop
    std::array<float, 2> handBefore{}, handAfter{}; // left / right hand's distance from the ledge line, units
    glm::vec2 lookAngles{0};            // head yaw (+ = left) / pitch (+ = up) off the neck, radians
    float secondArm = 0;                // dual targeting: the angle her left arm was swung to the second target, radians
};
// The DICE stance (0..4 = B / L / LW / R / RW) a free-climb hold of markup type 16..20 puts Lara in (Climb.cpp).
uint8_t holdStance(uint8_t markupType);
// Names the controller requests; loadLaraAnims loads exactly these.
extern const std::vector<std::string_view> kLaraClipNames;
// Lara's clips in weapon w's DRM: aim grid, fire, reload, equip/unequip (+ shotgun pump, speargun submerged).
const std::vector<std::string_view>& weaponClipNames(Weapon w);
// How the original fades `to` in after `from`: crossfade length and start time (seconds) from lara.drm's
// anim requests. Player::play starts clips at startSeconds; World crossfades over blendSeconds.
struct ClipBlend { float blendSeconds; double startSeconds; };
ClipBlend clipBlend(std::string_view from, std::string_view to);
// Skeleton + kLaraClipNames clips from pc-w\<outfit>.drm, each weapon's weaponClipNames + stats. Throws
// cdc::FormatError / std::runtime_error.
// allClips: also every other clip of the outfit's anim list (--traversal chart: the chart requests any of them).
AnimLibrary loadLaraAnims(const cdc::BigfileSet& bigfile, const std::string& outfit = "lara", bool allClips = false);
// Replaces `lib`'s skeleton, hair rig and hand offsets with those of outfit DRM `drm` (pc-w\lara_*.drm). The
// outfits' clips are byte-identical to lara.drm's; their skeletons share its topology with other pivots
// (docs/GAMEPLAY.md "Outfits"). Throws std::runtime_error without a skeleton.
void rigOutfit(AnimLibrary& lib, const cdc::Drm& drm);
// Lara's hair simulation parameters (per 60 Hz tick; World's HairSim in play; cutscenes use cine::ChainCloth).
anim::HairParams laraHair();

// Segment-0 (root) translation of `clip` at unbounded time `t` seconds. Looping clips are unwrapped:
// each full cycle adds the cycle displacement, so root(t1) - root(t0) is the motion over [t0, t1]
// even across the loop seam. Non-looping clips clamp to [0, duration].
vec3 rootTranslation(const anim::Clip& clip, double t, bool loop);

// ---- player -----------------------------------------------------------------------------------
inline constexpr float kCameraRestPitch = -0.0225f; // tru.exe's rest pitch of the orbit camera (CameraState::pitch)
// Lara's push / pull of a gripped object (her PushPull state; docs/GAMEPLAY.md "Thor's gauntlets"). lara.drm player
// data +0xC7C pushVelocity / +0xC80 pushForce / +0xC84 pushImpulseMassScale / +0xC88 pushImpulseMax / +0xC8C pushForwardAngle / +0xC90 pullBackAngle / +0xC98 gripParam [O; tru.exe 0x74AC00 PushPull_StateUpdate, 0x73F390 PushPull_ApplyProxyImpulse, 0x6F1450 PushPull_PickStickDirection]: speed
// per unit of pull strength (units a 30 Hz frame), its momentum cap, the impulse per step per unit of mass and its cap, the
// stick arcs (degrees) that mean forward / back, the PushPull proxy's share of the object's mass.
inline constexpr float kPushSpeed = 23.704172f, kPushMomentum = 2054.3616f, kPushImpulsePerMass = 0.75853348f,
                       kPushImpulse = 142.22504f, kPushForwardArc = 60.0f, kPushBackArc = 30.0f, kPushProxyMass = 0.125f;
// The way a stick (x right, y forward of her facing) moves what she grips: 1 forward (within 30 degrees), -1 back
// (within 15 of straight back), 2 left, -2 right; 0 no input.
int pushWay(vec2 stick);
// The velocity her stick asks of a free body she grips, in her frame (x right, y forward), length = the stick's (at
// most 1) [O 0x6F1450 PushPull_PickStickDirection / 0x6F14B0 PushPull_StickToVelocity]: straight ahead inside the forward arc, straight back inside the back arc, and in
// between the forward direction turned toward the stick's side by 180 degrees x (angle - 30) / (165 - 30): a stick
// square to her facing (90) moves it 80 degrees off forward. 0 without input.
vec2 pushDirection(vec2 stick);
// She lets go when the body she grips gets away [I: ours measures her grip point's distance from her against these].
// tru.exe 0x73F900 PlayerSC_PushPull_MustDetach tests the PushPull proxy ([0xFAE504 g_PushPullProxyBody]) instead, which ours does not
// have: its velocity at the grip anchor (0x4D8EA0 PhysBody_LocalToWorldPoint / 0x4D8F70 PhysBody_GetPointVelocity: v + w x r) more than player data +0xCA0 attachPoint = 63.21 level
// or +0xCA4 pushDetachDistZ = 15.80 upward, its angular speed (0x4D8E70 PhysBody_GetAngularVelocity) more than +0xCB4 pushDetachRelSpeed = 0.3, each unless the gripped object's flag
// bit 21; or, always, the gripped object's axis nearest her tilted out of her frame (0x73FCD1..0x73FD95) past sin
// +0xCB0 markupDownhill = 25 degrees one way, +0xCA8 pushDetachHeading0 = 10 / +0xCAC pushDetachTiltPos = 25 the other (BUGS OU-PLY-016) [O decomp, lara.drm player data;
// I: the velocities taken per 30 Hz frame].
inline constexpr float kPushDetachLevel = 63.211128f, kPushDetachHeight = 15.802782f;
// Her push on a sliding body of `mass` with pull strength `strength` (1; the Thor scripts raise it while she grips)
// against a joint motor holding it with `brake` (impulse per step, 0 none): the velocity asked is `speed` units a
// 30 Hz frame = min(23.704 x strength, 2054.36 x strength / M), M = 0.125 x mass (the proxy), gained with at most
// `impulse` a 1/60 s step on the object = min(M x 0.7585, 142.225) x strength x mass / (mass + M), less the brake's
// share [I]; speed 0: it does not move (min(mass x 0.7585, 142.225) x strength <= brake [I]).
struct PushDrive { float speed = 0, impulse = 0; };
PushDrive pushDrive(float mass, float strength, float brake);
// An engagement record naming objects (`needs`) admits Lara only with one of them in her hands (`held`) or, empty-
// handed, among the objects she carries (tru.exe 0x6F3BB0 Player_FindCarriedObject: Thor's gauntlets and belt on the heavy mechanisms).
bool carriesNeeded(std::span<const std::string> needs, const std::string* held, const std::set<std::string>& carried);
enum class State {
    Idle, Walk, Run, Stop, Turn, JumpPrep, Jump, Fall, Land, Hang, Shimmy, ClimbUp,
    // water (tru.exe player states SwimSplashDownState, SwimTreadState, SwimState, SwimDiveInState,
    // SwimClimbOutState; RTTI)
    SwimSplash, SwimTread, SwimSurface, SwimDive, SwimUnder, Surfacing, SwimClimbOut,
    Dead, // death clip, no control; World respawns (Combat.cpp)
    // traversal (tru.exe CrouchState, RollState, SlopeSlideState; the rest are state-chart driven):
    // Beam = balance beam (markup 14), DropToHang = drop_to_ledgeb off an edge, HangJump = targeted
    // jump from a ledge/pole to another ledge/pole, PoleHang = hanging/swinging on a horizontal pole.
    Crouch, Roll, Slide, Beam, DropToHang, HangJump, PoleHang,
    Climb, // free climbing on climbable rock faces (DICE clips; src/game/Climb.cpp)
    Ladder, Perch, Pillar, // markup 9 ladders, 13 perches, 15 pillars (src/game/Traverse.cpp)
    GrappleThrow, GrappleSwing, // grapple attached: throw/jumpon clip, then pendulum on the rope (Grapple.cpp)
    Hit, // hit reaction clip once with root motion (ground or swimming), then Idle / the swim state (World::damageLara)
    RailSlide, // markup 8 rail slide (src/game/Traverse.cpp)
    GrapplePull, // mounted target: pull the object instead of swinging (Grapple.cpp)
    Vehicle,     // on the motorcycle: mounting, riding, dismounting; World drives her from the bike (Vehicle.cpp)
    GrappleRappel, // feet on a wall on the rope: rappel up/down, run along it (Grapple.cpp); climbNormal = the wall's
    // Interactions (World, docs/GAMEPLAY.md "Interactions"): Use = one in-place clip with the input locked (a switch's
    // Lara clip, a pickup, letting go of a block), then Idle; Block = gripping a push block (obj_block_* clips; the
    // block's motion carries her).
    Use, Block,
    WallHug, // back to the wall on a narrow ledge shelf (Wall_Hug_* clips; src/game/Traverse.cpp)
    WallJump, // chimney jump: feet on a wall after a jump at it, then the jump back off it (wall_jump_* clips; WallJump.cpp)
    SwimDodge, // under-water evasive dodge: one swim_submerged_dodge_* clip with its root motion (Player::swim)
    // Close combat and carried objects (src/game/Melee.cpp): Melee = one clip with its root motion and the input locked
    // (a kick, the thrall fatality, an enemy vault, an evasive roll, a hosted pick-up / put-down / throw / swing), then
    // Idle; Knocked = thrown off her feet (Hit_Thrown* / hitReact_thrown*, the landing, the get-up).
    Melee, Knocked,
};
std::string_view stateName(State s); // "unknown" past the last state

// Controller constants. Provenance ([O] observed / [I] inferred) is listed in docs/GAMEPLAY.md.
struct Tuning {
    // Lara's height: lara.drm player data +0x10. Collision capsule as tru.exe's standing Havok proxy (Wine, instance
    // +0x288: radius +0x65C 79.01, cylinder +0x660 189.63, centre 315.4 above the feet), so its top is 489.2; on the
    // ground our capsule's bottom is stepUp (the proxy's own bottom, 141.6, is above the 121-unit hearth it stops at).
    float radius = 79.01f, height = 512.0f, capsuleTop = 489.2f;
    float wallOffset = 100.0f; // root distance from a wall climbed / hung on (climb, ladders, grapple walls) [I]
    // Ground snap window. tru.exe (Wine, l3_main_bedroom): Lara runs up the 97..100-unit stair risers with the
    // root snapping to each step top; the 121-unit hearth edge blocks her. 110 lies between (GAMEPLAY.md Numbers).
    float stepUp = 110.0f, stepDown = 110.0f;
    // The floor rule of tru.exe's ground check 0x5DCE20 Instance_GroundCheck [O] (docs/GAMEPLAY.md "Slopes and slides"): a floor face
    // steeper than lara.drm player data short +0x100E maxWalkAngle = 52 degrees (normal z < cos 52) is too steep to stand on; a face
    // with a slide flag (collision::kClientSlide) is slid down from player data short +0x100C slideMinAngle = 28 degrees to 52.
    float minFloorNormalZ = 0.61566148f;       // cos 52 deg
    float slideMaxNormalZ = 0.88294759f;       // cos 28 deg
    // Slide speed on flagged faces [O: state group S814 props 0x204 / 0x205 / 0x1FE / 0x1FF, controller 0x73FF50 Player_AnimTargetWalkOntoSlope_Apply_guess]:
    // along the fall line, 35 units per 30 Hz frame up to 45 by the slope angle, approached at 5 (up) / 10 (down) per
    // frame^2 x the frame's time multiplier: at 60 Hz 2.5 / 5 (Wine, l2_junglehub: +1.25 per 60 Hz tick). The angle
    // range is 29..51 degrees [O-runtime: twelve 0x0004 faces of 28.4..48.3 degrees fit it within 0.03 units per
    // frame]. The controller (0x73FFC0 PlayerSC_Slide_Update, the 0x740036 / 0x740049 reads) seeds the angle range with player data 28 / 52,
    // then reads the state's props 0x192 / 0x193 into it (0x783F50 SCAgent_FindEnumNode / 0x784BF0 StateProp_GetFloat) [I: S814's give 29 / 51]; it decides no
    // slide entry or exit (the 28-degree bound is the ground check's: slideMaxNormalZ).
    float slideSpeedMin = 35.0f * 30.0f, slideSpeedMax = 45.0f * 30.0f;
    float slideAngleMin = 29.0f, slideAngleMax = 51.0f; // degrees
    float slideAccel = 2.5f * 900.0f, slideDecel = 5.0f * 900.0f;
    float slideEnterSpeed = 1.0f * 30.0f;      // while slope_transitionto plays (S818 props 0x204 = 0x205 = 1)
    float gravity = 5.72443f * 900.0f;         // units/s^2 (tru.exe: 5.72443 units per 30 Hz frame^2)
    // Jump take-offs measured in tru.exe under Wine (Instance +0x2A0 velocity, units per 30 Hz frame x 30):
    // standing 48.04 up; standing with the stick 49.97 up + 40.00 along it; running (or the stick behind her:
    // she turns round) 42.53 up + 65.83 forward. Delays from the press: 359 / 290 / 109 ms (GAMEPLAY.md Numbers).
    float jumpVz = 1441.2f, standMoveJumpVz = 1499.1f, standJumpSpeed = 1200.0f; // units/s
    float runJumpVz = 1275.9f, runJumpSpeed = 1974.9f;                          // units/s
    // A free jump's brake (Player::airBrake; jump query +0x74 airBrakeStickLimit / +0x68 airBrakeScale of the ground and hang jump queries [O-data]): the
    // stick more than 0.2 back of her heading scales the take-off's horizontal velocity, by up to 0.6 straight back.
    float airBrakeStick = -0.2f, airBrake = 0.6f;
    // The jump with the stick (chart S245 / S247, query q43). tru.exe under Wine [O-runtime, docs/REFERENCE_COMPARISON.md
    // "Jump timing"]: she leaves the ground 8 frames after the state begins (250..267 ms in three traces), carried along
    // the stick meanwhile (128 from rest), turning onto it at ~20 rad/s (2.98 rad in 0.15 s, screens/stairs/j_57.txt).
    // Ours moves her by ng_run_start's root motion (135 in those frames) [I: what S245's request 213 plays is not
    // decoded]. A Jump with the stick under full (the walk) within `stickJumpLeadFrames` of the run's start is still
    // this jump (chart T56 on S64: !cond 0x14 = 3 frames, !cond 0x191 = 404 [O-data]); at full stick, or later, the
    // running one (tru.exe under Wine: W, which walks, then Jump 15 ms after her run state began gave the stick jump;
    // the Up arrow then Jump 16 ms after it the running jump, w-GapsB10/s2/j1.txt).
    float stickJumpFrames = 8.0f, stickJumpTurn = 20.0f, stickJumpLeadFrames = 3.0f;
    float turnRate = 6.0f;                     // rad/s
    float runTurnRate = 1.755f, sprintTurnRate = 1.835f; // rad/s in the run / sprint loops [O Wine, l4_temple]
    float runStopFrames = 15.0f; // frames in the run loop before letting go plays ng_running_stop (chart variable 374)
    float grabReach = 60.0f, grabWindow = 40.0f; // hand-to-ledge horizontal / vertical tolerance
    // Grab only while -13 <= zVel <= 9 units/frame * 5.72443 (30 Hz): player data bytes +0x834 grabMaxVz / +0x833 grabMinVz (0x759260 WallJump_Anticipate)
    float grabMinVz = -13 * 5.72443f * 30.0f, grabMaxVz = 9 * 5.72443f * 30.0f; // units/s
    // Saving grab ("TIME FOR SAVING GRABS"): a ledge or hold caught after coming down more than badAttachJump (a jump)
    // / badAttachFall (a fall) from where the flight began (Player::badAttach) is held one handed (ledgeb_bad_attach_M)
    // for this long; Interact pulls her up (ledgeb_bad_attach_recover), else she falls.
    // DifficultyTable::savingGrabSeconds by Tailoring::savingGrab (World::setTailoring).
    float savingGrabSeconds = 50 / 30.0f;
    float badAttachJump = 711.13f, badAttachFall = 1280.03f; // lara.drm jump query records +0xC4 fallRecord -> +0xC [O-data]
    // Input timing (ButtonTime): a press stays usable this long [I: one 30 Hz chart frame; used by the saving grab's
    // Interact]; a hold counts as long past Lara data +0x6E2 holdFrames = 15 frames [O].
    float pressBuffer = 1.0f / 30.0f, holdLongFrames = 15.0f;
    // Water test box (0x710A20 Player_FindWaterVolume): half extents player data shorts +0xC3E waterProbeHalfXY (x, y) / +0xC40 waterProbeHalfZ (z), centred
    // +0xC42 waterProbeCentreZ above the feet; overlapping a water volume puts Lara in it.
    vec3 waterProbeHalf{221.0f, 221.0f, 572.0f};
    float waterProbeCenterZ = 320.0f;
    // Swimming, surface and under water (tru.exe, Wine, l2_cliffclimb sea): 44.95 units per 30 Hz frame at full
    // stick. tru.exe 0x755A00 PSCAF_AnalogLocomotionVelocity_Update ramps the swim speed (player globals +0x8E8 swimSpeed) at the state's accel / decel properties
    // 0x1FE / 0x1FF and pulls the velocity a quarter of the way to heading x that speed every 30 Hz frame (player data
    // +0x240 turnRate = 0.25, Player::swim); accel / decel are fitted to the Wine ramps through that lag (units/s^2): from rest
    // 1.1 / 10.4 / 36.5 / 44.6 a frame at 0.05 / 0.2 / 0.5 / 0.87 s (tru.exe 0.54 / 8.3 / 33.1 / 44.3), after the
    // release 22.1 a frame at 0.18 s (tru.exe 21.6).
    float swimSpeed = 1348.6f, swimAccel = 2800.0f, swimDecel = 7000.0f;
    // Sprint (Shift held) swims 1.2x as fast, surface and under water: 53.94 vs 44.95 units per 30 Hz frame (tru.exe,
    // Wine, l2_cliffclimb sea; player +0x2A0 velocity), on the run sprint's stamina (sprintSeconds, sprintResume).
    float swimSprintFactor = 1.2f;
    // Water at least this deep (surface - floor) is swum, shallower walked: lara.drm player data +0xAE depthClass1 / +0xB0 depthClass2 = 391, the
    // classes of tru.exe 0x5D3860 Water_GetDepthClass (< +0xAC wadeDepth 154: 0x200, < 391: 0x100 wading, then 0x40 surface / 0x20 / 0x10 swimming).
    float swimDepth = 391.0f;
    float wadeDepth = 154.0f;   // +0xAC: water this deep up to swimDepth is waded (class 0x100), shallower walked (0x200)
    float diveDepth = 948.0f;   // +0xB2: the surface dive needs water this deep (depth class 0x325, tru.exe 0x764340 PSCCF_WaterDepthClass)
    float swimRadius = 100.0f;  // sphere around the swimming root
    // Root under the wave surface treading / swimming at the surface (tru.exe, Wine, l2_cliffclimb sea: z fits
    // player+0x8E0 waterTop top + the 0x69DA80 Water_GetWaveHeight waves - 44.1 at rms < 1 in both states).
    float swimSurfaceDepth = 44.1f;
    // Water entry from the air (docs/GAMEPLAY.md "Water entry"; tru.exe under Wine, l2_cliffclimb sea, 2026-11-15,
    // openunderworld-work/waterentry-wine). She goes in once her root is under the volume's top (0x5D77E0 Water_ClassifyInstanceDepth classes the
    // depth against the volume's +0x58 top, without the waves), keeps her velocity without gravity, and every 60 Hz
    // frame it shrinks by 0.875 (= 1 - waterDrag x timeMult, timeMult = 30 dt; all three axes, measured 0.8750) and
    // moves her by its trapezoid. On top of that the chart's state actions move her root [O 0x8B1550 kLaraChartActionTable_Swim action table]:
    // - action 1302 (0x75DC20 PSCAF_SinkToWaterDepth_Update) pushes her down while she is over the wave surface by at most prop 1307 x timeMult;
    // - action 1301 (0x76D710 PSCAF_FloatAtWaterSurface_Update) takes her to the wave surface - swimSurfaceDepth, rising at most prop 1307 x timeMult,
    //   sinking at most player data float +0xEC maxSurfaceDescent (-6.5) x 3.1605 / timeMult.
    // The jump / fall entry (S102 > S104, swim_jump_land) runs both with prop 1307 = 30; the swan-dive entry (S105,
    // swim_swan_land) only 1302 with 1307 = -100 and no surface target: she sinks swanSink a 30 Hz frame for
    // swanSinkSeconds [O-runtime: 0.20..0.22 s in two dives; the stop's rule is not decoded], plus the clip's root.
    // Both clips play from their first frame for their whole length (S104 lasted 1.0995 s, S105 1.033 s).
    float waterDrag = 0.25f, splashRise = 30.0f, splashSinkCap = 6.5f * 3.1605f, swanSink = 100.0f;
    float swanSinkSeconds = 0.2f;
    float crouchHeight = 260.0f; // capsule while crouched/rolling: player data +0x14
    float slideMinNormalZ = 0.3f; // [I] too-steep floors down to this are slid down (g sin theta), steeper ones fallen past
    float beamAttach = 30.0f;   // root within this of a balance beam (x/y, and z) gets on it
    float poleReach = 60.0f;    // hands to pole axis, horizontal
    // Pole hands (pole pose) may be this far above the axis when caught: Hpole_perp_attach_M starts with the hands
    // 138 below the pole pose (481 vs 619 above the root), so the root sinks 138 onto the hang.
    float poleGrabAbove = 138.0f;
    float hangJumpApex = 60.0f;  // hang jumps above their take-off arc rise this far above the higher end
    float poleFlingReach = 1800.0f; // pole flings: the farthest pole or ledge ahead they fly onto (Player::poleFling)
    // Take-off vertical speed of targeted hang jumps: lara.drm queries q10 (up) / q7, q8 (sides) / q9 (back), units
    // per 30 Hz frame x 30 (docs/GAMEPLAY.md "Hang jumps").
    float hangJumpUpVz = 75.85f * 30, hangJumpSideVz = 34.77f * 30, hangJumpBackVz = 42.54f * 30;
    // Free leaps off a hang (no target), launched when the take-off clip ends (tru.exe under Wine, l3_main_bedroom
    // ledge 973): back 53.73 out + 34.77 up, sideways 70.80 + 34.77 (units per 30 Hz frame x 30).
    float hangLeapBack = 53.73f * 30, hangLeapSide = 70.80f * 30, hangLeapVz = 34.77f * 30;
    // Jumps off a ladder to the side or back (lara.drm query q22, the ladder jump group's): 47.41 that way + 60.05 up
    // (units per 30 Hz frame x 30).
    float ladderJumpOut = 47.41f * 30, ladderJumpVz = 60.05f * 30;
    // Jumps off the wall hug (lara.drm query q68, the in-air group S275's: 74.32 that way + 42.54 up a 30 Hz frame) and
    // its twist jump up (q55: 50.82 straight up), x 30 (Traverse.cpp Player::wallHugJump).
    float wallHugJumpOut = 74.32f * 30, wallHugJumpVz = 42.54f * 30, wallHugTwistVz = 50.82f * 30;
    // Chimney / wall jumps (WallJump.cpp; lara.drm player data +0x820..+0x843 read by tru.exe 0x7594C0 WallJump_Probe / 0x758F70 WallJump_AcceptWallFace /
    // 0x758BB0 WallJump_ComputeAttachTarget / 0x7660D0 PSCCF_WallJumpAllowed [O]): she plants her feet on a wall her jump meets within `wallJumpLook` 30 Hz frames while
    // -byte +0x834 grabMaxVz x g <= zVel <= byte +0x833 grabMinVz x g (g = 5.72443 a frame); the wall at most +0x831 wallJumpMaxTilt degrees off vertical,
    // her velocity within +0x830 wallJumpVelAngle and her heading within +0x832 wallJumpHeadingAngle degrees of square to it; two rays from the pelvis, +0x824
    // over and +0x828 wallJumpRayBelow under it, must both meet it; no floor within +0x82C wallJumpA under her; the wall within +0x838 wallJumpB of where the
    // jump began; she holds on +0x83C wallJumpHoldTime out of it. At most byte +0x843 maxWallJumps jumps back in a row (chart cond 0x21C). She lets go
    // after chart variable 208 = 12 frames in wall_jump_idle [O-data; the 30 Hz unit I]. The jump back is query q12:
    // 46.81 along the wall's normal + 77.27 up a 30 Hz frame.
    float wallJumpMinVz = -13 * 5.72443f * 30.0f, wallJumpMaxVz = 9 * 5.72443f * 30.0f; // units/s
    float wallJumpLook = 3.0f, wallJumpHigh = 63.0f, wallJumpLow = -158.0f, wallJumpFloor = 31.0f;
    float wallJumpSlope = 7.0f, wallJumpVelCone = 45.0f, wallJumpFaceCone = 65.0f; // degrees
    float wallJumpReach = 951.3275f, wallJumpStandoff = 110.0f;
    int wallJumpMax = 5;
    float wallJumpHold = 12.0f / 30.0f;
    float wallJumpOut = 46.80764f * 30, wallJumpVz = 77.269615f * 30;
    // Sprint (Shift / LB held while running; tru.exe under Wine, l4_trailstart): sprint_loop for 9.5..9.9 s, then
    // ng_sprint_to_exhaust + ng_run_exhaust (no refill while they play); a sprint resumes once 0.9 s is refilled
    // (Shift held throughout: ~2.2 s running, 0.9 s sprinting). Refill = 1 s per second: 4 s off -> 4.1 s sprint.
    float sprintSeconds = 9.7f, sprintResume = 0.9f;
    // Landings (lara.drm chart S1275, Player::land): a fall of chart variable 344 or more lands in the stumble when the
    // stick is pushed, 346 or more in the hard landing; Crouch pressed inside variable 347 frames of a landing still
    // rolls [O-data].
    float landStumbleFall = 632.111f, landHardFall = 1264.223f, landRollFrames = 4.0f;
    float landCrouchTime = 0.36f; // s into the plain landing Crouch held (no stick) crouches [O Wine: 0.35..0.61 s; the clip's critical section]
    // Hand over hand faster with Interact (chart S441 / S442 ledge, S1057 ladder): a press within this many frames of
    // the end of its clip (cond 0xD7 AnimFramesRemaining_AtMost: T621 / T624 8; T1809 chart variable 193 = 10) is
    // queued and starts the fast move again when the clip ends (transition flags 1 | 4); the ladder's needs more than
    // chart variable 194 = 4 rungs to the top [O-data].
    float hustleQueueFrames = 8.0f, ladderFastQueueFrames = 10.0f;
    int ladderFastRungs = 4;
};
Tuning defaultTuning();

enum class GrappleKind : uint8_t { Ceiling, Wall, Post, Mounted };

// One button's timing, as tru.exe's player chart reads an input action (0x7607C0 PSCCF_Button, conditions 0x65..0x6D; the compare
// modes of its table 0x7609C0 PSCCF_InputActionState_CompareJumpTable): down (> 0), up (< 0), pressed this frame (== 1), released this frame (== -1) and held
// longer than Lara data +0x6E2 holdFrames = 15 frames [O]. Ours keeps the time since the last change in seconds, and a press that
// nothing has acted on yet for Tuning::pressBuffer (`buffer`, ours [I]: tru.exe flags a press for one frame only).
struct ButtonTime {
    bool down = false, edge = false; // edge: it changed this tick
    float time = 0;                  // seconds since it last changed (0 on the edge tick)
    float buffer = 0;                // seconds left of a press not acted on yet
    bool pressed() const { return down && edge; }
    bool released() const { return !down && edge; }
    float heldFrames() const { return down ? time * 30.0f : 0.0f; } // 30 Hz frames it has been down
    bool heldLong(float frames) const { return heldFrames() > frames; }
    bool buffered() const { return buffer > 0; }
    void take() { buffer = 0; } // the buffered press was acted on
    void update(bool now, float dt, float window) {
        edge = now != down;
        time = edge ? 0.0f : time + dt;
        down = now;
        buffer = pressed() ? window : std::max(0.0f, buffer - dt);
    }
    void hold() { down = true, edge = false, time = 0, buffer = 0; } // as held: no press edge on the next tick
};
// The buttons the player controller times (Player::tick): tru.exe virtual buttons 3 / 0 / 2 / 1.
struct Buttons {
    ButtonTime jump, interact, drop, grapple;
    void hold() { jump.hold(), interact.hold(), drop.hold(), grapple.hold(); }
};

struct PlayerState {
    State state = State::Idle;
    vec3 pos{0};    // root = feet; swimming: the swim clips' root (water surface while treading, body centre under water)
    float yaw = 0;  // heading: forward = (cos yaw, sin yaw, 0)
    vec3 vel{0};    // air velocity, units/s
    float swimSpeed = -1; // the swim speed the velocity is pulled to (tru.exe player globals +0x8E8); < 0: from vel
    std::string clip;
    double clipTime = 0; // unbounded for looping clips (anim time = fmod(clipTime, duration))
    // Where `clip` last (re)started on its own clock (a request's lead is negative) and a count of those starts:
    // the animation-event window of a clip's first tick runs from its start (tru.exe 0x43CC10 AnimLayer_AdvanceAndFireEvents -> 0x5B26C0 AnimEvent_FireRecordsInWindow fires the
    // events of frames in [time before, time after) of each advance; nothing in the lead before frame 0).
    double clipStart = 0;
    uint32_t clipSerial = 0;
    float clipRate = 1;
    bool loop = true;
    // Blend space: `clip` is the first clip of a multi-clip lara.drm anim request (hurdles: obstacle height / depth);
    // `clipMix` is the other, weighted `mix`, phase-synced; root motion is blended the same way. Empty = single clip.
    std::string clipMix;
    float mix = 0;
    // The anim layer blend (anim::layerBlendWeights, tru.exe layer +0xF9 blendType / +0x8C blendX / +0x90 blendY / +0x84 subLayerWeights):
    // `clip` is sub-layer 0, `blendClips` the pattern's further anims, `blendWeights` one weight per sub-layer (`clip`
    // first), rewritten every tick from the chart's parameters. Empty = `clip` alone.
    std::vector<std::string> blendClips;
    std::vector<float> blendWeights;
    // `clip` reflected left / right (lara.drm anim request +0x20 flags bit 0x80, e.g. request 979 = ledgeb_jump_right mirrored:
    // the jump left; 1009 is the unmirrored one). The pose and the root motion's X are mirrored (tru.exe 0x441FB0 AnimLayer_StartClip,
    // reached from 0x4428A0 AnimLayer_PlayPattern).
    bool mirror = false;
    // Obstacle move in progress (State::ClimbUp hurdle_* clips, Player::tryHurdle / tryHurdleDown): what follows the
    // attach clip, its blend weight and pair (over: the long clips; onto the far side: 65 / 100 cm deep), the
    // obstacle's top edge on her side and outward normal (toward where she came from), its height above her start,
    // the floor z she ends on, and for onto-the-far-side the ledge she ends hanging from.
    struct Hurdle {
        enum Next : uint8_t { Onto, Over, ToLedge, Down } next = Onto;
        float mix = 0;
        bool alt = false;
        bool draw = false; // low (no attach clip): drawn onto the ledge point + 86.94 over the clip (anim target 0x273)
        vec2 drawOff{0};   // that correction, spread over the clip
        vec3 edge{0};
        vec2 out{0};
        float h = 0, endZ = 0;
        int farLedge = -1, farSeg = 0;
        float farT = 0, farSide = 1;
    } hurdle;
    // attached markup (index into collision().markup): ledge while hanging, balance beam, pole; while a
    // HangJump flies, the target. Segment, position along it, and side: ledges/poles = which side of the
    // polyline Lara hangs on, beams = walking direction (+1 along the points).
    int ledge = -1, ledgeSeg = 0;
    float ledgeT = 0;     // distance from the segment start
    float ledgeSide = 1;
    bool polePara = false; // PoleHang: hanging along the pole (facing polyline direction * ledgeSide), else across it
    bool runJump = false; // JumpPrep: take-off from a run
    float regrabCooldown = 0;
    float takeOffWait = 0; // seconds of ladder anticipation; PoleHang: queued release phase in the swing loop
    float savingGrab = 0; // Hang: seconds left of a saving grab (one hand); 0 = a firm hang
    int water = -1;  // swimming: index of the water markup (type 10) in collision().markup
    float pitch = 0; // under water: swim direction pitch, rad (+ = up); the model is pitched by it
    float roll = 0;  // on the motorcycle: its roll, rad (+ = left side down); the model is rolled by it
    float flight = 0; // HangJump: seconds left until the target is reached
    // Grapple one-shots on the upper body (Player::grappleUpper): seconds since the hook left her hand (the recoil) and
    // since she let go of the rope (lara_unequip); -1 = not playing.
    float grappleRecoil = -1, grappleUnequip = -1;
    float fallStartZ = 0; // z when Lara last became airborne (tru.exe player +0x6DC, set on FallState entry 0x75C550 PSCAF_FallExit_StoreFallStartZ)
    float fallHeight = 0; // set by land(): fallStartZ - pos.z; 0 on every other tick
    // Free climbing (State::Climb): the hold she is at (CollisionMesh::markup index, -1 = not on a wall), its hand stance
    // (0..4 = DICE B / L / LW / R / RW, markup type - 16) and the rock's outward normal there. climbWarp: an attach /
    // hold-to-hold / step-off clip is carrying her from climbFrom (heading climbYawFrom) to climbTo (climbYawTo); the
    // ladder climb-off clips use climbFrom / climbTo too.
    int32_t climbHold = -1;
    uint8_t climbStance = 0;
    bool climbWarp = false;
    vec3 climbNormal{0};
    vec3 climbFrom{0}, climbTo{0};
    float climbYawFrom = 0, climbYawTo = 0;
    // Grapple (State::GrappleThrow/Swing/Pull/Rappel): anchor intro unique id, world anchor, rope length at hand (root + 400)
    // along the rope: anchor -> bends -> hand. The rope wraps round geometry as the original's (Grapple.cpp
    // wrapRope): ropeBend[0..ropeBends) are its bends from the anchor side (the last one is the pivot she swings on),
    // ropeBendClear[i] the ticks bend i's straight-through path has been clear (it slides off 15 more per tick).
    // Hanging free (State::GrappleSwing) the swing drive keeps its timers in fields the rope states do not use
    // otherwise: `flight` = seconds the drive stays on after the stick left her facing's axis (tru.exe 0xFAE3E4 g_GrappleSwingFlightA /
    // 0xFAE3E8 g_GrappleSwingFlightB against player data +0x9D8 swingDriveHoldFrames), `savingGrab` = seconds the stick has been held back (0xFAE3E0 g_GrappleSwingSavingGrab, +0x9DC swingStopFrames),
    // `wallTime` = seconds she has been turning on the rope (0xFAE3D8 g_GrappleSwingWallTime, +0x9FC ropeTurnTime).
    int32_t grappleUid = 0;
    // The throw already has an aim target. Query 0x17C reads the rope's
    // target handle, populated only when the hook hits (0x6996A1).
    int32_t grappleContact() const { return state == State::GrappleThrow ? 0 : grappleUid; }
    vec3 grappleAnchor{0};
    vec3 grappleHitOffset{0}; // impact relative to the sight feature in its unit's bind pose
    uint32_t wallDriveTicks = 0; // 0 unarmed, 1 + ticks since passing the outward wall-run threshold
    float ropeLength = 0, previousRope = 0;
    GrappleKind grappleKind = GrappleKind::Ceiling;
    struct PullStroke {
        int ticks = 0, slow = 0; // ticks since S423 entry, consecutive ticks below rest speed
        float pitch = 0, effort = 0; // animation layer +0x8C / +0x90
        float carrierSpeed = 0; // units per 30 Hz frame from the last physics step
    } stroke;
    void blendGrapplePull();
    float ropeMax = 0; // the target's longest rope (GrappleTarget::rope), 0 = g_grapple's
    uint8_t ropeBends = 0;
    std::array<vec3, kRopeBends> ropeBend{};
    std::array<uint8_t, kRopeBends> ropeBendClear{};
    // The object whose collision bend i touched (0: the terrain) and the bend in that object's first collider frame:
    // the bend rides the object (tru.exe 0x6C5490 GrappleRope_WrapBends reads each bend back from its body, 0x4D8D90 RigidBody_GetPosition; 0x699A50 RopeBend_CreateBody / 0x6B3570 RopeBend_UpdateAndRepin hold
    // the bend body to the touched instance's body by a type-11 joint at the bend, 0x4E1260 Joint_BindBodies).
    std::array<int32_t, kRopeBends> ropeBendOn{};
    std::array<vec3, kRopeBends> ropeBendLocal{};
    float sprintUsed = 0; // sprint stamina spent, seconds (Tuning::sprintSeconds)
    float runTime = 0;    // Run: seconds in the run loop ng_run (the chart's state time of S65)
    // Carrying a portable that encumbers her (PortableDef::encumbers; World sets it every tick): the
    // portable_encumbered_* walk instead of the ground locomotion (Player::encumberedMove, Melee.cpp).
    bool encumbered = false;
    Buttons buttons; // input timing (Player::tick)
    int droppedPole = -1; // Fall: the pole (markup index) she let go of with Drop; not caught again in that fall
    float fallStall = 0;  // Fall: seconds held up in place with no floor under her root (Player::airMove)
    float runOffHold = 0; // Run: seconds left of the run-off hold over an edge with a ledge (Player::groundMove)
    float landTime = 0;   // Land: seconds since she landed (the chart's state time of the landing group S1276)
    float prepTime = 0;   // JumpPrep: seconds since the take-off state began
    float prepRun = 0;    // JumpPrep: horizontal distance run since the running take-off began (the jump press)
    bool prepInPlace = false; // JumpPrep off a balance beam: no run-up, the stick is read when the take-off clip ends
    bool beamStopped = false; // a beam sprint ended at the beam's end: the stick along is ignored until it is released (Wine s19_sprint: she stands there with Left held)
    bool fastAgain = false; // a press queued for the end of the playing fast move (ledge hustle, ladder_climb_up_fast)
    float pullWait = -1;  // Hang: seconds since Jump was pressed with a top to climb onto (chart S439); -1 = not waiting
    // Chimney jumps (WallJump.cpp). jumpStart: where the current jump took off (tru.exe's jump query +0x40, player state
    // +0x9C0 jumpQueryState); jumpTime: seconds of free flight in State::Jump (gives the wall test the launch speed); jumpAimed: the
    // ground jump was aimed at markup (a ledge, a landing: no wall jump, chart cond 0x262 = 0). wallJumps: jumps back
    // off a wall since she last stood, hung or fell (tru.exe chart context +0x4EC wallJumpCount). wallTime: seconds in State::WallJump.
    // On the wall climbNormal is its outward normal and climbFrom / climbTo / climbYawFrom / climbYawTo the attach blend.
    // jumpLedge (jumpFromLedge): the ledge point she hung at when the jumps began; the wall jumps' query does not go
    // back to that ledge (tru.exe keeps the markup she was attached to through the jump, player state +0xA84 jumpQuery) [I].
    vec3 jumpStart{0};
    float jumpTime = 0;
    bool jumpAimed = false;
    uint8_t wallJumps = 0;
    float wallTime = 0;
    vec3 jumpLedge{0};
    bool jumpFromLedge = false;
    // Player::airBrake: the free jump's horizontal take-off velocity and the stick's forward part against her heading
    // then (tru.exe chart context +0x430 jumpVel0 / +0x420 jumpStick0, stored on entering the flight by 0x73ECE0 PlayerChart_AirSteerEnter).
    vec2 jumpVel0{0};
    float jumpStick0 = 0;
    // An aimed ground jump's markup target (tru.exe player +0xA64 jumpTargetMarkup / +0xA68 jumpTargetParam; the flight time left +0x77C jumpTimeLeft), which the
    // flight re-aims at every frame (Player::reaimJump, 0x73EDC0 Player_ReaimJumpToTarget): the markup (-1 none), its segment, the point along
    // it, the hang side, a perch (landed on: the point itself) and the seconds left.
    int aimMarkup = -1, aimSeg = 0;
    float aimT = 0, aimSide = 1, aimLeft = 0;
    bool aimPerch = false;
    // The aimed jump's result flags (player +0xAC0 jumpTargetFlags, the query's +0x9C record; bit 2 close) and target type (+0xA80 jumpTargetType, the
    // ledge class). A class-2 wall jump settles on the lip (S524).
    uint16_t aimFlags = 0;
    int8_t aimClass = 0;
    // The jump query in effect (tru.exe player +0xA84): the last one a state ran, kept until another runs (Wine: the
    // run sets q56 every frame, a standing jump q2, idle and a fall from rest keep it). Its record's three heights rule
    // the next landing's fall damage (Health::fallHeights). Ours sets it at the jumps it models: the ground jumps (q2,
    // q43, q1), the run (q56) and the hang jumps (q7 / q8 right / left, q9 back, q10 up); 0 = none (player data).
    uint8_t jumpQuery = 0;
    // Off balance on a balance beam (Player::beam). `build`: 30 Hz frames the stick has been held across the beam
    // (ours [I]: the escalation into the about-to-fall state). `aboutFall`: the about-to-fall state (chart S895 / S896,
    // bbeam_aboutfall_*) runs tru.exe's balance controller (chart context +0x358 balanceController: enter 0x742330 BalanceController_Enter, update 0x742770 BalanceController_Update, exit
    // 0x72A5E0 BalanceController_Exit; lara.drm objdata +0xF88 beamBalanceTuning tuning), all in 30 Hz frames: grace (+0x24), unbalanced (+0x1C) / balanced
    // (+0x20) / not-improving (+0x28) / full-lean (+0x18) times, its clock (+0xC), the stick-wiggle filter (last
    // flip +0x54, mean period +0x58, last direction +0x68 and its stick angle +0x50), the held stick heading (+0x5C),
    // the signed lean `blend` (+0x44, < 0 = left) and its target weight `lean`, the side (+0x60: 1 left, 2 right) and the
    // fall flag (+0x65, condition 0x200).
    struct Balance {
        float build = 0;
        bool aboutFall = false;
        float grace = 0, unbal = 0, bal = 0, notImprove = 0, full = 0, clock = 0, lastFlip = 0, period = 0;
        float ref = 0, stickYaw = 0, blend = 0, lean = 0;
        int8_t side = 0, osc = 0;
        bool fall = false;
    } balance;
};

// The rope's pivot (its last bend, else the anchor) and its length from the anchor to the pivot along the bends.
vec3 ropePivot(const PlayerState& s);
bool grappleBeyondEdge(vec3 feet, vec3 pivot, vec3 edgeNormal);
float ropeBentLength(const PlayerState& s);
// Slack in the rope between her hand and its pivot (0 = taut), and the rope as drawn: hand -> bends -> hook with the slack hanging and a decaying wave
// (docs/GAMEPLAY.md "Grapple rope look"). `path` is the polyline, at most maxPoints points come back.
float ropeSlack(const PlayerState& s);
std::vector<vec3> ropeCurve(std::span<const vec3> path, float slack, float waveAmp, float waveAge, size_t maxPoints);
// What lies past ledge point q for a hurdle along f (tru.exe 0x73DFF0 Hurdle_ClassifyPastLedge's class, player +0x6C hurdleClass): -1 blocked, 0 over,
// 1 onto, 2 onto the far side into a hang (Player.cpp hurdleClass; the flair classes 3..5 are not modelled).
int hurdlePastClass(const collision::CollisionMesh& col, vec3 q, vec2 f);
// A ladder's (markup 9) outward direction from its wall, flat; zero without a third point (Traverse.cpp).
vec3 ladderOut(const collision::Markup& m);

// A lara.drm markup-query class record's test and entry (tru.exe 0x729540 MarkupQueryClass_EvalEntries / 0x729420 MarkupQuery_TestEntry / 0x728F00 MarkupQuery_EvalEntryTests): a test {kind, point
// sources a1 / a2, flags: bit 0 the value given, bit 1 negated, bit 2 active, value}; an entry {flags: 0x10 candidate
// type gate (0x01 the list excludes), 0x04 attached type gate (0x08 excludes), 0x02 active; type / attach lists, tests,
// the flag bits it sets on a candidate that passes (`bits`: bit n of word n >> 4 at candidate +0xA0)} [O: decomp].
struct MarkupTest { uint8_t kind, a1, a2, flags; float value; };
struct MarkupEntry {
    uint8_t flags;
    std::span<const uint8_t> types, attach;
    std::span<const MarkupTest> tests;
    std::span<const uint16_t> bits = {};
    // +0 / +4 / +8: the entry's point offset in her model frame (x, y, z): 0x728F00 MarkupQuery_EvalEntryTests's point source 5 is her root plus
    // it turned by her rotation (0x729420 MarkupQuery_TestEntry takes it while the query's own +0x90 queryOffset offset is zero, as 0x716220 MarkupQuery_InitState leaves it)
    vec3 offset{0};
};
// One lara.drm query profile (object data +0xDE4 queryProfiles count, +0xDE8 queryProfileCount {id, record}; tru.exe 0x6F1950 Player_GetQueryProfile) decoded for the
// data-driven markup search 0x7296C0 Player_MarkupSearch (chart/Ground.cpp decodeProfile -> Player::markupSearch). Fields as 0x771830 JumpQuery_BuildArc /
// 0x76FFC0 JumpQuery_ComputeVelocity / 0x724F50 JumpQuery_GetHeading / 0x7296C0 Player_MarkupSearch read them [O: decomp, lara.drm records].
struct MarkupProfile {
    int id = -1;
    uint32_t base = 0;            // +0xCC: the query's base point source (0 her root or bone +0xC8, 1 the attach point, ...)
    int bone = 0;                 // +0xC8 low byte: the bone over the root (0 none)
    vec3 offset{0};               // +0x58 offsetUp up, +0x5C offsetForward along -model Y (her facing), +0x60 offsetSide along model X
    float lead = 0;               // +0xD0 > 0: the start led by that many frames of the carrier's velocity (markupSearch)
    bool fixedVelocity = false;   // record +0 bit 0 and +4 mode 0: the velocity is +0x08..+0x10 itself
    uint32_t velocityMode = 0;    // +4 (0x76FFC0 JumpQuery_ComputeVelocity: 1 the query object's, 2 a bone's motion, 3 her own, 4 the stick's)
    vec3 velocity{0};             // +0x08..+0x10: model (x, along the heading, up), a 30 Hz frame
    uint32_t heading = 0;         // +0xA0: the heading source (0x724F50 JumpQuery_GetHeading)
    float snap[3] = {0, 0, 0};    // +0xAC / +0xB0 / +0xB4: 0x724F50 JumpQuery_GetHeading's snaps to her yaw (degrees)
    float minT = 0, coneDeg = 0;  // +0x20 (frames), +0x24
    int minDist = 0;              // +0x28 (short)
    // the ledge markup-class record's (Lara data +0x584 ledgeClassRecord, 0x5D5930 Player_GetLedgeMarkupClassRecord) short +0x9E cornerZone: how near a segment end a candidate
    // must lie for the corner tests 0x737B30 Markup_FindCornerNeighbourSegment / 0x723540 Markup_CornerTurnTest (kinds 28..30)
    int cornerZone = 0;
    // 0x6FE040 Markup_ApplyEndInsets [O decomp]: an open markup's candidate range starts its class record's short +0x98 startInset in from its first
    // point and ends +0x9A endInset in from its last (along the segment). Here the beam record (Lara data +0x5BC beamClassRecord, MUD 0x10000):
    // Wine ch_beam_walk met beam 1031 at +0xA68 0.945235 = 48.0 = +0x9A in from its end.
    int beamInset[2] = {0, 0};
    // The markup-class records' capsules (0x5D57A0 Markup_GetClassRecord: Lara data +0x594 poleHClassRecord a horizontal pole, +0x58C tuningValue58C an upright one, +0x5B8
    // a free-climb hold (MUD 0x8000); record +0x30 capsuleOffset / +0x34 / +0x38 the offset in her model frame, +0x54 capsuleHeight height, +0x58
    // radius) for kind 10 (0x6FCB10 MarkupClass_CapsuleContainsPoint)
    struct Capsule { vec3 offset{0}; float height = 0, radius = 0; };
    Capsule poleH, poleV, hold;
    // Lara data byte +0x775 ladderFaceDeg: the ladder class test's angle in degrees (0x72B860 MarkupQuery_LadderFacingTest: the way in against the ladder's
    // normal, cos of it < -dot)
    float ladderFaceDeg = 0;
    uint32_t flags = 0;           // +0x2C (0x80 coming down, 0x40 the ledge class table, 0x400 no gravity)
    int frames = 0;               // +0xA4, else object data +0xBDE
    // 0x728320 MarkupQuery_CheckCandidateFlight's flight check on a picked candidate (0x727F50 MarkupQuery_BuildCandidateFlight builds the flight to the root it would hold, 0x727100 Markup_SweepFlight
    // sweeps it): +0x14 startVelocityAdd added to the start velocity, +0xB8 flatReach the flat reach (else object data +0xC04 defaultFlatReach) choosing 0x7236E0 Jump_SolveGravityFlight's
    // root, +0xBC minFlightFrames the shortest flight in frames (else data +0xC08 defaultMinFlightFrames), +0xE8 flightMode the mode (0 / 1 sweep every candidate), +0xEC
    // the ray offset off her root and the flight [O: decomp]
    struct Flight { vec3 v0{0}; float flatReach = 0, minFrames = 0; uint32_t mode = 0; vec3 offset{0}; };
    Flight flight;
    // +0x80 scoreTerms / +0x84 scoreTermCount: 0x726690 MarkupQuery_ScoreCandidate's 12-byte terms {kind, a, weight} summed per candidate; 0x728C30 MarkupSearch_PickClassCandidate keeps the lowest [O: decomp]
    struct Score { uint32_t kind = 0; float a = 0, w = 0; };
    std::vector<Score> score;
    struct Start { int type; float up, out; };
    std::vector<Start> starts;    // +0x8C (+0x88 startCount count): per target type, offsets from the base point
    uint32_t classRecord = 0;     // +0x94's offset in the player data block (0: none)
    uint8_t recordFlags = 0, resultRecordFlags = 0; // the class / result records' +8 (bit 1: their type list excludes)
    std::vector<uint8_t> recordTypes, resultTypes;  // their +0xC / +0x10 (0x7232E0 MarkupQuery_RecordTypeGate)
    std::vector<MarkupEntry> classes, result; // +0x94 classRecord's entries, +0x9C resultRecord's (the result record setting +0xAC0 jumpTargetFlags's bits)
    // backing storage of the entries' spans (stable addresses)
    std::vector<std::unique_ptr<std::vector<MarkupTest>>> testStore;
    std::vector<std::unique_ptr<std::vector<uint8_t>>> listStore;
    std::vector<std::unique_ptr<std::vector<uint16_t>>> bitStore;
};

// The collision as Lara meets it: every query defaults to collision::kLaraMask (objects only with ObjectBase oflags bit
// 0x08: tru.exe's pair filters for her class-7 proxy, 0x48D590 Collision_ShouldProcessInstancePair against object classes 1 / 6 and 0x48D700 Collision_PairFilter_Instance_Lara against class 3,
// all test that bit).
class LaraCollision {
public:
    using Hit = collision::Hit;
    explicit LaraCollision(const collision::CollisionMesh& m)
        : mesh(m), markup(m.markup), dynamics(m.dynamics), faces(m.faces), vertices(m.vertices) {}
    operator const collision::CollisionMesh&() const { return mesh; }
    std::optional<Hit> raycast(vec3 o, vec3 d, float max, uint8_t mask = collision::kLaraMask) const { return mesh.raycast(o, d, max, mask); }
    std::optional<Hit> groundProbe(vec3 p, float drop, uint8_t mask = collision::kLaraMask) const { return mesh.groundProbe(p, drop, mask); }
    std::optional<Hit> sweepSphere(vec3 c, float r, vec3 d, uint8_t mask = collision::kLaraMask) const { return mesh.sweepSphere(c, r, d, mask); }
    std::optional<Hit> sweepCapsule(vec3 a, vec3 b, float r, vec3 d, uint8_t mask = collision::kLaraMask, uint8_t flags = 0) const {
        return mesh.sweepCapsule(a, b, r, d, mask, flags);
    }
    std::optional<Hit> closestPoint(vec3 p, float max, uint8_t mask = collision::kLaraMask) const { return mesh.closestPoint(p, max, mask); }
    std::vector<Hit> overlapCapsule(vec3 a, vec3 b, float r, uint8_t mask = collision::kLaraMask) const { return mesh.overlapCapsule(a, b, r, mask); }
    std::optional<Hit> playerRay(vec3 o, vec3 d, float max, bool front = false) const { return mesh.playerRay(o, d, max, front); }
    std::optional<Hit> playerRayOneSided(vec3 o, vec3 d, float max) const { return mesh.playerRayOneSided(o, d, max); }
    vec3 faceNormal(uint32_t f) const { return mesh.faceNormal(f); }
    const collision::CollisionMesh& mesh;
    const decltype(collision::CollisionMesh::markup)& markup;
    const decltype(collision::CollisionMesh::dynamics)& dynamics;
    const decltype(collision::CollisionMesh::faces)& faces;
    const decltype(collision::CollisionMesh::vertices)& vertices;
};

class Player {
public:
    Player(const collision::CollisionMesh& col, const AnimLibrary& anims, Tuning tuning = defaultTuning());
    void spawn(vec3 feet, float yaw);
    // `move`: world-space wish direction (z ignored), length <= 1.
    void tick(vec2 move, const Actions& a, float dt);
    const PlayerState& state() const { return s_; }
    // True once after a tick in which a climb-up clip was seated on its ledge (her position set to where the clip
    // expects the ledge, not moved there): the world's triggers take no plane crossing from that step.
    bool takeReseat() { const bool r = reseated_; reseated_ = false; return r; }
    const Tuning& tuning() const { return t_; }
    void carry(vec3 d) { s_.pos += d; } // moved by what she stands on (platforms, physics doors)
    // Moving markup (docs/GAMEPLAY.md "Moving markup"). attachedMarkup: the markup she is on or flying to (hanging,
    // shimmying, on a pole, beam, ladder, perch or pillar, climbing up, a targeted leap; free climbing: her hold), -1
    // none. rideFrame: that markup's frame moved by `d` this tick: her root, heading and the world-space points of
    // her move in progress go with it. addVelocity: World::tick, when she leaves what carried her into free flight.
    int attachedMarkup() const;
    // tru.exe 0x74E290 Player_ComputeHangClearanceClass's hang clearance class of the ledge she hangs on, as player +0xEDC clearanceResult holds it: 2 climb up, 5
    // crouching, 8 wall-hug shelf, 11 a wall in front of the top (0x74E160 Player_HangShelfClearanceTest), 1 none (hangClearance plays 11 as 1).
    int hangClearanceClass() const;
    bool ledgeShelf(int markup, int seg, float t) const { return shelfAt(markup, seg, t); } // tru.exe 0x74BB50 Ledge_JunctionShelfTest == 1
    void rideFrame(const glm::mat4& d);
    void addVelocity(vec3 v) { s_.vel += v; }
    void letGo() { startFall(vec3(0)); } // what she held or stood on is gone (a breakable broke): she falls from here
    void setSavingGrabSeconds(float s) { t_.savingGrabSeconds = s; }
    void forceSavingGrab(); // lara.drm event 0x1D4, independent of the fall-height test
    void setWaveSeconds(double s) { waveSeconds_ = s; } // the sea waves' clock (waterSurface), set by World each tick
    // The orbit camera's view yaw and look pitch (rad, + = up), set by World each tick: under water the stick's forward
    // share swims along the pitch and the dodges read the stick as on screen (Player::swim). The yaw of the tick before
    // is kept for the swim turn, which holds her heading relative to the view (Player::swim, swimTurn).
    void setCamera(float yaw, float pitch) {
        prevCameraYaw_ = cameraKnown_ ? cameraYaw_ : yaw;
        cameraYaw_ = yaw, cameraPitch_ = pitch, cameraKnown_ = true;
    }
    // The view yaw the last tick swam by (setCamera), for a save: a load seeds it (seeCamera) so that the first swim
    // turn after it carries the camera's turn as the uninterrupted game does. nullopt: none since the last restore.
    std::optional<float> seenCameraYaw() const { return cameraKnown_ ? std::optional<float>(cameraYaw_) : std::nullopt; }
    void seeCamera(float yaw) { cameraYaw_ = yaw, cameraKnown_ = true; }
    // Load / stream / placement. `s.buttons` comes with it: a save keeps them, and whoever builds a fresh state marks
    // them held (Buttons::hold) so that a key still down gives no press edge on the next tick. Every ground tick first
    // pushes her out of walls she is in (depenetrate).
    void restore(const PlayerState& s) { s_ = s, cameraKnown_ = false, ++placements_; }
    uint32_t placements() const { return placements_; } // spawn() / restore() calls: a chart driving her restarts
    // A collision rebuild renumbered the markup (World::unitsChanged, a script terrain-group toggle): her state with its
    // markup indices remapped, not a placement (no chart restart). The ledge's old -> new index (new -1: it is gone)
    // counts in reindexes() for a chart that keeps its own copy (the drive's attached markup).
    void reindex(const PlayerState& s) {
        if (s.ledge != s_.ledge) lastReindex_ = {s_.ledge, s.ledge}, ++reindexes_;
        s_ = s, cameraKnown_ = false; // as restore() did for these callers (legacy unchanged)
    }
    uint32_t reindexes() const { return reindexes_; }
    std::pair<int, int> lastReindex() const { return lastReindex_; }
    // World-space model matrix (root at pos; model -Y = forward; pitch tilts the head up about the root; roll lowers
    // the model's left (+X) side about its forward axis).
    glm::mat4 modelMatrix(vec3 pos, float yaw, float pitch = 0, float roll = 0) const;
    void face(float yaw) { s_.yaw = yaw; } // combat: turn toward a locked target
    // Grapple.cpp: target attachment; ropeMax = the target's longest rope (GrappleTarget::rope), 0 = g_grapple's
    void attachGrapple(vec3 anchor, int32_t uid, GrappleKind kind = GrappleKind::Ceiling, float ropeMax = 0);
    void releaseGrapple(bool jump);               // let go, keeping the swing's momentum
    void trackMounted(vec3 anchor, vec3 origin, float speed, bool pullable) {
        s_.grappleAnchor = anchor;
        mountedOrigin_ = origin;
        mountedSpeed_ = speed;
        mountedPullable_ = pullable;
    }
    void pinMountedHook(vec3 contact, vec3 offset) {
        s_.grappleHitOffset = offset;
        s_.grappleAnchor = contact;
        s_.ropeLength = std::min(maxRope(), glm::distance(s_.grappleAnchor, mountedOrigin_));
    }
    void setGrappleCarrierSpeed(float speed) { s_.stroke.carrierSpeed = speed; }
    vec3 mountedOrigin() const { return mountedOrigin_; }
    bool mountedPullable() const { return mountedPullable_; }
    bool grappleGround(vec3 rootBone) const;
    std::optional<collision::Hit> grappleSupport(vec3 rootBone) const;
    std::optional<collision::Hit> grappleSideWall(vec3 rootBone) const;
    bool canPullGrapple() const {
        const auto& t = anims_.grapple;
        return s_.grappleContact() && mountedPullable_ && s_.stroke.slow <= t.pullTicks && s_.ropeLength > t.pullDistance;
    }
    float maxRope() const { return s_.ropeMax > 0 ? s_.ropeMax : anims_.grapple.maxRope; } // 0x698B40 Grapple_GetMaxRope
    // Object collision the rope's bends meet besides the collision mesh's (World::ropeSolids_: fixed rigid bodies that
    // collide with nothing else in ours). Kept by pointer; World sets it before each tick.
    void setRopeSolids(const std::vector<collision::Dynamic>* solids) { ropeSolids_ = solids; }
    // On the ground roped to an anchor with Interact held she tugs the rope (Grapple.cpp; World::stepPhysics pulls the
    // rope's bends on loose bodies with it).
    bool ropeTugging() const;
    // The hook: at the anchor, except while she throws it from the ground (State::GrappleThrow): in her hand, then flying
    // to the anchor (Grapple.cpp).
    vec3 hookAt() const;
    // The grapple's upper-body clip (g_grapple.drm, tru.exe's upper-body chart S70 equip / S72 aim / S78 holding the rope)
    // and its time, null when none plays (World::grappleLayer lays it over her upper body); `weight` 0..1.
    // `grid`: the clip is blended from g_grapple's 3 x 3 aim grid (rows up / level / down, columns left / ahead / right): rows 1 and
    // `rowB`, columns `col` and `colB`, blended by u along the columns and v along the rows (Player::grappleUpper).
    struct UpperClip {
        const anim::Clip* clip = nullptr;
        double time = 0;
        float weight = 0;
        bool grid = false;
        bool additive = false; // an overlay clip (keys only some segments, values relative to its last key): the recoil
        const anim::Clip* cell[3][3] = {};
        int rowB = 1, col = 1, colB = 1;
        float u = 0, v = 0;
    };
    UpperClip grappleUpper() const;
    bool grappleInHand() const; // the grapple on her hand marker rather than at her hip (World::grappleMount)
    UpperClip aimGrid(const char* prefix, const char* mid, double t, float w) const;
    void advanceGrappleUpper(float dt); // its one-shots' clocks (PlayerState::grappleRecoil / grappleUnequip)
    void die(std::string_view clip);       // State::Dead playing `clip` once
    void hitReact(std::string_view clip, bool mirror = false); // State::Hit playing `clip` once (restarts it)
    // Interactions (World): where they can start: on her feet (standing, walking, running, landing) or crouched, out of
    // the water. use() plays `clip` once in State::Use at `pos` facing `yaw` with the input locked, then Idle; false
    // (nothing changes) when she cannot interact or without the clip.
    // `settle` > 0: she slides and turns onto pos / yaw linearly over that many seconds while the clip plays (the use's
    // last alignment, 0x72C8A0 Player_UpdateStowAlignTarget_guess), else she is put there at once.
    bool canInteract() const;
    bool use(std::string_view clip, vec3 pos, float yaw, float settle = 0, int startFrame = 0);
    // The walk-up to a use record's stand point (State::Use, input locked; docs/GAMEPLAY.md "Walking up to a switch"):
    // engagement clips of lara.drm anim-graph node 173 chosen and warped onto the point until she is within `range` of it
    // and facing `yaw` within `facing` (radians), at most 3.5 s; then approachDone() until World starts the use (use(),
    // else she stands). False when she cannot interact.
    struct UsePose {
        vec3 pos{0};
        float yaw = 0, range = 135, facing = 0.4363323f;
    };
    bool approach(const UsePose& p);
    bool swimApproach(const UsePose& p); // S1398, the alignment before a submerged interaction
    bool swimUse(std::string_view clip, const UsePose& pose, float settle, int startFrame, State state = State::Use);
    bool approachDone() const { return walkUp_.phase == 2; }
    void clearUse() { walkUp_ = {}, settle_ = {}; }
    nlohmann::json serializeUse() const;
    void restoreUse(const nlohmann::json& j);
    void endApproach(); // done with the walk-up without a use clip: she stands (Idle)
    // Close combat / carried objects (Melee.cpp). act: `clip` once in `st` (State::Melee / Knocked) with its root motion
    // and the input locked, then Idle. launch: airborne at `vel` (units/s) playing `clip` (an evasive jump, thrown by a
    // blast); she lands as from any fall. setEncumbered: PlayerState::encumbered.
    void act(std::string_view clip, State st, bool mirror = false);
    // The playing clip's anim layer blend (PlayerState::blendClips / blendWeights): `clips` the further sub-layers, `weights` one per sub-layer.
    void setBlend(std::vector<std::string> clips, std::vector<float> weights) { s_.blendClips = std::move(clips), s_.blendWeights = std::move(weights); }
    void launch(vec3 vel, std::string_view clip);
    void step(vec3 delta, float dt); // a ground move by `delta` with her collision (closing on a melee target)
    void setEncumbered(bool e) { s_.encumbered = e; }
    // Push block grip, every tick: `axis` = the gripped block's push axis (0 = none), `moving` +1 push / -1 pull / 0,
    // +2 / -2 sidestepping left / right (thor only). Grips (State::Block, facing the axis) from the states use() starts
    // in; lets go. Clips: obj_block_grab / _idle / _front / _back / _release; `thor` (her PushPull state on a push /
    // pull record: Thor's gauntlets, the calendar handles) thor_engage / _idle / _forward / _backward / _left / _right /
    // _disengage.
    void grip(vec3 axis, int moving, bool thor = false);
    bool gripping() const { return s_.state == State::Block && s_.clip != "obj_block_grab" && s_.clip != "thor_engage"; } // grab clip done
    // Water: the volume overlapping the water probe box at `feet` (index into the collision markup), else -1.
    int waterAt(vec3 feet) const;
    float capHeight() const;        // capsule height (crouched or standing)
    float contactDepthWith(int32_t uid) const; // deepest proxy contact with this instance, in world units
    bool roomToStand() const; // the crouched capsule can grow to the standing one (no PSCCF_LowCeiling)
    // tru.exe 0x7594C0 WallJump_Probe == 2 as tryWallJump tests it (WallJump.cpp): the wall hit of the lower ray, nullopt when no wall
    // a free jump can plant her feet on is ahead (chart condition 0x203 reads it too).
    std::optional<collision::Hit> wallJumpWall() const;
    // tru.exe 0x7594C0 WallJump_Probe's whole answer: 0 the upper ray meets no wall to jump at, 1 it does but the rest of the test fails
    // (chart condition 0x217), 2 = wallJumpWall.
    int wallJumpProbe() const;
    bool wallJumpAnticipate(float lookFrames) const; // tru.exe 0x759260 WallJump_Anticipate (chart condition 0x20B), WallJump.cpp
private:
    std::optional<collision::Hit> wallJumpTest(int& result, float lookFrames, bool anticipate) const;
    // player +0x5D0 wallNormal: the wall face's normal 0x7594C0 WallJump_Probe stores when it answers 2 (kept until the next such answer); the
    // jump queries' heading source 0x13 (0x724F50 JumpQuery_GetHeading) reads it (q12, the jump back off the wall)
    mutable std::optional<vec3> wallJumpNormal_;
    void storeWallJumpNormal(const collision::Hit& h) const;
public:
    // tru.exe 0x5DCE20 Instance_GroundCheck posting message 0x1C9 (too steep) for the face under her root, as floorKind judges it (the chart's
    // wall-slide stamp, agent +0x90, condition 0x206).
    bool steepUnder() const;
    bool slideUnder() const; // the floor under her is a slide face (floorKind Slide: tru.exe player +0x11D0 slideKind / +0x11CF onSlopeSlide)
    // One slide step on floor hit g (dl its horizontal normal length); false off the slide's end (no floor).
    bool slideStep(const collision::Hit& g, float dl, float dt);
    // tru.exe's ground check 0x5DCE20 Instance_GroundCheck as the player process calls it (0x71B910 Player_GroundCheck), on `feet` alone (no controller state):
    // a ray from `above` over her feet down to `below` under them. floor: a face that supports standing within that span
    // (message 0x1C7, chart event 455); steep: a too-steep face there (0x1C9); neither: no floor (0x1CC, bit 19).
    // onBody: a dynamic body's face. stairs: 0x5DCE20 Instance_GroundCheck's Lara +0x11D4 onStairs, 0x5D3AF0 Collision_GetHitSurfaceFlags(hit, 0x100, 0x20): a terrain face's
    // client flags & 0x0100 (an object's: its own flags & 0x20, not modelled: nullopt); false without a floor hit.
    // normal: the floor hit's normal (zero without a hit).
    struct GroundCheck { bool floor = false, steep = false, onBody = false; float z = 0; std::optional<bool> stairs = false; vec3 normal{0}; };
    GroundCheck groundCheck(vec3 feet, float above, float below) const;
    // ---- chart drive (--traversal chart; ChartShadow.cpp Drive, docs/re/PLAYER_CHART.md "Drive mode") ----
    // What Lara's chart decided for this tick, applied by drive() with her collision: the clip on the chart's own clock
    // and its root motion, the motion mode, the heading.
    struct DriveStep {
        std::string clip;     // the chart's clip; empty: the current clip runs on at its own rate (an unresolved node)
        bool loop = false, mirror = false, restart = false;
        double start = 0, time = 0; // the chart clip clock (s): where the clip (re)started, where it stands now
        float rate = 1;             // the anim layer rate (empty clip only)
        float crossfade = 0;        // a fresh clip's blend (s): the replaced clip's root motion fades out over it
        uint8_t window = 1;         // the pattern's crossfade window mode (+0x18, Request::window)
        // window mode 3's alignment (ChartContext::align): xyz the displacement in her frame, w the turn (radians)
        std::optional<glm::vec4> align;
        // The anim layer blend (anim::layerBlendWeights of the pattern's +0x17 blendType type over the chart's +0x8C / +0x90):
        // the pattern's further anims (sub-layers 1..) and one weight per sub-layer (`clip` first); empty: `clip` alone.
        std::vector<std::string> blendClips;
        std::vector<float> blendWeights;
        // Ground: root motion with her ground collision (no fall: the chart's ground check decides that). Air: the
        // instance velocity under gravity (tru.exe 0x5DB370 Instance_IntegrateVelocity) with the capsule's contacts. Hang: on the chart's attached
        // markup (markup, seg, t, side), the root motion along it (snap) or free (take-offs, the pull up). Blend: from
        // blendFrom / yawFrom onto blendTo / yawTo by `blend` (the attach's root alignment, action 236 [I]).
        // Slide: down the fall line of a slide / too-steep floor (slideStep, legacy State::Slide's integration).
        enum class Motion : uint8_t { Ground, Air, Hang, Blend, Slide } motion = Motion::Ground;
        std::optional<float> steer; // heading the stick asks for (action 601), approached at steerRate rad/s
        float steerRate = 0;
        int markup = -1, seg = 0;
        float t = 0, side = 1;
        bool snap = false;
        bool slide = false; // Hang + snap: the root motion along the markup moves the grip (the shimmy)
        // Hang + snap, the hang idles (prop 551): tru.exe 0x708830 Chart_AttachUpdate_Hold -> 0x708210 HangGrip_ProjectRootMotion each frame projects the clip's root
        // displacement off the hang root onto the markup and moves the grip by its part along it (to the segment end)
        bool follow = false;
        // Hang without snap, the attach update's pin (0x770ED0 PSCAF_MarkupAttachFrameCallback -> 0x708830 Chart_AttachUpdate_Hold flag +0x46: property 412 = 0x298, the beam
        // states S873..): her root is set on the attached point (+0xCA0 attachPoint, at the grip +0xC98 gripParam) minus her rotation x the
        // offset +0xCE0..+0xCE8 (0x6FDC90 PlayerAttach_PinRootToGrip) every frame; with flag +0x47 (property 418) the root motion's part along the
        // markup first moves the grip (0x708210 HangGrip_ProjectRootMotion). The rest of the root motion is dropped.
        bool pin = false, pinFollow = false;
        // Ground without the floor: the chimney wall jump's hold (S1291 / S1294 / S1295, wall_jump_ clips) keeps the height
        // she reached the wall at and moves by the clip's root motion only (Wine jh_stick_jump_rebound: root z 4463.34 on
        // every row from the attach to the jump back) [O-runtime; I: the hold's own action not found]
        bool hover = false;
        vec3 pinOffset{0};
        // 0x708830 Chart_AttachUpdate_Hold's heading (property 425, 0x1A9): flag +0x41 (0x29D) sets her yaw to `pinYaw` (the markup edge
        // +0xCB0's yaw + player +0xCDC beamFacing2), flag +0x40 (0x29C) turns her toward it by at most `pinTurn` rad per 30 Hz
        // frame (0x701FA0 Player_TurnTowardYawClamped). nullopt: her yaw is left alone.
        std::optional<float> pinYaw;
        float pinTurn = -1; // < 0: set outright
        vec3 blendFrom{0}, blendTo{0};
        float yawFrom = 0, yawTo = 0, blend = 0;
        // Added to the root motion this tick (Ground / free Hang): action 231's alignment (0x75F550 PSCAF_AlignToTargetOverAnim_Enter -> 0x43B870 AnimCrossfade_StepWindowMotion) moving
        // her onto a hurdle's AnimTarget (0x73DD70 Player_AnimTargetHurdleAlign) by a share of the gap per step [I: linear share, see ChartShadow].
        vec3 hurdleAlign{0};
        // 0x6F1270 Player_SetProxyShapeFromBlock. Empty until the chart first sets the shape.
        std::optional<ProxyTarget> proxy;
        State coarse = State::Idle; // what World's subsystems read as her state (camera, interactions, carriers)
    };
    void drive(const DriveStep& d, float dt);
    // The ground check ray's start above her root (0x71B910 Player_GroundCheck: the proxy's centre height - min(cylinder / 2, radius), at least `half`).
    float groundCheckAbove(float half) const;
    void setVelocity(vec3 v) { s_.vel = v; }
    // The drive's launch: the flight the wall probe (WallJump.cpp, 0x7594C0 WallJump_Probe) reads: take-off point, launch velocity, time.
    void setFlight(vec3 v) { s_.vel = v, s_.jumpStart = s_.pos, s_.jumpVel0 = vec2(v), s_.jumpTime = 0; }
    void setYaw(float yaw) { s_.yaw = yaw; }
    std::pair<vec3, float> hangPose(int markup, int seg, float t, float side) const { return attachPose(markup, seg, t, side); }
    // The chart drive's hold pose on an attached ladder (rung where the attach clip `clip` ends), pillar (axis) or perch
    // (Traverse.cpp); nullopt else.
    // `body`: her root for a ladder attach's floor ray (0x734C00 Ladder_NearestRungPoint casts from the instance, `from` is player +0x9F0 jumpTargetPoint).
    std::optional<std::pair<vec3, float>> familyPose(int markup, vec3 from, float yaw, std::string_view clip = {},
                                                     std::optional<vec3> body = {}) const;
    // The fitted offset of a ladder hold over the rung root (Traverse.cpp; zero for other markup) [I].
    vec3 ladderHoldFit(int markup) const;
    // A clip's root motion between t0 and t1 (s, played once): model-space translation (x reflected when mirrored) and
    // turn (radians, negated when mirrored); nullopt for an unknown clip.
    std::optional<std::pair<vec3, float>> rootSpan(std::string_view clip, double t0, double t1, bool mirror) const;
    // 0x702D20 AnimTarget_AlignToPointLessClipOffset's clip offset for a mode-3 alignment: the clip header's alignment translation and turn (+0x18 alignTranslation / +0x24 alignTurn,
    // 0x435D70 AnimClip_GetAlignPos / 0x435E10 AnimClip_GetAlignRot: the whole clip's root motion from its frame 0, whatever frame the request starts on), x and
    // the turn negated when mirrored (0x435EC0 AnimClip_GetAlignPosMirrored / 0x435F20 AnimClip_GetAlignRotMirrored) [O]; nullopt for an unknown clip.
    std::optional<std::pair<vec3, float>> clipAlign(std::string_view clip, bool mirror) const;
    // The walkable floor under her root within maxDrop (and the step-up over it), or nullopt.
    std::optional<float> floorBelow(float maxDrop) const;
    // A ledge hang's root offset from the ledge point in her frame (x right, y forward, z up; attachPose's hand offset):
    // the chart drive sets tru.exe's (0x74ED30 Chart_LedgeHangTarget_Set), legacy keeps ledgeb_idle's hands (unset).
    void setLedgeHang(vec3 off) { ledgeHang_ = off; }
    // drive(): this tick's air motion set her down on a floor (the capsule's floor contact)
    bool driveLanded() const { return driveLanded_; }
    void setFallHeight(float h) { s_.fallHeight = h; } // the chart drive's landing fall (World::tickCombat's damage)
    void resetFallOrigin() { s_.fallStartZ = s_.pos.z; } // larabase 61 (0x778060)
    bool hangFree() const { return s_.ledge >= 0 && hangFreeAt(s_.ledge, s_.ledgeSeg, s_.ledgeT, s_.ledgeSide); } // the hang is a free one (no wall under it)

private:
    void actTick(float dt);                                   // State::Melee / Knocked (Melee.cpp)
    bool encumberedMove(vec2 move, bool jumpPressed, float dt); // carrying a weight on the ground; false: not handled
    void play(std::string_view clip, bool loop, float rate = 1, bool mirror = false);
    void playMix(std::string_view clip, std::string_view other, float mix); // blend-space request, played once
    vec3 rootLeft() const; // model-space root motion from now to the clip end (blend space included)
    bool clipDone() const;
    vec3 advanceClip(float dt); // returns the model-space root delta
    vec3 advanceRoot(float dt); // world root delta; the clip's root Z rotation turns the yaw
    vec3 forward() const;
    vec3 toWorld(vec3 model) const; // model-space vector -> world, by yaw
    enum class Floor { Stand, Slide, Steep };
    Floor floorKind(const collision::Hit& g) const;        // tru.exe 0x5DCE20 Instance_GroundCheck's verdict on the face under her
    bool standable(vec3 p, const collision::Hit& g) const; // floor hit under p supports standing
    void groundMove(vec3 delta, float dt);
    void airMove(float dt, vec2 move);
    vec3 slide(vec3 pos, vec3 delta, float bottom, bool horizontalNormals) const;
    vec3 depenetrate(vec3 pos, float bottom, bool needFloor = true, bool proxy = false) const; // out of faces the capsule [pos + bottom, top] overlaps (every tick; on the ground only onto a standable floor)
    void startFall(vec3 vel);
    void startSlide(vec3 vel, bool fromGround = false);
    bool tryGrab(vec3 prevPos);
    bool tryGrabPole(vec3 prevPos);
    bool tryPoleLeap(); // a jump with a pole in reach: the straight, gravity-free leap onto its hang (HangJump)
    bool tryBeam(std::string_view clip, bool anyHeading);
    bool tryDropToHang();
    // off an edge that carries a ledge: hang from it (act false: only whether there is one; extra: reach beyond the
    // usual, the run-off hold's travel)
    bool trySafetyDrop(vec3 vel, std::string_view clip = "drop_to_ledgeb", bool act = true, float extra = 0);
    void dropToHang(int ledge, int seg, float t, float side, std::string_view clip = "drop_to_ledgeb", bool blend = false);
    bool badAttach(float attachZ) const; // a catch that rests her root at this height is a saving grab
    bool hangFreeAt(int markup, int seg, float t, float side) const; // 0x74F480 Ledge_ProbeBraceWall: no wall under the hang there (the free hang)
    std::string hangClip(std::string_view braced) const; // the hang clip of the set that fits the ledge she hangs from (ledgeb_ or ledgeu_)
    bool shimmyPick(); // node 34's random entry (0x448320 cdc::RandomTarget::PlayRandomEntry): true = the first one
    uint32_t shimmyDraw();
    void cornerPhase2(const std::string& kind, float lateral, bool afterHustle);
    int hangClearance() const; // tru.exe 0x74E290 Player_ComputeHangClearanceClass's class: 2 climb up, 5 crouching, 8 wall-hug shelf, 1 none
    bool tryHangToBeam();      // hanging beside a balance beam: bbeam_ledgeu_climbup onto it
    bool tryHurdle(bool jumped); // onto / over a ledge from the ground (State::ClimbUp, hurdle_* clips)
    void startHurdleFollowUp(bool low); // the onto / over / far-side hang clip after the attach (or S958)
    bool tryHurdleDown();                      // down off an obstacle's ledge (hurdle_down_*)
    bool hurdleTick(vec2 move, float dt);      // State::ClimbUp hurdle_* clip; true when it ended on the ground
    // A ledge (markup 1) to jump onto: segment point, hang side, and the jump query frame it is met at.
    struct JumpTarget {
        int markup = -1, seg = 0;
        float t = 0, side = 1, frames = 0;
        int entry = -1;
        uint16_t resultFlags = 0, resultUncertain = 0;
        vec3 from{0};
        float score = 0;
        int8_t ledgeClass = -1; // class at contact, before the flight sweep refines the time
    };
    // from: the arc start (the hit's target type) the hit time belongs to; entry: the class record entry that passed (-1: the default checks); resultFlags: the result record's bits for the
    // hit (JumpQuery::result: candidate +0xA0 resultBits word 0, which becomes player +0xAC0); resultUncertain: the bits of result
    // entries whose tests ours cannot evaluate (strict searches; the rest of the answer stands)
    JumpTarget hangJumpTarget(int kind) const; // startHangJump's target; markup -1 = none
    bool startHangJump(int kind); // 0 up, 1 right, -1 left, 2 back (ledge)
    // A jump query's arc (lara.drm query table; tru.exe 0x771830 JumpQuery_BuildArc builds it, 0x70F300 JumpQuery_TestArcMarkup / 0x70EC60 JumpQuery_CheckLedgeHit test it, Player.cpp):
    // `start` = the query's base point + its up (+0x58 upOffset) / out (+0x5C outOffset) offsets, `hang` / `root` = the arc starts for
    // ledge target types 3 / 1 (its +0x8C targetTypeOffsets entries; the start where it has none), `v` a 30 Hz frame under gravity 5.72443,
    // frames minT..frames, `dir` its heading (capsule offset, cone axis), `cone` +0x24, `falling` +0x2C flags bit 0x80.
    // `record`: the class record its +0x94 classRecord names (lara.drm 0x2AB8C ground jumps q2 / q26 / q43, 0x2AA4C hang sides q7 /
    // q8 and DICE sides q28 / q29, 0x2A9EC hang up / back q10 / q9 and ladder q22 / q23, 0x2AE2C the DICE jump up q31);
    // None = the default path.
    // `base` the query's base point (point source 28: the attach point, hold point or root), `minDist` its +0x28,
    // `attach` the type of the markup she is attached to (0: none), `classify` +0x2C bit 0x40 (the ledge class table).
    enum class JumpRecord : uint8_t { None, Ground, Side, HangLadder, DiceUp };
    struct JumpQuery {
        vec3 start{0}, hang{0}, root{0}, v{0}, base{0};
        vec2 dir{0, 1};
        float frames = 40, minT = 1, cone = 3.1415927f, minDist = 20;
        float gravity = 5.72443f; // a 30 Hz frame^2 (0x771830 JumpQuery_BuildArc: 5.72443, +0x2C bit 0x400 0.001)
        bool falling = false, classify = false, sweepLedges = false;
        JumpRecord record = JumpRecord::None;
        int attach = 0;
        int attachMarkup = -2, attachSeg = 0; // +0xC94 attachedMarkup's markup / segment (-1 none); -2: her controller's ledge
        vec3 attachPoint{0};                  // +0xCA0, the attach point (0x771830 JumpQuery_BuildArc's attached-segment skip)
        float minZ = -1e9f; // ours: ledge points under this do not count
        bool sight = false; // ours: ledge points hidden from the arc's start by solid geometry do not count (WallJump.cpp)
        bool ownFrame = false; // meet a moving markup in its own frame (0x70F300 JumpQuery_TestArcMarkup; ledgeOnArc)
        vec3 frameVel{0};      // ledgeOnArc: the moving markup's velocity (a frame) taken off `v` for its own frame
        // A data-driven class record (MarkupProfile, Player::markupSearch) instead of `record`'s built-in table, and its
        // result record; `strict`: a test kind or candidate type ours does not evaluate sets `unknown` (the answer is
        // then not tru.exe's) instead of passing.
        std::span<const MarkupEntry> classes, result;
        std::span<const uint8_t> recordTypes, resultTypes; // the records' own type lists (0x7232E0 MarkupQuery_RecordTypeGate)
        uint8_t recordFlags = 0, resultRecordFlags = 0;     // their +8 (bit 1: the list excludes)
        bool landings = false; // the ground record also sweeps jump landings (2) and balance beams (14), entries 3 / 0 of 0x2AB8C: aimGroundJump's second pass
        bool pillars = false;  // the ground record also sweeps pillars (15), entries 1 / 2 of 0x2AB8C: a running jump's and a far stick jump's (aimGroundJump), not the standing jump's [I: Wine]
        bool strict = false;
        uint32_t profileFlags = 0; // data-driven searches: the profile's +0x2C flags (0x771830 JumpQuery_BuildArc's skip list reads bits 0x10 / 0x20)
        int lastDetached = -1;     // and player +0xEA0 (bits 0x200 / 0x8000)
        mutable bool unknown = false;
        // The data-driven tests' input frame: the stick's world direction (point source 8, 0xFADFB0 g_PlayerControl +0xB0 +8) and the
        // control yaw (kind 9, 0x6EBA90 PlayerInput_GetControlYaw); markupSearch fills them.
        vec2 stickDir{0};
        float controlYaw = 0;
        float cornerZone = 0; // MarkupProfile::cornerZone (kinds 28..30)
        int moveZone = -1;    // the chart state's property 499 (0x1F3) markupSearch is asked under; < 0 not known
        float beamInset[2] = {0, 0}; // MarkupProfile::beamInset (strict sweeps of beams, type 14)
        const MarkupProfile::Flight* flight = nullptr; // data-driven searches: 0x728320 MarkupQuery_CheckCandidateFlight's flight check (markupSearch)
        MarkupProfile::Capsule poleH, poleV, hold; // MarkupProfile's class-record capsules (kind 10 on poles / holds)
        float ladderFaceDeg = 0;                   // MarkupProfile::ladderFaceDeg (kind 21 on ladders)
        // The profile's arc starts per target type (+0x8C) for the strict sweep's ladders / pillars (markupSearch).
        std::array<std::pair<int, vec3>, 8> typeStart{};
        int typeStarts = 0;
        // Pick by 0x726690 MarkupQuery_ScoreCandidate's score (the lowest accepted candidate) instead of the earliest hit: MarkupProfile::score's terms (empty: the earliest)
        std::span<const MarkupProfile::Score> score;
    };
    // The first ledge the query meets: a ledge point within the ledge record's capsule round the query's own arc, or
    // (`record`) passing one of its class record's entries. A moving markup is met in its own frame (0x70F300 JumpQuery_TestArcMarkup).
    JumpTarget ledgeOnArc(const JumpQuery& q) const;
    // ledgeOnArc over every markup where it is (only -2), the static markup (-1) or markup `only` alone
    JumpTarget ledgeOnArcIn(const JumpQuery& q, int only) const;
    // Markup::velocity at a point of segment `seg` of markup `li` (units/s; 0 for static markup)
    vec3 markupVelocity(int li, int seg, vec3 at) const;
    // The hang jump queries from the ledge she hangs on (kind 0 up q10, +-1 right / left q7 / q8, 2 back q9)
    JumpQuery hangJumpQuery(int kind) const;
    // A standing jump at a ledge above the obstacle range in front of her: the straight leap onto its hang (Player.cpp)
    bool standJumpToLedge();
    // HangJump velocity / flight time from here onto the target (after the take-off clip); vz: the take-off vertical
    // speed (units/s; 0 = the hang jump's by its clip)
    void launchHangJump(float vz = 0);
    void airBrake(vec2 move); // State::Jump: the stick pulled back brakes a free jump (tru.exe 0x750040 PlayerChart_AirSteerUpdate)
    // ground jump query (forward, up a 30 Hz frame; start `up` over the root, +0x2C bit 0x80, cone in radians) meeting a
    // ledge: aim at its hang
    bool aimGroundJump(vec2 query, float up, bool falling, float cone, bool running = false, bool stick = false);
    bool aimAtPillar(const JumpTarget& j, bool stick);        // a ground jump's pillar target (Traverse.cpp)
    void attachPillar(size_t markup, bool fromAir, std::optional<float> rootZ = {}); // the pillar's attach from the floor / the air (Traverse.cpp), the root's height on the shaft
    JumpQuery groundJumpQuery(vec2 query, float up, bool falling, float cone) const; // aimGroundJump's query
    struct GroundAim { JumpTarget target; uint16_t flags = 0; int8_t cls = 0; };    // + the chart's +0xAC0 / +0xA80
    GroundAim groundAim(const JumpQuery& q, const JumpTarget& j) const;
public:
    // The take-off query (0 standing, 1 stick, 2 running) as aimGroundJump runs it, without acting on it (chart shadow).
    GroundAim groundJumpAim(int kind) const;
    // tru.exe's markup search 0x7296C0 Player_MarkupSearch on one decoded lara.drm query profile (chartMarkupSearch), without acting on it:
    // the query 0x771830 JumpQuery_BuildArc builds from the profile, swept (ledgeOnArc) against its class record's entries, the hit's
    // result-record bits (+0xAC0 jumpTargetFlags) and ledge class (+0xA80 jumpTargetType). `known` false: the profile needs a source, test kind or
    // candidate type ours does not model, so the answer would not be tru.exe's.
    struct MarkupFound { JumpTarget target; uint16_t flags = 0, uncertain = 0; int8_t cls = 0; bool known = false; };
    bool jumpToPole(const MarkupFound& found, uint8_t query, std::string_view clip);
    // The markup the search counts her attached to (tru.exe player +0xC94, its segment and point +0xCA0); markup -1 none.
    struct SearchAttach { int markup = -1; int seg = 0; vec3 point{0}; };
    // controlYaw / stickOn: the camera-relative stick heading (0x6EBA90 PlayerInput_GetControlYaw) and whether the stick is off rest
    // boneLift: profile bone +0xC8's world origin minus the root segment's (World::boneWorld) for a bone-based query;
    // lastDetached: the markup action 510's entry released (player +0xEA0 detachedMarkup, 0x6FDBE0 Player_DetachMarkup), -1 none;
    // objectVelocity: the query object's +0xC0 (player +0xA40 carrierVelocity) for a velocity-mode-1 profile, per 30 Hz frame, world;
    // attach: the caller's +0xC94 (the chart's attached markup), else her controller's ledge;
    // moveZone: the chart state's property 499 (0x1F3), read by the ledge class table's junction shelf test (0x74BB50 Ledge_JunctionShelfTest)
    MarkupFound markupSearch(const MarkupProfile& p, bool mirrored, float controlYaw, bool stickOn,
                             std::optional<vec3> boneLift = std::nullopt, int lastDetached = -1,
                             std::optional<vec3> objectVelocity = std::nullopt,
                             std::optional<SearchAttach> attach = std::nullopt, int moveZone = -1) const;
private:
    // State::Jump: an aimed ground jump re-aimed at its markup target (PlayerState::aimMarkup) with the time left
    // (tru.exe 0x73EDC0 Player_ReaimJumpToTarget every frame of the flight, 0x752410 PlayerChart_AirborneUpdate)
    void reaimJump(float dt);
    void placeOnLedge(); // ledge (type 1) or pole (4, 6) attachment from ledge/ledgeSeg/ledgeT/ledgeSide
    // Ledge corners (a polyline joint turning more than 45 degrees): shimmying onto one plays ledgeb_<concave|convex>_
    // right_phase1 into the corner pose (left: mirrored), its idle and leans there, _phase2 round onto the next segment.
    // startHangCorner: moving along the polyline (along > 0: toward its end) out of `seg` across a corner joint.
    bool startHangCorner(int seg, float along, float lateral);
    bool hangCorner(float lateral, float fw, bool jumpPressed, float dt); // the corner states; false: not at a corner / jump
    bool hangReach(float lateral, bool jumpPressed, float dt); // adjacent ledges, S517 / S518
    // root, yaw; poles: `para` = the parallel hang
    std::pair<vec3, float> attachPose(int markup, int seg, float t, float side, bool para = false) const;
    void pole(vec2 move, bool jumpPressed, bool dropPressed, float dt); // State::PoleHang
    void poleFling(float dirSign = 1); // the leap off a pole once the fling clip has played; -1: backwards (pole-top jump back)
    void poleTop(vec2 move, bool jumpPressed, bool dropPressed, float dt); // State::Perch on a pole (markup 4 / 6)
    void beam(vec2 move, bool jumpPressed, bool dropPressed, bool sprint, float dt);
    void advanceOnBeam(const collision::Markup& m, float dt);
    MarkupFound beamLanding(float heading) const;
    bool startBeamJump(vec2 move, float remain); // the beam's jumps (false: none, the stick back)
    bool beamContinues(vec3 e, vec2 d) const; // another beam or a floor takes her on from the beam's end e walking along d
    // Balance beam off balance (Player.cpp): the about-to-fall state's balance controller, falling off to the left / right
    // (catching a ledge on that side or not), and the falling-off clips (true while one plays).
    void beamAboutFall(vec2 move, bool jumpPressed, float dt);
    void startBeamFall(bool left, bool drop = false); // drop: Crouch on the beam (bbeam_drop_right, mirrored to the left) instead of falling off
    bool beamFalling(float dt);
    float surfaceZ() const;
    bool enterWater(); // from the ground or the air; false if not in deep enough water
    bool wading() const; // on her feet in water of class 0x100 (wadeDepth..swimDepth deep, tru.exe 0x5D3860 Water_GetDepthClass)
    void swim(vec2 move, const Actions& a, bool jumpPressed, bool dropPressed, float dt);
    vec3 swimSlide(vec3 pos, vec3 delta, bool clampToSurface = true) const;
    void waterEntry(float dt); // State::SwimSplash: the entry from the air (Tuning "Water entry")
    bool tryClimbOut(float reach);
    bool tryClimbOutToLedge(float dt);        // low shelf (891) or the three-part climb (890, 889, 888)
    bool lowClimbStep(float dt);
    bool startDodge(vec2 stick); // under water, target lock held: swim_submerged_dodge_* by the stick (State::SwimDodge)
    // Free climbing (src/game/Climb.cpp): attach from the ground (jump) or the air, then climb().
    bool tryClimb(bool fromAir);
    bool hangHold(float up, bool jumpPressed, float dt); // Up from a lip to a rock hold, or settle on the lip below a hold
    bool settleOnHold(int i, int side); // after a reach from a ledge (0) or ladder (-1 left, 1 right)
    void beginHoldFlight(int32_t target, float frames, vec3 outward);
    bool hangJumpToHold(); // Hang: the jump up onto a free-climb hold over the ledge (Climb.cpp)
    bool warpStep(float dt); // the clip carries her climbFrom -> climbTo (climbing, ladder climb-off); true when done
    void climb(vec2 stick, bool jumpPressed, bool dropPressed, float dt);
    // Ladders (markup 9), perches (13), pillars (15), src/game/Traverse.cpp. climbNormal = outward from the wall.
    bool tryLadder(bool fromAir);
    void ladder(vec2 move, bool jumpPressed, bool dropPressed, float dt);
    // Ladder jumps left / right / back (q22): the first ledge, ladder or balance beam its arc meets (a ladder: seg = the
    // rung); markup -1 = none. ladderLeap: way -1 left, 1 right, 2 back.
    JumpTarget ladderJumpTarget(vec3 from, vec3 v, vec2 dir) const;
    void ladderLeap(int way);
    int adjacentLadder(int side) const; // the ladder a reach to that side (1 right, -1 left) moves her onto, or -1
    vec3 ladderCatch(int markup, int rung) const; // where a jump onto a ladder's rung hands over to ladder_attach_M
    void catchLadder();                           // HangJump onto a ladder (ledge = it, ledgeSeg = the rung) ends
    void pillar(vec2 move, vec2 stick, bool jumpPressed, bool dropPressed, float dt); // stick: camera-relative
    bool tryPerch(bool fromAir);
    void perch(vec2 move, bool jumpPressed, bool dropPressed, float dt);
    bool shelfAt(int markup, int seg, float t) const; // a ledge point whose top is a wall-hug shelf (tru.exe 0x74B920 WallHug_ShelfClass == 1)
    int shelfClass(int markup, int seg, float t) const; // 0x74B920 WallHug_ShelfClass: 0 no wall over the top, 1 a shelf, 2 neither
    // The ledge class table (0x728650 Ledge_ClassifyMarkup) on a candidate: hit h on markup / seg (`along` its distance from the segment start),
    // out the hang side, dir for kind 2's facing, and its query arc (start, launch velocity per 30 Hz frame, gravity,
    // hit time); nullopt when an entry ours cannot evaluate decides it.
    // cornerZone: the ledge class record's +0x9E (0x737B30 Markup_FindCornerNeighbourSegment's corner reach; <= 0 not known: every differing corner
    // junction is unknown); moveZone: the chart state's property 499 (0x1F3, EnumSCCondComparison_MoveZone; < 0 not known)
    struct LedgeArc { vec3 from{0}, v{0}; float gravity = 0, t = 0; float cornerZone = -1; int moveZone = -1; };
    std::optional<int> ledgeClassTable(int markup, int seg, float along, vec3 h, vec2 out, vec2 dir, const LedgeArc& arc) const;
    bool tryWallHug(vec2 move);                       // walking onto such a shelf along it
    void startHangToWallHug();                        // up onto it from the hang (clearance class 8)
    void wallHug(vec2 move, bool jumpPressed, bool dropPressed, float dt);
    bool wallHugCorner(float ds);           // shimmying ds along the shelf onto a corner: the corner clip round it
    JumpQuery wallHugQuery(int way) const;  // q68 forward (0) / left (1) / right (-1), q55 the twist up (2)
    void wallHugJump(vec2 move);            // Wall_Hug_Jump_Forward / _jump_left / Wall_hug_Jump_Up_Twist (or the somersault)
    // Chimney jumps (src/game/WallJump.cpp): tryWallJump plants her on the wall a free jump is about to meet
    // (State::WallJump); wallJump holds her there, jumps back on a jump press, lets go otherwise.
    bool tryWallJump();
    void wallJump(bool jumpPressed, float dt);
    JumpQuery wallJumpQuery() const; // q12 from where she holds on
    bool wallHugWaterBelow() const;         // tru.exe 0x7420D0 Player_WallHugWaterBelow: water under the point in front of her (drop to water)
    bool tryRail(bool fromAir);
    void rail(bool jumpPressed, bool dropPressed, float dt);
    void grapple(vec2 move, const Actions& a, bool jumpPressed, bool dropPressed, float dt); // Grapple.cpp
    void rappel(vec2 move, bool climb, bool jumpPressed, bool dropPressed, float dt);
    void driveWallRun(vec3 line, float side, float dt, vec3& velocity);
    void rappelFromLedge(float up, float side, float dt);
    void rappelOnto(const collision::Hit& wall, vec3 vel, std::string_view clip);
    void standUp(); // let go of the rope, standing
    void jumpOffRope(vec2 move); // Jump on the rope: the leap off it (hanging free: along her facing; on a wall: by the stick)
    void ropeTakeoff(float dt);
    void rappelTakeoff(float dt);
    bool rappelLanding(float dt);
    void wrapRope(vec3 oldHand, vec3 hand); // bends the rope round geometry / straightens it (Grapple.cpp)
    const glm::mat4* ropeBody(int32_t uid) const; // the first collider frame of object `uid` the rope can meet, null none
    void land(vec2 move);

    const LaraCollision col_; // her queries meet objects with oflags bit 0x08 only (LaraCollision)
    const AnimLibrary& anims_;
    const std::vector<collision::Dynamic>* ropeSolids_ = nullptr; // setRopeSolids
    vec3 mountedOrigin_{0};
    float mountedSpeed_ = 0;
    bool mountedPullable_ = true;
    Tuning t_;
    PlayerState s_;
    bool walk_ = false; // Actions::walk of the current tick (land() reads the chart's stick level 0x191)
    bool reseated_ = false; // this tick only (takeReseat)
    uint32_t placements_ = 0; // placements()
    uint32_t reindexes_ = 0; // reindexes()
    std::pair<int, int> lastReindex_{-1, -1};
    std::optional<vec3> ledgeHang_; // setLedgeHang()
    uint32_t shimmyRng_ = 0x2545F491u; // shimmyPick's generator [I: tru.exe's shared 0x8A9C78 g_LaggedFibRng is not ported]; seeded alike at every start, so replays repeat
    bool shimmyHustled_ = false; // the shimmy goes on from a hustle (node 33 then plays ledgeb_right_3); not saved: a restore mid-shimmy starts as from the idle [I]
    bool driveLanded_ = false; // driveLanded()
    ProxyTarget proxy_; // current chart-driven shape
    // approach(): phase 0 none, 1 walking up, 2 at the point (waiting for use()), 3 swimming. `entry` the node-173 entry playing
    // (its clips in turn); `raw*` her root as the clips alone move it, `fixPos` / `fixYaw` the warp spread over the entry.
    struct WalkUp {
        int phase = 0;
        UsePose pose;
        float dirYaw = 0, aimYaw = 0, timer = 0;
        std::vector<std::pair<std::string, bool>> entry;
        size_t clip = 0;
        float elapsed = 0, total = 0, clipBase = 0, rawYaw = 0;
        vec3 start{0}, rawPos{0}, fixPos{0};
        float fixYaw = 0;
        bool translates = false;
    } walkUp_;
    struct Settle { vec3 to{0}; float yaw = 0, left = 0; } settle_; // use()'s slide
    bool walkUpEntry();         // picks and starts the next entry; false: at the point
    void walkUpTick(float dt);
    void swimApproachTick(float dt);
    void swimUseTick(float dt);
    void swimIdle();
    void startWalkUpClip();      // the entry's clip walkUp_.clip, from its start
    // The crossfade window (0x441FB0 AnimLayer_StartClip's record r = *(L+0x7C), moved through by 0x43B870 AnimCrossfade_StepWindowMotion by the pattern's +0x18 mode):
    // mode 1 the speeds vOut / vIn along her forward axis, mode 2 the velocities vOutV / vInV (her frame), mode 0 the
    // incoming clip's root displacement `disp` (her frame) over the window.
    struct Fade {
        std::string clip;
        double time = 0;
        bool loop = false, mirror = false;
        float left = 0, total = 0, vOut = 0, vIn = 0;
        uint8_t mode = 1;
        vec3 vOutV{0}, vInV{0}, disp{0};
        float turn = 0, baseYaw = 0; // mode 3: the alignment's turn and her yaw when the window began (disp's frame)
    } fade_;
    // drive(): the current clip's start time and the seconds its lead holds the first frame (the fade) for root motion
    struct RootLead { double start = 0; float hold = 0; } rootLead_;
    // (the press edges of jump / drop live in PlayerState::buttons)
    double waveSeconds_ = 0;
    float cameraYaw_ = 0, cameraPitch_ = kCameraRestPitch, prevCameraYaw_ = 0;
    bool cameraKnown_ = false;
};

// ---- camera -----------------------------------------------------------------------------------
struct CameraState {
    vec3 position{0}, target{0};
    float yaw = 0, pitch = -0.0225f; // orbit angles; camera looks along yaw/pitch (tru.exe's rest pitch)
    vec3 up{0, 0, 1};              // spline cameras roll
    float fovDeg = 0;              // vertical; 0 = World::fovDeg (spline cameras use their own)
};
// The Wine harness's CAMFOLLOW (tools/wine-ref/src/chart.c): every frame end it writes g_camera +0x90 (position) and
// +0x150 proposedPoint (proposed point) = her position - (dx, dy, 0) x dist + (0, 0, height); tru.exe's next camera update reads its
// angles back from there (0x600200 LaraCamera_ProposePoint -> 0x5FF320 LaraCamera_AnglesFromProposedPoint), keeps its distance state +0x1D4 distanceState, and follows (0x600710 LaraCameraRewrite_Follow).
struct CameraFollow { float dx = 0, dy = -1, dist = 1264, height = 300; };
// A Wine unpinned take's camera (case "camera_at_key", our frame): the replay's orbit camera starts its update of trace
// tick `tick` from `pos` (World::seedCamera), its distance state the distance to the pivot.
struct CameraSeed { vec3 pos{0}; uint64_t tick = 0; };
struct SplineCamera; // a unit camera spline playing (Camera.cpp)

// ---- world ------------------------------------------------------------------------------------
struct Spawn {
    vec3 pos{0};
    float yaw = 0;
    bool fromIntro = false;
};

// ---- units, streaming, checkpoints (docs/formats/LEVELS.md "Streaming", docs/SAVES.md) -------
// Grapple-target intro (`*_ei_grapple_ceiling/_wall/_post` etc.): position in its unit's frame. Its intro data's 0x404
// block (tag 0x404, byte +4 flag, +8 throw range, +12 longest rope) overrides g_grapple's range and rope when the flag is
// set (tru.exe 0x698A70 Grapple_FindTargetDataBlock: instance +0x104 introData, else its parent's; 0x698AC0 Grapple_GetThrowRange / 0x698B40 Grapple_GetMaxRope) [O]; 0 = g_grapple's.
struct GrappleTarget {
    int32_t uid = 0;
    vec3 pos{0};
    GrappleKind kind = GrappleKind::Ceiling;
    float range = 0, rope = 0;
    int model = 0; // the object model carrying the grapple feature: offered while a section shows it (uber objects)
    vec3 sight{0}; // the grapple feature (0x6FF040 Grapple_GetTargetPoint: query 0xDE), where the line of sight ends (0x713090 Targeting_CastSightRay); == pos unless named
    bool pullable = true;
    float forceScale = 1;
};
// A `checkpoint` / `invis_checkpoint` intro: respawn transform in its unit's frame (tru.exe 0x5D40C0 LEVEL_SpawnPlayerAtCheckpoint).
struct Checkpoint {
    int32_t id = 0; // intro unique id
    vec3 pos{0};
    float yaw = 0;
};
// One unit's gameplay data in its own (render-terrain) frame.
struct UnitData {
    std::string name; // base name, "l4_pool" (pc-w\<name>.drm)
    collision::CollisionMesh col; // BVH not built; World merges the loaded units
    std::vector<formats::Portal> portals;
    std::vector<Checkpoint> checkpoints;
    std::vector<GrappleTarget> grapples; // *_ei_grapple_* intros, unit frame
    std::optional<Spawn> spawn; // findSpawn
    std::vector<formats::CameraSpline> cameraSplines; // formats::Unit::cameraSplines (reveal cameras)
    std::shared_ptr<const cdc::Drm> drm;
    // Progression (src/game/Progress.hpp): reward intros; cinematic intros whose script names chapter start
    // units (level ends); the unit's own track "<name>_mus_01" when it exists, else empty [I: played only while no
    // script `music` request has started a track; AUDIO.md §9.4].
    std::vector<Pickup> pickups;
    std::vector<formats::BirthIntro> births; // formats::birthIntros: what its reward urns give birth to (unit frame)
    std::vector<WeaponPickup> weaponPickups; // intros of ammoWeapon() objects
    std::map<int32_t, std::vector<std::string>> chapterLinks;
    std::string music;
    std::map<int32_t, std::string> cinematics; // cinematic_object intro -> the stream it plays (cine::introCinematic)
    std::vector<std::pair<uint32_t, uint32_t>> terrainGroupOf; // formats::Unit::terrainGroupOf: render terrain id -> terrain group
    std::string playerObject; // Lara outfit object of this unit (formats::Unit::playerObjectId name); empty if none
    std::vector<VehicleIntro> vehicles; // `motorcycle` intros (unit frame)
    bool flashlightSpot = false; // formats::Unit::flashlightSpot: the flashlight's spot is on here, else only its omni
    std::string skyObject;       // formats::Unit::skyObject name; empty = keep the current dome (unless skyClears)
    float skyOffsetZ = 0;        // formats::Unit::skyOffsetZ
    bool skyClears = false;      // formats::Unit::skyClears
    std::vector<BendIntro> bends;          // bend_* intros (game/Bend.hpp), unit frame
    std::vector<formats::Unit::Wind> wind; // formats::Unit::wind
    std::string weatherObject;             // formats::Unit::weatherObjectId name; empty = none
    uint32_t levelFlags = 0;               // formats::Unit::flags
    formats::Unit::RainMap rainMap;        // formats::Unit::rainMap (unit frame)
    // Every intro's +0x52 markerId marker id and position (unit frame), in intro order: water volumes resolve their flow and level
    // markers through them (tru.exe 0x69D690 WaterVolume_ResolveFlowMarkers / 0x7781D0 WaterVolumeNative_SetFlow / 0x6AC340 WaterVolume_HandleMessage mode 3; World::bindWater).
    // MarkerAnchor reads the intro's Euler rotation too (0x5BE0E0), e.g. instance 26.
    struct IntroMarker { int32_t uid = 0; uint16_t marker = 0; vec3 pos{0}, rotation{0}; };
    std::vector<IntroMarker> markers;
    // Class-30 breakable intros (game/Breakables.hpp: falling floors, breaking ledges, braced doors): intro matrix, unit frame.
    struct BreakableIntro { int32_t uid = 0; std::string object; glm::mat4 frame{1}; };
    std::vector<BreakableIntro> breakables;
    // Render payload a UnitLoader may decode off the main thread (ou-game: formats::loadLevelScene); null = none.
    std::shared_ptr<const scene::SceneData> scene;
    // Keep decoded objects alive from the worker's load through their use by scripts, physics, sound and FX.
    std::vector<std::shared_ptr<const cdc::Drm>> objectResources;
    std::shared_ptr<const audio::DecodedWaves> waves;
    std::shared_ptr<const physics::Scene::PreparedTerrain> terrain;
};
// Throws cdc::FormatError if pc-w\<name>.drm is missing or not a unit.
UnitData loadUnitData(const cdc::BigfileSet& bigfile, const std::string& name);
using UnitLoader = std::function<UnitData(const std::string& name)>;
class UnitStreamer; // Stream.cpp: the background loader thread
struct LoadedUnit {
    UnitData data;
    vec3 offset{0};        // world = unit frame + offset (portal relocation, tru.exe 0x5D13E0 STREAM_HookUnitPortalsBySignal)
    size_t markupBase = 0; // first index of this unit's markup in World::collision().markup
    std::map<uint32_t, bool> terrainDefaults{}; // authored state of groups changed by scripts
};
// tru.exe 0x5D13E0 STREAM_HookUnitPortalsBySignal (LEVELS.md "Streaming"): offset that places `unit` (its portal to `from`) at `from`'s matching portal.
std::optional<vec3> relocation(const UnitData& unit, const LoadedUnit& from);
// tru.exe 0x5C7CA0 Unit_BlendNeighbourLooks (docs/RENDERING.md "Neighbour units"): the weight a unit's look takes from the neighbour behind portal
// `p` (unit frame, moved by `offset`) at `pos` (the camera's focus: Lara). Inside the portal box grown by its radius r:
// (r - d) / r, d = distance to the portal plane, or to the quad's nearest edge when `pos` projects outside the quad
// (0x5C7690 Portal_PointInQuadDistance / 0x4A03B0 Segment_DistanceToPoint); 0 elsewhere.
float portalBlendWeight(const formats::Portal& p, vec3 offset, vec3 pos);
// The camera unit's look blended with its neighbours' (`others`: environment, portalBlendWeight): fog and water fog
// sets (colour, near, far), far plane, ambient and PSSM split fractions = (own + sum w x other) / (1 + sum w).
// Writes only those fields (and valid) of `out`.
void blendUnitLook(scene::Environment& out, const scene::Environment& own,
                   std::span<const std::pair<const scene::Environment*, float>> others);
class World;
// The look of World::currentUnit() at Lara (0x5C7CA0 Unit_BlendNeighbourLooks over its loaded portal neighbours). `environment` returns a
// loaded unit's render settings by name (null: skipped). `at`: the blend point, else Lara's position; tru.exe blends at the player
// instance (0x5E7920 Camera_GetUnitOrDefault), which a stream moves with Lara's root bone (0x455104), so cutscenes pass that.
void unitLook(const World& w, const std::function<const scene::Environment*(const std::string&)>& environment,
              scene::Environment& out, std::optional<vec3> at = std::nullopt);
struct CheckpointRef {
    std::string unit;
    int32_t id = 0;
    bool operator==(const CheckpointRef&) const = default;
};

// Lara's wetness (docs/GAMEPLAY.md "Wetness"; tru.exe object 0xFADF98 g_LaraWetness, ticked by 0x709D10 Wetness_UpdateFrame -> 0x6FF200 Wetness_TickRegions each game frame):
// seven body regions soak in water and dry slowly; the per-bone values follow their region along bone chains (0x6ED130 Wetness_UpdateBoneChain)
// and reach her shaders as the 4th skin-palette row (0x5B60F0 ModelInstance_SetBoneParamRows, mask 1 = x) = COLOR0.x: darker diffuse, wet sheen.
// Rain soaks exposed regions at a tenth of the water rate. Dirt (the y channel) remains unmodelled.
struct Wetness {
    static constexpr int kRegions = 7, kBones = 160;
    // lara.drm object data (also the lara_wetsuit_* outfits) [O]: +0xB70 wetnessMax max, +0xB78 wetnessDrying drying, +0xB84 wetnessSoaking soaking, per 30 Hz frame.
    static constexpr float kMax = 1.0f, kDry = 0.0002f, kSoak = 1.0f;
    std::array<float, kRegions> region{}; // +0x00
    std::array<float, kBones> bone{};     // +0x60 + 16 bone (.x)
    uint8_t water = 0;                    // +0x38: regions in water (message 0x641 -> 0x6ED050 Wetness_SetRegionMask; swimming 0x7F [O Wine])
    void tick(float frames, float rainSoak = 0); // frames = timeMult (dt / 33.3 ms)
    void soak() { region.fill(kMax); }    // larabase 67 (0x778140 LaraBase_Native67_SoakWetness -> 0x6ED510 Wetness_SoakAll)
    void reset() { *this = {}; }          // larabase 68 (0x778150 LaraBase_Native68_ResetWetness -> 0x6ED460 Wetness_Reset)
};

// A damaging collision primitive of a loaded object (Hazards.cpp; tru.exe 0x48E040 HInfo_GetPrimitiveDamage / 0x4923C0 Collision_ApplyHazardContactDamage), posed this tick.
struct HazardShape {
    int32_t uid = 0;
    int section = -1;  // uber section whose model holds it; -1 the object's own model
    int segment = 0;
    physics::PrimKind kind = physics::PrimKind::Box;
    vec3 size{0};      // box: full side lengths
    float radius = 0, length = 0;
    float damage = 0;  // what a touch costs (12345: dead)
    bool sensor = false;         // flag bytes 2-3 not 0: an overlap volume (flames, rollers); else solid collision
    vec3 last{0};                // its centre a tick ago (solid ones hurt only while they move)
    bool placed = false;         // `last` is set
    glm::mat4 local{1}, bind{1}; // in its segment; the segment's bind frame in the model
    int collider = -1;           // index of the collider carrying its segment, -1 none
    glm::mat4 world{1};
    bool active = false;         // its object is alive and present this tick
};
struct HazardHit { int32_t uid = 0; float damage = 0; uint64_t tick = 0; };
// Distance from the segment a-b to the shape's surface (negative inside a sphere / capsule, 0 inside a box).
float hazardDistance(const HazardShape& h, vec3 a, vec3 b);

// Traversal driven by something else than Player::tick (config `traversal: "chart"` / --traversal chart: Lara's state
// chart, src/game/ChartShadow.cpp, docs/re/PLAYER_CHART.md "Drive mode"). World::tick asks it in Player::tick's place;
// drive() returns false where the controller keeps the tick (the chart's boundary: swimming, the grapple, the bike,
// death, hit reactions, interactions, close combat), and the controller runs as before.
class PlayerDriver {
public:
    virtual ~PlayerDriver() = default;
    virtual bool drive(World& world, Player& player, vec2 move, const Actions& a, float dt) = 0;
    virtual nlohmann::json save() const = 0;           // the chart state for a save (docs/SAVES.md "chart")
    virtual void load(const nlohmann::json& j) = 0;    // null: start afresh
    // The gameplay camera mode the chart's states last asked for (state property 1102, tru.exe message 0x44E ->
    // CameraManager RequestMode 0x5E8210 CameraManager_RequestMode); -1 while it does not drive her or no state asked yet.
    virtual int cameraModeRequest() const { return -1; }
    // Lara's chart state while it drives her, else -1 (World reads its sensor properties 0x579 / 0x57A / 0x5AA: World::updateSense).
    virtual int chartState() const { return -1; }
};

class World {
public:
    World(collision::CollisionMesh col, AnimLibrary anims, Spawn spawn, Tuning tuning = defaultTuning());
    // Streaming world: `unit` at offset 0 plus its portal neighbours; Lara at `spawn` (unit frame), else
    // at the unit's player intro. Throws what `loader` throws for `unit`; failing neighbours are warnings.
    World(UnitLoader loader, const std::string& unit, AnimLibrary anims, std::optional<Spawn> spawn = {},
          Tuning tuning = defaultTuning());
    World(const World&) = delete;
    World& operator=(const World&) = delete;

    void tick(const Actions& a); // one kTickSeconds step; keeps the previous state for interpolation
    // Replay harness only (ou-game --no-enemies, chart-replay's per-case "no_enemies"): enemy AI is not ticked, so a
    // Wine take without enemy contact is not interrupted by attacks ours would make.
    void freezeEnemies(bool f) { enemiesFrozen_ = f; }
    // CPU time accumulated by tick() in Player::tick, the script runtime and the physics step (ou-game --frames reports the means).
    struct TickTimes { double scriptMs = 0, physicsMs = 0, playerMs = 0; } tickTimes; // playerMs: Player::tick (her mover)

    const collision::CollisionMesh& collision() const { return col_; }
    const AnimLibrary& anims() const { return anims_; }
    const Player& player() const { return player_; }
    // --traversal chart: who decides Lara's traversal (PlayerDriver); null = Player::tick (legacy).
    void setPlayerDriver(PlayerDriver* d) { driver_ = d; }
    PlayerDriver* playerDriver() const { return driver_; }
    const PlayerState& previous() const { return prev_; }
    const CameraState& camera() const { return cam_; }
    // The yaw the stick is read against (World::tick): while swimming the view's (the look point's line, which trails
    // the camera-to-pivot line in a turn), elsewhere the orbit's; a pinned yaw (pinStickYaw) instead when set.
    float stickYaw() const {
        if (stickYawPin_) return *stickYawPin_;
        const vec2 view(cam_.target - cam_.position);
        return lookPoint_ && glm::length(view) > 1e-3f ? std::atan2(view.y, view.x) : cam_.yaw;
    }
    // Input replays of Wine corpus cases (InputScript::cameraYaw): the stick reads against this world yaw every tick, as
    // tru.exe's pinned camera had it; nullopt (default): the camera's.
    void pinStickYaw(std::optional<float> yaw) { stickYawPin_ = yaw; }
    // Input replays of Wine takes with the camera matrix (InputScript::cameraRows, var_cam38 rows right / down / look):
    // tru.exe's g_camera +0x10 matrix rows that frame, which the chart's stick class (0x6F89A0 InputController_UpdateStickDirectionClass -> 0x195) reads; nullopt
    // (default): the live camera's.
    void pinCameraRows(std::optional<std::array<vec3, 3>> rows) { cameraRowsPin_ = rows; }
    const std::optional<std::array<vec3, 3>>& cameraRowsPin() const { return cameraRowsPin_; }
    // Replays only (--camera-follow, a case's camera_follow): the Wine harness's CAMFOLLOW, the orbit camera's position
    // and proposed point put at her position - (dx, dy) x dist + (0, 0, height) before every update, as chart.c writes
    // g_camera +0x90 position / +0x150 proposedPoint between frames; the update then runs as in play from there. nullopt (default): play.
    void pinCamera(std::optional<CameraFollow> f) { cameraPin_ = f; }
    void seedCamera(std::optional<CameraSeed> s) { cameraSeed_ = s; }
    const CameraState& previousCamera() const { return prevCam_; }
    // Field camera view (World::tick): on, and its zoom 0..1 (the app draws the g_binoculars viewfinder).
    bool fieldCamera() const { return fieldCamera_; }
    float fieldZoom() const { return fieldZoom_; }
    uint64_t ticks() const { return ticks_; }
    void setTicks(uint64_t t) { ticks_ = t; } // a load (save::apply): the clock the waves and stream timers run on
    // Switches, doors, trigger volumes/planes, push blocks (src/script). Set its bigfile before ticking;
    // the single-mesh constructor has no units: give it them with script().setUnits.
    script::Runtime& script() { return script_; }
    const script::Runtime& script() const { return script_; }
    // Object collision and physics doors (src/physics, docs/formats/PHYSICS.md): the solid primitives of script()'s
    // doors and push blocks are collision().dynamics (following their pose); rigid-body doors swing on a hinge.
    const physics::Scene& physics() const { return physics_; }
    bool sendUberCommand(int32_t uid, uint32_t commandIndex);
    // A bullet in direction `dir` struck uber object `uid`'s collision: an impulse on each of its simulated joints that
    // has a range watch (tru.exe: the bullet's Havok impulse; l1 column 32 section 12 slides out of its range and takes
    // trigger 15). Zero `dir`: along each joint's axis.
    void uberShot(int32_t uid, vec3 dir = vec3(0));
    // Joints with a sound whose bodies are awake, as of this tick (tickObjects -> collectJointSounds; tru.exe's joint-sound
    // manager 0x4F3540 JointSoundManager::Update, docs/formats/AUDIO.md §9.16): simulated uber joints and the class-34 rigid bodies' own joints.
    const std::vector<JointSound>& jointSounds() const { return jointSounds_; }
    // Where scripted object `uid`'s origin stands now: its intro position, moved by its script offset (a fallen or
    // carried body), socket attachment or three-axis joint (push blocks, Thor pillars). A marker without a
    // script reports its loaded intro position. An absent object returns nullopt.
    std::optional<vec3> objectOrigin(int32_t uid) const;
    // The three-axis joint the object's model 0 rides (a body free on the floor: push blocks, Thor pillars), null none.
    const physics::Joint3* slide(int32_t uid) const { return const_cast<World*>(this)->uberSlide(uid); }
    // Simulated three-axis joint (type 7: the Thor pillars) `joint` of object `uid`, null when it does not exist.
    const physics::Joint3* uberJoint3(int32_t uid, int32_t joint) const {
        const auto rt = uberRuntime_.find(uid);
        if (rt == uberRuntime_.end()) return nullptr;
        const auto it = rt->second.joints3.find(joint);
        return it == rt->second.joints3.end() ? nullptr : &it->second;
    }
    // Simulated uber joint `joint` (UberObjectData::joints index) of object `uid`, null when it does not exist (yet).
    const physics::Joint1* uberJoint(int32_t uid, int32_t joint) const {
        const auto rt = uberRuntime_.find(uid);
        if (rt == uberRuntime_.end()) return nullptr;
        const auto it = rt->second.joints.find(joint);
        return it == rt->second.joints.end() ? nullptr : &it->second;
    }
    // Class 34. Native joint index and one-based limit axis. A planar marker exposes slides 1/2 and turn 3.
    const physics::Joint1* rigidJoint(int32_t uid, int32_t joint, int32_t axis) const;
    // Section states of uber object `uid` (UberObjectData::sections order; 0xFFFFFFFF = in a transition), null before its
    // first use.
    const std::vector<uint32_t>* uberState(int32_t uid) const {
        const auto it = uberStates_.find(uid);
        return it == uberStates_.end() ? nullptr : &it->second;
    }
    // Inspect only initialized sections. Preparing a dormant mechanism can fire its entry actions.
    const auto* uberSectionState(int32_t uid, size_t section) const {
        const auto it = uberRuntime_.find(uid);
        return it != uberRuntime_.end() && section < it->second.sections.size() ? &it->second.sections[section] : nullptr;
    }
    bool uberHolds(int32_t uid, std::span<const formats::UberCondition> conditions) const;
    // Script objects playing an animation-list clip this tick (switches / doors: their pull / open and held idle
    // clips; uber objects: every section whose anim component runs a clip, one entry each; anim-graph objects: their
    // state / transition clip, e.g. light fixtures' on / off): for their clip effect events (EFFECTS.md).
    struct ObjectClip {
        int32_t uid = 0;
        std::string object, clip; // objectlist name, animation-list name
        double t = 0, duration = 0; // seconds into the clip, its length
        bool loop = false;
        glm::mat4 model{1};       // intro frame
        int section = -1;         // the uber section playing it, -1 not an uber section
        std::optional<double> advanceFrom = {}; // non-looping graph clip's own cursor before this tick, even on restore
    };
    std::vector<ObjectClip> objectClips() const;
    // Posed segment frames (object frame) of an animation graph, switch / door or uber section; empty = bind pose.
    std::vector<glm::mat4> objectBones(int32_t uid, int section = -1) const;
    // Uber objects whose model-0 section was removed (action 28: broken urns, exploded barrels); drawn no more.
    std::set<int32_t> removedObjects() const;
    int32_t heldPortable() const { return held_; } // the portable Lara carries, 0 none
    // The key items stowed on her (at most 8: Lara's slots, tru.exe 0x6E7DC0 Lara_StowPortable), oldest first.
    const std::vector<int32_t>& stowedPortables() const { return stowed_; }
    // The receptacle portable `uid` is inserted in, 0 none (docs/GAMEPLAY.md "Inserting a portable").
    int32_t insertedIn(int32_t uid) const { const auto it = inserted_.find(uid); return it == inserted_.end() ? 0 : it->second.receptacle; }
    // Lara's query points (tru.exe 0x719520 Lara_FindEngagementRecord / 0x715DD0 Lara_GetEngageQueryPoints, [O] Wine): her feet + z0, + step, + 2 x step, z0 = sensor shape
    // +0x10 z0 (-25 cm) and step = half its +0x20 height (225 cm), x 3.1605: -79.01, 276.54, 632.10 above her feet.
    static constexpr float kEngageZ0 = -25 * 3.1605f, kEngageStep = 225 * 3.1605f * 0.5f;
    // The record Lara engages now (0x719520 Lara_FindEngagementRecord, docs/GAMEPLAY.md "Inserting a portable"): `uid` the instance (an uber
    // section's object with `section` >= 0), `record` in its current set; uid 0 none.
    struct Engaged {
        int32_t uid = 0;
        int section = -1;
        const physics::Engagement* record = nullptr;
        vec3 origin{0};   // the record frame's origin (tracker +0xB0, 0x704730 Engagement_StartSwitchUse)
        glm::mat3 turn{1}; // the instance's (an uber section's) rotation: segment 0's matrix, instance +0x90
    };
    Engaged engaged();
    // Optional observer of the actual engagement scan. Running an extra scan can initialize dormant mechanisms.
    std::function<void(int32_t, int, const physics::Engagement&, vec3, const char*)> onEngagement;
    const physics::Joint1* pressurePlate(int32_t uid) const {
        const auto it = plates_.find(uid);
        return it == plates_.end() ? nullptr : &it->second;
    }
    const physics::Swing* uberSwing(int32_t uid, int32_t joint) const {
        const auto rt = uberRuntime_.find(uid);
        if (rt == uberRuntime_.end()) return nullptr;
        const auto it = rt->second.swings.find(joint);
        return it == rt->second.swings.end() ? nullptr : &it->second;
    }
    std::optional<vec3> uberSectionMarker(int32_t uid, int32_t section, int marker);
    const formats::UberObjectData* uberDefinition(int32_t uid) const {
        const auto it = uberData_.find(uid);
        return it != uberData_.end() && it->second ? &*it->second : nullptr;
    }
    // The interaction icon now (0x70E3B0 Player_UpdateHelperObject, docs/formats/UI.md §11): the instance it marks, the icon object (record +0x54,
    // 52 fx_saving_grab_prompt) and the icon instance's place: `pos` (record frame origin + offset) and `turn` (the marked instance's rotation,
    // which the icon instance takes); uid 0 none. Set at the end of each tick.
    struct Prompt {
        int32_t uid = 0;
        uint16_t object = 0;
        vec3 pos{0};
        glm::mat3 turn{1};
    };
    const Prompt& prompt() const { return prompt_; }
    // Lara's sensor (tru.exe player +0x854 PlayerSense, docs/formats/UI.md §11.6): the chart state whose properties are in force (0x57A: 0x6ECAF0
    // PlayerSense_SetTypeEnables, 0x579: 0x6FEDE0 PlayerSense_ActivateShape, 0x5AA: 0x7682F0 PSCPF_SetEngagedInstanceInUse), -2 none yet; whether category 3 (engagement) scans; the instance
    // in use (tracker +0x12C), 0 none. legacyChartState: the chart state the legacy controller's state stands for, -1 none.
    int senseState() const { return senseState_; }
    bool senseScans() const { return senseScan_; }
    int32_t inUse() const { return inUse_; }
    int legacyChartState();
    int chartStateFor(State st, std::string_view clip, bool walkUp, bool drawn); // legacyChartState of those
    // Chart state `st`'s sensor properties in force (the state's chain, then the root's: 0x785CC0 ChartAgent_ApplyStateChainProperties): 0x57A's value
    // and 0x5AA. Null without Lara's chart data.
    struct SenseRule { int disable = 0; bool lock = false; };
    std::optional<SenseRule> senseRule(int st);
    // The rope's pull on the Mounted grapple target she is braced against (Objects.cpp); true while it drives a joint.
    bool pullGrappled(const Actions& a);
    bool applyGrappleStroke(const GrappleTarget& target, float dt);
    // The anim-graph object whose "use" record (kind 8) she engages on this interact press, 0 none (Objects.cpp).
    int32_t engagedUse(bool pressed);
    // The switch whose use waits on her walk-up (Player::approach) and where she ends: World::useSwitchClip's stand point.
    Prompt prompt_;
    void updatePrompt();
    // Each chart state's sensor rule and the states by their anim request's clip, loaded with her chart on first use (null without game data).
    struct SenseTable {
        std::vector<SenseRule> rules;              // by chart state
        std::unordered_map<std::string, int> clips; // lowercased request clip -> the first state requesting it
    };
    std::shared_ptr<const SenseTable> senseTable_;
    bool senseLoaded_ = false, senseScan_ = true;
    int senseState_ = -2;
    int32_t inUse_ = 0, engagedUid_ = 0; // engagedUid_: last tick's engaged instance (tracker +0xA0)
    const SenseTable* senseTable();
    void updateSense();
    bool refusesUse(const script::Object& o, const physics::ObjectPhysics& p, const physics::Engagement& e, vec3 centre);
    struct PendingUse {
        enum What { Use, Pickup, Insert, Portable, PickupPlaying, PickupStowing };
        int32_t uid = 0; // the object (Use, Insert: the receptacle), the pickup's intro id (Pickup)
        vec3 pos{0};
        float yaw = 0, settle = 0; // settle < 0: over the whole clip (record +0x4C -1)
        int section = -1;          // an uber section's record
        What what = Use;
        const physics::Engagement* record = nullptr; // Insert: the receptacle's record
    } pendingUse_;
    // The insert / remove clip playing (World::startInsert / startRemove): the record, the clip, its event frame (30 Hz;
    // 0x4D insert, 0x50 remove; -1 none: at the state's end)
    struct Inserting { Engaged at; std::string clip; int frame = 0; } inserting_, removing_;
    bool startInsert(script::Object* held, const Engaged& at, const std::optional<PendingUse>& slide);
    bool startRemove(const Engaged& at);
    // The last slide's time for record +0x4C (30 Hz frames; -1: over the whole clip, 0x72C8A0 Player_UpdateStowAlignTarget_guess)
    static float settleSeconds(const physics::Engagement& e) { return e.settleFrames < 0 ? -1.0f : float(e.settleFrames) / 30.0f; }
    std::optional<Player::UsePose> usePose(const physics::ObjectPhysics* ph, const glm::mat4& frame, const physics::Engagement& e);
    // A use record's stand point (0x703B50 Engagement_ComputeSwitchUsePose_guess pose type 3: the instance's HInfo marker), nullopt otherwise.
    std::optional<Player::UsePose> usePose(const script::Object& o, const physics::Engagement& e, int section = -1);
    // Where object `uid`'s engagement records are now (world centres of its current sets; uber objects: every section's),
    // kind 0 = any live record. ou-game --autopilot steers Lara to them (app/game/Autopilot.hpp).
    std::vector<vec3> engagementCentres(int32_t uid, int kind = 0);
    // Model-space motion of uber object `uid`'s section `section` riding its simulated hinge / prismatic joint (each
    // section is an instance of its own model, 0x4D3DA0 UberObject_CreateSectionInstances: the grapple handles' model 1), nullopt without one; `removed`
    // reports action 28 on that section.
    std::optional<glm::mat4> uberSectionBody(int32_t uid, int32_t section, bool* removed = nullptr) const;
    // Unit-frame motion of grapple target `uid`'s feature (on object model `model`) since its intro (Objects.cpp).
    glm::mat4 grappleTargetMotion(int32_t uid, int32_t model) const;
    // A unit's grapple target where its feature is now, world frame (Combat.cpp); by uid: nullopt when none is loaded.
    GrappleTarget liveGrapple(const GrappleTarget& g, vec3 offset) const;
    std::optional<GrappleTarget> grappleTargetNow(int32_t uid, bool bindPose = false) const;
    // Skin palette (model space) of uber object `uid`'s section `section` at the animation its section instance's anim
    // component plays (transitions 0x4D4A00 UberSection_StartTransition, state actions 2 / 3 0x4D86A0 UberSection_ExecuteStateAction), nullopt while it stands in the bind pose.
    std::optional<std::vector<glm::mat4>> uberSectionPose(int32_t uid, int32_t section) const;
    // The object model uber section `section` draws now (instance +0x234: its record's +0x18 initialModel until state action 1 sets
    // another), -1 unknown; `record` (optional) receives the record's model.
    int32_t uberSectionModel(int32_t uid, int32_t section, int32_t* record = nullptr) const;
    uint32_t uberHiddenGroups(int32_t uid, int32_t section) const; // -1: the intro's own mesh
    uint64_t visibilityVersion() const { return script_.visibilityVersion() + sectionVisibilityVersion_; }
    // Uber objects whose model-0 section (the object's own mesh, formats::loadLevelScene) draws another model now
    // (state action 1: ms_uo_break_pipe's broken pipe).
    std::set<int32_t> switchedObjects() const;
    // Uber state action 0x1A set instance +0x1C flags_1C bit 2 on it (0x19 clears it): no grapple target (0x6ECCA0 Grapple_IsValidTarget).
    bool uberGrappleOff(int32_t uid) const {
        const auto it = uberRuntime_.find(uid);
        return it != uberRuntime_.end() && it->second.grappleOff;
    }
    // Does a live section of uber object `uid` draw object model `model` now? True for objects without uber data (yet):
    // their models are not sections. A grapple feature on model > 0 is a target only then (tru.exe walks the features of
    // the section instances' current models, query 0x14C).
    bool uberShowsModel(int32_t uid, int32_t model) const {
        const auto rt = uberRuntime_.find(uid);
        const auto data = uberData_.find(uid);
        if (rt == uberRuntime_.end() || data == uberData_.end() || !data->second) return true;
        for (size_t i = 0; i < rt->second.sections.size(); ++i)
            if (!rt->second.sections[i].removed && uberSectionModel(uid, int32_t(i)) == model) return true;
        return false;
    }
    // Hit message 0x11C on an uber object's sections (0x6D4690 UberObjectSection_TR8_OnHitMessage): shots, Mjolnir's bolts, the ground pound.
    void damageObject(int32_t uid, float damage, int damageClass);
    // Class-30 breakables of the loaded units (Breakables.cpp, docs/GAMEPLAY.md "Breakables"): whole they collide and
    // carry markup as their piece models; Lara's contact (standing on one, hanging from its ledge, on its pole or beam)
    // or enough hits of a listed damage class start the record's action: the break, at once or after its delay; then
    // every piece is a loose rigid body and the collision and markup are gone. `breakablePieces`: each piece's model
    // and world frame now (the app draws them; `shake` = the jitter amplitude while it waits). `breakBreakable`: the
    // script message 0x2C (break by action id). `brokenNow`: those that broke this tick.
    enum class BreakPhase : uint8_t { Whole, Waiting, Broken };
    struct BreakablePiece { int32_t uid = 0; int piece = 0, model = 0; glm::mat4 world{1}; BreakPhase phase = BreakPhase::Whole; vec3 shake{0}; glm::mat4 frame{1}; };
    std::vector<BreakablePiece> breakablePieces() const;
    std::optional<BreakPhase> breakablePhase(int32_t uid) const; // nullopt: not a breakable of the loaded units
    bool breakBreakable(int32_t uid, int actionId);
    const std::vector<int32_t>& brokenNow() const { return broken_; }
    // Contact hazards (Hazards.cpp): the damaging collision primitives of the loaded objects as posed this tick, and
    // the touches that hit Lara this tick.
    const std::vector<HazardShape>& hazards() const { return hazards_; }
    const std::vector<HazardHit>& hazardHits() const { return hazardHits_; }
    // An explosion record's area hit at `at` (0x69F1E0 Combat_AreaHit): targets, Lara, damageable objects, loose bodies.
    void blast(vec3 at, const ExplosionRecord& x, int32_t parent = 0);
    // Enemies of the loaded units (src/game/ai), ticked after Lara; registered in `targets`. Set its bigfile
    // before ticking (as script()).
    ai::Enemies& enemies() { return enemies_; }
    // FNV-1a digest of the simulated state (Lara, camera, health/air, rigid bodies, object collision, script objects
    // and their fields, enemies): equal digests at a tick = the same simulation (render-rate tests, ou-game log).
    uint64_t stateHash() const;
    // stateHash's digest per subsystem part ("player", "camera", "bones", "body <i>", "object <uid> <name>",
    // "enemy <uid>", "uber <uid>", ...), in a fixed order: where two runs differ (save tests).
    // Save comparison includes the full per-uid records for active and unloaded mechanisms.
    std::vector<std::pair<std::string, uint64_t>> stateParts(bool compareSave = false) const;
    // Save games (src/save): ai::Enemies::restore, then the loaded units' enemies come back from it at once.
    void restoreEnemies(const nlohmann::json& j);
    // The World's own running state for saves: the orbit camera (focus lag, desired point, mode blend, look-idle clock),
    // Lara's hair particles, the unit the scripts were last told she is in. restoreRuntime after restore() (a load
    // continues them bit for bit); bad / null json: left as restore() seeded them.
    nlohmann::json serializeRuntime() const;
    void restoreRuntime(const nlohmann::json& j);
    // Only an exact live load resumes the interaction. Checkpoint loads put a new player on the intro.
    nlohmann::json serializeInteraction() const;
    void restoreInteraction(const nlohmann::json& j);
    void restoreWorldRuntime(const nlohmann::json& runtime); // environment and constraints, independent of the live controller
    const ai::Enemies& enemies() const { return enemies_; }
    float fovDeg = 60.0f; // vertical FOV, from config
    // Scripted reveal camera (Camera.cpp, docs/GAMEPLAY.md "Cameras"): a unit camera spline replaces the orbit
    // camera until it ends; Lara's stick is zeroed meanwhile when a script disabled her control (larabase 56).
    bool splineCameraActive() const;
    uint32_t activeCameraType() const;
    // The unit whose camera spline is playing (its tracks are in that unit's frame), else the current unit: the unit the
    // renderer's portal walk starts from (a l2_puzzleroom spline seen from l2_hubhall must not clip to hubhall's portals).
    const std::string& cameraUnit() const;

    // State blended between the last two ticks (alpha in [0,1]).
    PlayerState interpolated(double alpha) const;
    CameraState interpolatedCamera(double alpha) const;
    // Lara's model-space bone matrices (crossfaded clips + simulated hair), blended between the last two
    // ticks; skin with anim::skinPalette and place with Player::modelMatrix(interpolated(alpha)).
    std::vector<glm::mat4> pose(double alpha) const;
    // What the limb locks and the head look-at did on the last tick, and a bone's origin in the world then (tests,
    // self-test probes `ik.*` / `pose.bone.*`); nullopt for a bone the skeleton has not.
    const IkReport& ik() const { return ik_; }
    // Shared anim section 1 (script flinch or portable carry).
    const FlinchState& flinch() const { return flinch_; }
    const anim::AnimController& flinchSection() const { return flinchAnim_; }
    std::string_view upperClip() const {
        return flinchAnim_.layers() ? anims_.nameOf(flinchAnim_.layerStates().back().clip) : std::string_view{};
    }
    std::optional<vec3> boneWorld(int bone) const;

    // Streaming (empty units() for the single-mesh constructor).
    const std::vector<LoadedUnit>& units() const { return units_; }
    int32_t precipitationHeight(vec3 position) const;
    const LoadedUnit& currentUnit() const { return units_.at(current_); } // the unit Lara is in
    uint64_t unitsVersion() const { return unitsVersion_; } // bumped whenever units() changes
    // Where the last level load put Lara (its spawn: the intro / checkpoint / save position), in the world frame.
    // tru.exe keeps the exterior cell group's view there: exterior terrain draws translated by (eye - this)
    // (render::FrameOptions::exteriorOrigin; docs/formats/LEVELS.md).
    vec3 exteriorOrigin() const { return exteriorOrigin_; }
    uint64_t levelLoads() const { return levelLoads_; } // enterUnit calls: level loads (new game, chapter, save)
    std::vector<std::string> warnings;                      // streaming problems (missing neighbours, ...)
    // Background streaming (ou-game): portal neighbours load on a worker thread through `background` (empty = load
    // synchronously, the default) and join the world kStreamTicks after they were asked for, waiting then for a late
    // load, or at once when Lara crosses into one (tru.exe blocks there too). Level loads still wait for them. Same
    // units, offsets and collision as synchronous loads, at fixed ticks: replays stay deterministic.
    static constexpr uint64_t kStreamTicks = 60; // [I] one second
    void setAsyncStreaming(UnitLoader background);
    bool streaming() const { return !pending_.empty(); } // neighbour loads asked for, not yet joined
    void finishStreaming() { joinStreams(true); }         // join them now (tests)
    // Drops every unit, loads `unit` and its neighbours, spawns Lara at `spawn` (world frame), else at
    // checkpoint `checkpointId` of that unit, else at its player intro. New slots supply their original
    // stream frame so that world-space poses, camera and physics still agree. Otherwise the origin is zero.
    void enterUnit(const std::string& unit, std::optional<Spawn> spawn, int32_t checkpointId = 0, const nlohmann::json* runtime = nullptr);
    // Death (the black wipe's end, Combat.cpp) = tru.exe "Restore Game" 0x557130 SAVE_RestoreGame: the checkpoint save comes back
    // (restoreCheckpointSave) and Lara is born at the checkpoint's intro, else the start unit's spawn, at full health.
    void respawn();
    void loadCheckpoint(); // restore the committed buffer from a menu save, without marking a death
    uint32_t respawns() const { return respawns_; } // deaths restored so far (the app resets its audio as after a load)
    const std::optional<CheckpointRef>& checkpoint() const { return checkpoint_; }
    void setCheckpoint(std::optional<CheckpointRef> c) { checkpoint_ = std::move(c); pendingCheckpoint_.reset(); }
    // The checkpoint save (docs/GAMEPLAY.md "Checkpoints and respawn"; tru.exe "Save Game" 0x5570F0 SAVE_SaveGame): the world as it
    // was at the end of the tick in which a checkpoint was activated, a reward was collected with a checkpoint active
    // (0x5DB6A0 Rewards_Collect posts the checkpoint its activation again) or the level started (0x5D40C0 LEVEL_SpawnPlayerAtCheckpoint saves after Lara's birth):
    // the clock, collected / born / found, grenades, the light, scripts (with music and reverb), enemies, vehicles,
    // weapons with clips / reserves / adrenaline, objects with the physics scene, hinge limits and water levels.
    // Null until the first tick ends (and after a load of a save without one: that tick's state stands in).
    nlohmann::json serializeCheckpoint() const;
    const nlohmann::json& checkpointSave() const { return checkpointSave_; }
    void setCheckpointSave(nlohmann::json j);
    // Autosaves the scripts requested (uisavemenu 5, after cinematics) and reward commits at the same checkpoint.
    uint32_t autosaveRequests() const { return autosaveRequests_; }
    std::set<int32_t> collected; // intro ids of picked-up items (Pickup::id); saved
    std::array<int, 3> found{};  // treasures and relics collected (PDA counts), health packs carried; saved
    // Born treasures (Pickup::id of pickups with a parent): their urn broke (uber state action 0x13, World::uberAction),
    // whatever broke it. One lies at the urn's marker until collected; saved with the urns' uber state and kept as long
    // (a load replaces both).
    std::set<int32_t> born;
    // An intro of the loaded units is in the world: a script or cinematic introduced it (script::Runtime::born) or its
    // urn gave birth to it. bornVersion changes with `born` (the app rebuilds its scene, as for visibilityVersion).
    bool introduced(int32_t uid) const { return formats::isBornUid(uid) ? born.contains(uid) : script_.born(uid); }
    uint64_t bornVersion() const {
        uint64_t v = born.size();
        for (const int32_t id : born) v = v * 1099511628211ull + uint32_t(id);
        return v;
    }
    // Lara's maximum health now: the data's x PLAYER TAILORING's health level x (1 + relics collected / 6)
    // (tru.exe 0x6E7990 Player_GetMaxHealth; Progress.hpp kRelicCount).
    float maxHealth() const;
    int relicsFound() const;
    int chapter = 0;             // kChapters index being played; saved
    bool treasureHunt = false;   // Treasure Hunt (after the ending: revisiting chapters for what is left); saved
    // Pad rumble and camera shake (game/Feedback.hpp): stepped each tick, read only by the app (motors, render camera).
    // Not saved: every sequence lasts seconds [I: a looping padshock running at a save stops at load].
    Rumble rumble;
    CameraShake cameraShake;
    // Lara's outfit object (objectlist.txt name, pc-w\<outfit>.drm): `costume` when one is chosen, else `levelOutfit`.
    // Rendering follows it; setOutfitRig re-rigs the pose skeleton.
    std::string outfit = "lara";
    // The level's own outfit: the level-load unit's (UnitData::playerObject, set by enterUnit), or a save's. Saved.
    std::string levelOutfit = "lara";
    // EXTRAS OUTFITS choice (ui::kCostumes object), kept over level loads and saves; empty = levelOutfit. The app keeps
    // it in save::Profile. wear() sets it and dresses Lara now (the app re-skins her on the next frame).
    std::string costume;
    void wear(std::string c) { costume = std::move(c), outfit = costume.empty() ? levelOutfit : costume; }
    void setOutfitRig(const cdc::Drm& drm); // rigOutfit on the pose library, then a pose reset
    // Lara's hidden draw groups (bit n-1 hides group n): the scripts' (script().playerHiddenGroups()) with the
    // wetsuits' face mask (group 1) only while she swims and their stowed gear (2) never (GAMEPLAY.md "Thor's gear").
    uint32_t laraHiddenGroups() const;
    // Starts chapter `n` (kChapters) at its start unit's player intro and announces it; respawns fall back there.
    // `chosen`: the secondary picked for a level started from the menu (chapterLoadout). Throws as enterUnit.
    void startChapter(int n, std::optional<Weapon> chosen = std::nullopt);
    // New Game (the menu reuses this World, after startChapter): every object is built afresh, as a save load does; `born` goes with the urns.
    void resetObjects();
    // The chapter-start message: generalbank's game script (type 6 fn 30) Sends id = chapter on its +924 channel
    // "mc_CinematicData"; the start unit's script receives it in OnMessage and enters state 1, which activates the
    // chapter's intro cinematic (l4 13929 -> 5484, l5 17775 -> 7530, l7 19597 -> 9071; GAMEPLAY.md "Chapter starts").
    // Delivered next tick.
    void announceChapter() { script_.sendMessage(script::channelId("mc_CinematicData"), uint32_t(chapter)); }
    // Called when a script activates a cinematic_object that has a stream (UnitData::cinematics), between its cinematic
    // events 0 and 1, before a level end's chapter change (`levelEnd`). ou-game plays the cutscene here
    // (src/app/game/Cinematic.*); unset = skipped. Afterwards World places Lara and the bikes where the stream leaves
    // them (its header tails, 0x455D90 CinematicHandler_PlaceInstancesAtTails).
    std::function<void(const std::string& cinematic, bool levelEnd)> onCinematic;
    // A script call the playing stream's effect events make (command 0x33, CINEMATICS.md "Stream effect events"): runs intro `uid`'s vt 45 handler
    // with `id` (the prologue corridor's cinematic_object event 8 at frame 85 switches its rubble terrain group back on). No-op when no stream plays.
    void cinematicStreamEvent(int32_t uid, uint32_t id);
    // `ou-game --cine`: starts `stream` as its cinematic_object would (event 0: hides what the script hides, e.g. l1_seatop's yacht 998), then streams events reach it.
    void beginCinematic(const std::string& stream);
    // One 60 Hz world tick under a playing cutscene (onCinematic's player calls it per tick of stream time): tru.exe's game loop keeps running while a stream
    // plays (scripts, clocks, wipes, physics, enemies; CINEMATICS.md "Game loop during a stream"); the player gives no input, the stream's script took
    // Lara's control. A cinematic with a stream that a script activates in these ticks stops the playing one (cinematicReplaced) and plays after its end;
    // activations of streamless cinematics wait for the end too.
    void tickWhileCinematicPlays() { tick(Actions{}); }
    // A script activated another cinematic_object with a stream while one plays: tru.exe's stream open stops the playing stream first (0x58A7B0 -> 0x58A7E8
    // MultiplexStreamImpl::Stop 0x585980 -> release 0x57FFE0, "!! STOPPING old cinematic %s to play %s. THERE CAN BE ONLY ONE" 0x850E10; Wine: 320_hel_boss
    // opened at 340_hel_endgame frame 1350 stops 340, 342_hel_endgame stops 320 47 ticks later). The player then ends the stream at once, without its
    // later script calls; World runs the end as a natural one's (placement at the tails, event 1) and then plays the new one. Only for streams World
    // started (checkLevelEnd): `ou-game --cine` (beginCinematic) keeps the requested stream [I: tool mode].
    bool cinematicReplaced() const { return cinematicReplaced_; }
    // The skip of the playing cutscene: the cinematic base's own logic (script type 3523 function 6, prompt type 3581 function 3; CINEMATICS.md "Skipping"),
    // on its members. PromptToggle = input action 13 (Crouch / Roll: Left Ctrl, pad B): opens the "SKIP CINEMATIC?" prompt once the skip clock is done and the
    // instance is skippable, closes it again (the clock re-arms for 0.4 s). Confirm = action 14 (Jump: Space, pad A) while the prompt shows: black at once
    // and skipRequested; the player then ends the stream and World runs the end as for a natural one (placement, event 1 with its fades, end helper).
    enum class CinematicSkipInput { PromptToggle, Confirm };
    void cinematicSkipInput(CinematicSkipInput input);
    bool cinematicSkipPromptShown() const;
    bool cinematicSkipRequested() const { return cinematicSkipRequested_; }
    // A level end leaves the chapter: called after its cinematic and its scripts' last events, right before
    // startChapter(next) builds the next one (tru.exe 0x5DF760 GAMELOOP_LevelChange -> 0x593D10 SOUND_StopAllWorldSounds stops every sound and the music there).
    std::function<void(int next)> onLevelChange;
    // Called again and again while a level load (enterUnit: new game, chapter, save, respawn) waits for its units on the
    // background streamer (setAsyncStreaming); it should sleep a few ms. ou-game redraws its loading screen there
    // (tru.exe 0x5DDDF0 MainG2_LoadingFrame). Unset, or without async streaming, level loads block (synchronous).
    std::function<void()> onLoadWait;
    const std::vector<Pickup>& pickedUp() const { return pickedUp_; } // last tick (world-frame positions)

    // An object's physical data by name for worlds without a bigfile (tools, synthetic levels); with one it is read
    // from the object's DRM on first use.
    void setObjectPhysics(const std::string& name, physics::ObjectPhysics p) {
        objectPhysics_[name] = std::make_shared<const physics::ObjectPhysics>(std::move(p));
    }
    // Save/load helpers. Markup index <-> (unit, index in that unit); -1 / nullopt when not loaded.
    void rebuildRestoredObjects(const std::string& owner = {}, int item = -1); // colliders and optional handhold before the first tick
    std::optional<std::pair<std::string, int>> markupOwner(int index) const;
    int markupIndex(const std::string& unit, int local) const;
    // Replaces Lara's state (world frame) and the camera orbit; no interpolation across the jump.
    void restore(const PlayerState& s, float camYaw, float camPitch);
    void seeCamera(float yaw) { player_.seeCamera(yaw); } // the view yaw her last tick swam by (Player::seenCameraYaw), after a load

    // Interactive water (src/game/Water): ripple field + splash droplets around Lara, ticked with the world.
    const WaterSim& water() const { return water_; }
    bool lightEnabled(std::string_view unit, uint32_t lightId) const;
    // Render terrain `terrainId` of loaded unit `unit` is drawn: a `terraingroup` SetEnabled(false) of its terrain group hides it with its collision
    // (0x5C2440 TerrainGroup_SetEnabled; l3_main_bedroom's prologue rubble 12029 is hidden while 001_pro_corridor plays).
    bool terrainDrawn(const LoadedUnit& unit, uint32_t terrainId) const;
    uint64_t terrainVersion() const { return terrainVersion_ + script_.overlayVersion(); }
    // Script markup.SetEnabled: disabled markup keeps its index but its type becomes kMarkupDisabled (no traversal).
    static constexpr uint8_t kMarkupDisabled = 0xFF;
    bool markupEnabled(const std::string& unit, uint16_t id) const { return !disabledMarkup_.contains({unit, id}); }
    uint64_t lightsVersion() const { return lightsVersion_; }
    // One-off splash on the active surface (shots, hazards, scripted impacts).
    void splashWater(vec3 pos, float strength = 1.0f) { water_.splash(pos, strength); }
    // Grapple: best target within range, aim cone and line of sight (World.cpp), for attach + the HUD marker.
    struct GrappleCheck {
        int32_t uid;
        const char* reason;
        float distance = 0, range = 0, facing = 0, camera = 0, elevation = 0, throwDistance = 0;
        int tier = -1;
    };
    std::optional<GrappleTarget> grappleTarget(std::vector<GrappleCheck>* checks = nullptr) const;
    // tru.exe rope attach 0x6A35E0 GrappleRope_Attach: a target whose object has a script (+0x60 clipTable) gets instance prototype 64 = vt 46
    // ("attached", thunk 0x799840 ScriptThunk_CallAttached) at the start of the next tick.
    void attachGrapple(vec3 anchor, int32_t uid, GrappleKind kind = GrappleKind::Ceiling, float ropeMax = 0) {
        player_.attachGrapple(anchor, uid, kind, ropeMax);
        if (player_.state().grappleContact()) postGrappleContact(); // airborne catch
    }
    int32_t lastPulled() const { return lastPulled_; } // grapple target whose pull handler ran last (World::tick), 0 = none
    // What the grapple button's press edge did this tick (World::tick; ou-game logs it): thrown at `uid` (`attached`
    // false when her state refused the throw), the rope let go, or no target offered (`recentered`: the shared
    // Recenter Camera key swung the camera instead).
    struct GrapplePress {
        enum Kind : uint8_t { None, Throw, Release, NoTarget } kind = None;
        int32_t uid = 0;
        bool attached = false, recentered = false;
    };
    const GrapplePress& grapplePress() const { return grapplePress_; }
    // The yaw (rad) the orbit camera's forces turned it by this tick (World.cpp updateOrbitCamera; ou-game logs it).
    float cameraSwing() const { return cameraSwing_; }
    // The orbit camera's mode, as the player's state machine requests it from tru.exe's CameraManager (request slot 17
    // 0x5E8210 CameraManager_RequestMode, Wine; the committed mode is the manager's field +0x54, written by 0x5E7FE0 CameraManager_CommitMode and read by slot 2 0x5EB190 CameraManager_GetMode --
    // not to be confused with vtable offset 0x54 = slot 21, the blended camera-type switch: docs/re/CAMERA.md): 1 on
    // foot, 4 free climb, 11 hang, 19 / 20 under water / surface; -1 before its first update; and its current distance
    // from the pivot (ou-game --self-test probes).
    int cameraMode() const { return orbit_.mode; }
    float cameraDistance() const { return orbit_.dist; }
    // The camera mode and the active camera trigger volumes (uids, CameraManager +0x8C activeTriggers order) the last 0x601D30 LaraCamera_ApplyModeAndTriggers saw.
    const std::vector<int32_t>& cameraTriggerList() const { return orbit_.triggers; }
    // The point the orbit camera turns about (LaraCameraRewrite +0x100 focusPoint, the focus tracker's) as its last update left it;
    // camera().target is where it looks: that point (while swimming the look tracker's point, which trails it) moved by
    // a trigger's look offset (commands 0x1A / 0x1C) and turned toward the focus points (World.cpp).
    vec3 cameraPivot() const { return pivot_; }
    // A scripted reveal hides her, or the gameplay camera is inside her (World.cpp).
    bool cameraHidesLara() const;
    // The trigger volume whose level camera record (command 0x12) the orbit camera follows now, if any.
    std::optional<int32_t> cameraRecordVolume() const {
        return orbit_.hintMarkup <= -2 ? std::optional<int32_t>(-2 - orbit_.hintMarkup) : std::nullopt;
    }
    // A trigger's yaw (false) / pitch (true) angle override (commands 3..6, World.cpp): {cur angle, speed, hold, target
    // angle, speed, hold, clock, time} as tru.exe's +0x1248 yawOverride / +0x1278 pitchOverride +4..+0x20 (angles in the force sets' frame, rad).
    std::array<float, 8> cameraOverride(bool pitch) const {
        const auto& o = pitch ? orbit_.pitchOverride : orbit_.yawOverride;
        return {o.cur[0], o.cur[1], o.cur[2], o.tgt[0], o.tgt[1], o.tgt[2], o.clock, o.time};
    }
    void releaseGrapple(bool jump) { player_.releaseGrapple(jump); }
    // Breath 0..1 (tru.exe 0x755230 Player_UpdateBreathUnderwater: drains while the head is under water; World::tickAir).
    float air() const { return std::max(0.0f, air_); }
    bool submerged() const { return submerged_; } // head under water this tick
    // Scuba gear: tru.exe 0x6EEF50 Player_IsScubaInUse tests flag 0x4000 (in use) of the gadget in Lara's inventory slot 10; while it is set
    // 0x755230 Player_UpdateBreathUnderwater takes the not-submerged branch (no drain, no drowning) and 0x7572F0 Player_SwimUpdate keeps the breath meter (HUD element
    // 2) hidden under water. [I] slot 10 is g_tanks and the wetsuit outfits are what switch it on (Wine: the wetsuits'
    // mask / regulator draw group shows while she swims, laraHiddenGroups; the slot's object was not read live).
    bool scuba() const { return outfit.starts_with("lara_wetsuit"); }
    // The breath meter takes the adrenaline meter's place (0x7572F0 Player_SwimUpdate: element 2 shown, 1 flagged) while she is under
    // water without scuba gear; ours also until the 2 s refill at the surface is done [I].
    bool breathShown() const { return (submerged_ && !scuba()) || air_ < 1.0f; }
    // watervolumebase natives on volume `uid` (script::Runtime::WaterNative; World::bindWater): false =
    // the volume is not loaded or the call is not a binding.
    bool waterNative(int32_t uid, std::string_view type, uint32_t function, std::span<const int32_t> args, uint32_t& result);
    const Wetness& wetness() const { return wetness_; }
    const Bends& bends() const { return bends_; } // bend_* plants' bend vectors (game/Bend.hpp)

    // ---- combat (Combat.cpp; docs/GAMEPLAY.md "Combat") ----
    std::vector<Damageable*> targets; // lock-on / hitscan targets, non-owning (src/game/ai registers its enemies)
    bool damageLara(float amount, vec3 from, int type = kDamageLight); // enemy blows, hazards (tru.exe 0x6F5030 PLAYER_TakeDamage); false: ignored
    void kill();                                                      // message 4: damage = current health
    const Health& health() const { return health_; }
    // saves (after restore(), which heals fully, and restoreCombat, which set the window / regeneration clocks)
    void syncMaxHealth() { health_.raiseMax(maxHealth()); } // after `collected` changed outside a pickup (loads)
    void setHealth(float v) { const auto c = health_.clocks(); health_.set(v); health_.setClocks(c); }
    const CombatState& combat() const { return combat_; }
    // Script / adrenaline time scale requests (script::Runtime::TimeNative; CombatState::timeScale / worldScale).
    void setTimeScale(bool world, float target, float seconds);
    // The Grapple button would start the adrenaline head shot now (meter latched, hard lock, close, on her feet).
    bool headShotAvailable() const;
    // Where manual aim points: the first thing the view's centre ray meets within the weapon's range (else its end).
    vec3 manualAimPoint() const;
    // The hit shapes only shots meet (script object uid, shape, world frame): chain links and the like.
    const std::vector<collision::Dynamic>& shotOnlyShapes() const { return shotOnly_; }
    // The screen wipe (1 = black): the scripts' FadeOut / FadeIn, and her death's 3 s fade (DeathState, Combat.cpp).
    float screenFade() const;
    // The upper-body combat clip aimLayer plays now (reload, equip / unequip) and its time; empty name when none.
    // Lara's and the weapon object's animation event lists for that clip name run on it (sounds, AUDIO.md §9.7).
    std::pair<std::string, double> combatLayerClip() const;
    TargetingTuning targeting;
    // Weapon w's model `hand` (0 right / the two-handed gun, 1 left): Lara bone it rides on (hands while drawn,
    // thigh / back holster otherwise) and its matrix in that bone's frame; nullopt when it is not shown (not
    // carried, a two-handed weapon's hand 1, the uzi out of hand). World matrix = modelMatrix * pose[bone] * offset.
    std::optional<std::pair<int, glm::mat4>> gunMount(Weapon w, int hand) const;
    // The grapple's model (g_grapple, her carried slot 3) as gunMount: stowed at its HInfo marker on her pelvis, in her hand
    // while the grapple is out; nullopt without markers (synthetic skeletons).
    std::optional<std::pair<int, glm::mat4>> grappleMount() const;
    // The current weapon's model `hand` in the world, this tick's pose (its "fire" events play in this frame);
    // muzzle = its shot origin (WeaponDef::muzzle) in it.
    glm::mat4 gunMatrix(int hand) const;
    vec3 muzzle(int hand) const;
    // Carries `w` as the secondary (replacing the previous one; Pistols: none), full clip, `reserve` spare rounds
    // capped at its max reserve (ou-game --weapon; the original gets them from pickups). ThorHammer: Mjolnir joins her
    // carried objects (script::Runtime::playerObjects, as larabase 37 "wp_thorhammer"); `reserve` is ignored.
    void giveWeapon(Weapon w, int reserve);
    // PDA WEAPON SELECTION's EQUIP: `w` (a secondary, or Pistols for none) becomes the secondary with the clip and
    // reserve it already has (no refill); drawn, Lara switches to it as Change Weapon would.
    void equipWeapon(Weapon w);
    // A level start (tru.exe 0x7198D0 Player_GiveLevelLoadout): every secondary a full clip and its start amount in reserve (WeaponDef::
    // startReserve at the AMMUNITION CAPACITY level), holstered; the secondary is `chosen` (the weapon picked for a
    // level started from the menu) or else the level list's (chapterSecondary).
    void chapterLoadout(int chapter, std::optional<Weapon> chosen = std::nullopt);
    // Weapons, clips, reserves and the adrenaline meter, for saves; restoreCombat holsters (nullptr / bad: unchanged).
    nlohmann::json serializeCombat() const;
    void restoreCombat(const nlohmann::json& j);
    // The sonar map's reveal: per unit, unit-frame points Lara has stood at, kSonarRevealStep apart (the PDA shows
    // the map within ui::kSonarRevealRadius of them). Saved. GAMEPLAY.md "PDA".
    std::map<std::string, std::vector<vec3>> mapReveal;
    // Mjolnir carried: "wp_thorhammer" among her carried objects (250_val_hammer's end gives it; chapterGear from 6).
    bool hasHammer() const { return script_.playerObjects().contains("wp_thorhammer"); }
    // PLAYER TAILORING (Combat.hpp): Lara's max health (keeping its fraction), enemy health on (re)spawn, saving grab
    // window, ammunition capacity (reserves / grenades over the new capacity are dropped), and the levels the scripts
    // read (uiexperienceadjustmentmenu; a script that sets one sets ours, World::tick). Saved with the game.
    void setTailoring(const Tailoring& t);
    // Camera assist (ou-game config game.camera "assisted", its default; off here = tru.exe's rule): on foot, a camera
    // the collider holds nearer than 300 and not behind Lara turns round her toward her back, a second after the last
    // look input while she stands with the move stick at rest, once per rest and only if there is more room behind her
    // (World::updateOrbitCamera). A setting, not saved (the turn in flight is).
    void setCameraAssist(bool on) { cameraAssist_ = on; }
    const Tailoring& tailoring() const { return tailoring_; }
    // GAME OPTIONS' training text and helper toggles as the scripts read them (uiexperienceadjustmentmenu 11 / 12).
    void setHints(bool trainingText, bool metaIcons);
    int maxReserve(Weapon w) const { return anims_.weapons[size_t(w)].maxReserve[size_t(std::clamp(tailoring_.ammo, 0, 2))]; }
    int maxGrenades() const { return anims_.grenade.maxCarried[size_t(std::clamp(tailoring_.ammo, 0, 2))]; }

    // ---- close combat and carried objects (Melee.cpp; docs/GAMEPLAY.md "Close combat", "Carried objects") ----
    const MeleeState& melee() const { return melee_; }
    // The melee target (targeting slot 5): the nearest living enemy-team target within MeleeTuning::range of her eye and
    // coneDeg of her facing; `fatality`: slot 6, a regenerating thrall in range. Null: none.
    Damageable* meleeTarget(bool fatality = false);
    // Uber sections' impulse triggers 6 / 7 / 8 (0x4D5560 UberSection_OnImpulseMessage: the lengths of the message's three vectors over the
    // transition's float): `applied` = an impulse applied to object `uid` at a point (a blow, a shot; trigger 6),
    // `contact` = the speed of a body running into it, units/s (triggers 7 / 8 [I]). Thrown and falling portables call
    // it with their speed; the bike's ram and Lara's roll can.
    void impulseObject(int32_t uid, float applied, float contact);
    // Knock-back (message 0x91) on Lara: thrown off her feet at `vel` (units/s), she lands, lies and gets up
    // (State::Knocked; jump gets her up at once).
    void throwLara(vec3 vel);
    // A portable object's data and Lara's hosted clips with it, loaded on first use (null: not a portable DRM).
    const PortableDef* portableDef(const std::string& object);

    // ---- gadgets (Gadgets.cpp; docs/GAMEPLAY.md "Flashlight", "Grenades") ----
    bool flashlight = false;         // utility light on (Actions::light toggles it); saved
    bool flashlightSpot() const;     // the current unit lights the spot too (else the omni light alone)
    // Light origin (chest bone 15, 25 units forward [I]) and the torso's forward direction, world, blended between the
    // last two ticks; the app places the personal light's spot/omni there.
    std::pair<vec3, vec3> flashlightPose(double alpha) const;
    int grenades = 0;                // carried; World starts with maxGrenades() [I]; saved
    const std::vector<Grenade>& liveGrenades() const { return grenades_; }
    const std::vector<vec3>& explosions() const { return explosions_; } // grenades that went off this tick
    const std::vector<HostileShot>& hostileShots() const { return hostile_; }       // fired weapon objects' projectiles in flight
    const std::vector<vec3>& hostileBlasts() const { return hostileBlasts_; }       // ... and where they went off this tick

    // ---- motorcycle (Vehicle.cpp; docs/GAMEPLAY.md "Motorcycle") ----
    // Every bike of the units loaded so far (by intro uid), kept across streaming; positions in their unit's frame.
    const std::map<int32_t, Bike>& bikes() const { return bikes_; }
    // World model matrix of a bike (model -Y forward) blended between the last two ticks; nullopt when its unit is
    // not loaded.
    std::optional<glm::mat4> bikeMatrix(int32_t uid, double alpha) const;
    const Bike* ridden() const; // the bike Lara is mounting, riding or leaving; null on foot
    // Where Interact gets her onto parked bike `uid` (world): the start of motorcycle_mount_cycle beside it; nullopt
    // when it is not there to mount.
    std::optional<vec3> bikeMountSpot(int32_t uid) const;
    int bikeMounts = 0;         // mounts so far (ou-game starts l4_laras_new_bike on the first)
    // ---- the yacht she can drive (Boat.cpp; docs/GAMEPLAY.md "Driving the yacht") ----
    // The yachts whose wheel she has taken in this game (by intro uid): none until the first time, and then nothing
    // of the yacht's motion, saves or state hash differs from a game without the feature.
    const std::map<int32_t, Boat>& boats() const { return boats_; }
    const Boat* helm() const; // the yacht whose wheel she is taking, holding or leaving; null otherwise
    // Yacht `uid`'s model -> world frame as of the last physics step; nullopt when it is not loaded.
    std::optional<glm::mat4> boatFrame(int32_t uid) const;
    // Its velocity (units/s) and speed along the bow (< 0 astern); zero when it is not a loose body.
    vec3 boatVelocity(int32_t uid) const;
    float boatSpeed(int32_t uid) const;
    // Where Interact takes helm `helm` of yacht `uid` (world); nullopt when the yacht is not there to drive.
    std::optional<vec3> boatMountSpot(int32_t uid, size_t helm) const;
    // Is the sea at world `xy` water the yacht may be over: its unit's water with enough depth over a floor, outside
    // the spec's closed areas (BoatTuning::minDepth, BoatSpec::noGo).
    bool boatNavigable(const BoatSpec& spec, vec2 xy) const;
    // A point placed about the yacht at anchor (world, as its intro has it) where the driven yacht has carried it;
    // unchanged while no wheel of that yacht was ever taken.
    vec3 boatCarried(const BoatSpec& spec, vec3 introWorld) const;
    nlohmann::json serializeVehicles() const;
    void restoreVehicles(const nlohmann::json& j); // throws std::runtime_error on a malformed state
    // Uber section state machines (states, transitions, timers, once-events, travel) and the carried portable, for saves.
    // restoreObjects replaces them all; objects not loaded yet take theirs when they stream in (no default-state events).
    nlohmann::json serializeObjects() const;
    void restoreObjects(const nlohmann::json& j); // throws std::runtime_error on a malformed state

private:
    void updatePose(float dt, bool reset); // after the player moved; reset = spawn/teleport (no blends, hair at rest)
    void updateCamera(const Actions& a, float dt); // Camera.cpp
    void updateOrbitCamera(const Actions& a, float dt, vec3 carrierMove);
    // The look point turned toward the gathered focus points (0x5F1540 CameraFocusPoints_Update / 0x6009C0 LaraCamera_UpdateLookDirection): `look` the look tracker's point, `last`
    // last tick's camera, `idle` the look-idle weight, `stick` the move stick's length, `move` her move this tick.
    vec3 updateFocusPoints(vec3 look, const CameraState& last, float idle, float stick, float move, float dt);
    vec3 cameraSubjectPosition() const;
    bool startSplineCamera(const std::string& unit, uint32_t index, uint32_t value); // autosplinecamera 0
    bool cameraNative(script::CameraRequest op, const std::string& unit, uint32_t index, uint32_t value);
    bool tickSplineCamera(float dt); // false once no spline camera plays (Camera.cpp)
    void restoreSplineCamera(const nlohmann::json& sp);
    LoadedUnit* findUnit(const std::string& name);
    // Load (or queue) portal neighbours of units_[center], unload the rest; `fresh`: units_ was replaced (level load).
    void streamAround(size_t center, bool fresh = false);
    void joinStreams(bool now);       // queued neighbours due by now (all: `now`) join units_ (Stream.cpp)
    UnitData loadWaiting(const std::string& name); // a level load's unit: on the streamer, calling onLoadWait meanwhile
    bool attach(UnitData d, const std::string& from); // relocated against loaded unit `from` (else the current one)
    // After units_ changed: collision, cinematic ends, Lara's ledge / water markup (kept by (unit, local index)).
    void unitsChanged(const std::optional<std::pair<std::string, int>>& ledge, const std::optional<std::pair<std::string, int>>& water);
    void rebuildCollision();
    void crossPortals(vec3 from, vec3 to);
    void syncScriptUnits();
    void syncObjects();          // script objects -> collision dynamics + physics bodies (after units change)
    void tickObjects(float dt);  // physics step, dynamics follow their objects, Lara rides what she stands on
    void poseColliders();        // every collider's transform from its object's state now (syncObjects, tickObjects)
    void poseInstanceCollider(size_t i, const script::Object& o);
    void tickJoints(float dt); // script multibody joints: positions and range watches (Objects.cpp)
    // A class-34 joint's limit as tickJoints applies it: the body's joint limit, `multibody` 77 / 75 overrides (degrees).
    std::pair<float, float> scriptJointLimit(const script::Object& o);
    void collectJointSounds(float dt); // jointSounds_ for this tick (after tickJoints)
    struct JointMotion { float x = 0, v = 0; bool seen = false; LimitHit limit; WakeTimer wake; };
    std::map<std::pair<int32_t, int32_t>, JointMotion> jointMotion_; // (uid, uber joint or -1): last tick, sound only
    std::vector<JointSound> jointSounds_;
    // One Jolt step (Objects.cpp): hinge drives, uber joints, loose rigid bodies (tumbling onto the terrain and object
    // collision), then the uber range watches.
    void stepPhysics(float dt); // zero rebuilds the recorded scene without advancing it
    // Dead enemies' and Lara's ragdolls (Objects.cpp): starting ones get their bodies (with the killing hit's impulse),
    // settled or streamed-out ones lose theirs; after a step (`step`) each body's pose goes back to its owner, and each
    // chunk piece's to its enemy.
    void syncRagdolls(bool step);
    // Thralls broken into chunks (ai::EnemyState::ragdollPhase 4): their pieces as loose bodies (Objects.cpp).
    void chunkPieces(std::vector<physics::Scene::Loose>& out);
    void startChunks(ai::Enemy& e); // a thrall that just broke: its pieces' poses and velocities (Objects.cpp)
    // Melee.cpp: the carry keys and the input lock of a move, before the player ticks; the moves themselves, after
    // the tick's interactions (`pressed`: an interact press nothing else took).
    void meleeInput(Actions& a);
    void tickMelee(Actions& a, bool pressed, float dt);
    bool meleeReady() const; // on her feet, alive, out of the water: a move can start
    bool meleeHit(vec3 at, float radius, const AttackRecord& rec, Damageable* only, int32_t object = 0); // a blow's sphere this tick
    std::pair<int32_t, float> meleeObject() const; // the breakable in her reach and its top over her feet
    int32_t meleeId(const Damageable* t) const; // MeleeState::target of a target, and back
    Damageable* meleeFind(int32_t id) const;
    void pickUp(script::Object& o, const PendingUse* slide = nullptr); // carryPortables' pick-up, with the portable's hosted clip
    void takeIntoHands(script::Object& o);   // the clip's 0x4E event or the instantaneous pickup
    void tickPortablePickup();              // consume pickup events before Jolt assembles this tick's loose bodies
    void pickupBlend(const script::Object& o, const PortableDef& def); // 0x76CE90 Player_UpdateStowTargetHeightBlend_guess: the pick-up pattern's weights by its height
    void releaseHeld(vec3 vel, bool thrown); // the carried portable becomes a loose body moving at `vel`
    vec3 handsPoint() const;                 // between her hands (world): where she holds a carried portable
    vec3 heldPoint() const;                  // the carried portable's place: her hands, stopped by the level
    void poseHeld(script::Object& o);
    void carryCollide(float dt);             // a wall the carried portable reaches holds her off it
    void tickThrown(float dt);               // thrown / dropped portables: what they hit (enemies, breakables)
    nlohmann::json serializeMelee() const;
    void restoreMelee(const nlohmann::json& j);
    void carryPortables(bool pressed); // pick up / carry / set down `portablebase` objects (Objects.cpp)
    bool carryReady() const;           // standing or swimming: she can pick up / insert / take out a portable
    bool portableClass(const script::Object& o);       // a portable by its physical class 50 (the Xibalba room keys)
    bool insertHeld(script::Object& held, const Engaged& at, bool fromClip = false); // into the receptacle she engages (Runtime::insertPortable); fromClip: at the insert clip's event, out of the stand states
    bool removeInserted(const Engaged& at); // empty-handed: the inserted portable she engages comes out, held (0x186)
    // + its script reactions; `section` >= 0: an uber receptacle's section (uberInsert)
    void attachPortable(script::Object& portable, const script::Object& receptacle, int segment, int section = -1);
    void placePortables();                 // portables placed in receptacles (Object::placedIn) insert themselves
    void poseInserted(bool markupOnly = false); // rebuild a pole's grip without advancing the receptacle or its inserted body
    // Objects' model markup (physics::ObjectPhysics::markup) in col_, placed by the object's collider each tick: ledges
    // on push blocks, cog rings, breakable ledges move with their instance (tru.exe markup boxes owned by the instance).
    void tickObjectMarkup(float dt = 0); // dt > 0 (a tick): also each moved point's velocity (Markup::velocity)
    void poseUberModels(); // each uber object's own mesh under its section's clip (Object::animPose)
    // (uid, item) of the object markup at col_ index `index`; its frame as tickObjectMarkup last placed it.
    std::optional<glm::mat4> objectMarkupFrame(int index) const;
    const physics::ObjectPhysics* modelPhysics(const script::Object& o, uint32_t model); // its model `model` (uber sections)
    // Breakables.cpp
    struct Breakable { std::string unit, object; glm::mat4 frame{1}; std::shared_ptr<const BreakableData> data; };
    struct BreakableState { BreakPhase phase = BreakPhase::Whole; int hits = 0, action = -1; float timer = 0, away = 0; };
    std::map<int32_t, Breakable> breakables_;           // of the loaded units, world frame
    std::map<int32_t, BreakableState> breakableStates_; // saved; kept while their unit is streamed out
    std::map<std::string, std::shared_ptr<const BreakableData>> breakableData_; // by object name; null = not class 30
    uint64_t breakableUnits_ = ~uint64_t(0);            // unitsVersion_ breakables_ was bound to
    std::vector<int32_t> broken_;
    void bindBreakables();
    void breakableColliders();   // syncObjects: the whole ones' piece collision
    void tickBreakableMarkup();  // tickObjectMarkup: their pieces' markup
    void tickBreakables(float dt);
    // Where each damaging primitive stood a tick ago (what "it moves" is measured from): saved, so a loaded game hits
    // on the same tick as the one that ran on.
    nlohmann::json serializeHazards() const;
    void restoreHazards(const nlohmann::json& j);
    std::map<std::pair<int32_t, int>, vec3> hazardRestored_; // (uid, its n-th primitive) -> centre, until the next sync
    void syncHazards();  // Hazards.cpp: the loaded objects' damaging collision primitives
    void tickHazards();  // pose them; one touching Lara's capsule hits her (tru.exe 0x4923C0 Collision_ApplyHazardContactDamage)
    std::vector<HazardShape> hazards_;
    std::vector<HazardHit> hazardHits_; // this tick's
    size_t hazardObjects_ = ~size_t(0); // script object count hazards_ was built for
    void breakableLoose(std::vector<physics::Scene::Loose>& out) const; // stepPhysics: the broken ones' pieces
    void startBreak(int32_t uid, int action);
    void breakNow(int32_t uid);
    bool hitBreakable(int32_t uid, int damageClass, bool fromLara); // true: `uid` is a breakable (it took the message)
    int32_t breakableOfMarkup(int markup) const;                    // the breakable owning col_.markup[markup], 0 none
    nlohmann::json serializeBreakables() const;
    void restoreBreakables(const nlohmann::json& j);
    std::map<std::string, std::optional<ExplosionRecord>> explosionData_; // by object name
    struct PendingBlast { vec3 at{0}; ExplosionRecord record; int ticks = 0; int32_t parent = 0; };
    std::map<std::string, std::optional<ObjectWeaponDef>> objectWeapons_; // by weapon object name
    std::vector<HostileShot> hostile_;     // saved ("hostile" of the combat block, only while any flies)
    std::vector<vec3> hostileBlasts_;      // where they went off this tick
    std::vector<PendingBlast> pendingBlasts_;                             // born squibs going off (tickBlasts)
    void birthBlast(uint16_t object, vec3 at, int32_t parent);
    void tickBlasts();
    // Its attach marker in the world (section >= 0: that uber section's, query 0x173 -> 0x6D59C0 UberObjectSection_Query).
    std::optional<glm::mat4> attachFrame(const script::Object& receptacle, int section, const std::optional<glm::mat4>& relative);
    bool engages(const script::Object& o, const physics::Engagement& e); // Lara inside the record's shape
    // ... of the record, `p`'s HInfo marker (its segment) in `frame` (the instance's world frame), the segment posed by
    // `skin` (an anim-graph object's running clip, null = bind).
    bool engagesAt(const physics::ObjectPhysics& p, const glm::mat4& frame, const physics::Engagement& e, const std::vector<glm::mat4>* skin = nullptr,
                   const char** rejection = nullptr);
    // Uber receptacles: section `section`'s engagement set now (UberSectionState::engagement; null none), its world frame
    // and its model's physics; a portable in / out of it starts its insert / removal transition (0x6D4890 UberObjectSection_TriggerInsertRemove).
    const physics::EngagementSet* uberEngagement(int32_t uid, size_t section, bool initial = false);
    const physics::ObjectPhysics* uberSectionPhysics(const script::Object& o, size_t section);
    std::optional<glm::mat4> uberSectionFrame(const script::Object& o, size_t section);
    bool uberInsert(int32_t uid, size_t section, bool inserted);
    bool uberTrigger(int32_t uid, size_t section, uint32_t trigger, uint32_t param); // 0x6D4790 UberObjectSection_TriggerEngage / 0x6D4810 UberSection_TriggerRelease
    int32_t uberSectionJoint(int32_t uid, int32_t section) const; // the simulated joint moving the section, -1 none
    vec3 uberJointAxis(int32_t uid, int32_t joint) const;
    vec3 uberJointPivot(int32_t uid, int32_t joint) const;
    void uberFreeSection(int32_t uid, int32_t section, const glm::mat4& pose, vec3 vel = vec3(0)); // its last joint went: a loose body
    bool pushUberHandle(const Actions& a, float speed); // kind-1 records (calendar push handles, Thor mechanisms): grip, push, let go
    void touchCheckpoints();
    void restoreCheckpointSave(const nlohmann::json& save); // throws std::exception on a malformed one
    void recordReveal(); // mapReveal: Lara's unit-frame position once kSonarRevealStep from every recorded point
    void tickCombat(const Actions& a, float dt);
    // Aim.cpp: manual aim, the head shot move, dual targeting, shot-only hit shapes, the two time scales.
    void tickTimeScales(float real);                 // the ramps in progress (0x78C4E0 TimeRamp_Step), by real time
    void tickManualAim(const Actions& a, bool manualPressed, bool aimPressed);
    void tickSecondTarget(bool dual, float dt);      // 0x71E490 Combat_UpdateSecondTarget
    bool startHeadShot();                            // 0x71D4F0 (Combat_StartHeadShot+0x130); false: the target has no move for her
    void tickHeadShot(const Actions& a, bool firePressed, int hand, float dt);
    void endHeadShot();                              // 0x718FD0 HeadShot_End: the aim closes, time returns, the move is over
    // Nearest hit of a ray on what a shot strikes: world faces and solid objects, living targets, shot-only shapes.
    struct RayHit { float t = 0; Damageable* target = nullptr; int32_t object = 0; bool hit = false; };
    // `skip`, `skip2`: instances whose shot-only shapes the ray passes (a fired weapon object and what carries it).
    RayHit shotRay(vec3 from, vec3 dir, float len, int32_t skip = 0, int32_t skip2 = 0) const;
    void aimLayer(std::vector<anim::LocalTransform>& local, float dt); // weapon upper body over `local`
    std::vector<Damageable*> candidates(bool hard) const; // valid targets in selection order
    void fire(int hand);
    // One ray of a shot (from, unit dir, len; dist0 = range already flown, for the damage falloff): the nearest world
    // face or living target; a struck target / script object takes the hit. Fills shot.to / hit / target / damage.
    bool strike(Weapon w, vec3 from, vec3 dir, float len, float dist0, bool wet, Shot& shot);
    void tickProjectiles(float dt);
    // Weapon objects fired by script (Combat.cpp; docs/GAMEPLAY.md "Natla"): the `weaponbase` native, the decoded
    // weapon by object name, a script object's point (its anchor's marker), the shots in flight.
    void bindWeapons();
    const ObjectWeaponDef* objectWeapon(const std::string& name);
    vec3 objectPoint(const script::Object& o);
    glm::mat4 objectFrame(const script::Object& o, int depth = 0);
    void poseAnchored();
    bool fireObjectWeapon(int32_t weapon, int32_t target);
    void tickHostile(float dt);
    void gainAdrenaline(float dealt); // the meter += the health her hit took (message 0xD9)
    void groundPound(); // Mjolnir's shock (event 0x4B): knocks every enemy within kPoundRadius off balance
    void reloadWeapon(); // refill the current weapon's clips from its reserve
    void collectPickups(bool pressed);
    void tickAir(float dt); // oxygen / drowning (World.cpp)
    // lara.drm player data (every outfit): breath +0xF8 breathMax = 4000 frames, refilled from empty in +0xFA breathRefillFrames = 60 frames; once spent,
    // +0xFC breathLowPercent = 10 % of max health (damage type 3) every +0xFE breathDelayFrames = 20 frames (tru.exe 0x755230 Player_UpdateBreathUnderwater / 0x756C40 Player_RefillBreathSurfaced).
    static constexpr float kAirSeconds = 4000 / 30.0f, kAirRefillSeconds = 60 / 30.0f;
    static constexpr float kDrownDamage = 0.10f, kDrownPeriodSeconds = 20 / 30.0f;
    static constexpr float kAirSprintDrain = 1.5f; // chart property 914 of the under-water sprint state S159
    // Script Activate of a cinematic_object: cinematic event 0, onCinematic, placeAfterCinematic, event 1, the post-stream
    // helper; a level end's -> startChapter(next).
    void checkLevelEnd();
    void placeAfterCinematic(const std::string& stream); // Lara + bike header tails (0x455D90 CinematicHandler_PlaceInstancesAtTails)
    void snapPlayerPose(float camYaw, float camPitch);
    void recentre(const std::string& unit); // Lara moved into loaded `unit`: it becomes the current one (streamAround)
    void registerCinematicUnits();
    struct CinematicEnd { std::string stream; std::vector<std::string> chapters; };
    std::vector<script::UnitRef> cinematicRefs_;
    std::map<int32_t, CinematicEnd> cinematicEnds_;
    int32_t playingCinematic_ = 0; // the cinematic_object whose stream onCinematic is playing (checkLevelEnd), 0 = none
    std::vector<int32_t> deferredCinematics_; // cinematic_objects activated while a stream plays: started after it
    bool cinematicSkipRequested_ = false;     // the playing stream's skip prompt was confirmed
    bool streamStartedByWorld_ = false;       // the playing stream was started by checkLevelEnd (not beginCinematic): another stream can replace it
    bool cinematicReplaced_ = false;          // a script activated another cinematic with a stream under the playing one (cinematicReplaced)

    collision::CollisionMesh col_;
    AnimLibrary anims_;
    Player player_;
    PlayerDriver* driver_ = nullptr; // setPlayerDriver
    PlayerState prev_;
    anim::AnimController anim_{anims_.skeleton};
    anim::HairSim hair_;
    std::vector<glm::mat4> bones_, prevBones_; // model space, this tick and the previous one
    CameraState cam_, prevCam_;
    std::optional<vec3> focus_; // orbit camera focus point (tru.exe LaraCameraRewrite +0x3B0), lagging its goal (World.cpp)
    std::optional<vec3> lookPoint_; // its look point (+0x620 lookPoint), lagging the same goal while swimming (World.cpp)
    std::optional<float> stickYawPin_; // pinStickYaw
    std::optional<std::array<vec3, 3>> cameraRowsPin_; // pinCameraRows
    std::optional<CameraFollow> cameraPin_; // pinCamera
    std::optional<CameraSeed> cameraSeed_;  // seedCamera
    vec3 pivot_{0}; // cameraPivot(): the orbit camera's pivot this tick (output only, recomputed by every update)
    // Her root's displacement by what carried her this tick (tickObjects: the object markup she is on, else the dynamic
    // she stands on). The orbit camera rides it (updateCamera takes it, so it is never applied twice and never outlives
    // its tick).
    vec3 carrierMove_{0};
    struct OrbitState {      // orbit camera (World.cpp): +0x150 proposedPoint desired point, +0x1D4 distance, +0x1D8 distanceReturnSpeed its return speed
        vec3 desired{0};
        float dist = 0, speed = 0;
        bool valid = false;
        float yaw = 0, pitch = 0; // the angles it left in cam_ (others changing them re-seed it)
        struct Limits {           // camera mode's focus record offset / dead zones and look limits, blended
            vec3 offset{0}, zones{-1};
            float yawRange = 0, pitchLo = 0, pitchHi = 0;
        } from, now;
        int mode = -1;
        float modeTime = 0, idle = 0; // seconds in this mode / since the last look input (+0x1E4 lookIdleClock)
        float assist = 0;             // camera assist (World::setCameraAssist): > 0 seconds into its turn behind her, -1 done until the next input
        float moves[10] = {}; // her last per-tick moves (units per frame) for force type 7 (0x5E9E30 MoveHistory_Push / 0x5E9D70 MoveHistory_GetMean)
        // A force controller (yaw, pitch; LaraCameraRewrite 0x608B60 CameraForceController_Update, built 0x607AD0 CameraForces_Construct): set B is the camera mode's (yaw
        // sets global data DTP 0x1C, pitch 0x1D; -1 none), set A the one it blends from over 0.25 s (0x609C40 CameraForces_SwitchSet).
        struct Forces {
            int set = -1, fromSet = -1;
            float fromBase = 0, fromSpeed = 0;  // A's blended target angle / speed (rad, rad/s)
            float fromSign = 0, sign = 0;      // A's / B's side sign for dir-type sets (0x608A50 CameraForces_UpdateDirSign)
            float blend = 0.25f;               // seconds since the switch, 0.25 = done (+0x474 forceBlend)
        } yawForce, pitchForce;
        float along = -1; // her position along the markup she is on (0x6EC660 Lara_GetPositionAlongMarkup; +0x4A0 markupAlong), -1 none
        vec3 lastPos{0};
        vec3 hint{0};         // level camera record point (+0x12B0 hintPoint), eased toward the record's
        int hintMarkup = -1;  // what its record hangs off: the markup index, -2 - uid for a trigger volume, -1 = none
        struct InlineSet {    // a camera trigger's own force set (commands 0x17 / 0x18): {angle deg, speed deg/s, dir}
            float angle = 0, speed = 0;
            uint8_t dir = 0, count = 0;
            struct Force { uint8_t type = 0; float k = 0; std::array<uint8_t, 64> curve{}; } force[2];
        } yawInline, pitchInline; // kept after she leaves it: the controller blends out of it (0x609C40 CameraForces_SwitchSet)
        // Trigger commands 0x19 / 0x1B and 0x1A / 0x1C: offsets added to the focus (pivot) and look trackers (+0x3B0 /
        // +0x620 +0x20, 0x608280 CameraTracker_SetOffset), blended over the command's time when it asks (0x608200 CameraTracker_SetBlendTime).
        struct TrackerAdd {
            vec3 from{0}, to{0};
            float t = 0, time = 0; // seconds since `to` changed, blend length (0 = at once)
            vec3 now() const { return time > 0 && t < time ? glm::mix(from, to, t / time) : to; }
        } pivotAdd, lookAdd;
        // Trigger commands 3 / 5 (yaw) and 4 / 6 (pitch): an angle override (+0x1248 yawOverride / +0x1278 pitchOverride, 0x609F10 CameraAngleOverride_Set / 0x609D40 CameraAngleOverride_Update) that
        // drives the angle in place of the force set while its speed is not 0 (0x5FA4A0 CameraOverride_IsActive). cur = what the last one had got
        // to, tgt = {angle rad (in the force sets' frame: +90 deg), speed rad/s, hold s}; clock = +0x1C (0.25 = blended),
        // time = +0x20 seconds since it was set.
        struct Override {
            float cur[3] = {}, tgt[3] = {};
            float clock = 0.25f, time = 0;
            bool active() const { return std::abs(tgt[1]) > 0.001f; }
        } yawOverride, pitchOverride;
        float limitTime = 0;     // seconds since the look limits' target changed (0x609C00 CameraLimits_SetTarget: +0x30, blended over 0.25 s)
        vec3 limitTo{0, 0, -1};  // that target (yawRange, pitchLo, pitchHi); z < y: none yet
        std::vector<int32_t> triggers; // the camera trigger volumes she was inside when 0x601D30 LaraCamera_ApplyModeAndTriggers last ran (+ the mode)
        // Focus points (World::updateFocusPoints; tru.exe 0x5F1540 CameraFocusPoints_Update with the lists at +0x14C0 focusPointLists +0x10): the ones gathered
        // (fading in) and the ones dropped (fading out), each {unit, id, weight t, its curved value}; the ones the
        // triggers' 0x14 flag (0x20 on +0xFC) since 0x601D30 LaraCamera_ApplyModeAndTriggers last ran; the look's blend toward their point (+0x204 focusLookBlend).
        struct FocusEntry {
            std::string unit;
            int id = 0;
            float t = 0, w = 0;
            bool operator==(const FocusEntry&) const = default;
        };
        std::vector<FocusEntry> focusIn, focusOut;
        std::vector<std::pair<std::string, int>> focusFlags;
        float focusBlend = 0;
    } orbit_;
    float cameraSwing_ = 0; // cameraSwing()
    std::shared_ptr<SplineCamera> splineCam_; // shared_ptr: SplineCamera is complete only in Camera.cpp
    CameraState blendFrom_; // outgoing pose at the moment the camera manager switches
    float blendOut_ = 0, blendDuration_ = 0;
    bool cameraCut_ = false; // suppress render interpolation across a cut
    void switchScriptCamera(bool blend);
    void blendCamera(float dt);
    bool enemiesFrozen_ = false; // freezeEnemies
    uint64_t ticks_ = 0;
    UnitLoader loader_;
    std::shared_ptr<UnitStreamer> streamer_; // setAsyncStreaming; null = synchronous loads (shared_ptr: incomplete type)
    struct PendingUnit {
        std::string name, from; // queued neighbour, the unit it is relocated against
        uint64_t due = 0;       // tick it joins at
    };
    std::vector<PendingUnit> pending_;
    std::vector<LoadedUnit> units_;
    size_t current_ = 0;
    uint64_t unitsVersion_ = 0;
    std::string startUnit_;
    std::string playerUnit_; // unit the scripts were last told Lara is in (Runtime::setPlayerUnit); empty = level load
    std::optional<Spawn> startSpawn_;
    vec3 exteriorOrigin_{0};
    uint64_t levelLoads_ = 0;
    uint32_t respawns_ = 0;
    std::optional<CheckpointRef> checkpoint_;
    nlohmann::json checkpointSave_; // serializeCheckpoint() of the last checkpoint save
    std::optional<CheckpointRef> pendingCheckpoint_; // commit the respawn point and the world together if Lara survives this tick
    bool respawnDue_ = false;       // the death wipe is black: respawn() when the next tick starts
    uint16_t saveTarget_ = 0;       // uisavemenu 6 can target another stream unit for this commit
    uint32_t autosaveRequests_ = 0;
    script::Runtime script_;
    ai::Enemies enemies_{&targets};
    uint64_t scriptUnits_ = ~0ull; // unitsVersion_ the script runtime was synced to
    std::vector<script::UnitRef> unitRefs() const; // loaded units + cinematic objects, for script_/enemies_ setUnits
    size_t syncedObjects_ = ~size_t(0); // script object count syncObjects ran for
    bool restoredColliders_ = false;    // since restoreObjects, until tickObjects ran: syncObjects poses the colliders it makes
    size_t syncedPlates_ = 0;           // plates + loose bodies then (constructors / pulls make them after syncObjects)
    int32_t held_ = 0;                   // portable object Lara carries (0 none)
    std::vector<int32_t> stowed_;        // key items stowed on her (stow / unstow, Objects.cpp); saved
    bool stow(int32_t uid);              // message 0x1A9: out of her hands, hidden, with her
    bool insertStowed(const Engaged& at, bool fromClip = false);
    bool insertableStowed(const Engaged& at); // a stowed portable fits its record (insertStowed's test) // empty-handed at a receptacle naming a stowed key: 0x188, then 0x165
    void carryAlong();                   // what she holds or has stowed changes unit with her (script::Runtime::travel)
    MeleeState melee_;                   // Lara's close-combat / carry move in progress (Melee.cpp)
    std::map<std::string, std::unique_ptr<PortableDef>> portableDefs_; // by object name (portableDef)
    // Portables in receptacles (insertHeld / placePortables), by portable uid: the receptacle, a pole's horizpole markup
    // in col_ (-1: none yet; rebuildCollision drops it) and the uber receptacle's section (-1: an anim-graph one).
    // Receptacle sliders (joint value <= 0) by receptacle uid. Portables whose placement ran (a removed one stays out
    // after a load).
    struct Inserted {
        int32_t receptacle = 0;
        int markup = -1, section = -1;
        std::optional<glm::mat4> relative; // no marker snap: hand frame at release, in the receiving section's space
    };
    std::map<int32_t, Inserted> inserted_;
    // (uid, item) -> its markup in col_ (tickObjectMarkup; rebuildCollision re-adds them after the units' markup).
    // markupOwner names them "@uid" so Lara's ledge survives a rebuild and a save.
    std::map<std::pair<int32_t, int>, int> objectMarkup_;
    // The world frame of the model segment each object markup rides, as last placed (tickObjectMarkup): Lara on one
    // is carried by its change (tickObjects). Not saved: one tick's motion.
    std::map<std::pair<int32_t, int>, glm::mat4> objectMarkupFrame_;
    std::map<int32_t, physics::Joint1> slides_; // inserted portable's slider by receptacle uid
    // Rigid doors on a cylindrical joint (marker kind 2, l4_ballcourt 6505): position along the joint (units, World::
    // tickObjects), held within the `multibody` 77 limit 1 (kept in multibodyLo_ / Hi_ like the hinges' radians).
    std::map<int32_t, float> doorSlides_;
    std::set<int32_t> placed_;
    std::map<int32_t, physics::Joint1> plates_; // pressure-plate joints by uid (stepPhysics): Jolt's x and v between steps
    void bindMultibody();
    void bindUber();
    void bindTerrain();
    void bindLightHealth();
    void bindMarkup();
    void bindEnemies();
    void syncEnemyScripts(bool loading = false);
    // A unit's stream unit id: the id a loaded unit's portal to it carries (unitref values; 0 = no loaded portal names it).
    uint32_t streamUnitId(const std::string& unit) const;
    // A water volume the scripts changed (tru.exe water data, docs/GAMEPLAY.md "Water"): surface +0x58 moving toward
    // target +0x5C targetSurface at rate +0x60 units per 30 Hz frame (0x6C10D0 WaterVolume_Process), flow markers +0x64 flowMarkerA / +0x66 flowMarkerB with their positions
    // (0x69D690 WaterVolume_ResolveFlowMarkers) and strength +0x68 flowStrength. Unit frame; World::applyWaterState writes it into the volume's markup.
    struct WaterState {
        float surface = 0, target = 0, rate = 0;
        int16_t source = 0, sink = 0;
        float strength = 0;
        vec3 sourceAt{0}, sinkAt{0};
    };
    std::map<int32_t, WaterState> waterStates_; // by watervolume intro uid
    struct WaterDamage { float amount = 0, frames = 0; };
    std::map<int32_t, WaterDamage> waterDamage_; // damaging volumes (message 0x30: the eitr), by watervolume intro uid
    std::vector<physics::Scene::Water> physicsWater_; // stepPhysics: the loaded volumes for buoyancy (reused)
    void bindWater();
    void bindFeedback();
    std::map<uint64_t, uint32_t> padshocks_; // padshock member key -> its last rumble handle (NtPadshockInst +0xC rumbleHandle)
    void tickWaterStates(float dt);
    void applyWaterState(collision::Markup& m, vec3 offset) const; // a volume of rebuildCollision / a changed one
    // The volume `uid`'s markup in collision() and its unit; nulls when it is not loaded.
    std::pair<collision::Markup*, const LoadedUnit*> waterVolume(int32_t uid);
    std::map<std::pair<int32_t, uint32_t>, uint32_t> enemyValues_; // (intro uid, enemybase setter fn) -> value
    std::set<std::pair<std::string, uint16_t>> disabledMarkup_; // (unit, markup id)
    const cdc::Drm* objectDrm(const std::string& name);
    const formats::UberObjectData* prepareUber(const script::Object& o);
    std::map<int32_t, float> multibodyLo_, multibodyHi_; // native limits issued before hinges exist
    // Rigid-body hinges the grapple pulls this tick (pullGrappled): uid -> the limit it is drawn to, rad/s.
    std::map<int32_t, std::pair<float, float>> hingePull_;
    int32_t releasingHook_ = 0; // g_grapple's target until its next update after leaving the wall
    // Class-34 rigid bodies with a grapple feature (the tomb gate): their hinge has no motor, the pull moves it.
    bool pulledHinge(const script::Object& o);
    std::set<int32_t> multibodyLimitOff_; // `multibody` 75: objects whose joint limit is switched off (joint +0x174 flags bit 2)
    std::set<int32_t> multibodyFixed_; // `multibody` 3 (Disable) minus 2 (Enable): objects whose bodies are fixed again (+0x15C flags bit 0)
    // The independent coordinates of a class-34 joint, keyed by uid then 3*joint + axis - 1.
    // As with uber sections, an unloaded unit keeps its saved drives until its models are available.
    using RigidAxes = std::map<int32_t, physics::Joint1>;
    std::map<int32_t, RigidAxes> rigidJoints_;
    std::map<int32_t, nlohmann::json> rigidSaved_;
    RigidAxes* prepareRigidJoints(const script::Object& o, bool motor);
    std::pair<const physics::ObjectPhysics*, glm::mat4> recordModel(const script::Object& o, const physics::ObjectPhysics& p,
                                                                   const physics::Engagement& e);
    void poseRigidJoints();
    void restoreRigidJoints(const nlohmann::json& runtime);
    void saveRigidJoints(nlohmann::json& runtime) const;
    bool pushRigidHandle(const Actions& a, float speed);
    std::map<std::string, std::shared_ptr<const cdc::Drm>> objectDrms_;
    std::map<int32_t, std::optional<formats::UberObjectData>> uberData_;
    nlohmann::json serializeUbers() const;
    std::map<int32_t, std::vector<uint32_t>> uberStates_; // per section: current state, 0xFFFFFFFF in a transition
    // Section components (tru.exe 0x4D7550 UberSection_Update update): current state (+0x84 currentState) or running transition (+0x80), seconds in the
    // state (+0x88 stateTime) / transition; events fired once (+0x60 eventsFired); commanded: a command changed a section.
    // Joints: the simulated physics joints (action 9 creates, 10 removes; types 0 / 2, links 11); watches: range watches
    // (action 0x14, 0x49A5C0 PhysJoint_AddRangeWatch record: inside starts true, 0x4937A0 PhysMultibody_CheckRangeWatches).
    // health: section +0xDC health_DC (damage lowers it, 0x6D4690 UberObjectSection_TR8_OnHitMessage); removed: action 28 took the section's instance away.
    // engagement: the section's engagement set (+0xD4: UberSection::engagement, then state actions 0x1D), its offset in
    // the object section, -1 none.
    // clip / clipTime / rate / loop: the section instance's anim component (instance +0x280 animComponent_280 -> +0x14): the
    // animation-list clip it plays (-1 bind pose), seconds into it, its rate (channel +0x50), looping (channel +0x58
    // bit 2); a clip played once holds its last frame. model: state action 1 set the instance's model (+0x234) to it,
    // -1 the record's (+0x18 model).
    struct UberSectionState {
        int32_t state = -1, transition = -1; float time = 0, length = 0, health = 0; bool removed = false; int32_t engagement = -1;
        int32_t clip = -1; float clipTime = 0, rate = 1; bool loop = false;
        int32_t model = -1;
        uint32_t hiddenGroups = 0; // instance +0x23C, retained until the next action 8 on this section
        // Root motion of looping clips that end away from where they start (UberAnims::rootStep): the model-space
        // transform the passed loops (and the clips before this one) left the section with. Saved when not identity.
        glm::mat4 carry{1};
        // A section instance is a rigid body its joints hold (0x4D3DA0 UberObject_CreateSectionInstances / 0x4D8000 Uber_CreateJoint). `held`: a joint was created on it;
        // `freed`: its last joint was removed (action 10) while it had one: it falls as a loose body from `freedAt`
        // (model -> world), as ma_uo_bedroom_door's leaf once pulled or blown off its hinge. Saved.
        bool held = false, freed = false;
        glm::mat4 freedAt{1};
        // The velocity the removed joint had (units/s, world): the body starts with it (a prismatic joint's slide; the
        // ring door comes off its slide moving toward the rope's pull). Only its first step reads it: not saved.
        vec3 freedVel{0};
        // Freed with the section its hinge is on (`hangsOn`, -1 none): it keeps that hinge, at world `hang.pivot` /
        // `hang.axis` as of `freedAt` (Scene::Loose::hang; `hang.on` unused). Saved.
        int32_t hangsOn = -1;
        physics::Scene::Hang hang;
    };
    std::map<std::pair<std::string, int32_t>, std::optional<physics::EngagementSet>> uberEngagements_; // (object, offset)
    struct UberWatch { int32_t section = 0, joint = -1, range = -1; uint32_t mode = 0; bool inside = true; };
    // An uber object's animations (per object name): animation-list clips and names, patterns (anim references of
    // kind 1), and the skeleton of each object model its sections use (by model index).
    struct UberAnims {
        std::vector<anim::Clip> clips;
        std::vector<std::string> names;
        std::vector<anim::AnimPattern> patterns;
        std::map<uint32_t, std::shared_ptr<const scene::Skeleton>> skeletons;
        // Per clip: the root segment's frame at its last key over its frame at its first (model space), when they
        // differ: such a clip, looped, is a step that repeats, not a cycle (World::tickUber). Empty: a cycle.
        std::vector<std::optional<glm::mat4>> rootStep;
    };
    // The root segment's model-space frame of section `section`'s skeleton in `clip` at `t` (clamped); identity
    // without a skeleton.
    glm::mat4 uberRootAt(int32_t uid, int32_t section, int32_t clip, float t) const;
    std::map<std::string, std::shared_ptr<const UberAnims>> uberAnims_;
    // Plays an anim reference (0x444BA0 AnimComponent_PlayAnimRequest) on section `section`'s anim component: kind 0 an animation-list index, 1 a
    // pattern (its first animation at its rate); 2 (switch the anim set) is not in the data. Returns the clip's length
    // in seconds at that rate, 0 when nothing plays.
    float uberPlay(int32_t uid, size_t section, uint32_t kind, uint32_t index, bool loop);
    std::pair<const scene::Skeleton*, std::vector<glm::mat4>> uberSectionMatrices(int32_t uid, int32_t section) const;
    struct UberRuntime {
        std::vector<UberSectionState> sections;
        std::shared_ptr<const UberAnims> anims;
        uint64_t fired = 0;
        bool commanded = false;
        std::map<int32_t, physics::Joint1> joints;
        std::map<int32_t, physics::Swing> swings; // type 5, the suspended scale pans
        std::map<int32_t, physics::Joint3> joints3; // created type-7 (three-axis) joints: the Thor pillars
        std::map<int32_t, std::optional<float>> links; // type 11: follower offset, or disengaged until action 22
        // created type-8 fixed joints (engine fixed constraint, 0x4D1040 UberJoint_TypeToEngineType): body B holds still on body A (the world: as
        // posed at rest) until action 10 removes the joint (0x4D6220 Physics_RemoveJointById) and frees it (sa_uo_naga_statue's floor slabs)
        std::set<int32_t> fixed;
        std::vector<UberWatch> watches;
        bool intangible = false;            // action 5: instance +0x18 flags_18 bit 0x20000000, collision callbacks skip it
        bool grappleOff = false;            // action 0x1A / 0x19: instance +0x1C flags_1C bit 2 set / cleared, not a grapple target
         vec3 origin{0}; // intro position in the frame of the retained physics state
    };
    std::map<int32_t, UberRuntime> uberRuntime_;
    std::vector<std::pair<int32_t, uint32_t>> uberEvents_; // (uid, event index) for the script's vt 54
    void uberEnter(int32_t uid, size_t section, uint32_t state);
    void uberBegin(int32_t uid, size_t section, uint32_t transition);
    void uberFire(int32_t uid, size_t section, uint32_t kind, uint32_t value);
    void tickUber(float dt);
    void syncGrappleLoads(const script::Object& object, UberRuntime& rt, const formats::UberObjectData& data);
    void uberAction(int32_t uid, size_t section, const formats::UberAction& a); // a state's entry action (0x4D86A0 UberSection_ExecuteStateAction)
    std::optional<physics::Joint1> makeUberJoint(int32_t uid, int32_t joint); // frame, mass, gravity; at rest at 0
    std::optional<physics::Swing> makeUberSwing(int32_t uid, int32_t joint);
    std::optional<physics::Joint3> makeUberJoint3(int32_t uid, int32_t joint); // a type-7 joint's body; at rest at 0
    int32_t uberSectionJoint3(int32_t uid, int32_t section) const; // the type-7 joint the section rides (through hinges / fixed joints), -1 none
    struct UberPush3 { int32_t uid = 0, joint = -1; vec3 before{0}; } uberPush3_; // this tick's pushed three-axis joint
    void uberWatches(int32_t uid); // range watches on the last step's joint positions (triggers 14 / 15)
    std::optional<glm::mat4> uberJointPose(int32_t uid) const;
    int32_t uberModelJoint(int32_t uid) const;
    void pushUberJoints(const Actions& a); // Lara grips / pushes an uber object riding a level prismatic joint
    void useSwitchClip(const script::Object& o); // Lara plays the switch's use clip, aligned to it (Objects.cpp)
    vec3 uberGrip_{0};                     // last tick: Lara grips one (her stick moves it): its axis toward her facing, 0 = none
    struct UberPush { int32_t uid = 0, joint = -1; float before = 0; bool rigid = false; } uberPush_; // this tick's pushed joint
    // The push / pull record Lara grips; `face`: the way she faces while gripping it (0: her own facing, World::pushUberHandle)
    // `hold`: on a three-axis joint, where she stood from the joint's position when she gripped it.
    // `gear`: the record asks for objects she carries (Thor's gear). `across`: decided at the grip.
    // `faceAt`: the hinge's angle when `face` was taken (the handle's facing turns with its hinge; `faceSet` once taken).
    struct UberHandle { int32_t uid = 0, section = -1, kind = 0; vec3 face{0}; std::optional<vec3> hold; bool gear = false; int32_t segment = -1; int8_t across = -1; bool faceSet = false; float faceAt = 0; } uberHandle_;
    physics::Joint3* uberSlide(int32_t uid); // the three-axis joint the object's model 0 rides (push blocks, Thor pillars), null none
    uint32_t pushCameraData_ = 0xFFFFFFFFu; // gamebase 50: DTP id given to CameraManager's type-4 camera (0x779C60 GameBase_SetPushCameraData)
    int uberMoving_ = 0; // this tick, gripping it: the way her stick moves it (1 forward, -1 back, 2 left, -2 right; 0 not)
    std::map<std::pair<std::string, uint32_t>, std::shared_ptr<const physics::ObjectPhysics>> modelPhysics_; // (object, model)
    std::map<int32_t, nlohmann::json> uberSaved_; // restored uber state of objects not prepared since (prepareUber applies it)
    std::map<std::pair<std::string, uint32_t>, bool> lightStates_;
    std::map<std::pair<std::string, uint32_t>, bool> terrainStates_; // (unit, model) survives streaming
    uint64_t lightsVersion_ = 0;
    uint64_t terrainVersion_ = 0;
    uint64_t sectionVisibilityVersion_ = 0;
    // One per collision().dynamics entry: owner, model segment and its bind frame, hinge (-1 = posed by script()),
    // uber section (-1 = the object's own model: posed by its joint / script; else that section's model, posed by the
    // section's joint and clip).
    struct ObjectCollider { int32_t uid; int segment; int hinge; glm::mat4 intro, frame; int section = -1; int jaw = 0; bool instance = false; };
    // Linked sliding bodies (Objects.cpp linkedJaws; ca_rb_crusher_slim): uid -> each model's slide axis in model space;
    // the joint position (script::Object::Joint) moves model k along axis k.
    std::map<int32_t, std::array<vec3, 2>> jaws_;
    const physics::ObjectPhysics* modelPhysics(const std::string& name, uint32_t model); // modelPhysics_, loaded on first use
    std::vector<ObjectCollider> colliders_;
    size_t syncedAnchors_ = 0; // script anchors at the last syncObjects (riders of spline movers collide)
    // Hit shapes of objects that only shots meet (anim graphs leaving a state on damage whose object does not collide
    // otherwise: l1_kraken_room's chain links 61 / 62): World::shotRay tests them, nothing else does.
    std::vector<collision::Dynamic> shotOnly_;
    std::vector<glm::mat4> shotOnlyLocal_; // each shape's segment frame in its object's model space
    void poseShotOnly();                   // their world frames: the object's intro, or the marker it is anchored to
    // Fixed rigid bodies (class 34, no joint, not loose, not a grapple anchor) that collide with nothing in ours: the
    // rope's bends meet them (Player::setRopeSolids; tru.exe's rope casts 0x6B1CC0 Rope_CastAgainstBodies meet every instance body), at their
    // intro frames. A bend on one enables it (stepPhysics: it turns loose). l4_temple's statue head 5236.
    std::vector<collision::Dynamic> ropeSolids_;
    std::map<std::string, std::shared_ptr<const physics::ObjectPhysics>> objectPhysics_; // by object name; null = none
    const physics::ObjectPhysics* objectPhysics(const std::string& name); // objectPhysics_, loaded on first use
    std::optional<glm::mat4> markerFrame(const script::Object& o, int id); // HInfo marker `id` of `o` in the world
    physics::Scene physics_;
    Health health_;
    Tailoring tailoring_;
    WaterSim water_;
    float air_ = 1.0f;
    bool submerged_ = false;
    Wetness wetness_;
    Bends bends_;
    uint64_t bendUnits_ = ~uint64_t(0); // unitsVersion_ bends_ was synced to
    // gadgets (Gadgets.cpp)
    void tickGadgets(const Actions& a, float dt);
    void explode(vec3 at);
    void throwLayer(std::vector<anim::LocalTransform>& local) const; // throw clip over the upper body
    void grappleLayer(std::vector<anim::LocalTransform>& local) const; // Player::grappleUpper over the upper body
    // Feet on the object she stands on, hands on the ledge she hangs from, head to her target (Ik.cpp passes; World.cpp)
    void limbLocks(std::vector<anim::LocalTransform>& local, std::vector<glm::mat4>& bones);
    IkReport ik_; // what the passes did this tick (derived from the state: not saved, not hashed)
    std::vector<Grenade> grenades_;
    std::vector<vec3> explosions_;
    bool lightHeld_ = true, grenadeHeld_ = true; // no press edge on the first tick
    float lightCooldown_ = 0, grenadeCooldown_ = 0;
    float throwT_ = -1;              // seconds into the throw clip; -1 = not throwing
    vec3 throwAt_{0};                // landing point chosen on the press
    // Script flinch (World::tickFlinch; docs/GAMEPLAY.md "Script flinch overlay"): Lara's upper-body chart (tru.exe chart
    // object *(player globals +0xF14 upperBodyChart)) enters S90 on message 0x1DA / 0x1DB and plays pattern +0x488 on anim section 1
    // (segments 14..106). `flinchAnim_` crossfades the section's requests; both saved (serializeRuntime "flinch").
    void tickFlinch(float dt);
    void flinchLayer(std::vector<anim::LocalTransform>& local) const;
    FlinchState flinch_;
    anim::AnimController flinchAnim_{anims_.skeleton};
    CombatState combat_ = fullClips(anims_.weapons);
    double aimTime_ = 0; // pose clips' clock
    bool interactHeld_ = true;     // no press edge on the first tick
    bool grappleHeld_ = true;      // no press edge on the first tick
    GrapplePress grapplePress_;    // this tick's grapple press edge (grapplePress())
    bool cameraAssist_ = false;
    bool recenterHeld_ = true, fieldCameraHeld_ = true; // press edges (none on the first tick)
    bool fieldCamera_ = false;
    float fieldZoom_ = 0;
    void postGrappleContact();
    float pullT_ = 0;              // seconds of heaving on a mounted grapple target
    int32_t lastPulled_ = 0;
    std::vector<Pickup> pickedUp_;
    // motorcycle (Vehicle.cpp)
    bool tickVehicles(const Actions& a, float dt); // true while Lara is on a bike: Player::tick is skipped
    bool ridingBike() const;                       // on a bike in its ride phase (not mounting / dismounting): guns allowed
    void syncVehicles();                           // register the loaded units' bike intros (after streaming)
    void mountBike(int32_t uid);                   // larabase 52: on the bike at once, riding (script_.takeMounts)
    void driveBike(Bike& b, const Actions& a, float dt); // rider input for the next physics step
    std::vector<physics::Scene::Vehicle> bikeVehicles(); // the ridden bike for physics_ (stepPhysics)
    void readBikes(float dt);                      // after the step: bike pose, landing, ramming; Lara on it
    void bikeEntry();       // a level load into a unit the motorcycle travels to: it is there (Vehicle.cpp)
    void birthVehicle(int32_t uid, const std::string& unit, vec3 at, const glm::mat4& frame);
    void syncBikeObjects(); // the bikes' script instances live where their bikes are
    bool bikeEntryDue_ = false;
    void placeBike(int32_t uid, int32_t target, int32_t marker); // instance 26 on a parked bike: onto an object / its marker
    std::optional<std::array<int32_t, 3>> bikePlace_; // a placement of the bike she sits on, waiting for her to be taken off it
    uint64_t bikePlaceTick_ = 0;
    void settleBike(Bike& b);                      // height and pitch from its wheels' ground contacts
    void ramEnemies(Bike& b);
    vec3 bikeOffset(const Bike& b) const;          // its unit's stream offset (0 when not loaded)
    std::map<int32_t, Bike> bikes_;
    int32_t riding_ = 0;                           // uid of the bike Lara is on, 0 = none
    bool bikeInteractHeld_ = true;
    std::map<const Damageable*, uint64_t> rammed_; // target -> tick of the last ram (one hit per contact)
    // the yacht she can drive (Boat.cpp)
    bool tickBoat(const Actions& a, float dt, bool interactPressed); // from tickVehicles; true while she is at a wheel
    void seatAtHelm(const Boat& b);                          // her root on the hull: the seat, or her way to / from it
    std::vector<physics::Scene::LooseDrive> boatDrives();    // the driven yachts' push for physics_ (stepPhysics)
    void readBoats();                                        // after the step: she is where the hull went; riders follow
    bool updateBoatCamera(const Actions& a, float dt);       // the helm camera; false: the orbit camera's turn
    std::optional<glm::mat4> boatCarry(const BoatSpec& spec) const; // intro-frame -> now, for what rides the driven yacht
    std::optional<Prompt> boatPrompt() const;                // the icon at a wheel she can take (updatePrompt)
    void boatRespawn();                                      // a respawn at a driven yacht's deck checkpoint: on its deck
    nlohmann::json serializeBoats() const;                   // serializeVehicles' "boats"
    void restoreBoats(const nlohmann::json& j);
    std::map<int32_t, Boat> boats_;
};

// The unit's `player` intro (objectlist.txt name), else the first intro; nullopt if the unit has none.
std::optional<Spawn> findSpawn(const cdc::BigfileSet& bigfile, const cdc::Drm& unit);
// Water volumes of a unit as type-10 ("water", MUD flag 0x100000) markup boxes, as tru.exe builds them
// for each `watervolume` instance (0x5D7130 TRMarkupManager::AddWaterVolumeBox): its intro data's box around the instance, surface = top.
// points = {AABB min, AABB max (max.z = surface), centre, half extents, (cos yaw, sin yaw, 0), 4 x wave (kx, ky, speed),
// 4 x (height, 0, 0) (zero without waves: data +0x4E flags bit 1), then the current: kWaterSink / kWaterSource positions,
// kWaterFlow (strength in units per 30 Hz frame, radius, horizontal only), kWaterIds (source, sink marker ids, signed priority),
// optional kWaterSurfaceIntro (linked instance UID in x). See docs/GAMEPLAY.md "Water".
std::vector<collision::Markup> findWater(const cdc::BigfileSet& bigfile, const cdc::Drm& unit);
inline constexpr size_t kWaterSink = 13, kWaterSource = 14, kWaterFlow = 15, kWaterIds = 16, kWaterSurfaceIntro = 17;
// The current at `p` in volume `m` (tru.exe 0x6ACB60 WaterVolume_GetFlow), units/s; zero for still water and two-point markups.
vec3 waterFlow(const collision::Markup& m, vec3 p);
// `p` inside water box `m` (a findWater markup) grown by `grow` per axis in the box frame.
bool insideWater(const collision::Markup& m, vec3 p, vec3 grow = vec3(0));
// Sea waves of a water volume (tru.exe 0x69DA80 Water_GetWaveHeight): sum_i height_i (sin(kx_i x + ky_i y + speed_i t) - 1), <= 0, with t =
// game seconds mod 200 pi (0x6ADB70 Water_AdvanceWaveClock, 0x6C10D0 WaterVolume_Process); 0 for volumes without waves.
float waveHeight(const collision::Markup& m, vec2 xy, double seconds);
// The drawn sea's swell over tru.exe's waves (ou-game: render::ocean::Swell while Enhanced water draws the FFT ocean, in
// world units on the sim's sea clock; null = none: Original water, the afl sea, tests). Process-wide (one game per
// process). With it a sea's surface is the one water.vert draws, waves + swell clipped at the rest plane, for
// everything (swimming, floating bodies, the eye's water), so a floating deck stays dry (docs/GAMEPLAY.md "Floating
// objects").
using SeaSwell = float (*)(const void* user, vec2 xy, double seconds);
void setSeaSwell(SeaSwell fn, const void* user);
// The surface's height over the top: waveHeight, plus on a sea the swell set by setSeaSwell (clipped at 0).
float surfaceHeight(const collision::Markup& m, vec2 xy, double seconds);
// Water surface z of volume `m` at `xy` (top + surfaceHeight, tru.exe 0x6AD010 WaterVolume_GetSurfaceZ).
inline float waterSurface(const collision::Markup& m, vec2 xy, double seconds) { return m.points[1].z + surfaceHeight(m, xy, seconds); }
// The sea program's VS InstanceParams 3-6 (c60-c63: kx, ky, phase, height per wave; 0x69DFB0 Water_SetWaveShaderParams); zero without waves.
std::array<vec4, 4> waveRegisters(const collision::Markup& m, double seconds);
// The water the camera looks at Lara in (tru.exe 0x5EA200 Water_GetCameraDepthUnderSurface, the under-water pass / fog test): the volume Lara is
// swimming in, else the one her feet are below the (wave) surface of; `surface` = that surface at `eye`'s xy, `seconds`
// the sea clock. nullopt = Lara is not in water: no under-water look, even if her box (l2 yacht deck) is inside a sea
// volume whose top is above her.
struct EyeWater { int markup; float surface; };
std::optional<EyeWater> eyeWater(const World& w, vec3 eye, double seconds);

// ---- input ------------------------------------------------------------------------------------
// Keyboard + mouse buttons + the gamepad in use (platform::DeviceState, built from SDL events) -> actions, through
// the user's bindings (config::InputConfig; defaults are tru.exe's, docs/GAMEPLAY.md "Controls": WASD/arrows move,
// Shift sprint, Alt walk, Space jump, Ctrl drop, E interact, Q grapple, mouse right / G target lock, left / H fire,
// R weapon, V health pack, F light, Caps Lock grenade, Tab PDA; pad A jump, B drop, X grapple, Y interact, LB sprint,
// RB grenade, LT lock, RT fire, Back PDA, d-pad up / left / right health / light / weapon). The move stick (default left;
// lightly = walk) and look stick (default right) are config moveStick / lookStick.
// Mouse look is added by the app: it accumulates relative motion per frame and feeds it to the next tick as a rate
// (see ou-game), scaled by mouseScale and flipped by invertX / invertY.
struct Controls {
    enum Action { Forward, Back, Left, Right, Walk, Sprint, Jump, Drop, Interact, Draw, Fire, Aim, Switch, Weapon, Heal, Grapple,
                  Save, Load, Hint, Answer, Pda, Light, Grenade, Recenter, Camera, Pause, MenuUp, // config::bindableActions() order
                  ManualAim = MenuUp + 8 };                                                     // (after the 8 menu keys)
    std::vector<std::vector<platform::InputRef>> actions; // per config::bindableActions() entry
    float mouseScale = 1.0f;
    bool invertY = false, invertX = false;
    int moveStick = 0, lookStick = 1; // 0 left, 1 right, -1 none
    Controls() : Controls(config::InputConfig{}) {}
    explicit Controls(const config::InputConfig& c); // throws std::runtime_error naming an unknown input
    bool bound(Action a, const platform::InputRef& r) const { return std::ranges::find(actions[a], r) != actions[a].end(); }
    // The menu navigation `r` is bound to (ui::Nav order: up, down, left, right, accept, back, delete, alt); -1 = none.
    int menuNav(const platform::InputRef& r) const;
};
Actions readDevices(const Controls& controls, const platform::DeviceState& devices);
// tru.exe's input system update (0x483520 StickRateFilter_Update, InputSystem 0xA02B68 g_InputSystem, once per frame at the end of the frame in
// MainG2_PlatformUpdate, before PumpWindowMessages) filters each stick axis pair: before the poll, output (+0x04 lastOutput)
// <- the last output and the axis takes its pending raw value (+0x08 pendingRaw); the device's events (the remap device 0x488C70 InputRemapDevice::Poll
// turns bound keys into axis events, key pairs as max / -max) write the new raw value; then if the pair's raw step
// |raw - pending| exceeds the axis rate (+0x0C) x dt, dt = elapsed ms x 30 / 1000, the pair keeps its previous output
// for this frame; pending <- raw either way, so the step lands one frame later. Buttons are not filtered. The move
// stick (axes 0 / 1) gets rate = Lara's data +0x658 moveStickRate (0.4, 0x721F80 PLAYER_Init when > 0); every other axis keeps FLT_MAX (0x480FC0 Input_ResetAxes)
// [O: decomp]. A key press therefore reaches the stick record (0x706540 PlayerInput_UpdateStick +0x18) a frame after its button would, as
// WineChartTrace measured (4 of 5 takes; the fifth, the first after a checkpoint birth, had a long frame and passed).
// Ours runs it per 60 Hz tick with dt = 0.5 (a tick in 30 Hz frames) [I: tru.exe measures wall time].
class StickRateFilter {
public:
    explicit StickRateFilter(float rate) : rate_(rate) {}
    glm::vec2 step(glm::vec2 raw, float dtFrames) {
        const glm::vec2 prev = out_, last = pending_;
        pending_ = raw;
        out_ = rate_ * dtFrames < glm::length(raw - last) ? prev : raw;
        return out_;
    }

private:
    float rate_;
    glm::vec2 out_{0}, pending_{0};
};
// Lara's move stick rate (lara.drm data +0x658 moveStickRate), nullopt without the object or when not positive (no filter).
std::optional<float> moveStickRate(const cdc::BigfileSet& bigfile);
// What button placeholders in locals.bin text name (ui::PromptNames, tru.exe 0x5A7C20 UIText_ExpandButtonPrompts): per tru.exe virtual button
// 0..24 (GAMEPLAY.md "Controls") and the keys Return / Escape / BackSpace (25..27: menu_accept / menu_back / menu_delete),
// the control bound in `controls` on the device in use. Keyboard: the first key, else the mouse button ("L Mouse",
// locals.bin 5050..5052); the pad: the first pad control's name as the Xbox 360 pad lists them (5061..5076: icon code
// points, "Start Button" / "Back Button"), else the placeholder's own icon. Empty: nothing bound (draws "<Unknown>").
std::array<std::string, 28> promptNames(const Controls& controls, bool gamepad, const locale::Strings& strings);

// CONTROL CONFIGURATION > BUTTON CONFIGURATION rows: tru.exe's list [O buttons1/2 captures; its four VEHICLE rows are
// our forward / back / jump / fire and not listed], then ours (`label`, no locals.bin name).
struct ControlRow {
    int16_t name;       // locals.bin, 0 = label
    const char* label;
    const char* action; // config::bindableActions() entry
};
inline constexpr std::array<ControlRow, 35> kControlRows{{
    {1038, "", "forward"}, {1039, "", "back"}, {1040, "", "left"}, {1041, "", "right"}, {1042, "", "drop"}, {1043, "", "jump"},
    {1044, "", "grapple"}, {1045, "", "interact"}, {1046, "", "fire"}, {1047, "", "grenade"}, {1048, "", "manual_aim"},
    {1049, "", "pause"}, {1050, "", "pda"}, {1051, "", "heal"}, {1052, "", "weapon"}, {1053, "", "walk"}, {1055, "", "light"},
    {1054, "", "camera"}, {1056, "", "aim"}, {1057, "", "sprint"}, {0, "RECENTER CAMERA", "recenter"},
    {0, "CHANGE TARGET", "switch"}, {0, "DRAW / HOLSTER", "draw"}, {0, "QUICK SAVE", "save"}, {0, "QUICK LOAD", "load"}, {0, "HINT", "hint"}, {0, "ANSWER", "answer"},
    {0, "MENU UP", "menu_up"}, {0, "MENU DOWN", "menu_down"}, {0, "MENU LEFT", "menu_left"}, {0, "MENU RIGHT", "menu_right"},
    {0, "MENU SELECT", "menu_accept"}, {0, "MENU BACK", "menu_back"}, {0, "MENU DELETE", "menu_delete"}, {0, "MENU TASK", "menu_alt"}}};
// The inputs bound to `action` on one device class (keyboard + mouse, or the pad), as tru.exe's list shows them: names
// joined by "/" ("H/L Mouse"), pad buttons as their icons. Empty = unmapped.
std::string boundNames(const config::InputConfig& c, const std::string& action, bool gamepad, const locale::Strings& strings);
// The original's capture: `r` replaces the inputs of its device class (keyboard + mouse, or the pad) bound to `action`;
// unmap removes them (BackSpace UNMAP).
void rebind(config::InputConfig& c, const std::string& action, const platform::InputRef& r);
void unmap(config::InputConfig& c, const std::string& action, bool gamepad);

// Scripted input for deterministic replays. Text, one event per line: `<seconds> <action> [value]`.
// Actions: forward, right (stick axes -1..1), walk, jump, drop, interact, save, load, draw, fire, aim, switch,
// weapon, heal, grapple, sprint (0/1), lookx, looky (rad/s).
// A value persists until changed; times map to tick round(seconds * 60). '#' starts a comment.
// Or JSON (first character '[' / '{'): the chart contract's [[tick, mask], ...] at 60 Hz, or a Wine corpus case object
// with that array in "input" (shifted by spawn.hold_ticks); see InputScript::parse in Input.cpp.
class InputScript {
public:
    static InputScript parse(std::string_view text); // throws std::runtime_error with the line number
    static InputScript load(const std::filesystem::path& path);
    Actions at(uint64_t tick) const; // state after applying every event with tick <= `tick`
    // A Wine case's "camera_follow" ("dx,dy,dist,height"): the pin (World::pinCamera), and the stick yaw atan2(dy, dx) the
    // world reads input against (World::pinStickYaw); nullopt without.
    std::optional<CameraFollow> cameraFollow() const { return cameraFollow_; }
    std::optional<CameraSeed> cameraSeed() const { return cameraSeed_; } // a freecam take's "camera_at_key"
    // The stick's world yaw at `tick`: a take's recorded camera heading ("camera_yaw", the latest entry at or before
    // `tick`; before the first, the first), else camera_follow's atan2(dy, dx); nullopt without either.
    std::optional<float> cameraYaw(uint64_t tick = 0) const {
        if (!cameraYaw_.empty()) {
            auto it = cameraYaw_.upper_bound(tick);
            return it == cameraYaw_.begin() ? it->second : std::prev(it)->second;
        }
        return cameraFollow_ ? std::optional<float>(std::atan2(cameraFollow_->dy, cameraFollow_->dx)) : std::nullopt;
    }
    bool cameraYawRecord() const { return !cameraYaw_.empty(); } // "camera_yaw" present: the pin follows it per tick
    // tru.exe's camera rows right / down / look at `tick` ("camera_rows", the latest entry at or before it; before the
    // first, the first); nullopt without the record.
    std::optional<std::array<vec3, 3>> cameraRows(uint64_t tick) const {
        if (cameraRows_.empty()) return std::nullopt;
        auto it = cameraRows_.upper_bound(tick);
        return it == cameraRows_.begin() ? it->second : std::prev(it)->second;
    }
    // The script carries tru.exe's recorded stick ("stick"): its move axes are already the filtered stick record, so the
    // app does not run StickRateFilter on them.
    bool stickRecord() const { return stickRecord_; }
    // The dt tru.exe's input update used for the frame `tick` reads, in 30 Hz frames ("frame_dt"); nullopt: not recorded.
    std::optional<float> frameDt(uint64_t tick) const {
        const auto it = frameDt_.find(tick);
        return it == frameDt_.end() ? std::nullopt : std::optional<float>(it->second);
    }

private:
    struct Event { uint64_t tick; std::string action; float value; };
    std::vector<Event> events_; // sorted by tick (stable)
    std::optional<CameraFollow> cameraFollow_;
    std::optional<CameraSeed> cameraSeed_;
    bool stickRecord_ = false;
    std::map<uint64_t, float> frameDt_;
    std::map<uint64_t, float> cameraYaw_; // "camera_yaw"
    std::map<uint64_t, std::array<vec3, 3>> cameraRows_; // "camera_rows"
};

} // namespace ou::game
