// Unit override registry (formats/Overrides.hpp): application, JSON, and the published set parseUnit applies.
#include "formats/Formats.hpp"
#include "formats/Overrides.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <filesystem>
#include <fstream>

using namespace ou;

namespace {

formats::Intro intro(int32_t uid, uint16_t object, float x) {
    formats::Intro in{};
    in.uniqueId = uid, in.objectId = object, in.position[0] = x;
    std::ranges::fill(in.scale, 1.0f);
    return in;
}

formats::Unit syntheticUnit() {
    formats::Unit u;
    u.intros = {intro(10, 3, 1), intro(11, 4, 2), intro(12, 5, 3)};
    u.intros[1].scriptId = 77, u.intros[1].data = cdc::Pointer{1, 0x40};
    formats::ImfPlacement imf{};
    for (int i = 0; i < 4; ++i) imf.matrix[5 * i] = 1;
    u.imfs = {imf, imf};
    scene::Light l;
    l.position[0] = 5, l.color[1] = 2, l.radius = 300;
    u.environment.lights = {l};
    u.environment.fogNear = 1000, u.environment.fogFar = 9000, u.environment.ambient[2] = 0.25f;
    return u;
}

const formats::Intro* byUid(const formats::Unit& u, int32_t uid) {
    const auto it = std::ranges::find(u.intros, uid, &formats::Intro::uniqueId);
    return it == u.intros.end() ? nullptr : &*it;
}

// Everything an override can change, compared exactly (parse identity).
void expectSameUnit(const formats::Unit& a, const formats::Unit& b) {
    ASSERT_EQ(a.intros.size(), b.intros.size());
    for (size_t i = 0; i < a.intros.size(); ++i) {
        const auto &x = a.intros[i], &y = b.intros[i];
        EXPECT_EQ(x.uniqueId, y.uniqueId);
        EXPECT_EQ(std::memcmp(x.position, y.position, sizeof x.position), 0) << x.uniqueId;
        EXPECT_EQ(std::memcmp(x.rotation, y.rotation, sizeof x.rotation), 0) << x.uniqueId;
        EXPECT_EQ(std::memcmp(x.scale, y.scale, sizeof x.scale), 0) << x.uniqueId;
        EXPECT_EQ(std::memcmp(x.flags, y.flags, sizeof x.flags), 0) << x.uniqueId;
        EXPECT_EQ(x.objectId, y.objectId);
        EXPECT_EQ(x.marker, y.marker);
        EXPECT_EQ(x.scriptId, y.scriptId);
        EXPECT_EQ(x.data.has_value(), y.data.has_value());
    }
    ASSERT_EQ(a.imfs.size(), b.imfs.size());
    for (size_t i = 0; i < a.imfs.size(); ++i) EXPECT_EQ(std::memcmp(a.imfs[i].matrix, b.imfs[i].matrix, sizeof a.imfs[i].matrix), 0);
    ASSERT_EQ(a.environment.lights.size(), b.environment.lights.size());
    for (size_t i = 0; i < a.environment.lights.size(); ++i)
        EXPECT_EQ(formats::LightValues::of(a.environment.lights[i]), formats::LightValues::of(b.environment.lights[i]));
}

formats::UnitOverrides sampleOverrides() {
    formats::UnitOverrides o;
    o.intros[10].position = std::array{100.f, 200.f, 300.f};
    o.intros[10].rotation = std::array{0.f, 0.f, 1.5f};
    o.intros[11].scale = std::array{2.f, 2.f, 2.f};
    o.intros[11].objectId = 9;
    o.intros[12].deleted = true;
    std::array<float, 16> id{};
    for (int i = 0; i < 4; ++i) id[5 * i] = 1;
    auto moved = id;
    moved[12] = 50;
    o.imfs[1] = {id, moved};
    auto wrong = id;
    wrong[0] = 2;
    o.imfs[0] = {wrong, moved}; // made for other data: skipped
    scene::Light l;
    l.position[0] = 5, l.color[1] = 2, l.radius = 300;
    o.lights[0].original = formats::LightValues::of(l);
    o.lights[0].values = o.lights[0].original;
    o.lights[0].values.radius = 900, o.lights[0].values.lit = false, o.lights[0].values.fadeRange = 250.f;
    scene::Environment env;
    env.fogNear = 1000, env.fogFar = 9000, env.ambient[2] = 0.25f;
    o.environment = formats::EnvironmentOverride{formats::EnvironmentValues::of(env), formats::EnvironmentValues::of(env)};
    o.environment->values.fogFar = 4000, o.environment->values.sunColor = {1, 0.5f, 0.25f}, o.environment->values.pssmSplits[0] = 0.03f;
    formats::WaterValues w;
    w.halfExtents = {100, 200, 50}, w.waves = true, w.waveScale = 2, w.wave[1] = {0.01f, 0.02f, 0.5f, 1.5f};
    o.water[11] = {w, w};
    o.water[11].values.depth = 30, o.water[11].values.flowLevel = true;
    o.added.push_back({formats::editorUid(1), std::nullopt, 6, {7, 8, 9}, {0, 0.5f, 0}, std::nullopt, {0, 0, 0, 0}, 4});
    o.added.push_back({formats::editorUid(2), 11, 4, {1, 1, 1}, {}, std::array{3.f, 3.f, 3.f}, {1, 0, 0, 0}, 0});
    o.triggers[10] = {formats::TriggerShape{1, {1, 2, 3}, 4, false}, {2, {0, 0, 0}, 50, false}};
    o.triggers[formats::editorUid(1)] = {std::nullopt, {1, {10, 20, 30}, 0, false}};
    return o;
}

} // namespace

TEST(Overrides, EditorUidRange) {
    EXPECT_TRUE(formats::isEditorUid(formats::editorUid(1)));
    EXPECT_TRUE(formats::isEditorUid(formats::editorUid(0xFFFFFF)));
    EXPECT_FALSE(formats::isEditorUid(5000));                         // retail
    EXPECT_FALSE(formats::isEditorUid(formats::bornUid(5000, 1)));    // born
    EXPECT_FALSE(formats::isEditorUid(formats::bornUid(formats::editorUid(3)))); // born from an editor instance
    EXPECT_FALSE(formats::isEditorUid(-1));
    EXPECT_FALSE(formats::isBornUid(formats::editorUid(7)));
}

TEST(Overrides, ApplyToUnit) {
    formats::Unit u = syntheticUnit();
    const auto skipped = formats::applyOverrides(u, sampleOverrides());
    ASSERT_EQ(skipped.size(), 1u);
    EXPECT_NE(skipped[0].find("imf 0"), std::string::npos);

    const auto* a = byUid(u, 10);
    ASSERT_TRUE(a);
    EXPECT_EQ(a->position[1], 200.f);
    EXPECT_EQ(a->rotation[2], 1.5f);
    EXPECT_FALSE(a->scaled());
    const auto* b = byUid(u, 11);
    ASSERT_TRUE(b);
    EXPECT_TRUE(b->scaled());
    EXPECT_EQ(b->scale[0], 2.f);
    ASSERT_TRUE(a->trigger && a->trigger->original);
    EXPECT_EQ(a->trigger->values.radius, 50.f);
    ASSERT_TRUE(byUid(u, formats::editorUid(1)) && byUid(u, formats::editorUid(1))->trigger);
    EXPECT_EQ(byUid(u, formats::editorUid(1))->trigger->values.half[2], 30.f);
    EXPECT_EQ(b->objectId, 9u);
    EXPECT_EQ(b->scriptId, 77u); // kept
    EXPECT_FALSE(byUid(u, 12)) << "deleted";

    EXPECT_EQ(u.imfs[0].matrix[12], 0.f);
    EXPECT_EQ(u.imfs[1].matrix[12], 50.f);
    EXPECT_EQ(u.environment.lights[0].radius, 900.f);
    EXPECT_FALSE(u.environment.lights[0].lit);
    EXPECT_EQ(u.environment.lights[0].color[1], 2.f);
    EXPECT_EQ(u.environment.lights[0].fadeRange, 250.f);
    EXPECT_EQ(u.environment.fogFar, 4000.f);
    EXPECT_EQ(u.environment.fogNear, 1000.f);
    EXPECT_EQ(u.environment.sunColor[1], 0.5f);
    EXPECT_EQ(u.environment.pssmSplits[0], 0.03f);
    EXPECT_EQ(u.environment.lights.size(), 1u) << "the environment override leaves the lights alone";

    const auto* blank = byUid(u, formats::editorUid(1));
    ASSERT_TRUE(blank);
    EXPECT_EQ(blank->objectId, 6u);
    EXPECT_EQ(blank->marker, 4u);
    EXPECT_EQ(blank->position[2], 9.f);
    EXPECT_EQ(blank->scale[0], 1.f);
    EXPECT_FALSE(blank->data);
    EXPECT_EQ(blank->scriptId, 0u);
    const auto* copy = byUid(u, formats::editorUid(2));
    ASSERT_TRUE(copy);
    EXPECT_EQ(copy->scriptId, 77u) << "a duplicate keeps its source's script and data";
    EXPECT_TRUE(copy->data);
    EXPECT_TRUE(copy->scaled());
    EXPECT_EQ(copy->scale[2], 3.f);
    EXPECT_EQ(copy->objectId, 4u) << "the original object, not the source's edited one";
    EXPECT_EQ(u.intros.size(), 4u);
    EXPECT_EQ(u.intros[2].uniqueId, formats::editorUid(1)) << "added after the unit's intros, in order";
}

TEST(Overrides, ApplyReportsBadEdits) {
    formats::Unit u = syntheticUnit();
    formats::UnitOverrides o;
    o.intros[999].deleted = true;                                                        // unknown
    o.added.push_back({5000, std::nullopt, 1, {}, {}, std::nullopt, {}, 0});             // retail range
    o.added.push_back({formats::editorUid(5), 404, 1, {}, {}, std::nullopt, {}, 0});    // copyOf unknown
    o.added.push_back({formats::editorUid(6), std::nullopt, 1, {}, {}, std::nullopt, {}, 0});
    o.added.push_back({formats::editorUid(6), std::nullopt, 1, {}, {}, std::nullopt, {}, 0}); // duplicate uid
    o.lights[3].values.radius = 1;                                                       // no such light
    EXPECT_EQ(formats::applyOverrides(u, o).size(), 5u);
    EXPECT_EQ(u.intros.size(), 4u);
    formats::Unit c = syntheticUnit();
    EXPECT_TRUE(formats::applyOverrides(c, {}).empty());
    expectSameUnit(c, syntheticUnit());
}

TEST(Overrides, JsonRoundTrip) {
    const auto o = sampleOverrides();
    const std::string text = formats::overridesToJson("l4_pool", o);
    const auto [unit, back] = formats::overridesFromJson(text);
    EXPECT_EQ(unit, "l4_pool");
    EXPECT_TRUE(back == o);
    EXPECT_EQ(formats::overridesToJson(unit, back), text) << "stable output (diff-friendly project files)";
    // Bit-exact floats through the text form.
    formats::UnitOverrides f;
    f.intros[1].position = std::array{0.1f, -1234.5678f, 3.4028235e38f};
    EXPECT_TRUE(formats::overridesFromJson(formats::overridesToJson("u", f)).second == f);
}

// A version-1 light record (no nearWidth / fade / flicker fields) still matches and applies, leaving those fields; an
// environment made for other values is skipped.
TEST(Overrides, Version1LightsAndEnvironmentMismatch) {
    const auto [name, o] = formats::overridesFromJson(R"({"schema":"ou-unit-overrides","version":1,"unit":"u","lights":{"0":{
        "original":{"position":[5,0,0],"direction":[0,0,0],"color":[0,2,0],"radius":300,"coneInner":0,"coneOuter":0,"shadow":false,"lit":true},
        "values":{"position":[5,0,0],"direction":[0,0,0],"color":[0,2,0],"radius":600,"coneInner":0,"coneOuter":0,"shadow":false,"lit":true}}}})");
    formats::Unit u = syntheticUnit();
    u.environment.lights[0].fadeRange = 77;
    EXPECT_TRUE(formats::applyOverrides(u, o).empty());
    EXPECT_EQ(u.environment.lights[0].radius, 600.f);
    EXPECT_EQ(u.environment.lights[0].fadeRange, 77.f);
    formats::UnitOverrides e;
    e.environment.emplace(); // made for a unit with all-zero values
    formats::Unit v = syntheticUnit();
    ASSERT_EQ(formats::applyOverrides(v, e).size(), 1u);
    EXPECT_EQ(v.environment.fogFar, 9000.f);
}

// Water records: read from intro data, applied by game::findWater; applyOverrides reports only uids without data.
TEST(Overrides, WaterReadAndUnknownIntro) {
    std::vector<uint8_t> data(0xB0, 0);
    const auto put = [&](size_t o, float v) { std::memcpy(data.data() + o, &v, 4); };
    put(0x54, 10), put(0x58, 20), put(0x5C, 30), put(0x34, 5), put(0x6C, 2), put(0x78, 0.5f), put(0x94, 0.25f), put(0x3C, 7);
    data[0x4E] = 3; // waves + horizontal current
    const auto w = formats::WaterValues::read(data);
    ASSERT_TRUE(w);
    EXPECT_EQ(w->halfExtents[2], 30.f);
    EXPECT_EQ(w->depth, 5.f);
    EXPECT_TRUE(w->waves && w->flowLevel);
    EXPECT_EQ(w->wave[1][0], 0.5f);
    EXPECT_EQ(w->wave[1][2], 0.25f);
    EXPECT_EQ(w->flowStrength, 7.f);
    EXPECT_FALSE(formats::WaterValues::read(std::span(data).first(0xAF)));

    formats::Unit u = syntheticUnit();
    formats::UnitOverrides o;
    o.water[10] = {*w, *w}; // intro 10 has no data
    o.water[11] = {*w, *w};
    const auto skipped = formats::applyOverrides(u, o);
    ASSERT_EQ(skipped.size(), 1u);
    EXPECT_NE(skipped[0].find("water 10"), std::string::npos);
}

TEST(Overrides, JsonRejectsBadDocuments) {
    const auto bad = [](const std::string& s) { EXPECT_THROW(formats::overridesFromJson(s), cdc::FormatError) << s; };
    bad("not json");
    bad(R"({"schema":"other","version":1,"unit":"u"})");
    bad(R"({"schema":"ou-unit-overrides","version":3,"unit":"u"})");
    bad(R"({"schema":"ou-unit-overrides","version":2,"unit":"u","environment":{"original":{},"values":{}}})");
    bad(R"({"schema":"ou-unit-overrides","version":2,"unit":"u","triggers":{"5":{"values":{"type":4,"half":[1,1,1],"radius":0,"oneSided":false}}}})");
    bad(R"({"schema":"ou-unit-overrides","version":2,"unit":"u","triggers":{"5":{"values":{"type":1,"half":[1,-1,1],"radius":0,"oneSided":false}}}})");
    bad(R"({"schema":"ou-unit-overrides","version":2,"unit":"u","water":{"5":{"original":{},"values":{}}}})");
    bad(R"({"schema":"ou-unit-overrides","version":1})");
    bad(R"({"schema":"ou-unit-overrides","version":1,"unit":"u","intros":{"x":{}}})");
    bad(R"({"schema":"ou-unit-overrides","version":1,"unit":"u","intros":{"5":{"position":[1,2]}}})");
    bad(R"({"schema":"ou-unit-overrides","version":1,"unit":"u","intros":{"5":{"flags":[1,2,3,256]}}})");
    bad(R"({"schema":"ou-unit-overrides","version":1,"unit":"u","added":[{"uid":5000,"objectId":1,"position":[0,0,0],"rotation":[0,0,0]}]})");
    bad(R"({"schema":"ou-unit-overrides","version":1,"unit":"u","imfs":{"-1":{"original":[],"matrix":[]}}})");
    const auto empty = formats::overridesFromJson(R"({"schema":"ou-unit-overrides","version":1,"unit":"u"})");
    EXPECT_TRUE(empty.second.empty());
}

TEST(Overrides, LoadDirectory) {
    const auto dir = std::filesystem::temp_directory_path() / ("ou-overrides-test-" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "l4_pool.json") << formats::overridesToJson("l4_pool", sampleOverrides());
    std::ofstream(dir / "notes.txt") << "ignored";
    auto got = formats::loadOverrides(dir);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_TRUE(got.at("l4_pool") == sampleOverrides());
    std::ofstream(dir / "l4_ballcourt.json") << formats::overridesToJson("l4_pool", {}); // name mismatch
    EXPECT_THROW(formats::loadOverrides(dir), cdc::FormatError);
    std::filesystem::remove_all(dir);
}

// ---- real data (skipped without OU_GAME_DIR) ------------------------------------------------------------------------

namespace {
const char* gameDir() { return std::getenv("OU_GAME_DIR"); }
cdc::Drm unitDrm(const cdc::BigfileSet& bf, const std::string& name) { return cdc::parseDrm(*bf.read("pc-w\\" + name + ".drm")); }
struct ClearOverrides {
    ~ClearOverrides() { formats::clearUnitOverrides(); }
};
} // namespace

TEST(OverridesReal, RegistryReachesParseUnitAndScenes) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const ClearOverrides clear;
    const auto ball = unitDrm(bf, "l4_ballcourt"), pool = unitDrm(bf, "l4_pool");
    const auto ballOriginal = formats::parseOriginalUnit(ball), poolOriginal = formats::parseOriginalUnit(pool);
    EXPECT_FALSE(formats::unitOverrides());
    expectSameUnit(formats::parseUnit(ball), ballOriginal); // no set: the original parser
    EXPECT_NE(formats::unitFingerprint(ball), formats::unitFingerprint(pool));

    // Door 6505 (scripted) and a scriptless placed prop with a mesh: both moved by 500 units in x.
    const auto sceneBefore = formats::loadLevelScene(bf, "pc-w\\l4_ballcourt.drm");
    int32_t prop = 0;
    for (const auto& in : ballOriginal.intros)
        if (!in.scriptId && !formats::dormant(in) && in.objectId != formats::kMarkerObjectId &&
            std::ranges::any_of(sceneBefore.meshes, [&](const scene::MeshData& m) { return m.origin.ends_with(" @intro " + std::to_string(in.uniqueId)); })) {
            prop = in.uniqueId;
            break;
        }
    ASSERT_NE(prop, 0) << "a scriptless prop with a mesh";
    formats::UnitOverrides o;
    for (const int32_t uid : {6505, prop}) {
        const auto* in = byUid(ballOriginal, uid);
        ASSERT_TRUE(in) << uid;
        o.intros[uid].position = std::array{in->position[0] + 500, in->position[1], in->position[2]};
    }
    formats::setUnitOverrides(bf, {{"l4_ballcourt", o}, {"l4_pool", {}}});
    const auto r = formats::unitOverrides();
    ASSERT_TRUE(r);
    EXPECT_TRUE(r->find(ball));
    EXPECT_FALSE(r->find(pool)) << "empty entries are dropped";

    const auto edited = formats::parseUnit(ball);
    for (const int32_t uid : {6505, prop})
        EXPECT_EQ(byUid(edited, uid)->position[0], byUid(ballOriginal, uid)->position[0] + 500) << uid;
    expectSameUnit(formats::parseOriginalUnit(ball), ballOriginal);
    expectSameUnit(formats::parseUnit(pool), poolOriginal); // other units untouched

    const auto sceneAfter = formats::loadLevelScene(bf, "pc-w\\l4_ballcourt.drm");
    ASSERT_EQ(sceneAfter.meshes.size(), sceneBefore.meshes.size());
    size_t moved = 0;
    for (size_t i = 0; i < sceneBefore.meshes.size(); ++i) {
        const auto& m = sceneBefore.meshes[i];
        const bool ours = m.origin.ends_with(" @intro " + std::to_string(prop)) || m.origin.find(" @intro 6505") != std::string::npos;
        const float dx = sceneAfter.meshes[i].transform[12] - m.transform[12];
        if (ours) {
            EXPECT_NEAR(dx, 500.f, 1e-2f) << m.origin;
            ++moved;
        } else {
            EXPECT_EQ(dx, 0.f) << m.origin;
        }
    }
    EXPECT_GE(moved, 2u);

    formats::clearUnitOverrides();
    expectSameUnit(formats::parseUnit(ball), ballOriginal);
}

// Terrain group overrides (game::loadUnitData applies them at collision load): JSON round trip, equality, and refused
// malformed entries.
TEST(Overrides, TerrainGroupsRoundTrip) {
    formats::UnitOverrides o;
    o.terrainGroups = {{0, false}, {5, true}};
    EXPECT_FALSE(o.empty());
    const auto [unit, back] = formats::overridesFromJson(formats::overridesToJson("l4_pool", o));
    EXPECT_EQ(unit, "l4_pool");
    EXPECT_EQ(back.terrainGroups, o.terrainGroups);
    EXPECT_TRUE(back == o);
    formats::UnitOverrides other = o;
    other.terrainGroups[5] = false;
    EXPECT_FALSE(other == o);
    const auto doc = [](const char* groups) {
        return std::string(R"({"schema": "ou-unit-overrides", "version": 2, "unit": "u", "terrainGroups": )") + groups + "}";
    };
    EXPECT_THROW(formats::overridesFromJson(doc(R"({"3": 1})")), cdc::FormatError);
    EXPECT_THROW(formats::overridesFromJson(doc(R"({"-1": false})")), cdc::FormatError);
    EXPECT_THROW(formats::overridesFromJson(doc(R"([false])")), cdc::FormatError);
    EXPECT_EQ(formats::overridesFromJson(doc(R"({"3": false})")).second.terrainGroups.at(3), false);
}
