// World: collision + Lara + follow camera on a fixed tick; Lara's clip set; level spawn.
#include "game/Game.hpp"
#include "game/Chart.hpp"
#include "game/ObjData.hpp"

#include "cdc/Cdc.hpp"
#include "formats/Formats.hpp"
#include "script/Vm.hpp"

#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <stdexcept>

namespace ou::game {

namespace {
constexpr float kPi = 3.14159265f;
float lerpAngle(float a, float b, float t) {
    float d = std::fmod(b - a + kPi, 2 * kPi);
    if (d < 0) d += 2 * kPi;
    return a + (d - kPi) * t;
}
// A 64-byte curve at x in [0, 1] (tru.exe 0x5E4530 Curve64_Evaluate: bytes interpolated, rounded, / 255).
float curve64(const uint8_t* c, float x) {
    const float v = std::clamp(x, 0.0f, 1.0f) * 63.0f;
    const int k = int(v), k1 = std::min(63, k + 1);
    return std::round(float(c[k1] - c[k]) * (v - float(k)) + float(c[k])) / 255.0f;
}

// Camera force sets (generalbank GlobalInfo +0x164 camYawForceSets -> DTP 0x1C yaw, +0x168 camPitchForceSets -> DTP 0x1D pitch: {count, 0x14-byte
// entries {angle deg, speed deg/s, dir type, force count, forces*}}, forces 0x44 bytes {type, k | 64-byte curve};
// loaded by 0x6088B0 CameraForceSet_Load) [O]. Target angle = angle + 90 deg in the pivot frame (yaw: 90 = behind her; pitch: from
// straight up, so the look pitch = angle). Strength = product of the forces (0x607B90 CameraForceSet_GetStrength -> 0x5F2180 CameraForce_EvalStrength): 1 = |her move
// . the camera's x axis| x k, 2 = |her move| x k, 3 = curve(angle off behind her / 180 deg), 4 = curve(|move stick|),
// 5 = k x dt, 7 = her mean move over 10 ticks x k; each capped at 1 (3 / 4 through the curve).
struct CamForce {
    uint8_t type;
    float k;
    const uint8_t* curve;
};
struct CamForceSet {
    int id;
    float angle, speed;
    uint8_t dir, count; // dir: 0 fixed, 1 by her sideways move, 2 by her vertical move, 3 by her move along her markup
    CamForce force[2];
};
constexpr uint8_t kSideCurve[64] = {0,   0,   0,   0,   0,   0,   0,   3,   9,   14,  20,  27,  34,  41,  48,  55,
                                    62,  69,  76,  83,  89,  95,  101, 108, 115, 122, 128, 134, 140, 145, 148, 151,
                                    152, 151, 149, 144, 139, 132, 125, 117, 109, 101, 94,  88,  82,  75,  68,  61,
                                    54,  47,  40,  33,  26,  20,  14,  8,   3,   0,   0,   0,   0,   0,   0,   0}; // yaw set 11
constexpr uint8_t kStickCurve[64] = {0,   1,   2,   3,   3,   4,   5,   5,   6,   7,   8,   9,   10,  11,  13,  14,
                                     16,  19,  21,  23,  26,  28,  31,  34,  37,  40,  43,  47,  50,  54,  58,  62,
                                     66,  70,  74,  79,  83,  88,  93,  98,  103, 108, 113, 119, 124, 130, 136, 142,
                                     148, 154, 161, 168, 175, 182, 189, 196, 204, 211, 218, 226, 233, 241, 248, 255}; // yaw 4, pitch 16
constexpr CamForceSet kYawSets[] = {
    {1, 0, 20, 0, 1, {{2, 0.1f, nullptr}}},                                   // pillars
    {4, 0, 15, 0, 1, {{4, 0, kStickCurve}}},                                  // poles
    {5, 0, 70, 0, 1, {{5, 200, nullptr}}},                                    // perches
    {6, 0, 0, 0, 0, {}},                                                      // balance beams (speed 0)
    {9, 0, 225, 0, 1, {{4, 0, kStickCurve}}},                                 // on the rope (mode 7; Wine 2026-12, tmp-GrappleJolt13/gd2.py)
    {11, 0, 180, 0, 2, {{3, 0, kSideCurve}, {1, 0.02f, nullptr}}},            // default (settings +0xE4)
    {15, -60, 10, 3, 1, {{7, 20, nullptr}}},                                  // free climbing, hanging
};
// Global data (*0xE7EE50 g_GlobalInfo) +0x168 pitch sets (Wine 2026-11-19, w2/CamRest8/gd.py): 0 / 6 / 26 are the ids trigger command 1
// names (l4_pool 5515, l5_valaskjalf 6756 / 6757 / 6760).
constexpr CamForceSet kPitchSets[] = {
    {0, 0, 90, 0, 1, {{2, 0.1f, nullptr}}},
    {4, -7.5f, 5, 0, 1, {{2, 1, nullptr}}},     // on foot
    {6, 0, 0, 0, 0, {}},
    {11, 0, 150, 0, 1, {{4, 0, kStickCurve}}},  // on the rope (mode 7)
    {16, 45, 5, 2, 1, {{4, 0, kStickCurve}}},   // ladders, pillars
    {17, -10, 70, 0, 1, {{5, 1, nullptr}}},     // perches
    {26, -15, 200, 0, 0, {}},
};
const CamForceSet* camForceSet(const CamForceSet* sets, size_t n, int id) {
    for (size_t i = 0; i < n; ++i)
        if (sets[i].id == id) return &sets[i];
    return nullptr; // none: no forces, speed 0 (0x608D20 CamForceSet_SwitchSets)
}
// Camera angle overrides by id (trigger commands 3 / 4: global data +0x170 camYawOverrides yaw / +0x174 camPitchOverrides pitch, 12-byte records {angle deg,
// speed deg/s, hold s}; Wine 2026-11-19, gd.py): the ids the volumes use (yaw 7: l4_pool 5523, l4_temple 4981; pitch 9:
// l3_main_bedroom 4468, l3_stairhall 4703, l3_chamberrockhall 4603; pitch 1: l4_traprooms 5805..5808).
struct CamOverride {
    uint32_t id;
    float v[3];
};
constexpr CamOverride kYawOverrides[] = {{7, {0, 1500, 0}}};
constexpr CamOverride kPitchOverrides[] = {{1, {-35, 80, 0}}, {9, {-5, 1500, 0}}};
const float* camOverride(const CamOverride* list, size_t n, uint32_t id) {
    for (size_t i = 0; i < n; ++i)
        if (list[i].id == id) return list[i].v;
    return nullptr; // 0x5FE7D0 CameraData_GetYawOverride / 0x5F9910 CameraData_GetPitchOverride: out of range = none (switches the override off)
}
// What the forces read this tick (0x5F2180 CameraForce_EvalStrength's inputs).
struct ForceInputs {
    vec3 move;      // her move this tick, units per frame (0x5E7EF0 Camera_PlayerSelfMotion)
    float meanMove; // the mean of her last 10 (0x5E9D70 MoveHistory_GetMean)
    float stick;    // |move stick| (0x5E9830 Input_GetMoveStickLength)
    vec3 camX;      // the camera's x axis (BaseCamera +0x10 matrix row 0, 0x5E7850 Camera_GetMatrix): its right (Wine: row 2 = the look)
    float dt;
};
float camForceStrength(const CamForceSet* s, float offBehind, const ForceInputs& in) {
    float p = 1;
    for (int i = 0; s && i < s->count; ++i) {
        const CamForce& f = s->force[i];
        switch (f.type) {
        case 1: p *= std::min(1.0f, std::abs(glm::dot(in.move, in.camX)) * f.k); break;
        case 2: p *= std::min(1.0f, glm::length(in.move) * f.k); break;
        case 3: p *= curve64(f.curve, std::abs(offBehind) / kPi); break;
        case 4: p *= curve64(f.curve, std::min(1.0f, in.stick)); break;
        case 5: p *= std::min(1.0f, f.k * in.dt); break;
        case 6: p *= std::min(1.0f, std::abs(in.move.z) * f.k); break;
        case 7: p *= std::min(1.0f, in.meanMove * f.k); break;
        default: p = 0; break;
        }
    }
    return p;
}
} // namespace

// Crossfade length (+0x19 blendFrames) and start frame (+0x1A startFrame), in 30 Hz frames, of the lara.drm anim request (object
// DTP +0x60 animPatterns table, 0x24-byte records) that plays each clip; several requests per clip, the locomotion one
// is picked (docs/formats/ANIMATION.md "Transitions"). Unlisted clips: blend 3 (the table's most common
// value), start 0.
ClipBlend clipBlend(std::string_view from, std::string_view to) {
    // S1251 graph 175: all six shelf pull-ups have blend/start 4/4 (first sample at 0).
    if (to.starts_with("Wall_Hug_Ledge_")) return {4.0f / 30.0f, 0};
    struct Row { std::string_view name; int blend, start; };
    static constexpr Row kRows[] = {
        {"combat_runback", 8, 3}, {"grapple_rappel_ledge_runoff_back", 3, 1}, // S731 / S336, patterns 548 / 766
        {"grapple_rappel_idle", 3, 1}, {"grapple_rappel_ledge_stepon", 6, 1},
        {"grapple_rappel_up_left_45", 4, 4}, {"grapple_rappel_down_left_45", 5, 1},
        {"grapple_rappel_free_wall_land_prepareL", 5, 3}, {"grapple_rappel_shuffle_right", 4, 1},
        {"grapple_rappel_shuffle_left", 4, 1}, {"grapple_rappel_left", 5, 3}, {"grapple_rappel_right", 5, 3},
        {"grapple_rappel_walk_left", 5, 3}, {"grapple_rappel_walk_right", 5, 3},
        {"grapple_rappel_left_turn_right", 5, 3}, {"grapple_rappel_right_turn_left", 5, 3},
        {"grapple_rappel_stop_left", 3, 3}, {"grapple_rappel_stop_right", 3, 3},
        {"grapple_rappel_jumpoff_right", 3, 1}, {"grapple_rappel_jumpoff_left", 3, 1}, {"grapple_rappel_jumpoff_back", 3, 1},
        {"grapple_rappel_free_jumpoff_swing_backward", 5, 3}, {"grapple_rappel_free_jumpoff_swing_forward", 5, 3},
        {"grapple_rappel_free_jumpoff_swing_inair", 8, 8}, {"grapple_rappel_free_jumpoff_inair", 5, 1},
        {"grapple_rappel_free_jumpoff", 5, 3}, // requests 812..816
        {"ng_idle", 4, 4}, {"ng_walk", 4, 1}, {"ng_run_start", 4, 6}, {"ng_run", 4, 4}, {"ng_running_stop", 4, 4},
        {"ng_standing_jump", 6, 6}, {"ng_running_jump_forwards", 2, 1}, {"NG_InAir_Feet_Forward_stage1_standing", 2, 2},
        {"NG_InAir_Feet_Forward_stage1", 5, 1}, {"NG_InAir_Feet_Forward_stage2", 3, 3}, {"NG_InAir_Feet_Forward_stage3", 5, 1},
        {"ng_generic_land_forwards", 3, 3}, {"ng_running_land", 2, 1}, {"ng_land_hard", 2, 2}, {"ng_land_rolling", 4, 4},
        {"ng_running_land_stumble", 3, 3}, {"ledgeb_attach_M", 4, 4}, {"ledgeb_idle", 8, 4},
        {"ledgeb_right_3", 3, 3}, {"ledgeb_right_hustle2", 3, 3}, {"ledgeb_climbupflair", 5, 5}, {"ladder_climb_up_fast", 3, 3}, {"ledgeb_climbup_fast", 6, 6}, {"swim_surfacedive", 4, 1}, {"swim_surface", 6, 12},
        {"swim_climbout", 12, 6}, {"swim_climbout_A", 4, 1}, {"swim_climbout_B", 2, 2}, {"swim_climbout_C", 4, 8}, {"swim_sub", 6, 8}, {"swim_sub_up", 6, 8}, {"swim_sub_down", 6, 8},
        {"swim_surfaceidle", 8, 6}, {"swim_jump_land", 6, 6}, {"swim_submerged_idle", 10, 10},
        // surface stroke (request 881), swim sprint (896, 934) and its exhaustion (880, 921)
        {"swim_surface_fast_forward", 8, 8}, {"swim_surface_sprint_forward", 8, 8}, {"swim_submerged_sprint", 10, 10},
        {"swim_surface_exhausted", 8, 6}, {"swim_submerged_exhausted", 8, 4},
        // under-water dodges (requests 863 / 864 / 875-878), swan dive (67 / 69 / 68, landings 66 / 897 / 843)
        {"swim_submerged_dodge_forward", 5, 1}, {"swim_submerged_dodge_backward", 5, 1}, {"swim_submerged_dodge_side", 5, 1},
        {"swim_submerged_dodge_up", 5, 1}, {"swim_submerged_dodge_down", 5, 1}, {"ng_inair_swan_stage1", 7, 7},
        {"ng_inair_swan_stage2", 3, 3}, {"ng_inair_swan_stage3", 1, 1}, {"ng_swan_land", 3, 2}, {"swim_swan_land", 4, 4},
        {"swim_land_swan_wading", 1, 1}, {"death_fall_swan", 1, 1},
        {"swim_surface_idle_turn_90", 1, 1}, {"swim_surface_idle_turn_180", 1, 1}, // requests 832 / 833
        // traversal (requests most often used for each clip)
        {"bbeam_walk", 5, 5}, {"bbeam_idle", 6, 6}, {"bbeam_walk_attach", 7, 1}, {"bbeam_jumpland", 5, 5}, {"bbeam_ledgeu_climbup", 1, 10}, {"ledgeb_jumpuptocrouch", 3, 3},
        {"bbeam_walk_turn180", 5, 5}, {"drop_to_ledgeb", 3, 3}, {"ledgeb_jump_up", 8, 4}, {"ledgeb_jump_back", 5, 0},
        {"ledgeb_jump_right", 3, 1}, {"ledgeb_attach_U", 4, 4}, {"ledgeb_attach_S", 4, 4}, {"ledgeb_attach_F", 4, 4},
        {"HPole_idleHangPerp", 0, 0}, {"Hpole_perp_attach_M", 2, 4}, {"HPole_StartSwing", 4, 4}, {"HPole_swing", 1, 1},
        {"hpole_perp_fling", 1, 1}, {"crouch_Idle", 6, 6}, {"crouch_idleToCrouch", 4, 6}, {"Crouch_Front", 6, 3},
        {"HPole_JumpToHPole1", 2, 2}, {"hpole_perp_swing_off", 3, 3},
        {"ng_inair_hpoleflip_stage1", 0, 1},
        {"ng_roll_front", 3, 1}, {"slope_slidefront", 6, 1},
        {"slope_transitionto", 8, 10}, {"slope_landfront", 3, 3}, {"slope_slide_stumble_off", 2, 1}, // requests 1491 / 1488 / 1492
        {"slope_slide_off_to_ledgeb", 3, 3}, // request 1480
        {"bbeam_idle_wobble_fwd", 3, 3}, // request 158
        {"bbeam_sprint", 5, 0}, // request 171: Wine starts the beam sprint / jumps / drop at frame 0 (clip time 50 units after the first tick)
        {"bbeam_jumpup_rftfwd", 5, 0}, {"bbeam_jumpfwd_rftfwd", 2, 0}, {"bbeam_jump_vertical_stage2", 2, 2}, // requests 178 / 179 / 195
        // off balance (Player::beamAboutFall / startBeamFall): requests 177, 187 / 190, 186 / 188
        {"bbeam_aboutfall_center", 6, 6}, {"bbeam_fall_left", 5, 2}, {"bbeam_fall_right", 5, 2},
        {"bbeam_fall_left_no_ledge", 5, 2}, {"bbeam_fall_right_no_ledge", 5, 2}, {"bbeam_drop_right_no_ledge", 5, 5}, {"bbeam_drop_right", 5, 0}, // requests 164 / 166
        // poles: requests 194, 1337, 1351 / 1350 / 1352 / 1349, 1338 / 1343 / 1340 / 1341, 1309, 1333 / 1332 / 1331, 1330,
        // 1329, 1361 / 1362
        {"hpole_IdleHangPara", 4, 4}, {"Hpole_para_attach_S", 1, 1}, {"Hpole_PerptoPara", 6, 6}, {"Hpole_ParatoPerp", 3, 3},
        {"Hpole_Perpturn180", 6, 6}, {"Hpole_Paraturn180", 6, 6}, {"HPole_ParaForward_trans", 3, 3}, {"HPole_ParaForward", 3, 3},
        {"HPole_ParaForward_fast", 6, 3},
        {"HPole_ParaForward_to_idle_L_hand", 8, 6}, {"HPole_ParaForward_to_idle_R_hand", 8, 6}, {"hpole_para_fling", 1, 1},
        {"Hpole_swingstopA", 2, 10}, {"Hpole_swingstopB", 2, 5}, {"Hpole_swingstopC", 8, 4}, {"Hpole_startswing_endA", 3, 3},
        {"Hpole_swingreverseA", 1, 1}, {"Hpole_detach_dropPerp", 3, 1}, {"Hpole_detach_dropPara", 3, 1},
        // pole top (Player::poleTop): requests 1306, 1365, 1291, 1299, 1292, 1293, 1294, 1295, 1296, 1297, 1298
        {"hpole_to_perch", 1, 1}, {"hpole_para_to_perch", 1, 1}, {"hpole_perch_ready", 4, 4}, {"hpole_perch_fall_to_hpole", 1, 1},
        {"hpole_perch_Jump_up", 10, 0}, {"hpole_perch_Jump_right", 10, 0}, {"hpole_perch_Jump_left", 10, 0}, // start 0: Wine plays Jump_up whole (34 ticks, tr_pole_top_jump_up) [O]; the sideways two alike [I]
        {"hpole_perch_Jump_forward_Antic", 15, 15}, {"hpole_perch_Jump_forward", 5, 5}, {"hpole_perch_Jump_back_Antic", 15, 15},
        {"hpole_perch_Jump_back", 10, 10},
        {"hpole_perch_to_top_run", 3, 3}, {"hpole_perch_to_top_run_right", 3, 3}, // requests 1301 and 1300
        // ladders: requests 1161 (attach_M), 1163, 1165, 1175, 1169, 1168, 1173, 1172, 1171, 1176
        {"ladder_attach_M", 3, 1}, {"ladder_attach_ground_bottom", 14, 14}, {"ladder_attach_ground_top", 4, 0},
        {"ladder_idle", 3, 3}, {"ladder_climb_up", 3, 3}, {"ladder_climb_down", 3, 3}, {"ladder_detach_ground_top", 3, 1},
        {"ladder_detach_ground_bottom", 3, 1}, {"ladder_detach_drop", 3, 7}, {"ladder_jump_back", 3, 1},
        {"ladder_attach_air_bad", 3, 1}, {"ladder_bad_attach_recover", 3, 3}, // requests 1162, 1167 (the saving grab)
        // ladder jumps / leans / reaches: requests 1185, 1177, 1182, 1181, 1184, 1183, 1187, 1188, 1186, 1192, 1197, 1198, 1195
        {"ladder_jump_left", 3, 1}, {"ladder_jump_right", 3, 1}, {"ladder_jump_left_prepare", 3, 1},
        {"ladder_jump_left_prepare_untargeted", 6, 6}, {"ladder_jump_right_prepare", 3, 1},
        {"ladder_jump_right_prepare_untargeted", 6, 6}, {"ladder_idle_to_jump_back_antic", 3, 3}, {"ladder_jump_back_prepare", 1, 1},
        {"ladder_jump_back_antic_to_idle", 1, 1}, {"ladder_reach_left", 5, 5}, {"ladder_reach_right", 5, 5},
        {"ladder_settle_left", 4, 3}, {"ladder_settle_right", 4, 3},
        // ledge hang group [O: lara.drm requests the chart's hang states play, docs/re/PLAYER_CHART.md; Wine w2/Sweep19Ledge ledge19 per-tick patterns]:
        // 954 idle (above), shimmy 966 / 965 / 964 ledgeb_right / _2 / _3 and transition 956 idlertol, hustles 967 / 968, 962 end of the ledge after a hustle,
        // leans 972 / 974 / 973 (up), 971 / 978 / 976 and untargeted 977 (back), 970 / 981 / 980 (side), 982 jump from the side lean, saving grab 1071 / 1072 / 1012
        {"ledgeb_idlertol", 3, 3}, {"ledgeb_right", 3, 3}, {"ledgeb_right_2", 3, 3}, {"ledgeb_right_hustle", 3, 3}, {"ledgeb_right_end", 4, 3},
        // 1047/1048 (braced) and 1067/1068 (free) carry her to a neighbouring lip, then settle.
        {"ledgeb_reach_right", 4, 2}, {"ledgeb_reach_settle_right", 6, 6},
        {"ledgeu_reach_right", 4, 2}, {"ledgeu_reach_settle_right", 4, 4},
        // R1049 / 1060 to a hold, R1052 / 1054 / 1055 from one. R508 / 515 / 523 / 539 / 531 settle into the new hand stance.
        {"ledgeb_reach_settle_up", 6, 6},
        {"ledgeb_reach_up", 3, 3}, {"ledgeu_reach_up", 3, 3}, {"ledgeb_reach_settle_down", 2, 2}, {"ledgeu_reach_settle_down", 2, 2},
        {"DICE_B_Settle_up", 5, 5}, {"DICE_L_settle_up", 5, 5}, {"DICE_LW_settle_up", 6, 2},
        {"DICE_R_settle_up", 5, 5}, {"DICE_Rw_Settle_up", 5, 5},
        {"ledgeb_idle_to_jump_up_antic", 1, 1}, {"ledgeb_jump_up_antic", 4, 4}, {"ledgeb_jump_up_antic_to_idle", 1, 1},
        {"ledgeb_idle_to_jump_back_antic", 1, 1}, {"ledgeb_jump_back_antic", 6, 6}, {"ledgeb_jump_back_antic_to_idle", 2, 2},
        {"ledgeb_untargeted_jump_back_antic", 7, 4}, {"ledgeb_idle_to_jump_right_antic", 1, 1}, {"ledgeb_jump_right_antic", 10, 0},
        {"ledgeb_jump_right_antic_to_idle", 1, 1}, {"ledgeb_jump_right_from_antic", 1, 1},
        {"ledgeb_bad_attach_M", 3, 5}, {"ledgeb_bad_attach_recover", 10, 5}, {"ledgeb_jumpuptostand", 3, 3},
        {"ledge_attach_bad", 6, 1}, // S524 graph 22, pattern 1011
        // ledge corners: requests 1040, 1041, 1030, 1031, 1045, 1046, 1038, 1039, 1037, 1036
        {"ledgeb_concave_right_phase1", 3, 2}, {"ledgeb_concave_right_phase2", 3, 1}, {"ledgeb_convex_right_phase1", 6, 4},
        {"ledgeb_convex_right_phase2", 6, 4}, {"ledgeb_concave_idle", 4, 2}, {"ledgeb_convex_idle", 8, 4},
        {"ledgeb_concave_jump_up_antic", 1, 1}, {"ledgeb_concave_jump_back_antic", 10, 1}, {"ledgeb_convex_jump_up_antic", 1, 1},
        {"ledgeb_convex_jump_back_antic", 10, 1},
        // free hang (ledgeu_*, no wall under the hang; requests 990 idle, 984 / 985 right (985 for a start from a hang already playing), 987 hustle (986 / 987), 994 end,
        // 1014 attach, 961 / 1001 / 1018 climb up / flair / crouch, 960 -> 958 up lean / return, 959 / 1005 the untargeted loops)
        {"ledgeu_idle", 5, 4}, {"ledgeu_right", 5, 1}, {"ledgeu_right_hustle", 1, 1}, {"ledgeu_rightend", 7, 6}, {"ledgeu_attach_U", 5, 5},
        {"ledgeu_climbupground", 2, 2}, {"ledgeu_climbupflair", 5, 5}, {"ledgeu_climbupcrouch", 5, 5},
        {"ledgeu_climbup_antic", 2, 2}, {"ledgeu_climbup_to_idle", 2, 2},
        {"ledgeu_climbup_antic_untargeted", 1, 1}, {"ledgeu_drop_antic_untargeted", 5, 5},
        // pillars: requests 621 (attach_M), 617, 616, 632, 626, 624, 633, 634, 635, 630, 631, 629, 639, 640, 636, 638
        {"pillar_attach_M", 3, 3}, {"pillar_attach_ground", 3, 1}, {"pillar_attach_perch", 3, 3}, {"pillar_idle", 4, 4},
        {"pillar_climb_up", 3, 1}, {"pillar_climb_up_fast_init", 3, 1}, {"pillar_climb_up_fast", 1, 1}, {"pillar_climb_right", 3, 3}, {"pillar_slide_down_start", 3, 3}, {"pillar_slide_down", 3, 3},
        {"pillar_slide_down_stop", 3, 2}, {"pillar_detach_perch", 3, 1}, {"pillar_detach_ground", 1, 1},
        {"pillar_detach_drop", 3, 1}, {"pillar_jump_back", 3, 3}, {"pillar_jump_forward", 3, 3},
        {"pillar_jump_right", 3, 1}, {"pillar_jump_back_45R", 3, 3},
        // perches: requests 661, 647, 649, 658, 663, 664, 668 / 669 / 670
        {"perch_idle", 6, 6}, {"perch_attach_air", 2, 8}, {"perch_attach_air_bad", 2, 2}, {"pillar_attach_air_bad", 3, 1}, // requests 651 / 620 (the saving grabs)
         {"perch_attach_ground", 3, 1}, {"perch_detach_drop", 5, 1},
        {"perch_jump_forward", 3, 3}, {"perch_jump_up", 3, 3}, {"perch_turn_right_45", 3, 3}, {"perch_turn_right_90", 5, 5},
        {"perch_turn_right_180", 3, 3},
        // wall hug: requests 1421, 1402, 1378, 1416, 1410, 1403, 1400 / 1399 (corners), 1377, 161
        {"Wall_Hug_Idle", 4, 4}, {"Wall_Hug_Shimmy_Left", 4, 4}, {"Wall_Hug_Walk_Off", 4, 4}, {"Wall_Hug_Jump_Forward", 4, 4},
        {"Wall_Hug_jump_left", 4, 4}, {"Wall_hug_Jump_Up_Twist", 4, 4}, {"Wall_Hug_Shimmy_to_Concave_left_70", 4, 4},
        {"Wall_Hug_Shimmy_to_Concave_left_90", 4, 4}, {"Wall_Hug_Shimmy_to_Concave_left_110", 4, 4},
        {"Wall_Hug_Shimmy_to_Convex_left_70", 4, 4}, {"Wall_Hug_Shimmy_to_Convex_left_90", 4, 4},
        {"Wall_Hug_Shimmy_to_Convex_left_110", 4, 4}, {"Wall_Hug_Drop_to_Water", 4, 4}, {"bbeam_somersault_forward", 5, 5},
        // chimney jumps: requests 1153, 1155, 1156, 1157 (WallJump.cpp)
        {"wall_jump_attach_air", 4, 1}, {"wall_jump_idle", 1, 1}, {"wall_jump_jump_back", 2, 1}, {"wall_jump_detach_fall", 3, 3},
        // DICE bad attach: requests 256 / 255 / 254 (B), 226 / 224 / 225 (LW), 231 / 229 / 230 (R), 280 / 281 / 282 (Rw),
        // 228 / 227 (L)
        {"DICE_B_air_attach_bad_start", 5, 5}, {"DICE_B_air_attach_bad_loop", 1, 1}, {"DICE_B_air_attach_bad_end", 5, 5},
        {"DICE_LW_air_attach_bad_start", 3, 3}, {"DICE_LW_air_attach_bad_loop", 1, 1}, {"DICE_LW_air_attach_bad_end", 5, 5},
        {"DICE_R_air_attach_bad_start", 3, 3}, {"DICE_R_air_attach_bad_loop", 1, 1}, {"DICE_R_air_attach_bad_end", 5, 5},
        {"DICE_Rw_air_attach_bad_start", 5, 5}, {"DICE_Rw_air_attach_bad_loop", 1, 1}, {"DICE_Rw_air_attach_bad_end", 3, 3},
        {"DICE_L_air_attach_bad", 3, 3}, {"DICE_L_air_attach_bad_recovery", 3, 3},
        // obstacles: requests 127 / 128 / 129 attach low / mid / high, 130 / 131 over, 132 / 133 onto, 134 / 135 onto the
        // far side into a hang, 139 / 140 / 141 down, 147 / 148 / 149 cancel (blend space: each request's first clip)
        {"hurdle_ground_attach_low_50", 3, 3}, {"hurdle_ground_attach_mid_100", 2, 2}, {"hurdle_ground_attach_high_150", 4, 4},
        {"hurdle_low_over", 3, 1}, {"hurdle_over_low_long_50", 3, 1}, {"hurdle_over", 1, 1}, {"hurdle_low_onto", 4, 1},
        {"hurdle_onto", 5, 7}, {"hurdle_to_ledgeb_low_25", 1, 1}, {"hurdle_to_ledgeb_low_65", 1, 1},
        {"hurdle_to_ledgeb_mid_25", 1, 1}, {"hurdle_to_ledgeb_mid_65", 1, 1}, {"hurdle_down_low_50", 3, 1},
        {"hurdle_down_mid_150", 1, 1}, {"hurdle_down_mid_100", 1, 1}, {"hurdle_ground_attach_low_50_cancel", 5, 5},
        {"hurdle_ground_attach_mid_150_cancel", 5, 5}, {"hurdle_ground_attach_mid_100_cancel", 5, 5},
    };
    Row r{to, 3, 0};
    for (const auto& k : kRows)
        if (k.name == to) r = k;
    if (from == "ng_run_start" && to == "ng_run") r.blend = 2, r.start = 14; // request 730: ng_run entered mid-stride
    // Node 33: request 984 from idle 990 (or the next pass at time zero),
    // 985 from another move. Both blend for five frames, only 985 has a lead.
    if (to == "ledgeu_right" && (from == "ledgeu_idle" || from.empty())) r.start = 5;
    // The anticipation patterns (1295/1297) override the next request's blend with 15 frames at
    // +0x1B. On PC 1295 → 1296 the first sampled channel time is -950 at tick zero, then -900.
    if ((from == "hpole_perch_Jump_forward_Antic" && to == "hpole_perch_Jump_forward") ||
        (from == "hpole_perch_Jump_back_Antic" && to == "hpole_perch_Jump_back"))
        r.blend = 15;
    // tru.exe 0x4428A0 AnimLayer_PlayPattern -> 0x441FB0 AnimLayer_StartClip [O]: the request's clip is started at (start - blend) frames, so that it
    // stands at its start frame when the crossfade ends; +0x1A is where the blend ends, not where the clip begins. Lara's main
    // layer has +0xA4 (the fade weight) at 1.0 in every recording, so 0x4428A0's other branch (start - blend cut at 0, blend 0:
    // taken when +0xA4 == 0 or a fresh fade has just been set up) never runs for her, and EVERY request starts at start - blend, a
    // negative time included: the clip is held at its first frame until the time reaches 0 (Wine chart corpus `*_anim` traces,
    // 0x441FB0 hook: 20 patterns checked, the clip time after the request = start - blend every time, e.g. pattern 680 (start 100,
    // blend 400) -> -300, 678 (100, 200) -> -100, 46 NG_InAir_Feet_Forward_stage1 (100, 500) -> -400, 716 ng_run_start (600, 400) ->
    // 200, 52 ng_standing_jump (600, 600) -> 0; S281's 5 ticks = 678's 3 frames, whole). The rule needs no per-clip knowledge, but this
    // table knows only each clip's most common request, so the rule is applied to the clips below, whose row is the request the chart
    // uses (docs/re/PLAYER_CHART.md) and that are not loops (a held lead of a looping clip is not modelled): the take-offs, the
    // landings, the roll, the run start / stop, the fall's first stages, the wall jump's.
    // Not listed, their row's +0x1A frame is where they start [I]: the traversal clips of the other families.
    struct Lead { std::string_view name; bool hold; };
    static constexpr Lead kLead[] = {{"ng_standing_jump", false}, {"ng_running_jump_forwards", true}, {"ng_run_start", false},
                                     {"combat_runback", true}, {"grapple_rappel_ledge_runoff_back", true},
                                     {"grapple_rappel_idle", true}, {"grapple_rappel_ledge_stepon", true},
                                     {"grapple_rappel_up_left_45", true}, {"grapple_rappel_down_left_45", true},
                                     {"grapple_rappel_free_wall_land_prepareL", true}, {"grapple_rappel_shuffle_right", true},
                                     {"grapple_rappel_shuffle_left", true}, {"grapple_rappel_left", true}, {"grapple_rappel_right", true},
                                     {"grapple_rappel_walk_left", true}, {"grapple_rappel_walk_right", true},
                                     {"grapple_rappel_left_turn_right", true}, {"grapple_rappel_right_turn_left", true},
                                     {"grapple_rappel_stop_left", true}, {"grapple_rappel_stop_right", true},
                                     {"grapple_rappel_jumpoff_right", true}, {"grapple_rappel_jumpoff_left", true},
                                     {"grapple_rappel_jumpoff_back", true},
                                     {"grapple_rappel_free_jumpoff_swing_backward", true}, {"grapple_rappel_free_jumpoff_swing_forward", true},
                                     {"grapple_rappel_free_jumpoff_swing_inair", true}, {"grapple_rappel_free_jumpoff_inair", true},
                                     {"grapple_rappel_free_jumpoff", true},
                                     {"HPole_ParaForward_fast", true}, // request 1339, held lead before the first stroke
                                     {"hpole_perp_fling", true}, {"HPole_JumpToHPole1", true}, {"hpole_perp_swing_off", true},
                                     {"hpole_perch_to_top_run", false}, {"hpole_perch_to_top_run_right", false},
                                     {"hpole_perch_Jump_forward", true}, {"hpole_perch_Jump_back", true},
                                     {"perch_jump_forward", false}, // 663, first channel time 50 at 60 Hz on 806
                                     {"wall_jump_attach_air", true}, {"wall_jump_jump_back", true}, {"wall_jump_detach_fall", false},
                                     {"ledgeb_right_hustle2", false}, {"ladder_climb_up_fast", false}, {"pillar_climb_up_fast", false},
                                     {"pillar_climb_up_fast_init", false}, // hustle: Wine hang_hustle_left S441 36 ticks = the whole 18 frames
                                     // the ledge hang group: Wine ledge19 first-tick clip times (60 Hz ticks, half a frame each) = start - blend: 956 idlertol
                                     // 0.5 (3 - 3), 966 / 967 0.03 / 0.5, 954 after a shimmy -3.5 (4 - 8: held at frame 0), 962 -0.5 (3 - 4). Negative leads are cut to 0
                                     // here (a held lead of a looping clip is not modelled) [I: the cut]
                                     {"ledgeb_idle", false}, {"ledgeb_idlertol", false}, {"ledgeb_right", false}, {"ledgeb_right_2", false},
                                     {"ledgeb_right_3", false}, {"ledgeb_right_hustle", false}, {"ledgeb_right_end", false},
                                     {"ledgeb_jumpuptostand", true}, {"ledgeu_climbupground", true}, {"ledgeb_climbup_fast", true},
                                     {"ledgeb_climbupflair", true}, {"ledgeu_climbupflair", true},
                                     {"ledgeb_jumpuptocrouch", true}, {"ledgeu_climbupcrouch", true},
                                     {"ledgeb_reach_right", true}, {"ledgeb_reach_settle_right", true},
                                     {"ledgeu_reach_right", true}, {"ledgeu_reach_settle_right", true},
                                     {"ledgeu_climbup_antic", true}, {"ledgeu_climbup_to_idle", true},
                                     {"ledgeu_climbup_antic_untargeted", false}, {"ledgeu_rightend", true},
                                     {"ledgeu_right", true}, {"ledgeu_right_hustle", true},
                                     {"ledgeb_reach_up", true}, {"ledgeu_reach_up", true},
                                     {"ledgeb_reach_settle_up", true},
                                     {"ledgeb_reach_settle_down", true}, {"ledgeu_reach_settle_down", true},
                                     {"DICE_B_Settle_up", true}, {"DICE_L_settle_up", true}, {"DICE_LW_settle_up", true},
                                     {"DICE_R_settle_up", true}, {"DICE_Rw_Settle_up", true},
                                     {"ledgeb_idle_to_jump_up_antic", false}, {"ledgeb_jump_up_antic", false}, {"ledgeb_jump_up_antic_to_idle", false},
                                     {"ledgeb_idle_to_jump_back_antic", false}, {"ledgeb_jump_back_antic", false}, {"ledgeb_jump_back_antic_to_idle", false},
                                     {"ledgeb_untargeted_jump_back_antic", false}, {"ledgeb_idle_to_jump_right_antic", false},
                                     {"ledgeb_jump_right_antic", false}, {"ledgeb_jump_right_antic_to_idle", false}, {"ledgeb_jump_right_from_antic", false},
                                     {"ledge_attach_bad", true},
                                     {"ledgeb_bad_attach_M", false}, {"ledgeb_bad_attach_recover", false}, // 1071 / 1072 start 5 blend 3: frame 2; recover 1012 5 / 10: frame 0
                                     // The ground and air clips: state lengths in the Wine chart corpus are the clip's whole length from
                                     // start - blend (S57 33 ticks = ng_running_stop 17 frames, S1279 44 = ng_generic_land_forwards 22,
                                     // S1281 66 = ng_land_hard 32.96, S7 53 = ng_roll_front 25 + 2 held frames (the state's first tick counts after
                                     // its first advance: S248 / pattern 52 is 19 ticks for 10 frames), S1284 up to 42 = ng_running_land 20 + 1 held,
                                     // S281 5 ticks = ng_running_jump_forwards 2 + 1 held), the anim traces' clip times as above.
                                     {"ng_running_stop", true}, {"ng_generic_land_forwards", true}, {"ng_land_hard", true},
                                     {"ng_roll_front", true}, {"ng_running_land", true}, {"ng_land_rolling", true},
                                     {"ng_running_land_stumble", true}, {"ng_swan_land", true}, {"NG_InAir_Feet_Forward_stage1", true},
                                     {"NG_InAir_Feet_Forward_stage1_standing", true}, {"NG_InAir_Feet_Forward_stage2", true},
                                     // (crouch and slope clips are not ng_* and stay at their +0x1A frame [I]; this list is the allow-list: ng_* ground / air only)
                                     };
    for (const auto& l : kLead)
        if (l.name == to) r.start = l.hold ? r.start - r.blend : std::max(0, r.start - r.blend);
    // pillar_attach_ground: Wine's pelvis settles into the hang pose over the 8.16 ticks of the root alignment (Player::pillar), not the 3 frames of
    // request 617's blend field [O-runtime: l3_caverns_start, w2/Batch20PolesLadders/chart3; why: not decoded]
    return {to == "pillar_attach_ground" ? 4.08f / 30.0f : float(r.blend) / 30.0f, double(r.start) / 30.0};
}

// Body capsules for hair collision (Lara's bind pose has no rotations, so offsets are model axes): spine
// 14 -> below the neck 16, and the head from 17 up. Radii [I]; HairSim shrinks them to clear the bind hair.
anim::HairParams laraHair() {
    anim::HairParams p;
    p.body = {{14, 16, {0, 0, -20}, 38.0f}, {17, 17, {0, 0, 40}, 30.0f}};
    // lara.drm cloth parameter set mode 0 (object DTP 0x27420 / 0x274BC, docs/formats/ANIMATION.md "Hair"):
    // ponytail (group 0) gravity 12 m/s^2, damping 0.1; front strands (1, 2) 12 m/s^2, damping 0.25; target
    // drive 0 (nothing pulls the hair back to its bind shape). m/s^2 -> units/s^2: * 100 * 3.1605. Damping
    // is per 30 Hz frame [I]; per 60 Hz tick: 1 - (1 - d)^0.5.
    constexpr float kG = 12.0f * 100.0f * 3.1605f;
    p.groups = {{kG, 1 - std::sqrt(0.9f), 0}, {kG, 1 - std::sqrt(0.75f), 0}, {kG, 1 - std::sqrt(0.75f), 0}};
    p.iterations = 16;
    p.follow = 0.8f; // [I] keeps the short strands from lagging the run/jump root motion by whole segment lengths
    return p;
}

namespace {

// Per-bone matrix interpolation: lerp translation and column lengths, slerp rotation.
glm::mat4 mixBone(const glm::mat4& a, const glm::mat4& b, float t) {
    glm::vec3 sa, sb;
    glm::mat3 ra(a), rb(b);
    for (int c = 0; c < 3; ++c) {
        sa[c] = glm::length(ra[c]), sb[c] = glm::length(rb[c]);
        if (sa[c] > 0) ra[c] /= sa[c];
        if (sb[c] > 0) rb[c] /= sb[c];
    }
    glm::mat4 m(glm::mat3_cast(glm::slerp(glm::quat_cast(ra), glm::quat_cast(rb), t)));
    const glm::vec3 s = glm::mix(sa, sb, t);
    for (int c = 0; c < 3; ++c) m[c] *= s[c];
    m[3] = glm::mix(a[3], b[3], t);
    return m;
}
} // namespace

const std::vector<std::string_view> kLaraClipNames = {
    // the walk-up to a switch (Player::approach): lara.drm anim-graph node 173's clips, requests 1235..1245
    "engagement_90_left", "engagement_180_left", "engagement_walk_one_step", "engagement_walk_two_step", "engagement_walk_forward",
    "engagement_idle_turn_45", "engagement_idle_turn_90", "engagement_idle_turn_180", "engagement_walk_turn_90", "engagement_walk_turn_180",
    "ng_idle", "ng_walk", "ng_run_start", "ng_run", "ng_running_stop", "ng_turn_center",
    "ng_standing_jump", "ng_running_jump_forwards", "NG_InAir_Feet_Forward_stage1_standing",
    "NG_InAir_Feet_Forward_stage1", "NG_InAir_Feet_Forward_stage2", "NG_InAir_Feet_Forward_stage3",
    "ng_generic_land_forwards", "ng_running_land", "ledgeb_attach_M", "ledgeb_idle", "ledgeb_right_3",
    "ledgeb_climbup_fast", "hurdle_low_onto", "hurdle_low_onto_100", "hurdle_onto",
    // obstacles (Player::tryHurdle / tryHurdleDown): lara.drm anim requests 127-141, 147-149 (blend spaces)
    "hurdle_ground_attach_low_50", "hurdle_ground_attach_low_100", "hurdle_ground_attach_mid_100",
    "hurdle_ground_attach_mid_150", "hurdle_ground_attach_high_150", "hurdle_ground_attach_high_200",
    "hurdle_low_over", "hurdle_low_over_100", "hurdle_over_low_long_50", "hurdle_over_low_long_100", "hurdle_over",
    "hurdle_over_long_100", "hurdle_to_ledgeb_low_25", "hurdle_to_ledgeb_low_65", "hurdle_to_ledgeb_low_100",
    "hurdle_to_ledgeb_mid_25", "hurdle_to_ledgeb_mid_65", "hurdle_to_ledgeb_mid_100", "hurdle_down_low_50",
    "hurdle_down_low_100", "hurdle_down_mid_100", "hurdle_down_mid_150", "hurdle_down_high_200",
    "hurdle_ground_attach_low_50_cancel", "hurdle_ground_attach_low_100_cancel", "hurdle_ground_attach_mid_100_cancel",
    "hurdle_ground_attach_mid_150_cancel", "hurdle_ground_attach_high_200_cancel",
    "swim_jump_land", "swim_surfaceidle",
    "swim_surface", "swim_surfaceidle_to_swim",
    "swim_surfacedive", "swim_submerged_idle", "swim_sub", "swim_sub_up", "swim_sub_down", "swim_climbout",
    "swim_climbout_A", "swim_climbout_B", "swim_climbout_C", // the higher edge (requests 890 -> 889 -> 888, Player::tryClimbOut)
    "bbeam_walk", "bbeam_idle", "bbeam_walk_attach", "bbeam_jumpland", "bbeam_walk_turn180", "drop_to_ledgeb",
    "bbeam_ledgeu_climbup", "ledgeb_jumpuptocrouch", "bbeam_flip_foward", // the flip is still in live saves from before S1251 used graph 175
    "Wall_Hug_Ledge_Braced_Pullup", "Wall_Hug_Ledge_Braced_Pullup_concave_90", "Wall_Hug_Ledge_Braced_Pullup_convex_90",
    "Wall_Hug_Ledge_Unbraced_Pullup", "Wall_Hug_Ledge_Unbraced_Pullup_concave_90", "Wall_Hug_Ledge_Unbraced_Pullup_convex_90",
    "bbeam_unbalance_walk_left", "bbeam_unbalance_walk_right", "bbeam_idle_wobble_fwd", // off balance (Player::beam)
    "bbeam_sprint", "bbeam_unbalance_sprint_left", "bbeam_unbalance_sprint_right", // the beam sprint (request 171)
    "bbeam_jumpup_rftfwd", "bbeam_jumpfwd_rftfwd", "bbeam_jump_vertical_stage2", // the beam jumps (requests 178 / 179 / 195)
    "bbeam_aboutfall_center", "bbeam_aboutfall_left", "bbeam_aboutfall_right", "bbeam_fall_left", "bbeam_fall_right",
    "bbeam_fall_left_no_ledge", "bbeam_fall_right_no_ledge", "bbeam_drop_right_no_ledge", "bbeam_drop_right", // about to fall, falling off (Player::beamAboutFall)
    "ledgeb_jump_up", "ledgeb_jump_back", "ledgeb_jump_right", "ledgeb_attach_U", "ledgeb_attach_D", "ledgeb_attach_S", "ledgeb_attach_F",
    // leaning into a hang jump (Player.cpp State::Hang)
    "ledgeb_idle_to_jump_up_antic", "ledgeb_jump_up_antic", "ledgeb_jump_up_antic_to_idle", "ledgeb_idle_to_jump_right_antic",
    "ledgeb_jump_right_antic", "ledgeb_jump_right_antic_to_idle", "ledgeb_jump_right_from_antic",
    "ledgeb_idle_to_jump_back_antic", "ledgeb_jump_back_antic", "ledgeb_jump_back_antic_to_idle",
    // ledge corners (Player::startHangCorner / hangCorner)
    "ledgeb_concave_right_phase1", "ledgeb_concave_right_phase2", "ledgeb_convex_right_phase1", "ledgeb_convex_right_phase2",
    "ledgeb_concave_idle", "ledgeb_convex_idle", "ledgeb_concave_jump_up_antic", "ledgeb_concave_jump_back_antic",
    "ledgeb_convex_jump_up_antic", "ledgeb_convex_jump_back_antic",
    "HPole_idleHangPerp", "Hpole_perp_attach_M", "HPole_StartSwing", "HPole_swing", "Hpole_swingstopA", "hpole_perp_fling",
    "HPole_JumpToHPole1", "hpole_perp_swing_off", "ng_inair_hpoleflip_stage1",
    // poles (Player::pole): parallel hang, hand over hand, turns, swing stops / reverse, drops
    "hpole_IdleHangPara", "Hpole_para_attach_S", "Hpole_PerptoPara", "Hpole_ParatoPerp", "Hpole_Perpturn180",
    "Hpole_Paraturn180", "HPole_ParaForward_trans", "HPole_ParaForward", "HPole_ParaForward_fast", "HPole_ParaForward_to_idle_L_hand",
    "HPole_ParaForward_to_idle_R_hand", "hpole_para_fling", "Hpole_swingstopB", "Hpole_swingstopC", "Hpole_startswing_endA",
    "Hpole_swingreverseA", "Hpole_detach_dropPerp", "Hpole_detach_dropPara",
    "hpole_attach_bad_loop", "Hpole_para_bad_attach_loop", "Hpole_para_bad_attach_recover", "Hpole_perp_bad_attach_recover",
    "hpole_to_perch", "hpole_para_to_perch", "hpole_perch_ready", "hpole_perch_fall_to_hpole", "hpole_perch_Jump_up", // pole top
    "hpole_perch_Jump_right", "hpole_perch_Jump_left", "hpole_perch_Jump_forward_Antic", "hpole_perch_Jump_forward",
    "hpole_perch_Jump_back_Antic", "hpole_perch_Jump_back",
    "hpole_perch_to_top_run", "hpole_perch_to_top_run_right",
    "crouch_idleToCrouch", "crouch_Idle", "Crouch_Front", "ng_roll_front", "slope_slidefront",
    "slope_transitionto", "slope_landfront", "slope_slide_stumble_off", "slope_slide_off_to_ledgeb", // slides (Player.cpp State::Slide)
    "slope_jumpF", "slope_jumpL", "slope_jumpR", "slope_jumpU",
    "sprint_loop", "ng_sprint_to_exhaust", "ng_run_exhaust", "ng_roll_front_sprinting", // sprint (Player::tick)
    "ng_land_hard", "ng_land_rolling", "ng_running_land_stumble", // landings by fall height / Crouch (Player::land)
    "ledgeb_climbupflair", "ledgeb_right_hustle2", "ladder_climb_up_fast", "pillar_climb_up_fast_init", "pillar_climb_up_fast", // hand over hand faster with Interact (Player::tick Shimmy, Player::ladder)
    "ledgeb_idlertol", "ledgeb_right", "ledgeb_right_2", "ledgeb_right_hustle", "ledgeb_right_end", "ledgeb_untargeted_jump_back_antic", // shimmy start / variants / hustle / end, back lean without a target
    "ledgeb_bad_attach_M", "ledgeb_bad_attach_recover", // saving grab (Player::tryGrab)
    "ledge_attach_bad", // S524 stumble onto the lip
    "ledgeb_reach_right", "ledgeb_reach_settle_right", "ledgeu_reach_right", "ledgeu_reach_settle_right",
    "ledgeb_reach_up", "ledgeu_reach_up", "ledgeb_reach_settle_up", "ledgeb_reach_settle_down", "ledgeu_reach_settle_down",
    "ledgeu_idle", "ledgeu_right", "ledgeu_right_hustle", "ledgeu_rightend", "ledgeu_attach_U", "ledgeu_climbupground", "ledgeu_climbupflair", "ledgeu_climbupcrouch", // the free hang (Player::hangClip)
    "ledgeu_climbup_antic", "ledgeu_climbup_to_idle",
    "ledgeu_climbup_antic_untargeted", "ledgeu_drop_antic_untargeted", "ledgeB_idleB", "ledgeb_jumpuptostand",
    "obj_block_grab", "obj_block_idle", "obj_block_release", "obj_block_front", "obj_block_back", "obj_block_left", "obj_block_right", // push blocks (Player::grip)
    "thor_engage", "thor_idle", "thor_disengage", "thor_forward", "thor_backward", "thor_left", "thor_right", // push / pull records
    "gear_weapon_pickup", "gear_weapon_pickup_crouch", // pickups (World::collectPickups)
    "death_fall_normal", "death_toknee", "death_drown", // combat (Combat.cpp)
    "wading_idle", "wading_walk", "swim_to_wade", "swim_land_wading", // wading (Player: water class 0x100)
    "hit_light_front", "hit_light_back", "hit_light_side", "hit_mediumfront", "hit_mediumback", "hit_mediumright",
    "hit_light_front_swim", "hit_light_back_swim", "hit_light_side_swim", "hit_mediumfront_swim", "hit_mediumback_swim",
    "hit_mediumright_swim",
    // script flinch patterns (larabase 21 / 22 from the fire volumes; World::tickFlinch): patterns 1493-1495, 1499-1501
    "fire_standing_front", "fire_standing_left", "fire_standing_right", "fire_walk_front", "fire_walk_left", "fire_walk_right",
    // free climbing (Climb.cpp), one set per hand stance B / L / LW / R / RW (the hold's markup type 16-20): attach,
    // idle, directional moves, jump off, drop; then every hold-to-hold transition DICE_<from>_to_<to>_<dir> as lara.drm
    // spells it (stance capitalisation varies: Lw/LW, Rw/RW; Climb.cpp looks them up case-insensitively)
    "DICE_B_ground_attach", "DICE_B_air_attach_M", "DICE_B_Idle", "DICE_B_Settle_up", "DICE_B_Settle_down",
    "DICE_B_Settle_Left", "DICE_B_Settle_right", "DICE_B_Jump_Back", "DICE_B_Drop",
    // bad attach (Climb.cpp badClip)
    "DICE_B_air_attach_bad_start", "DICE_B_air_attach_bad_loop", "DICE_B_air_attach_bad_end", "DICE_L_air_attach_bad",
    "DICE_L_air_attach_bad_recovery", "DICE_LW_air_attach_bad_start", "DICE_LW_air_attach_bad_loop",
    "DICE_LW_air_attach_bad_end", "DICE_R_air_attach_bad_start", "DICE_R_air_attach_bad_loop", "DICE_R_air_attach_bad_end",
    "DICE_Rw_air_attach_bad_start", "DICE_Rw_air_attach_bad_loop", "DICE_Rw_air_attach_bad_end",
    "DICE_L_air_attach_mid", "DICE_L_drop", "DICE_L_ground_attach", "DICE_L_Idle", "DICE_L_jump_back",
    "DICE_L_settle_down", "DICE_L_settle_left", "DICE_L_settle_right", "DICE_L_settle_up", "DICE_LW_air_attach_mid",
    "DICE_LW_drop", "DICE_LW_ground_attach", "DICE_LW_Idle", "DICE_LW_jump_back", "DICE_LW_settle_down",
    "DICE_LW_settle_left", "DICE_LW_settle_right", "DICE_LW_settle_up", "DICE_R_air_attach_mid", "DICE_R_drop",
    "DICE_R_ground_attach", "DICE_R_Idle", "DICE_R_jump_back", "DICE_R_settle_down", "DICE_R_settle_left",
    "DICE_R_settle_right", "DICE_R_settle_up", "DICE_Rw_air_attach_mid", "DICE_Rw_drop", "DICE_Rw_ground_attach",
    "DICE_RW_Idle", "DICE_Rw_Jump_Back", "DICE_RW_Settle_down", "DICE_Rw_Settle_Left", "DICE_Rw_Settle_right",
    "DICE_Rw_Settle_up",
    // reaching for a hold that is not there (pushing toward no hold), the leap up onto a ledge, stepping off at the foot
    "DICE_B_Reach_up", "DICE_B_Reach_down", "DICE_B_Reach_Left", "DICE_B_Reach_Right", "DICE_L_reach_up",
    "DICE_L_reach_down", "DICE_L_reach_left", "DICE_L_reach_right", "DICE_LW_reach_up", "DICE_LW_reach_down",
    "DICE_LW_reach_left", "DICE_LW_reach_right", "DICE_R_reach_up", "DICE_R_reach_down", "DICE_R_reach_left",
    "DICE_R_reach_right", "DICE_Rw_Reach_up", "DICE_Rw_Reach_down", "DICE_Rw_Reach_Left", "DICE_Rw_Reach_Right",
    "DICE_B_jump_up", "DICE_L_jump_up", "DICE_LW_jump_up", "DICE_R_jump_up", "DICE_Rw_jump_up",
    // DICE jumps to far holds: the anticipation (held while the stick points at one), then the launch sideways
    "DICE_B_antic_Up", "DICE_B_antic_Left", "DICE_B_antic_Right", "DICE_L_antic_up", "DICE_L_antic_left",
    "DICE_L_antic_right", "DICE_LW_antic_up", "DICE_LW_antic_left", "DICE_LW_antic_right", "DICE_R_antic_up",
    "DICE_R_antic_left", "DICE_R_antic_right", "DICE_Rw_antic_Up", "DICE_Rw_antic_Left", "DICE_Rw_antic_Right",
    "DICE_B_Jump_Left", "DICE_B_jump_right", "DICE_L_jump_left", "DICE_L_jump_right", "DICE_LW_jump_left",
    "DICE_LW_jump_right", "DICE_R_jump_left", "DICE_R_jump_right", "DICE_Rw_Jump_Left", "DICE_Rw_jump_right",
    "DICE_attach_M", // its root motion = where a DICE jump catches the hold
    "DICE_L_step_off_ground", "DICE_LW_step_off_ground", "DICE_R_step_off_ground",
    "DICE_B_to_B_DownDiagR", "DICE_B_to_B_DownR", "DICE_B_to_B_Left", "DICE_B_to_B_Right", "DICE_B_to_B_Up",
    "DICE_B_to_B_UpDiagL", "DICE_B_to_B_UpDiagR", "DICE_B_to_L_DownDiagL", "DICE_B_to_L_DownDiagR",
    "DICE_B_to_L_DownR", "DICE_B_to_L_Right", "DICE_B_to_L_Up", "DICE_B_to_L_UpDiagL", "DICE_B_to_Lw_DownDiagL",
    "DICE_B_to_Lw_DownDiagR", "DICE_B_to_Lw_DownL", "DICE_B_to_Lw_DownR", "DICE_B_to_Lw_Left", "DICE_B_to_Lw_Right",
    "DICE_B_to_Lw_UpDiagL", "DICE_B_to_Lw_UpDiagR", "DICE_B_to_Lw_UpL", "DICE_B_to_Lw_UpR", "DICE_B_to_R_DownDiagL",
    "DICE_B_to_R_DownDiagR", "DICE_B_to_R_DownR", "DICE_B_to_R_Left", "DICE_B_to_R_Right", "DICE_B_to_R_UpDiagL",
    "DICE_B_to_R_UpDiagR", "DICE_B_to_Rw_DownL", "DICE_B_to_Rw_DownR", "DICE_B_to_Rw_Left", "DICE_B_to_Rw_Right",
    "DICE_B_to_Rw_UpL", "DICE_B_to_Rw_UpR", "DICE_L_to_B_DownDiagR", "DICE_L_to_B_DownR", "DICE_L_to_B_Left",
    "DICE_L_to_B_Right", "DICE_L_to_B_Up", "DICE_L_to_B_UpDiagL", "DICE_L_to_B_UpDiagR", "DICE_L_to_L_DownDiagL",
    "DICE_L_to_L_DownDiagR", "DICE_L_to_L_DownR", "DICE_L_to_L_Left", "DICE_L_to_L_Right", "DICE_L_to_L_Up",
    "DICE_L_to_L_UpDiagL", "DICE_L_to_L_UpDiagR", "DICE_L_to_LW_DownDiagR", "DICE_L_to_LW_DownL",
    "DICE_L_to_LW_DownR", "DICE_L_to_LW_Right", "DICE_L_to_LW_UpDiagL", "DICE_L_to_LW_UpDiagR", "DICE_L_to_LW_UpL",
    "DICE_L_to_LW_UpR", "DICE_L_to_R_DownDiagL", "DICE_L_to_R_DownDiagR", "DICE_L_to_R_DownR", "DICE_L_to_R_Left",
    "DICE_L_to_R_Right", "DICE_L_to_R_UpDiagL", "DICE_L_to_R_UpDiagR", "DICE_L_to_R_UpL", "DICE_L_to_Rw_DownDiagL",
    "DICE_L_to_Rw_DownDiagR", "DICE_L_to_Rw_DownL", "DICE_L_to_Rw_DownR", "DICE_L_to_Rw_Left", "DICE_L_to_Rw_Right",
    "DICE_L_to_Rw_UpDiagL", "DICE_L_to_Rw_UpDiagR", "DICE_L_to_Rw_UpL", "DICE_L_to_Rw_UpR", "DICE_Lw_to_B_DownDiagL",
    "DICE_Lw_to_B_DownDiagR", "DICE_Lw_to_B_DownL", "DICE_Lw_to_B_DownR", "DICE_Lw_to_B_Left", "DICE_Lw_to_B_Right",
    "DICE_Lw_to_B_UpDiagL", "DICE_Lw_to_B_UpDiagR", "DICE_Lw_to_B_UpL", "DICE_Lw_to_B_UpR", "DICE_LW_to_L_DownDiagL",
    "DICE_LW_to_L_DownDiagR", "DICE_LW_to_L_DownL", "DICE_LW_to_L_DownR", "DICE_LW_to_L_Left", "DICE_LW_to_L_Right",
    "DICE_LW_to_L_UpDiagL", "DICE_LW_to_L_UpDiagR", "DICE_LW_to_L_UpL", "DICE_LW_to_L_UpR",
    "DICE_LW_to_LW_DownDiagL", "DICE_LW_to_LW_DownR", "DICE_LW_to_LW_UpDiagR", "DICE_LW_to_LW_UpL",
    "DICE_LW_to_R_DownDiagL", "DICE_LW_to_R_DownDiagR", "DICE_LW_to_R_DownR", "DICE_LW_to_R_Left",
    "DICE_LW_to_R_Right", "DICE_LW_to_R_UpDiagL", "DICE_LW_to_R_UpL", "DICE_LW_to_R_UpR", "DICE_Lw_to_Rw_DownDiagL",
    "DICE_Lw_to_Rw_DownR", "DICE_Lw_to_Rw_Left", "DICE_Lw_to_Rw_UpDiagL", "DICE_Lw_to_Rw_UpDiagR",
    "DICE_Lw_to_Rw_UpL", "DICE_R_to_B_DownDiagL", "DICE_R_to_B_DownDiagR", "DICE_R_to_B_Left", "DICE_R_to_B_Right",
    "DICE_R_to_B_Up", "DICE_R_to_B_UpDiagL", "DICE_R_to_B_UpDiagR", "DICE_R_to_L_Down", "DICE_R_to_L_DownDiagL",
    "DICE_R_to_L_DownDiagR", "DICE_R_to_L_Left", "DICE_R_to_L_Right", "DICE_R_to_L_Up", "DICE_R_to_L_UpDiagL",
    "DICE_R_to_L_UpDiagR", "DICE_R_to_LW_DownDiagR", "DICE_R_to_LW_DownL", "DICE_R_to_LW_DownR", "DICE_R_to_LW_Left",
    "DICE_R_to_LW_Right", "DICE_R_to_LW_UpDiagL", "DICE_R_to_LW_UpL", "DICE_R_to_LW_UpR", "DICE_R_to_R_DownDiagL",
    "DICE_R_to_R_DownDiagR", "DICE_R_to_R_DownR", "DICE_R_to_R_Left", "DICE_R_to_R_Right", "DICE_R_to_R_UpDiagL",
    "DICE_R_to_R_UpDiagR", "DICE_R_to_R_UpL", "DICE_R_to_Rw_DownL", "DICE_R_to_Rw_DownR", "DICE_R_to_Rw_Left",
    "DICE_R_to_Rw_Right", "DICE_R_to_Rw_UpDiagR", "DICE_R_to_Rw_UpL", "DICE_R_to_Rw_UpR", "DICE_Rw_to_B_DownDiagR",
    "DICE_Rw_to_B_DownL", "DICE_Rw_to_B_DownR", "DICE_Rw_to_B_Left", "DICE_Rw_to_B_Right", "DICE_Rw_to_B_UpDiagL",
    "DICE_Rw_to_B_UpL", "DICE_Rw_to_B_UpR", "DICE_Rw_to_L_DownDiagL", "DICE_Rw_to_L_DownL", "DICE_Rw_to_L_UpR",
    "DICE_Rw_to_Lw_Down", "DICE_Rw_to_Lw_DownDiagL", "DICE_Rw_to_Lw_Right", "DICE_Rw_to_Lw_UpDiagR",
    "DICE_Rw_to_Lw_UpL", "DICE_Rw_to_R_DownDiagL", "DICE_Rw_to_R_DownDiagR", "DICE_Rw_to_R_DownL",
    "DICE_Rw_to_R_DownR", "DICE_Rw_to_R_Left", "DICE_Rw_to_R_Right", "DICE_Rw_to_R_UpDiagL", "DICE_Rw_to_R_UpDiagR",
    "DICE_Rw_to_R_UpL", "DICE_Rw_to_R_UpR", "DICE_Rw_to_Rw_DownL", "DICE_Rw_to_Rw_UpR",
    // grapple (Grapple.cpp)
    "grapple_rappel_free_jumpon", "grapple_rappel_idle", "grapple_rappel_free_swing_forward",
    "combat_runback", "grapple_rappel_ledge_runoff_back",
    "grapple_rappel_ledge_stepon", "grapple_rappel_free_wall_land_prepareL", "grapple_rappel_shuffle_right", "grapple_rappel_shuffle_left",
    "grapple_rappel_stop_left", "grapple_rappel_stop_right",
    "grapple_rappel_free_swing_backward", "grapple_rappel_free_ascend", "grapple_rappel_free_descend",
    "grapple_rappel_free_jumpoff", "grapple_rappel_jumpoff_left", "grapple_rappel_jumpoff_right", "grapple_rappel_jumpoff_back",
    "grapple_rappel_free_rotate_left", "grapple_rappel_free_rotate_right",
    "grapple_rappel_wall_land", "grapple_rappel_wall_land_left", "grapple_rappel_wall_land_right", "grapple_rappel_up",
    "grapple_rappel_up_left_45", "grapple_rappel_up_right_45", "grapple_rappel_down", "grapple_rappel_down_left_45",
    "grapple_rappel_down_right_45", "ng_ground_to_wallrun_left", "ng_ground_to_wallrun_right", "grapple_rappel_left",
    "grapple_rappel_right", "grapple_rappel_walk_left", "grapple_rappel_walk_right", "grapple_rappel_overhang_descend_begin",
    "grapple_rappel_overhang_descend", "grapple_rappel_free_overhang_ascend", "grapple_rappel_left_turn_right",
    "grapple_rappel_right_turn_left", "grapple_idle_lfoot", "grapple_idle_rfoot", "grapple_idle_turn", "reaction_grapple_fire_recoil",
    "combat_jumpf_takeoff", "combat_jumpf_inair_grapple_attached",
    "grapple_idle", "grapple_rappel_free_active_middle", "grapple_rappel_free_swing_forward_end", "grapple_rappel_free_swing_backward_end",
    "grapple_rappel_free_descend_start", "grapple_rappel_free_descend_stop", "grapple_rappel_free_ascend_stop",
    "grapple_rappel_free_jumpoff_swing_forward", "grapple_rappel_free_jumpoff_swing_backward",
    "grapple_rappel_free_jumpoff_swing_inair", "grapple_rappel_free_jumpoff_inair",
    // ladders / pillars / perches (Traverse.cpp)
    "ladder_attach_M", "ladder_attach_ground_bottom", "ladder_attach_ground_top", "ladder_idle", "ladder_climb_up",
    "ladder_climb_down", "ladder_detach_ground_top", "ladder_detach_ground_bottom", "ladder_detach_drop", "ladder_jump_back",
    "ladder_attach_air_bad", "ladder_bad_attach_recover",
    "ladder_jump_up", "ladder_jump_up_at_top", "ladder_idle_to_jump_up_prepare", "ladder_jump_up_prepare",
    "ladder_jump_up_prepare_to_idle", "ladder_jump_left", "ladder_jump_right", "ladder_jump_left_prepare",
    "ladder_jump_left_prepare_untargeted", "ladder_jump_right_prepare", "ladder_jump_right_prepare_untargeted",
    "ladder_idle_to_jump_back_antic", "ladder_jump_back_prepare", "ladder_jump_back_antic_to_idle", "ladder_reach_left",
    "ladder_reach_right", "ladder_settle_left", "ladder_settle_right",
    "pillar_attach_M", "pillar_attach_ground", "pillar_attach_perch", "pillar_idle", "pillar_climb_up", "pillar_climb_right",
    "pillar_slide_down_start", "pillar_slide_down", "pillar_slide_down_stop", "pillar_detach_perch", "pillar_detach_ground",
    "pillar_detach_drop", "pillar_jump_back", "pillar_jump_forward", "pillar_jump_right", "pillar_jump_back_45R", "perch_attach_air", "perch_attach_air_bad", "pillar_attach_air_bad", "perch_attach_ground", "perch_idle", "perch_jump_forward",
    "perch_jump_up", "perch_detach_drop", "perch_turn_right_45", "perch_turn_right_90", "perch_turn_right_180",
    "Wall_Hug_Idle", "Wall_Hug_Shimmy_Left", "Wall_Hug_Walk_Off", "Wall_Hug_Jump_Forward", // wall hug (Traverse.cpp)
    "Wall_Hug_jump_left", "Wall_hug_Jump_Up_Twist", "Wall_Hug_Shimmy_to_Concave_left_70", "Wall_Hug_Shimmy_to_Concave_left_90",
    "Wall_Hug_Shimmy_to_Concave_left_110", "Wall_Hug_Shimmy_to_Convex_left_70", "Wall_Hug_Shimmy_to_Convex_left_90",
    "Wall_Hug_Shimmy_to_Convex_left_110", "Wall_Hug_Drop_to_Water", "bbeam_somersault_forward",
    "Wall_Hug_attach_bad_loop", "Wall_Hug_attach_bad_recover", "Wall_Hug_attach_bad_fall", "bbeam_forced_saving_grab",
    "wall_jump_attach_air", "wall_jump_idle", "wall_jump_jump_back", "wall_jump_detach_fall", // chimney jumps (WallJump.cpp)
    "grapple_pull_up_light_begin", "grapple_pull_mid_light_begin", "grapple_pull_down_light_begin",
    "grapple_pull_up_heavy_begin", "grapple_pull_mid_heavy_begin", "grapple_pull_down_heavy_begin",
    "grapple_pull_up_light", "grapple_pull_mid_light", "grapple_pull_down_light",
    "grapple_pull_up_heavy", "grapple_pull_mid_heavy", "grapple_pull_down_heavy",
    // surface stroke and swim sprint (Player::swim)
    "swim_surface_sprint_forward", "swim_submerged_sprint", "swim_surface_exhausted", "swim_submerged_exhausted",
    "swim_surface_fast_forward",
    // under-water evasive dodges, swan dive (Player::swim, Player::tick Jump)
    "swim_submerged_dodge_forward", "swim_submerged_dodge_backward", "swim_submerged_dodge_side", "swim_submerged_dodge_up",
    "swim_submerged_dodge_down", "ng_inair_swan_stage1", "ng_inair_swan_stage2", "ng_inair_swan_stage3", "ng_swan_land",
    "swim_swan_land", "swim_land_swan_wading", "death_fall_swan",
    "swim_surface_idle_turn_90", "swim_surface_idle_turn_180", // turning on the spot at the surface
    "swim_submerged_idle_turn_90", // S1398, alignment for underwater interactions
};

Tuning defaultTuning() { return {}; } // values and provenance: Tuning in Game.hpp, docs/GAMEPLAY.md "Numbers"

void rigOutfit(AnimLibrary& lib, const cdc::Drm& drm) {
    std::vector<std::string> warnings;
    auto skeletons = anim::decodeSkeletons(drm, warnings);
    if (skeletons.empty()) throw std::runtime_error("outfit DRM: no skeleton");
    // The render model (lara.drm 2366) has the full skeleton; the other dtp Model is an empty placeholder.
    lib.skeleton = std::move(*std::max_element(skeletons.begin(), skeletons.end(), [](const auto& a, const auto& b) {
        return a.bones.size() < b.bones.size();
    }));
    // Hands (bones 55, 80: the last segment of each arm chain before the fingers) in the hang pose.
    if (const auto* c = lib.find("ledgeb_idle"))
        if (auto h = lib.handsAt(*c, 0)) lib.hangHandOffset = *h;
    if (const auto* c = lib.find("ledgeu_idle"))
        if (auto h = lib.handsAt(*c, 0)) lib.hangFreeHandOffset = *h;
    if (const auto* c = lib.find("HPole_idleHangPerp"))
        if (auto h = lib.handsAt(*c, 0)) lib.poleHandOffset = *h;
    if (const auto* c = lib.find("hpole_IdleHangPara"))
        if (auto h = lib.handsAt(*c, 0)) lib.poleParaHandOffset = *h;
    lib.hair = anim::decodeHair(drm, lib.skeleton);
    lib.bind = anim::bindPositions(lib.skeleton);
    lib.ragdoll = physics::loadRagdoll(drm);
    if (lib.ragdoll && std::ranges::any_of(lib.ragdoll->bones, [&](const physics::RagdollBone& b) {
            return size_t(b.segment) >= lib.bind.size() || size_t(b.endSegment) >= lib.bind.size();
        }))
        lib.ragdoll.reset();
}

AnimLibrary loadLaraAnims(const cdc::BigfileSet& bigfile, const std::string& outfit, bool allClips) {
    const std::string path = "pc-w\\" + outfit + ".drm";
    auto bytes = bigfile.read(path);
    if (!bytes) throw std::runtime_error(path + " not in bigfile");
    const cdc::Drm drm = cdc::parseDrm(std::move(*bytes));
    AnimLibrary lib;
    const auto loadClips = [&](const cdc::Drm& d, const std::vector<std::string_view>& names, const std::string& file,
                               const std::string& prefix) {
        const auto list = anim::animList(d);
        for (const auto name : names) {
            const auto e = std::find_if(list.begin(), list.end(), [&](const anim::AnimEntry& x) { return x.name == name; });
            if (e == list.end()) throw std::runtime_error(file + ": animation '" + std::string(name) + "' not in the list");
            const auto s = std::find_if(d.sections.begin(), d.sections.end(), [&](const cdc::Section& x) {
                return x.type == cdc::SectionType::Animation && x.id == e->animId;
            });
            if (s == d.sections.end()) throw std::runtime_error(file + ": no section for '" + std::string(name) + "'");
            lib.clips.emplace(prefix + std::string(name), anim::decodeClip(s->data));
        }
    };
    loadClips(drm, kLaraClipNames, path, "");
    loadClips(drm, kMeleeClipNames, path, ""); // close combat / carried objects (Melee.cpp)
    if (allClips) // the chart's requests name any clip of the list (pattern clips, kind-2 nodes' plays)
        for (const auto& e : anim::animList(drm)) {
            if (lib.clips.contains(e.name)) continue;
            for (const auto& s : drm.sections)
                if (s.type == cdc::SectionType::Animation && s.id == e.animId) {
                    lib.clips.emplace(e.name, anim::decodeClip(s.data));
                    break;
                }
        }
    { // her anim patterns, as script anim requests name them (World::tickFlinch)
        const auto list = anim::animList(drm);
        for (const auto& p : anim::animPatterns(drm)) {
            AnimLibrary::Pattern q{{}, p.rate, p.mode, p.blend, p.start, p.nextBlend};
            if (!p.anims.empty() && p.anims[0] < list.size() && lib.clips.contains(list[p.anims[0]].name)) q.clip = list[p.anims[0]].name;
            lib.patterns.push_back(std::move(q));
        }
    }
    // 0x716F30 Player_HandleAnimEvent commands 0x13/0x14 bracket the critical
    // section of a hold or ledge settle. Clip commands may be out of order.
    if (const auto base = formats::objectBaseSection(drm))
        for (const auto& [name, events] : clipEvents(drm, *base)) {
            if (!lib.clips.contains(name) ||
                (!name.starts_with("DICE_") && !name.starts_with("ledge") && !name.starts_with("Wall_Hug_Ledge_") &&
                 !name.starts_with("hpole_perch_to_top_run")))
                continue;
            bool starts = false;
            int frame = -1;
            for (const auto& e : events.commands) {
                if (e[0] == 0x13 && e[2] == 0) starts = true;
                if (e[0] == 0x14 && (frame < 0 || e[2] < frame)) frame = e[2];
            }
            if (starts && frame >= 0) lib.criticalEndFrames.emplace(name, uint16_t(frame));
        }
    if (auto t = loadMeleeTuning(bigfile)) lib.melee = *t;
    // Lara's weapon clips live in each weapon's DRM (they animate her skeleton); stats from its data.
    for (int i = 0; i < kWeaponCount; ++i) {
        const std::string object(weaponObject(Weapon(i))), file = "pc-w\\" + object + ".drm";
        auto gun = bigfile.read(file);
        if (!gun) throw std::runtime_error(file + " not in bigfile");
        loadClips(cdc::parseDrm(std::move(*gun)), weaponClipNames(Weapon(i)), file, object + ":");
        if (auto w = loadWeapon(bigfile, object)) lib.weapons[size_t(i)] = *w;
    }
    // The motorcycle: Lara's riding clips and the bike's tuning (Vehicle.cpp).
    if (auto bike = bigfile.read("pc-w\\motorcycle.drm")) {
        const cdc::Drm bd = cdc::parseDrm(std::move(*bike));
        loadClips(bd, kBikeClipNames, "pc-w\\motorcycle.drm", "motorcycle:");
        lib.bike = loadBikeTuning(bd);
    }
    if (auto t = loadGrappleTuning(bigfile)) lib.grapple = *t;
    if (auto t = loadAdrenalineTuning(bigfile)) lib.adrenaline = *t;
    if (auto t = loadIkTuning(bigfile)) lib.ik = *t;
    rigOutfit(lib, drm);
    for (const auto& m : physics::loadObjectPhysics(drm).hmarkers) { // weapon mounts (WeaponDef::hand / stow)
        const glm::quat q = glm::angleAxis(m.rot.x, vec3(1, 0, 0)) * glm::angleAxis(m.rot.y, vec3(0, 1, 0)) *
                            glm::angleAxis(m.rot.z, vec3(0, 0, 1));
        glm::mat4 frame = glm::mat4_cast(q);
        frame[3] = glm::vec4(m.pos, 1);
        lib.markers.emplace(m.id, std::pair{m.segment, frame});
    }
    // Sticky grenades: the throw clip lives in g_grenade_thrower.drm (it animates Lara); tuning from its + pr_grenade's data.
    if (auto g = bigfile.read("pc-w\\g_grenade_thrower.drm")) {
        loadClips(cdc::parseDrm(std::move(*g)), {"combat_grenade_Throw1"}, "pc-w\\g_grenade_thrower.drm", "g_grenade_thrower:");
        if (auto t = loadGrenadeTuning(bigfile)) lib.grenade = *t;
    }
    // The grapple's upper-body clips live in g_grapple.drm (they animate her skeleton; Player::grappleUpper).
    if (auto g = bigfile.read("pc-w\\g_grapple.drm"))
        loadClips(cdc::parseDrm(std::move(*g)), {"lara_equip", "lara_target0", "lara_target1", "lara_target2", "lara_target3", "lara_target4", "lara_target5", "lara_target6", "lara_target7", "lara_target8", "lara_idle0", "lara_idle1", "lara_idle2", "lara_idle3", "lara_idle4", "lara_idle5", "lara_idle6", "lara_idle7", "lara_idle8", "lara_unequip"}, "pc-w\\g_grapple.drm", "g_grapple:");
    if (auto d = loadDifficulty(bigfile)) lib.difficulty = *d;
    // Lara's switch clips live in the switch DRMs (they animate her skeleton); their animation ids are shared, so these
    // sources also cover the three eye wheels' shared lara_engage on fresh loads mid-turn.
    for (const char* object : {"ms_ei_switch_oneway_wall", "ar_ei_switch_oneway", "is_cheat_button", "ar_uo_rune_wall_switch",
                               "ms_ani_eye_puzzle_piece"})
        if (auto b = bigfile.read(std::string("pc-w\\") + object + ".drm")) {
            const cdc::Drm d = cdc::parseDrm(std::move(*b));
            for (const auto& e : anim::animList(d))
                if (e.name == "obj_pull_lever" || e.name == "obj_pull_fail" || e.name == "obj_pushbutton" ||
                    e.name == "interact" || e.name == "lara_engage")
                    for (const auto& s : d.sections)
                        if (s.type == cdc::SectionType::Animation && s.id == e.animId) {
                            lib.clips.emplace("use:" + std::to_string(e.animId), anim::decodeClip(s.data));
                            break;
                        }
        }
    if (const auto charts = chart::loadCharts(bigfile))
    {
        // The free running jump (S294) inherits its airborne capsule through S288 from S287.
        if (const auto* jump = charts->player.state(287))
            for (const auto& p : jump->props)
                if (p.id == 1301)
                    if (const auto b = charts->proxyBlock(p))
                        lib.runningJumpProxy = ProxyTarget::block(b->radius, b->cylinder, glm::make_vec3(b->offset), glm::make_vec3(b->euler));
        // Slide and hang jumps, wall rebound, pole releases, drop, rappel jumps, hand transfers and beam jumps.
        for (int id : {3, 7, 8, 9, 10, 12, 17, 28, 29, 30, 31, 32, 33, 34, 37, 44, 48, 53, 54, 55, 80, 81, 82, 83, 84, 86, 87, 90, 91, 102, 104}) {
            if (auto p = chart::decodeProfile(*charts, id)) {
                if (lib.traversalQueries.size() <= size_t(id)) lib.traversalQueries.resize(size_t(id) + 1);
                lib.traversalQueries[size_t(id)] = std::make_shared<const MarkupProfile>(std::move(*p));
            }
        }
        if (auto p = chart::decodeProfile(*charts, 45)) lib.holdGrab = std::make_shared<const MarkupProfile>(std::move(*p));
        if (auto p = chart::decodeProfile(*charts, 27)) lib.holdMove = std::make_shared<const MarkupProfile>(std::move(*p));
        lib.holdSideClamp = vec2(charts->data<float>(0xE50), charts->data<float>(0xE54));
        lib.braceRayH = float(charts->data<int16_t>(0x6E4)) - float(charts->data<int16_t>(0x252)), lib.braceRayBack = float(charts->data<int16_t>(0x6E6));
    }
    return lib;
}

// Wetsuit dive gear [O] (tru.exe under Wine): the player's hidden-group mask (+0x23C hiddenGroupMask | +0x240 hiddenGroupMask2) is 0xE03 | 2 on
// l1_seatop's boat at the chapter start (groups 1 face mask + regulator and 2 hidden; 3, the harness, drawn) and
// 0xE02 | 2 swimming in l7_arctic_sea (only 2 hidden). [I] swimming is what puts the mask on.
uint32_t World::laraHiddenGroups() const {
    const uint32_t m = script_.playerHiddenGroups();
    if (!outfit.starts_with("lara_wetsuit")) return m;
    return (m & ~3u) | (player_.state().water >= 0 ? 2u : 3u);
}

void World::setOutfitRig(const cdc::Drm& drm) {
    rigOutfit(anims_, drm); // in place: Player and AnimController keep referring to anims_
    updatePose(0, true);
}

uint32_t World::streamUnitId(const std::string& unit) const {
    for (const auto& u : units_)
        for (const auto& p : u.data.portals)
            if (p.toUnit == unit) return uint32_t(uint16_t(p.toStreamId));
    return 0;
}

World::World(collision::CollisionMesh col, AnimLibrary anims, Spawn spawn, Tuning tuning)
    : col_(std::move(col)), anims_(std::move(anims)), player_(col_, anims_, tuning) {
    startSpawn_ = spawn; // respawn target without units
    grenades = maxGrenades(); // [I] Lara carries the maximum (no grenade pickups in any unit)
    bindMultibody();
    bindUber();
    bindTerrain();
    bindLightHealth();
    bindFeedback();
    bindWeapons();
    bindMarkup();
    bindEnemies();
    bindWater();
    setTailoring(tailoring_);
    script_.setCameraNative([this](script::CameraRequest op, const std::string& unit, uint32_t index, uint32_t value) {
        return cameraNative(op, unit, index, value);
    });
    script_.setTimeNative([this](bool world, float target, float seconds) { setTimeScale(world, target, seconds); });
    script_.setStreamUnitId([this](const std::string& unit) { return streamUnitId(unit); });
    player_.spawn(spawn.pos, spawn.yaw);
    prev_ = player_.state();
    cam_.yaw = player_.state().yaw;
    updateCamera({}, 0);
    prevCam_ = cam_;
    updatePose(0, true);
}

std::vector<script::UnitRef> World::unitRefs() const {
    std::vector<script::UnitRef> refs;
    for (const auto& u : units_) refs.push_back({u.data.name, u.data.drm, u.offset});
    refs.insert(refs.end(), cinematicRefs_.begin(), cinematicRefs_.end());
    return refs;
}

void World::restoreEnemies(const nlohmann::json& j) {
    enemies_.restore(j);
    if (!units_.empty()) enemies_.setUnits(unitRefs());
    syncEnemyScripts(true);
}

void World::syncEnemyScripts(bool loading) {
    if (!script_.bigfile()) return;
    // A callback can request another birth. Iterating by index keeps the current actor valid
    // when the vector of unique_ptrs grows, and bounds the work to this update's births.
    const auto& actors = enemies_.all();
    const auto n = actors.size();
    for (size_t i = 0; i < n; ++i) {
        auto& e = *actors[i];
        if (e.unit.empty()) continue;
        const auto uid = e.generator ? e.uid() | script::Runtime::kGeneratedEnemy : e.uid();
        if (e.generator && !script_.find(uid))
            if (const auto* drm = objectDrm(e.type().name))
                script_.introduceEnemy(uid, *drm, e.unit, e.type().name, e.start().pos, e.start().yaw);
        if (loading) continue;
        if (e.generator && e.takeBirth()) script_.generatorBirth(e.generator, uid);
        if (e.takeDeath()) script_.instanceDeath(uid);
    }
}

void World::postGrappleContact() {
    const int32_t uid = player_.state().grappleContact();
    // 0x6C8434 passes the impact point to 0x6A35E0, not the aiming feature.
    if (const auto* rail = uberJoint(uid, uberModelJoint(uid)); rail && (rail->pairedSlider() || rail->onRail())) {
        const auto target = grappleTargetNow(uid);
        const auto& s = player_.state();
        vec3 from = player_.mountedOrigin();
        if (const auto hand = grappleMount(); hand && size_t(hand->first) < bones_.size())
            from = vec3(player_.modelMatrix(s.pos, s.yaw, s.pitch, s.roll) * bones_[hand->first] * hand->second[3]);
        const vec3 to = player_.state().grappleAnchor - from;
        if (target && glm::length(to) > 1.0f) {
            // pr_grapplinghook model 0 is a radius-10 sphere. 0x699450
            // places the anchor centre another 4.74075 out along the normal.
            float nearest = 1.0f;
            vec3 contact(0);
            for (size_t i = 0; i < colliders_.size(); ++i) {
                const auto& d = col_.dynamics[i];
                const int section = colliders_[i].section;
                if (d.id != uid || !d.shape || (section < 0 ? 0 : uberSectionModel(uid, section)) != target->model) continue;
                const auto inv = glm::inverse(d.transform);
                const auto hit = d.shape->sweepSphere(vec3(inv * glm::vec4(from, 1)), 10.0f, glm::mat3(inv) * to);
                if (!hit || hit->t >= nearest) continue;
                nearest = hit->t;
                contact = from + to * nearest + glm::mat3(d.transform) * hit->normal * 4.7407503f;
            }
            if (nearest < 1.0f) {
                const auto rotation = glm::mat3(grappleTargetMotion(uid, target->model));
                player_.pinMountedHook(contact, glm::transpose(rotation) * (contact - target->sight));
            }
        }
    }
    if (const auto* o = script_.find(uid); o && o->script) script_.call(uid, 46);
}

// PC generalbank DTP 47: action IDs polled by NtInput in gameplay scripts.
// Controls 10..13 test stick Y then X at ±0.1. PC Y is down, Actions Y is forward.
static uint64_t scriptHeldActions(const Actions& a) {
    const auto held = [](unsigned id, bool down) { return uint64_t(down) << id; };
    return held(1, a.move.y >= .1f) | held(2, a.move.y <= -.1f) | held(3, a.move.x <= -.1f) | held(4, a.move.x >= .1f) |
           held(7, a.light) | held(8, a.weapon) | held(11, a.interact) | held(12, a.grapple) | held(13, a.drop) |
           held(14, a.jump) | held(15, a.aim) | held(17, a.sprint) | held(23, a.recenter) | held(24, a.manualAim) |
           held(50, a.drop);
}

void World::tick(const Actions& input) {
    if (std::exchange(respawnDue_, false)) respawn(); // the death wipe ended last tick (Combat.cpp)
    joinStreams(false); // background neighbour loads due this tick (Stream.cpp)
    prev_ = player_.state();
    prevCam_ = cam_;
    // tru.exe's game loop (0x5DA1C0 GAMELOOP_DrawFrame dispatches; the ramps in 0x5DA230 GAMELOOP_UpdateTime): both time scales follow their ramps, then every
    // update's step is the frame's x timeScale x worldScale and Lara's own x timeScale only (0x7228E0 Lara_Update divides
    // worldScale back out). `dt` = Lara's step, `wdt` = the world's (enemies, objects, water); the camera and the input
    // clocks keep real time [I]. Scripts run on their own tick count: their waits are not scaled [U].
    const float real = float(kTickSeconds);
    tickTimeScales(real);
    const float dt = real * combat_.timeScale, wdt = dt * combat_.worldScale;
    // On the motorcycle the bike drives Lara (Vehicle.cpp); use and the grapple wait until she is off it. Weapons stay
    // live: she rides with a pistol / uzi out (Combat.cpp).
    const bool onBike = tickVehicles(input, dt);
    Actions a = input;
    if (onBike) a.move = vec2(0), a.jump = a.drop = a.interact = a.grapple = false;
    // An interaction clip plays out with the input locked (State::Use: a switch, a pickup, letting go of a block).
    // During the head shot's hosted clip the fire and lock inputs stay live (its aim window, Aim.cpp).
    if (player_.state().state == State::Use) {
        a.move = vec2(0), a.jump = a.drop = a.interact = a.grapple = a.draw = false;
        if (combat_.headShot < 0) a.fire = a.aim = false;
    }
    if (!onBike) meleeInput(a); // a close-combat move's input lock, the carried portable's keys, evasive moves (Melee.cpp)
    // The grapple (virtual button 1) on its press edge: throw at the target, or let go of the rope. tru.exe's keyboard
    // defaults bind Q to both it and Recenter Camera (virtual button 8): 0x487710 Input_SetDefaultBindings binds button i to key 0x80 + DirectInput
    // scan code, buttons 1 and 8 both 0x90 = 0x80 + DIK_Q, as the registry's Input list writes them ("1"="144",
    // "8"="144") [O]. A press that throws or releases the grapple does not also recenter [I: the shared key must not
    // swing the camera off the throw].
    // With the adrenaline meter latched and a locked enemy close by, the press starts the head shot instead (state chart
    // T1404 on input action 46 = the Grapple button, in the close-combat input group; Combat.cpp).
    const bool headShotPress = a.grapple && !grappleHeld_ && !fieldCamera_ && headShotAvailable();
    combat_.headShotRequest = headShotPress;
    const bool grapplePress = a.grapple && !grappleHeld_ && !fieldCamera_ && !headShotPress; // the field camera view takes no grapple
    const std::optional<GrappleTarget> grappleAt = grapplePress && !player_.state().grappleUid ? grappleTarget() : std::nullopt;
    const bool grappleActs = grapplePress && (player_.state().grappleUid || grappleAt);
    grappleHeld_ = a.grapple;
    grapplePress_ = {};
    if (grapplePress)
        grapplePress_.kind = player_.state().grappleUid ? GrapplePress::Release : grappleAt ? GrapplePress::Throw : GrapplePress::NoTarget,
        grapplePress_.uid = grappleAt ? grappleAt->uid : player_.state().grappleUid;
    // Recenter camera (virtual button 8, patch 1.1) [I: snaps the orbit behind her at the rest pitch; the orbit
    // reseeds from the new angles at its distance].
    if (input.recenter && !recenterHeld_ && !grappleActs && !fieldCamera_ && !splineCameraActive())
        cam_.yaw = player_.state().yaw, cam_.pitch = CameraState{}.pitch, grapplePress_.recentered = grapplePress;
    recenterHeld_ = input.recenter;
    // Field camera (virtual button 13 "Camera"; tru.exe LookAroundState, vtable 0x8842C0 g_vtbl_LookAroundState; viewfinder g_binoculars.drm
    // texture 649 with its zoom - / + marks): toggled on the press edge while she is on foot; she holds still and
    // the look input aims it (updateFieldCamera). [I] forward / back zoom; leaving the standing states ends it.
    {
        const State st = player_.state().state;
        const bool standing = !onBike && !health_.dead() && !splineCameraActive() &&
                              (st == State::Idle || st == State::Walk || st == State::Run || st == State::Stop || st == State::Turn);
        if (input.fieldCamera && !fieldCameraHeld_) {
            fieldCamera_ = !fieldCamera_ && standing;
            if (fieldCamera_) cam_.yaw = player_.state().yaw, cam_.pitch = 0, fieldZoom_ = 0;
            else cam_.pitch = CameraState{}.pitch;
        } else if (fieldCamera_ && !standing) {
            fieldCamera_ = false, cam_.pitch = CameraState{}.pitch;
        }
        fieldCameraHeld_ = input.fieldCamera;
        if (fieldCamera_) {
            fieldZoom_ = std::clamp(fieldZoom_ + a.move.y * dt, 0.0f, 1.0f); // full zoom in 1 s
            const vec2 look = a.look;
            a = Actions{}, a.look = look;
        }
    }
    // Stick is camera-relative (stickYaw: while swimming the view's, elsewhere the orbit's).
    const float stickYaw = this->stickYaw();
    const vec2 fwd(std::cos(stickYaw), std::sin(stickYaw)), right(std::sin(stickYaw), -std::cos(stickYaw));
    vec2 move = right * a.move.x + fwd * a.move.y;
    if (glm::length(move) > 1) move = glm::normalize(move);
    if (uberGrip_ != vec3(0)) move = vec2(0); // gripping a push / pull record: the stick moves the object (pushUberHandle)
    if (combat_.headShot >= 0) move = vec2(0); // the head shot move plays out (Combat.cpp)
    if (combat_.manualAim) a.walk = true, a.sprint = false; // [I] manual aim: she steps, she does not run
    // Control disabled by a script (larabase 56): reveal cameras, and scripted moments without one (l3_bedroom_hall plane
    // 4375 holds her for the second its floor takes to collapse).
    if (!script_.playerControl()) move = vec2(0);
    if (grappleActs) {
        if (player_.state().grappleUid) releaseGrapple(false);
        // A post's rope is tied at its feature (0x6FF040 Grapple_GetTargetPoint query 0xDE, 118 up ca_ei_grapple_post), not at its origin 4 under
        // the top of the floor it stands in, where every rope segment from it ran into that floor and no bend could form
        // [O: Wine, l4_temple post 4951: the rope leaves the post's top; I: the other named anchors keep their origin].
        else attachGrapple(grappleAt->kind == GrappleKind::Post || grappleAt->kind == GrappleKind::Mounted ? grappleAt->sight : grappleAt->pos,
                           grappleAt->uid, grappleAt->kind, grappleAt->rope),
             grapplePress_.attached = player_.state().grappleUid == grappleAt->uid;
    }
    // Freshly loaded units (a chapter start) get their scripted objects and colliders before Lara moves, so she
    // starts on l2_cliffclimb's yacht deck rather than in the sea under it.
    syncScriptUnits();
    if (!units_.empty() && std::exchange(bikeEntryDue_, false)) bikeEntry();
    if (script_.objects().size() != syncedObjects_ || col_.dynamics.size() != colliders_.size()) syncObjects();
    player_.setWaveSeconds(double(ticks_) * kTickSeconds);
    player_.setCamera(stickYaw, cam_.pitch);
    const auto playerStart = std::chrono::steady_clock::now();
    // What carries her as the tick begins (tru.exe 0x7027B0 Player_GetCarrierVelocity: her markup box's owner instance and the item's segment,
    // else the instance and segment she stands on) ...
    const auto freeFlight = [](State s) { return s == State::Jump || s == State::Fall; };
    struct { int markup = -1, dynamic = -1; int32_t id = 0; glm::mat4 frame{1}; bool held = false; } carrier;
    if (const State st = player_.state().state; !onBike && !freeFlight(st) && st != State::HangJump && st != State::WallJump) {
        if (const int m = player_.attachedMarkup(); m >= 0) {
            if (const auto f = objectMarkupFrame(m)) carrier.markup = m, carrier.frame = *f, carrier.held = true;
        } else if (const auto g = col_.groundProbe(player_.state().pos + vec3(0, 0, 20), 60); g && g->dynamic >= 0 && st != State::Block) {
            carrier.dynamic = g->dynamic, carrier.id = col_.dynamics[size_t(g->dynamic)].id;
            carrier.frame = col_.dynamics[size_t(g->dynamic)].transform, carrier.held = true;
        }
    }
    player_.setRopeSolids(&ropeSolids_);
    const auto& attached = player_.state();
    const auto mounted = attached.grappleUid && attached.grappleKind == GrappleKind::Mounted
                             ? grappleTargetNow(attached.grappleUid) : std::nullopt;
    const auto* rail = mounted ? uberJoint(mounted->uid, uberModelJoint(mounted->uid)) : nullptr;
    if (mounted) {
        const float frames = std::max(dt * 30.0f, 1e-6f);
        vec3 contact = mounted->sight;
        if (attached.grappleHitOffset != vec3(0))
            contact += glm::mat3(grappleTargetMotion(mounted->uid, mounted->model)) * attached.grappleHitOffset;
        const float speed = rail && rail->pairedSlider() ? std::abs(rail->v) :
                            glm::distance(contact, attached.grappleAnchor) / frames;
        // 0x6A3F20 and 0x7483D0 use segment 1 (+0x90 -> +0x70) at the start of the tick.
        const vec3 origin = boneWorld(1).value_or(attached.pos + vec3(0, 0, 400.0f));
        // 0x6A3F20 rejects pulling the body taking the reaction. Separate
        // sections of an uber object can share a UID but have different bodies.
        bool sameBody = false;
        if (carrier.id == mounted->uid && size_t(carrier.dynamic) < colliders_.size()) {
            const int section = colliders_[size_t(carrier.dynamic)].section;
            sameBody = (section < 0 ? 0 : uberSectionModel(mounted->uid, section)) == mounted->model;
        }
        player_.trackMounted(contact, origin, speed, mounted->pullable && !sameBody);
    }
    const bool throwing = attached.state == State::GrappleThrow;
    if (!onBike && !(driver_ && driver_->drive(*this, player_, move, a, dt))) player_.tick(move, a, dt);
    // 0x6CBF20 receives 0x103 on contact. 0x6A35E0 posts the attached
    // callback after creating the anchor. Cancelling a throw posts nothing.
    if (throwing && player_.state().grappleContact()) postGrappleContact();
    tickTimes.playerMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - playerStart).count();
    hingePull_.clear();
    if (player_.state().state != State::GrapplePull) pullT_ = 0;
    else if (uberGrappleOff(player_.state().grappleUid)) player_.releaseGrapple(false); // its state dropped the target (action 0x1A)
    else if (mounted && (!player_.mountedPullable() || applyGrappleStroke(*mounted, wdt))) pullT_ = 0;
    else if (a.interact) {
        if (const auto* target = script_.find(player_.state().grappleUid)) {
            // The window's trigger sends the lever commands. Holding Interact
            // below the window must neither start the motor nor detach the hook.
            if (script_.pollsRope(target->uid)) {
                pullT_ = 0;
            } else if (auto* slide = uberSlide(target->uid)) { // a body free on the floor (ca_pu_block_grapple): the rope drags it to her
                vec3 delta = player_.state().pos - (target->pos + slide->x);
                delta.z = 0;
                float brake = 0;
                for (size_t k = 0; k < 2; ++k)
                    if (slide->motor[k] && slide->speed[k] == 0 && slide->force[k] > 0) brake = std::max(brake, slide->force[k]);
                const PushDrive d = pushDrive(std::max(slide->mass, 1.0f), script_.pullStrength(), brake);
                if (const float distance = glm::length(delta); distance > 1.0f && d.speed > 0) // [I] braced pull speed 240 units/s,
                    slide->push = delta * (std::min(240.0f * float(dt), distance) / distance / float(dt) / 30.0f), slide->pushBound = d.impulse; // her push's impulse
            } else if (pullGrappled(a)) { // the rope drags the target's own joint (Objects.cpp)
            } else if (pullT_ < 1.0f && (pullT_ += dt) >= 1.0f) { // [I] a one-second heave runs the target's pull handler, then lets go
                if (script_.grapplePulled(target->uid)) lastPulled_ = target->uid;
                player_.releaseGrapple(false);
            }
        }
    }
    if (!units_.empty()) { // streaming world (src/game/Stream.cpp)
        crossPortals(prev_.pos, player_.state().pos);
        touchCheckpoints();
        recordReveal();
    }
    syncScriptUnits();
    if (!units_.empty()) { // bend_* plants (game/Bend.hpp) follow the loaded units, then sway and give way to Lara
        if (bendUnits_ != unitsVersion_) {
            std::vector<Bends::Unit> list;
            for (const auto& u : units_) list.push_back({u.data.name, u.offset, &u.data.bends, &u.data.wind});
            bends_.sync(list);
            bendUnits_ = unitsVersion_;
        }
        bends_.tick(player_.state().pos, prev_.pos);
    }
    // A gripped block moves once her grab clip is done (Player::grip). Where she cannot grip (swimming, in the air) or
    // without the clip (synthetic libraries) the stick moves it at once.
    Actions push = a;
    const bool grabbing = player_.state().state == State::Block ? !player_.gripping() : player_.canInteract();
    if (grabbing && anims_.find("obj_block_grab")) push.move = vec2(0);
    const auto scriptStart = std::chrono::steady_clock::now();
    script_.setTimeScale(combat_.timeScale * combat_.worldScale);
    // A climb-up clip seated on its ledge this tick sets her position (up to 148 down for the whole pull-up clip): that
    // is no motion, so it crosses no trigger plane [I] (else the pull-up out of l3_bedroom_hall's pit, ledge 969,
    // "falls" through kill plane 4379 that lies 231 under the ledge top).
    if (player_.takeReseat()) script_.playerJumped();
    // 0x5CD1B0 samples instance +0x20 before the player's update. Engagement still uses the current pose.
    script_.tick({player_.state().pos, a.interact, engagedUse(a.interact && !interactHeld_), player_.state().yaw, prev_.pos,
                  scriptHeldActions(input)});
    // g_grapple 6 -> 4 on leaving a wall. 0x6C5130 clears the target after the next script poll.
    releasingHook_ = prev_.state == State::GrappleRappel && prev_.grappleKind == GrappleKind::Mounted &&
                     !player_.state().grappleUid && uberRuntime_.contains(prev_.grappleUid) ? prev_.grappleUid : 0;
    tickTimes.scriptMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - scriptStart).count();
    if (const auto* o = script_.used() ? script_.find(script_.used()) : nullptr) useSwitchClip(*o);
    // The unit scripts' player-unit callbacks, after the script tick so that their events count for this tick.
    if (!units_.empty() && units_[current_].data.name != playerUnit_) {
        const std::string& now = units_[current_].data.name;
        script_.setPlayerUnit(streamUnitId(now), playerUnit_.empty() ? std::nullopt : std::optional<uint32_t>(streamUnitId(playerUnit_)));
        playerUnit_ = now;
    }
    bool placed = false; // put somewhere else this tick: her pose starts there, not blended from the one she left in
    if (const auto to = script_.takeTeleport(); to && !units_.empty()) // instance 26 on Lara: onto an object / its marker
        if (const auto* o = script_.find(to->first)) {
            placed = true;
            const std::string unit = o->unit; // `o` may move when the units change
            vec3 at = o->pos;
            float yaw = o->rot.z - kPi / 2; // intro heading as findSpawn: facing the frame's -Y
            if (const auto m = to->second >= 0 ? markerFrame(*o, to->second) : std::nullopt)
                at = vec3((*m)[3]), yaw = std::atan2(-(*m)[1].y, -(*m)[1].x);
            player_.spawn(at, yaw); // standing (ng_idle)
            cam_.yaw = yaw, cam_.pitch = CameraState{}.pitch, cameraCut_ = true; // the camera behind her [I]
            script_.playerJumped();
            for (size_t i = 0; i < units_.size(); ++i)
                if (units_[i].data.name == unit && i != current_) {
                    streamAround(i);
                    break;
                }
        }
    for (const auto& [uid, target, marker] : script_.takePlacements()) {
        if (bikes_.contains(uid)) {
            placeBike(uid, target, marker);
            continue;
        }
        // instance 26 (0x4A4140). The seal dispatcher moves the spiders to an
        // unscripted MarkerAnchor, whose Euler rotation and position come from
        // the intro (0x5BE0E0, 0x5BE060). Keep the current pose and health.
        if (marker >= 0) continue;
        const auto& actors = enemies_.all();
        const auto actor = std::find_if(actors.begin(), actors.end(), [&](const auto& e) { return e->uid() == uid; });
        if (actor == actors.end()) continue;
        for (const auto& u : units_) {
            const auto m = std::ranges::find(u.data.markers, target, &UnitData::IntroMarker::uid);
            if (m == u.data.markers.end()) continue;
            auto state = (*actor)->state();
            state.pos = m->pos + u.offset;
            state.yaw = m->rotation.z - kPi / 2;
            state.tilt = {m->rotation.x, m->rotation.y};
            state.leap = 0;
            (*actor)->restore(state);
            // Without dropping the old bodies, the next physics step would
            // pull the model back to its previous position. syncRagdolls
            // rebuilds active bodies at their new frame, without a fresh hit.
            if (state.ragdollPhase == 2) physics_.removeRagdoll(uid);
            break;
        }
    }
    for (const int32_t bike : script_.takeMounts()) mountBike(bike); // larabase 52 from a sleeping handler (l5: 0.6 s)
    const bool interactPress = a.interact && !interactHeld_;
    const int32_t heldBefore = held_;
    const size_t insertedBefore = inserted_.size();
    collectPickups(interactPress);
    carryPortables(interactPress && pickedUp_.empty());
    if (!onBike && melee_.move == MeleeState::Move::PickUp && player_.state().state == State::Melee) tickPortablePickup();
    tickFlinch(dt); // section 1 sees this tick's portable action and larabase 21 / 22 posts
    syncBikeObjects();
    pushUberJoints(push);
    tickObjects(wdt); // object collision + physics doors (Objects.cpp), before enemies and the camera query them
    if (const int32_t uid = player_.state().grappleUid; uid && player_.state().state == State::GrapplePull)
        for (const auto& e : script_.events())
            if (e.kind == script::EventKind::PlayerMessage && e.source == uid && e.target == 0x10D) { // 0x777C90 larabase 27
                lastPulled_ = uid;
                player_.releaseGrapple(false);
                break;
            }
    // ... gives her its velocity when this tick took her off it into free flight: her point through the carrier's
    // frame now x its inverse a frame ago (0x5D75B0 Instance_GetSegmentPointVelocity), added to her own velocity [O tru.exe: 0x7726D0 Player_LaunchFromJumpQuery adds it to the
    // launch velocity, 0x714630 Player_GetVelocityWithCarrier wherever her velocity is read]. Not to a leap aimed at markup: its flight is solved
    // to the target (the solver's input is 0x7694B0 JumpQuery_GetCarrierFrameVelocity's frame velocity [O]; the solved flight is ours [I]).
    if (carrier.held && freeFlight(player_.state().state) && !player_.state().jumpAimed) {
        std::optional<glm::mat4> now;
        if (carrier.markup >= 0) now = objectMarkupFrame(carrier.markup);
        else if (size_t(carrier.dynamic) < col_.dynamics.size() && col_.dynamics[size_t(carrier.dynamic)].id == carrier.id)
            now = col_.dynamics[size_t(carrier.dynamic)].transform;
        if (now && *now != carrier.frame && wdt > 1e-6f) {
            const vec3 p = player_.state().pos;
            const vec3 v = (vec3(*now * glm::inverse(carrier.frame) * glm::vec4(p, 1)) - p) / float(wdt);
            if (glm::length(v) < 6000.0f) player_.addVelocity(v); // [I] a carrier that jumped (removed, re-placed) gives none
        }
    }
    interactHeld_ = a.interact;
    // Close combat (Melee.cpp): an interact press that no pickup, portable, switch, block or handle took kicks / swings.
    if (!onBike)
        tickMelee(a, interactPress && pickedUp_.empty() && held_ == heldBefore && inserted_.size() == insertedBefore && !script_.used() &&
                         !uberHandle_.uid && uberGrip_ == vec3(0) && player_.state().state != State::GrapplePull, dt);
    vec3 carry{0};
    bool pushed = false; // she moved with what she grips this tick
    if (const auto* j = !uberPush_.uid ? nullptr : uberPush_.rigid ? rigidJoint(uberPush_.uid, 0, uberPush_.joint)
                                                                  : uberJoint(uberPush_.uid, uberPush_.joint)) { // she follows the pushed body
        const vec3 p = player_.state().pos;
        if (j->hinge) { // around its axis (calendar rings: World::pushUberHandle), on her floor
            const vec3 pivot = uberPush_.rigid ? j->pivot : uberJointPivot(uberPush_.uid, uberPush_.joint);
            const vec3 moved = vec3(glm::rotate(glm::mat4(1), j->x - uberPush_.before, j->axis) * glm::vec4(p - pivot, 1)) + pivot - p;
            carry += vec3(moved.x, moved.y, 0);
        } else {
            const vec3 axis = uberPush_.rigid ? j->axis : uberJointAxis(uberPush_.uid, uberPush_.joint);
            carry += axis * (j->x - uberPush_.before);
        }
    }
    if (const auto rt = uberPush3_.uid ? uberRuntime_.find(uberPush3_.uid) : uberRuntime_.end(); rt != uberRuntime_.end())
        if (const auto j = rt->second.joints3.find(uberPush3_.joint); j != rt->second.joints3.end()) { // ... on her floor
            // tru.exe drives a proxy body at her feet that is bound to the object's body and collides as she does
            // (0x73F4D0 PushPull_StateEnter "PushPull Proxy", 0x74AC00 PushPull_StateUpdate); ours drives the object's body, she follows it with her own
            // collision, and what she could not follow (a wall behind her on a pull) the body gives back [I].
            const vec3 moved = j->second.x - uberPush3_.before, want(moved.x, moved.y, 0);
            if (want != vec3(0) && player_.state().state == State::Block) {
                const vec3 from = player_.state().pos;
                player_.step(want, float(dt));
                const vec3 got = player_.state().pos - from;
                const float asked = glm::length(want), went = glm::dot(got, want) / asked;
                if (went < 0.75f * asked) j->second.x -= want * (1.0f - std::max(went, 0.0f) / asked), j->second.v.x = j->second.v.y = 0;
                pushed = true;
            }
        }
    if (carry != vec3(0)) { // Lara follows the joint she pushes / pulls
        auto s = player_.state();
        s.pos += carry;
        player_.restore(s);
        pushed = true;
    }
    if (!onBike) {
        // Her PushPull state's clips [I which set: lara.drm has two, requests 1450-1453 obj_block_* and 1454-1457 thor_*,
        // and the code picking one is not found]: the obj_block set on a body free on the floor whose
        // record asks for none of Thor's gear (the push blocks), the thor set on everything else (the gear's pillars, joints).
        const bool thor = uberHandle_.gear || (!uberHandle_.hold && uberHandle_.section >= 0);
        player_.grip(uberGrip_, pushed ? uberMoving_ : 0, thor);
    }
    if (!enemiesFrozen_ && script_.monsterControl()) // gamebase 30: held under a cutscene or a reveal (puppets)
        enemies_.tick(col_, {player_.state().pos, !health().dead(), player_.tuning().height, player_.tuning().radius, player_.state().water >= 0},
                      [this](float damage, vec3 from, int type) { damageLara(damage, from, type); }, wdt,
                      [this](const ai::Enemy& e) {
                          if (combat_.target == &e) combat_.target = nullptr, combat_.locked = false;
                          if (combat_.second == &e) combat_.second = nullptr;
                          for (auto& s : combat_.shots) if (s.target == &e) s.target = nullptr;
                          for (auto& g : grenades_) if (g.target == &e) g.target = nullptr;
                          rammed_.erase(&e);
                          script_.removeGenerated(e.uid() | script::Runtime::kGeneratedEnemy);
                      });
    else
        enemies_.hold();
    syncRagdolls(false); // bodies for this tick's starting ragdolls, so a save between ticks holds them
    updateCamera(a, real); // Camera.cpp: a playing spline camera, else the orbit camera
    if (std::exchange(cameraCut_, false)) prevCam_ = cam_; // a spline camera cuts in
    tickCombat(a, dt); // after the camera: free aim follows it
    if (!combat_.shots.empty()) enemies_.disturb(player_.state().pos); // her shots: disturbance message 0xBF (0x6FFFC0 Enemy_SendDisturbanceFromInstance)
    tickGadgets(a, dt); // flashlight, grenades (Gadgets.cpp)
    tickBlasts();       // born squibs' explosion records (Breakables.cpp): after tickGadgets cleared this tick's explosions
    syncEnemyScripts(); // post the instance callbacks before this tick can commit a checkpoint
    tickWaterStates(wdt); // scripted water levels (0x6C10D0 WaterVolume_Process), before Lara's breath reads the surface
    tickAir(dt);
    // Swimming soaks every region (tru.exe under Wine: mask 0x7F while she swims); out of the water the mask is clear
    // and she dries (Wetness::tick). Not behind a black screen fade: l1_seatop's chapter start drops her into the sea
    // for 12 ticks at 030_med_yacht's end before 997 puts her on the stern (tru.exe: dry on deck after its larabase 68).
    wetness_.water = player_.state().water >= 0 && script_.screenFade() < 1.0f ? 0x7F : 0;
    float rain = script_.weather().rainSoak();
    if (rain > 0 && player_.state().pos.z < float(precipitationHeight(player_.state().pos)) - 100.0f) rain = 0;
    wetness_.tick(dt * 30.0f, rain);
    water_.tick(*this, wdt); // after combat: this tick's shots make rings
    updatePose(dt, placed);
    // Swim markers can be on the current hand pose. On the insertion event the
    // portable leaves her hand before this update and keeps its last frame.
    if (held_ && player_.state().water >= 0)
        if (auto* held = const_cast<script::Object*>(script_.find(held_))) poseHeld(*held);
    updatePrompt(); // the interaction icon (Objects.cpp)
    rumble.tick(real), cameraShake.tick(real); // output only (Feedback.hpp): 0x4817B0 Rumble_Tick, 0x5F3390 CameraShake_TickAll
    ++ticks_;
    // Cinematic end handlers can activate a checkpoint and immediately leave for the frontend (8138 vt 60).
    // A new chapter gets its own first tick before its initial save.
    const int beforeEnd = chapter;
    if (!units_.empty()) checkLevelEnd();
    // The checkpoint save (tru.exe 0x5570F0 SAVE_SaveGame), taken between ticks as a save game is: a checkpoint activated or a
    // reward collected this tick, or none yet (the level start, 0x5D40C0 LEVEL_SpawnPlayerAtCheckpoint). Never of a dead Lara.
    if (!units_.empty() && chapter == beforeEnd) {
        // A hunt can start without an active intro (the Thai yacht's 3835 is dormant).
        // Refresh the saved level start on a find without activating an unborn checkpoint.
        const bool huntStartReward = treasureHunt && !checkpoint_ && !pendingCheckpoint_ &&
                                     std::ranges::any_of(pickedUp_, [](const auto& item) { return item.kind != PickupKind::HealthPack; });
        if ((pendingCheckpoint_ || huntStartReward || checkpointSave_.is_null()) && !health_.dead() && player_.state().state != State::Dead) {
            if (huntStartReward) ++autosaveRequests_;
            if (pendingCheckpoint_ && pendingCheckpoint_ != checkpoint_) {
                checkpoint_ = std::move(*pendingCheckpoint_);
                enemies_.checkpoint();
            }
            checkpointSave_ = serializeCheckpoint();
        }
        pendingCheckpoint_.reset();
        saveTarget_ = 0;
    }
}

// tru.exe does not draw Lara (body and gear; cut, not faded) while the gameplay camera is this near her, where she would
// fill the view. [O-runtime] Wine 2026-12-12, l1_seatop deck (YachtCabinCam fade-*, fd2-*, p2-*: the target distance
// +0x1320 or the camera point +0x90 / +0x150 written, 40 screenshots): level behind her head (463 over her root) drawn
// at 116 and 117, not at 114 and 115, going in and coming out; at her back (326..337 up) not at 93..97 out, drawn at
// 129; over her head (517..547 up) not at 51..52 out, drawn at 62..71. [I] the shape that fits those within the samples'
// ~5 units of heave: within 120 of the line from her root to 430 up it (her code in tru.exe not located; sideways and
// low angles not measured). The yacht cabin pulls a camera turned to face her in to 105..125 (ours 51..66).
bool World::cameraHidesLara() const {
    if (script_.playerHidden()) return true;
    if (!orbit_.valid) return false;
    const auto& s = player_.state();
    const vec3 up(player_.modelMatrix(s.pos, s.yaw, s.pitch, s.roll)[2]), d = cam_.position - s.pos;
    return glm::distance(d, up * std::clamp(glm::dot(d, up), 0.0f, 430.0f)) < 120.0f;
}

// Orbit camera (tru.exe's gameplay camera LaraCameraRewrite, vtable 0x85600C LaraCameraRewrite::vftable, *0xE80534 g_camera under Wine; update 0x602690 LaraCameraRewrite::Update).
// It orbits a pivot near Lara at the camera mode's distance, its yaw/pitch read back each tick from where it ended up
// (0x5FF320 LaraCamera_AnglesFromProposedPoint) relative to the moved pivot: whatever the collider swung it to stays, and as she moves it drags after her
// (a held sideways stick circles her round it; running off flattens a looked-down pitch: Wine trace -1.05 -> -0.47 in
// 1 s, no separate pitch return). The camera settings are DTP 0x14 (the global data +0x144 cameraSettingsId's id): distance +0x60
// 1264.22, return acceleration +0x70 returnAccel 1106.36, return speed cap +0x6C returnSpeedCap 4741.4, follow speed +0x74 followSpeed 3793.1, collider
// radius +0x68 colliderRadius 13.91; the mode list +0x148 cameraModeList (0x5F99F0 CameraModeList_FindEntryForMode / 0x5FF080 CameraModeList_ApplyCommands) picks per camera mode the focus record (command 10),
// the distance (2), yaw/pitch limits (7 / 8), pull-in only (15), force sets (0x10 / 1) and the 300 floor probe (0x13;
// defaults 0x601D30 LaraCamera_ApplyModeAndTriggers / 0x5FEE10 LaraCamera_ResetModeSettings). Not modelled [U]: the default yaw force set 11, level camera records (0x5FE800 CameraMarkup_GetCommandRecord
// resources, command 0x12), the freeze request 55 (no carry while frozen).
// Her displacement by what carried her this tick (`carrierMove`: tickObjects) carries the camera (docs/re/CAMERA.md §6).
void World::updateOrbitCamera(const Actions& a, float dt, vec3 carrierMove) {
    constexpr float kRadius = 13.91f;
    const Bike* bike = ridden();
    const PlayerState& s = player_.state();
    const CameraState last = cam_; // the camera the focus points' view / sight tests see (g_camera, last frame's)
    // Replays: the Wine harness's CAMFOLLOW (pinCamera) wrote +0x90 / +0x150 proposedPoint at the last frame's end from her position
    // then (prev_), after the chart read that frame's camera matrix; the distance state +0x1D4 distanceState and the angles' cache stay.
    if (cameraPin_ && orbit_.valid && !bike) {
        const CameraFollow& f = *cameraPin_;
        cam_.position = orbit_.desired = prev_.pos + vec3(-f.dx * f.dist, -f.dy * f.dist, f.height);
    }
    // Replays of an unpinned take (seedCamera): tru.exe's free camera at the key tick, as its history before the case
    // cannot be reproduced; the update then runs as in play.
    const bool seeded = cameraSeed_ && orbit_.valid && !bike && ticks_ == cameraSeed_->tick;
    if (seeded) cam_.position = orbit_.desired = cameraSeed_->pos;
    // Camera mode: the player's state machine requests it through CameraManager 0xE804F0 g_CameraManager's slot 17 (message 0x44E ->
    // 0x7683B0 PSCPF_RequestCameraMode -> 0x5E8210 CameraManager_RequestMode; Wine, hooked at 0x5E8210 while she acted: on foot, jumping and falling 1, free climb 4, ledge hang and
    // shimmy 11, surface swim 20, under water 19), and what its mode-list entry sets; a mode without command 10 / 2
    // gets the defaults (0x601D30 LaraCamera_ApplyModeAndTriggers: record 1, settings +0x60). Look pitch limits from command 8 (0x607A30 CameraLimit_FromCommandArgs: centre
    // (c + 90) deg from straight up, half-range r): look pitch within -c +- r. Ladders, perches, pillars, beams and
    // poles were not observed; their modes come from the settings' markup-type table +0x14C markupTypeTable (0x5F9960 CameraSettings_MarkupTypeHasMode: ladder 9 -> 10,
    // perch 13 -> 16, pillar 15 -> 17, balance beam 14 -> 3, pole 4 -> 9) [I]. Hanging on the grapple's rope: mode 7 (below).
    struct Mode {
        int id = 1;
        vec3 offset{0, 0, 142.23f}, zones{3.16f, 126.42f, 252.84f}; // focus record offset / dead zones
        float distance = 1264.22f;
        bool floorProbe = true;                                   // command 0x13
        float yawRange = 3.1415927f, pitchLo = -1.2f, pitchHi = 0.7f; // commands 7 / 8 ([I] our free on-foot pitch)
        bool pullIn = false;                                      // command 15: 0x5F0810 CameraCollider_PlainPullIn instead of the collider
        // Command 7's soft yaw limit (0x607A30 CameraLimit_FromCommandArgs: with its flag byte arg 4, +0x18 softYawLimit = arg 2 deg, +0x1C softYawLimitSpeed = arg 3 deg/s; without,
        // +0x18 = the range, +0x1C = 100000): 0x600200 LaraCamera_ProposePoint's 0x608560 CameraMode_ClampYawSoftLimit takes the proposed yaw beyond +0x18 back toward it by at
        // most +0x1C x dt per frame (after the hard clamp to the range). Mode list (camera DTP 0x14 +0x154 modeList, 25 entries):
        // modes 11 / 14 / 15, 21 / 22, 37 / 38 / 39, 10, 4, 47 carry {0, 90, 70, 25, 1}: soft 70 deg at 25 deg/s.
        float yawSoft = 3.1415927f, yawSoftSpeed = 0;
    } mode;
    const float k55 = glm::radians(55.0f), k90 = glm::radians(90.0f), kFree = mode.yawRange;
    const float k70 = glm::radians(70.0f), k25 = glm::radians(25.0f);
    const vec3 rec1 = mode.offset, zones = mode.zones;
    // The mode: legacy traversal picks it by her state class; when the chart drives her, by what its states ask for
    // (state property 1102 -> message 0x44E -> 0x7683B0 PSCPF_RequestCameraMode -> RequestMode 0x5E8210 CameraManager_RequestMode: the last request holds while a state
    // without the property runs) [O: traversal_states.json]. 53 / 56 / 57 take the mode of the markup she hangs on or
    // (56 / 57) stands on (0x5E7D70 Camera_GetHangMarkup / 0x5E7D40 Camera_GetStandMarkup -> 0x5E7DB0 Camera_MarkupMode: ledge 1 -> 11, ladder 9 -> 10, pillar 15 -> 17, perch 13 ->
    // 16, beam 14 -> 3, free-climb 16..20 -> 4, pole 4 / 6 -> 9, else 1).
    int want = 1;
    switch (s.state) {
    case State::Climb: want = 4; break;
    case State::Hang: case State::Shimmy: case State::DropToHang: case State::ClimbUp: want = 11; break; // [I] the last two
    case State::SwimSurface: case State::SwimTread: case State::SwimSplash: want = 20; break;
    case State::SwimUnder: case State::SwimDive: case State::Surfacing: case State::SwimDodge: want = 19; break;
    case State::Ladder: want = 10; break;
    case State::Perch: want = 16; break;
    case State::Pillar: want = 17; break;
    case State::Beam: want = 3; break;
    case State::PoleHang: want = 9; break;
    case State::GrappleSwing: // hanging on the rope, not roped on the ground nor jumping (the S383 / S397 subtrees ask for 7,
                              // property 1102; Wine chapel take: from S382 on, not in S752 / S753)
        if (!s.clip.starts_with("grapple_idle") && s.clip != "ng_walk" && s.clip != "ng_run" && !s.clip.starts_with("grapple_pull_") &&
            !s.clip.starts_with("combat_jumpf") && s.clip != "grapple_rappel_free_jumpon")
            want = 7;
        break;
    default: break;
    }
    if (const int r = driver_ ? driver_->cameraModeRequest() : -1; r >= 0) {
        const auto markupMode = [&](bool standing) {
            const int m = s.state == State::Climb ? s.climbHold : s.ledge;
            if (m < 0 || size_t(m) >= col_.markup.size()) return standing ? want : 1;
            switch (col_.markup[size_t(m)].type) {
            case 1: return 11;
            case 9: return 10;
            case 15: return 17;
            case 13: return 16;
            case 14: return 3;
            case 16: case 17: case 18: case 19: case 20: return 4;
            case 4: case 6: return 9;
            default: return 1;
            }
        };
        switch (r) {
        case 14: case 15: case 37: case 38: case 39: case 21: case 22: case 42: case 57: want = 11; break; // [I] 21 / 22 / 42 / 57 by 11's
        case 2: want = 1; break;
        case 53: want = markupMode(false); break;
        case 56: want = markupMode(true); break;
        case 1: case 3: case 4: case 7: case 9: case 10: case 11: case 16: case 17: case 19: case 20: want = r; break;
        default: break; // modes ours has no entry for (5, 6, 8, 18, 43, 46, 47) keep her state class's [U]
        }
    }
    switch (want) {
    case 4: mode = {4, {0, 0, 79.01f}, zones, 1264.22f, false, k90, -k55, k55, true, k70, k25}; break; // record 10
    // Hang states request mode 37 (shimmy and the idle hangs S434 / S436 / S443 / S446 / S447 / S506, state property 1102)
    // or 11 (S254 / S257..S260 / S452 / S505): one mode-list entry ({37, 39, 38} and {11, 15, 14} carry the same commands).
    case 11: mode = {11, {0, 63.21f, 316.06f}, zones, 1896.3f, false, k90, -k55, k55, true, k70, k25}; break; // record 8, distance 1896.3
    case 20: mode = {20, rec1, zones, 1264.22f, false, kFree, glm::radians(-70.0f), glm::radians(-10.0f)}; break; // command 8 (-40, 30)
    case 19: // record 41 (no dead zones), command 8 (-5, 80)
        mode = {19, vec3(0), vec3(0), 1264.22f, false, kFree, glm::radians(-85.0f), glm::radians(75.0f)}; break;
    case 10: mode = {10, rec1, zones, 1896.3f, false, k90, -k55, k55, true, k70, k25}; break; // distance 1896.3
    case 16: mode = {16, rec1, zones, 1264.22f, false, kFree, -1.2f, 0.7f, true}; break;
    case 17: mode = {17, rec1, zones, 1264.22f, false, kFree, -k55, k55, true}; break;
    case 3: mode = {3, rec1, zones, 1264.22f, true, kFree, -1.2f, 0.7f, true}; break;
    case 9: mode = {9, rec1, zones, 1264.22f, false, kFree, -1.2f, 0.7f, true}; break;
    // Hanging on the rope (mode list entry 7: pitch set 11, yaw set 9, focus / look records 48 / 49 = bone 108 + (0, 0, 158.03)
    // with no dead zones, command 15; no distance command: the reset's 1264.22, no 0x13 floor probe) [O-data: read under
    // Wine from the global camera data, camera +0x1320 = 1264.22, +0x1328 = 1, +0x1338 = 0]. tru.exe under Wine
    // (l3_chapel ring 4744, its own camera from the hang on): the camera stays 1264.2 from that point all through the
    // swing, behind her, as far as x -10820 at the stairhall door, never pulled in.
    case 7: mode = {7, {0, 0, 158.03f}, vec3(0), 1264.22f, false, kFree, -1.2f, 0.7f, true}; break;
    default: break; // mode 1: record 1, command 0x13
    }
    // Manual aim (player state S718 and its siblings request camera mode 23, state property 1102; mode list entry 20:
    // command 2 distance 632.11, command 10 focus record 22 = bone 108 + (0, 0, 158.03), dead zones 126.42 / 3.16 /
    // 252.84, follow speed 632.11; no limits, force sets or floor probe of its own) [O camera DTP 0x14 / 0x1E]. Its
    // second record (command 11: 35, z 221.24, no dead zones) is the look target ours does not model [U].
    if (combat_.manualAim) mode = {23, {0, 0, 158.03f}, {126.42f, 3.16f, 252.84f}, 632.11f, false, kFree, -1.2f, 0.7f};
    // Its force sets (the mode list's command 0x10 yaw set, 1 pitch set; without 0x10 the default yaw set settings
    // +0xE4 defaultYawSet = 11, without 1 none: 0x601D30 LaraCamera_ApplyModeAndTriggers -> 0x609C40 CameraForces_SwitchSet / 0x608D20 CamForceSet_SwitchSets) [O: camera DTP 0x14 +0x144 yawForceSets / +0x148 pitchForceSets].
    auto [yawSet, pitchSet] = [&]() -> std::pair<int, int> {
        switch (mode.id) {
        case 1: return {11, 4};
        case 23: return {11, -1};
        case 3: return {6, -1};
        case 4: case 11: return {15, -1};
        case 7: return {9, 11};
        case 9: return {4, -1};
        case 10: return {11, 16};
        case 16: return {5, 17};
        case 17: return {1, 16};
        default: return {11, -1}; // 19, 20
        }
    }();
    // Camera trigger volumes she is inside (tru.exe 0x5CD520 TriggerVolume_TestInstancesInside tests her root + 200 against each trigger instance and
    // reaches CameraManager 0x5F29A0 CameraManager::EnterTrigger on entering / 0x5F2A70 CameraManager::LeaveTrigger on leaving through its vtable slots 27 / 28, 0x5CD683 TriggerVolume_TestInstancesInside+0x163 /
    // 0x5CD6AE TriggerVolume_TestInstancesInside+0x18E: script::Object::inside is the same test) override what the mode set, in every mode of the gameplay
    // camera (not the bike's VehicleCamera): 0x601D30 LaraCamera_ApplyModeAndTriggers applies the mode list entry, the triggers with priority 0, the
    // mode records, then those with priority != 0 (and then the trigger list's vt+0x14 record, 0x601E91..0x601EAF LaraCamera_ApplyModeAndTriggers+0x161..+0x17F [U]),
    // through 0x6019D0 LaraCamera_ApplyCommandList
    // (0x18-byte commands, jump table 0x601CC0 LaraCamera_ApplyCommandList_JumpTable; docs/re/CAMERA.md §9 lists every command and its use in the game):
    // - 2 and 0xD set the distance +0x1320 targetDistance (0xD with byte +0xC also a cap +0x1340 distanceCap [U: its reader 0x6000EF LaraCamera_ApplyForcesAndDistance+0x5EF]);
    // - 0x17 / 0x18 an inline yaw / pitch force set {angle, speed, dir, count, forces} (0x609C40 CameraForces_SwitchSet on +0x8F8 yawForceSet / +0xDA0 pitchForceSet;
    //   strength = the product of its forces as the global sets', 1 without, 0x607B90 CameraForceSet_GetStrength);
    // - 0x15 clears +0x1338 rayProbeEnabled, the on-foot ray probe (0x600591 LaraCamera_ProposePoint+0x391);
    // - 0x19 / 0x1B and 0x1A / 0x1C add (x, y, z) to the focus and look trackers (+0x3B0 focusTracker / +0x620 lookTracker +0x20 offset, 0x5FE730 Vector3_ToVector4 ->
    //   0x608280 CameraTracker_SetOffset), 0x1B / 0x1C blending over arg 3 seconds when byte arg 4 is set (0x608200 CameraTracker_SetBlendTime). Every offset in the game is
    //   (0, 0, z): added in the world frame [I: frame of x / y]. The camera orbits the focus and looks at the look
    //   point (0x6009C0 LaraCamera_UpdateLookDirection: +0x160 lookVector = look point - camera; 0x600B20 OrbitCamera_UpdateFocusDistance: +0x1D4 distanceState = |camera - focus|);
    // - 0x12 points at a level camera record of the volume's unit (as a markup's, below).
    // Wine, l2_cliffclimb yacht deck: one trigger (3852) in CameraManager +0x8C activeTriggers, priority 1, commands {0xD 948.17},
    // {0x18 5 deg, 250 deg/s, no forces}, {0x1C (0, 0, -79.01)}; the camera at 948.2 with camera - pivot z -82.6
    // (-948.2 sin 5 deg) and the look tracker +0x20 = (0, 0, -79.01): its look vector +0x160 0.22 deg up, at the pivot
    // less 79.01 (OU-CAM-005).
    // - 1 sets the pitch force set by id (0x5F98E0 CameraData_GetPitchForceSet: global data +0x168 pitchSets, as the mode lists' sets);
    // - 3 / 4 (by id: global data +0x170 yawOverrides / +0x174 pitchOverrides, 12-byte records) and 5 / 6 (inline {angle, speed, hold}) set the yaw /
    //   pitch override (0x609F10 CameraAngleOverride_Set on +0x1248 yawOverride / +0x1278 pitchOverride, below);
    // - 7 / 8 the yaw / pitch look limits {centre, range} (0x609C00 CameraLimits_SetTarget -> 0x607A30 CameraLimit_FromCommandArgs, as the mode lists' 7 / 8);
    // - 0xC asks for a cut (0x6019D0 LaraCamera_ApplyCommandList sets flag byte +0xD; 0x601D30 LaraCamera_ApplyModeAndTriggers then ends in 0x6017D0 LaraCamera_Cut, below);
    // - 0x14 flags focus point `id` of her unit (0x6019D0 LaraCamera_ApplyCommandList: the camera target's unit, +0x1CC -> +0xE0; 0x5ED2D0 FocusPoint_SetTriggerFlag sets 0x20 on
    //   unit data +0x204 focusPoints record +0xFC flags) until 0x601D30 LaraCamera_ApplyModeAndTriggers runs again (its 0x5FEE10 LaraCamera_ResetModeSettings -> 0x5F1480 FocusPoint_ClearTriggerFlags clears every flag first), so
    //   while she is inside: the focus-point blend gathers it (updateFocusPoints);
    // - 9 stores +0x133C modeListValue (as a mode list's 9, 0x5FF27D CameraModeList_ApplyCommands+0x1FD), which the per-frame update 0x602690 LaraCameraRewrite::Update hands to the object at +0x2800
    //   (its +0x5C) while +0x2814 splineActive is set (2 with mode 6: a spline path, 0x5F1EF0 CameraPath_GetPosition) [U: that object]; no volume of the 82
    //   units carries it (ScriptRealData.CameraTriggerCommandSurvey), so a trigger 9 never happens: nothing to model;
    // - 0x16 is the LaraCombatCamera's distance cap (0x6019D0 LaraCamera_ApplyCommandList skips it; 0x603190 LaraCombatCamera_ApplyTriggerDistance / 0x603150 LaraCombatCamera_ApplyTriggerDistanceCap copy it into that camera's
    //   +0x14C, 0x603C40 LaraCombatCamera_GetCappedDistance returns min(its own distance, +0x14C)): ours has no LaraCombatCamera (combat aim = mode 23), so it
    //   stays unmodelled [U].
    // 0x601D30 LaraCamera_ApplyModeAndTriggers runs when the mode or the active trigger list changes (enter / leave, 0x5F29A0 CameraManager::EnterTrigger / 0x5F2A70 CameraManager::LeaveTrigger; the mode, 0x6020E0 LaraCameraRewrite_SetMode),
    // not every frame: the sets, overrides and limits are (re)set then. An override no trigger sets is switched off there
    // (0x608F10 CameraOverride_SwitchOff). tru.exe's active trigger list holds at most 4 (0x5E85B9 CameraManager_AddActiveTrigger+0x9); ours takes every volume she is in [U: which
    // a fifth displaces].
    constexpr int kInlineSet = 1000;
    const script::Object* recordVolume = nullptr; // the last 0x12 of a priority-0 / priority-1 trigger
    const script::Object::CameraCommand* recordCommand = nullptr;
    bool recordLate = false;
    vec3 pivotAdd(0), lookAdd(0);
    // 0x608280 CameraTracker_SetOffset restarts the tracker's blend clock (+0x250) when the offset changes by more than 1, so a 0x19 / 0x1A
    // offset blends in and out over the tracker's blend time (+0x260; 0x1B / 0x1C set it first, 0x608200 CameraTracker_SetBlendTime). 0.5 s is
    // [I] the settings' focus blend time: tru.exe under Wine 2026-12-12 on the l1_seatop yacht, volume 1798 {0x19, 0x1A (0, 0, -94.82)}:
    // pivot - root 456.9 -> 362 over ~0.6 s walking in, 353 -> 431 over ~0.6 s walking out (YachtCabinCam walk1 / walkout1).
    constexpr float kOffsetBlend = 0.5f;
    float pivotTime = kOffsetBlend, lookTime = kOffsetBlend;
    const float* yawOverride = nullptr; // the override record a trigger sets ({angle deg, speed deg/s, hold s}), if any
    const float* pitchOverride = nullptr;
    // The active triggers in CameraManager +0x8C activeTriggers order: entering appends (0x5E85B0 CameraManager_AddActiveTrigger), leaving moves the last entry into the
    // freed slot (0x5F2A70 CameraManager::LeaveTrigger: rep movs of entry count - 1); 0x601D30 LaraCamera_ApplyModeAndTriggers applies them in that order, so of two overlapping
    // volumes the one entered later wins (Wine: 4468 entered inside 4476 sets the distance, 790.1). Only volumes with a
    // camera block enter it (0x5E7BF0 CameraBlock_IsValid).
    std::vector<int32_t> active(orbit_.triggers.empty() ? orbit_.triggers.end() : orbit_.triggers.begin() + 1, orbit_.triggers.end());
    const auto isActive = [&](const script::Object* o) {
        return !bike && o && o->kind == script::Kind::Volume && o->inside && !o->dead && !o->camera.empty();
    };
    for (size_t i = 0; i < active.size();)
        if (isActive(script_.find(active[i]))) ++i;
        else active[i] = active.back(), active.pop_back();
    for (const auto& o : script_.objects())
        if (isActive(&o) && std::ranges::find(active, o.uid) == active.end()) active.push_back(o.uid);
    static const std::map<uint8_t, std::vector<int>> kMarkupModes = {{1, {11, 14, 15, 42, 37, 38, 39, 21, 22}}, {14, {3, 43}},
        {9, {10}}, {13, {16}}, {15, {17}}, {4, {9, 3}}, {16, {4}}, {17, {4}}, {18, {4}}, {19, {4}}, {20, {4}}};
    const int on = s.state == State::Climb ? s.climbHold : s.ledge;
    const collision::Markup* onMarkup = on >= 0 && size_t(on) < col_.markup.size() ? &col_.markup[size_t(on)] : nullptr;
    // The markup she is on carries a command block applied as a mode record (0x601D30 LaraCamera_ApplyModeAndTriggers: 0x5FE800 CameraMarkup_GetCommandRecord -> +0x1348 modeRecordA, after the
    // priority-0 triggers and before the others) when the settings' markup-type table lists the camera mode for its type
    // (0x5F9960 CameraSettings_MarkupTypeHasMode, kMarkupModes) [O decomp]. Its 0x12 is the level record below (onMarkup->camera).
    const collision::Markup* blockMarkup = nullptr;
    if (onMarkup && !bike && !onMarkup->cameraCommands.empty())
        if (const auto g = kMarkupModes.find(onMarkup->type); g != kMarkupModes.end() && std::ranges::find(g->second, mode.id) != g->second.end())
            blockMarkup = onMarkup;
    std::vector<int32_t> triggers{mode.id};
    triggers.insert(triggers.end(), active.begin(), active.end());
    if (blockMarkup) triggers.push_back(-1000 - on); // 0x601D30 LaraCamera_ApplyModeAndTriggers runs again when the block changes
    const auto inlineSet = [](OrbitState::InlineSet& set, const auto& c) {
        set.angle = c.arg[0], set.speed = c.arg[1], set.dir = uint8_t(std::bit_cast<uint32_t>(c.arg[2]));
        set.count = uint8_t(std::min<size_t>(c.forces.size(), 2));
        for (size_t i = 0; i < set.count; ++i) set.force[i] = {uint8_t(c.forces[i].type), c.forces[i].k, c.forces[i].curve};
    };
    bool cutAsked = false;      // a 0xC
    std::vector<int> focusIds;  // the focus points 0x14 flags
    // One command of a block (0x6019D0 LaraCamera_ApplyCommandList, jump table 0x601CC0 LaraCamera_ApplyCommandList_JumpTable); `o` the volume it came from (null: a markup's block).
    const auto apply = [&](const auto& c, const script::Object* o, bool late) {
        const uint32_t id = std::bit_cast<uint32_t>(c.arg[0]);
        switch (c.command) {
        case 1: pitchSet = int(id); break;
        case 3: yawOverride = camOverride(kYawOverrides, std::size(kYawOverrides), id); break;
        case 4: pitchOverride = camOverride(kPitchOverrides, std::size(kPitchOverrides), id); break;
        case 5: yawOverride = c.arg; break;
        case 6: pitchOverride = c.arg; break;
        case 7: // centre c.arg[0] 0 (behind her) in its one use; soft limit with the flag byte (0x607A30 CameraLimit_FromCommandArgs)
            mode.yawRange = glm::radians(c.arg[1]);
            if (std::bit_cast<uint32_t>(c.arg[4]) & 0xFF) mode.yawSoft = glm::radians(c.arg[2]), mode.yawSoftSpeed = glm::radians(c.arg[3]);
            else mode.yawSoft = mode.yawRange, mode.yawSoftSpeed = 0;
            break;
        case 8: mode.pitchLo = glm::radians(c.arg[0] - c.arg[1]), mode.pitchHi = glm::radians(c.arg[0] + c.arg[1]); break;
        case 2: case 0xD: mode.distance = c.arg[0]; break;
        case 0x15: mode.floorProbe = false; break;
        case 0x17: inlineSet(orbit_.yawInline, c), yawSet = kInlineSet; break;
        case 0x18: inlineSet(orbit_.pitchInline, c), pitchSet = kInlineSet; break;
        case 0x19: case 0x1B:
            pivotAdd = {c.arg[0], c.arg[1], c.arg[2]};
            pivotTime = c.command == 0x1B && std::bit_cast<uint32_t>(c.arg[4]) & 0xFF ? c.arg[3] : kOffsetBlend;
            break;
        case 0x1A: case 0x1C:
            lookAdd = {c.arg[0], c.arg[1], c.arg[2]};
            lookTime = c.command == 0x1C && std::bit_cast<uint32_t>(c.arg[4]) & 0xFF ? c.arg[3] : kOffsetBlend;
            break;
        case 0x12:
            if constexpr (requires { c.record; })
                if (o) recordVolume = o, recordCommand = &c, recordLate = late;
            break;
        case 0xC: cutAsked = true; break;
        case 0x14:
            if (id != 0xFFFFFFFFu) focusIds.push_back(int(id));
            break;
        default: break;
        }
    };
    for (const bool late : {false, true}) {
        for (const int32_t uid : active)
            if (const script::Object& o = *script_.find(uid); o.cameraLate == late)
                for (const auto& c : o.camera) apply(c, &o, late);
        if (!late && blockMarkup)
            for (const auto& c : blockMarkup->cameraCommands) apply(c, nullptr, false);
    }
    for (auto [add, to, time] : {std::tuple{&orbit_.pivotAdd, pivotAdd, pivotTime}, std::tuple{&orbit_.lookAdd, lookAdd, lookTime}}) {
        if (to != add->to) add->from = add->now(), add->to = to, add->t = 0, add->time = time;
        add->t += dt;
    }
    // Overrides (+0x1248 yawOverride yaw / +0x1278 pitchOverride pitch): 0x609F10 CameraAngleOverride_Set sets one (null: 0x608F10 CameraOverride_SwitchOff switches it off) after taking what the
    // last had got to (cur += (tgt - cur) x min(1, 4 x clock)), and zeroes its clock and time; 0x607CA0 CameraOverride_SetClockBlended puts the clock at
    // 0.25 (a cut 0x6017D0 LaraCamera_Cut, look input, a level record 0x5FFA1F LaraCamera_UpdateLevelRecordOverrides+0xEF, reaching the target). Wine 2026-11-19 (w2/CamRest8/
    // fast.py, l3_main_bedroom: walking into 4468 {2 790.14}, {4 id 9 = (-5, 1500, 0)} inside 4476 {0x18 -10 1000}):
    // +0x1278 after entering = cur (0.198, 3.493, 0) = id 9's target x 0.133 (two frames of clock), tgt 0, clock 0.25,
    // time 0.017: the pitch turned the 5 deg from -10 up to -5 in two frames (1.7 + 3.3 deg as the speed blends in),
    // switched itself off (hold 0), and 4476's pitch set took it back to -10. Leaving reset both clocks (0.05 a frame later).
    const auto setOverride = [](OrbitState::Override& o, const float* r) {
        const float f = std::min(1.0f, o.clock * 4.0f);
        for (int i = 0; i < 3; ++i) o.cur[i] += (o.tgt[i] - o.cur[i]) * f;
        o.tgt[0] = r ? glm::radians(r[0] + 90.0f) : 0.0f, o.tgt[1] = r ? glm::radians(r[1]) : 0.0f, o.tgt[2] = r ? r[2] : 0.0f;
        o.clock = 0, o.time = 0;
    };
    const auto switchOverrideOff = [&](OrbitState::Override& o) { setOverride(o, nullptr), o.clock = 0.25f; }; // 0x608F10 CameraOverride_SwitchOff + 0x607CA0 CameraOverride_SetClockBlended
    // Look input (0x5FFD18 LaraCamera_ApplyForcesAndDistance+0x218) switches both off while either is on; so does a level record while it applies (0x5FF930 LaraCamera_UpdateLevelRecordOverrides ->
    // 0x5FFA1F LaraCamera_UpdateLevelRecordOverrides+0xEF, every frame).
    if (((a.look.x != 0 || a.look.y != 0) && (orbit_.yawOverride.active() || orbit_.pitchOverride.active())) || orbit_.hintMarkup != -1)
        switchOverrideOff(orbit_.yawOverride), switchOverrideOff(orbit_.pitchOverride);
    // 0x601D30 LaraCamera_ApplyModeAndTriggers ran: the mode or the list of active triggers changed.
    bool cut = false;
    if (triggers != orbit_.triggers) {
        orbit_.triggers = std::move(triggers);
        setOverride(orbit_.yawOverride, yawOverride);
        setOverride(orbit_.pitchOverride, pitchOverride);
        orbit_.focusFlags.clear(); // 0x5FEE10 LaraCamera_ResetModeSettings -> 0x5F1480 FocusPoint_ClearTriggerFlags, then the triggers' 0x14 (0x5ED2D0 FocusPoint_SetTriggerFlag)
        if (!units_.empty())
            for (const int id : focusIds) orbit_.focusFlags.push_back({units_[current_].data.name, id});
        cut = cutAsked;
    }
    // Their clocks run at 1 x dt up to 0.25 every frame, on or off (Wine: +0x1294 pitchOverrideClock written to 0 climbs 0.067 / 0.117 /
    // 0.183 / 0.25 at 65 ms reads; the writer is not among the absolute-offset uses of +0x1264 yawOverrideClock / +0x1294).
    for (auto* o : {&orbit_.yawOverride, &orbit_.pitchOverride}) o->clock = std::min(0.25f, o->clock + dt);
    const auto inlineForceSet = [](const OrbitState::InlineSet& s) {
        CamForceSet set{kInlineSet, s.angle, s.speed, s.dir, s.count, {}};
        for (int i = 0; i < s.count; ++i) set.force[i] = {s.force[i].type, s.force[i].k, s.force[i].curve.data()};
        return set;
    };
    const CamForceSet inlineYaw = inlineForceSet(orbit_.yawInline), inlinePitch = inlineForceSet(orbit_.pitchInline);
    const auto findSet = [&](const CamForceSet* sets, size_t n, int id) {
        return id != kInlineSet ? camForceSet(sets, n, id) : sets == kYawSets ? &inlineYaw : &inlinePitch;
    };
    // A new mode's focus record blends in over 0.5 s (settings +0x78 focusBlendTime via 0x608200 CameraTracker_SetBlendTime; 0x609830 CameraFocus_Update lerps the records) and its
    // limits over 0.25 s (0x609C00 CameraLimits_SetTarget / 0x608F10 CameraOverride_SwitchOff: x 4 per second).
    // Its force sets switch with it (0x609C40 CameraForces_SwitchSet / 0x608D20 CamForceSet_SwitchSets): the old set B becomes set A, blended to where the last
    // switch had got (target angle and speed lerped by min(1, 4 x its clock)), the new set B starts with side sign 0.
    // So does a set a trigger brings or takes away [I: only that controller].
    const auto switchForces = [&](OrbitState::Forces& c, const CamForceSet* sets, size_t n, int id) {
        const float f = std::min(1.0f, c.blend * 4.0f);
        const CamForceSet* b = findSet(sets, n, c.set);
        c.fromBase += f * ((b ? glm::radians(b->angle + 90.0f) : 0.0f) - c.fromBase);
        c.fromSpeed += f * ((b ? glm::radians(b->speed) : 0.0f) - c.fromSpeed);
        c.fromSign = c.sign, c.fromSet = c.set, c.set = id, c.sign = 0, c.blend = 0;
    };
    // A trigger's limits (7 / 8, 0x609C00 CameraLimits_SetTarget) blend in from where the limits are over 0.25 s as the mode's do.
    const vec3 limitTo(mode.yawRange, mode.pitchLo, mode.pitchHi);
    if (mode.id != orbit_.mode) {
        orbit_.from = orbit_.now, orbit_.mode = mode.id, orbit_.modeTime = 0, orbit_.limitTime = 0;
        switchForces(orbit_.yawForce, kYawSets, std::size(kYawSets), yawSet);
        switchForces(orbit_.pitchForce, kPitchSets, std::size(kPitchSets), pitchSet);
    } else {
        if (yawSet != orbit_.yawForce.set) switchForces(orbit_.yawForce, kYawSets, std::size(kYawSets), yawSet);
        if (pitchSet != orbit_.pitchForce.set) switchForces(orbit_.pitchForce, kPitchSets, std::size(kPitchSets), pitchSet);
        if (limitTo != orbit_.limitTo && orbit_.limitTo.z >= orbit_.limitTo.y) {
            orbit_.from.yawRange = orbit_.now.yawRange, orbit_.from.pitchLo = orbit_.now.pitchLo, orbit_.from.pitchHi = orbit_.now.pitchHi;
            orbit_.limitTime = 0;
        }
    }
    orbit_.limitTo = limitTo;
    // A cut (0xC: 0x601D30 LaraCamera_ApplyModeAndTriggers ends in 0x6017D0 LaraCamera_Cut): both trackers jump to their goals with their record / offset blends done
    // (0x6084A0 CameraTracker_SnapToGoal(1): +0x250 recordBlend = +0x260 recordBlendGoal, focus = goal), the override clocks go to 0.25 (0x607CA0 CameraOverride_SetClockBlended), the force switches end with
    // her move history refilled (0x607C00 CameraForceSet_FinishSwitch), and the camera is put at the target distance +0x1320 targetDistance at the angles the
    // active override (+0x1258 yawOverrideAngle / +0x1288 pitchOverrideAngle) else the force set B (0x5FA440 CameraForceSet_HasSpeed: speed set; 0x608980 CameraForceSet_GetBlendedTarget at a full switch: its
    // signed target, behind her for a dir set with side 0) else 90 deg give, in the pivot frame +0xD0 type4Camera [I: her heading frame,
    // as the force sets' angles: behind her, level]
    // (0x5E0C20 Vector_FromSpherical -> 0x435220 Vector_TransformByMatrix -> +0x150 proposedPosition = +0x90 position); with a level camera record at its point (+0x12B0 recordActive; below).
    float cutYaw = 0, cutPitch = 0;
    if (cut) {
        const auto cutAngle = [&](const OrbitState::Override& o, const OrbitState::Forces& c, const CamForceSet* sets, size_t n) {
            if (o.active()) return o.tgt[0];
            const CamForceSet* b = findSet(sets, n, c.set);
            if (!b || std::abs(glm::radians(b->speed)) < 0.001f) return kPi / 2;
            const float base = glm::radians(b->angle + 90.0f);
            return b->dir ? c.sign * (base - kPi / 2) + kPi / 2 : base;
        };
        orbit_.yawOverride.clock = orbit_.pitchOverride.clock = 0.25f;
        orbit_.yawForce.blend = orbit_.pitchForce.blend = 0.25f;
        const vec3 move = dt > 0 && orbit_.valid ? (s.pos - carrierMove - orbit_.lastPos) / (dt * 60.0f) : vec3(0);
        std::fill(orbit_.moves, orbit_.moves + 10, glm::length(move));
        for (auto* add : {&orbit_.pivotAdd, &orbit_.lookAdd}) add->t = std::max(add->t, add->time);
        orbit_.modeTime = std::max(orbit_.modeTime, 0.5f);
        cutYaw = s.yaw + cutAngle(orbit_.yawOverride, orbit_.yawForce, kYawSets, std::size(kYawSets)) - kPi / 2;
        cutPitch = cutAngle(orbit_.pitchOverride, orbit_.pitchForce, kPitchSets, std::size(kPitchSets)) - kPi / 2;
        cameraCut_ = true; // no interpolation from the last tick's pose
    }
    orbit_.modeTime += dt, orbit_.limitTime += dt;
    {
        const float f = std::min(1.0f, orbit_.modeTime / 0.5f), g = std::min(1.0f, orbit_.limitTime * 4.0f);
        const auto& o = orbit_.from;
        orbit_.now = {glm::mix(o.offset, mode.offset, f), glm::mix(o.zones, mode.zones, f), glm::mix(o.yawRange, mode.yawRange, g),
                      glm::mix(o.pitchLo, mode.pitchLo, g), glm::mix(o.pitchHi, mode.pitchHi, g)};
        if (orbit_.from.zones.x < 0) orbit_.now = {mode.offset, mode.zones, mode.yawRange, mode.pitchLo, mode.pitchHi}; // first tick
    }
    const auto& lim = orbit_.now;
    // Focus goal (0x607D40 CameraFocus_ComputeGoal): bone 108 (a helper the clips carry: 320 over her feet standing, by the pelvis 95 off the
    // rock climbing) through the mode's focus record (settings +0x50 focusRecords, 0x6C bytes: bone, offset, dead zones, speed,
    // 64-byte ease curve): record 1 (0, 0, 142.23) on foot, 10 (0, 0, 79.01) free climbing, 8 (0, 63.21, 316.06) hanging.
    const glm::mat4 model = player_.modelMatrix(s.pos, s.yaw, s.pitch, s.roll);
    // A trigger's 0x19 / 0x1B offset is not part of the goal: it is added to the lagged point where the point is read (pivotOffset below).
    const vec3 goal = bones_.size() > 108 ? vec3(model * bones_[108] * glm::vec4(lim.offset, 1)) : s.pos + vec3(0, 0, 320.3f) + lim.offset;
    // The focus lags its goal (0x609830 CameraFocus_Update -> 0x609440 CameraFocus_DeadZoneLag) per axis of the camera's horizontal frame (0x6091A0 Camera_GetHorizontalFrame: right,
    // forward, up) by the record's dead zones: what is past a zone is caught up at once, the rest at up to 1896.3
    // units/s scaled by the record's ease curve at (distance / zone) (0x5E4530 Curve64_Evaluate).
    // A moving carrier (0x7027B0 Player_GetCarrierVelocity: the markup she is on, else what she stands on) moves the focus first by her root's
    // displacement through it this frame (0x609830 CameraFocus_Update, objdump 609AFD..609B55: velocity per 30 Hz frame x dt x 30): only
    // her motion relative to it is eased. The camera position (+0x90) and its proposed point (+0x150) are carried too
    // (0x5FF650 LaraCamera_CarryWithPlatform's tail: inverse of last frame's segment matrix, then this frame's). Ours moves them by the same
    // displacement, without the carrier's tilt: tru.exe under Wine on the l2_cliffclimb yacht deck (heave +-203, hull
    // tilting up to 3.3 / 3.7 degrees) keeps camera - pivot z within -84.2..-81.4 and camera - root 369.0..374.9 with
    // lag 0.00 s, where a rigid carry of the tilt would swing it ~+-55 at its 948 distance (ours with the full frame:
    // camera - root 439..508; translated: 486..490). Whether the segment matrix of a loose body carries the tilt, or the
    // pivot frame +0xD0 / the limits take it out again, is [U] (docs/re/CAMERA.md §6).
    if (carrierMove != vec3(0)) {
        if (focus_) *focus_ += carrierMove;
        if (lookPoint_) *lookPoint_ += carrierMove;
        if (orbit_.valid) orbit_.desired += carrierMove, cam_.position += carrierMove;
    }
    const bool snap = !focus_ || bike || glm::distance(*focus_, goal) > 2000.0f; // spawns, teleports
    if (snap || cut) focus_ = goal; // a cut: 0x6084A0 CameraTracker_SnapToGoal(1), focus = goal
    // Look tracker (+0x620 lookTracker, updated with the focus by 0x6022F0 LaraCamera_UpdateTrackers: the same 0x609830 CameraFocus_Update -> 0x609440 CameraFocus_DeadZoneLag lag toward the same
    // goal). Its record is the focus record with the right and forward dead
    // zones swapped (tru.exe under Wine 2026-11-20, camera mode 20, w2/Swim9/s4/cam-*.txt: +0x3B0 focusTracker +0x1C0 zones
    // (3.16, 126.42, 252.84), +0x620 lookTracker +0x1C0 (126.42, 3.16, 252.84), speed +0x210 lookSpeed 1896.33 and the ease curve equal), so
    // in a turn the look point trails the pivot sideways and the view (+0x160 lookVector, look point - camera) the camera-to-pivot
    // line: 2.1..2.4 deg in a 46.8 deg/s swim circle (w2/Swim9/s3/under-turn.txt, s4/swim-turn-long.txt), which is the
    // line the swim stick is read against. Swimming modes only: under water (mode 19) the look record is the same
    // (Wine 2026-11-20, w2/WineCheck10/a/cam-under.bin, cam-dive1.bin: +0x620 +0x1C0 (126.42,
    // 3.16, 252.84), speed 1896.33, ease curve byte-equal to mode 20's; the focus record +0x3B0 +0x1C0 has no dead zones,
    // record 41); the other modes keep the look point on the pivot [U: their look records].
    const bool lookLags = mode.id == 19 || mode.id == 20;
    const vec3 lookGoal = goal;
    if (!lookLags) lookPoint_.reset(); // saves outside the water keep their bytes
    else if (snap || cut || !lookPoint_ || glm::distance(*lookPoint_, lookGoal) > 2000.0f) lookPoint_ = lookGoal; // a cut snaps both trackers (0x6017D0 LaraCamera_Cut -> 0x6084A0 CameraTracker_SnapToGoal(1))
    {
        constexpr uint8_t kEase[64] = {0,   1,   2,   2,   2,   3,   3,   3,   4,   5,   6,   8,   10,  13,  16,  20,
                                       24,  29,  34,  40,  46,  52,  58,  65,  72,  79,  86,  93,  101, 109, 118, 127,
                                       137, 146, 155, 164, 173, 181, 188, 195, 201, 207, 213, 218, 223, 228, 232, 236,
                                       239, 241, 244, 245, 247, 248, 249, 250, 251, 251, 252, 252, 253, 253, 254, 255};
        constexpr float kSpeed = 1896.3f;
        const vec3 axis[3] = {{std::sin(cam_.yaw), -std::cos(cam_.yaw), 0}, {std::cos(cam_.yaw), std::sin(cam_.yaw), 0}, {0, 0, 1}};
        const auto lag = [&](vec3& point, const vec3& to, const vec3& zones) {
            const vec3 d = to - point;
            for (int i = 0; i < 3; ++i) {
                const float off = glm::dot(d, axis[i]), dist = std::abs(off), zone = zones[i];
                if (zone <= 1e-3f) { point += axis[i] * off; continue; }
                const float excess = std::max(0.0f, dist - zone), ease = curve64(kEase, dist / zone);
                const float step = std::min(dist, excess + ease * std::max(0.0f, kSpeed * dt - excess));
                point += axis[i] * std::copysign(step, off);
            }
        };
        lag(*focus_, goal, lim.zones);
        if (lookLags) lag(*lookPoint_, lookGoal, vec3(126.42f, 3.16f, 252.84f));
    }
    // Pivot clearance (0x5EA050 Camera_PivotClearance): when the 474.075 above her root is blocked, the pivot is pulled back toward bone 1 to
    // keep 2 x 13.91 clear of what is in the way. Every camera query sees only what tru.exe's camera collides with
    // (collision::kCameraMask: not the terrain groups it skips, only objects with oflags bit 2).
    // Both rays are 0x493330 COLLIDE_RayQuery, one-sided (0x461640 COLLIDE_SegmentTriangleOneSided: a face counts only when the ray meets its
    // front [O terrain; I objects]). Two-sided, the ray up from her root met the floor she stands on at t = 0 whenever her
    // root sat a rounding error under it (l1_seatop, the heaving yacht deck 998 face 682, most ticks), and with her hips
    // under the deck (the pose blending out of the water she was placed from: bone 1 265 under her root, 3 ticks) the second
    // ray met the deck from below: pivot 28 under her feet for a tick, the distance collapsed 1266 -> 39 (chapter 1 start).
    constexpr uint8_t kMask = collision::kCameraMask;
    const auto clearance = [&](vec3 p) {
        if (col_.raycast(s.pos, {0, 0, 1}, 474.075f, kMask, true) && bones_.size() > 1) {
            const vec3 from(model * bones_[1][3]), ray = p - from;
            if (glm::length(ray) > 1e-3f) {
                const vec3 dir = glm::normalize(ray);
                if (const auto h = col_.raycast(from, dir, glm::length(ray) + 2 * kRadius, kMask, true)) p = from + dir * (h->t - 2 * kRadius);
            }
        }
        return p;
    };
    // The trackers' points are read with their trigger offset on top (0x607F50 CameraTracker_GetPoint: the lagged point +0x00 plus the
    // blended offset; Wine 2026-12-12, l1_seatop 1798: focus tracker +0x3B0 z == look tracker +0x620 z, pivot +0x100 = it - 94.82,
    // view pitch -7.35 = camera-to-pivot pitch -7.37; l3_main_bedroom 4476 the same, -9.93 / -9.96): each tracker its own, so
    // equal 0x19 and 0x1A offsets keep the look point on the pivot.
    const vec3 pivotOffset = orbit_.pivotAdd.now();
    const vec3 target = clearance(*focus_ + pivotOffset);
    if (seeded) orbit_.dist = glm::distance(orbit_.desired, target), orbit_.speed = 0; // +0x1D4 distanceState = |+0x150 proposedPoint - focus| (0x5FE9A0 CameraOrbit_SetDistance)
    const float kDistance = bike ? 1711.0f : mode.distance; // [I] VehicleCamera pulls back on the bike (our old 950/700 ratio)
    const bool reseed = snap || !orbit_.valid || (!cut && (cam_.yaw != orbit_.yaw || cam_.pitch != orbit_.pitch)); // [I] set from outside
    if (reseed) { // where the angles put it (at full distance after a spawn or teleport)
        const vec3 dir(std::cos(cam_.pitch) * std::cos(cam_.yaw), std::cos(cam_.pitch) * std::sin(cam_.yaw), std::sin(cam_.pitch));
        const float dist = snap || !orbit_.valid ? kDistance : orbit_.dist;
        orbit_.desired = target - dir * dist, orbit_.dist = dist, orbit_.speed = 0, orbit_.valid = true;
        orbit_.assist = 0; // a camera put somewhere (a placement, Recenter, a cut, a cutscene's end): the assist starts afresh
        if (snap) cam_.position = orbit_.desired;
    } else if (glm::length(orbit_.desired - target) > 1e-3f) { // angles from where it ended up (0x5FF320 LaraCamera_AnglesFromProposedPoint)
        const vec3 look = glm::normalize(target - orbit_.desired);
        cam_.yaw = std::atan2(look.y, look.x), cam_.pitch = std::asin(std::clamp(look.z, -1.0f, 1.0f));
    }
    // A cut puts the camera (+0x90 position) and its proposed point (+0x150) at the target distance +0x1320 targetDistance at its angles (0x6017D0 LaraCamera_Cut
    // ends +0x150 = point, +0x90 = +0x150); the distance state +0x1D4 and its return speed +0x1D8 distanceSpeed stay. The same frame's
    // 0x600200 LaraCamera_ProposePoint then proposes the point at +0x1D4 again, and 0x600710 LaraCameraRewrite_Follow's step (follow speed + how far the proposed point moved
    // from +0x150) takes the camera straight there: the cut shows its angles at the distance state, which goes on toward
    // +0x1320 at its own speed. Wine 2026-11-20 (l1_krakenstairs_b, walked into 599 {0xC} from the unit start,
    // w2/WineCheck10/b/walk1.txt): mid-frame +0x90 at 474.1 behind her (yaw = hers, pitch -7.50), by the frame's end at
    // +0x1D4 = 1097.6 at those angles, +0x1D4 1111.8 -> 1097.6 -> ... -> 939.4 (~1030 units/s) while she stayed in.
    if (cut) {
        cam_.yaw = cutYaw, cam_.pitch = cutPitch;
        const vec3 dir(std::cos(cam_.pitch) * std::cos(cam_.yaw), std::cos(cam_.pitch) * std::sin(cam_.yaw), std::sin(cam_.pitch));
        cam_.position = orbit_.desired = target - dir * kDistance;
    }
    // Forces (0x5FFB00 LaraCamera_ApplyForcesAndDistance -> 0x608B60 CameraForceController_Update per controller, x the look-idle weight 0x5FFA90 LaraCamera_GetLookIdleWeight: 0 until 5 s after the last look
    // input, 1 from 7 s, settings +0xC4 lookIdleDelay / +0xC8 lookIdleRamp; the clock +0x1E4 lookIdleClock runs at +0xCC lookIdleRate = 1 x dt also while she moves and caps
    // at 1000), only while the camera is not being turned and no level camera record applies. Each controller turns
    // its angle toward its set's target by at most speed x strength x dt (sets and forces: kYawSets / kPitchSets):
    // - on foot, swimming and on ladders the default yaw set 11: toward behind her at 180 deg/s x curve(angle off
    //   behind her / 180 deg: 0 within 20 deg of behind or of in front, 0.6 at her side) x min(1, 0.02 x her move
    //   across the view): it swings round behind her only while she runs sideways to it, never while she stands;
    // - free climbing / hanging set 15: 10 deg/s x min(1, 20 x her mean move), 60 deg to the side she moves along her
    //   markup (dir 3; sign 0 = behind her until she moves);
    // - on foot pitch set 4: toward -7.5 deg at 5 deg/s x min(1, her move); ladders / pillars pitch set 16: 45 deg up
    //   while she climbs up, down while she climbs down (dir 2) at 5 deg/s x curve(|stick|); poles, perches, pillars,
    //   beams yaw sets 4 / 5 / 1 / 6, perches pitch set 17.
    // Per tick (0x608E20 CameraMoveDir_Update): the switch clock runs to 0.25 s (reaching it refills the move history with this move,
    // 0x607C00 CameraForceSet_FinishSwitch), the dir-type signs follow her move (0x608A50 CameraForces_UpdateDirSign: the sign of her move across the view / up / along her
    // markup, kept within 0.001 of 0), her move this tick goes into the 10-entry history. Her move is the instance's
    // displacement since the last frame (0x5E7EF0 Camera_PlayerSelfMotion: +0x20 position - +0xC0 oldPosition, less the platform's); ours per 60 Hz tick: tru.exe runs
    // at 60 fps (Wine, l1_seatop surface swim: history 21.97 a frame at 1318 units/s; the original's own value scales
    // with its frame rate). Wine, the same swim with the stick held right (camera +0x8F8 yawForceSet = yaw set 11, +0xDA0 pitchForceSet pitch
    // none): after a mouse nudge the camera circles her at 60 deg/s for 5 s, then 101 deg/s from 7 s (the swing adds
    // 41 deg/s; set 11 from tru.exe's own heading / velocity there predicts 41-43).
    // A camera reset (LaraCameraRewrite vt 0x8 0x600C10 LaraCameraRewrite::Reset / vt 0xC 0x600E30 LaraCameraRewrite::ResetWithParams -> 0x5FF7F0 LaraCamera_Reset; vt 0x6C / 0x74 0x602290 LaraCameraRewrite::ResetLookIdleClock) starts the
    // clock at settings +0xC4 + +0xC8 = 5 + 2 s, the full look-idle weight: forces and level camera records act at
    // once after a spawn or teleport, not 5 s later [O decomp + camera DTP 0x14].
    if (snap && !bike) orbit_.idle = 7.0f;
    orbit_.idle = a.look.x != 0 || a.look.y != 0 ? 0.0f : std::min(1000.0f, orbit_.idle + dt);
    // her move less the carrier's (0x5E7EF0 Camera_PlayerSelfMotion)
    const vec3 move = dt > 0 && orbit_.valid ? (s.pos - carrierMove - orbit_.lastPos) / (dt * 60.0f) : vec3(0);
    orbit_.lastPos = s.pos;
    const vec3 camX(std::sin(cam_.yaw), -std::cos(cam_.yaw), 0);
    float along = -1; // 0x6EC660 Lara_GetPositionAlongMarkup: her position along the markup she hangs on, -1 without one [I: our distance / length]
    if (s.ledge >= 0 && size_t(s.ledge) < col_.markup.size() && (mode.id == 4 || mode.id == 11)) {
        const auto& pts = col_.markup[size_t(s.ledge)].points;
        float len = 0, at = 0;
        for (size_t i = 0; i + 1 < pts.size(); ++i) {
            const float seg = glm::distance(pts[i], pts[i + 1]);
            if (int(i) < s.ledgeSeg) at += seg;
            len += seg;
        }
        if (len > 0) along = (at + s.ledgeT) / len;
    }
    for (auto* c : {&orbit_.yawForce, &orbit_.pitchForce}) {
        const bool done = c->blend >= 0.25f;
        c->blend = std::min(0.25f, c->blend + dt);
        if (!done && c->blend >= 0.25f) std::fill(orbit_.moves, orbit_.moves + 10, glm::length(move));
        const CamForceSet* sets = c == &orbit_.yawForce ? kYawSets : kPitchSets;
        const size_t n = c == &orbit_.yawForce ? std::size(kYawSets) : std::size(kPitchSets);
        for (auto [id, sign] : {std::pair{c->fromSet, &c->fromSign}, std::pair{c->set, &c->sign}}) {
            const CamForceSet* set = findSet(sets, n, id);
            const int dir = set ? set->dir : 0;
            const float v = dir == 1 ? glm::dot(move, camX) : dir == 2 ? move.z : dir == 3 ? along - orbit_.along : 0.0f;
            if (std::abs(v) >= 0.001f) *sign = v >= 0 ? 1.0f : -1.0f;
        }
    }
    orbit_.along = along;
    std::rotate(orbit_.moves, orbit_.moves + 1, orbit_.moves + 10);
    orbit_.moves[9] = glm::length(move);
    float meanMove = 0;
    for (const float m : orbit_.moves) meanMove += m / 10;
    const float weight = std::clamp((orbit_.idle - 5.0f) / 2.0f, 0.0f, 1.0f);
    // Level camera record (0x601D30 LaraCamera_ApplyModeAndTriggers / 0x5FE800 CameraMarkup_GetCommandRecord: the markup she is on (player +0xC94 attachedMarkup -> CameraManager +0x74 +0x24: the
    // free-climb hold, the ledge) carries camera commands; command 0x12 selects a record of its unit, used while the
    // camera mode is one the settings' markup-type table +0x14C markupTypeTable lists for its type). Its point (0x606160 CameraRecord_UpdatePoint): type 3 =
    // the Hermite spline at u = (index of her markup in the record's list) / (list size - 1), 0 when not listed
    // (0x605ED0 CameraRecord_PointByMarkupIndex); 1 / 2 = at her position along the markup / one minus it (0x5F7510 CameraRecord_GetMarkupFraction / 0x5F7550 CameraRecord_GetMarkupFractionInverse; [I] our ledge
    // distance over its length); 0 = the spline point nearest the pivot (0x605A20 CameraRecord_NearestSplinePoint); it eases 0.25 per frame toward
    // that. The camera turns toward the point's angles by at most speed (+0x58 turnSpeed deg/s) x strength x dt and, with +0x6C driveDistance,
    // its distance toward the point's at +0x5C distanceSpeed units/s x strength (0x606310 CameraRecord_ApplyTowardPoint), both x the look-idle weight 0x5FFA90 LaraCamera_GetLookIdleWeight, in
    // place of the forces and of the distance return (0x5FFB00 LaraCamera_ApplyForcesAndDistance). Strength = product of its forces (0x605980 CameraForce_ProductStrength ->
    // 0x5F2180 CameraForce_EvalStrength: type 5 = min(1, k x dt), 7 = min(1, k x her mean move), others 0 [I]). Wine, l2_cliffclimb hold wall
    // (record type 3, 300 deg/s, force 5 x 0.2): after 5 s without looking the camera turns 1.0 deg/s toward its point.
    const collision::CameraRecord* rec = nullptr;
    int recKey = on;     // what the record hangs off (orbit_.hintMarkup)
    vec3 recOffset(0);   // a volume's record is in its unit's frame (a markup's already in the world's)
    if (onMarkup && onMarkup->camera && !bike)
        if (const auto g = kMarkupModes.find(onMarkup->type); g != kMarkupModes.end() && std::ranges::find(g->second, mode.id) != g->second.end())
            rec = &*onMarkup->camera;
    // A trigger volume's 0x12 (0x6019D0 LaraCamera_ApplyCommandList: the last one wins, ebx[0]; 0x601D30 LaraCamera_ApplyModeAndTriggers applies priority-0 triggers before the mode
    // records and the others after): in every mode, under a markup's record unless its priority byte is set.
    if (recordVolume && (recordLate || !rec))
        for (const auto& u : units_)
            if (const auto& p = recordCommand->record;
                p && u.data.name == recordVolume->unit && p->section == u.data.col.recordsSection && p->offset >= u.data.col.recordsOffset) {
                const uint32_t i = (p->offset - u.data.col.recordsOffset) / 0x70;
                if (i < u.data.col.cameraRecords.size())
                    rec = &u.data.col.cameraRecords[i], recKey = -2 - recordVolume->uid, recOffset = u.offset;
            }
    if (rec && !rec->pos.empty()) {
        const auto& r = *rec;
        const auto spline = [&](float u) { // u in [0, 1] over the whole spline (0x6057F0 CameraSpline_EvalPoint / 0x5F7340 Spline_HermiteEval)
            if (r.pos.size() == 1) return r.pos[0] + recOffset;
            const float sv = std::clamp(u, 0.0f, 1.0f) * float(r.pos.size() - 1);
            const size_t i = std::min(size_t(sv), r.pos.size() - 2);
            const float t = std::min(1.0f, sv - float(i)), t2 = t * t, t3 = t2 * t;
            return (2 * t3 - 3 * t2 + 1) * r.pos[i] + (t3 - 2 * t2 + t) * r.tangent[i] + (3 * t2 - 2 * t3) * r.pos[i + 1] +
                   (t3 - t2) * r.tangent[i + 1] + recOffset;
        };
        float u = 0;
        if (r.type == 3) { // her markup's place in the record's list; 0 off a listed markup (0x605ED0 CameraRecord_PointByMarkupIndex)
            if (const auto k = onMarkup ? std::ranges::find(r.markups, onMarkup->id) : r.markups.end(); k != r.markups.end())
                u = float(k - r.markups.begin()) / float(std::max<size_t>(r.markups.size() - 1, 1));
        } else if (r.type == 1 || r.type == 2) { // [I] off a markup (a volume's record): her place 0
            float len = 0, at = 0;
            for (size_t i = 0; onMarkup && i + 1 < onMarkup->points.size(); ++i) {
                const float seg = glm::distance(onMarkup->points[i], onMarkup->points[i + 1]);
                if (int(i) < s.ledgeSeg) at += seg;
                len += seg;
            }
            u = len > 0 ? std::clamp((at + s.ledgeT) / len, 0.0f, 1.0f) : 0.0f;
            if (r.type == 2) u = 1 - u;
        } else { // nearest point to the pivot: coarse samples, then a local refinement
            float best = FLT_MAX;
            for (int i = 0; i <= 64; ++i)
                if (const float d = glm::distance(spline(float(i) / 64), target); d < best) best = d, u = float(i) / 64;
            for (float h = 1.0f / 128; h > 1e-4f; h *= 0.5f)
                for (const float c : {u - h, u + h})
                    if (const float d = glm::distance(spline(c), target); c >= 0 && c <= 1 && d < best) best = d, u = c;
        }
        const vec3 point = spline(u);
        orbit_.hint = orbit_.hintMarkup == recKey ? orbit_.hint + (point - orbit_.hint) * (1 - std::pow(0.75f, dt * 60.0f)) : point;
        orbit_.hintMarkup = recKey;
    } else {
        orbit_.hintMarkup = -1;
    }
    if (cut && orbit_.hintMarkup != -1 && glm::length(target - orbit_.hint) > 1e-3f) { // 0x6017D0 LaraCamera_Cut: +0x150 = +0x90 = +0x12B0
        const vec3 look = glm::normalize(target - orbit_.hint);
        cam_.yaw = std::atan2(look.y, look.x), cam_.pitch = std::asin(std::clamp(look.z, -1.0f, 1.0f));
        orbit_.desired = target - look * orbit_.dist, cam_.position = orbit_.hint;
    }
    bool recordDistance = false;
    if (orbit_.hintMarkup != -1 && weight > 0 && a.look.x == 0 && a.look.y == 0) {
        float strength = 1;
        for (const auto& [type, k] : rec->forces)
            strength *= type == 5 ? std::min(1.0f, k * dt) : type == 7 ? std::min(1.0f, k * meanMove) : 0.0f;
        const vec3 to = target - orbit_.hint;
        if (glm::length(to) > 1e-3f) {
            const vec3 look = glm::normalize(to);
            const float rate = glm::radians(rec->angleSpeed) * strength * dt;
            cam_.yaw += std::clamp(std::remainder(std::atan2(look.y, look.x) - cam_.yaw, 6.2831853f), -rate, rate) * weight;
            cam_.pitch += std::clamp(std::asin(std::clamp(look.z, -1.0f, 1.0f)) - cam_.pitch, -rate, rate) * weight;
            if (rec->distance) {
                const float step = rec->distanceSpeed * strength * dt;
                orbit_.dist += std::clamp(glm::length(to) - orbit_.dist, -step, step) * weight;
                recordDistance = true;
            }
        }
    } else if (orbit_.hintMarkup == -1 && !bike && a.look.x == 0 && a.look.y == 0) {
        const ForceInputs in{move, meanMove, glm::length(a.move), camX, dt};
        const float off = std::remainder(cam_.yaw - s.yaw, 6.2831853f); // 0 = behind her
        // 0x608B60 CameraForceController_Update: during a switch (f = min(1, 4 x clock) < 1) the rate is speed x strength(B) x f x (1 - f) x
        // strength(A) toward the lerped target; the yaw frame angle = 90 deg + off [I: the side of +].
        const auto force = [&](const OrbitState::Forces& c, const CamForceSet* sets, size_t n, float angle) {
            const CamForceSet *A = findSet(sets, n, c.fromSet), *B = findSet(sets, n, c.set);
            const float f = std::min(1.0f, c.blend * 4.0f), kHalf = kPi / 2;
            const float baseB = B ? glm::radians(B->angle + 90.0f) : 0.0f, speedB = B ? glm::radians(B->speed) : 0.0f;
            const float targetA = A && A->dir ? c.fromSign * (c.fromBase - kHalf) + kHalf : c.fromBase;
            const float targetB = B && B->dir ? c.sign * (baseB - kHalf) + kHalf : baseB;
            const float other = std::abs(f - 1.0f) < 0.001f ? 1.0f : (1 - f) * camForceStrength(A, off, in);
            const float rate = glm::mix(c.fromSpeed, speedB, f) * camForceStrength(B, off, in) * f * other * dt;
            return std::clamp(std::remainder(glm::mix(targetA, targetB, f) - angle, 6.2831853f), -rate, rate);
        };
        // An active override (speed != 0, 0x5FA4A0 CameraOverride_IsActive) turns its angle in place of the force set, not scaled by the look-idle
        // weight (0x5FFE47 LaraCamera_ApplyForcesAndDistance+0x347 / 0x5FFEB8 LaraCamera_ApplyForcesAndDistance+0x3B8 jump past the fmul): 0x609D40 CameraAngleOverride_Update turns toward its target (clamped to its own limits
        // when +0x2C is set [U: no writer seen]) at mix(cur, tgt, min(1, 4 x clock)) speed; within 1 deg of it after more
        // than mix(cur, tgt) hold seconds since it was set, it switches itself off (0x608F10 CameraOverride_SwitchOff, clock 0.25).
        const auto overrideStep = [&](OrbitState::Override& o, float angle) {
            const float f = std::min(1.0f, o.clock * 4.0f);
            const float hold = glm::mix(o.cur[2], o.tgt[2], f), speed = glm::mix(o.cur[1], o.tgt[1], f);
            const float diff = std::remainder(o.tgt[0] - angle, 6.2831853f);
            const float step = (diff < 0 ? -1.0f : 1.0f) * std::min(std::abs(diff), speed * dt);
            if (std::abs(std::remainder(o.tgt[0] - (angle + step), 6.2831853f)) < glm::radians(1.0f) && hold < o.time)
                switchOverrideOff(o);
            o.time += dt;
            return step;
        };
        if (orbit_.yawOverride.active()) cameraSwing_ = overrideStep(orbit_.yawOverride, kPi / 2 + off), cam_.yaw += cameraSwing_;
        else if (weight > 0) cameraSwing_ = force(orbit_.yawForce, kYawSets, std::size(kYawSets), kPi / 2 + off) * weight, cam_.yaw += cameraSwing_;
        if (orbit_.pitchOverride.active()) cam_.pitch += overrideStep(orbit_.pitchOverride, kPi / 2 + cam_.pitch);
        else if (weight > 0) cam_.pitch += force(orbit_.pitchForce, kPitchSets, std::size(kPitchSets), kPi / 2 + cam_.pitch) * weight;
    }
    // [I] riding without looking: swing behind the bike, faster the faster it goes
    if (bike && bike->phase == BikePhase::Ride && a.look.x == 0 && bike->speed > 0)
        cam_.yaw = lerpAngle(cam_.yaw, bike->yaw, std::min(1.0f, dt * 3.0f * std::min(1.0f, bike->speed / 1500.0f)));
    // Camera assist (setCameraAssist; ours, not tru.exe's, which leaves the camera where it is until she moves sideways):
    // in the on-foot mode (1) the ray probe below never brings the camera under 300, only the sphere collider does, e.g. turned to
    // face her where she stands at a wall, where it ends inside her (cameraHidesLara). While she stands (or crouches)
    // with both sticks at rest, no weapon out, and nothing else steers the camera (a trigger's force set, limits,
    // override or record), a camera held under that 300 (or the mode's distance, if less) a second after the last look
    // input turns round her toward her back and the rest pitch, as Recenter Camera does at once, if a sphere swept
    // from the pivot gets at least 100 further that way than the camera is now. orbit_.assist is the turn's clock: it
    // eases in over 0.5 s, out over the last 0.5 rad and the last 100 of distance, and ends behind her, at the mode's
    // distance, or after 4 s, or the first tick the collider swings the camera back the other way (below); the collider
    // and the distance return do the rest. Once per rest: ended, or with nothing to gain behind her, it waits (-1) for
    // the next input, so it cannot hunt. Any input or other state ends it at once.
    float assistFrom = -1; // how far from behind her the assist's step began this tick
    if (!(cameraAssist_ && mode.id == 1 && mode.floorProbe && yawSet == 11 && pitchSet == 4 && lim.yawRange >= 3.14f && !bike &&
          orbit_.hintMarkup == -1 && !orbit_.yawOverride.active() && !orbit_.pitchOverride.active() && !combat_.drawn &&
          (s.state == State::Idle || s.state == State::Crouch) && a.look.x == 0 && a.look.y == 0 && a.move == vec2(0))) {
        orbit_.assist = 0;
    } else if (orbit_.assist >= 0) {
        const float off = std::remainder(cam_.yaw - s.yaw, 6.2831853f), tilt = cam_.pitch - CameraState{}.pitch, room = kDistance - orbit_.dist;
        const float left = std::max(std::abs(off), std::abs(tilt));
        if (orbit_.assist > 0) {
            orbit_.assist = left < 0.01f || room < 1.0f || orbit_.assist > 4.0f ? -1.0f : orbit_.assist + dt;
        } else if (orbit_.idle >= 1.0f && orbit_.dist < std::min(300.0f, kDistance) - 1.0f) {
            const float rest = CameraState{}.pitch;
            const vec3 back = -vec3(std::cos(rest) * std::cos(s.yaw), std::cos(rest) * std::sin(s.yaw), std::sin(rest)) * kDistance;
            const auto h = col_.sweepSphere(target, kRadius, back, kMask);
            orbit_.assist = left >= 0.01f && kDistance * (h ? h->t : 1.0f) >= orbit_.dist + 100.0f ? dt : -1.0f;
        }
        if (orbit_.assist > 0) {
            const float step = 2.0f * std::min(1.0f, 2.0f * orbit_.assist) * std::min(1.0f, left / 0.5f) * std::min(1.0f, room / 100.0f) * dt;
            cam_.yaw -= std::copysign(std::min(std::abs(off), step), off);
            cam_.pitch -= std::copysign(std::min(std::abs(tilt), step), tilt);
            assistFrom = std::abs(off);
        }
    }
    // Look input does not turn the proposed point (0x600200 LaraCamera_ProposePoint skips it when 0x5FFB00 LaraCamera_ApplyForcesAndDistance flags the frame as turned): the
    // camera is turned after it has followed (below).
    const bool looking = a.look.x != 0 || a.look.y != 0;
    cam_.pitch = std::clamp(cam_.pitch, lim.pitchLo, lim.pitchHi);
    // Yaw limit (0x608700 CameraLimit_ClampAngle, command 7 via 0x609C00 CameraLimits_SetTarget / 0x607A30 CameraLimit_FromCommandArgs: (0 + 90) deg in her frame = behind her, half-range 90):
    // the camera stays on her back side, its look within yawRange of her heading.
    if (lim.yawRange < 3.14f) cam_.yaw = s.yaw + std::clamp(std::remainder(cam_.yaw - s.yaw, 6.2831853f), -lim.yawRange, lim.yawRange);
    // Then the soft limit (0x608560 CameraMode_ClampYawSoftLimit's tail, in 0x600200 LaraCamera_ProposePoint only when the frame is not turned by look input): beyond the mode's
    // soft half-range the yaw goes back toward it by at most its speed x dt [I: not blended with the hard limits' 0.25 s].
    if (!looking && mode.yawSoftSpeed > 0 && lim.yawRange < 3.14f) {
        const float off = std::remainder(cam_.yaw - s.yaw, 6.2831853f), over = std::abs(off) - mode.yawSoft;
        if (over > 0) cam_.yaw -= std::copysign(std::min(over, mode.yawSoftSpeed * dt), off);
    }
    // It looks at the look tracker's point (0x6009C0 LaraCamera_UpdateLookDirection: through the same clearance 0x5FE930 LaraCamera_ClearLookPoint -> 0x5EA050 Camera_PivotClearance; while swimming
    // that tracker trails the pivot, above), moved by a trigger's 0x1A / 0x1C offset (Wine, the yacht deck: +0x160
    // points 79.01 under the pivot), turned toward the focus points: 0x6022F0 LaraCamera_UpdateTrackers hands 0x5F1540 CameraFocusPoints_Update (updateFocusPoints) the
    // same look point, 0x607F50 CameraTracker_GetPoint -> 0x5FE930 LaraCamera_ClearLookPoint, after both trackers' 0x609830 CameraFocus_Update updates.
    pivot_ = target;
    const vec3 look = (lookLags ? clearance(*lookPoint_) : target - pivotOffset) + orbit_.lookAdd.now();
    cam_.target = bike ? look : updateFocusPoints(look, last, weight, std::min(1.0f, glm::length(a.move)), glm::length(move), dt);
    // Distance back toward the mode's (0x5FFB00 LaraCamera_ApplyForcesAndDistance): its speed accelerates by 1106.36 x clamp((gap - 2 step) / step, -1, 1)
    // per second (step = speed x dt, at least 1) up to 4741.4; it moves by at most last tick's step.
    if (!recordDistance) {
        const float gap = kDistance - orbit_.dist, step = dt * orbit_.speed;
        const float r = std::clamp((std::abs(gap) - 2 * step) / std::max(step, 1.0f), -1.0f, 1.0f);
        orbit_.speed = std::clamp(orbit_.speed + 1106.36f * r * dt, 0.0f, 4741.4f);
        orbit_.dist += std::copysign(std::min(std::abs(gap), step), gap);
    }
    const vec3 dir(std::cos(cam_.pitch) * std::cos(cam_.yaw), std::cos(cam_.pitch) * std::sin(cam_.yaw), std::sin(cam_.pitch));
    const vec3 proposed = target - dir * orbit_.dist;
    // Collider (0x5ED010 CameraCollider_Resolve, settings +0x68 radius): the proposed point stands when a sphere swept out from the pivot
    // reaches it (0x5EC5B0 CameraCollider_SweepBlocked). Else the straight pull-in (0x5ECCE0 CameraCollider_StraightPullIn: where the sweep stops; within 10 of the pivot, where a
    // ray stops) competes with the smallest swing about the pivot that clears (0x5EC8F0 CameraCollider_SearchSwing / 0x5EC660 CameraCollider_SwingBisect: bisection, 10 steps
    // up to 45 deg about the vertical the way it was moving, 5 steps the other way, 5 steps up to 25 deg up and down,
    // the last three costing 5x): cost = distance from the proposed point; the swing wins when strictly cheaper (weight
    // +0x74 = -1: 0.5 / 0.5) and its straight pull-in is at least 10 from the proposed point.
    // Modes with command 15 (0x1328 = 1: climbing, hanging, ladders, perches, pillars, beams, poles) skip it for the
    // plain pull-in 0x5F0810 CameraCollider_PlainPullIn: the nearest contact of the swept sphere more than 10 along (+0x138) puts it there, never
    // nearer than 97.98 (+0x14). A camera record with +0x6D radiusBypass lets it through within its radius of the record's point
    // (0x606070 CameraRecord_IsWithinNoCollisionRadius).
    const auto clear = [&](vec3 to) { return !col_.sweepSphere(target, kRadius, to - target, kMask); };
    const auto plainPullIn = [&](vec3 p) { // 0x5F0810 CameraCollider_PlainPullIn
        const float len = glm::length(p - target);
        if (len <= 10.0f) return p;
        const vec3 d = (p - target) / len;
        const auto h = col_.sweepSphere(target + d * 10.0f, kRadius, d * (len - 10.0f), kMask);
        return h ? target + d * std::clamp(10.0f + (len - 10.0f) * h->t, std::min(97.98f, len), len) : p;
    };
    const auto insideRecord = [&] { return orbit_.hintMarkup != -1 && rec->inside && glm::distance(cam_.position, orbit_.hint) < rec->radius; };
    vec3 out = proposed;
    if (insideRecord()) {
        // inside the record's radius: no collision
    } else if (mode.pullIn) {
        out = plainPullIn(proposed);
    } else if (!clear(proposed)) {
        vec3 straight = proposed;
        if (const auto h = col_.sweepSphere(target, kRadius, proposed - target, kMask)) straight = target + (proposed - target) * h->t;
        float straightCost = glm::distance(straight, proposed);
        if (glm::distance(straight, target) < 10.0f) {
            const vec3 ray = proposed - target;
            const float len = glm::length(ray);
            const auto h = len > 1e-3f ? col_.raycast(target, ray / len, len, kMask) : std::nullopt;
            straight = h ? h->point : proposed;
            straightCost = len;
        }
        out = straight;
        if (straightCost >= 10.0f) {
            const vec3 v = proposed - target;
            const auto swing = [&](vec3 axis, float maxDeg, int steps, float& cost) {
                float lo = 0, hi = glm::radians(maxDeg);
                std::optional<vec3> best;
                for (int i = 0; i < steps; ++i) {
                    const float mid = (lo + hi) * 0.5f;
                    const vec3 p = target + vec3(glm::rotate(glm::mat4(1), mid, axis) * glm::vec4(v, 0));
                    if (clear(p)) best = p, hi = mid;
                    else lo = mid;
                }
                cost = best ? glm::distance(*best, proposed) : FLT_MAX;
                return best.value_or(proposed);
            };
            const vec3 from = orbit_.desired - proposed, to = target - proposed;
            const float turn = from.x * to.y - from.y * to.x <= 0 ? -1.0f : 1.0f;
            float c[4];
            vec3 p[4] = {swing({0, 0, turn}, 45, 10, c[0]), swing({0, 0, -turn}, 45, 5, c[1]), {}, {}};
            c[1] *= 5;
            const vec3 side(to.y, -to.x, 0);
            if (glm::length(side) > 1e-3f) {
                p[2] = swing(glm::normalize(side), 25, 5, c[2]), p[3] = swing(-glm::normalize(side), 25, 5, c[3]);
                c[2] *= 5, c[3] *= 5;
            } else {
                c[2] = c[3] = FLT_MAX;
            }
            const int best = int(std::min_element(c, c + 4) - c);
            if (c[best] < straightCost && clear(p[best])) out = p[best];
        }
    }
    // Its distance is where it ended up (0x5FE9A0 CameraOrbit_SetDistance: pulled in by more than 0.1 stops the return speed).
    const float dist = glm::distance(out, target);
    if (dist < orbit_.dist - 0.1f) orbit_.speed = 0;
    orbit_.dist = dist;
    // On foot a ray probe (0x600200 LaraCamera_ProposePoint with 0x13 set; settings +0xD0 radius 0) pulls it in to what it sees, never under 300.
    if (mode.floorProbe && dist > 1e-3f) {
        const vec3 d = (out - target) / dist;
        const float far = std::max(dist, kDistance);
        const auto h = col_.raycast(target, d, far, kMask);
        const float f = std::max(300.0f, h ? h->t : far);
        if (f < orbit_.dist) orbit_.dist = f, out = target + d * f, orbit_.speed = 0;
    }
    // The camera follows that point at 3793.1 units/s plus how far the proposed point moved from the last one (0x600710 LaraCameraRewrite_Follow).
    const float jump = glm::distance(proposed, orbit_.desired);
    orbit_.desired = out;
    const vec3 toOut = out - cam_.position;
    const float gapPos = glm::length(toOut), step = 3793.1f * dt + jump;
    if (gapPos <= 0.01f) cam_.position = out;
    else cam_.position += toOut * std::min(1.0f, step / gapPos);
    if (glm::length(target - out) > 1e-3f) { // the angles of where it is headed
        const vec3 look = glm::normalize(target - out);
        cam_.yaw = std::atan2(look.y, look.x), cam_.pitch = std::asin(std::clamp(look.z, -1.0f, 1.0f));
    }
    // Turned (0x600710 LaraCameraRewrite_Follow with the 0x5FFB00 LaraCamera_ApplyForcesAndDistance flag): once it got there, the look input turns that point about the pivot at
    // its distance (pitch and yaw limits 0x608700 CameraLimit_ClampAngle), only the plain pull-in 0x5F0810 CameraCollider_PlainPullIn (no swing) brings it in, and the
    // camera is put there at once. tru.exe: the camera turns freely round Lara on l2_cliffclimb's yacht deck, pulled in
    // by the cabin to ~960-1110 while turning.
    if (looking && gapPos < step + 0.001f) {
        cam_.yaw += a.look.x * dt;
        cam_.pitch = std::clamp(cam_.pitch + a.look.y * dt, lim.pitchLo, lim.pitchHi);
        if (lim.yawRange < 3.14f) cam_.yaw = s.yaw + std::clamp(std::remainder(cam_.yaw - s.yaw, 6.2831853f), -lim.yawRange, lim.yawRange);
        const vec3 d(std::cos(cam_.pitch) * std::cos(cam_.yaw), std::cos(cam_.pitch) * std::sin(cam_.yaw), std::sin(cam_.pitch));
        vec3 p = target - d * orbit_.dist;
        if (!insideRecord()) p = plainPullIn(p);
        cam_.position = orbit_.desired = p;
        const float turned = glm::distance(p, target);
        if (turned < orbit_.dist - 0.1f) orbit_.speed = 0;
        orbit_.dist = turned;
    }
    if (assistFrom >= 0 && std::abs(std::remainder(cam_.yaw - s.yaw, 6.2831853f)) > assistFrom + 1e-4f) orbit_.assist = -1; // the collider won
    orbit_.yaw = cam_.yaw, orbit_.pitch = cam_.pitch;
}

// Focus points (unit data +0x200 focusPointCount / +0x204 focusPoints; collision::FocusPoint), per frame from the Lara camera's update 0x6022F0 LaraCamera_UpdateTrackers:
// - 0x5F0B30 FocusPoint_Gather gathers (up to 32) the records of every loaded unit whose +0xFC flags has 0x04 (enabled: the `focuspoint` script
//   type's Enable / Disable 0x775910 FocusPoint_Enable / 0x775960 FocusPoint_Disable) or 0x20 (a camera trigger's 0x14, orbit_.focusFlags), and which pass the
//   tests their flags ask for: 0x08 in view (0x5EA3D0 Camera_IsSphereInViewFrustum against the view frustum planes widened by +0x1C viewMargin [I: the planes'
//   sign; our frustum from the last camera at World::fovDeg and 16:9]), 0x02 within the +0x18 radius of her root (her
//   instance +0x20), 0x01 not hidden from the camera (0x493330 COLLIDE_RayQuery from the camera's position to it [I: the camera mask]);
// - 0x5F0DF0 FocusPoints_AddFadingIn adds each gathered one (weight 0) to the fading-in list unless it matches the list's LAST entry, and
//   0x5F0E90 FocusPoints_MoveUngatheredToFadeOut moves each list entry that does not match the LAST gathered one to the fading-out list with its weight: both
//   loops keep only the last comparison (5F0E17..5F0E39: dl = match, no break), so with two or more gathered only the
//   last gathered stays, and it is added again (weight 0) every frame while another precedes it, up to 32 copies;
// - 0x5F0F70 FocusPoints_UpdateFadeIn raises a fading-in weight by its fade-in rate (+0x64 fadeInType type 0: the move stick's length x dt / +0x68, 1: her
//   move this frame / +0x68, 2: dt / +0x68, else 1) up to 1, curved by +0x6C fadeInCurve when +0xAC fadeInCurved; 0x5F1060 FocusPoints_UpdateFadingOut lowers a fading-out
//   one by its fade-out rate (+0xB0 fadeOutType / +0xB4 fadeOutLength / +0xB8 fadeOutCurve / +0xF8 fadeOutCurved) and drops it once that would take it to 0 or below;
// - 0x5F12F0 FocusPoint_BlendLookPoint: the point = (look point + sum w p) / (1 + sum w) over both lists, w = +0x14 x 0.01 x the curved weight,
//   x curve +0x24 falloffCurve at (|her root - p| / +0x20 falloffDistance, clamped to [0, 1]) with flag 0x10; [U] a third list 0x5ED260 CameraFocus_AccumulateThirdList (+0x330, 32
//   entries of 0x80 bytes) that no camera trigger or focus point fills;
// - 0x6009C0 LaraCamera_UpdateLookDirection: the blend +0x204 moves toward the look-idle weight (0x5FFA90 LaraCamera_GetLookIdleWeight: 0 until 5 s after the last look input, 1 from
//   7 s) by at most 4 x dt, and the camera looks at mix(look point, that point, +0x204 lookIdleBlend).
vec3 World::updateFocusPoints(vec3 look, const CameraState& last, float idle, float stick, float move, float dt) {
    using Entry = OrbitState::FocusEntry;
    const vec3 root = player_.state().pos;
    const auto find = [&](const std::string& unit, int id) -> std::pair<const collision::FocusPoint*, vec3> {
        for (const auto& u : units_)
            if (u.data.name == unit && id >= 0 && size_t(id) < u.data.col.focusPoints.size()) return {&u.data.col.focusPoints[size_t(id)], u.offset};
        return {nullptr, vec3(0)};
    };
    // The view frustum of the last camera (0x5EA3D0 Camera_IsSphereInViewFrustum): the point in its frame within the half-angles, widened by the margin.
    const vec3 fwd = glm::length(last.target - last.position) > 1e-3f ? glm::normalize(last.target - last.position) : vec3(1, 0, 0);
    const vec3 right = glm::length(glm::cross(fwd, vec3(0, 0, 1))) > 1e-3f ? glm::normalize(glm::cross(fwd, vec3(0, 0, 1))) : vec3(0, -1, 0);
    const vec3 up = glm::cross(right, fwd);
    const float tanV = std::tan(glm::radians(fovDeg) / 2), tanH = tanV * 16.0f / 9.0f;
    const auto inView = [&](vec3 p, float margin) {
        const vec3 d = p - last.position;
        const float z = glm::dot(d, fwd), x = glm::dot(d, right), y = glm::dot(d, up);
        const auto inside = [&](float c, float t) { return (std::abs(c) - t * z) / std::sqrt(1 + t * t) <= margin; };
        return z >= -margin && inside(x, tanH) && inside(y, tanV);
    };
    std::vector<Entry> gathered;
    for (const auto& u : units_)
        for (size_t i = 0; i < u.data.col.focusPoints.size() && gathered.size() < 32; ++i) {
            const auto& f = u.data.col.focusPoints[i];
            const vec3 p = f.pos + u.offset;
            uint32_t flags = f.flags;
            if (std::ranges::any_of(orbit_.focusFlags, [&](const auto& g) { return g.second == int(i) && g.first == u.data.name; })) flags |= 0x20;
            if (!(flags & 0x24)) continue;
            if ((flags & 0x08) && !inView(p, f.viewMargin)) continue;
            if ((flags & 0x02) && glm::distance(root, p) >= f.radius) continue;
            if (flags & 0x01) {
                const vec3 d = p - last.position;
                if (const float len = glm::length(d); len > 1e-3f && col_.raycast(last.position, d / len, len, collision::kCameraMask)) continue;
            }
            gathered.push_back({u.data.name, int(i), 0, 0});
        }
    const auto same = [](const Entry& a, const Entry& b) { return a.unit == b.unit && a.id == b.id; };
    for (const Entry& g : gathered) { // 0x5F0DF0 FocusPoints_AddFadingIn
        bool found = false;
        for (const Entry& e : orbit_.focusIn) found = same(e, g);
        if (!found && orbit_.focusIn.size() < 32) orbit_.focusIn.push_back(g);
    }
    for (size_t i = 0; i < orbit_.focusIn.size();) { // 0x5F0E90 FocusPoints_MoveUngatheredToFadeOut: the last entry fills the hole and is tested next
        bool found = false;
        for (const Entry& g : gathered) found = same(g, orbit_.focusIn[i]);
        if (found) {
            ++i;
            continue;
        }
        if (orbit_.focusOut.size() < 32) orbit_.focusOut.push_back(orbit_.focusIn[i]);
        orbit_.focusIn[i] = orbit_.focusIn.back(), orbit_.focusIn.pop_back();
    }
    const auto rate = [&](const collision::FocusPoint::Fade& fade) {
        return fade.type == 0 ? stick * dt / fade.length : fade.type == 1 ? move / fade.length : fade.type == 2 ? dt / fade.length : 1.0f;
    };
    for (Entry& e : orbit_.focusIn) { // 0x5F0F70 FocusPoints_UpdateFadeIn
        const auto [f, offset] = find(e.unit, e.id);
        e.t = std::min(1.0f, e.t + (f ? rate(f->in) : 1.0f)), e.w = f && f->in.curved ? curve64(f->in.curve.data(), e.t) : e.t;
    }
    for (size_t i = 0; i < orbit_.focusOut.size();) { // 0x5F1060 FocusPoints_UpdateFadingOut
        Entry& e = orbit_.focusOut[i];
        const auto [f, offset] = find(e.unit, e.id);
        const float r = f ? rate(f->out) : 1.0f;
        if (e.t <= r) {
            e = orbit_.focusOut.back(), orbit_.focusOut.pop_back();
            continue;
        }
        e.t -= r, e.w = f && f->out.curved ? curve64(f->out.curve.data(), e.t) : e.t;
        ++i;
    }
    vec3 sum = look;
    float total = 1;
    for (const auto* list : {&orbit_.focusIn, &orbit_.focusOut}) // 0x5F12F0 FocusPoint_BlendLookPoint
        for (const Entry& e : *list)
            if (const auto [f, offset] = find(e.unit, e.id); f) {
                const vec3 p = f->pos + offset;
                float w = f->weight * 0.01f * e.w;
                if (f->flags & 0x10) w *= curve64(f->falloffCurve.data(), glm::distance(root, p) / f->falloff);
                sum += w * p, total += w;
            }
    const float step = std::clamp(idle - orbit_.focusBlend, -4 * dt, 4 * dt); // 0x6009C0 LaraCamera_UpdateLookDirection
    orbit_.focusBlend += step;
    return glm::mix(look, sum / total, orbit_.focusBlend);
}

// 0x5C32C0 Level_GetPrecipitationHeight: current unit and first neighbouring map with data.
int32_t World::precipitationHeight(vec3 p) const {
    constexpr int32_t none = formats::Unit::RainMap::kNone;
    if (units_.empty()) return none;
    const auto at = [p](const LoadedUnit& u) {
        const int32_t h = u.data.rainMap.height(p.x - u.offset.x, p.y - u.offset.y);
        return h == none ? h : h + int32_t(u.offset.z);
    };
    const int32_t best = at(currentUnit());
    for (const auto& u : units_)
        if (&u != &currentUnit())
            if (const int32_t h = at(u); h != none) return std::max(best, h);
    return best;
}

// 0x6FF200 Wetness_TickRegions, 0x6ED3F0 Wetness_ClampRegions and 0x6ED130 Wetness_UpdateBoneChain.
void Wetness::tick(float t, float rainSoak) {
    const float exposedRate = rainSoak > 0 ? kSoak * rainSoak * 0.1f : -kDry;
    for (int i = 0; i < kRegions; ++i)
        region[size_t(i)] = std::clamp(region[size_t(i)] + ((water >> i & 1) ? kSoak : exposedRate) * t, 0.0f, kMax);
    // Bones of a chain take the region value when it is higher; a wetter bone dries (kDry) only once the bone before it
    // dropped below 1 - 1 / (5 n), so drying runs down the chain. Returns the last bone's value before this tick.
    auto chain = [&](std::initializer_list<uint8_t> bones, int r, float prev) {
        const float start = 1.0f - 1.0f / (float(bones.size()) * 5.0f), v = region[size_t(r)];
        for (const uint8_t b : bones) {
            float& w = bone[b];
            const float cur = w;
            if (cur <= v || (prev < start && prev < cur && (w -= kDry * t) < v)) w = v;
            prev = cur;
        }
        return prev;
    };
    // Bone lists 0x85DC60 kLaraDirtBoneLists.. (Lara's skeleton): head/face, spine, pelvis, legs, arms, hands.
    const float head = chain({17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34,
                              35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51}, 6, 0.0f);
    const float hips = chain({1, 2, 3}, 4, chain({16, 52, 77, 102, 104, 103, 105, 15, 14}, 5, head));
    chain({9, 10}, 1, hips);
    const float thighs = chain({4, 5}, 1, hips);
    chain({11, 12, 13}, 1, thighs);
    chain({6, 7, 8}, 1, thighs);
    chain({78, 79, 97, 98, 99, 100, 101}, 3, head);
    const float arm = chain({53, 54, 72, 73, 74, 75, 76}, 3, head);
    chain({80, 81, 82, 84, 87, 90, 93, 83, 85, 88, 91, 94, 86, 89, 92, 95}, 2, arm);
    chain({55, 56, 57, 59, 62, 65, 68, 58, 60, 63, 66, 69, 61, 64, 67, 70}, 2, arm);
}

// Breath (tru.exe 0x755230 Player_UpdateBreathUnderwater): while the head is under water (state-chart variable 0x322; ours: the submerged swim states
// with root + 150 under the surface [I]) it drains a frame per frame from kAirSeconds; kDrownPeriodSeconds after it runs
// out Lara takes kDrownDamage x max health (type 3) and the period restarts. Out of it, it refills in kAirRefillSeconds.
// With scuba gear (World::scuba) it never drains. The drain is multiplied by state-chart property 0x392 (914) of the
// current state (0x6EEED0 Chart_GetStateFloatProperty; the chart root S0 has 1.0): only the under-water sprint state S159 overrides it, with
// {3, 1.5} [O lara.drm chart], so sprinting under water spends the breath 1.5 times as fast (88.9 s).
void World::tickAir(float dt) {
    const PlayerState& ps = player_.state();
    submerged_ = false;
    if (ps.water >= 0 && size_t(ps.water) < col_.markup.size()) {
        const float surf = waterSurface(col_.markup[size_t(ps.water)], vec2(ps.pos), double(ticks_) * kTickSeconds);
        switch (ps.state) {
        case State::SwimUnder:
        case State::SwimDodge:
        case State::SwimDive:
        case State::Surfacing:
        case State::SwimSplash: submerged_ = ps.pos.z + 150.0f < surf; break;
        default: break;
        }
    }
    if (health_.dead()) { air_ = 1.0f; return; }
    if (submerged_ && !scuba()) { // 0x6EEF50 Player_IsScubaInUse: with the tanks in use she is treated as out of the water
        air_ -= dt / kAirSeconds * (ps.clip == "swim_submerged_sprint" ? kAirSprintDrain : 1.0f);
        if (constexpr float period = kDrownPeriodSeconds / kAirSeconds; air_ <= -period) {
            air_ += period;
            damageLara(health_.max() * kDrownDamage, ps.pos, kDamagePeriodic);
        }
    } else {
        air_ = std::min(1.0f, std::max(0.0f, air_) + dt / kAirRefillSeconds); // 0x756C40 Player_RefillBreathSurfaced: a spent meter restarts at 0
    }
}

PlayerState World::interpolated(double alpha) const {
    const float t = float(alpha);
    PlayerState s = player_.state();
    s.pos = glm::mix(prev_.pos, s.pos, t);
    s.yaw = lerpAngle(prev_.yaw, s.yaw, t);
    s.pitch = glm::mix(prev_.pitch, s.pitch, t);
    s.roll = glm::mix(prev_.roll, s.roll, t);
    if (prev_.clip == s.clip) s.clipTime = prev_.clipTime + (s.clipTime - prev_.clipTime) * alpha;
    return s;
}

CameraState World::interpolatedCamera(double alpha) const {
    const float t = float(alpha);
    CameraState c = cam_;
    c.position = glm::mix(prevCam_.position, cam_.position, t);
    c.target = glm::mix(prevCam_.target, cam_.target, t);
    c.yaw = lerpAngle(prevCam_.yaw, cam_.yaw, t);
    c.pitch = glm::mix(prevCam_.pitch, cam_.pitch, t);
    c.up = glm::normalize(glm::mix(prevCam_.up, cam_.up, t));
    c.fovDeg = prevCam_.fovDeg > 0 && cam_.fovDeg > 0 ? glm::mix(prevCam_.fovDeg, cam_.fovDeg, t) : cam_.fovDeg;
    return c;
}

void World::updatePose(float dt, bool reset) {
    const PlayerState& s = player_.state();
    reset = reset || bones_.empty();
    // Light hit reactions are overlay clips (only the spine / head / arm-twist segments keyed, as deltas): played as a
    // full pose they left every other bone at bind, Lara in a T-pose (swimming: shark bites). They go on top of what
    // is showing (anim::AnimController additive layer).
    const bool overlay = s.clip.starts_with("hit_light_");
    // The chart drive's anim layer blend: sub-layer clips (the pattern's further anims) and this tick's weights.
    std::vector<const anim::Clip*> partners;
    for (const auto& n : s.blendClips) partners.push_back(anims_.find(n));
    if (reset) {
        anim_ = anim::AnimController(anims_.skeleton);
        if (overlay) anim_.play(anims_.find(s.water >= 0 ? "swim_submerged_idle" : "ng_idle"), 0, true); // [I] a base under it
        anim_.play(anims_.find(s.clip), 0, s.loop, s.clipRate, s.clipTime, overlay, anims_.find(s.clipMix), s.mix, s.mirror,
                   std::move(partners), s.blendWeights);
        hair_ = anim::HairSim(anims_.hair, anims_.skeleton, laraHair());
    } else {
        anim_.update(dt);
        // Player::play changed the clip (or restarted it): fade the new one in over what is showing.
        if (s.clip != prev_.clip || s.loop != prev_.loop || s.clipRate != prev_.clipRate || s.clipTime < prev_.clipTime ||
            s.clipMix != prev_.clipMix || s.mix != prev_.mix || s.mirror != prev_.mirror || s.blendClips != prev_.blendClips)
            anim_.play(anims_.find(s.clip), clipBlend(prev_.clip, s.clip).blendSeconds, s.loop, s.clipRate, s.clipTime, overlay,
                       anims_.find(s.clipMix), s.mix, s.mirror, std::move(partners), s.blendWeights);
        else {
            anim_.setTime(s.clipTime); // the player's clock is authoritative (root motion comes from it)
            if (s.blendWeights != prev_.blendWeights) anim_.setWeights(s.blendWeights); // the chart moves them every tick
        }
    }
    auto local = anim_.pose();
    flinchLayer(local); // anim section 1 (the weapon layer replaces the upper body on top of it)
    aimLayer(local, reset ? 0 : dt);
    throwLayer(local);
    grappleLayer(local);
    if (!local.empty()) local[0] = {{0, 0, 0}, {1, 1, 1}, glm::make_vec3(anims_.skeleton.bones[0].pivot)}; // root motion is in pos
    auto m = anim::worldMatrices(anims_.skeleton, local);
    limbLocks(local, m);
    // Her death ragdoll (combat_.ragdoll*) starts from the death clip's last pose once it is done: tru.exe's death state
    // builds it (0x6F1400 Lara_StartDeathRagdoll -> 0x4F1920 Ragdoll_Build) on message 1 (0x75B000 DeathState::HandleMessage; [I] sent at the clip's end), or at once for death types 3 /
    // 4 (DeathState_Entry 0x75AA50: 3 builds it, 4 plays the death request Lara data +0xB9C deathRequest and builds it, both a 90-frame
    // wipe; 1 is a 210-frame one with no ragdoll; < 0 a request of its own) [O decomp]. A fatal landing is type 4: the Wine
    // death fall (l3_main_bedroom, fall 2500) entered the death state at tick 45, ran the death clip's sound records at
    // 45..48 and the ragdoll's joint sounds from tick 52 [O-runtime]; ours: kDamageAbsolute deaths (fall damage) start
    // it with the clip [I: the types of the other deaths, e.g. gunfire, are not decoded]. Each segment then follows its
    // nearest ancestor-or-self that starts a bone, with its offset in that pose (as ai::Enemy). Respawn timing is unchanged.
    if (const auto& rd = anims_.ragdoll; rd && s.state == State::Dead && !health_.scriptDeath()) {
        const anim::Clip* clip = anims_.find(s.clip);
        const bool atOnce = health_.lastType() == kDamageAbsolute;
        if (!combat_.ragdollPhase && (atOnce || !clip || s.clipTime >= clip->durationSeconds())) {
            combat_.ragdoll.clear();
            for (const auto& b : rd->bones) combat_.ragdoll.push_back(m[size_t(b.segment)]);
            combat_.ragdollPhase = 1;
        }
        if (combat_.ragdollPhase && combat_.ragdoll.size() == rd->bones.size()) {
            const auto& sk = anims_.skeleton.bones;
            std::vector<int> owner(sk.size(), 0);
            auto out = m;
            for (size_t k = 0; k < sk.size() && k < m.size(); ++k) {
                const auto own = std::ranges::find(rd->bones, int(k), &physics::RagdollBone::segment);
                owner[k] = own != rd->bones.end() ? int(own - rd->bones.begin()) : sk[k].parent >= 0 ? owner[size_t(sk[k].parent)] : 0;
                out[k] = combat_.ragdoll[size_t(owner[k])] * glm::inverse(m[size_t(rd->bones[size_t(owner[k])].segment)]) * m[k];
            }
            m = std::move(out);
        }
    }
    const glm::mat4 toWorld = player_.modelMatrix(s.pos, s.yaw, s.pitch, s.roll);
    if (reset) hair_.reset(m, toWorld);
    else hair_.step(m, toWorld, dt);
    hair_.apply(m, toWorld);
    prevBones_ = reset ? m : std::move(bones_);
    bones_ = std::move(m);
}

namespace {
// Her locomotion chart's property 0x645 (PSCCF_ScriptContextualAnimAllowed, condition 0x21B = 0x765FD0; the upper-body
// chart's own 0x645 is type 43, a link to the locomotion chart's value, 0x785BF6 StateChart_GetPropertyValue+0x66) is set on the ground family S9 (idle,
// walk, run, turns, run start / stop, standing jump take-off), the landings S1279 / S1284, crouch S80-S87, slopes S814,
// wall hug / beam S1232 and hurdles S875 [O lara.drm chart]; clear (root S0) everywhere else. Its transitions into S90
// also need PSCCF_OnGround (0x201; T11 / T10) or condition 0x1F5 (T24 / T23) [U: 0x1F5 has no registry entry: the
// swimming families S101 / S217 that set 0x645 are left out].
bool scriptAnimAllowed(const PlayerState& s) {
    if (s.water >= 0) return false;
    switch (s.state) {
    case State::Idle: case State::Walk: case State::Run: case State::Stop: case State::Turn: case State::JumpPrep:
    case State::Land: case State::Crouch: case State::Slide: case State::WallHug: case State::Beam: return true;
    default: return false;
    }
}
} // namespace

// larabase 21 / 22 (0x777B10 LaraBase_RequestUpperBodyAnim / 0x777B70 LaraBase_RequestUpperBodyAnimAlt) store a pattern at her upper-body chart's +0x488 scriptPattern and post 0x1DA / 0x1DB. That
// chart (lara.drm player data +0x12530 upperBodyChart_12530: 103 states) lists both in its root S0's events: 0x1DA -> T11, 0x1DB -> T10 (flag 4:
// also re-entering S90 from S90 itself), both into S90 while 0x645 holds; S4 (combat), S71 (grapple) and S86 (wrestle)
// swallow them, S87 is entered in combat mode. S90's entry action 0x641 (0x760530 PSCPF_PlayScriptUpperBodyAnim) plays the pattern on anim section 1
// (0x444BA0 AnimComponent_PlayAnimRequest -> 0x4428A0 AnimLayer_PlayPattern) when 0x645 holds; S90 returns to S0 when its clip is done (condition 0xC9, T171) or 0x645 drops
// (T193), and S0's entry request 121 (no animation, blend 4) sets the section's target weight 0, crossfading over the
// last pattern's +0x1B nextBlend frames instead (the next request's override, docs/formats/ANIMATION.md). Wine (l3_main_bedroom
// volume 4529, tools/wine-ref helper `section`): the section weight rises 0.25 per 30 Hz frame on entry (the pattern's
// blend 4), falls 0.2 per frame on the return to S0 (fire_* +0x1B = 5); standing in the volume the clip ends, S0 lasts
// one frame and the next 0x1DA re-enters S90 (the clip restarts, the weight stays 1); a side change (0x1DB) restarts it
// at once. [I] Combat mode = a weapon out; carrying a portable (S91 lists neither message) blocks it too.
void World::tickFlinch(float dt) {
    FlinchState& f = flinch_;
    const auto& patterns = anims_.patterns;
    const auto& s = player_.state();
    const bool allowed = scriptAnimAllowed(s) && !combat_.drawn && combat_.drawT <= 0 && held_ == 0;
    // S91 owns the same upper-body section as S90. The swimming legs keep their
    // stroke while the hands follow the portable's independent idle / carry loop.
    // PC collect971 ticks 141–143: S155 ends pickup at weight 0. S154 blends to 0.5, then 1.
    const bool carrying = s.water >= 0 && s.state == State::SwimUnder && prev_.state != State::Melee;
    const auto* held = held_ && carrying ? script_.find(held_) : nullptr;
    const auto* def = held ? portableDef(held->name) : nullptr;
    const auto* request = def ? def->stateClip(true, s.clip == "swim_submerged_idle" ? 1 : 2) : nullptr;
    const auto* name = request ? def->clip(request->clip) : nullptr;
    const auto* carryClip = name ? anims_.find(*name) : nullptr;
    constexpr size_t kS0Request = 121;
    if (carryClip) {
        if (!flinchAnim_.layers() || flinchAnim_.layerStates().back().clip != carryClip || f.target == 0)
            flinchAnim_.play(carryClip, request->blendFrames / 30.0f, true, 1, request->startFrame / 30.0);
        f.playing = false; // S90 is blocked while carrying
        f.target = 1;
        f.step = request->blendFrames ? 1.0f / request->blendFrames : 1.0f;
    } else if (!f.playing && f.target > 0) {
        // S1303 releases the section over S0's blend (8 ticks on the PC).
        const auto out = kS0Request < patterns.size() ? patterns[kS0Request].blend : 0;
        f.target = 0;
        f.step = out ? 1.0f / out : 1.0f;
    }
    flinchAnim_.update(dt);
    if (f.playing) {
        const auto& layers = flinchAnim_.layerStates();
        const bool done = layers.empty() || !layers.back().clip ||
                          (!layers.back().loop && layers.back().time >= layers.back().clip->durationSeconds());
        if (done || !allowed) {
            f.playing = false;
            const uint8_t next = f.playingPattern < patterns.size() ? patterns[f.playingPattern].nextBlend : 0xFF;
            const uint8_t out = next != 0xFF ? next : kS0Request < patterns.size() ? patterns[kS0Request].blend : 0;
            f.target = 0, f.step = out ? 1.0f / out : 1.0f;
        }
    }
    for (const auto& post : script_.playerAnimPosts()) {
        f.pattern = post.pattern;
        if (!allowed || (f.playing && post.message != 0x1DBu) || post.pattern >= patterns.size()) continue;
        const AnimLibrary::Pattern& p = patterns[post.pattern];
        const anim::Clip* clip = anims_.find(p.clip);
        if (!clip) continue;
        // the clip is at its start frame when the crossfade ends: it starts at start - blend, cut at 0 (0x441FB0 AnimLayer_StartClip)
        flinchAnim_.play(clip, p.blend / 30.0f, p.mode == 2, p.rate, std::max(0, p.start - p.blend) / 30.0);
        f.playing = true, f.playingPattern = post.pattern;
        f.target = 1, f.step = p.blend ? 1.0f / p.blend : 1.0f;
    }
    const float move = f.step * dt * 30.0f;
    f.weight = f.weight < f.target ? std::min(f.target, f.weight + move) : std::max(f.target, f.weight - move);
    if (!f.playing && f.weight <= 0 && flinchAnim_.layers()) flinchAnim_ = anim::AnimController(anims_.skeleton);
}

// Anim section 1 over the pose: its clip replaces segments kUpperSectionFirst..kUpperSectionLast (mask weight 1) by the
// section's weight.
void World::flinchLayer(std::vector<anim::LocalTransform>& local) const {
    if (flinch_.weight <= 0 || !flinchAnim_.layers() || local.size() <= size_t(kUpperSectionLast)) return;
    const auto p = flinchAnim_.pose();
    for (size_t i = kUpperSectionFirst; i <= size_t(kUpperSectionLast) && i < p.size(); ++i)
        local[i] = anim::blend(local[i], p[i], flinch_.weight);
}

// tru.exe gives Lara 30 cdc::GenericLimbLockController records (lara.drm object data +0x5C8 limbLockCount; Ik.hpp). Which are on:
// - the foot records 13 / 15 (type 1) from the start (flags 1 | 2), in every state but the ones whose state-chart
//   property 0x142 turns all locks off (0x767390 PlayerState_ApplyLimbLockProperties: rappel, ladder, pillar, perch, wall jump, swim climb-out, ...); and
//   each tick only through the gate 0x6EFD60 Player_FootLocksAllowed: a type-1 lock needs an instance under her feet (player +0x610 carrierInstance, set by
//   the floor query when the floor is an object), a floor that carried her this tick (+0x11CC floorMovedThisTick) or a mount (+0xF00).
//   On unit terrain her feet follow the clip alone [O].
// - the hand records 4 / 7 (type 7, the ledge's polyline at her place on it) by property 0x141 of the ledge hang
//   states S460 / S530 / S531 [O]; the shimmy, corner and climb states leave the hands to their clips.
// - the head (0x6FD080 Lara_HeadLookAt) to the combat target's marker 0xB, or to a script's look-at point (player message 0x72) [O];
//   ours: the target's aim point, weighted by the weapon layer's ramp [I]; the scripted point is not wired.
// - the arms: see the dual-target note below.
// Ours fades nothing in or out (the records' 2 / 3 frames): the passes keep no state, so a pose depends on the game
// state alone [I].
void World::limbLocks(std::vector<anim::LocalTransform>& local, std::vector<glm::mat4>& bones) {
    ik_ = {};
    const PlayerState& s = player_.state();
    const auto& sk = anims_.skeleton;
    if (local.size() != sk.bones.size() || bones.size() != sk.bones.size() || s.state == State::Dead) return;
    const glm::mat4 toWorld = player_.modelMatrix(s.pos, s.yaw, s.pitch, s.roll);
    const Tuning& t = player_.tuning();
    switch (s.state) {
    case State::Idle: case State::Walk: case State::Run: case State::Stop: case State::Turn: case State::Land:
    case State::JumpPrep: case State::Crouch: case State::Use: case State::Block: case State::Hit:
        if (const auto g = col_.groundProbe(s.pos + vec3(0, 0, t.stepUp), t.stepUp + t.stepDown); g && g->dynamic >= 0) {
            ik_.feet = true;
            ik_.plant = plantFeet(sk, local, bones, toWorld, col_, anims_.ik, t.minFloorNormalZ);
        }
        break;
    case State::Hang:
        if ((s.clip == "ledgeb_idle" || s.clip == "ledgeu_idle") && s.savingGrab <= 0 && s.ledge >= 0 && size_t(s.ledge) < col_.markup.size()) {
            const auto& line = col_.markup[size_t(s.ledge)].points;
            ik_.hands = true;
            // a drawn gun's one-hand aim clips (ledgeb_1haim*) carry her hold arm and gun arm: the lock fades out as the weapon layer fades in
            ik_.handBefore = lockHands(sk, local, bones, toWorld, line, anims_.ik, 1.0f - combat_.drawT);
            ik_.handAfter = lockHands(sk, local, bones, toWorld, line, anims_.ik, 0);
        }
        break;
    default: break;
    }
    if (combat_.target && combat_.drawT > 0 && s.state != State::Melee && s.state != State::Knocked) {
        ik_.look = true;
        ik_.lookAngles = lookAt(sk, local, bones, toWorld, combat_.target->aimPoint(), anims_.ik, combat_.drawT);
    }
    // Dual targeting (0x7035F0 Combat_GetArmSecondTarget gives the second target to an arm's aimer): the weapon layer's grid has both arms on the
    // primary target; her left arm (the gun World::fire sends at the second target) goes over to it [I: by a swing at
    // the shoulder, at most a quarter turn; the original's per-arm aim blend is not decoded].
    if (combat_.target && combat_.second && combat_.drawT > 0 && s.state != State::Melee && s.state != State::Knocked)
        ik_.secondArm = aimArm(sk, local, bones, toWorld, anims_.ik.hand[0], combat_.aimPoint, combat_.second->aimPoint(),
                               kPi / 2, combat_.drawT);
}

std::optional<vec3> World::boneWorld(int bone) const {
    if (bone < 0 || size_t(bone) >= bones_.size()) return std::nullopt;
    const PlayerState& s = player_.state();
    return vec3(player_.modelMatrix(s.pos, s.yaw, s.pitch, s.roll) * bones_[size_t(bone)][3]);
}

std::vector<glm::mat4> World::pose(double alpha) const {
    std::vector<glm::mat4> out(bones_.size());
    for (size_t i = 0; i < out.size(); ++i) out[i] = mixBone(prevBones_[i], bones_[i], float(alpha));
    return out;
}

std::optional<Spawn> findSpawn(const cdc::BigfileSet& bigfile, const cdc::Drm& unit) {
    const auto u = formats::parseUnit(unit);
    const auto listBytes = bigfile.read("\\tr8\\pc-w\\objectlist.txt");
    const auto names = listBytes ? formats::parseObjectList({reinterpret_cast<const char*>(listBytes->data()), listBytes->size()})
                                 : std::map<uint16_t, std::string>{};
    const formats::Intro* pick = nullptr;
    for (const auto& in : u.intros) {
        const auto n = names.find(in.objectId);
        if (n != names.end() && n->second == "player") { pick = &in; break; }
    }
    if (!pick && !u.intros.empty()) pick = &u.intros.front();
    if (!pick) return std::nullopt;
    // Intro rotation z is the model yaw; model -Y is forward, so heading = rot.z - 90 degrees.
    return Spawn{{pick->position[0], pick->position[1], pick->position[2]}, pick->rotation[2] - kPi / 2,
                 names.count(pick->objectId) && names.at(pick->objectId) == "player"};
}

uint64_t World::stateHash() const {
    uint64_t h = 1469598103934665603ull;
    for (const auto& [name, part] : stateParts()) h = (h ^ part) * 1099511628211ull;
    return h;
}

std::vector<std::pair<std::string, uint64_t>> World::stateParts(bool compareSave) const {
    std::vector<std::pair<std::string, uint64_t>> out;
    uint64_t h = 0;
    auto part = [&](std::string name) { out.emplace_back(std::move(name), 0), h = 1469598103934665603ull; };
    auto bytes = [&](const void* p, size_t n) { // FNV-1a over 64-bit words, then the tail bytes
        const auto* c = static_cast<const unsigned char*>(p);
        for (; n >= 8; c += 8, n -= 8) {
            uint64_t w;
            std::memcpy(&w, c, 8);
            h = (h ^ w) * 1099511628211ull;
        }
        for (; n; ++c, --n) h = (h ^ *c) * 1099511628211ull;
        out.back().second = h;
    };
    auto add = [&](const auto& v) { bytes(&v, sizeof v); }; // padding-free values only (scalars, glm types)
    auto str = [&](const std::string& s) { bytes(s.data(), s.size()), add(s.size()); };
    const PlayerState& s = player_.state();
    part("player");
    // A markup of an object by its owner (uid, item): its index in the merged list depends on when the object was first
    // placed (streaming, a load), as a save names it; unit markup by its index.
    const auto markup = [&](int index) {
        if (const auto o = index >= 0 ? markupOwner(index) : std::nullopt; o && o->first.starts_with('@')) str(o->first), add(o->second);
        else add(index);
    };
    add(ticks_), add(s.state), add(s.pos), add(s.yaw), add(s.vel), add(s.clipTime), add(s.clipRate), add(s.pitch), markup(s.ledge);
    add(s.ledgeT), add(s.water), markup(s.climbHold), add(s.climbNormal), add(s.grappleUid), add(s.ropeLength), str(s.clip);
    add(s.loop), str(s.clipMix), add(s.mix), add(s.mirror), add(s.ledgeSeg), add(s.ledgeSide), add(s.runJump), add(s.regrabCooldown), add(s.savingGrab);
    add(s.flight), add(s.fallStartZ), add(s.fallHeight), add(s.climbStance), add(s.climbWarp), add(s.climbFrom), add(s.climbTo);
    add(s.climbYawFrom), add(s.climbYawTo), add(s.grappleAnchor), add(s.grappleKind), add(s.sprintUsed);
    if (s.grappleUid && s.grappleHitOffset != vec3(0)) add(s.grappleHitOffset);
    if (releasingHook_) add(releasingHook_);
    if (s.wallDriveTicks) add(s.wallDriveTicks);
    if (s.state == State::GrapplePull)
        add(s.stroke.ticks), add(s.stroke.slow), add(s.stroke.pitch), add(s.stroke.effort), add(s.stroke.carrierSpeed);
    add(s.ropeBends), add(s.polePara), add(s.ropeMax);
    add(s.jumpStart), add(s.jumpTime), add(s.jumpAimed), add(s.wallJumps), add(s.wallTime), add(s.jumpLedge), add(s.jumpFromLedge);
    add(s.jumpVel0), add(s.jumpStick0), add(s.grappleRecoil), add(s.grappleUnequip);
    markup(s.aimMarkup), add(s.aimSeg), add(s.aimT), add(s.aimSide), add(s.aimLeft), add(s.aimPerch), add(s.jumpQuery);
    if (compareSave) {
        add(s.clipStart), add(s.aimFlags), add(s.aimClass), add(s.beamStopped), add(s.fastAgain), add(s.takeOffWait);
    }
    for (const ButtonTime* b : {&s.buttons.jump, &s.buttons.interact, &s.buttons.drop, &s.buttons.grapple})
        add(b->down), add(b->edge), add(b->time), add(b->buffer);
    add(s.droppedPole), add(s.fallStall), add(s.runOffHold), add(s.landTime), add(s.prepTime), add(s.prepRun), add(s.prepInPlace), add(s.pullWait), add(s.runTime);
    const auto& ba = s.balance;
    add(ba.build), add(ba.aboutFall), add(ba.grace), add(ba.unbal), add(ba.bal), add(ba.notImprove), add(ba.full), add(ba.clock);
    add(ba.lastFlip), add(ba.period), add(ba.ref), add(ba.stickYaw), add(ba.blend), add(ba.lean), add(ba.side), add(ba.osc), add(ba.fall);
    for (size_t i = 0; i < s.ropeBends; ++i) {
        add(s.ropeBend[i]), add(s.ropeBendClear[i]);
        if (s.ropeBendOn[i]) add(s.ropeBendOn[i]), add(s.ropeBendLocal[i]);
    }
    const auto& hu = s.hurdle;
    add(hu.next), add(hu.mix), add(hu.alt), add(hu.draw), add(hu.drawOff), add(hu.edge), add(hu.out), add(hu.h), add(hu.endZ);
    add(hu.farLedge), add(hu.farSeg), add(hu.farT), add(hu.farSide);
    add(health_.value()), add(air_), add(combat_.ragdollPhase);
    for (const auto& m : combat_.ragdoll) add(m);
    part("camera");
    add(cam_.position), add(cam_.target), add(cam_.yaw), add(cam_.pitch), add(cam_.up), add(cam_.fovDeg), add(blendOut_);
    if (blendOut_ > 0)
        add(blendDuration_), add(blendFrom_.position), add(blendFrom_.target), add(blendFrom_.up), add(blendFrom_.fovDeg);
    add(splineCameraActive());
    part("bones");
    for (const auto& m : bones_) add(m);
    for (size_t i = 0; i < physics_.bodies.size(); ++i) {
        const auto& b = physics_.bodies[i];
        part("body " + std::to_string(i)), add(b.pos), add(b.rot), add(b.vel), add(b.angVel);
    }
    // An object can have several colliders (an uber object's sections: the bedroom doors' leaf and ring): each part gets
    // its ordinal among its object's colliders, so a comparison by name (SelfTest save.restored) pairs like with like.
    std::map<int32_t, int> colliderOrdinal;
    for (size_t i = 0; i < col_.dynamics.size(); ++i) {
        const int32_t id = col_.dynamics[i].id;
        part("dynamic " + std::to_string(id) + " " + std::to_string(colliderOrdinal[id]++)), add(col_.dynamics[i].transform);
        if (compareSave) add(bool(col_.dynamics[i].shape));
    }
    for (const auto& o : script_.objects()) {
        part("object " + std::to_string(o.uid) + " " + o.name);
        add(o.uid), add(o.state), add(o.t), add(o.pos), add(o.offset), add(o.body), add(o.inside), add(o.hidden), add(o.dead);
        if (o.hiddenGroups) add(o.hiddenGroups);
        if (o.spline) add(o.spline->t), add(o.spline->dir), add(o.spline->playing);
        if (o.joint) add(o.joint->position);
        add(o.loose);
        if (o.graph) add(o.graph->state), add(o.graph->transition), add(o.graph->frames), add(o.graph->clip), add(o.graph->t);
        if (o.script) {
            for (const auto& [k, v] : o.script->fields) add(k), add(v);
            for (const auto& [k, v] : o.script->properties) add(k), add(v);
        }
    }
    for (const auto& e : enemies_.all()) {
        const auto& es = e->state();
        part("enemy " + std::to_string(e->uid()));
        add(e->uid()), add(es.mode), add(es.pos), add(es.yaw), add(es.clipTime), add(es.health), str(es.clip), add(es.ragdollPhase);
        if (const auto& p = es.scriptedPoint) add(p->pos), add(p->facing), add(p->look), add(p->mode), add(es.patrolIndex);
        if (es.preferredTarget) add(es.preferredTarget), add(es.targetScore);
        for (const auto& m : es.ragdoll) add(m);
        for (const auto& m : es.pieces) add(m);
    }
    if (compareSave) {
        // On leaving a room an uber can still be resident. A fresh load holds its identical record in
        // uberSaved_ until the room streams back. Compare the complete state in both representations.
        const auto saved = serializeUbers();
        for (const auto& [uid, record] : saved.items()) part("uber " + uid), str(record.dump());
        const auto enemies = enemies_.serialize();
        for (const auto& [uid, group] : enemies.at("generators").items()) part("generator " + uid), str(group.dump());
        for (const char* key : {"disabledCover", "obstacles"}) part(key), str(enemies.at(key).dump());
        for (const auto& [unit, record] : enemies_.disabledLinks()) part("disabled nav link " + unit + " " + std::to_string(record)), add(record);
    } else for (const auto& [uid, rt] : uberRuntime_) {
        part("uber " + std::to_string(uid));
        add(uid), add(rt.fired), add(rt.commanded);
        for (const auto& s : rt.sections) add(s.state), add(s.transition), add(s.time), add(s.length), add(s.clip), add(s.clipTime), add(s.rate), add(s.loop), add(s.model), add(s.carry);
        for (const auto& [index, j] : rt.joints) {
            add(index), add(j.x), add(j.v), add(j.lo), add(j.hi), add(j.speed), add(j.force), add(j.motor), add(j.limited);
            if (j.awakeFrames != j.sleepDelay) add(j.awakeFrames);
        }
        for (const auto& [l, offset] : rt.links) {
            add(l);
            if (!offset) add(false);
            else if (*offset != 0) add(*offset);
        }
        for (const auto& w : rt.watches) add(w.section), add(w.joint), add(w.range), add(w.mode), add(w.inside);
    }
    part("held"), add(held_);
    for (const int32_t uid : stowed_) part("stowed " + std::to_string(uid)), add(uid);
    for (const auto& [uid, in] : inserted_) {
        part("inserted " + std::to_string(uid)), add(uid), add(in.receptacle), add(in.section);
        if (in.relative) add(*in.relative);
    }
    for (const auto& [uid, slide] : slides_) part("slide " + std::to_string(uid)), add(uid), add(slide.x), add(slide.v);
    for (const int32_t uid : placed_) part("placed " + std::to_string(uid)), add(uid);
    for (const auto& [uid, w] : waterStates_) {
        part("water " + std::to_string(uid));
        add(uid), add(w.surface), add(w.target), add(w.rate), add(w.source), add(w.sink), add(w.strength), add(w.sourceAt), add(w.sinkAt);
    }
    for (const auto& [uid, d] : waterDamage_) part("water damage " + std::to_string(uid)), add(uid), add(d.amount), add(d.frames);
    for (const auto& [uid, b] : boats_) // only once a yacht's wheel was taken (Boat.cpp)
        part("boat " + std::to_string(uid)), add(b.phase), add(b.helm), add(b.t), add(b.throttle), add(b.rudder), add(b.coast), add(b.from), add(b.fromYaw), add(b.vel), add(b.spin);
    return out;
}

// tru.exe: a water volume instance (object `watervolume`) gets a type-10 markup box (0x5D7130 TRMarkupManager::AddWaterVolumeBox, MUD flag
// 0x100000): centred on the instance, rotated with it, half extents = intro data +0x54 halfExtentX/+0x58 uniqueId/+0x5C halfExtentZ (the centre
// offsets +0x60 initialAnim/+0x64 splineMode are 0 in all 82 units); the water data takes bottom/top from that box (0x69D350 WaterVolume_InitFromMarkup) and the
// surface is its top [O: l2_cliffclimb's sea 2563 tops out at z 108, l7_arctic_sea's 11 volumes, l4_pool 2661.5
// under the goo plane at 2699]. The player tests its water probe box against those (0x710A20 Player_FindWaterVolume).
// Markup points: {world AABB min, world AABB max (max.z = surface), centre, half extents, (cos yaw, sin yaw, 0),
// 4 x wave (kx, ky, speed), 4 x (wave height, 0, 0), sink, source, (flow strength, radius, flat), (source id, sink id, priority)}
// (kWaterSink.. in Game.hpp). Only yaw rotations occur (l5_valaskjalf, l7_yggdrasil_end).
std::vector<collision::Markup> findWater(const cdc::BigfileSet& bigfile, const cdc::Drm& unit) {
    const auto u = formats::parseUnit(unit);
    const auto listBytes = bigfile.read("\\tr8\\pc-w\\objectlist.txt");
    if (!listBytes) return {};
    const auto names = formats::parseObjectList({reinterpret_cast<const char*>(listBytes->data()), listBytes->size()});
    std::vector<collision::Markup> out;
    for (const auto& vol : u.intros) {
        const auto n = names.find(vol.objectId);
        if (n == names.end() || n->second != "watervolume" || !vol.data) continue;
        const auto& bytes = unit.sections.at(vol.data->section).data;
        if (vol.data->offset + 0xB0 > bytes.size()) continue;
        const auto f = [&](size_t o) { float v; std::memcpy(&v, bytes.data() + vol.data->offset + o, 4); return v; };
        const auto s16 = [&](size_t o) { int16_t v; std::memcpy(&v, bytes.data() + vol.data->offset + o, 2); return v; };
        const vec3 half(f(0x54), f(0x58), f(0x5C));
        const vec3 c(vol.position[0], vol.position[1], vol.position[2]);
        const float cs = std::cos(vol.rotation[2]), sn = std::sin(vol.rotation[2]);
        const vec3 ext(std::abs(cs) * half.x + std::abs(sn) * half.y, std::abs(sn) * half.x + std::abs(cs) * half.y, half.z);
        auto& m = out.emplace_back(collision::Markup{10, uint16_t(vol.uniqueId), {c - ext, c + ext, c, half, vec3(cs, sn, 0)}});
        // 0x6AC720 WaterVolume_TypeHookInit reads the hook data = intro data + 4. Depth +0x34 waterDepth > 0: the surface that far over the bottom (0 in
        // every unit: the box top). Waves: +0x4E waterFlags bit 1 on; +0x6C splineClipStart height scale; wave i: kx +0x70 flags_70 + 8i, ky +0x74 waveKy + 8i, height
        // share +0x90 waveHeightShare + 4i, speed +0xA0 waveSpeed + 4i (rad/s) (l1_seatop / l2_cliffclimb / l1_ship_exterior / l6_ship_exterior's
        // seas); without bit 1 the heights are 0.
        if (f(0x34) > 0) m.points[1].z = m.points[0].z + f(0x34);
        const bool waves = s16(0x4E) & 2;
        for (int i = 0; i < 4; ++i) m.points.push_back(waves ? vec3(f(0x70 + 8 * i), f(0x74 + 8 * i), f(0xA0 + 4 * i)) : vec3(0));
        for (int i = 0; i < 4; ++i) m.points.push_back({waves ? f(0x6C) * f(0x90 + 4 * i) : 0.0f, 0, 0});
        // Current (waterFlow): source / sink marker ids +0x38 flowSourceMarker / +0x3A flowSinkMarker (>= 1 on), strength +0x3C initialGraphState (units per 30 Hz frame), radius
        // +0x40 scale, +0x4E bit 0 = horizontal only. A marker id names the last intro whose +0x52 markerId is it (0x69D690 WaterVolume_ResolveFlowMarkers); none: (0, 0, 0).
        const int16_t source = s16(0x38), sink = s16(0x3A);
        vec3 at[2]{vec3(0), vec3(0)};
        for (const auto& i : u.intros)
            for (int k = 0; k < 2; ++k)
                if (int(i.marker) == (k ? source : sink)) at[k] = vec3(i.position[0], i.position[1], i.position[2]);
        m.points.push_back(at[0]), m.points.push_back(at[1]);
        m.points.push_back({f(0x3C), f(0x40), float(s16(0x4E) & 1)});
        // 0x6AC7CD copies hook +0x48 to WaterData +0xC0. The player compares that short as signed.
        m.points.push_back({float(source), float(sink), float(s16(0x4C))});
        // 0x6AC827: hook +0x0E -> WaterData +0xB8. 0x6C127C resolves only positive signed IDs.
        if (const int16_t surface = s16(0x12); surface > 0) m.points.push_back({float(surface), 0, 0});
    }
    return out;
}

// tru.exe 0x6ACB60 WaterVolume_GetFlow (Lara's swim velocity 0x755A00 PSCAF_AnalogLocomotionVelocity_Update adds it, floating bodies 0x6AD070 WaterVolume_UpdateContents take it as the fluid velocity):
// toward the sink / away from the source at the strength, within `radius` of them (or of the source -> sink line)
// and everywhere for radius 0; farther out it falls off as (radius / d)^2 and, between two markers, the push from
// the source and the pull to the sink share it by the position along the line (past either end it turns back).
vec3 waterFlow(const collision::Markup& m, vec3 p) {
    if (m.points.size() <= kWaterIds) return vec3(0);
    const vec3 sink = m.points[kWaterSink], source = m.points[kWaterSource], k = m.points[kWaterFlow];
    const int src = int(m.points[kWaterIds].x), snk = int(m.points[kWaterIds].y);
    const float strength = k.x * 30.0f, radius = k.y, surface = m.points[1].z;
    if (strength == 0 || src == snk || (src < 1 && snk < 1)) return vec3(0);
    const auto falloff = [&](float d) { return radius > 0 && d > radius ? (radius / d) * (radius / d) : 1.0f; };
    const auto unit = [](vec3 v) { const float l = glm::length(v); return l > 0 ? v / l : vec3(0); };
    const auto flat = [&](vec3 v) { return surface - p.z < 64.0f ? vec3(v.x, v.y, 0) : v; }; // at the surface: no lift
    vec3 out(0);
    if (snk < 1) {
        out = unit(flat(p - source)) * strength * falloff(glm::length(p - source));
    } else if (src < 1) {
        out = unit(sink - p) * strength * falloff(glm::length(sink - p));
    } else {
        const vec3 axis = sink - source;
        const float length = glm::length(axis);
        if (length == 0) return vec3(0);
        const vec3 dir = axis / length, a = p - source, b = sink - p;
        const float along = glm::dot(a, dir), off = std::sqrt(std::max(0.0f, glm::dot(a, a) - along * along));
        if (radius <= 0 || off <= radius) {
            out = dir * strength;
        } else {
            const float s = strength * falloff(off), t1 = 1 - along / length, t2 = 1 - glm::dot(b, dir) / length;
            // the source's push is level at the surface throughout, the sink's pull only past the sink
            const vec3 push = t1 > 1 ? -s * unit(flat(a)) : t1 >= 0 ? t1 * s * unit(flat(a)) : vec3(0);
            const vec3 pull = t2 > 1 ? -s * unit(flat(b)) : t2 >= 0 ? t2 * s * unit(b) : vec3(0);
            out = push + pull;
        }
    }
    if (k.z != 0) out.z = 0;
    return out;
}

namespace {
float waveSeconds(double seconds) { return float(std::fmod(seconds, 628.3185307179586)); } // 0x6C10D0 WaterVolume_Process: fmod(t, 200 pi)
} // namespace

float waveHeight(const collision::Markup& m, vec2 xy, double seconds) {
    if (m.points.size() < 13) return 0;
    const float t = waveSeconds(seconds);
    float h = 0;
    for (int i = 0; i < 4; ++i) {
        const vec3 w = m.points[size_t(5 + i)];
        h += m.points[size_t(9 + i)].x * (std::sin(w.x * xy.x + w.y * xy.y + w.z * t) - 1.0f);
    }
    return h;
}

namespace {
SeaSwell gSeaSwell = nullptr;
const void* gSeaSwellUser = nullptr;
} // namespace

void setSeaSwell(SeaSwell fn, const void* user) { gSeaSwell = fn, gSeaSwellUser = user; }

// tru.exe's sea waves, plus on a sea (a waved volume) the drawn swell when ou-game set one, clipped at the rest plane
// as water.vert clips its crests (shaders/water_surface.glsl ouBaseHeight).
float surfaceHeight(const collision::Markup& m, vec2 xy, double seconds) {
    const float h = waveHeight(m, xy, seconds);
    if (!gSeaSwell || m.points.size() < 13) return h;
    bool sea = false;
    for (int i = 0; i < 4; ++i) sea = sea || m.points[size_t(9 + i)].x != 0;
    return sea ? std::min(h + gSeaSwell(gSeaSwellUser, xy, seconds), 0.0f) : h;
}

std::array<vec4, 4> waveRegisters(const collision::Markup& m, double seconds) {
    std::array<vec4, 4> r{};
    if (m.points.size() < 13) return r;
    const float t = waveSeconds(seconds);
    for (int i = 0; i < 4; ++i) {
        const vec3 w = m.points[size_t(5 + i)];
        r[0][i] = w.x, r[1][i] = w.y, r[2][i] = w.z * t, r[3][i] = m.points[size_t(9 + i)].x;
    }
    return r;
}

// Inside water box `m` (type 10): `p` in its rotated frame, grown by `grow` on each axis. Two-point markups
// (tests) are plain AABBs.
bool insideWater(const collision::Markup& m, vec3 p, vec3 grow) {
    if (m.points.size() < 5)
        return m.points.size() >= 2 && glm::all(glm::lessThanEqual(m.points[0] - grow, p)) &&
               glm::all(glm::lessThanEqual(p, m.points[1] + grow));
    const vec3 d = p - m.points[2], r = m.points[4];
    const vec3 local(r.x * d.x + r.y * d.y, -r.y * d.x + r.x * d.y, d.z);
    return glm::all(glm::lessThanEqual(glm::abs(local), m.points[3] + grow));
}

std::optional<EyeWater> eyeWater(const World& w, vec3 eye, double seconds) {
    const auto& markup = w.collision().markup;
    const auto& s = w.player().state();
    int idx = s.water >= 0 && size_t(s.water) < markup.size() ? s.water : -1;
    for (size_t i = 0; idx < 0 && i < markup.size(); ++i) {
        const auto& m = markup[i];
        if (m.type == 10 && m.points.size() >= 2 && insideWater(m, s.pos) && s.pos.z < waterSurface(m, vec2(s.pos), seconds))
            idx = int(i);
    }
    if (idx < 0) return std::nullopt;
    return EyeWater{idx, waterSurface(markup[size_t(idx)], vec2(eye), seconds)};
}

} // namespace ou::game
