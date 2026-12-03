// Unit override registry: non-destructive edits of a unit's placement data (the OpenUnderworld Editor's project layer,
// docs/EDITOR_HOOKS.md "Unit overrides"). The game data stays read-only; an override set is applied to every parsed
// unit by formats::parseUnit, so all consumers (game::loadUnitData, loadLevelScene, script::Runtime, findWater,
// findSpawn, births, enemies, cinematics) see the same edited unit. With no registry set (the game) parseUnit is the
// original parser alone.
#pragma once

#include "cdc/Cdc.hpp"
#include "formats/Formats.hpp"
#include "scene/Assets.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ou::formats {

struct Unit;

// Editor-created instances: unique ids with this bit, below kBornUidBit (0x20000000). Retail intros stay below 20000
// and born ids carry kBornUidBit, so the three ranges never meet. Low 24 bits: the editor's counter (bornParent keeps
// only those bits, so an editor instance must not give birth: see isEditorUid users).
inline constexpr int32_t kEditorUidBit = 0x10000000;
inline constexpr bool isEditorUid(int32_t uid) { return uid > 0 && (uid & kEditorUidBit) && !(uid & 0x20000000) && !(uid & 0x0F000000); }
inline constexpr int32_t editorUid(int32_t n) { return kEditorUidBit | (n & 0x00FFFFFF); }

// One intro's edits; unset fields keep the original record. Positions and rotations are in the unit frame (the intro
// record's frame), never the world frame.
struct IntroOverride {
    std::optional<std::array<float, 3>> position, rotation; // rotation: Euler radians, Rx * Ry * Rz
    std::optional<std::array<float, 3>> scale;              // sets Intro::scale and its flags[1] 0x10 bit
    std::optional<uint16_t> objectId;
    std::optional<std::array<uint8_t, 4>> flags;            // Intro::flags (+0x70..+0x73) whole
    bool deleted = false;                                   // tombstone: the intro is left out of the unit
};
// An IMF placement's new matrix; applied only while the unit's record still has `original` (the data is read-only, so
// a mismatch means the override was made for other data).
struct ImfOverride {
    std::array<float, 16> original{}, matrix{};
};
// The editable fields of a unit light (scene::Light); applied only while the record still matches `original`.
struct LightValues {
    std::array<float, 3> position{}, direction{}, color{};
    float radius = 0, coneInner = 0, coneOuter = 0;
    bool shadow = false, lit = true;
    // Version 2 (scene::Light; unset in a version-1 record: neither compared nor applied): spot apex cone radius, the
    // camera-distance fade (fadeRange 0 = none), the flicker table's period (seconds; only with a flicker table).
    std::optional<float> nearWidth, fadeDistance, fadeRange, flickerPeriod;
    static LightValues of(const scene::Light& l);
    void to(scene::Light& l) const;
    // `record` (of() a parsed light) is the light this was made from: every field this one has is equal there.
    bool matches(const LightValues& record) const;
    bool operator==(const LightValues&) const = default;
};
struct LightOverride {
    LightValues original, values;
};
// The editable fields of a unit's environment (scene::Environment, version 2); applied only while the unit's own
// values still equal `original`.
struct EnvironmentValues {
    std::array<float, 3> fogColor{}, ambient{}, sunDirection{}, sunColor{}, waterFogColor{};
    float fogNear = 0, fogFar = 0, waterFogNear = 0, waterFogFar = 0, farPlane = 0;
    std::array<float, 4> pssmSplits{};
    std::array<float, 2> shadowBias{};
    static EnvironmentValues of(const scene::Environment& e);
    void to(scene::Environment& e) const;
    bool operator==(const EnvironmentValues&) const = default;
};
struct EnvironmentOverride {
    EnvironmentValues original, values;
    bool operator==(const EnvironmentOverride&) const = default;
};
// The editable fields of a `watervolume` intro's data (game::findWater, docs/GAMEPLAY.md "Water"; version 2): offsets
// into the intro data. Applied by findWater only while the intro's data still reads `original`.
struct WaterValues {
    std::array<float, 3> halfExtents{};        // +0x54 / +0x58 / +0x5C: the box's half size in its frame
    float depth = 0;                           // +0x34: the surface that far over the bottom; 0 = the box top
    bool waves = false;                        // +0x4E bit 1: sea waves on
    float waveScale = 0;                       // +0x6C: the wave heights' scale
    std::array<std::array<float, 4>, 4> wave{}; // per wave {kx +0x70 + 8i, ky +0x74 + 8i, height share +0x90 + 4i,
                                                //           speed +0xA0 + 4i (rad/s)}
    float flowStrength = 0, flowRadius = 0;    // +0x3C (units per 30 Hz frame), +0x40
    bool flowLevel = false;                    // +0x4E bit 0: the current is horizontal only
    // The intro data from its start (at least 0xB0 bytes, else nullopt).
    static std::optional<WaterValues> read(std::span<const uint8_t> data);
    bool operator==(const WaterValues&) const = default;
};
struct WaterOverride {
    WaterValues original, values;
    bool operator==(const WaterOverride&) const = default;
};
// An ambient sound emitter's edits (audio::SfxMarker, unit data +0xB0 records, parsed by audio::parseSfxMarkers): applied
// by audio::applySfxOverrides (src/audio/SfxOverrides.hpp) where the game parses a unit's markers (GameSound), and only
// while the record still has `id` and `original` (its unit-frame position). The marker's sounds are inline SoundPlex
// graphs in the unit data: they are not editable here.
struct SfxMarkerOverride {
    uint32_t id = 0;
    std::array<float, 3> original{};
    std::optional<std::array<float, 3>> position; // unit frame
    std::map<size_t, float> radius;               // trigger index -> perimeter radius
    bool operator==(const SfxMarkerOverride&) const = default;
};
// A new intro. `copyOf` (an original intro of the same unit) supplies everything not set here (intro data, script,
// spline: a duplicate); without it the record is blank (no data, script or spline).
struct AddedIntro {
    int32_t uid = 0; // isEditorUid
    std::optional<int32_t> copyOf;
    uint16_t objectId = 0;
    std::array<float, 3> position{}, rotation{};
    std::optional<std::array<float, 3>> scale;
    std::array<uint8_t, 4> flags{};
    uint16_t marker = 0;
};
struct UnitOverrides {
    std::map<int32_t, IntroOverride> intros; // by Intro::uniqueId
    std::map<size_t, ImfOverride> imfs;      // by index in Unit::imfs
    std::map<size_t, LightOverride> lights;  // by index in Unit::environment.lights
    std::optional<EnvironmentOverride> environment; // Unit::environment's fog, ambient, sun, shadows (not its lights)
    std::map<int32_t, WaterOverride> water;  // by the `watervolume` intro's uniqueId (game::findWater applies them)
    std::map<int32_t, TriggerOverride> triggers; // by trigger volume / plane intro uid (Intro::trigger; script::Runtime)
    std::vector<AddedIntro> added;           // appended after the unit's intros, in this order
    std::vector<ProjectMeshPlacement> meshes; // project meshes (Unit::projectMeshes)
    std::map<size_t, SfxMarkerOverride> sfxMarkers; // by index in audio::parseSfxMarkers' list (not parseUnit's: sound data)
    // Terrain groups' collision on or off at load, by unit model-list index (collision::CollisionMesh::
    // setTerrainGroupEnabled's key; game::loadUnitData applies them, scripts may still toggle the group later).
    std::map<uint32_t, bool> terrainGroups;
    bool empty() const { return intros.empty() && imfs.empty() && lights.empty() && !environment && water.empty() && triggers.empty() && added.empty() && meshes.empty() && sfxMarkers.empty() &&
                                terrainGroups.empty(); }
    bool operator==(const UnitOverrides&) const;
};

// Applies `o` to a parsed unit. Returns what it skipped and why (unknown uids, mismatched originals, invalid added
// uids); parseUnit drops these, the editor reports them.
std::vector<std::string> applyOverrides(Unit& unit, const UnitOverrides& o);

// JSON, one document per unit (the editor project's levels/<unit>.json):
// {"schema": "ou-unit-overrides", "version": 2, "unit": "l4_pool",
//  "intros": {"<uid>": {"position": [x,y,z], "rotation": [x,y,z], "scale": [x,y,z], "objectId": n,
//                       "flags": [b0,b1,b2,b3], "deleted": true}},
//  "imfs": {"<index>": {"original": [16], "matrix": [16]}},
//  "lights": {"<index>": {"original": L, "values": L}},
//    L = {"position": [3], "direction": [3], "color": [3], "radius", "coneInner", "coneOuter", "shadow", "lit",
//         "nearWidth"?, "fadeDistance"?, "fadeRange"?, "flickerPeriod"?}   (the optional ones: version 2)
//  "environment": {"original": E, "values": E},                                (version 2)
//    E = {"fogColor": [3], "fogNear", "fogFar", "ambient": [3], "sunDirection": [3], "sunColor": [3],
//         "pssmSplits": [4], "shadowBias": [2], "waterFogColor": [3], "waterFogNear", "waterFogFar", "farPlane"}
//  "water": {"<uid>": {"original": W, "values": W}},                           (version 2)
//    W = {"halfExtents": [3], "depth", "waves", "waveScale", "wave": [[kx, ky, share, speed] x 4], "flowStrength",
//         "flowRadius", "flowLevel"}
//  "triggers": {"<uid>": {"original"?: T, "values": T}},    (version 2; editor-added volumes have no original)
//    T = {"type": 1 box | 2 sphere | 3 plane, "half": [3], "radius", "oneSided"}
//  "added": [{"uid", "copyOf"?, "objectId", "position", "rotation", "scale"?, "flags", "marker"}],
//  "meshes": [{"uid", "asset", "position", "rotation", "scale"?, "collide"?}],  (asset: a .oumesh path; loadOverrides
//    resolves a relative one against the directory above `dir`, the project root)
//  "sfxMarkers": {"<index>": {"id": n, "original": [x,y,z], "position"?: [x,y,z], "radius"?: {"<trigger>": r}}},
//  "terrainGroups": {"<model index>": true | false}}                          (version 2, optional)
// Every key but schema / version / unit is optional. Version 1 documents read as before. Throws cdc::FormatError on
// a malformed or newer document.
inline constexpr int kOverridesVersion = 2;
std::string overridesToJson(const std::string& unit, const UnitOverrides& o);
std::pair<std::string, UnitOverrides> overridesFromJson(std::string_view json); // {unit name, overrides}
// Every *.json in `dir` (the project's levels/), keyed by its "unit" (which must equal the file stem). Throws
// cdc::FormatError naming the file.
std::map<std::string, UnitOverrides> loadOverrides(const std::filesystem::path& dir);

// The process-wide set parseUnit applies. Immutable once published; replaced as a whole (setUnitOverrides), so a
// streaming worker parsing a unit sees either the old or the new set, never half of one. A unit is matched by the
// fingerprint of its level section (unitFingerprint), so parseUnit needs no name: setUnitOverrides reads each named
// unit from `bigfile` to learn it.
uint64_t unitFingerprint(const cdc::Drm& unit);
struct OverrideRegistry {
    std::map<std::string, UnitOverrides> units;
    std::map<uint64_t, std::string> names; // fingerprint -> unit
    uint64_t version = 0;                  // distinct per published set (saves / caches can tell sets apart)
    const UnitOverrides* find(const std::string& unit) const;
    const UnitOverrides* find(const cdc::Drm& unit) const;
};
// Publishes `units` (empty entries dropped). Throws cdc::FormatError when a named unit is not in the bigfile. Units
// parsed afterwards are edited; units already loaded need a re-enter (game::World::reenterUnit) to see the change.
void setUnitOverrides(const cdc::BigfileSet& bigfile, std::map<std::string, UnitOverrides> units);
void clearUnitOverrides();
std::shared_ptr<const OverrideRegistry> unitOverrides(); // null when none is set

} // namespace ou::formats
