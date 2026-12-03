// Unit override registry (Overrides.hpp): application to a parsed unit, JSON, and the process-wide published set.
#include "formats/Overrides.hpp"

#include "formats/Formats.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>

namespace ou::formats {

using cdc::FormatError;
using nlohmann::json;

LightValues LightValues::of(const scene::Light& l) {
    LightValues v;
    std::copy_n(l.position, 3, v.position.begin());
    std::copy_n(l.direction, 3, v.direction.begin());
    std::copy_n(l.color, 3, v.color.begin());
    v.radius = l.radius, v.coneInner = l.coneInner, v.coneOuter = l.coneOuter, v.shadow = l.shadow, v.lit = l.lit;
    v.nearWidth = l.nearWidth, v.fadeDistance = l.fadeDistance, v.fadeRange = l.fadeRange, v.flickerPeriod = l.flickerPeriod;
    return v;
}

void LightValues::to(scene::Light& l) const {
    std::copy_n(position.begin(), 3, l.position);
    std::copy_n(direction.begin(), 3, l.direction);
    std::copy_n(color.begin(), 3, l.color);
    l.radius = radius, l.coneInner = coneInner, l.coneOuter = coneOuter, l.shadow = shadow, l.lit = lit;
    if (nearWidth) l.nearWidth = *nearWidth;
    if (fadeDistance) l.fadeDistance = *fadeDistance;
    if (fadeRange) l.fadeRange = *fadeRange;
    if (flickerPeriod) l.flickerPeriod = *flickerPeriod;
}

bool LightValues::matches(const LightValues& r) const {
    const auto same = [](const std::optional<float>& mine, const std::optional<float>& theirs) { return !mine || mine == theirs; };
    return position == r.position && direction == r.direction && color == r.color && radius == r.radius && coneInner == r.coneInner &&
           coneOuter == r.coneOuter && shadow == r.shadow && lit == r.lit && same(nearWidth, r.nearWidth) &&
           same(fadeDistance, r.fadeDistance) && same(fadeRange, r.fadeRange) && same(flickerPeriod, r.flickerPeriod);
}

EnvironmentValues EnvironmentValues::of(const scene::Environment& e) {
    EnvironmentValues v;
    std::copy_n(e.fogColor, 3, v.fogColor.begin());
    std::copy_n(e.ambient, 3, v.ambient.begin());
    std::copy_n(e.sunDirection, 3, v.sunDirection.begin());
    std::copy_n(e.sunColor, 3, v.sunColor.begin());
    std::copy_n(e.waterFogColor, 3, v.waterFogColor.begin());
    std::copy_n(e.pssmSplits, 4, v.pssmSplits.begin());
    std::copy_n(e.shadowBias, 2, v.shadowBias.begin());
    v.fogNear = e.fogNear, v.fogFar = e.fogFar, v.waterFogNear = e.waterFogNear, v.waterFogFar = e.waterFogFar, v.farPlane = e.farPlane;
    return v;
}

void EnvironmentValues::to(scene::Environment& e) const {
    std::copy_n(fogColor.begin(), 3, e.fogColor);
    std::copy_n(ambient.begin(), 3, e.ambient);
    std::copy_n(sunDirection.begin(), 3, e.sunDirection);
    std::copy_n(sunColor.begin(), 3, e.sunColor);
    std::copy_n(waterFogColor.begin(), 3, e.waterFogColor);
    std::copy_n(pssmSplits.begin(), 4, e.pssmSplits);
    std::copy_n(shadowBias.begin(), 2, e.shadowBias);
    e.fogNear = fogNear, e.fogFar = fogFar, e.waterFogNear = waterFogNear, e.waterFogFar = waterFogFar, e.farPlane = farPlane;
}

namespace {
bool sameIntro(const IntroOverride& a, const IntroOverride& b) {
    return a.position == b.position && a.rotation == b.rotation && a.scale == b.scale && a.objectId == b.objectId &&
           a.flags == b.flags && a.deleted == b.deleted;
}
bool sameAdded(const AddedIntro& a, const AddedIntro& b) {
    return a.uid == b.uid && a.copyOf == b.copyOf && a.objectId == b.objectId && a.position == b.position &&
           a.rotation == b.rotation && a.scale == b.scale && a.flags == b.flags && a.marker == b.marker;
}
} // namespace

bool UnitOverrides::operator==(const UnitOverrides& o) const {
    return std::ranges::equal(intros, o.intros, [](const auto& a, const auto& b) { return a.first == b.first && sameIntro(a.second, b.second); }) &&
           std::ranges::equal(imfs, o.imfs, [](const auto& a, const auto& b) {
               return a.first == b.first && a.second.original == b.second.original && a.second.matrix == b.second.matrix;
           }) &&
           std::ranges::equal(lights, o.lights, [](const auto& a, const auto& b) {
               return a.first == b.first && a.second.original == b.second.original && a.second.values == b.second.values;
           }) &&
           environment == o.environment && water == o.water && triggers == o.triggers && std::ranges::equal(added, o.added, sameAdded) &&
           meshes == o.meshes && sfxMarkers == o.sfxMarkers &&
           terrainGroups == o.terrainGroups;
}

std::optional<WaterValues> WaterValues::read(std::span<const uint8_t> d) {
    if (d.size() < 0xB0) return std::nullopt;
    const auto f = [&](size_t o) { float v; std::memcpy(&v, d.data() + o, 4); return v; };
    const auto s16 = [&](size_t o) { int16_t v; std::memcpy(&v, d.data() + o, 2); return v; };
    WaterValues v;
    v.halfExtents = {f(0x54), f(0x58), f(0x5C)};
    v.depth = f(0x34);
    v.waves = s16(0x4E) & 2, v.flowLevel = s16(0x4E) & 1;
    v.waveScale = f(0x6C);
    for (size_t i = 0; i < 4; ++i) v.wave[i] = {f(0x70 + 8 * i), f(0x74 + 8 * i), f(0x90 + 4 * i), f(0xA0 + 4 * i)};
    v.flowStrength = f(0x3C), v.flowRadius = f(0x40);
    return v;
}

std::optional<TriggerShape> TriggerShape::read(std::span<const uint8_t> d, bool plane) {
    if (d.size() < 0x45) return std::nullopt;
    const auto f = [&](size_t o) { float v; std::memcpy(&v, d.data() + o, 4); return v; };
    TriggerShape s;
    s.type = plane ? 3 : d[0x30];
    s.half = {f(0x34), f(0x38), f(0x3C)};
    s.radius = f(0x40);
    s.oneSided = plane && d[0x44] != 0;
    return s;
}

std::vector<std::string> applyOverrides(Unit& unit, const UnitOverrides& o) {
    std::vector<std::string> skipped;
    const auto setScale = [](Intro& in, const std::array<float, 3>& s) {
        std::copy_n(s.begin(), 3, in.scale);
        in.flags[1] |= 0x10; // Intro::scaled(): the scale applies (INSTANCE_IntroduceInstance 0x5BCC30)
    };
    // Added copies take the original record (before this unit's own edits), so a duplicate does not depend on order.
    std::vector<Intro> added;
    for (const auto& a : o.added) {
        if (!isEditorUid(a.uid)) {
            skipped.push_back("added intro " + std::to_string(a.uid) + ": not an editor uid");
            continue;
        }
        if (std::ranges::any_of(unit.intros, [&](const Intro& in) { return in.uniqueId == a.uid; }) ||
            std::ranges::any_of(added, [&](const Intro& in) { return in.uniqueId == a.uid; })) {
            skipped.push_back("added intro " + std::to_string(a.uid) + ": uid already used");
            continue;
        }
        Intro in{};
        if (a.copyOf) {
            const auto src = std::ranges::find(unit.intros, *a.copyOf, &Intro::uniqueId);
            if (src == unit.intros.end()) {
                skipped.push_back("added intro " + std::to_string(a.uid) + ": copyOf " + std::to_string(*a.copyOf) + " not in the unit");
                continue;
            }
            in = *src;
        } else {
            std::ranges::fill(in.scale, 1.0f);
        }
        in.uniqueId = a.uid, in.objectId = a.objectId, in.marker = a.marker;
        std::copy_n(a.position.begin(), 3, in.position);
        std::copy_n(a.rotation.begin(), 3, in.rotation);
        std::copy_n(a.flags.begin(), 4, in.flags);
        if (a.scale) setScale(in, *a.scale);
        added.push_back(std::move(in));
    }
    for (const auto& [uid, e] : o.intros)
        if (std::ranges::find(unit.intros, uid, &Intro::uniqueId) == unit.intros.end() &&
            std::ranges::find(added, uid, &Intro::uniqueId) == added.end())
            skipped.push_back("intro " + std::to_string(uid) + ": not in the unit");
    unit.intros.insert(unit.intros.end(), std::make_move_iterator(added.begin()), std::make_move_iterator(added.end()));
    if (!o.intros.empty())
        std::erase_if(unit.intros, [&](Intro& in) {
            const auto e = o.intros.find(in.uniqueId);
            if (e == o.intros.end()) return false;
            if (e->second.deleted) return true;
            if (e->second.position) std::copy_n(e->second.position->begin(), 3, in.position);
            if (e->second.rotation) std::copy_n(e->second.rotation->begin(), 3, in.rotation);
            if (e->second.flags) std::copy_n(e->second.flags->begin(), 4, in.flags);
            if (e->second.scale) setScale(in, *e->second.scale); // after flags: the scale needs its bit
            if (e->second.objectId) in.objectId = *e->second.objectId;
            return false;
        });
    for (const auto& [index, e] : o.imfs) {
        if (index >= unit.imfs.size() || !std::equal(e.original.begin(), e.original.end(), unit.imfs[index].matrix)) {
            skipped.push_back("imf " + std::to_string(index) + ": the record is not the one the override was made for");
            continue;
        }
        std::copy_n(e.matrix.begin(), 16, unit.imfs[index].matrix);
    }
    for (const auto& p : o.meshes) {
        if (p.uid <= 0 || p.asset.empty()) {
            skipped.push_back("mesh " + std::to_string(p.uid) + ": needs a positive uid and an asset");
            continue;
        }
        if (std::ranges::find(unit.projectMeshes, p.uid, &ProjectMeshPlacement::uid) != unit.projectMeshes.end()) {
            skipped.push_back("mesh " + std::to_string(p.uid) + ": uid already used");
            continue;
        }
        unit.projectMeshes.push_back(p);
    }
    auto& lights = unit.environment.lights;
    for (const auto& [index, e] : o.lights) {
        if (index >= lights.size() || !e.original.matches(LightValues::of(lights[index]))) {
            skipped.push_back("light " + std::to_string(index) + ": the record is not the one the override was made for");
            continue;
        }
        e.values.to(lights[index]);
    }
    if (o.environment) {
        if (EnvironmentValues::of(unit.environment) != o.environment->original) skipped.push_back("environment: the unit's values are not the ones the override was made for");
        else o.environment->values.to(unit.environment);
    }
    for (const auto& [uid, e] : o.water) // the values apply in game::findWater (they live in the intro's data)
        if (std::ranges::none_of(unit.intros, [&](const Intro& in) { return in.uniqueId == uid && in.data; }))
            skipped.push_back("water " + std::to_string(uid) + ": no such intro with data");
    for (const auto& [uid, e] : o.triggers) { // script::Runtime reads Intro::trigger (and checks `original` against the data)
        const auto in = std::ranges::find(unit.intros, uid, &Intro::uniqueId);
        if (in == unit.intros.end()) skipped.push_back("trigger " + std::to_string(uid) + ": not in the unit");
        else in->trigger = e;
    }
    return skipped;
}

// ---- JSON ----------------------------------------------------------------------------------------------------------

namespace {
template <size_t N>
json arr(const std::array<float, N>& a) {
    return json(std::vector<float>(a.begin(), a.end()));
}
json lightJson(const LightValues& v) {
    json j = {{"position", arr(v.position)}, {"direction", arr(v.direction)}, {"color", arr(v.color)}, {"radius", v.radius},
              {"coneInner", v.coneInner}, {"coneOuter", v.coneOuter}, {"shadow", v.shadow}, {"lit", v.lit}};
    for (const auto& [k, f] : {std::pair{"nearWidth", &v.nearWidth}, {"fadeDistance", &v.fadeDistance}, {"fadeRange", &v.fadeRange},
                               {"flickerPeriod", &v.flickerPeriod}})
        if (*f) j[k] = **f;
    return j;
}
json environmentJson(const EnvironmentValues& v) {
    return {{"fogColor", arr(v.fogColor)},       {"fogNear", v.fogNear},           {"fogFar", v.fogFar},
            {"ambient", arr(v.ambient)},         {"sunDirection", arr(v.sunDirection)}, {"sunColor", arr(v.sunColor)},
            {"pssmSplits", arr(v.pssmSplits)},   {"shadowBias", arr(v.shadowBias)}, {"waterFogColor", arr(v.waterFogColor)},
            {"waterFogNear", v.waterFogNear},    {"waterFogFar", v.waterFogFar},   {"farPlane", v.farPlane}};
}
json waterJson(const WaterValues& v) {
    json wave = json::array();
    for (const auto& w : v.wave) wave.push_back(arr(w));
    return {{"halfExtents", arr(v.halfExtents)}, {"depth", v.depth},         {"waves", v.waves},
            {"waveScale", v.waveScale},          {"wave", std::move(wave)},   {"flowStrength", v.flowStrength},
            {"flowRadius", v.flowRadius},        {"flowLevel", v.flowLevel}};
}

[[noreturn]] void bad(const std::string& why) { throw FormatError("unit overrides: " + why); }

template <size_t N>
std::array<float, N> floats(const json& j, const char* what) {
    if (!j.is_array() || j.size() != N) bad(std::string(what) + ": expected " + std::to_string(N) + " numbers");
    std::array<float, N> out{};
    for (size_t i = 0; i < N; ++i) {
        if (!j[i].is_number()) bad(std::string(what) + ": not a number");
        out[i] = j[i].get<float>();
        if (!std::isfinite(out[i])) bad(std::string(what) + ": not finite");
    }
    return out;
}
float number(const json& j, const char* key) {
    const auto it = j.find(key);
    if (it == j.end() || !it->is_number()) bad(std::string(key) + ": expected a number");
    const float v = it->get<float>();
    if (!std::isfinite(v)) bad(std::string(key) + ": not finite");
    return v;
}
template <class T>
T integer(const json& j, const char* what, int64_t lo, int64_t hi) {
    if (!j.is_number_integer()) bad(std::string(what) + ": expected an integer");
    const int64_t v = j.get<int64_t>();
    if (v < lo || v > hi) bad(std::string(what) + ": out of range");
    return T(v);
}
std::array<uint8_t, 4> flagBytes(const json& j) {
    if (!j.is_array() || j.size() != 4) bad("flags: expected 4 bytes");
    std::array<uint8_t, 4> out{};
    for (size_t i = 0; i < 4; ++i) out[i] = integer<uint8_t>(j[i], "flags", 0, 255);
    return out;
}
LightValues lightFrom(const json& j) {
    if (!j.is_object()) bad("light: expected an object");
    LightValues v;
    v.position = floats<3>(j.at("position"), "light position");
    v.direction = floats<3>(j.at("direction"), "light direction");
    v.color = floats<3>(j.at("color"), "light color");
    v.radius = number(j, "radius"), v.coneInner = number(j, "coneInner"), v.coneOuter = number(j, "coneOuter");
    if (!j.at("shadow").is_boolean() || !j.at("lit").is_boolean()) bad("light shadow / lit: expected booleans");
    v.shadow = j.at("shadow").get<bool>(), v.lit = j.at("lit").get<bool>();
    for (const auto& [k, f] : {std::pair{"nearWidth", &v.nearWidth}, {"fadeDistance", &v.fadeDistance}, {"fadeRange", &v.fadeRange},
                               {"flickerPeriod", &v.flickerPeriod}})
        if (j.contains(k)) *f = number(j, k);
    return v;
}
EnvironmentValues environmentFrom(const json& j) {
    if (!j.is_object()) bad("environment: expected an object");
    EnvironmentValues v;
    v.fogColor = floats<3>(j.at("fogColor"), "fogColor");
    v.ambient = floats<3>(j.at("ambient"), "ambient");
    v.sunDirection = floats<3>(j.at("sunDirection"), "sunDirection");
    v.sunColor = floats<3>(j.at("sunColor"), "sunColor");
    v.waterFogColor = floats<3>(j.at("waterFogColor"), "waterFogColor");
    v.pssmSplits = floats<4>(j.at("pssmSplits"), "pssmSplits");
    v.shadowBias = floats<2>(j.at("shadowBias"), "shadowBias");
    v.fogNear = number(j, "fogNear"), v.fogFar = number(j, "fogFar"), v.waterFogNear = number(j, "waterFogNear");
    v.waterFogFar = number(j, "waterFogFar"), v.farPlane = number(j, "farPlane");
    return v;
}
WaterValues waterFrom(const json& j) {
    if (!j.is_object()) bad("water: expected an object");
    WaterValues v;
    v.halfExtents = floats<3>(j.at("halfExtents"), "water halfExtents");
    v.depth = number(j, "depth"), v.waveScale = number(j, "waveScale");
    v.flowStrength = number(j, "flowStrength"), v.flowRadius = number(j, "flowRadius");
    if (!j.at("waves").is_boolean() || !j.at("flowLevel").is_boolean()) bad("water waves / flowLevel: expected booleans");
    v.waves = j.at("waves").get<bool>(), v.flowLevel = j.at("flowLevel").get<bool>();
    const json& wave = j.at("wave");
    if (!wave.is_array() || wave.size() != 4) bad("water wave: expected 4 waves");
    for (size_t i = 0; i < 4; ++i) v.wave[i] = floats<4>(wave[i], "water wave");
    return v;
}
TriggerShape triggerFrom(const json& j) {
    if (!j.is_object()) bad("trigger: expected an object");
    TriggerShape s;
    s.type = integer<uint8_t>(j.at("type"), "trigger type", 1, 3);
    s.half = floats<3>(j.at("half"), "trigger half");
    s.radius = number(j, "radius");
    if (s.radius < 0 || std::ranges::any_of(s.half, [](float h) { return h < 0; })) bad("trigger: negative size");
    if (!j.at("oneSided").is_boolean()) bad("trigger oneSided: expected a boolean");
    s.oneSided = j["oneSided"].get<bool>();
    return s;
}
json triggerJson(const TriggerShape& s) {
    return {{"type", s.type}, {"half", arr(s.half)}, {"radius", s.radius}, {"oneSided", s.oneSided}};
}
int64_t key(const std::string& s, const char* what) {
    size_t used = 0;
    int64_t v = 0;
    try {
        v = std::stoll(s, &used);
    } catch (const std::exception&) {
        bad(std::string(what) + " key '" + s + "' is not a number");
    }
    if (used != s.size()) bad(std::string(what) + " key '" + s + "' is not a number");
    return v;
}
} // namespace

std::string overridesToJson(const std::string& unit, const UnitOverrides& o) {
    json j = {{"schema", "ou-unit-overrides"}, {"version", kOverridesVersion}, {"unit", unit}};
    if (!o.intros.empty()) {
        json& intros = j["intros"] = json::object();
        for (const auto& [uid, e] : o.intros) {
            json r = json::object();
            if (e.position) r["position"] = arr(*e.position);
            if (e.rotation) r["rotation"] = arr(*e.rotation);
            if (e.scale) r["scale"] = arr(*e.scale);
            if (e.objectId) r["objectId"] = *e.objectId;
            if (e.flags) r["flags"] = std::vector<int>(e.flags->begin(), e.flags->end());
            if (e.deleted) r["deleted"] = true;
            intros[std::to_string(uid)] = std::move(r);
        }
    }
    if (!o.imfs.empty()) {
        json& imfs = j["imfs"] = json::object();
        for (const auto& [index, e] : o.imfs) imfs[std::to_string(index)] = {{"original", arr(e.original)}, {"matrix", arr(e.matrix)}};
    }
    if (!o.lights.empty()) {
        json& lights = j["lights"] = json::object();
        for (const auto& [index, e] : o.lights)
            lights[std::to_string(index)] = {{"original", lightJson(e.original)}, {"values", lightJson(e.values)}};
    }
    if (o.environment) {
        j["environment"] = {{"original", environmentJson(o.environment->original)}, {"values", environmentJson(o.environment->values)}};
    }
    if (!o.water.empty()) {
        json& water = j["water"] = json::object();
        for (const auto& [uid, e] : o.water) water[std::to_string(uid)] = {{"original", waterJson(e.original)}, {"values", waterJson(e.values)}};
    }
    if (!o.terrainGroups.empty()) {
        json& groups = j["terrainGroups"] = json::object();
        for (const auto& [model, on] : o.terrainGroups) groups[std::to_string(model)] = on;
    }
    if (!o.triggers.empty()) {
        json& triggers = j["triggers"] = json::object();
        for (const auto& [uid, e] : o.triggers) {
            json r = {{"values", triggerJson(e.values)}};
            if (e.original) r["original"] = triggerJson(*e.original);
            triggers[std::to_string(uid)] = std::move(r);
        }
    }
    if (!o.added.empty()) {
        json& added = j["added"] = json::array();
        for (const auto& a : o.added) {
            json r = {{"uid", a.uid}, {"objectId", a.objectId}, {"position", arr(a.position)}, {"rotation", arr(a.rotation)},
                      {"flags", std::vector<int>(a.flags.begin(), a.flags.end())}, {"marker", a.marker}};
            if (a.copyOf) r["copyOf"] = *a.copyOf;
            if (a.scale) r["scale"] = arr(*a.scale);
            added.push_back(std::move(r));
        }
    }
    if (!o.meshes.empty()) {
        json& meshes = j["meshes"] = json::array();
        for (const auto& p : o.meshes) {
            json r = {{"uid", p.uid}, {"asset", p.asset}, {"position", arr(p.position)}, {"rotation", arr(p.rotation)}};
            if (p.scale != std::array<float, 3>{1, 1, 1}) r["scale"] = arr(p.scale);
            if (p.collide) r["collide"] = true;
            meshes.push_back(std::move(r));
        }
    }
    if (!o.sfxMarkers.empty()) {
        json& markers = j["sfxMarkers"] = json::object();
        for (const auto& [index, e] : o.sfxMarkers) {
            json r = {{"id", e.id}, {"original", arr(e.original)}};
            if (e.position) r["position"] = arr(*e.position);
            if (!e.radius.empty()) {
                json& rad = r["radius"] = json::object();
                for (const auto& [t, v] : e.radius) rad[std::to_string(t)] = v;
            }
            markers[std::to_string(index)] = std::move(r);
        }
    }
    return j.dump(2) + "\n";
}

std::pair<std::string, UnitOverrides> overridesFromJson(std::string_view text) {
    json j;
    try {
        j = json::parse(text);
    } catch (const json::exception& e) {
        bad(e.what());
    }
    try {
        if (!j.is_object() || j.value("schema", "") != "ou-unit-overrides") bad("not an ou-unit-overrides document");
        const int version = integer<int>(j.at("version"), "version", 1, INT32_MAX);
        if (version > kOverridesVersion) bad("version " + std::to_string(version) + " is newer than this build reads");
        if (!j.at("unit").is_string() || j["unit"].get<std::string>().empty()) bad("unit: expected a name");
        std::pair<std::string, UnitOverrides> out{j["unit"].get<std::string>(), {}};
        UnitOverrides& o = out.second;
        if (const auto it = j.find("intros"); it != j.end())
            for (const auto& [k, r] : it->items()) {
                IntroOverride e;
                if (r.contains("position")) e.position = floats<3>(r["position"], "position");
                if (r.contains("rotation")) e.rotation = floats<3>(r["rotation"], "rotation");
                if (r.contains("scale")) e.scale = floats<3>(r["scale"], "scale");
                if (r.contains("objectId")) e.objectId = integer<uint16_t>(r["objectId"], "objectId", 0, 0xFFFF);
                if (r.contains("flags")) e.flags = flagBytes(r["flags"]);
                if (r.contains("deleted")) e.deleted = r["deleted"].get<bool>();
                o.intros[int32_t(key(k, "intros"))] = e;
            }
        if (const auto it = j.find("imfs"); it != j.end())
            for (const auto& [k, r] : it->items()) {
                const int64_t index = key(k, "imfs");
                if (index < 0) bad("imfs: negative index");
                o.imfs[size_t(index)] = {floats<16>(r.at("original"), "imf original"), floats<16>(r.at("matrix"), "imf matrix")};
            }
        if (const auto it = j.find("lights"); it != j.end())
            for (const auto& [k, r] : it->items()) {
                const int64_t index = key(k, "lights");
                if (index < 0) bad("lights: negative index");
                o.lights[size_t(index)] = {lightFrom(r.at("original")), lightFrom(r.at("values"))};
            }
        if (const auto it = j.find("environment"); it != j.end())
            o.environment = EnvironmentOverride{environmentFrom(it->at("original")), environmentFrom(it->at("values"))};
        if (const auto it = j.find("water"); it != j.end())
            for (const auto& [k, r] : it->items())
                o.water[int32_t(key(k, "water"))] = {waterFrom(r.at("original")), waterFrom(r.at("values"))};
        if (const auto it = j.find("terrainGroups"); it != j.end()) {
            if (!it->is_object()) bad("terrainGroups: expected an object");
            for (const auto& [k, r] : it->items()) {
                const int64_t model = key(k, "terrainGroups");
                if (model < 0 || model > INT32_MAX) bad("terrainGroups: bad model index " + k);
                if (!r.is_boolean()) bad("terrainGroups " + k + ": expected true or false");
                o.terrainGroups[uint32_t(model)] = r.get<bool>();
            }
        }
        if (const auto it = j.find("triggers"); it != j.end())
            for (const auto& [k, r] : it->items()) {
                TriggerOverride e;
                if (r.contains("original")) e.original = triggerFrom(r["original"]);
                e.values = triggerFrom(r.at("values"));
                o.triggers[int32_t(key(k, "triggers"))] = e;
            }
        if (const auto it = j.find("added"); it != j.end())
            for (const auto& r : *it) {
                AddedIntro a;
                a.uid = integer<int32_t>(r.at("uid"), "uid", 1, INT32_MAX);
                if (!isEditorUid(a.uid)) bad("added uid " + std::to_string(a.uid) + " is not in the editor range");
                if (r.contains("copyOf")) a.copyOf = integer<int32_t>(r["copyOf"], "copyOf", 1, INT32_MAX);
                a.objectId = integer<uint16_t>(r.at("objectId"), "objectId", 0, 0xFFFF);
                a.position = floats<3>(r.at("position"), "position");
                a.rotation = floats<3>(r.at("rotation"), "rotation");
                if (r.contains("scale")) a.scale = floats<3>(r["scale"], "scale");
                if (r.contains("flags")) a.flags = flagBytes(r["flags"]);
                if (r.contains("marker")) a.marker = integer<uint16_t>(r["marker"], "marker", 0, 0xFFFF);
                o.added.push_back(a);
            }
        if (const auto it = j.find("meshes"); it != j.end())
            for (const auto& r : *it) {
                ProjectMeshPlacement p;
                p.uid = integer<int32_t>(r.at("uid"), "mesh uid", 1, INT32_MAX);
                if (!r.at("asset").is_string() || r["asset"].get<std::string>().empty()) bad("mesh asset: expected a path");
                p.asset = r["asset"].get<std::string>();
                p.position = floats<3>(r.at("position"), "position");
                p.rotation = floats<3>(r.at("rotation"), "rotation");
                if (r.contains("scale")) p.scale = floats<3>(r["scale"], "scale");
                if (r.contains("collide")) p.collide = r["collide"].get<bool>();
                o.meshes.push_back(std::move(p));
            }
        if (const auto it = j.find("sfxMarkers"); it != j.end())
            for (const auto& [k, r] : it->items()) {
                const int64_t index = key(k, "sfxMarkers");
                if (index < 0) bad("sfxMarkers: negative index");
                SfxMarkerOverride e;
                e.id = integer<uint32_t>(r.at("id"), "sfxMarker id", 0, UINT32_MAX);
                e.original = floats<3>(r.at("original"), "sfxMarker original");
                if (r.contains("position")) e.position = floats<3>(r["position"], "sfxMarker position");
                if (r.contains("radius"))
                    for (const auto& [t, v] : r["radius"].items()) {
                        const int64_t trigger = key(t, "sfxMarker radius");
                        if (trigger < 0 || !v.is_number() || v.get<double>() < 0) bad("sfxMarker radius: expected a trigger index and a radius >= 0");
                        e.radius[size_t(trigger)] = v.get<float>();
                    }
                o.sfxMarkers[size_t(index)] = std::move(e);
            }
        return out;
    } catch (const json::exception& e) {
        bad(e.what());
    }
}

std::map<std::string, UnitOverrides> loadOverrides(const std::filesystem::path& dir) {
    std::map<std::string, UnitOverrides> out;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".json") continue;
        if (entry.path().stem().extension() == ".graph") continue; // <unit>.graph.json: an event graph (game/EventGraph.hpp)
        std::ifstream f(entry.path(), std::ios::binary);
        std::stringstream s;
        s << f.rdbuf();
        if (!f) throw FormatError(entry.path().string() + ": cannot read");
        try {
            auto [unit, o] = overridesFromJson(s.str());
            if (unit != entry.path().stem().string()) bad("unit '" + unit + "' does not match the file name");
            for (auto& p : o.meshes)
                if (std::filesystem::path(p.asset).is_relative()) p.asset = (dir.parent_path() / p.asset).lexically_normal().string();
            out[unit] = std::move(o);
        } catch (const FormatError& e) {
            throw FormatError(entry.path().string() + ": " + e.what());
        }
    }
    if (ec) throw FormatError(dir.string() + ": " + ec.message());
    return out;
}

// ---- registry ------------------------------------------------------------------------------------------------------

uint64_t unitFingerprint(const cdc::Drm& unit) { // FNV-1a over the level section (its own unit data, distinct per unit)
    uint64_t h = 0xCBF29CE484222325ull;
    if (unit.sections.empty()) return h;
    for (const uint8_t b : unit.sections[0].data) h = (h ^ b) * 0x100000001B3ull;
    return h;
}

const UnitOverrides* OverrideRegistry::find(const std::string& unit) const {
    const auto it = units.find(unit);
    return it == units.end() ? nullptr : &it->second;
}

const UnitOverrides* OverrideRegistry::find(const cdc::Drm& unit) const {
    const auto it = names.find(unitFingerprint(unit));
    return it == names.end() ? nullptr : find(it->second);
}

namespace {
std::atomic<std::shared_ptr<const OverrideRegistry>> g_registry;
std::atomic<uint64_t> g_version{0};
} // namespace

void setUnitOverrides(const cdc::BigfileSet& bigfile, std::map<std::string, UnitOverrides> units) {
    std::erase_if(units, [](const auto& e) { return e.second.empty(); });
    if (units.empty()) return clearUnitOverrides();
    auto r = std::make_shared<OverrideRegistry>();
    for (const auto& [name, o] : units) {
        auto bytes = bigfile.read("pc-w\\" + name + ".drm");
        if (!bytes) throw FormatError("unit overrides: pc-w\\" + name + ".drm not in bigfile");
        r->names[unitFingerprint(cdc::parseDrm(std::move(*bytes)))] = name;
    }
    r->units = std::move(units);
    r->version = ++g_version;
    g_registry.store(std::move(r));
}

void clearUnitOverrides() { g_registry.store(nullptr); }

std::shared_ptr<const OverrideRegistry> unitOverrides() { return g_registry.load(); }

} // namespace ou::formats
