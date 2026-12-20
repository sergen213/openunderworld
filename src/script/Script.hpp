// TRU scripted objects: cdc script types (DRM section type 8), intro script links, trigger volumes/planes,
// switches, doors and push blocks. Evidence, observed vs inferred: docs/formats/SCRIPTS.md.
// Frame: Z-up game units, world frame (unit render-terrain frame + the unit's streaming offset).
#pragma once

#include "anim/Anim.hpp"
#include "cdc/Cdc.hpp"
#include "formats/AnimGraph.hpp"
#include "formats/Formats.hpp"

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ou::collision { class CollisionMesh; }

namespace ou::script {

namespace vm { struct Instance; struct Value; class Program; class Machine; }

using glm::vec2;
using glm::vec3;

// ---- cdc script types (section type 8, ScriptTypeStreamData) -------------------------------------
// One bytecode word: opcode in the top byte (cdc SCMD_* numbering, as cdcEngineDXHR ByteCodeEnum.h),
// signed 24-bit argument; the operand words that follow an opcode are attached to it.
struct Instr {
    uint8_t op = 0;
    int32_t arg = 0;
    uint32_t word = 0;            // raw code-word offset (JMP/JMPF use these, including operands)
    std::vector<cdc::Pointer> ptrs; // CALLU/CALLn/PUSHC operands (function, prototype, constant)
    uint32_t ref = 0;               // ISTYPE operand: script type section id (resource reference)
    uint32_t imm = 0;               // PUSH operand word; any other unrelocated operand word (START's null function)
    std::string text;               // PUSHC: relocated constant string
    // CALLU on a builtin container method: the unrelocated operand {u8 1, u8 DataType, u16 index} with bit 0 set that
    // the link pass 0x57EE20 Script_LinkCode replaces by NativeBuiltInImpl's Function (DataType 7 DYNARRAY, 8 MAP; docs/re/SCRIPT_NATIVES.md).
    uint8_t builtinType = 0;        // 0 = not a builtin call
    uint16_t builtinIndex = 0;
};
inline constexpr uint8_t kOpPush = 0x02, kOpPushSA = 0x0F, kOpCallU = 0x65, kOpCall1 = 0x66, kOpCall5 = 0x6A,
                         kOpRet = 0x7B, kOpCount = 0x86;
inline constexpr uint8_t kDataDynArray = 7, kDataMap = 8; // DataType low nibble of builtin containers

// Operand words of an opcode, as tru.exe's link pass 0x57EE20 Script_LinkCode walks code: one for 02 05 34 35 3B 3C 65 66 68-6C 6E-72
// 74-77 7E 7F, two for 67 6D 73, none otherwise.
constexpr int operandWords(uint8_t op) {
    if (op == 0x67 || op == 0x6D || op == 0x73) return 2;
    if (op == 0x02 || op == 0x05 || op == 0x34 || op == 0x35 || op == 0x3B || op == 0x3C || op == 0x65 || op == 0x66 ||
        (op >= 0x68 && op <= 0x6C) || (op >= 0x6E && op <= 0x72) || (op >= 0x74 && op <= 0x77) || op == 0x7E || op == 0x7F)
        return 1;
    return 0;
}
// One code word as the DRM stores it: its value and whether a pointer relocation (ptr) or a resource reference (ref)
// patches it.
struct CodeWord {
    uint32_t value = 0;
    std::optional<cdc::Pointer> ptr;
    bool ref = false;
};
// Decodes a function's code (parseScriptType; PUSHC texts are filled in by the caller). Every opcode consumes its
// operandWords(); a relocated word outside an operand slot is attached to the instruction before it (none in the 82
// units). Throws FormatError on an unknown opcode or code that starts with an operand.
std::vector<Instr> decodeCode(std::span<const CodeWord> words);

struct Member {
    uint8_t type = 0;       // DataType byte: low nibble DTVOID..NTENUM (10 NATIVE, 11 SCRIPT), 0x80 = A<B>
    uint32_t typeId = 0;    // NATIVE/SCRIPT: script section id of the type (A for A<B>); 0 otherwise
    uint32_t argTypeId = 0; // A<B>: script section id of B
    uint16_t offset = 0;    // byte offset in the object instance
    uint16_t name = 0;      // symbol id (the PC data has no member names)
    std::optional<uint32_t> init; // first u32 of the initial value (instanceref: target intro unique id)
    bool inlineInit = false; // BOOL/INT/FLOAT default stored in the member record; not applied by instantiate [U: applying
                             // all of them changes l1 kraken-room scripts (GameReal.KrakenRoomRappel)]
    std::optional<uint32_t> init2; // terraingroup: model index (init's low u16 is the stream unit id)
    std::optional<cdc::Pointer> initAt; // NATIVE/SCRIPT: where the initial value lives (sound: inline SoundPlex)
    std::string initText;   // NATIVE/SCRIPT: a C string the value's first word points to (music: the track name), else
                            // its second word (messagechannel {mode, name}: the channel name)
    std::array<uint32_t, 6> initWords{}; // NATIVE/SCRIPT: words 1..6 of the initial value (padshock: 6 floats)
    // DYNARRAY: the initial elements ({count, {index, element*}...}; l3_main_bedroom firetriggervolume 6516 +16: four
    // `playersensor` values), each a record of the element type with its own init as a member's.
    std::vector<Member> elements;
};

// Dynamic-array elements in the VM: element i of the DYNARRAY member at byte offset `array` (< 0x4000) is the member
// offset elementOffset(array, i) (+ the byte inside the element); the array member's own field holds the count.
inline constexpr uint32_t kElementBit = 0x40000000u, kMaxElements = 256;
constexpr uint32_t elementOffset(uint32_t array, uint32_t index) { return kElementBit | array << 16 | index << 8; }
constexpr bool isElement(uint32_t offset) { return (offset & kElementBit) != 0; }

// A messagechannel member's value: its channel, identified by name (0x4A3680 NtMessageChannel::NtMessageChannel registers channels by name, 0x5D0700 MessageChannel_SubscribeByName;
// equality 0x4A2E90 MessageChannel_Equals compares the registered channel). FNV-1a of the name.
constexpr uint32_t channelId(std::string_view name) {
    uint32_t h = 2166136261u;
    for (const char c : name) h = (h ^ uint8_t(c)) * 16777619u;
    return h;
}

struct Function {
    cdc::Pointer self{};  // Function record, used by CALLU/CALLn operands
    int16_t vtIndex = -1; // prototype vtable slot; -1 = not virtual
    cdc::Pointer proto{}; // its prototype (CALLn operands point at prototypes)
    uint16_t argCount = 0, localCount = 0;
    std::vector<Member> locals; // +0x0C argCount: DataMember records (offset = byte offset in the frame, init = initial value)
    // Byte offset of each argument in the callee's locals (prototype +0x0C: 0x14-byte records, u16 +0x0C). Arguments
    // start at 0 in declaration order with their own sizes (natla_end_mover 19053 vt 0: native 20 bytes, int @20,
    // string @24); there is no `this` local.
    std::vector<uint16_t> argOffsets;
    uint8_t returnType = 0; // DataType low nibble; zero = void
    bool native = false;
    uint32_t wordCount = 0;
    std::vector<Instr> code;
};

struct ScriptType {
    uint32_t id = 0, superId = 0; // section ids (0 = no super type)
    std::string nativeName;       // native-backed types only ("instance", "triggervolumebase", ...)
    uint16_t size = 0;            // instance data bytes
    std::vector<Member> members;
    std::vector<Function> functions;
    // +0x40 stateTable (count: u8 +0x3E stateCount): Function record run on entering state n (tru.exe 0x57B560 ScriptObject_Run; Run() enters state 0)
    std::vector<cdc::Pointer> states;
    std::vector<int16_t> prototypes; // +0x34: declared prototypes' vtable slots (native types bind callbacks by index)
};
// Parses drm.sections[index] (type 8). Throws cdc::FormatError on layout mismatch or unknown opcodes.
ScriptType parseScriptType(const cdc::Drm& drm, uint32_t index);

inline constexpr uint32_t kInstanceRefType = 51; // script id of native "instanceref" (game/script/game/game)
// Script vtable slots the runtime dispatches to. Triggervolume: [O] triggervolume.drm script 3484
// (Enter 54 / Exit 55 are called natively, they call OnFirstIn/OnIn and OnOut). Plane cross and switch
// use: [I] the slots almost every triggerplane / switch intro script overrides.
inline constexpr int16_t kVtOnIn = 70, kVtOnOut = 71, kVtOnFirstIn = 72, kVtPlaneCross = 54, kVtSwitchUsed = 55;

// Intro unique ids a function dereferences: PUSHSA of an instanceref member, in bytecode order, including
// the targets of non-virtual functions of the same type it calls (CALLn to one of their prototypes).
std::vector<int32_t> functionTargets(const ScriptType& t, const Function& f);

// ---- trigger shapes (intro data; tru.exe 0x5CD1B0 TriggerVolume_TestPlayer volumes, 0x5CCC20 ScriptTrigger_TestPlane planes) --------------------------
enum class ShapeKind : uint8_t { Box = 1, Sphere = 2, Plane = 3 };
struct Shape {
    ShapeKind kind = ShapeKind::Box;
    vec3 half{0};          // box: half extents; plane: x/z = half size of the local XZ rectangle
    float radius = 0;      // sphere
    bool oneSided = false; // plane: data+0x44 != 0
};
// Shape of a trigger volume (`plane` false) or plane from its intro data; nullopt if a volume's data
// has an unknown shape type. Throws cdc::FormatError on out-of-range reads.
std::optional<Shape> parseShape(const cdc::Drm& unit, const cdc::Pointer& data, bool plane);

// Both exe tests use the instance position + (0, 0, 200).
inline constexpr float kTestPointHeight = 200;
// Is `p` inside `s` placed at `pos` with Euler `rot` (R = Rx*Ry*Rz)? Planes: always false.
bool inside(const Shape& s, vec3 pos, vec3 rot, vec3 p);
// Does the segment a->b cross plane `s`? One-sided planes only count a->b going to local -Y [I].
bool crosses(const Shape& s, vec3 pos, vec3 rot, vec3 a, vec3 b);

// ---- runtime ------------------------------------------------------------------------------------------
enum class Kind : uint8_t { Volume, Plane, Switch, Door, Scripted };
enum class CameraRequest { StartSpline, Cut, Blend, IsCurrent, SetPushData };
enum class EventKind : uint8_t { Enter, FirstIn, In, Out, Cross, Use, Activate, Start, Main, Checkpoint, CinematicEnd,
                                 PlayerMessage, // target = INSTANCE_Post message id sent to Lara
                                 Autosave,      // uisavemenu 5: the scripts request an autosave
                                 Wetness };     // larabase 67 / 68: target 1 = soak Lara, 0 = dry (game::Wetness)
const char* eventName(EventKind k);
struct Event {
    EventKind kind;
    int32_t source = 0; // intro unique id of the object the event happened to
    int32_t target = 0; // Activate: the receiving intro (= source for the others)
    uint64_t tick = 0;
};

struct Object {
    int32_t uid = 0;
    std::string unit, name; // unit base name, objectlist.txt name
    Kind kind = Kind::Volume;
    vec3 pos{0}, rot{0};    // world frame (intro + unit offset), Euler radians
    Shape shape;            // Volume/Plane
    // A trigger volume's camera commands (intro data +0x18 cameraBlock block, kind 0: +0x24 count, +0x28 0x18-byte commands
    // {u32 command, 20 bytes of arguments}, +0x2C priority; tru.exe 0x5F29A0 CameraManager::EnterTrigger -> 0x5E7BF0 CameraBlock_IsValid / 0x5E85B0 CameraManager_AddActiveTrigger copy it into
    // CameraManager +0x8C activeTriggers while Lara is inside, 0x601D30 LaraCamera_ApplyModeAndTriggers -> 0x6019D0 LaraCamera_ApplyCommandList applies it). Static intro data, not saved.
    // Kind 1 blocks (9 volumes) switch to the AnchoredCamera (0x5EE4A0 CameraManager_ApplyTriggerBlock) and are not kept; docs/re/CAMERA.md §9.
    struct CameraForce {     // 0x44-byte force record {u32 type, f32 k | 64-byte curve} (as the global sets')
        uint32_t type = 0;
        float k = 0;
        std::array<uint8_t, 64> curve{};
    };
    struct CameraCommand {
        uint32_t command = 0;
        float arg[5]{};
        std::vector<CameraForce> forces; // 0x17 / 0x18: arg[3] = count, arg[4] = the force records
        std::optional<cdc::Pointer> record; // 0x12: the unit's level camera record (unit data +0x20C cameraRecords) arg[0] points at
    };
    std::vector<CameraCommand> camera;
    bool cameraLate = false; // priority byte != 0: applied after the camera mode records (0x601D30 LaraCamera_ApplyModeAndTriggers)
    std::map<int16_t, std::vector<int32_t>> links; // vtIndex -> targets (legacy fallback when VM is unsupported)
    std::shared_ptr<vm::Instance> script;          // parsed intro type + mutable fields; null in synthetic tests
    std::shared_ptr<vm::Machine> machine;          // active handler; retained across SLEEP/WAIT ticks
    std::vector<std::shared_ptr<vm::Machine>> fibers; // earlier handlers still sleeping beside it (threads)
    bool mainPending = false;                      // start function 2 after the constructor finishes
    // Animation (Switch/Door): skeleton of the object's render model + the clips its states play.
    std::shared_ptr<const scene::Skeleton> skeleton;
    std::shared_ptr<const std::vector<anim::Clip>> clips; // [0] transition (pulling/opening), [1] held idle
    std::shared_ptr<const std::vector<std::string>> clipNames; // animation-list names of `clips` (clip effects)
    std::shared_ptr<const anim::Clip> rest; // switches: the "inactive_idle" clip, frame 0 is the resting pose (state 0)
    float resetAfter = -1; // switches: seconds in the used state before they return to idle; < 0 one-way
    vec3 half{100};         // Block: half size [I]
    // Runtime state (saved).
    int state = 0;          // Door: 0 closed, 1 opening, 2 open; Switch: 0 idle, 1 pulling, 2 used
    double t = 0;           // seconds into the current clip
    bool inside = false, firstIn = false;
    bool tracksLara = false; // triggervolumebase Add(Lara): her enter/exit also call prototypes 10/11 (vt 58/59)
    // Instances besides Lara a trigger tests (tru.exe 0x5CD520 TriggerVolume_TestInstancesInside): `added` by triggervolumebase Add (saved with the
    // constructor's setup), and every `mover` (ObjectBase oflags 0x100, listed at birth by 0x5BA810 INSTANCE_InitFromObject -> 0x5CF680 TRIGGER_AddMoverInstance). `holds`:
    // the instances inside this volume; `lastAt`: a mover's point at the previous tick (plane crossings). Saved.
    std::vector<int32_t> added;
    std::set<int32_t> holds;
    bool mover = false;
    std::optional<vec3> lastAt;
    vec3 offset{0};         // Block displacement; a loose rigid body's fall
    // A rigid-body grapple target ("_rb_grapple") a pull knocked loose (Runtime::grapplePulled): it falls under gravity onto what is
    // below (World::tickObjects; it weighs on pressure plates). [I] tru.exe's Havok body; saved.
    bool loose = false;
    uint16_t releasedAtoms = 0; // class 34: independently released child models, bit k for model k (model 0 uses loose)
    bool atomReleased(uint32_t k) const { return k < 16 && (releasedAtoms & (1u << k)); }
    glm::mat4 body{1};      // Door: model-space rigid transform set by src/physics (physics doors), identity = at rest
    // Uber objects: the skin palette of the section drawn as model 0 at its anim component's clip (World::uberSectionPose),
    // under `body`; empty = bind pose. Set by src/game each update, not saved (the section state is).
    std::vector<glm::mat4> animPose;
    bool hidden = false;    // instance.fn60 visibility; saved
    bool dead = false;      // instance.fn10 Kill: hidden, and its trigger no longer fires; saved
    bool hiddenAtIntro = false; // intro +0x72 bit 0x10 also suppresses physical contacts on introduction
    uint32_t hiddenGroups = 0; // instance.fn61, bit n-1 hides model draw group n (+0x23C)
    int32_t engagement = -1; // instance.fn59 engagement-property selector; saved
    bool interactionDisabled = false; // instance.fn16(false): multibody message 0x2F, undone by 0x31
    // Portables placed in a receptacle (intro data: the first 0x405 instance reference, {u16 1, u16 uid}): tru.exe's
    // message 0x23 hands it to 0x6A6DC0 Portable_PlaceInReceptacle, which posts 0x165 (insert) to the portable with that instance; 0 = none.
    int32_t placedIn = 0;
    // Spline mover (intro +0x68 splineMover; tru.exe 0x5BA280 INSTANCE_SetupSplineMover setup, 0x5CF260 SplineMover_Update per-frame update, `spline` natives 0x4AA8B0..):
    // the path moves the object (`body`), so its collision carries Lara like any moved dynamic.
    struct Spline {
        std::shared_ptr<const formats::MultiSpline> path;
        vec3 offset{0};          // unit streaming offset (world = path + MultiSpline::origin + offset)
        float t = 0;             // 30 Hz frames
        int dir = 1;             // +1 forward, -1 backward (0x5C7080 Spline_SetDirection)
        uint8_t mode = 0;        // 0 none, 1 once, 2 loop, 3 loop `count` times, 4 ping-pong (0x5C7100 Spline_SetPlayMode)
        bool playing = false;    // instance flag 0x2000000 (0x5C0950 Spline_Play / 0x5C0960 Spline_Stop)
        bool toKey = false;      // flag 1: play until `target`, then stop (0x5CC760 Spline_PlayToKey)
        bool clip = false;       // flag 2: play range [from, to] (0x4AA930 Spline_PlayMode)
        int16_t target = 0, from = 0, to = 0, count = 0;
        std::vector<std::array<int32_t, 3>> ranges; // fn 19: {from, to, id}; entering/leaving one calls vt 40 / 41
    };
    std::optional<Spline> spline;
    // Multibody joint of a scripted rigid body (pressure plates, script base 3938; hinge doors; l1_baldrs_tomb locks):
    // a plate's constructor calls `multibody` 1 and `joint` 17, then `limit` 3 per position range {lo, hi, id};
    // `multibody` 79 (0x4A9CF0 Multibody_AddJointRangeWatch -> 0x49A5C0 PhysJoint_AddRangeWatch) adds the same range watch. The watch check (0x4937A0 PhysMultibody_CheckRangeWatches, every update) calls
    // the object's vt 34(multibody, joint, id) when the joint position enters a range and vt 37 when it leaves one; a
    // watch starts "inside", so one added outside its range reports leaving on the first check [O]. World moves
    // `position` (Runtime::setJointPosition): plate units, hinge degrees.
    struct Joint {
        // 0x49A5C0 registers on one joint and one of its one-based limit axes. A planar joint has two
        // independent slides in game units and a turn in degrees. They can use the same range id.
        struct Range { float lo, hi; int32_t id; bool inside; uint32_t axis = 1, joint = 0; };
        bool prismatic = false;
        float position = 0; // saved
        float speed = 0;    // `multibody` 89 motor target (0x4AA250 Multibody_SetJointMotorSpeed -> joint +0x108 motorSpeed), units per 30 Hz frame [I]; saved
        std::vector<Range> ranges;
    };
    std::optional<Joint> joint;
    // Anim state graph (formats::AnimGraph, docs/formats/ANIMGRAPH.md) of a scripted object with a `modifiable` or
    // `animated` member: its anim component (Instance +0x294 animComponent_294) plays the state / transition clips; stimuli and the
    // modifiable natives drive it, vt 19 / 20 hear of transitions / states. Without a graph only `animated` 0/1 play.
    struct GraphSet {
        std::optional<formats::AnimGraph> graph;
        std::shared_ptr<const scene::Skeleton> skeleton;
        std::vector<anim::Clip> clips;  // by animation-list index
        std::vector<std::string> names; // animation-list names (clip effect lists), same index
        uint32_t laraClip = 0;          // the graph object's paired lara_engage animation
        struct SwimUse { uint32_t id; int startFrame; };
        std::map<uint16_t, SwimUse> swimUses; // indexed by the transition's key-3 pattern
    };
    struct Graph {
        std::shared_ptr<const GraphSet> set;
        int state = 0, initial = 0; // index into set->graph->states: the last entered one / the intro's
        int transition = -1;        // running transition (index), -1 none
        float frames = 0;           // 30 Hz frames in the state: the timer stimulus value (0x6B4390 AnimGraph_PostUpdateStimuli)
        int clip = -1;              // playing animation-list index, -1 = bind pose
        uint16_t turnField = 0;     // completed turns in the script's persistent position property
        int8_t turnClip = -1;       // timer transition whose root rotation advances that property
        double t = 0;               // seconds into it
        bool loop = false;
        // Remember the accepted request through the end of this tick. An instant
        // transition (eye wheel) may have already entered the next graph state.
        uint16_t usedSwimPattern = UINT16_MAX;
        // Anim component +0x18.. / +0x14 lastPostedTotal / +0x98 hitDamage (0x699D60 AnimGraph_AddStimulusTotal, 0x6B4390 AnimGraph_PostUpdateStimuli): per stimulus bit the total posted since the
        // state's entry, the last posted total (the windows, AnimGraphTransition::window), and the hits' damage of
        // this update (message 0x11C), posted as stimulus 0x800 on the next update. ponytail: not saved (no route
        // transition has a window; damage is posted within the tick).
        std::array<float, 32> sums{};
        float total = 0, damage = 0;
    };
    std::optional<Graph> graph; // saved: state, transition, frames, clip, t, loop
    // Switches: animation id of the Lara clip in the switch's DRM (obj_pull_lever, else obj_pushbutton /
    // hosted_push_button, else interact; game::AnimLibrary keeps them as "use:<id>"), 0 = none.
    uint32_t laraClip = 0;
    float useDistance = 0; // Switches: where Lara stands to use it, units in front of it (engagement record +0x44 [I]); 0 = unknown
    // (Switches too: the class-6 switches' default set, and uber objects named as switches, whose sections' records
    // World::pushUberHandle serves.)
    // The object carries "use" engagement records (kind 8; set by game::World): Lara's use reaches it only through the
    // record she engages (TickInput::engagedUse), not by reach. l1_seafloor's eye pieces 231-233 stand side by side and
    // their script switches each one's records off while another turns (instance 59, UseEngagementProperties).
    bool useRecords = false;
};

struct UnitRef {
    std::string name; // base name ("l3_main_bedroom")
    std::shared_ptr<const cdc::Drm> drm;
    vec3 offset{0};   // world = unit frame + offset
    bool resident = false; // registered for its cinematics only (game::World::registerCinematicUnits), not loaded
};

struct TickInput {
    vec3 pos{0};   // Lara's root, world frame
    bool interact = false;
    // The anim-graph object whose "use" engagement record (kind 8) Lara engages on this press (game::World::engaged,
    // tru.exe 0x719520 Lara_FindEngagementRecord): 0 none, -1 not resolved (Runtime alone: every graph object is used by reach).
    int32_t engagedUse = -1;
    // Lara's heading (game::PlayerState::yaw, forward = (cos, sin, 0)). Her model faces -Y, so tru.exe's instance rotation
    // z is yaw + pi/2 (Player::modelMatrix); `anchor` 3..5 on her read the rows of that rotation.
    float yaw = 0;
    std::optional<vec3> volumeOrigin = std::nullopt; // instance position before the player chart moves
    uint64_t heldActions = 0; // DTP 47 input actions, before a hosted clip or reveal consumes movement
};

class Runtime {
public:
    // objectlist.txt and object DRMs (animations). Without it units load no objects.
    void setBigfile(const cdc::BigfileSet* bigfile);
    const cdc::BigfileSet* bigfile() const { return bigfile_; }
    const vm::Instance* playerScript() const { return playerScript_.get(); }
    // A damaging collision primitive of `attacker` touched Lara (tru.exe 0x4923C0 Collision_ApplyHazardContactDamage -> 0x7990A0 ScriptInstance_CallOnHazardTouch): its script's instance
    // prototype 34 (vt 21) with (attacker, victim, 0, 0) [U: the two query-0xF7 values the engine passes last].
    void contactDamage(int32_t attacker);
    // A hit of one of Lara's weapons on instance `victim` (tru.exe 0x6C64D0 Weapon_HitscanHit, the weapon's hit: after the hit message
    // 0x11C to the struck instance, when shooter and struck instance both have a script): the script's instance
    // prototype 35 (vt 22, 0x799100 ScriptInstance_CallOnHit) with (attacker, victim, damage, damagetype = the hit's damage class, 0x4A4D90 DamageType_Set).
    // l7_yggdrasil_end's Natla 8403 counts her hits there. `takesHits`: the object's script overrides that slot.
    void weaponHit(int32_t victim, float damage, int damageClass);
    bool takesHits(int32_t uid) const;
    using MultibodyNative = std::function<bool(int32_t uid, uint32_t function, std::span<const vm::Value> args,
                                               uint32_t& result)>;
    void setMultibodyNative(MultibodyNative native) { multibody_ = std::move(native); }
    using MessageNative = std::function<bool(uint32_t channel, uint32_t id, std::string_view payload)>;
    void setMessageNative(MessageNative native) { message_ = std::move(native); }
    using UberNative = std::function<bool(int32_t uid, uint32_t function, uint32_t command, uint32_t commandIndex,
                                         std::span<const vm::Value> args, uint32_t& result)>;
    void setUberNative(UberNative native) { uber_ = std::move(native); }
    // An uber object event (formats::UberEvent index) for uid's script: its vt 54 override.
    void uberEvent(int32_t uid, uint32_t event);
    using TerrainNative = std::function<bool(int32_t uid, uint16_t streamUnitId, uint32_t modelIndex, uint32_t function,
                                             std::span<const vm::Value> args, uint32_t& result)>;
    void setTerrainNative(TerrainNative native) { terrain_ = std::move(native); }
    using LightNative = std::function<bool(int32_t uid, uint32_t lightId, uint32_t function,
                                           std::span<const vm::Value> args, uint32_t& result)>;
    void setLightNative(LightNative native) { light_ = std::move(native); }
    using HealthNative = std::function<bool(uint32_t function, std::span<const vm::Value> args, uint32_t& result)>;
    void setHealthNative(HealthNative native) { health_ = std::move(native); }
    // markup SetEnabled (0) / IsEnabled (1) on the markup with `id` of the calling object's unit (tru.exe 0x4A56B0 Markup_SetEnabled).
    using MarkupNative = std::function<bool(const std::string& unit, uint32_t id, uint32_t function,
                                            std::span<const vm::Value> args, uint32_t& result)>;
    void setMarkupNative(MarkupNative native) { markup_ = std::move(native); }
    // "sound" natives (tru.exe thunks 0x79C570..0x79C610): 1/3 Play3D(anchor), 2/4 Play, 5 Stop, 8 cue. plex = the member's
    // initial value (an inline SoundPlex node in the owner's unit DRM); anchor = intro uid for 3D plays, 0 for 2D.
    using SoundNative = std::function<bool(int32_t owner, uint32_t member, cdc::Pointer plex, uint32_t function, int32_t anchor)>;
    void setSoundNative(SoundNative native) { sound_ = std::move(native); }
    // Whether (owner, member)'s sound still plays. 1 / 2 return a SoundSequence (0x4AF230 ScriptSound_Play3DAndWait / 0x4AF290 ScriptSound_PlayAndWait, cdc::SoundSequence
    // IsActive 0x4ACC30: the handle's sound instance lives) and every retail call runs them as one (SSEQU), so the thread
    // waits for the sound: l5_valaskjalf types 16266-16269 change state after theirs, l4_traprooms 15087 plays 20 in a row.
    // The wait always lasts at least one tick (0x57E970 checks the latent from the next update on); unset (no sound
    // clock) it lasts exactly one, as a sound that never started does in the exe.
    using SoundBusy = std::function<bool(int32_t owner, uint32_t member)>;
    void setSoundBusy(SoundBusy busy) { soundBusy_ = std::move(busy); }
    // `reverb` 1 (0x4AA750 ScriptNative_Reverb): `at` = the member's initial value in `unit`'s DRM: the 13 SFX-reverb floats its pointer names
    // (AUDIO.md §9.15). Soundvolumes call it when Lara enters them.
    using ReverbNative = std::function<void(const std::string& unit, cdc::Pointer at)>;
    void setReverbNative(ReverbNative native) { reverb_ = std::move(native); }
    // `padshock` (NtPadshock, bind 0x7ACD10 NtPadshock_ScriptType::Bind) and `camerashake` (bind 0x7ABFC0 NtCameraShake_ScriptType::Bind) natives -> game/Feedback.hpp. `key`
    // identifies the member (owner uid << 32 | offset; a padshock remembers its last handle), `value` its current word
    // (camerashake: the shake's DTP id). Returns false for calls it does not model.
    using FeedbackNative = std::function<bool(bool shake, uint64_t key, const Member& m, uint32_t value, uint32_t function,
                                              std::span<const vm::Value> args, uint32_t& result)>;
    void setFeedbackNative(FeedbackNative native) { feedback_ = std::move(native); }
    // `weaponbase` 0 Fire(target instance) (bind 0x7B69F0 NsWeaponBase_ScriptType::BindFire, thunk 0x79E2E0 -> 0x7784F0 WeaponBase_FireAtTarget): the weapon instance `weapon` (an
    // intro of a weapon object: query 0x36 = its stats block) fires at where `target` is now (target 0 = Lara): message
    // 0x19B with the target's position and the stats' launch speed (+0x10 launchSpeed). False when the weapon cannot fire.
    using WeaponNative = std::function<bool(int32_t weapon, int32_t target)>;
    void setWeaponNative(WeaponNative native) { weapon_ = std::move(native); }
    // `music` natives (bind 0x7ACB40 NtMusic_ScriptType::BindNatives, thunks 0x79B990/0x79B9B0/0x79B9D0 -> 0x4AA420 MusicNative_Load/0x4AA450 NtMusic_Play/0x4AA490 NtMusic_Stop) on a value
    // {char* track, i32 slot}: 1 Load(fade-out s) (0x5942F0 Music_RequestLoad: loads the track, the slot's playing one fades out first),
    // 2 Play(fade-out s, fade-in s) (0x594320 Music_RequestPlay), 3 Stop(fade-out s) (0x594320 with a null name). Slot = music player
    // 0xCC5260 g_MusicPlayerSlots + slot * 0x528 (8 slots; AUDIO.md §9.9). Queued in call order; the music player takes them each tick.
    struct MusicRequest {
        int32_t owner = 0;
        uint32_t function = 0;
        std::string track;  // empty for 3
        int32_t slot = -1;  // -1: the value is not known (a local whose initial value is not decoded)
        float fadeOut = 0;  // args[0], seconds
        float fadeIn = 0;   // 2: args[1], seconds
    };
    std::vector<MusicRequest> takeMusicRequests() { return std::exchange(musicRequests_, {}); }
    // What the scripts set up for the sound that a load does not ask for again: ours resumes objects without running
    // their constructors and keeps Lara's trigger-volume membership, so the music requests and the `reverb` of the
    // volume she stands in do not come again, where tru.exe rebuilds the level on a load and its scripts ask anew [I]
    // (its save's music name, +0x278 musicName, is only ever the empty name 0x5DF760 GAMELOOP_LevelChange sets: 0x5B21D0 Music_SetLevelMusic is its one writer [O]).
    // Saved ("audio"); ou-game applies it after a load. Per music slot, the track the requests leave there (fades
    // aside, audio::MusicPlayer): Load = loaded, Play = playing, Stop = none; a stop with an unknown slot (-1) clears
    // every slot, other requests with an unknown slot go to slot 0 [I].
    struct AudioState {
        struct Slot {
            std::string track; // empty: none
            bool playing = false;
            bool operator==(const Slot&) const = default;
        };
        std::array<Slot, 8> slots{};
        std::string reverbUnit; // the last `reverb` 1 (empty: none): its settings in this unit's DRM at reverbAt
        cdc::Pointer reverbAt{};
        void apply(const MusicRequest& r);
    };
    const AudioState& audioState() const { return audio_; }
    // Leaving play (tru.exe 0x593D10 SOUND_StopAllWorldSounds on a level change, a load, quitting): queued music requests are dropped and the
    // audio state forgotten.
    // The category volumes go back to 1 (0x593D10 -> 0x5895F0 Sound_ResetCategoryVolumes).
    void stopAudio();
    // Movies the scripts played (unlockablemovie 3: Movies\<name>.bik, then the frontend), oldest first. The endgame
    // (l7_monastery 8138's end) plays "credits": the game's ending.
    std::vector<std::string> takeMovies() { return std::exchange(movies_, {}); }
    // A checkpoint and an autosave can be posted in the very dispatch that queues the credits. The game
    // consumes them immediately so they commit before leaving gameplay. Keep events() intact for inspection.
    using SaveRequest = std::function<void(EventKind, int32_t /* source */, uint16_t /* destination stream unit, if set */)>;
    void setSaveRequest(SaveRequest hook) { saveRequest_ = std::move(hook); }
    // enemybase / generatorbase natives and health 1/2 on a non-player script, on the intro `uid` (World -> ai::Enemies).
    using EnemyNative = std::function<bool(int32_t uid, std::string_view type, uint32_t function,
                                           std::span<const vm::Value> args, uint32_t& result)>;
    void setEnemyNative(EnemyNative native) { enemy_ = std::move(native); }
    // watervolumebase natives (bind 0x7B6930 NsWaterVolumeBase_ScriptType::BindNatives) on the volume `water` (intro uid): `args` with instance arguments resolved
    // to intro uids; `type` "watervolumebase" (World::bindWater).
    using WaterNative = std::function<bool(int32_t water, std::string_view type, uint32_t function,
                                           std::span<const int32_t> args, uint32_t& result)>;
    void setWaterNative(WaterNative native) { water_ = std::move(native); }
    // Player sensors (NtPlayerSensorInst, tru.exe 0x77A120 / update 0x77A020 NtPlayerSensor_UpdateAll / test 0x7799F0 NtPlayerSensorInst_TestPlayerInside): a `playersensor` member
    // {u32 0, u8 onEnter, u8 onExit, u8 oneShot, u8 enabled, float radius} fires its owner's vt 14 (sensor, inside) when
    // Lara's root comes within / leaves the radius of the anchor it was attached to (function 2). The anchor's world
    // position: `uid`'s origin, or its HInfo marker `marker` (>= 0; a uberobjectbase 2 ModelMarkerAnchor).
    using AnchorAt = std::function<std::optional<vec3>(int32_t uid, int32_t marker)>;
    void setAnchorAt(AnchorAt f) { anchorAt_ = std::move(f); }
    // 0x7759F0 ScriptNative_autosplinecamera starts spline index in unit. The script value
    // (0x775760 ScriptCameraSpline_SetUnit) identifies it to cameraSplineDone.
    // gamebase 43 (0x776700 Camera_IsCurrentType) queries the active camera, including a transition.
    using CameraNative = std::function<bool(CameraRequest, const std::string& unit, uint32_t index, uint32_t value)>;
    void setCameraNative(CameraNative native) { camera_ = std::move(native); }
    // Time scale requests (gamebase 1 / 2 / 23 / 24; docs/formats/SCRIPTS.md "Time scale"): `world` = the scale Lara's
    // update divides back out (0xE7F1A0 g_WorldTimeScale: 1 sets it, 0x4A3DC0 Script_SetWorldTimeScale; 23 ramps it, 0x776030 Script_RampWorldTimeScale), else every update's (0xE7F1D4 g_GlobalTimeScale: 2
    // sets, 0x4A3DD0 Script_SetGlobalTimeScale; 24 ramps, 0x776090 Script_RampGlobalTimeScale). seconds < 0: set at once, the ramp in progress untouched.
    using TimeNative = std::function<void(bool world, float target, float seconds)>;
    void setTimeNative(TimeNative native) { time_ = std::move(native); }
    // The world's time scale for this tick (global x world scale, World::tickTimeScales): clocks, fiber waits and
    // object clips advance by the scaled tick [I: tru.exe's clock update 0x4A3960 takes the caller's dt; the
    // adrenaline trackers' 0.15 s fail clocks last ~10 s at their 0.0148 scale only on scaled time].
    void setTimeScale(float scale) { dt_ = scale / 60.0; }
    double tickSeconds() const { return dt_; }
    // The spline camera finished (0x5E2CA0 AutoSplineCamera_NotifyDone -> 0x77A3D0 NsDispatcherList_NotifyCameraSplineDone): every dispatcher (NsDispatcherBase, bind 0x7B3E60 NsDispatcherBase_ScriptType::Bind) runs
    // its prototype-7 slot with the cameraspline value.
    void cameraSplineDone(uint32_t value);
    // larabase 56 SetControlEnabledForReveal (0x777FC0 LaraBase_SetControlEnabledForReveal: input flag 0x8AB4E6 g_PlayerControlEnabled zeroes the move axes).
    bool playerControl() const { return playerControl_; }
    // gamebase 30 SetAllMonsterControlEnabled(bool) (0x7761B0 -> 0x60F5B0 GAME_SetFlag4000AndUiElement: false sets gameTracker flag 0x4000 of 0xE7F0B4, which
    // puts every enemy in its puppet behaviour, 0x61B680 EnemyBehavior_Puppet::CanRun / 0x650F90 EnemyState_Puppet::GetPriority): the cinematic base turns it off
    // at a stream's start and on at its end (CINEMATICS.md "Game loop during a stream"). World holds the enemies while it is off [I: puppets stand still].
    bool monsterControl() const { return monsterControl_; }
    // A script instance's member (its field; 0 when unset), by intro uid and member offset. The cutscene skip (World) reads and writes the cinematic
    // base's flags with these, as its own bytecode does.
    uint32_t memberBits(int32_t uid, uint32_t offset) const;
    void setMemberBits(int32_t uid, uint32_t offset, uint32_t bits);
    // The clock natives Stop, SetAlarm(seconds), Start on the clock member at `offset` of `uid` (3523 function 6 re-arms the skip clock so).
    void restartClock(int32_t uid, uint32_t offset, float alarmSeconds);
    const auto& clocks() const { return clocks_; }
    const auto& sensors() const { return sensors_; }
    // globaleffect FadeOut (`out`) / FadeIn over `frames` 30 fps frames, as the natives (frames < 2: at once).
    void screenWipe(bool out, int32_t frames);
    // gamebase natives 4-7 = the global music variables (0x4A3E00 Script_GetMusicVariable/10/30/50 -> 0x583D40 Music_GetVariable/30, array 0xCCB560 g_MusicVariables).
    std::array<uint8_t, 256>& gameValues() { return gameValues_; }
    // Help-on-demand condition ("hint_NN") a unit script last stored: unit vt 28 copies its string argument into a
    // string member (l3_main_bedroom type 12059 +168) [V-data bytecode]. Empty when none.
    std::string helpCondition() const;
    // Tutorial popups (training text) the scripts showed since the last call, in order: unit hint handlers run
    // uipopupmgr 8 (Hide) and then uilocalstrproperty 1 (Get: the member's locals.bin id) and uipopupmgr 0 Show(text,
    // condition, seconds) (0x7A3F30 UIPopupMgr_Show_Thunk -> 0x4CDEE0 UIPopupMgr_Show_4CDEE0 -> 0x4CCDB0 UIPopupMgr_Show, 10 s from the scripts) [V-data bytecode, V-exe thunks].
    // text 0 = Hide.
    struct Popup {
        int text = 0;
        float seconds = 0;
    };
    std::vector<Popup> takePopups() { return std::exchange(popups_, {}); }
    // Script instance uid of `unit`'s NsUnit script (unitref.Get), 0 = none.
    int32_t unitScriptUid(const std::string& unit) const;
    // Stable names for self-test calls and events, independent of the order units were loaded.
    std::string scriptLabel(int32_t uid) const;
    const std::set<std::string>& overlayUnits() const { return overlayUnits_; }
    uint64_t overlayVersion() const { return overlayVersion_; }
    // Keeps objects of units still present, adds new units, drops missing ones. Throws cdc::FormatError.
    void setUnits(const std::vector<UnitRef>& units);
    // Instances that left their birth unit. tru.exe keeps an instance's unit in instance +0xE0: 0x5B3A20 INSTANCE_SetUnitRecursive sets it, and
    // the unit of every instance attached to it (the child list +0x218 childList / +0x21C childListNext), and attaching (0x5B4DE0 INSTANCE_AttachToParent: a portable
    // in Lara's hands or stowed on her, messages 0x17B / 0x1A9) gives the child its parent's unit. So what Lara
    // carries changes unit with her and is not removed with the unit it was born in; put down or inserted elsewhere it
    // lives (and is saved) with that unit. Ours: `travel` re-homes object `uid` into the loaded unit `unit`; from then
    // on it leaves and returns with that unit (re-created from its birth unit's intro, whose DRM is read again when
    // that unit is not loaded), and its birth unit no longer introduces it. Saved ("away").
    struct Away {
        std::string birth, unit; // the intro's unit; the unit it lives in now
        vec3 at{0};              // where it lay in `unit`'s frame when that unit streamed out
    };
    void travel(int32_t uid, const std::string& unit);
    // What Lara carries (in her hands or stowed) and the unit she is in: they travel there now when it is loaded, and
    // at the next setUnits when the unit they are in leaves while hers stays or arrives.
    void setCarried(std::vector<int32_t> uids, const std::string& unit);
    const std::map<int32_t, Away>& away() const { return away_; }
    // The instances of object `object` whose intros are in unit `birth` (not loaded), made to live in the loaded unit
    // `unit`: what a level load finds there of a chapter's travelling instance (the motorcycle; World::bikeEntry).
    // Returns their uids; none when `birth` is loaded or they are known already.
    std::vector<int32_t> summon(const std::string& object, const std::string& birth, const std::string& unit);
    void setHidden(int32_t uid, bool hidden); // the instance's draw flag (instance 12 / 60; a stowed portable, message 0x1A9)
    void addObject(Object o, bool start = true); // setUnits and tests; applies pending restored state
    // Physics keeps the first spawn under its generator UID for older saves. Each child still
    // needs an independent script instance, including that first one.
    static constexpr int32_t kGeneratedEnemy = 0x10000000;
    static bool generatedEnemy(int32_t uid) { return uid > 0 && (uid & 0x30000000) == kGeneratedEnemy; }
    void introduceEnemy(int32_t uid, const cdc::Drm& drm, std::string_view unit, const std::string& name, vec3 pos, float yaw);
    void generatorBirth(int32_t generator, int32_t child);
    void instanceDeath(int32_t uid);
    void removeGenerated(int32_t uid); // instance prototype 29 on removal, distinct from prototype 44 on death
    void endCinematic(int32_t uid);
    // A release handler can sleep before requesting the next chapter (Croft Manor).
    std::optional<std::string> takeLevelRequest() { return std::exchange(levelRequest_, std::nullopt); }
    // Engine post. Unlike synchronous script Send, delivers OnMessage at the next tick, after a load's units
    // and scripts exist. An engine post has no sending script member.
    void sendMessage(uint32_t channel, uint32_t id, std::string payload = {});
    // A PDA open is delivered while the world is paused. Its subscribers publish the named sonar
    // markers for the resident units, including any portable she picked up and then left behind.
    struct PdaMarker { vec3 position{0}, color{0}; };
    void openPda();
    const std::map<std::string, PdaMarker>& pdaMarkers() const { return pdaMarkers_; }
    // A cinematic_object's stream event: its vt 45 override runs with the cinematicevent id (members hold 0, 1, 2, 5-8,
    // 10-24; World sends 0 when the stream starts and 1 when it ends [I]).
    void cinematicEvent(int32_t uid, uint32_t id);
    // Bikes larabase 52 mounted Lara on (0x777DD0 LaraBase_MountBike posts INSTANCE message 0x85 to the bike and to her), oldest first.
    std::vector<int32_t> takeMounts() { return std::exchange(mounts_, {}); }
    // larabase 21 / 22 (thunks 0x79A110 / 0x79A130 -> 0x777B10 LaraBase_RequestUpperBodyAnim / 0x777B70 LaraBase_RequestUpperBodyAnimAlt): an `animation` value {u16 object 8, u16 1,
    // u32 pattern} names one of Lara's animation patterns (lara.drm Object +0x60; `anim::animPatterns`); {kind 1, pattern}
    // goes into her upper-body chart's +0x488 pattern (chart object *(player globals 0xFADB58 +0xF14 upperBodyChart_F14)) and INSTANCE_Post(Lara,
    // 0x1DA | 0x1DB, 0). The fire volumes (6515 fn 7) post 22 when her side to the fire or her moving changed, 21 while it
    // holds: fire_walk_front / _left / _right (patterns 1501 / 1500 / 1499) moving, fire_standing_front / _left / _right
    // (1493 / 1494 / 1495) standing. This tick's posts, oldest first; World::tickFlinch plays them (the chart's S90 on
    // anim section 1, docs/GAMEPLAY.md "Script flinch overlay").
    struct PlayerAnimPost { uint32_t message = 0; uint32_t pattern = 0; };
    const std::vector<PlayerAnimPost>& playerAnimPosts() const { return playerAnimPosts_; }
    // `instance` 26 on an instance other than Lara: {receiver uid, target object uid, its marker id or -1}, oldest first.
    // The World places what it simulates itself (a parked motorcycle, World::placeBike).
    std::vector<std::array<int32_t, 3>> takePlacements() { return std::exchange(placements_, {}); }
    // Lara pulled grapple target `uid` (an uber grapple target, script type 3565's subclasses). They override slots
    // 55..60 with handlers that send their uberobjectcommand members (levers 59/60, shiva arms 55/56, uber walls and
    // the naga statue 56/57, the snake head 57) [O]; which slot the exe calls on a pull is [I]: the first overridden
    // void one that does more than return runs, as its own thread. False if none ran to completion.
    bool grapplePulled(int32_t uid);
    // State 1 of the lever post polls larabase 26 after vt 46. The room
    // sends vt 59 on exit with field +12 set and vt 60 on entry (16029).
    // Calling the first non-empty handler directly bypasses both checks.
    bool pollsRope(int32_t uid) const;
    // Class 50 posts stimulus messages to its own graph on changes of holder (0x6B5890).
    void portableEvent(int32_t uid, uint32_t mask);
    // Lara inserts the portable she carries into a receptacle (her chart action 0x4D posts INSTANCE message 0x165 to the
    // portable, 0x716F30 Player_HandleAnimEvent): the portable's anim graph takes the insert stimulus (0x6B5890 Portable_MessageHandler: message 0x33, mask 0x20,
    // any), then it posts 0x165 to the receptacle (0x6C2530 AnimGraphObject_MessageHandler), which calls its script's instance prototype 67 (vt 49,
    // 0x799900 ScriptObject_CallProto67_Engage) with (the segment of Lara's engagement record, 5) and posts 0x20 to its own graph. l5_valaskjalf_entryb
    // pole-hole lever 7189: transition 1 -> state 0, vt 19(1) "It's the insert reaction", vt 20(0) watches its slider;
    // l4_traprooms seal 5701's vt 49 tells the four keys apart by segment (11 dark .. 14 crusher). `segment` -1: no
    // engagement (a portable placed in its receptacle at load). True when the receptacle's graph started a transition.
    bool insertPortable(int32_t portable, int32_t receptacle, int32_t segment = -1);
    // Removal (Lara's chart action 0x50 posts INSTANCE message 0x186 to her engaged portable, 0x6B5890 Portable_MessageHandler): the portable
    // posts 0x186 to its receptacle (0x6C2530 AnimGraphObject_MessageHandler: vt 49(segment, 5), graph stimulus 0x40), takes the removal stimulus 0x40
    // itself and is carried (as the pick-up 0x17B: 0x6A6A20 Portable_PickUp, 0x69AA50 Instance_SetCarried(1)).
    bool removePortable(int32_t portable, int32_t receptacle, int32_t segment = -1);
    // Lara's push / pull grip on an object (her PushPull state's entry 0x73F4D0 PushPull_StateEnter -> 0x701310 Instance_PushPullGrab, exit -> 0x701350 Instance_PushPullRelease): after
    // INSTANCE message 0x158 / 0x14F (the uber section's triggers 20 / 21, World) the object's script runs instance
    // prototype 67 = vt 49 / 68 = vt 50 (0x799900 ScriptObject_CallProto67_Engage / 0x799950 ScriptObject_CallProto68_Disengage) with (the engagement record's segment, its kind). The Thor
    // mechanisms' base type 9744 sets her pull strength there (larabase 35) and resets it to 1.
    void engage(int32_t uid, int32_t segment, int32_t kind, bool on);
    // Lara's pull strength (player +0x1240 pullStrength, 1 at birth; larabase 35 = 0x79A270 -> 0x6EE920 Lara_SetPullStrength): scales the speed and the
    // impulse of her push / pull (0x74AC00 PushPull_StateUpdate, 0x73F390 PushPull_ApplyProxyImpulse; World::pushUberHandle).
    float pullStrength() const { return pullStrength_; }
    // larabase 19 / 20: the "gauntlet charged" flag (tru.exe global byte 0xECFC88 g_GauntletCharged, shader constant 6 of the gear; saved).
    bool gauntletCharged() const { return gauntletCharged_; }
    enum class PlayerAction { FillAdrenaline, ResetFallOrigin };
    std::function<void(PlayerAction)> onPlayerAction;
    uint32_t playerVariationMask() const { return playerVariationMask_; }
    // Receptacles: objects whose anim graph takes the insert stimulus 0x20; null otherwise.
    std::shared_ptr<const Object::GraphSet> receptacleGraph(const std::string& name);
    const std::string* objectName(uint16_t id) const { const auto n = objectNames_.find(id); return n == objectNames_.end() ? nullptr : &n->second; }
    // `uid`'s anim graph has a transition on `mask` out of its current state and none is running.
    bool graphAccepts(int32_t uid, uint32_t mask) const;
    void tick(const TickInput& in);
    // Runs `uid`'s override of vtable slot `vt` (with scalar `args`) at the start of the next tick, as an engine callback
    // would: the gate tests call handlers no data path of ours reaches yet.
    void call(int32_t uid, int16_t vt, std::vector<uint32_t> args = {}) { calls_.push_back({uid, vt, std::move(args)}); }
    // Research (ProgressionReal.GateSweep): every script-to-script virtual call as (thread source uid, callee uid, vt).
    std::function<void(int32_t source, int32_t target, int16_t vt)> onCall;
    // A cinematic may run many script ticks before its caller can sample events().
    std::function<void(const Event&)> onEvent;
    // The player's stream unit (stream unit id, Portal::toStreamId) for the unit scripts (gamebase callbacks): on a level
    // load (tru.exe 0x5D2310 STREAM_OnLevelUnitLoaded -> 0x4B0150 UnitScripts_NotifyLevelLoadUnit) vt 13(unit); moving into a new stream unit (STREAM_MoveIntoNewStreamUnit
    // 0x5C1BF0 STREAM_MoveIntoNewStreamUnit -> 0x4B01E0 UnitScripts_NotifyMoveIntoUnit) vt 11(unit) and vt 12(previous). Unit scripts created later get the current state (0x4B0050 UnitScripts_SendCurrentUnitToNew).
    void setPlayerUnit(uint32_t unit, std::optional<uint32_t> previous);
    // A script placed Lara on an object's transform (instance 26), once: {object uid, HInfo marker id of that object or
    // -1 = the object's own transform}.
    std::optional<std::pair<int32_t, int32_t>> takeTeleport() { return std::exchange(teleport_, std::nullopt); }
    // Lara was moved, not walked (teleport, cinematic end position): no plane crossings across the jump [I] (else
    // 260_ship_intro's warp onto the deck crosses kill plane 7650).
    void playerJumped() { hasLast_ = false; }
    void playerSpawned() { playerJumped(); spawnFrame_ = playerVariationMask_ = 0; }

    const std::vector<Object>& objects() const { return objects_; }
    const Object* find(int32_t uid) const;
    // Resident-only units can receive cinematics, but their objects do not test the player.
    bool playerTriggerActive(const Object& o) const { return !o.dead && !residentOnly_.contains(o.unit); }
    const std::vector<Event>& events() const { return events_; } // last tick, dispatch order
    uint64_t visibilityVersion() const { return visibilityVersion_; }
    // Dormant intros (formats::dormant) of the loaded units exist only once introduced: instanceref Birth (fn 3, tru.exe
    // 0x4AC0D0: an intro of a loaded unit, not alive and not dead, -> 0x5BD080 INSTANCE_IntroduceIntro) queues one; the end of the tick creates
    // its object (its constructor runs then) and bumps visibilityVersion. Born ones stay born (saved) and are created with
    // their unit like the others. born: introduced (a dormant intro without it does not exist: its mesh is not drawn).
    void birth(int32_t uid);
    bool born(int32_t uid) const { return std::ranges::find(born_, uid) != born_.end(); }
    bool unintroduced(int32_t uid) const { return dormant_.contains(uid) && !born(uid); }
    std::function<void(int32_t uid)> onBirth; // a birth, before its object exists (World: the enemy spawns for its constructor)
    std::function<void(const Object&)> onReset; // retire the old physical instance before the intro runs again
    // Lara's hidden draw groups (Instance +0x23C hiddenGroupMask, tru.exe 0x5B3DD0 INSTANCE_HideUnhideDrawGroup): bit n-1 hides model primgroups of group n
    // (SubMesh::drawGroup). Changes bump visibilityVersion. Default: the Thor gear groups of lara.drm type 205
    // (+40/+44/+48 = 10, 11 gauntlets, 12 belt) hidden; instance native 61 from scripts shows/hides them.
    // Whole-actor visibility during a reveal is independent of which gear Lara wears.
    bool playerHidden() const { return playerHidden_; }
    uint32_t playerHiddenGroups() const { return playerHiddenGroups_; }
    // Lara's weapon slots a cinematic hid: bit n = slot n (0..14), larabase 16 (0x779480 Lara_SetWeaponSlotVisible) sets / clears it as tru.exe sets /
    // clears flag 0x800 on the slot's two models (0x6E7B90 Player_GetHandleSlotInstance). Cleared at a cinematic's end; not saved (only cutscenes read it).
    uint32_t playerHiddenSlots() const { return playerHiddenSlots_; }
    const std::set<std::string>& playerObjects() const { return playerObjects_; } // carried gear (g_belt, ...)
    void setPlayerObjects(std::set<std::string> objects) { playerObjects_ = std::move(objects); } // chapter starts
    // The experience-adjustment settings the scripts read and set (`uiexperienceadjustmentmenu`, tru.exe game state
    // +0x3EF94..+0x3EFB1): the PLAYER TAILORING preset last picked and its five levels 0..2 (enemy health, ammunition,
    // Lara's health, saving grabs, the fifth), training text and the +0x3EFB0 experienceSet toggle. World keeps them current
    // (setTailoring / setHints); a script's change is handed back once by takeExperience().
    struct Experience {
        int preset = 1;
        std::array<int, 5> levels{1, 1, 1, 1, 1};
        bool trainingText = true, metaIcons = true;
        bool operator==(const Experience&) const = default;
    };
    const Experience& experience() const { return experience_; }
    void setExperience(const Experience& e) { experience_ = e; }
    std::optional<Experience> takeExperience() { return std::exchange(experienceSet_, false) ? std::optional(experience_) : std::nullopt; }
    uint32_t unitEffect() const { return unitEffect_; }
    bool grappleOff(int32_t uid) const { return grappleOff_.contains(uid); } // `unit` 13 dropped its markers (saved)
    // instance 23 with a `uberobjectbase` 2 anchor: object `uid` rides HInfo marker `second` of object `first` (saved);
    // nullopt when it is not anchored. l1_kraken_room's chain links 61 / 62 hang on platform 27's markers 21 / 20.
    const std::map<int32_t, std::pair<int32_t, int32_t>>& anchors() const { return anchors_; }
    std::optional<std::pair<int32_t, int32_t>> anchor(int32_t uid) const {
        const auto it = anchors_.find(uid);
        return it == anchors_.end() ? std::nullopt : std::optional(it->second);
    }
    // Script weather (globaleffect 8 / 11 / 12, docs/formats/EFFECTS.md "Weather"): snow / rain % and lightning
    // interval seconds (tru.exe's defaults 20 / 30 s, 0x53AB30 Weather_SetRain's init).
    struct Weather {
        int32_t snow = 0, rain = 0, lightningMin = 20, lightningMax = 30;
        int32_t rainRamp = 0;
        bool suppressRainSoak = false;
        float rainSoak() const;
    };
    const Weather& weather() const { return weather_; }
    // A level load (World::enterUnit): tru.exe's loads reset the effects system (0x5DDED0 GAMELOOP_ResetAndLoadLevel / 0x5DE480 GAMELOOP_LevelLoadWait / 0x5D5680 MAIN_State7_ResetEffectsAndReload ->
    // 0x53CAF0 FX_ResetEffectsSystem -> 0x539A60 Weather_Reset: rain, snow 0, lightning 600 / 900 frames), and the new level's scripts set their own.
    void resetWeather() { weather_ = {}; }
    // globaleffect FadeOut/FadeIn screen wipe: 0 = clear, 1 = black; moves |target - start| / frames per 30 fps frame (0x52E8B0 GAMELOOP_SetScreenWipe).
    float screenFade() const { return fade_; }
    // Moves the wipe by `seconds` of game time: every tick, and every frame of a cutscene (the game loop keeps running under it).
    void stepFade(double seconds) {
        const float d = fadeStep_ * float(seconds * 30);
        fade_ = fade_ < fadeTarget_ ? std::min(fadeTarget_, fade_ + d) : std::max(fadeTarget_, fade_ - d);
    }
    // `soundgroup` natives (script type 98, 0x7AD070 NtSoundGroup_ScriptType::RegisterNatives) on a value holding a globalsoundinfo sound category:
    // 1 FadeVolumeTo(target, seconds) (0x4AA7B0 -> 0x587770), 3 FadeVolumeBy(delta, seconds) (0x587800: target = volume + delta). One fade per
    // category (record +0x70), a new one replaces it; 0x589880 SoundCategories_UpdateFades moves the volume linearly in game seconds and lands on
    // the target. 2 / 4 fade the record's second value (+0x04) [U: not applied]. The cinematic base type 3523 ducks music 10, world sfx 14
    // and 64 with them around every stream (CINEMATICS.md "Transitions"). Not saved [I: a duck lasts a cutscene plus 2 s].
    struct SoundCategoryFade { float volume = 1, target = 1, secondsLeft = 0; };
    const std::map<uint32_t, SoundCategoryFade>& soundCategories() const { return soundCategories_; }
    // Moves the category fades by `seconds` of game time (every tick; the caller's clock while a cutscene's tick runs).
    void stepSoundCategories(double seconds);
    // Called with every category's volume (missing = 1) when they change, and the seconds the change spans (0: at once).
    using SoundCategoryHook = std::function<void(const std::map<uint32_t, float>& volumes, float rampSeconds)>;
    void setSoundCategoryHook(SoundCategoryHook hook) { soundCategoryHook_ = std::move(hook); }
    // uigamedata 17's flag (byte 0xFAE8DB g_FadeToWhiteFlag): a level change while it is set keeps the world sounds and the music
    // (0x5DF760 GAMELOOP_LevelChange / 0x5DF8C0 GAMELOOP_RequestLevelChangeByName skip 0x593D10 SOUND_StopAllWorldSounds); generalbank object 6 vt 2 clears it in the next level.
    bool fadeToWhite() const { return uiFlag_; }
    void clearFadeToWhite() { uiFlag_ = false; }
    // gamebase 27 SetColourRamp(slot, r, g, b, seconds) (0x797D90 -> 0x776130 GameBase_SetColourRamp -> 0x773290 ColourRamp_SetTarget): the slot's target colour
    // (0xFAE6F0 g_ColourRampTarget + 16 slot, alpha 1) and seconds (0xFAE680[slot]); 0x773BF0 ColourRamp_Update moves the current colour (0xFAE6A0 g_ColourRampCurrent + 16 slot)
    // toward the target over the remaining seconds each update; 0x7731B0 ColourRamp_ResetToWhite resets them to white. tru.exe uploads slots 0 / 1
    // to g_pcRenderDevice vtable +0x84 ids 8 / 9 [U: which render constants]: no renderer reads these yet (gap; the
    // first call logs it once). Not saved [I: the yacht scripts set them on entering].
    static constexpr size_t kColourRampSlots = 5; // [I] 0xFAE6A0..0xFAE6F0 holds five current colours
    struct ColourRamp { glm::vec4 current{1}, target{1}; float seconds = 0; };
    const std::array<ColourRamp, kColourRampSlots>& colourRamps() const { return colourRamps_; }
    // Stream unit ids (a portal's unit id; unitref values, the stream tracker's key) of loaded units, from the World:
    // instance 27 GetUnit. 0 = unknown.
    using StreamUnitId = std::function<uint32_t(const std::string& unit)>;
    void setStreamUnitId(StreamUnitId f) { streamUnitId_ = std::move(f); }
    // instanceref 10 SetFloatProperty: the float block of the dynamic property store (0x4B1700 PropertyStore_FindOrCreateFloatSlot, *0xA13F18 g_ScriptDynamicPropertyStore) by
    // (referenced intro uid, property symbol); instanceref 13 / 16 read it. Saved.
    const std::map<std::pair<int32_t, uint32_t>, uint32_t>& floatProperties() const { return floatProperties_; }
    int32_t used() const { return used_; }      // last tick: the switch Lara used (uid), 0 = none
    uint64_t ticks() const { return tick_; }
    // Handler failures since construction: (intro uid, Machine::failure reason) -> count. The survey reads these.
    const std::map<std::pair<int32_t, std::string>, size_t>& failures() const { return failures_; }
    // Model-space bone palette of a posed object (animated Switch/Door; a displaced Block or a moved physics door
    // gets one matrix for every vertex). nullopt = bind pose.
    std::optional<std::vector<glm::mat4>> pose(const Object& o) const;
    // World points where Lara can use an anim-graph object: its bones' bind positions (the buttress mounts' end bone
    // sits 8041 units out from their intro on Yggdrasil's trunk). Empty without a skeleton.
    static std::vector<glm::vec3> usePoints(const Object& o);
    // Hit message 0x11C on an anim-graph object (0x6B4440 AnimGraph_HandleMessage): a mask 0x800 transition listing the damage class starts
    // (0x6A52E0 AnimGraph_PickHitTransition); the damage is also posted as stimulus 0x800 on the object's next update (0x6B4390 AnimGraph_PostUpdateStimuli). False = no graph.
    bool graphHit(int32_t uid, uint32_t damageClass, float damage);
    // WaterVolume_Process (0x6C1276) writes the linked instance's world Z, preserving its X/Y.
    const Object* setSurfaceZ(int32_t uid, float z) {
        auto* o = findMut(uid);
        if (!o || o->dead) return nullptr;
        o->offset.z = z - o->pos.z;
        return o;
    }
    void setBody(int32_t uid, const glm::mat4& model); // physics door transform (Object::body); unknown uids ignored
    void setAnimPose(int32_t uid, std::vector<glm::mat4> palette); // Object::animPose; unknown uids ignored
    // Moves a joint object's prismatic position; each range newly entered runs vt 34 with its id, in range order.
    void setJointPosition(int32_t uid, float position, uint32_t axis = 1, uint32_t joint = 0);
    // Volume and plane outlines, world frame, ABGR colour (render::DebugLine).
    std::vector<std::pair<std::pair<vec3, vec3>, uint32_t>> debugLines() const;

    // State keyed by intro unique id (decimal string): loaded objects plus objects of units streamed out or
    // not loaded yet (kept and applied when their unit loads). restore drops state not in `j`.
    nlohmann::json serialize() const;
    void restore(const nlohmann::json& j);

private:
    void addUnit(const UnitRef& u);
    // One intro's object (none for intros without a behaviour or script); `start`: run its constructor now (a birth).
    void introduce(const UnitRef& u, const std::shared_ptr<vm::Program>& program, const formats::Intro& in, bool start);
    void introduceBorn(bool start); // the born intros of the loaded units without an object yet, in birth order
    struct Dormant {
        UnitRef unit;
        std::shared_ptr<vm::Program> program;
        formats::Intro intro;
        std::shared_ptr<vm::Instance> pending; // VM instance visible to Get before the object is attached
    };
    std::map<int32_t, Dormant> dormant_; // dormant intros of the loaded units, born or not
    // Dormant intros introduced (any unit), in birth order; saved as "born". Their objects follow every unit's own
    // (setUnits / restore create them last, in this order), as when they were born during play.
    std::vector<int32_t> born_;
    std::map<int32_t, Away> away_;
    // A load's saved object order ("order"): the objects restore and the next setUnits make are put back in it (units'
    // own first, then born, then away is the load's order, not always the running world's); dropped at the next tick.
    std::vector<int32_t> savedOrder_;
    void applySavedOrder();
    std::map<std::string, UnitRef> unitRefs_; // the loaded units as setUnits last had them (offsets, DRMs)
    bool materializing_ = false;
    std::pair<std::string, std::shared_ptr<const cdc::Drm>> awayDrm_; // the last birth unit read for an away instance
    std::shared_ptr<const cdc::Drm> birthDrm(const std::string& unit); // the loaded unit's, else read (null: missing)
    std::vector<int32_t> withLara_; // setCarried (not saved: the World gives it every tick)
    std::string carriedUnit_;
    void rehome(Object& o, const std::string& unit);
    bool materialize(int32_t uid, const Away& a); // an away instance's object, when the unit it lives in is loaded
    std::vector<int32_t> births_; // birth(): created at the end of the tick
    void restoreRuntime(const nlohmann::json& r); // restore(): the "runtime" block (threads, unit scripts, clocks); throws
    // A load's running scripts wait here for their objects / unit scripts, which a load creates later (setUnits):
    // those come back as saved, without running their constructors again (resume, auxiliaryInstance, addUnit).
    std::map<std::pair<std::string, uint32_t>, nlohmann::json> savedAux_; // (unit, type) -> [uid, fields, strings, properties]
    std::map<int32_t, nlohmann::json> savedMachines_;                    // object uid -> [machine, fibers, mainPending]
    std::set<int32_t> savedLive_;                                        // objects that existed when saved
    std::vector<std::pair<int32_t, nlohmann::json>> savedThreads_;       // (source uid, machine)
    bool resume(Object& o);   // o was live in the save: its saved threads, true (no birth); false = a new object
    void attachSavedThreads();
    void fire(EventKind k, Object& o, bool announce = true);
    void resetIntro(Object& o);
    Object* findMut(int32_t uid);
    void recordFailure(int32_t uid, const std::string& name, const vm::Machine& m);
    void endOtherThreads(int32_t uid, const vm::Machine* keep);
    template<class F> bool execute(int32_t uid, const std::shared_ptr<vm::Machine>& machine, F work);
    void startThread(vm::Instance& self, const Function& f, std::span<const vm::Value> args = {});
    void adopt();
    std::shared_ptr<vm::Instance> instance(int32_t uid) const; // object, Lara or unit/global script by uid
    std::shared_ptr<vm::Machine> makeMachine(int32_t source);
    std::shared_ptr<vm::Instance> auxiliaryInstance(const std::shared_ptr<vm::Program>& program, uint32_t typeId);
    void tickSpline(Object& o);   // 0x5CF260 SplineMover_Update: advance, clip / key / loop handling, range callbacks
    // Anim state graph (Object::Graph): 0x6A5660 AnimGraph_EnterState enter a state, 0x6A5C50 AnimGraph_StartTransition / 0x6B3DD0 AnimGraph_StartTransition_6B3DD0 start a transition, a stimulus
    // (mask, value; value < 0 = any, 0x6B3BD0 AnimGraph_PickAnyTransition) starts one of the state's matching transitions (AnimGraph::pick*).
    // graphPost adds an engine stimulus to the totals (0x699D60 AnimGraph_AddStimulusTotal) first. graphUse: Lara's use (0x6B4090 AnimGraph_PickUseTransition).
    void graphEnter(int32_t uid, int state);
    void graphBegin(int32_t uid, int transition);
    bool graphStimulus(int32_t uid, uint32_t mask, float value);
    bool graphPost(int32_t uid, uint32_t mask, float amount, float value);
    bool graphUse(int32_t uid, float value);
    struct SwitchUse {
        int32_t state = -1;      // the graph state id the switch holds after the use (-1: it keeps none)
        int32_t transition = -1; // the use transition's id (vt 19's argument)
        bool stayed = false;     // that transition led back into the state it left: a failed try
    };
    SwitchUse switchUsed(Object& o);
    uint32_t graphSeed_ = 0; // tru.exe 0xA038E0 g_AnimGraphRandomSeed (0x48CA30 AnimGraph_RandomRange), drawn among several eligible transitions; saved
    struct ScriptRandom {
        std::array<uint32_t, 55> values{};
        uint32_t source = 0, target = 0; // one-based as in the executable, zero until the first draw
        uint32_t next();
    } scriptRandom_;
    void tickGraph(int32_t uid);
    // `graphOnly`: also an object without a skeleton (its graph, no clips; cached apart).
    std::shared_ptr<const Object::GraphSet> graphSet(const std::string& name, bool graphOnly = false);
    std::map<std::string, std::shared_ptr<const Object::GraphSet>> graphSets_; // object name -> graph + clips
    uint32_t objectFlags(const std::string& name); // ObjectBase oflags of an object DRM, read once per name
    std::map<std::string, uint32_t> objectFlags_;
    void tickTrackedInstances(); // Object::added / mover instances against the volumes and planes
    bool splineNative(Object& o, uint32_t function, std::span<const vm::Value> args, uint32_t& result);
    std::vector<std::pair<int32_t, std::shared_ptr<vm::Machine>>> threads_; // states entered from another object's call

    const cdc::BigfileSet* bigfile_ = nullptr;
    std::shared_ptr<vm::Instance> playerScript_;
    MultibodyNative multibody_;
    MessageNative message_;
    UberNative uber_;
    TerrainNative terrain_;
    LightNative light_;
    HealthNative health_;
    MarkupNative markup_;
    SoundNative sound_;
    SoundBusy soundBusy_;
    // `sound` 1 / 2 sequences waiting: (owner, member) -> the tick of their last retry (a thread a STATE ended does not
    // retry, so a later call starts afresh).
    std::map<std::pair<int32_t, uint32_t>, uint64_t> soundWaits_;
    ReverbNative reverb_;
    std::map<uint32_t, SoundCategoryFade> soundCategories_;
    SoundCategoryHook soundCategoryHook_;
    void soundCategoriesChanged(float rampSeconds);
    FeedbackNative feedback_;
    WeaponNative weapon_;
    std::vector<MusicRequest> musicRequests_;
    AudioState audio_;
    std::vector<std::string> movies_;
    SaveRequest saveRequest_;
    CameraNative camera_;
    TimeNative time_;
    double dt_ = 1.0 / 60.0;
    std::vector<std::string> cameraUnits_; // unit names by cameraspline value high word
    bool playerControl_ = true;
    bool monsterControl_ = true; // gamebase 30; saved only when off
    bool playerHidden_ = false;
    bool uiFlag_ = false; // uigamedata 17 / 18 (0x77BB70 UIGameData_SetFadeWhiteFlag / 0x77BB90 UIGameData_GetFadeWhiteFlag: byte 0xFAE8DB g_FadeToWhiteFlag, level changes fade to white when set)
    uint32_t cameraSplineValue(const vm::Value& v); // (unit ordinal << 16) | spline index; 0xFFFFFFFF = unknown
    // Runs `uid`'s override of the prototype `prototype` of native base `base` (an engine callback) with `args`.
    void callback(int32_t uid, const char* base, size_t prototype, std::span<const vm::Value> args);
    // Runs `uid`'s override of vtable slot `vt` with `args` as a new thread beside its running ones.
    void run(int32_t uid, int16_t vt, std::span<const vm::Value> args);
    struct QueuedCall { int32_t uid; int16_t vt; std::vector<uint32_t> args; };
    std::vector<QueuedCall> calls_; // call(): run at the next tick
    // Sticky Set (0x7B6200 bool / 0x7B7B50 int) notifies the sticky's owner (0x4AF6D0 StickyStore_NotifyOwner / 0x4AF740 Sticky_NotifyOwnerInt): its corebase
    // vt 5 float / 6 bool / 7 int with (the sticky, the value); the owner is not notified again from its own handler.
    struct StickyChange { int32_t uid; uint32_t offset; int16_t vt; uint32_t value; };
    std::vector<StickyChange> stickyChanges_; // delivered after the running machine step (adopt)
    std::set<std::pair<int32_t, uint32_t>> stickyNotifying_;
    bool flushingStickies_ = false;
    uint8_t dispatchDepth_ = 0;
    uint32_t dispatchSteps_ = 0; // shared by all listeners reached during one synchronous execution
    std::vector<std::pair<int32_t, uint32_t>> soundCues_; // (owner, member); its handler can replace the running state
    struct Message {
        uint32_t channel, id;
        std::string payload;
        int32_t sender;
        std::optional<uint32_t> member = {}; // absent for engine posts and saves predating member identity
    };
    void deliverMessage(Message msg);
    std::map<std::string, PdaMarker> pdaMarkers_;
    std::vector<Message> messages_;
    std::set<std::string> payloads_; // delivered payload texts (handler arguments point at them)
    std::vector<int32_t> mounts_;
    int32_t lastBike_ = 0; // pending mount / script-only vehicle state; the world owns the live rider
    std::vector<PlayerAnimPost> playerAnimPosts_; // playerAnimPosts (cleared each tick)
    vec3 playerPos_{0};   // this tick's TickInput (anchor natives on Lara); not saved: every tick sets it
    uint64_t heldActions_ = 0;
    float playerYaw_ = 0;
    EnemyNative enemy_;
    WaterNative water_;
    std::array<uint8_t, 256> gameValues_{};
    // One GameGlobals owner across the unit DRMs. The VM instances still own their program-local object references.
    std::map<uint32_t, uint32_t> globalStickies_; // member offset -> value
    std::map<std::pair<int32_t, uint16_t>, bool> boolProperties_; // intro UID and symbol, even while the owner is streamed out
    void bindBoolProperties(vm::Instance& owner);
    std::vector<Popup> popups_; // takePopups
    std::map<uint16_t, std::string> objectNames_;
    struct AnimSet { std::shared_ptr<const scene::Skeleton> skeleton; std::shared_ptr<const std::vector<anim::Clip>> clips;
                    std::shared_ptr<const std::vector<std::string>> names; std::shared_ptr<const anim::Clip> rest; float resetAfter = -1; uint32_t laraClip = 0;
                    float useDistance = 0; };
    std::map<std::string, std::shared_ptr<AnimSet>> animSets_; // object name -> skeleton + clips
    std::vector<Object> objects_;
    std::map<std::pair<const vm::Program*, uint32_t>, std::shared_ptr<vm::Instance>> auxiliary_; // unit/global scripts
    int32_t nextAuxiliaryUid_ = -1;
    std::map<std::string, std::pair<const vm::Program*, uint32_t>> unitScripts_; // unit -> its NsUnit script instance key
    std::set<std::string> units_; // units addUnit created (with or without objects): setUnits adds each once
    // Resident units (UnitRef::resident) whose unit script waits for the unit itself to load before its startup runs
    // (saved as "deferredUnits").
    std::set<std::string> deferredUnits_;
    // Units present only as residents (setUnits): tru.exe has not loaded them, so their volumes, planes, switches and
    // blocks do not see the player (their cinematic objects are still found by uid).
    std::set<std::string> residentOnly_;
    std::set<std::string> overlayUnits_; // stream unit +5, hides the terrain, not its collision
    uint64_t overlayVersion_ = 0;
    void startUnitScript(const std::string& unit);
    void discardUnitProxies(const vm::Program& program, uint32_t ownType);
    nlohmann::json stash_ = nlohmann::json::object(); // state of objects not currently loaded
    std::vector<Event> events_;
    void recordEvent(Event event);
    std::optional<std::pair<uint32_t, std::optional<uint32_t>>> playerUnit_; // setPlayerUnit
    void notifyPlayerUnit(int32_t uid);
    std::optional<std::pair<int32_t, int32_t>> teleport_;
    std::optional<std::string> levelRequest_;
    std::vector<std::array<int32_t, 3>> placements_; // takePlacements
    uint64_t visibilityVersion_ = 0;
    uint32_t playerHiddenGroups_ = 0, playerGearGroups_ = 0; // current / default (setBigfile) hidden draw groups
    uint32_t playerHiddenSlots_ = 0; // playerHiddenSlots
    uint32_t playerVariationMask_ = 0; // +0xEFC, one-based animation variation selectors (0x6F0890)
    Experience experience_;
    bool experienceSet_ = false; // a script set one this tick
    std::set<std::string> playerObjects_; // Thor gear objects Lara carries (larabase 37/38/42)
    bool gauntletCharged_ = false;        // larabase 19 (saved with the player)
    float pullStrength_ = 1;              // larabase 35 (not saved: a load lets go of the grip)
    uint32_t unitEffect_ = 0;
    std::set<int32_t> grappleOff_; // unit 13 / 12: grapple targets taken from / given back to Lara; saved
    std::map<int32_t, std::pair<int32_t, int32_t>> anchors_; // anchor(): object -> {object, marker id}; saved
    Weather weather_;
    uint64_t tick_ = 0;
    std::map<std::pair<int32_t, std::string>, size_t> failures_;
    int fallbackDepth_ = 0;
    struct Clock { int state = 0; float elapsed = 0, alarm = 0; bool fired = false; }; // state 0 stopped, 1 paused, 2 running
    std::map<uint64_t, Clock> clocks_; // (uid << 32) | member offset
    struct Sensor { int32_t anchor = 0, marker = -1; bool enabled = true, inside = false; }; // attached sensors only
    std::map<uint64_t, Sensor> sensors_; // (uid << 32) | member offset; saved
    AnchorAt anchorAt_;
    std::array<ColourRamp, kColourRampSlots> colourRamps_{};
    bool colourRampLogged_ = false;
    StreamUnitId streamUnitId_;
    std::map<std::pair<int32_t, uint32_t>, uint32_t> floatProperties_; // floatProperties(); saved
    void tickSensors(vec3 lara);
    float fade_ = 0, fadeTarget_ = 0, fadeStep_ = 0;
    vec3 lastPos_{0};
    bool hasLast_ = false, interactHeld_ = false;
    uint8_t spawnFrame_ = 3; // level-local frames 0..2 only, independent of the persistent script clock
    int32_t used_ = 0;
};

} // namespace ou::script
