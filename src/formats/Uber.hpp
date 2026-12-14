// UberObjectComposite_TR8 data stored in the object section's physical-class record (+0xC8): per section a state
// machine (states, transitions), the command table and the event table (docs/formats/SCRIPTS.md "Uber objects").
#pragma once

#include "cdc/Cdc.hpp"

#include <optional>
#include <vector>

namespace ou::formats {

struct UberTarget {
    int32_t section = 0;
    uint32_t type = 0, payload = 0; // tru.exe 0x4D7680 UberSection_ExecuteCommandTarget: 1 set state, 2 / 3 / 4 trigger a transition
};
struct UberCommand {
    uint32_t id = 0;
    std::vector<UberTarget> targets;
};
// Condition list entry (0x4D1360 UberObject_ConditionListHolds): kind 1 = section `section` is in state `value`, 2 = the section is missing.
struct UberCondition {
    int32_t section = 0;
    uint32_t kind = 0, value = 0;
};
struct UberTransition {
    uint32_t from = 0, to = 0;
    uint32_t trigger = 0, param = 0; // +0x18 / +0x1C: 1 seconds in state (float), 2 command, 3 always, 9 conditions,
                                     // 14 / 15 joint value entered / left a range (param = watch mode, 0x4D5A50 UberSection_OnJointRangeWatch),
                                     // 17 a hit of more than `param` (float) damage, 19 a hit of damage class `param`
                                     // (0x6D4690 UberObjectSection_TR8_OnHitMessage), 18 health <= `param` (float) + 0.001 (0x6D49D0 UberObjectSection_TR8::CheckTransitionTrigger); 6 / 7 / 8 contact
                                     // impulses (0x4D5560 UberSection_OnImpulseMessage, not simulated); 20 / 21 Lara engages / lets go of a record
                                     // of kind `param` (messages 0x158 / 0x14F: 0x6D4790 UberObjectSection_TriggerEngage / 0x6D4810 UberSection_TriggerRelease) and a portable
                                     // inserted into / removed from the section (0x165 / 0x186 -> 0x6D4890 UberObjectSection_TriggerInsertRemove: 20 or 21
                                     // with param 5, else 22 / 23 any)
    std::vector<UberCondition> conditions; // trigger 9
    int32_t joint = -1, range = -1;        // trigger 14 / 15: +0x20 joint, +0x24 range record (indices below)
    int32_t anim = -1;                     // +0x2A animation reference index, -1 none (0x4D4A00 UberSection_StartTransition)
    uint16_t animKind = 0;                 // +0x28 its kind (0x444BA0 AnimComponent_PlayAnimRequest on the section instance's anim component):
                                           // 0 animation-list index, 1 anim-graph state, 2 anim graph
    uint32_t probability = 100, flags = 0; // +0x2C, +0x34 (1 play anim, 2 wait for its end, 0x10 random)
};
// State entry action (0x10 bytes {type, 3 words}; 0x4D86A0 UberSection_ExecuteStateAction): 2 / 3 play an animation (value), 9 create / 10 remove
// a physics joint, 12 set its limit, 13 its motor (param), 0x14 / 0x15 add / remove a range watch on it (value = mode:
// 0 position, 1 velocity; param = range, 0x4D7380 UberObject_SetRangeWatch), 0x16 / 0x17 engage / disengage a link joint.
// Pointer operands are indices into UberObjectData::joints / params. Action 8: value is the dereferenced hidden draw group mask.
// 0x1D (UberObjectSection_TR8 0x6D5EC0 UberSection_ExecuteTR8Action) sets the section's engagement set (+0xD4 engagementSet, answered to query 0x53) to word +4:
// `engagement` = that set's offset in the object section, -1 none (an empty pointer clears it).
struct UberAction {
    uint32_t type = 0, value = 0;
    int32_t joint = -1, param = -1;
    int32_t engagement = -1;
    int32_t birth = -1; // 0x13: index into UberObjectData::births
};
// Physics joint record (action 9, 0x4D8000 Uber_CreateJoint). Type 0 hinge (angle, degrees), 2 prismatic (units), 8 fixed, 11 link of
// two joints, 5 / 7 multi-axis (0x4D1040 UberJoint_TypeToEngineType -> engine 1 / 3 / 0xB / 0xD / 8 / 10). Bodies are section indices (each
// section's instance, 0x4D3DA0 UberObject_CreateSectionInstances), -1 the world. Frame: object model `model`'s marker `marker`; the joint axis is its Z.
struct UberJoint {
    uint8_t type = 0;
    int32_t bodyA = -1, bodyB = -1;
    uint8_t model = 0, marker = 0;  // +0xC / +0xD
    float lo = 0, hi = 0;           // +0x2C / +0x30, used when flags bit 0 (0x4D4690 UberJoint_ApplyRecordSettings)
    float speed = 0, force = 0;     // +0x34 / +0x38 motor: speed per second, impulse bound (<= 0 none), flags bit 1 (0x4D1F00 UberJoint_ApplyRecordPrismaticMotor)
    uint8_t flags = 0;              // +0x3C
    int32_t link1 = -1, link2 = -1; // type 11: +4 / +8 joints; joint2 = ratio * joint1 (0x4D7ED0 UberObject_CreateLinkJoint, 0x4E17B0 LinkJoint_Init)
    float ratio = 0;                // +0xC (degrees per unit when joint1 is prismatic and joint2 a hinge)
    // +0x10 sound SoundPlex* and +0x24 soundWhere where it plays (0 the pivot on body A, 1 on body B, 2 between them; 0x4F1E10 JointSound_GetPosition): 0x4D8000 Uber_CreateJoint
    // registers it with the joint-sound manager (0x4F2B00, docs/formats/AUDIO.md §9.16). Every record has one; most are
    // a TimeIn (silent).
    std::optional<cdc::Pointer> sound;
    uint8_t soundAt = 0;
    // Type 7 (engine 10, 0x4E0F40 PhysJoint3Axis_Construct: body B keeps its rotation and translates along the three axes of body A's frame, the
    // world's X / Y / Z without one; 0x4D24C0 UberJoint3_ApplyLimits / 0x4D2550 UberJoint3_ApplyMotors / 0x4D1860 UberJoint3_ApplyFriction): +0x2C three limits {lo, hi}, +0x44 motors3 three motors
    // {speed per second, impulse bound (<= 0 none)}, +0x5C flags3 bits 0-2 limit on, 3-5 motor on; +0x18 friction per axis
    // (joint +0x120..), +0x1C unknown1C [U] (at most 1, 0x4E1E60 PhysJoint_SetClampedParam150), +0x28 unknown28 bits 0 / 1 [U] (joint +0x174 flags bits 0 / 0x1000).
    float lo3[3] = {}, hi3[3] = {}, speed3[3] = {}, force3[3] = {};
    uint8_t flags3 = 0;
    float friction = 0, unknown1C = 0;
    uint8_t unknown28 = 0;
};
// Limit / motor / range record {u8 kind, a, b, u8 flag} (kinds 0 / 2 = hinge / prismatic, 0x4D11E0 UberJointParam_GetRange / 0x4D4510 UberJoint_ApplyLimit /
// 0x4D2B00 UberJoint_ApplyPrismaticMotor): limit lo, hi, enabled; motor speed per second, impulse bound, enabled; range lo, hi (lo <= v < hi).
// Kind 7 (the three-axis joint): a range is {axis 0..2 at +4, lo +8, hi +0xC} (0x4D11E0 UberJointParam_GetRange; the watch reads that axis,
// 0x48F1D0 PhysJoint_GetDofPosition / 0x48F3B0 PhysJoint_GetAxisVelocity); a limit is three {lo, hi} at +4 and bits 0-2 at +0x1C (0x4D2960 UberJoint3_ApplyLimit); a motor three {speed per
// second, bound} at +4 and bits 0-2 at +0x1C (0x4D2E60 UberJoint3_ApplyMotor). `v` / `bits` hold +4..+0x1B / +0x1C for the reader that knows
// which of the three it is (the action or transition using it).
struct UberParam {
    uint8_t kind = 0;
    float a = 0, b = 0;
    bool flag = false;
    int32_t axis = 0;  // kind 7 range: +4
    float v[6] = {};   // kind 7: +4..+0x1B; kind 5: two angular limits +4..+0x13
    uint8_t bits = 0;  // kind 7: +0x1C; kind 5: +0x14
};
struct UberSection {
    uint32_t defaultState = 0, model = 0;
    std::vector<std::vector<uint32_t>> stateOut; // per state: indices into transitions it can leave by
    std::vector<std::vector<UberAction>> stateActions; // per state: its entry actions
    std::vector<UberTransition> transitions;
    // +0x3C health and +0x52 flags bit 0 "takes damage" (UberObjectSection_TR8 ctor 0x6D60B0: +0xDC = record +0x3C; 0x6D4690 UberObjectSection_TR8_OnHitMessage
    // ignores hits without the bit). Urns (*_pt_weightbreak*, ma_ei_breakable_*) 30, sh_ei_exploading_barrel 50.
    float health = 0;
    bool takesDamage = false;
    // +0x40 engagementSet the engagement set the section starts with (offset in the object section, -1 none; 0x6D60B0 UberObjectSection_TR8::UberObjectSection_TR8 -> +0xD4 engagementSet, query
    // 0x53 0x6D59C0 UberObjectSection_Query: where Lara engages it, physics::loadEngagementSet) and +0x4C portableMarker -> byte: the model 0 marker a portable
    // inserted into the section attaches at (query 0x173), -1 none.
    int32_t engagement = -1;
    int32_t attachMarker = -1;
};
// Event (0x4D3EC0 UberObject_FireEvent): fires when section `section` does `kind` (1 enters state, 2 leaves state, 3 starts transition,
// 4 finishes transition) with `value` (state / transition index) and every condition list holds.
struct UberEvent {
    int32_t section = 0;
    uint32_t kind = 0, value = 0;
    bool once = false;
    std::vector<std::vector<UberCondition>> conditions;
};
// Birth record of state action 0x13 (0x4D3B50 UberAction_BirthObject): the object born (INSTANCE_BirthObjectNoParent) at the section
// instance's HInfo marker `marker` (0x4705B0 Model_FindHInfoMarkerById_4705B0; model byte or marker -1, or no such marker: at the instance's own
// transform), then sent message 0x1E8 with its parent. Users (survey of all object DRMs,
// `ObjectsReal.OnlyRewardUrnsGiveBirthToPickups`): the treasure urns `*_pt_weightbreak_reward` (state 2 "Broken": object
// 103 tp_rw_artifact_spawned at marker 0, 79.01 over the base); props leaving debris or effects (the ship's ms_uo_* ->
// *_spawned, sh_ei_exploading_barrel's two explosion objects, the tentacle gears' squibs) and
// revisit_motorcycle_spawner: none of these is born in ours.
struct UberBirth {
    uint16_t object = 0; // +0 objectlist id
    int8_t model = -1;   // +2
    int32_t marker = -1; // +4
};
struct UberObjectData {
    uint16_t objectClass = 0;
    std::vector<UberSection> sections;
    std::vector<UberCommand> commands;
    std::vector<UberEvent> events;
    std::vector<std::vector<UberCondition>> queries; // +0x28 / +0x2C queryList: `uberobjectquery` index -> condition list (0x4AB6A0 UberObject_Query)
    std::vector<UberJoint> joints;
    std::vector<UberParam> params;
    std::vector<UberBirth> births; // action 0x13 records (UberAction::param indexes them)
};

// nullopt for non-uber objects. Throws cdc::FormatError on malformed uber data.
std::optional<UberObjectData> loadUberObject(const cdc::Drm& drm);

} // namespace ou::formats
