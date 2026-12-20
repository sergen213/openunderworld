#include "save/Save.hpp"
#include "script/Vm.hpp"

#include "cdc/Cdc.hpp"
#include "formats/Formats.hpp"
#include "render/OriginalShading.hpp"
#include "render/Ocean.hpp"
#include "render/ShaderTranslate.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <future>
#include <set>
#include <zlib.h>

#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <fstream>
#include <memory>

using namespace ou;
using game::vec3;

namespace {

namespace fs = std::filesystem;

// As test_game.cpp: root moves forward (model -Y) by `perKey` units per key, 1/30 s keys.
anim::Clip rootClip(int keys, float perKey) {
    anim::Clip c;
    c.keyCount = uint16_t(keys);
    c.timePerKey = 100;
    c.tracks.resize(1);
    if (perKey != 0)
        for (int i = 0; i < keys; ++i) c.tracks[0][anim::TransY].push_back(-perKey * float(i + 1));
    return c;
}

game::AnimLibrary syntheticAnims() {
    game::AnimLibrary a;
    a.skeleton.bones.resize(1);
    a.clips["ng_idle"] = rootClip(50, 0);
    a.clips["ng_walk"] = rootClip(38, 11.6f);
    a.clips["ng_run"] = rootClip(20, 42.47f);
    return a;
}

void addFloor(collision::CollisionMesh& m, float x0, float y0, float x1, float y1, float z) {
    const auto b = uint32_t(m.vertices.size());
    m.vertices.insert(m.vertices.end(), {{x0, y0, z}, {x1, y0, z}, {x1, y1, z}, {x0, y1, z}});
    m.faces.push_back({{b, b + 1, b + 2}});
    m.faces.push_back({{b, b + 2, b + 3}});
}

// Portal plane x = `x` spanning y [y0, y0 + 2000], z [z0, z0 + 2000], in its unit's frame.
formats::Portal portal(const std::string& to, int16_t signal, int16_t toSignal, float x, float y0, float z0) {
    formats::Portal p{};
    p.toUnit = to, p.signal = signal, p.toSignal = toSignal;
    const float lo[3] = {x, y0, z0}, hi[3] = {x, y0 + 2000, z0 + 2000};
    for (int i = 0; i < 3; ++i) p.min[i] = lo[i], p.max[i] = hi[i], p.normal[i] = i == 0;
    const float q[4][3] = {{x, y0, z0}, {x, y0 + 2000, z0}, {x, y0 + 2000, z0 + 2000}, {x, y0, z0 + 2000}};
    std::copy(&q[0][0], &q[0][0] + 12, &p.quad[0][0]);
    return p;
}

// Three units in a row, each in its own frame: A [-2000, 2000] at z 0; B [10000, 14000] at z 500 (world
// offset -8000, -6000, -500 from the A|B portal pair); C beyond B. One checkpoint in B, one ledge in C.
std::atomic<int> loads = 0; // the background streamer calls syntheticUnit too
game::UnitData syntheticUnit(const std::string& name) {
    ++loads;
    game::UnitData u;
    u.name = name;
    if (name == "a") {
        addFloor(u.col, -2000, -1000, 2000, 1000, 0);
        u.portals = {portal("b", 11, 21, 2000, -1000, 0)};
        u.spawn = game::Spawn{{0, 0, 0}, 0, true};
    } else if (name == "b") {
        addFloor(u.col, 10000, 5000, 14000, 7000, 500);
        u.portals = {portal("a", 21, 11, 10000, 5000, 500), portal("c", 22, 31, 14000, 5000, 500)};
        u.checkpoints = {{77, {11500, 6000, 500}, 0.5f}};
        u.spawn = game::Spawn{{12000, 6000, 500}, 0, true};
    } else if (name == "c") {
        addFloor(u.col, 0, 0, 4000, 2000, 0);
        u.col.markup.push_back({1, 5, {{100, 100, 0}, {200, 100, 0}}});
        u.portals = {portal("b", 31, 22, 0, 0, 0)};
        u.spawn = game::Spawn{{2000, 1000, 0}, 0, true};
    } else if (name == "l1_cine_ship_sinking" || name == "l3_mansion_exterior_afterburn" || name == "l6_ship_natla_room") {
        // Cinematic-only registration needs the unit reference, not a gameplay spawn or collision.
    } else {
        throw cdc::FormatError("pc-w\\" + name + ".drm not in bigfile");
    }
    return u;
}

game::Actions forward() {
    game::Actions a;
    a.move.y = 1;
    return a;
}

// Stick input as if the camera still looked along `yaw0` (the orbit camera drags after Lara; test_game.cpp has the same).
game::Actions fixedCamera(const game::World& w, game::Actions a, float yaw0) {
    const float d = w.camera().yaw - yaw0, c = std::cos(d), s = std::sin(d);
    a.move = {a.move.x * c + a.move.y * s, a.move.y * c - a.move.x * s};
    return a;
}

std::string withHeader(int version, const std::string& body) {
    char h[64];
    std::snprintf(h, sizeof h, "OUSAVE %d %08lx %zu\n", version, crc32(0, reinterpret_cast<const Bytef*>(body.data()), uInt(body.size())),
                  body.size());
    return h + body;
}

save::SaveGame sample() {
    save::SaveGame s;
    s.unit = "l4_ragnarok_room";
    s.player.state = game::State::Shimmy;
    s.player.pos = {-1234.5678f, 9876.54321f, 3.0e-3f};
    s.player.yaw = 2.2f;
    s.player.vel = {1, -2, 3.5f};
    s.player.clip = "ledgeb_right";
    s.player.clipTime = 12.3456789012345;
    s.player.clipStart = -1.0 / 6.0;
    s.player.clipRate = -1;
    s.player.loop = true;
    s.player.ledgeSeg = 3, s.player.ledgeT = 17.25f, s.player.ledgeSide = -1;
    s.player.runJump = true;
    s.player.regrabCooldown = 0.125f;
    s.ledgeUnit = "l4_pool", s.ledgeIndex = 42;
    s.cameraYaw = 1.5f, s.cameraPitch = -0.4f;
    s.checkpoint = game::CheckpointRef{"l4_pool", 5502};
    s.collected = {7, 9, 5501};
    s.script = {{"5497", {{"state", 2}, {"fired", true}}}};
    s.ticks = 4321;
    return s;
}

void expectSame(const game::PlayerState& a, const game::PlayerState& b) {
    EXPECT_EQ(a.state, b.state);
    EXPECT_EQ(a.pos, b.pos);
    EXPECT_EQ(a.yaw, b.yaw);
    EXPECT_EQ(a.vel, b.vel);
    EXPECT_EQ(a.clip, b.clip);
    EXPECT_EQ(a.clipTime, b.clipTime);
    EXPECT_EQ(a.clipStart, b.clipStart);
    EXPECT_EQ(a.clipRate, b.clipRate);
    EXPECT_EQ(a.loop, b.loop);
    EXPECT_EQ(a.ledge, b.ledge);
    EXPECT_EQ(a.ledgeSeg, b.ledgeSeg);
    EXPECT_EQ(a.ledgeT, b.ledgeT);
    EXPECT_EQ(a.ledgeSide, b.ledgeSide);
    EXPECT_EQ(a.runJump, b.runJump);
    EXPECT_EQ(a.regrabCooldown, b.regrabCooldown);
}

fs::path tempDir(const char* name) {
    const fs::path d = fs::temp_directory_path() / ("ou_save_test_" + std::to_string(::getpid())) / name;
    fs::remove_all(d);
    fs::create_directories(d);
    return d;
}

std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
void spit(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }

// Puts Lara in front of switch `uid` as she walks up to it (test_gates' Action::Use): the first of eight sides 100 out
// from its origin, facing it, where she engages its use record (World::engaged). Its origin itself lies inside its wall,
// out of which she is pushed (OU-PLY-012).
void placeToUse(game::World& w, int32_t uid) {
    const auto* t = w.script().find(uid);
    ASSERT_TRUE(t);
    const vec3 at = t->pos;
    for (int k = 0; k < 8; ++k) {
        const float a = t->rot.z + float(k) * glm::quarter_pi<float>();
        game::PlayerState s;
        s.pos = at + vec3(std::cos(a), std::sin(a), 0) * 100.0f;
        if (const auto floor = w.collision().groundProbe(s.pos + vec3(0, 0, 200), 600, 0x0F)) s.pos.z = floor->point.z;
        s.yaw = a + glm::pi<float>();
        w.restore(s, s.yaw, -0.25f);
        if (w.engaged().uid == uid) return;
    }
    FAIL() << "no side of " << uid << " engages it";
}

} // namespace

// ---- format ------------------------------------------------------------------------------------

TEST(Save, RoundTripIsExact) {
    auto s = sample();
    s.outfit = "lara_casual";
    const auto r = save::parse(save::serialize(s));
    EXPECT_EQ(r.unit, s.unit);
    expectSame(r.player, s.player);
    EXPECT_EQ(r.ledgeUnit, s.ledgeUnit);
    EXPECT_EQ(r.ledgeIndex, s.ledgeIndex);
    EXPECT_EQ(r.cameraYaw, s.cameraYaw);
    EXPECT_EQ(r.cameraPitch, s.cameraPitch);
    EXPECT_EQ(r.checkpoint, s.checkpoint);
    EXPECT_EQ(r.collected, s.collected);
    EXPECT_EQ(r.script, s.script);
    EXPECT_EQ(r.ticks, s.ticks);
    EXPECT_EQ(r.outfit, "lara_casual");
    EXPECT_EQ(save::serialize(r), save::serialize(s));
}

TEST(Save, GrappleCarrierSpeedRoundTrips) {
    game::World live(syntheticUnit, "a", syntheticAnims()), loaded(syntheticUnit, "a", syntheticAnims());
    auto p = live.player().state();
    p.state = game::State::GrapplePull;
    p.grappleUid = 6695;
    p.grappleKind = game::GrappleKind::Mounted;
    p.ropeLength = 1200;
    const auto reload = [&](float speed) {
        p.stroke.carrierSpeed = speed;
        live.restore(p, p.yaw, 0);
        save::apply(save::parse(save::serialize(save::capture(live))), loaded);
    };
    reload(3.25f);
    EXPECT_FLOAT_EQ(loaded.player().state().stroke.carrierSpeed, 3.25f);
    EXPECT_THROW(reload(-1), save::SaveError);
    EXPECT_THROW(loaded.restoreObjects({{"releasingHook", 6695}}), std::runtime_error);
}

TEST(Save, RejectsCorruptAndTruncated) {
    const std::string good = save::serialize(sample());
    EXPECT_NO_THROW(save::parse(good));
    EXPECT_THROW(save::parse(""), save::SaveError);
    EXPECT_THROW(save::parse(good.substr(0, good.size() - 1)), save::SaveError);   // truncated body
    EXPECT_THROW(save::parse(good.substr(0, good.find('\n'))), save::SaveError);   // header only
    std::string flipped = good;
    flipped[flipped.size() / 2] ^= 0x04;
    EXPECT_THROW(save::parse(flipped), save::SaveError);                           // checksum
    EXPECT_THROW(save::parse("XXSAVE" + good.substr(6)), save::SaveError);         // magic
    EXPECT_THROW(save::parse(good + "x"), save::SaveError);                        // trailing bytes
    EXPECT_THROW(save::parse(withHeader(99, "{}")), save::SaveError);              // future version
    EXPECT_THROW(save::parse(withHeader(2, "[1, 2]")), save::SaveError);           // not an object
    EXPECT_THROW(save::parse(withHeader(2, "{\"unit\": \"a\"}")), save::SaveError); // no player
    EXPECT_THROW(save::parse(withHeader(2, R"({"unit":"a","player":{"state":"idle","pos":[1,2],"yaw":0}})")), save::SaveError);
    EXPECT_THROW(save::parse(withHeader(2, R"({"unit":"a","player":{"state":"teleport","pos":[1,2,3],"yaw":0}})")), save::SaveError);
    EXPECT_THROW(save::parse(withHeader(2, R"({"unit":"a","player":{"state":"idle","pos":[1,2,3],"yaw":0},"outfit":"..\\x"})")), save::SaveError);
}

TEST(Save, MigratesVersion1) {
    const auto s = save::parse(withHeader(1, R"({"unit":"l4_pool","player":{"state":"run","pos":[1.5,-2,3],"yaw":0.75},"checkpoint":5502})"));
    EXPECT_EQ(s.unit, "l4_pool");
    EXPECT_EQ(s.player.state, game::State::Run);
    EXPECT_EQ(s.player.pos, vec3(1.5f, -2, 3));
    EXPECT_EQ(s.player.clipStart, 0.0);
    EXPECT_EQ(s.cameraYaw, 0.75f); // v1 had no camera: behind Lara
    ASSERT_TRUE(s.checkpoint);
    EXPECT_EQ(*s.checkpoint, (game::CheckpointRef{"l4_pool", 5502}));
    EXPECT_TRUE(s.collected.empty());
    EXPECT_TRUE(s.script.empty());
    // and it is written back as the current version
    EXPECT_EQ(save::serialize(s).rfind("OUSAVE 3 ", 0), 0u);
}

// Version 2 (up to 0.42) had no checkpoint save: it loads with none, and the state its first tick ends with becomes
// what a death restores; written back it is version 3 with that save inside.
TEST(Save, MigratesVersion2) {
    game::World w(syntheticUnit, "a", syntheticAnims(), game::Spawn{{1500, 0, 0}, 0});
    for (int i = 0; i < 5; ++i) w.tick({});
    w.collected = {3};
    auto v3 = save::capture(w);
    ASSERT_TRUE(v3.checkpointSave.is_object());
    const std::string current = save::serialize(v3);
    // the same body as version 2 wrote it: no "checkpointSave" key
    auto body = nlohmann::json::parse(current.substr(current.find('\n') + 1));
    body.erase("checkpointSave");
    const auto old = save::parse(withHeader(2, body.dump(1)));
    EXPECT_TRUE(old.checkpointSave.is_null());
    EXPECT_EQ(old.collected, (std::set<int32_t>{3}));
    game::World l(syntheticUnit, "a", syntheticAnims(), game::Spawn{{1500, 0, 0}, 0});
    save::apply(old, l);
    EXPECT_TRUE(l.checkpointSave().is_null());
    l.tick({});
    ASSERT_TRUE(l.checkpointSave().is_object());
    EXPECT_EQ(l.checkpointSave().at("collected"), nlohmann::json(std::set<int32_t>{3}));
    const std::string again = save::serialize(save::capture(l));
    EXPECT_EQ(again.rfind("OUSAVE 3 ", 0), 0u);
    EXPECT_EQ(save::serialize(save::parse(again)), again);
    // a malformed checkpoint save is rejected at the load, not at the death that would read it
    body["checkpointSave"] = {{"ticks", 5}};
    EXPECT_THROW(save::parse(withHeader(3, body.dump(1))), save::SaveError);
    EXPECT_THROW(save::parse(withHeader(4, body.dump(1))), save::SaveError); // a newer version is never guessed
}

TEST(Save, SlotNames) {
    EXPECT_EQ(save::slotPath("quick", "/x"), fs::path("/x/quick.ousave"));
    EXPECT_THROW(save::slotPath("../etc/passwd", "/x"), save::SaveError);
    EXPECT_THROW(save::slotPath("", "/x"), save::SaveError);
    ::setenv("XDG_DATA_HOME", "/tmp/xdg-test", 1);
    EXPECT_EQ(save::saveDir(), fs::path("/tmp/xdg-test/openunderworld/saves"));
}

TEST(Save, AtomicWriteKeepsBackup) {
    const fs::path dir = tempDir("atomic") / "saves"; // created by writeFile
    const fs::path p = save::slotPath("quick", dir);
    auto s1 = sample(), s2 = sample();
    s2.unit = "l4_pool";
    save::writeFile(p, save::serialize(s1));
    EXPECT_FALSE(fs::exists(p.string() + ".bak"));
    save::writeFile(p, save::serialize(s2));
    EXPECT_EQ(save::readFile(p).unit, "l4_pool");
    EXPECT_EQ(slurp(p.string() + ".bak"), save::serialize(s1));
    EXPECT_FALSE(fs::exists(p.string() + ".tmp"));
    EXPECT_FALSE(fs::exists(p.string() + ".bak.tmp"));

    // A crash mid-write leaves a partial .tmp: the slot is untouched and the next write succeeds.
    spit(p.string() + ".tmp", save::serialize(s1).substr(0, 20));
    EXPECT_EQ(save::readFile(p).unit, "l4_pool");
    save::writeFile(p, save::serialize(s1));
    EXPECT_EQ(save::readFile(p).unit, s1.unit);

    // Corrupt slot: readFile falls back to the backup and says so; both corrupt: error.
    std::string bad = slurp(p);
    bad.resize(bad.size() / 2);
    spit(p, bad);
    bool usedBackup = false;
    EXPECT_EQ(save::readFile(p, &usedBackup).unit, "l4_pool");
    EXPECT_TRUE(usedBackup);
    spit(p.string() + ".bak", "garbage");
    EXPECT_THROW(save::readFile(p), save::SaveError);
    fs::remove_all(dir.parent_path());
}

TEST(Save, TreasureHuntArchiveSurvivesNewGameAndInterruptedWrites) {
    const fs::path dir = tempDir("hunt");
    const auto ordinary = save::slotPath("autosave", dir);
    const auto archive = dir / "treasure-hunt" / "checkpoint.ousave";
    save::SaveGame arctic;
    arctic.chapter = 7, arctic.unit = "l7_thin_ice";
    save::writeFile(ordinary, save::serialize(arctic));
    EXPECT_THROW(save::readTreasureHunt(dir), save::SaveError);
    EXPECT_FALSE(save::archiveTreasureHunt(arctic, dir));
    save::SaveGame ending;
    ending.chapter = 7, ending.unit = "l7_monastery", ending.ticks = 10;
    ending.collected = {321, 3838}, ending.found = {1, 1, 0};
    save::writeFile(ordinary, save::serialize(ending));
    EXPECT_EQ(save::readTreasureHunt(dir).collected, ending.collected) << "legacy profile";
    EXPECT_TRUE(save::archiveTreasureHunt(ending, dir));
    auto hunt = ending;
    hunt.chapter = 2, hunt.unit = "l2_cliffclimb", hunt.treasureHunt = true;
    hunt.collected.insert(2588), ++hunt.found[1], hunt.ticks = 20;
    EXPECT_TRUE(save::archiveTreasureHunt(hunt, dir));
    save::SaveGame newGame;
    newGame.unit = "l3_main_bedroom";
    for (int i = 0; i < 3; ++i) save::writeFile(ordinary, save::serialize(newGame));
    EXPECT_FALSE(save::archiveTreasureHunt(newGame, dir));
    EXPECT_FALSE(save::archiveTreasureHunt(ending, dir));
    auto stale = hunt;
    stale.collected.erase(2588), stale.ticks = 999;
    save::writeFile(ordinary, save::serialize(stale));
    EXPECT_EQ(save::readTreasureHunt(dir).collected, hunt.collected);
    EXPECT_FALSE(save::archiveTreasureHunt(stale, dir));
    spit(archive.string() + ".tmp", "partial");
    EXPECT_EQ(save::readTreasureHunt(dir).collected, hunt.collected);
    spit(archive, "damaged");
    EXPECT_TRUE(save::archiveTreasureHunt(hunt, dir));
    EXPECT_EQ(save::readFile(archive.string() + ".bak").collected, ending.collected);
    EXPECT_EQ(save::readFile(archive).collected, hunt.collected);
    EXPECT_FALSE(fs::exists(archive.string() + ".tmp"));
    EXPECT_TRUE(save::archiveTreasureHunt(hunt, dir));
    EXPECT_EQ(save::readFile(archive.string() + ".bak").collected, ending.collected) << "unchanged archive retained its backup";
    const save::Profile completed{0x1ff, true, false, true};
    save::writeProfile(completed, dir);
    save::writeProfile(completed, dir);
    spit(dir / "profile.json", "partial");
    EXPECT_EQ(save::readProfile(dir), completed);
    save::writeProfile(completed, dir);
    spit(dir / "profile.json", "partial");
    EXPECT_EQ(save::readProfile(dir), completed) << "a second interrupted write retained the good backup";
    fs::remove_all(dir);
}

// Flat-room fixture, not a campaign route. A reward reactivates the current checkpoint (0x5DB6A0).
// Exercise the real reward IDs, collection, checkpoint and archive paths without seeding the inventory.
TEST(Save, TreasureHuntRecoversRewardCheckpointFromRotatedAutosave) {
    const auto loader = [](const std::string& name) {
        auto u = syntheticUnit("a");
        u.name = name;
        u.portals.clear();
        const int chapter = game::chapterOfUnit(name);
        u.checkpoints = {{10000 + chapter, {0, 0, 0}, 0}};
        const auto& rewards = game::chapterRewards(chapter);
        for (int32_t id : rewards.treasures)
            if (!formats::isBornUid(id)) {
                u.pickups.push_back({id, game::PickupKind::Treasure, {75, 0, 0}});
                break;
            }
        u.pickups.push_back({rewards.relic, game::PickupKind::Relic, {150, 0, 0}});
        return u;
    };
    const auto dir = tempDir("hunt-rotation");
    const auto autosave = save::slotPath("autosave", dir);
    game::World w(loader, "l1_seatop", syntheticAnims());
    w.treasureHunt = true;
    game::Actions use;
    use.interact = true;
    std::set<int32_t> earned;
    for (const auto& r : game::kRevisits) {
        SCOPED_TRACE(r.unit);
        w.startChapter(r.chapter);
        w.tick({});
        ASSERT_TRUE(w.checkpoint());
        for (const auto kind : {game::PickupKind::Treasure, game::PickupKind::Relic}) {
            const auto requests = w.autosaveRequests();
            w.tick(use);
            ASSERT_EQ(w.pickedUp().size(), 1u);
            EXPECT_EQ(w.pickedUp().front().kind, kind);
            ASSERT_TRUE(earned.insert(w.pickedUp().front().id).second);
            EXPECT_EQ(w.autosaveRequests(), requests + 1);
            EXPECT_EQ(w.checkpointSave().at("ticks"), w.ticks());
            w.respawn();
            EXPECT_EQ(w.collected, earned);
            w.tick({});
        }
        const auto checkpoint = save::captureCheckpoint(w);
        save::writeFile(autosave, save::serialize(checkpoint));
        if (r.chapter == 1) ASSERT_TRUE(save::archiveTreasureHunt(checkpoint, dir));
    }
    // The autosave reached disk before the archive. Loading the older branch rotated the good slot
    // into .bak. A valid primary alone must not hide those additional rewards.
    const auto stale = save::readFile(dir / "treasure-hunt" / "checkpoint.ousave");
    save::writeFile(autosave, save::serialize(stale));
    game::World resumed(loader, "l2_cliffclimb", syntheticAnims());
    save::startTreasureHunt(save::readTreasureHunt(dir), resumed);
    EXPECT_EQ(resumed.currentUnit().data.name, game::kRevisits.back().unit);
    EXPECT_EQ(resumed.collected, earned);
    EXPECT_EQ(resumed.found, (std::array<int, 3>{6, 6, 0}));
    EXPECT_FLOAT_EQ(resumed.health().max(), 2000);
    resumed.tick({});
    resumed.tick(use);
    EXPECT_TRUE(resumed.pickedUp().empty());
    fs::remove_all(dir);
}

TEST(Stream, RejectsContradictoryCheckpointMetadata) {
    game::World w(syntheticUnit, "a", syntheticAnims());
    w.tick({});
    auto slot = save::captureCheckpoint(w);
    EXPECT_NO_THROW(save::parse(save::serialize(slot)));
    slot.collected.insert(123);
    EXPECT_THROW(save::parse(save::serialize(slot)), save::SaveError);
    slot = save::captureCheckpoint(w);
    ++slot.ticks;
    EXPECT_THROW(save::parse(save::serialize(slot)), save::SaveError);
}

// ---- streaming world (synthetic units) ---------------------------------------------------------

TEST(Stream, CrossesPortalLoadsNeighboursUnloadsOld) {
    loads = 0;
    game::World w(syntheticUnit, "a", syntheticAnims(), game::Spawn{{1500, 0, 0}, 0});
    ASSERT_EQ(w.units().size(), 2u); // a + its neighbour b
    EXPECT_EQ(w.currentUnit().data.name, "a");
    EXPECT_EQ(w.units()[1].offset, vec3(-8000, -6000, -500));
    EXPECT_TRUE(w.collision().groundProbe({3000, 0, 100}, 200)); // b's floor, relocated next to a's
    float minZ = 0;
    std::string seen;
    for (int i = 0; i < 300 && w.currentUnit().data.name != "c"; ++i) {
        w.tick(forward());
        minZ = std::min(minZ, w.player().state().pos.z);
        if (w.currentUnit().data.name == "b" && seen.empty()) {
            seen = "b";
            EXPECT_EQ(w.units().size(), 3u); // b, a, c
        }
    }
    EXPECT_EQ(seen, "b");
    ASSERT_EQ(w.currentUnit().data.name, "c");
    EXPECT_GT(minZ, -1.0f); // continuous floor: never fell
    EXPECT_NE(w.player().state().state, game::State::Fall);
    ASSERT_EQ(w.units().size(), 2u); // a unloaded
    for (const auto& u : w.units()) EXPECT_NE(u.data.name, "a");
    EXPECT_EQ(w.currentUnit().offset, vec3(14000 - 8000, 5000 - 6000, 500 - 500));
    EXPECT_EQ(w.markupIndex("c", 0), int(w.currentUnit().markupBase));
    EXPECT_EQ(w.markupOwner(int(w.currentUnit().markupBase)), (std::pair<std::string, int>{"c", 0}));
    EXPECT_TRUE(w.warnings.empty());
}

TEST(Stream, CheckpointAndRespawn) {
    game::World w(syntheticUnit, "a", syntheticAnims(), game::Spawn{{1500, 0, 0}, 0});
    EXPECT_FALSE(w.checkpoint());
    for (int i = 0; i < 200 && !w.checkpoint(); ++i) w.tick(forward()); // b's checkpoint is at world x 3500
    ASSERT_TRUE(w.checkpoint());
    EXPECT_EQ(*w.checkpoint(), (game::CheckpointRef{"b", 77}));
    for (int i = 0; i < 30; ++i) w.tick(forward());
    w.respawn();
    EXPECT_EQ(w.currentUnit().data.name, "b");
    EXPECT_EQ(w.currentUnit().offset, vec3(-8000, -6000, -500));
    EXPECT_EQ(w.player().state().pos, vec3(3500, 0, 0));
    EXPECT_EQ(w.player().state().pos - w.currentUnit().offset, vec3(11500, 6000, 500));
    EXPECT_EQ(w.player().state().yaw, 0.5f);
    w.setCheckpoint(std::nullopt);
    w.respawn(); // no checkpoint: start unit + start spawn
    EXPECT_EQ(w.currentUnit().data.name, "a");
    EXPECT_EQ(w.player().state().pos, vec3(1500, 0, 0));
}

// A death restores the checkpoint save (tru.exe "Restore Game" 0x557130 SAVE_RestoreGame): the world as it was when the checkpoint was
// activated - what was collected, the grenades, the light, the weapons with their rounds, the clock - with Lara on the
// checkpoint at full health and her hands empty. Before any checkpoint it is the level start that comes back. The save
// travels in a save game bit for bit.
TEST(Stream, DeathRestoresTheCheckpointSave) {
    game::World w(syntheticUnit, "a", syntheticAnims(), game::Spawn{{1500, 0, 0}, 0});
    const auto uzi = size_t(game::Weapon::Uzi), shotgun = size_t(game::Weapon::Shotgun);
    EXPECT_TRUE(w.checkpointSave().is_null());
    w.giveWeapon(game::Weapon::Uzi, 50);
    w.tick({});
    ASSERT_TRUE(w.checkpointSave().is_object()) << "the level start is saved when its first tick ends";
    EXPECT_EQ(w.checkpointSave().at("ticks"), 1u);
    const int grenades0 = w.grenades;
    ASSERT_GT(grenades0, 1);
    // before the checkpoint
    w.collected = {3}, w.found = {1, 0, 2}, w.grenades = grenades0 - 1, w.flashlight = true;
    for (int i = 0; i < 200 && !w.checkpoint(); ++i) w.tick(forward());
    ASSERT_TRUE(w.checkpoint());
    const uint64_t at = w.ticks();
    EXPECT_EQ(w.checkpointSave().at("ticks"), at);
    const auto atCheckpoint = w.checkpointSave();
    // after it
    w.collected.insert(4), w.found = {2, 1, 0}, w.grenades = 0, w.flashlight = false;
    w.giveWeapon(game::Weapon::Shotgun, 5);
    w.damageLara(400, vec3(0), game::kDamageAbsolute);
    for (int i = 0; i < 30; ++i) w.tick(forward());
    EXPECT_EQ(w.checkpointSave(), atCheckpoint) << "nothing saves between checkpoints";
    EXPECT_LT(w.health().value(), w.health().max());
    const auto bytes = save::serialize(save::capture(w)); // a save game taken after the checkpoint
    EXPECT_EQ(save::serialize(save::parse(bytes)), bytes);
    const auto manual = save::serialize(save::captureCheckpoint(w));
    EXPECT_EQ(save::serialize(save::parse(manual)), manual);
    EXPECT_NE(manual, bytes);

    const auto expectRestored = [&](game::World& x, const char* what) {
        EXPECT_EQ(x.currentUnit().data.name, "b") << what;
        EXPECT_EQ(x.player().state().pos, vec3(3500, 0, 0)) << what;
        EXPECT_EQ(x.player().state().pos - x.currentUnit().offset, vec3(11500, 6000, 500)) << what;
        EXPECT_EQ(x.collected, (std::set<int32_t>{3})) << what;
        EXPECT_EQ(x.found, (std::array<int, 3>{1, 0, 2})) << what;
        EXPECT_EQ(x.grenades, grenades0 - 1) << what;
        EXPECT_TRUE(x.flashlight) << what;
        EXPECT_EQ(x.combat().secondary, game::Weapon::Uzi) << what;
        EXPECT_EQ(x.combat().reserve[uzi], 50) << what;
        EXPECT_EQ(x.combat().reserve[shotgun], 0) << what;
        EXPECT_EQ(x.combat().weapon, game::Weapon::Pistols) << what;
        EXPECT_FALSE(x.combat().drawn) << what;
        EXPECT_EQ(x.health().value(), x.health().max()) << what;
        EXPECT_EQ(x.ticks(), at) << what;
        EXPECT_EQ(x.checkpoint(), (game::CheckpointRef{"b", 77})) << what;
        EXPECT_EQ(x.checkpointSave(), atCheckpoint) << what << ": it can be restored again";
    };
    game::World menu(syntheticUnit, "c", syntheticAnims());
    save::apply(save::parse(manual), menu);
    expectRestored(menu, "manual menu load");
    EXPECT_EQ(menu.respawns(), 0u);
    menu.respawn();
    expectRestored(menu, "death after manual load");
    w.respawn();
    expectRestored(w, "death");
    w.collected.insert(9);
    w.respawn();
    expectRestored(w, "second death");

    game::World l(syntheticUnit, "a", syntheticAnims(), game::Spawn{{1500, 0, 0}, 0});
    save::apply(save::parse(bytes), l);
    EXPECT_EQ(l.collected, (std::set<int32_t>{3, 4})) << "the load itself is the later state";
    EXPECT_EQ(l.combat().reserve[shotgun], 5);
    l.respawn();
    expectRestored(l, "death after a load");

    // No checkpoint: the level start's save, at the start spawn.
    game::World s(syntheticUnit, "a", syntheticAnims(), game::Spawn{{1500, 0, 0}, 0});
    s.tick({});
    s.collected = {8}, s.grenades = 0;
    for (int i = 0; i < 20; ++i) s.tick(forward());
    save::apply(save::parse(save::serialize(save::captureCheckpoint(s))), menu);
    EXPECT_EQ(menu.currentUnit().data.name, "a");
    EXPECT_EQ(menu.player().state().pos, vec3(1500, 0, 0));
    EXPECT_TRUE(menu.collected.empty());
    EXPECT_EQ(menu.grenades, grenades0);
    EXPECT_EQ(menu.ticks(), 1u);
    s.respawn();
    EXPECT_EQ(s.currentUnit().data.name, "a");
    EXPECT_EQ(s.player().state().pos, vec3(1500, 0, 0));
    EXPECT_TRUE(s.collected.empty());
    EXPECT_EQ(s.grenades, grenades0);
    EXPECT_EQ(s.ticks(), 1u);
}

TEST(Stream, DeadCrossingDoesNotMoveCheckpoint) {
    const auto loader = [](const std::string& name) {
        auto u = syntheticUnit(name);
        if (name == "a") u.checkpoints = {{101, {0, 0, 0}, 0}, {102, {1200, 0, 0}, 0}};
        return u;
    };
    game::World w(loader, "a", syntheticAnims());
    w.tick({});
    ASSERT_EQ(w.checkpoint(), (game::CheckpointRef{"a", 101}));
    const auto first = w.checkpointSave();
    auto p = w.player().state();
    p.pos.x = 1200;
    w.restore(p, 0, 0);
    w.kill();
    w.tick({});
    ASSERT_TRUE(w.health().dead());
    EXPECT_EQ(w.checkpointSave(), first);
    EXPECT_EQ(w.checkpoint(), (game::CheckpointRef{"a", 101}));
    w.respawn();
    EXPECT_NEAR(w.player().state().pos.x, 0, 1);
    EXPECT_EQ(w.health().value(), w.health().max());
}

TEST(Stream, LoadingBeforeFirstCheckpointRestoresTheCorrectStart) {
    game::World a(syntheticUnit, "a", syntheticAnims());
    a.tick({});
    ASSERT_FALSE(a.checkpoint());
    game::World b(syntheticUnit, "b", syntheticAnims());
    save::apply(save::parse(save::serialize(save::capture(a))), b);
    b.respawn();
    EXPECT_EQ(b.currentUnit().data.name, "a");
    EXPECT_EQ(b.player().state().pos, a.player().state().pos);
    auto legacy = save::capture(a);
    legacy.checkpointSave.erase("startUnit");
    save::apply(save::parse(save::serialize(legacy)), b);
    b.respawn();
    EXPECT_EQ(b.currentUnit().data.name, "a");
    auto broken = save::captureCheckpoint(a);
    broken.checkpointSave["startSpawn"] = {1, 2, 3, 4};
    EXPECT_THROW(save::parse(save::serialize(broken)), save::SaveError);
    broken.checkpointSave = nullptr;
    EXPECT_THROW(save::parse(save::serialize(broken)), save::SaveError);
}

TEST(Stream, LoadingRemovesBikesFromThePreviousSession) {
    auto loader = [](const std::string& unit) {
        auto u = syntheticUnit(unit);
        if (unit == "c") u.vehicles.push_back({5482, {0, 0, 0}, 0});
        return u;
    };
    game::World w(loader, "a", syntheticAnims());
    w.tick({});
    const auto s = save::parse(save::serialize(save::capture(w)));
    ASSERT_TRUE(w.bikes().empty());
    w.enterUnit("b", std::nullopt); // c streams in with its bike
    ASSERT_TRUE(w.bikes().contains(5482));
    save::apply(s, w);
    EXPECT_TRUE(w.bikes().empty());
    EXPECT_EQ(w.serializeVehicles(), s.vehicles);
    auto legacy = s;
    legacy.enemies = legacy.vehicles = legacy.objects = nullptr;
    w.enterUnit("b", std::nullopt);
    ASSERT_TRUE(w.bikes().contains(5482));
    save::apply(legacy, w);
    EXPECT_EQ(w.serializeVehicles(), s.vehicles);
    EXPECT_EQ(w.enemies().serialize(), s.enemies);
    w.tick({});
    EXPECT_TRUE(w.bikes().empty());
}

TEST(Stream, MissingNeighbourIsAWarning) {
    game::World w([](const std::string& n) { return syntheticUnit(n == "b" ? "missing" : n); }, "a", syntheticAnims());
    EXPECT_EQ(w.units().size(), 1u);
    ASSERT_EQ(w.warnings.size(), 1u);
    EXPECT_NE(w.warnings[0].find("missing"), std::string::npos);
    EXPECT_THROW(game::World(syntheticUnit, "nope", syntheticAnims()), cdc::FormatError);
}

// Background streaming (World::setAsyncStreaming) ends the same walk a -> b -> c with the same units, offsets, collision
// and Lara as synchronous loads; a neighbour asked for joins kStreamTicks later, or at once when she crosses into it.
TEST(Stream, AsyncLoadsMatchSync) {
    game::World sync(syntheticUnit, "a", syntheticAnims(), game::Spawn{{1500, 0, 0}, 0});
    game::World async(syntheticUnit, "a", syntheticAnims(), game::Spawn{{1500, 0, 0}, 0});
    async.setAsyncStreaming(syntheticUnit);
    bool queued = false, joined = false;
    uint64_t entered = 0;
    for (int i = 0; i < 300 && sync.currentUnit().data.name != "c"; ++i) {
        sync.tick(forward()), async.tick(forward());
        ASSERT_EQ(async.currentUnit().data.name, sync.currentUnit().data.name) << "tick " << i;
        if (async.currentUnit().data.name == "b" && !entered) {
            entered = async.ticks();
            queued = async.streaming() && async.units().size() == 2; // c queued, not joined yet
        }
        if (entered && !async.streaming() && !joined) {
            joined = true;
            if (async.currentUnit().data.name == "b") EXPECT_EQ(async.ticks(), entered + game::World::kStreamTicks);
        }
    }
    EXPECT_TRUE(queued);
    EXPECT_TRUE(joined);
    ASSERT_EQ(async.currentUnit().data.name, "c");
    ASSERT_EQ(async.units().size(), sync.units().size());
    for (size_t i = 0; i < sync.units().size(); ++i) {
        EXPECT_EQ(async.units()[i].data.name, sync.units()[i].data.name);
        EXPECT_EQ(async.units()[i].offset, sync.units()[i].offset);
    }
    EXPECT_EQ(async.collision().vertices, sync.collision().vertices);
    EXPECT_EQ(async.collision().faces.size(), sync.collision().faces.size());
    expectSame(async.player().state(), sync.player().state());
    EXPECT_TRUE(async.warnings.empty());
}

TEST(Stream, PrepareBeyondPortalWithoutJoiningOrSavingIt) {
    const auto loader = [](const std::string& name) {
        auto u = syntheticUnit(name == "back" || name == "next" ? "a" : name);
        u.name = name;
        if (name == "a") u.portals.push_back(portal("back", 12, 1, -2000, -1000, 0));
        if (name == "back") u.portals = {portal("a", 1, 12, 2000, -1000, 0)};
        if (name == "c") u.portals.push_back(portal("next", 32, 41, 4000, 0, 0));
        if (name == "next") u.portals = {portal("c", 41, 32, -2000, -1000, 0)};
        return u;
    };
    std::promise<void> started, ahead;
    std::atomic<int> calls = 0;
    game::World w(loader, "a", syntheticAnims(), game::Spawn{{1500, 0, 0}, 0});
    w.setAsyncStreaming([&](const std::string& name) {
        if (name == "c" && ++calls == 1) started.set_value();
        if (name == "next") ahead.set_value();
        return loader(name);
    });
    w.tick({});
    ASSERT_EQ(started.get_future().wait_for(std::chrono::seconds(3)), std::future_status::ready);
    EXPECT_FALSE(w.streaming());
    EXPECT_EQ(w.units().size(), 3u);
    const auto slot = save::capture(w);
    EXPECT_FALSE(slot.runtime.at("stream").contains("pending"));
    EXPECT_EQ(slot.runtime.at("stream").at("loaded").size(), 3u);
    for (int i = 0; i < 100 && w.currentUnit().data.name == "a"; ++i) w.tick(forward());
    ASSERT_EQ(w.currentUnit().data.name, "b");
    ASSERT_TRUE(w.streaming());
    w.finishStreaming();
    EXPECT_EQ(w.units().size(), 3u);
    EXPECT_EQ(calls.load(), 1);
    ASSERT_EQ(w.units().back().data.name, "c");
    EXPECT_TRUE(w.units().back().data.terrain);
    w.tick({});
    // "back" is now closer than "next", but its route leads back through a.
    EXPECT_EQ(ahead.get_future().wait_for(std::chrono::seconds(3)), std::future_status::ready);
    EXPECT_FALSE(w.streaming());
}

TEST(Stream, SaveBeforeNeighbourJoinsPreservesFrameAndDeadline) {
    game::World w(syntheticUnit, "a", syntheticAnims(), game::Spawn{{1500, 0, 0}, 0});
    w.setAsyncStreaming(syntheticUnit);
    for (int i = 0; i < 100 && w.currentUnit().data.name == "a"; ++i) w.tick(forward());
    ASSERT_EQ(w.currentUnit().data.name, "b");
    ASSERT_TRUE(w.streaming());
    const auto due = w.ticks() + game::World::kStreamTicks;
    for (int i = 0; i < 7; ++i) w.tick({});
    auto slot = save::parse(save::serialize(save::capture(w)));
    w.finishStreaming();
    ASSERT_EQ(w.units().size(), 3u);
    save::apply(slot, w);
    ASSERT_TRUE(w.streaming());
    ASSERT_EQ(w.units().size(), 2u);
    EXPECT_EQ(w.units()[0].data.name, "a");
    EXPECT_EQ(w.units()[1].data.name, "b");
    while (w.ticks() < due) {
        ASSERT_TRUE(w.streaming());
        w.tick({});
    }
    ASSERT_FALSE(w.streaming());
    ASSERT_EQ(w.units().size(), 3u);
    EXPECT_EQ(w.units()[2].data.name, "c");
    EXPECT_EQ(w.units()[2].offset, vec3(6000, -1000, 0));
    auto broken = slot;
    broken.runtime["stream"]["loaded"][0][0] = "b";
    EXPECT_THROW(save::parse(save::serialize(broken)), save::SaveError);
    broken = slot;
    broken.runtime["stream"]["pending"][0][2] = due + 100;
    EXPECT_THROW(save::parse(save::serialize(broken)), save::SaveError);
}

TEST(Stream, SaveMoveLoadLandsOnSameState) {
    game::World w(syntheticUnit, "a", syntheticAnims(), game::Spawn{{1500, 0, 0}, 0});
    for (int i = 0; i < 70; ++i) w.tick(forward()); // into b, mid-run
    ASSERT_EQ(w.currentUnit().data.name, "b");
    w.collected = {3, 4};
    w.setCheckpoint(game::CheckpointRef{"a", 1});
    const auto saved = w.player().state();
    const auto savedOffset = w.currentUnit().offset;
    const auto first = save::capture(w);
    const auto bytes = save::serialize(first);
    for (int i = 0; i < 60; ++i) w.tick(forward());
    w.setCheckpoint(std::nullopt);
    w.collected.clear();
    save::apply(save::parse(bytes), w);
    EXPECT_EQ(w.currentUnit().data.name, "b");
    EXPECT_EQ(w.currentUnit().offset, savedOffset);
    expectSame(w.player().state(), saved);
    EXPECT_EQ(w.collected, (std::set<int32_t>{3, 4}));
    EXPECT_EQ(w.checkpoint(), (game::CheckpointRef{"a", 1}));
    auto again = save::capture(w);
    again.ticks = first.ticks;
    EXPECT_EQ(save::serialize(again), bytes); // the same document
    w.tick(forward());
    EXPECT_GT(w.player().state().pos.x, saved.pos.x); // and it keeps running
    // A previous slot names all positions in the current room's frame and has no saved stream.
    auto original = first;
    original.runtime = original.controller = nullptr;
    original.player.pos -= savedOffset;
    original.player.fallStartZ -= savedOffset.z;
    save::apply(save::parse(save::serialize(original)), w);
    EXPECT_EQ(w.currentUnit().offset, vec3(0));
    EXPECT_EQ(w.player().state().pos, saved.pos - savedOffset);
}

TEST(Stream, TraversalQueryAndInputStateRoundTrip) {
    game::World w(syntheticUnit, "a", syntheticAnims(), game::Spawn{{1500, 0, 0}, 0});
    for (int i = 0; i < 30; ++i) w.tick({});
    // Controller serialization fixture. The q104 straight arrival and the ladder
    // delay affect subsequent simulation even when all player matrices still match.
    auto p = w.player().state();
    p.jumpQuery = 104;
    p.aimFlags = 0x204;
    p.aimClass = -1;
    p.beamStopped = true;
    p.fastAgain = true;
    p.takeOffWait = 4.0f / 60;
    w.restore(p, 0, 0);
    auto slot = save::capture(w);
    save::apply(save::parse(save::serialize(slot)), w);
    const auto& live = w.player().state();
    EXPECT_EQ(live.jumpQuery, 104);
    EXPECT_EQ(live.aimFlags, p.aimFlags);
    EXPECT_EQ(live.aimClass, p.aimClass);
    EXPECT_TRUE(live.beamStopped);
    EXPECT_TRUE(live.fastAgain);
    EXPECT_EQ(live.takeOffWait, p.takeOffWait);
    const auto resumed = w.stateParts(true);
    for (const char* key : {"aimFlags", "aimClass", "beamStopped", "fastAgain", "takeOffWait"}) slot.controller.erase(key);
    save::apply(save::parse(save::serialize(slot)), w);
    EXPECT_NE(w.stateParts(true), resumed);
    EXPECT_EQ(live.aimFlags, 0);
    EXPECT_EQ(live.aimClass, 0);
    EXPECT_FALSE(live.beamStopped);
    EXPECT_FALSE(live.fastAgain);
    EXPECT_EQ(live.takeOffWait, 0.0f);
}

TEST(Stream, DetachedLedgeControllerSurvivesReload) {
    game::World w(syntheticUnit, "a", syntheticAnims(), game::Spawn{{1500, 0, 0}, 0});
    for (int i = 0; i < 30; ++i) w.tick({});
    auto p = w.player().state();
    ASSERT_EQ(p.ledge, -1);
    p.ledgeT = 138.30155945f; // measured after climbing out of the crypt at 4735
    p.ledgeSeg = 3;
    p.ledgeSide = -1;
    w.restore(p, 0, 0);
    auto saved = save::capture(w);
    EXPECT_TRUE(saved.ledgeUnit.empty());
    auto read = save::parse(save::serialize(saved));
    save::apply(read, w);
    EXPECT_EQ(w.player().state().ledge, -1);
    EXPECT_EQ(w.player().state().ledgeT, p.ledgeT);
    EXPECT_EQ(w.player().state().ledgeSeg, p.ledgeSeg);
    EXPECT_EQ(w.player().state().ledgeSide, p.ledgeSide);
    saved.controller.erase("detachedLedge");
    const auto legacy = save::parse(save::serialize(saved));
    EXPECT_EQ(legacy.player.ledgeT, 0);
    EXPECT_EQ(legacy.player.ledgeSeg, 0);
    EXPECT_EQ(legacy.player.ledgeSide, 1);
    saved.controller["detachedLedge"] = {3, p.ledgeT};
    EXPECT_THROW(save::parse(save::serialize(saved)), save::SaveError);
}

// Health survives save -> load (it used to load at full); saves without it load at full; bad values are rejected.
TEST(Save, HealthRoundTrip) {
    game::World w(syntheticUnit, "a", syntheticAnims(), game::Spawn{{1500, 0, 0}, 0});
    w.damageLara(337.25f, vec3(0), game::kDamageAbsolute);
    w.tick({});
    const float hp = w.health().value();
    ASSERT_LT(hp, 1000.0f);
    const auto bytes = save::serialize(save::capture(w));
    EXPECT_EQ(*save::parse(bytes).health, hp);
    w.damageLara(100, vec3(0), game::kDamageAbsolute);
    save::apply(save::parse(bytes), w);
    EXPECT_EQ(w.health().value(), hp);
    auto old = save::parse(bytes);
    old.health.reset();
    save::apply(save::parse(save::serialize(old)), w);
    EXPECT_EQ(w.health().value(), w.health().max());
    EXPECT_THROW(save::parse(withHeader(2, R"({"unit":"a","player":{"state":"idle","pos":[0,0,0],"yaw":0},"health":-5})")),
                 save::SaveError);
}

// Weapons (secondary, clips, reserves) and the sonar reveal points survive save -> load; saves without combat state
// load the chapter's loadout (every secondary full, the chapter's equipped); PDA EQUIP keeps the rounds.
TEST(Save, CombatAndRevealRoundTrip) {
    game::World w(syntheticUnit, "a", syntheticAnims(), game::Spawn{{1500, 0, 0}, 0});
    w.chapterLoadout(4);
    const auto rifle = size_t(game::Weapon::AssaultRifle), tranq = size_t(game::Weapon::Tranquilizer);
    EXPECT_EQ(w.combat().secondary, game::Weapon::Tranquilizer);
    EXPECT_EQ(w.combat().reserve[rifle], w.maxReserve(game::Weapon::AssaultRifle));
    w.giveWeapon(game::Weapon::AssaultRifle, 17); // 17 spare, full clip
    w.equipWeapon(game::Weapon::Tranquilizer);
    EXPECT_EQ(w.combat().secondary, game::Weapon::Tranquilizer);
    EXPECT_EQ(w.combat().reserve[rifle], 17); // equip does not refill
    EXPECT_EQ(w.combat().reserve[tranq], w.maxReserve(game::Weapon::Tranquilizer));
    for (int i = 0; i < 70; ++i) w.tick(forward()); // into b: a reveal point in each unit
    ASSERT_FALSE(w.mapReveal["a"].empty());
    ASSERT_FALSE(w.mapReveal["b"].empty());
    const auto reveal = w.mapReveal;
    const auto bytes = save::serialize(save::capture(w));
    w.chapterLoadout(6), w.mapReveal.clear();
    save::apply(save::parse(bytes), w);
    EXPECT_EQ(w.combat().secondary, game::Weapon::Tranquilizer);
    EXPECT_EQ(w.combat().reserve[rifle], 17);
    EXPECT_EQ(w.combat().clip[rifle][0], 30);
    EXPECT_EQ(w.mapReveal.size(), reveal.size());
    EXPECT_EQ(w.mapReveal.at("b").size(), reveal.at("b").size());
    auto old = save::parse(bytes);
    old.combat = nullptr, old.chapter = 6;
    save::apply(save::parse(save::serialize(old)), w);
    EXPECT_EQ(w.combat().secondary, game::Weapon::AssaultRifle);
    EXPECT_EQ(w.combat().reserve[rifle], w.maxReserve(game::Weapon::AssaultRifle));
}

// ---- real data (OU_GAME_DIR) -------------------------------------------------------------------
namespace {
const char* gameDir() { return std::getenv("OU_GAME_DIR"); }
} // namespace

TEST(StreamReal, KrakenRoomSharesDecodedObjectsUntilUnload) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    std::weak_ptr<const cdc::Drm> gate;
    {
        game::UnitData room;
        const auto scene = formats::loadLevelScene(bf, "pc-w\\l1_kraken_entrance.drm", &room.objectResources);
        ASSERT_FALSE(scene.meshes.empty());
        for (const auto* name : {"ms_ani_entrance_gate", "ms_pt_weight_c", "ms_rb_grapple_snake_head", "fx_water_spout_med_krak_entrance_ist"}) {
            const auto resource = bf.objectDrm(name);
            ASSERT_TRUE(resource) << name;
            EXPECT_NE(std::ranges::find(room.objectResources, resource), room.objectResources.end()) << name;
        }
        gate = bf.objectDrm("ms_ani_entrance_gate");
        EXPECT_FALSE(gate.expired());
    }
    EXPECT_TRUE(gate.expired());
}

TEST(StreamReal, KrakenJointsFollowTheRoomBackThroughAnotherPortal) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    const auto anims = game::loadLaraAnims(bf);
    game::World w(load, "l1_kraken_room", anims);
    w.script().setBigfile(&bf);
    w.tick({});
    ASSERT_TRUE(w.script().find(36));
    const auto first = w.script().find(36)->pos;
    w.enterUnit("l1_baldrs_tomb", std::nullopt, 72);
    w.tick({});
    ASSERT_FALSE(w.script().find(36));
    w.enterUnit("l1_baldrs_hall", std::nullopt, 6); // the Kraken room returns in the hall's frame
    w.tick({});
    ASSERT_TRUE(w.script().find(36));
    ASSERT_NE(w.script().find(36)->pos, first);
    ASSERT_TRUE(w.uberJoint(36, 0));
    ASSERT_TRUE(w.uberJoint(326, 0));
    const auto slot = save::serialize(save::capture(w));
    w.tick({});
    const auto continued = w.stateParts(true);
    save::apply(save::parse(slot), w);
    ASSERT_TRUE(w.physics().lastRestoreApplied());
    w.tick({});
    EXPECT_EQ(w.stateParts(true), continued);
}

// l4_pool script 13982 puts the head's marker anchor in a member before attaching the relic.
TEST(StreamReal, PoolRelicFollowsTheDrawnHeadMarkerAfterLoad) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l4_pool", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    w.chapter = 4;
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 15; ++i) w.tick({});
    const auto relic = game::chapterRewards(4).relic;
    const auto checkEye = [&] {
        const auto* eye = w.script().find(relic);
        ASSERT_TRUE(eye && eye->script);
        EXPECT_EQ(w.script().anchor(relic), std::make_pair(5606, 10));
        EXPECT_EQ(eye->script->fields.at(80), 5606u); // retain the host UID in the original single-word slot
        const auto pose = w.script().pose(*eye);
        ASSERT_TRUE(pose && !pose->empty());
        const auto position = w.objectOrigin(relic);
        ASSERT_TRUE(position);
        const glm::mat4 rotation = glm::rotate(glm::mat4(1), eye->rot.x, {1, 0, 0}) *
                                   glm::rotate(glm::mat4(1), eye->rot.y, {0, 1, 0}) *
                                   glm::rotate(glm::mat4(1), eye->rot.z, {0, 0, 1});
        EXPECT_NEAR(glm::distance(*position, eye->pos + vec3(rotation * pose->front()[3])), 0, 0.01f);
        EXPECT_GT(glm::distance(*position, eye->pos), game::kPickupRadius);
    };
    checkEye();
    const auto before = w.objectOrigin(relic);
    save::apply(save::parse(save::serialize(save::capture(w))), w);
    w.tick({});
    checkEye();
    EXPECT_EQ(w.objectOrigin(relic), before);
}

TEST(StreamReal, PoolPortalPairs) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto pool = game::loadUnitData(bf, "l4_pool"), rag = game::loadUnitData(bf, "l4_ragnarok_room");
    ASSERT_EQ(pool.portals.size(), 1u);
    EXPECT_EQ(pool.portals[0].toUnit, "l4_ragnarok_room");
    ASSERT_EQ(rag.portals.size(), 2u);
    EXPECT_EQ(rag.portals[1].toUnit, "l4_pool");
    EXPECT_EQ(rag.portals[1].toSignal, pool.portals[0].signal);
    EXPECT_EQ(pool.portals[0].toSignal, rag.portals[1].signal);
    EXPECT_EQ(pool.checkpoints.size(), 12u);
    ASSERT_TRUE(pool.spawn);
    EXPECT_TRUE(pool.spawn->fromIntro);
    // Portal pair (Level+0x80 applied): pool's doorway floor is where its player intro stands.
    EXPECT_NEAR(pool.portals[0].min[2], pool.spawn->pos.z, 1);
    EXPECT_NEAR(pool.portals[0].max[1], -pool.portals[0].min[1], 1);
}

// l2_cliffhall_b <-> l2_hubhall: cliffhall_b's portal to hubhall (toSignal 74) is a stale copy of l2_junglehub's,
// floating at junglehub's far doorway, and hubhall's to cliffhall_b (toSignal 75) is cliffhall_b's doorway into
// junglehub: each names a signal whose portal leads to junglehub. tru.exe 0x5D13E0 STREAM_HookUnitPortalsBySignal pairs by signal alone, which puts
// hubhall where the chain cliffhall_b -> junglehub -> hubhall puts it (within the authored 3 units), both ways round.
TEST(StreamReal, CliffhallBHubhallPair) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto loader = [&](const std::string& n) { return game::loadUnitData(bf, n); };
    const auto doorway = [](const game::LoadedUnit& u, const char* to) {
        for (const auto& p : u.data.portals)
            if (p.toUnit == to) return vec3(p.min[0], p.min[1], p.min[2]) + u.offset;
        ADD_FAILURE() << u.data.name << " has no portal to " << to;
        return vec3(0);
    };
    for (const char* start : {"l2_cliffhall_b", "l2_hubhall"}) {
        game::World w(loader, start, game::loadLaraAnims(bf));
        const game::LoadedUnit *b = nullptr, *hub = nullptr, *jungle = nullptr;
        for (const auto& u : w.units()) {
            if (u.data.name == "l2_cliffhall_b") b = &u;
            if (u.data.name == "l2_hubhall") hub = &u;
            if (u.data.name == "l2_junglehub") jungle = &u;
        }
        ASSERT_TRUE(b && hub && jungle) << start;
        EXPECT_TRUE(w.warnings.empty()) << start << ": " << w.warnings.front();
        EXPECT_LT(glm::distance(doorway(*b, "l2_junglehub"), doorway(*jungle, "l2_cliffhall_b")), 5.0f) << start;
        EXPECT_LT(glm::distance(doorway(*jungle, "l2_hubhall"), doorway(*hub, "l2_junglehub")), 5.0f) << start;
    }
}

// The light tru.exe lights the l3_main_bedroom start with at (3547, 6975, -1751) (its frame; ours = tru.exe + (-9623,
// -331, 2978)) is not an object's: it is l3_chamberrockhall's light 2, a portal neighbour's, with its spot light 5 (Wine,
// openunderworld-work/tlp/bedroom_dump3.txt: SceneLights of that unit's cell 2). The world places both where tru.exe
// has them; ou-game merges every loaded unit's lights. [U] tru.exe also has bedroom lights 8, 13, 14, 15, 17 off there
// (SceneLight +0x64; 0x5CEC60 STREAM_PreStreamIn creates every light disabled, what enables the others is not found); ours has them on.
TEST(StreamReal, BedroomNeighbourLights) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom", game::loadLaraAnims(bf));
    const game::LoadedUnit* hall = nullptr;
    for (const auto& u : w.units())
        if (u.data.name == "l3_chamberrockhall") hall = &u;
    ASSERT_TRUE(hall);
    const auto lights = formats::parseUnit(*hall->data.drm).environment.lights;
    ASSERT_GT(lights.size(), 5u);
    const vec3 point = vec3(lights[2].position[0], lights[2].position[1], lights[2].position[2]) + hall->offset;
    const vec3 spot = vec3(lights[5].position[0], lights[5].position[1], lights[5].position[2]) + hall->offset;
    EXPECT_LT(glm::distance(point, vec3(-6076, 6644, 1227)), 3.0f);
    EXPECT_NEAR(lights[2].radius, 2397, 1);
    EXPECT_LT(glm::distance(spot, vec3(-6253, 6580, 1374)), 3.0f);
    EXPECT_EQ(lights[5].type, 1);
    EXPECT_TRUE(w.lightEnabled("l3_chamberrockhall", 2));
    EXPECT_TRUE(w.lightEnabled("l3_chamberrockhall", 5));
}

// Script and placement fixture. Exercise the two authored falls and the hammer callback without claiming
// a traversal of the serpent puzzle. The high-water spawn sweep has no preceding drains or hammer support.
TEST(StreamReal, PoolCheckpointsFollowSerpentsAndHammer) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l4_pool", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    w.chapter = 4;
    w.onCinematic = [](const std::string&, bool) {};
    auto step = [&](int n) { for (int k = 0; k < n; ++k) w.tick({}); };
    auto live = [&] { return save::parse(save::serialize(save::capture(w))); };
    auto depth = [&] {
        uint32_t bits = 0;
        EXPECT_TRUE(w.waterNative(5608, "watervolumebase", 4, {}, bits));
        return std::bit_cast<float>(bits);
    };
    step(15);
    const auto cps = w.currentUnit().data.checkpoints;
    ASSERT_EQ(cps.size(), 12u);
    const auto wet = live();
    ASSERT_NEAR(depth(), 2022.5f, 1);
    ASSERT_TRUE(w.script().find(5506));
    ASSERT_TRUE(w.script().find(5507));
    EXPECT_TRUE(w.script().find(5506)->interactionDisabled);
    EXPECT_TRUE(w.script().find(5507)->interactionDisabled);

    auto checkSurface = [&] {
        const auto position = w.objectOrigin(5607);
        ASSERT_TRUE(position);
        const auto& col = w.collision();
        const auto volume = std::ranges::find_if(col.markup, [](const auto& m) { return m.type == 10 && m.id == 5608; });
        ASSERT_NE(volume, col.markup.end());
        const float z = volume->points[1].z;
        EXPECT_NEAR(position->z, z, 0.001f);
        // Beneath the west lip, the top of the linked body is 108.64 below its origin.
        const auto hit = col.groundProbe({-4895, 623, z}, 150, collision::kLaraMask);
        ASSERT_TRUE(hit);
        ASSERT_GE(hit->dynamic, 0);
        EXPECT_EQ(col.dynamics[hit->dynamic].id, 5607);
        EXPECT_NEAR(hit->point.z, z - 108.64f, 0.02f);
    };
    // 5612 and 5613 each call watervolumebase 1 on 5608. The direction and rate come from their scripts.
    float secondDrainStart = 0, secondDrainAfter150 = 0;
    auto change = [&](int serpent, int16_t vt, float goal) {
        SCOPED_TRACE(serpent);
        const float initial = depth();
        const bool firstDrain = serpent == 5612 && vt == 56;
        const bool secondDrain = serpent == 5613 && vt == 56;
        if (firstDrain) {
            ASSERT_TRUE(w.script().unintroduced(5505));
        }
        w.script().call(serpent, vt);
        for (int i = 0; i < 120; ++i) {
            const bool waiting = firstDrain && w.script().unintroduced(5505);
            w.tick({});
            if (secondDrain && i == 0) {
                EXPECT_EQ(w.checkpoint(), (game::CheckpointRef{"l4_pool", 5503}));
                secondDrainStart = depth();
            }
            if (waiting && w.script().born(5505)) {
                // 5612 state 1 waits a second, then Birth, Get and Activate run without another yield.
                EXPECT_TRUE(std::ranges::any_of(w.script().events(), [](const script::Event& e) {
                    return e.kind == script::EventKind::Checkpoint && e.source == 5505 && e.target == 5505;
                }));
                EXPECT_EQ(w.checkpoint(), (game::CheckpointRef{"l4_pool", 5505}));
                EXPECT_EQ(w.checkpointSave().at("ticks"), w.ticks());
            }
        }
        if (firstDrain) EXPECT_TRUE(w.script().born(5505));
        const float intermediate = depth();
        EXPECT_GT(intermediate, std::min(initial, goal));
        EXPECT_LT(intermediate, std::max(initial, goal));
        checkSurface();
        const auto moving = live();
        step(15);
        const float continued = depth();
        save::apply(moving, w);
        EXPECT_TRUE(w.physics().lastRestoreApplied());
        EXPECT_EQ(depth(), intermediate);
        step(15);
        EXPECT_EQ(depth(), continued);
        checkSurface();
        if (secondDrain) {
            step(16); // tick 151: 150 ticks after the script activated 5503
            secondDrainAfter150 = depth();
            EXPECT_LT(secondDrainAfter150, secondDrainStart);
        }
        // The second refill covers 1,072 depth units at speed 1. After the first stage has
        // fully stopped this takes about 2,260 ticks. Bound the wait by the observed single-stage rate.
        const float perTick = std::abs(intermediate - initial) / 120;
        ASSERT_GT(perTick, 0);
        const int budget = int(std::ceil(std::abs(goal - continued) / perTick)) + 10;
        for (int i = 0; i < budget && std::abs(depth() - goal) >= 1; ++i) step(1);
        step(8);
        EXPECT_NEAR(depth(), goal, 1);
        EXPECT_FALSE(w.health().dead());
    };
    change(5612, 56, 950);
    // The descent from lip 1230 to grip 1228 must no longer hit the full pool's surface.
    EXPECT_FALSE(w.collision().groundProbe({-4895, 623, 2700}, 500, collision::kLaraMask));
    EXPECT_TRUE(w.script().find(5507)->interactionDisabled);
    // Plane 5512 introduces 5503. The second serpent can only activate it after the crossing.
    ASSERT_TRUE(w.script().unintroduced(5503));
    w.script().call(5512, 54);
    step(1);
    ASSERT_TRUE(w.script().born(5503));
    change(5613, 56, 400);
    EXPECT_EQ(w.checkpoint(), (game::CheckpointRef{"l4_pool", 5503}));
    EXPECT_FALSE(w.script().find(5507)->interactionDisabled);
    w.script().call(5606, 55); // hides the falls and removes lethal plane 5628
    step(12);
    const float low = depth();
    const auto dry = live();
    // 5620 event 2 opens the hammer and enables 5506, event 1 closes it again. Check the saved
    // availability flags separately from the physical support, which needs a real grapple operation.
    w.script().uberEvent(5620, 2);
    step(1);
    EXPECT_FALSE(w.script().find(5506)->interactionDisabled);
    const auto open = live();
    w.script().uberEvent(5620, 1);
    step(1);
    EXPECT_TRUE(w.script().find(5506)->interactionDisabled);
    save::apply(open, w);
    step(1);
    EXPECT_FALSE(w.script().find(5506)->interactionDisabled);
    int survived = 0;
    for (const auto& c : cps) {
        if (c.id == 5497 || c.id == 5502 || c.id == 5505 || c.id == 5508) continue;
        SCOPED_TRACE(c.id);
        save::apply(dry, w);
        EXPECT_TRUE(w.physics().lastRestoreApplied());
        const auto previous = w.checkpoint();
        game::PlayerState at;
        at.pos = c.pos, at.yaw = c.yaw;
        w.restore(at, c.yaw, 0);
        w.script().playerJumped(); // placement did not cross the intervening planes
        step(1);
        if (c.id == 5506) {
            EXPECT_TRUE(w.script().find(5506)->interactionDisabled);
            EXPECT_EQ(w.checkpoint(), previous) << "no save on the missing hammer";
            continue;
        }
        // 5504 is an unused dormant marker. Test the drained floor there with a live save, not a
        // checkpoint activation that would also overwrite the earned belt checkpoint on reload.
        if (c.id == 5504) {
            ASSERT_TRUE(w.script().unintroduced(c.id));
            EXPECT_EQ(w.checkpoint(), previous);
        } else {
            ASSERT_EQ(w.checkpoint(), (game::CheckpointRef{"l4_pool", c.id}));
        }
        const auto manual = c.id == 5504 ? live() : save::parse(save::serialize(save::captureCheckpoint(w)));
        save::apply(wet, w);
        EXPECT_GT(depth(), 2000);
        save::apply(manual, w);
        // Standing on the already active 5503 does not replace its mid-drain snapshot.
        EXPECT_EQ(depth(), c.id == 5503 ? secondDrainStart : low);
        step(150);
        EXPECT_EQ(depth(), c.id == 5503 ? secondDrainAfter150 : low);
        EXPECT_FALSE(w.health().dead());
        EXPECT_EQ(w.respawns(), 0u);
        ++survived;
    }
    EXPECT_EQ(survived, 7);
    save::apply(dry, w);
    step(1);
    change(5613, 55, 950);
    EXPECT_TRUE(w.script().find(5507)->interactionDisabled);
    change(5612, 55, 2022);
    EXPECT_TRUE(w.script().find(5499)->interactionDisabled);
}

// Pulling the Bhogavati switch starts 2070. Each flash must finish before the next begins.
TEST(StreamReal, BhogavatiGrappleFlashWaitsAndRepeatsAfterLoad) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l2_puzzleroom", game::loadLaraAnims(bf));
    auto& r = w.script();
    r.setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    for (int i = 0; i < 15; ++i) w.tick({});
    constexpr int uid = 2070;
    ASSERT_TRUE(r.find(uid) && r.find(uid)->graph);
    r.call(uid, 54);
    w.tick({});
    const auto time = [&] { return r.find(uid)->graph->t; };
    const auto& g = *r.find(uid)->graph;
    ASSERT_GE(g.clip, 0);
    const auto duration = g.set->clips.at(g.clip).durationSeconds();
    ASSERT_GT(duration, 0.0);
    while (time() + 1.0 / 60 < duration / 2) {
        const auto t = time();
        w.tick({});
        ASSERT_GT(time(), t);
    }
    const auto saved = save::parse(save::serialize(save::capture(w)));
    auto untilFlash = [&] {
        for (int i = 1; i <= int(duration * 60) + 2; ++i) {
            const auto t = time();
            w.tick({});
            if (time() < t) {
                EXPECT_GE(t + 1.0 / 60 + 1e-5, duration);
                return i;
            }
        }
        return 0;
    };
    const int remaining = untilFlash();
    ASSERT_GT(remaining, 0);
    save::apply(saved, w);
    EXPECT_EQ(untilFlash(), remaining);
    r.call(uid, 55);
    for (int i = 0; i < int(duration * 60) + 3; ++i) w.tick({});
    EXPECT_GE(time(), duration);
    EXPECT_EQ(r.failures().count({uid, "native animated fn 3"}), 0u);
}

// The descending liquid effect in l4_pool. State 1 plays 7, waits two seconds, then plays 0
// as a blocking sequence before it clears its +40 busy flag. vt55 interrupts with clip 5.
TEST(StreamReal, PoolFallAnimationSurvivesCheckpoint) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l4_pool", game::loadLaraAnims(bf));
    auto& r = w.script();
    r.setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    w.chapter = 4;
    w.onCinematic = [](const std::string&, bool) {};
    auto tick = [&] { w.tick({}); };
    for (int i = 0; i < 15; ++i) tick();
    constexpr int uid = 5593;
    ASSERT_TRUE(r.find(uid) && r.find(uid)->graph && r.find(uid)->script);
    auto clip = [&] { return r.find(uid)->graph->clip; };
    auto time = [&] { return r.find(uid)->graph->t; };
    auto busy = [&] { return r.find(uid)->script->fields.at(40) != 0; };
    r.call(uid, 54);
    tick();
    ASSERT_TRUE(busy());
    ASSERT_EQ(clip(), 7);
    for (int i = 0; i < 160 && clip() != 0; ++i) tick();
    ASSERT_EQ(clip(), 0);
    ASSERT_TRUE(busy());
    const auto& cps = w.currentUnit().data.checkpoints;
    const auto cp = std::ranges::find(cps, 5502, &game::Checkpoint::id);
    ASSERT_NE(cp, cps.end());
    game::PlayerState at;
    at.pos = cp->pos, at.yaw = cp->yaw;
    w.restore(at, cp->yaw, 0);
    r.playerJumped();
    tick();
    ASSERT_EQ(w.checkpoint(), (game::CheckpointRef{"l4_pool", 5502}));
    const auto progress = time();
    const auto saved = save::parse(save::serialize(save::captureCheckpoint(w)));
    tick();
    const auto next = time();
    EXPECT_GT(next, progress);
    save::apply(saved, w);
    EXPECT_TRUE(w.physics().lastRestoreApplied());
    tick();
    EXPECT_EQ(time(), next);
    for (int i = 0; i < 600 && busy(); ++i) tick();
    EXPECT_FALSE(busy());
    EXPECT_GE(time(), r.find(uid)->graph->set->clips.at(0).durationSeconds());
    w.respawn();
    EXPECT_TRUE(w.physics().lastRestoreApplied());
    tick();
    EXPECT_EQ(time(), next);
    r.call(uid, 55);
    tick();
    ASSERT_EQ(clip(), 5);
    tick();
    EXPECT_EQ(clip(), 5);
    EXPECT_FALSE(busy());
    EXPECT_EQ(r.failures().count({uid, "native animated fn 0"}), 0u);
}

// Plane 2571 in l2_hubhall drives a terrain group and its lighting together (GameReal.TerrainGroupNativeUpdatesMergedCollision).
TEST(StreamReal, TerrainAndLightsFollowTheSavedScript) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto loader = [&](const std::string& n) { return game::loadUnitData(bf, n); };
    game::World w(loader, "l2_hubhall", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    const auto legacy = save::parse(save::serialize(save::capture(w))); // before the unit's constructor, no switch keys
    w.tick({});
    // Script type 9524's constructor selects vt 56 by default. Exercise the other side first (vt 57).
    w.script().call(2571, 57);
    w.tick({});
    ASSERT_TRUE(w.lightEnabled("l2_hubhall", 4));
    ASSERT_FALSE(w.lightEnabled("l2_hubhall", 3));
    ASSERT_EQ(w.collision().terrainGroupEnabled(5), true);
    ASSERT_EQ(w.collision().terrainGroupEnabled(1), false);
    const auto before = save::parse(save::serialize(save::capture(w)));
    const auto* plane = w.script().find(2571);
    ASSERT_TRUE(plane);
    const glm::mat4 rot = glm::rotate(glm::mat4(1), plane->rot.x, {1, 0, 0}) *
                          glm::rotate(glm::mat4(1), plane->rot.y, {0, 1, 0}) *
                          glm::rotate(glm::mat4(1), plane->rot.z, {0, 0, 1});
    const vec3 step = vec3(rot[1]) * 1000.0f, p = plane->pos;
    w.script().tick({p - step, false});
    w.script().tick({p + step, false});
    const auto changed = [](const game::World& x) {
        EXPECT_EQ(x.currentUnit().data.col.terrainGroupEnabled(5), false);
        EXPECT_EQ(x.collision().terrainGroupEnabled(5), false);
        EXPECT_EQ(x.collision().terrainGroupEnabled(1), true);
        EXPECT_FALSE(x.lightEnabled("l2_hubhall", 4));
        EXPECT_TRUE(x.lightEnabled("l2_hubhall", 3));
    };
    changed(w);
    const auto after = save::parse(save::serialize(save::capture(w)));
    game::World fresh(loader, "l2_hubhall", game::loadLaraAnims(bf));
    fresh.script().setBigfile(&bf);
    save::apply(after, fresh);
    EXPECT_TRUE(fresh.physics().lastRestoreApplied());
    changed(fresh);
    fresh.enterUnit("l3_main_bedroom", std::nullopt);
    fresh.enterUnit("l2_hubhall", std::nullopt);
    changed(fresh);
    fresh.script().restore(nlohmann::json::object());
    fresh.resetObjects();
    EXPECT_TRUE(fresh.lightEnabled("l2_hubhall", 4));
    EXPECT_EQ(fresh.currentUnit().data.col.terrainGroupEnabled(5), true);
    EXPECT_EQ(fresh.collision().terrainGroupEnabled(5), true);
    save::apply(before, w);
    EXPECT_TRUE(w.lightEnabled("l2_hubhall", 4));
    EXPECT_FALSE(w.lightEnabled("l2_hubhall", 3));
    EXPECT_EQ(w.collision().terrainGroupEnabled(5), true);
    EXPECT_EQ(w.collision().terrainGroupEnabled(1), false);
    save::apply(legacy, w);
    EXPECT_TRUE(w.physics().lastRestoreApplied());
    EXPECT_TRUE(w.lightEnabled("l2_hubhall", 4));
    EXPECT_TRUE(w.lightEnabled("l2_hubhall", 3));
    EXPECT_EQ(w.collision().terrainGroupEnabled(5), true);
    EXPECT_EQ(w.collision().terrainGroupEnabled(1), true);
}

// These are isolated save fixtures. The supplied poses start inside authored engagement records and
// deliberately omit traversal. Every pickup, alignment, insertion and removal uses the normal Interact path.
namespace {
void placeForInteraction(game::World& w, vec3 pos, float yaw) {
    game::PlayerState p;
    p.pos = pos, p.yaw = yaw;
    w.restore(p, yaw, -0.25f);
    w.script().playerJumped();
    for (int i = 0; i < 20; ++i) w.tick({});
}
void pressInteract(game::World& w) {
    game::Actions action;
    action.interact = true;
    w.tick(action);
}
auto savedLive(const game::World& w) { return save::parse(save::serialize(save::capture(w))); }
} // namespace

TEST(StreamReal, PotionResumesBeforeAndAfterHandContact) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto load = [&](const std::string& n) { return game::loadUnitData(bf, n); };
    const auto unit = load("l1_kraken_entrance");
    const auto item = std::ranges::find(unit.pickups, 680, &game::Pickup::id);
    ASSERT_NE(item, unit.pickups.end());
    const auto anims = game::loadLaraAnims(bf);
    const game::Spawn spot{item->pos + vec3(168.6f, 221.1f, 1), -1.5708f};
    game::World w(load, unit.name, anims, spot);
    w.script().setBigfile(&bf);
    for (int i = 0; i < 10; ++i) w.tick({});
    const size_t packs = size_t(game::PickupKind::HealthPack);
    const int before = w.found[packs];
    pressInteract(w);
    for (int i = 0; i < 180 && w.player().state().clip != "hosted:2409"; ++i) w.tick({});
    ASSERT_EQ(w.player().state().clip, "hosted:2409");
    for (int i = 0; i < 31; ++i) w.tick({});
    for (const bool after : {false, true}) {
        ASSERT_EQ(w.collected.contains(680), after);
        game::World loaded(load, unit.name, anims, spot);
        loaded.script().setBigfile(&bf);
        save::apply(savedLive(w), loaded);
        ASSERT_EQ(loaded.player().state().clip, w.player().state().clip);
        EXPECT_NEAR(loaded.player().state().clipTime, w.player().state().clipTime, 1e-6);
        EXPECT_EQ(loaded.found[packs], before + int(after));
        loaded.tick({});
        EXPECT_TRUE(loaded.collected.contains(680));
        for (int i = 0; i < 100; ++i) loaded.tick({});
        pressInteract(loaded);
        EXPECT_EQ(loaded.found[packs], before + 1);
        EXPECT_NE(loaded.prompt().uid, 680);
        w.tick({});
    }
}

// The two gems in the side rooms have actual holders (2397, 2396). Later uncollected copies in the statue
// area must never replace them. A load on either side of hosted_pickup's event 0x4E must resume its stow.
TEST(StreamReal, NorsehubGemPickupAndCheckpoint) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto load = [&](const std::string& n) { return game::loadUnitData(bf, n); };
    const auto anims = game::loadLaraAnims(bf);
    struct Gem { int uid, holder, switchId, linked; vec3 feet; float yaw; };
    for (const auto& gem : {Gem{2388, 2397, 2385, 2400, {-27500, 27574, 981}, 3.141593f},
                            Gem{2398, 2396, 2384, 2401, {-13429, 27535, 981}, 0}}) {
        SCOPED_TRACE(gem.uid);
        game::World w(load, "l2_norsehub", anims, game::Spawn{gem.feet, gem.yaw});
        w.script().setBigfile(&bf);
        w.onCinematic = [](const std::string&, bool) {};
        for (int i = 0; i < 50; ++i) w.tick({});
        ASSERT_EQ(w.insertedIn(gem.uid), gem.holder);
        ASSERT_TRUE(w.stowedPortables().empty());
        ASSERT_EQ(w.script().memberBits(gem.uid, 24), 0u);
        const auto before = savedLive(w);
        pressInteract(w);
        for (int i = 0; i < 20; ++i) w.tick({});
        ASSERT_TRUE(w.player().state().clip.starts_with("hosted:")) << w.player().state().clip;
        ASSERT_EQ(w.insertedIn(gem.uid), gem.holder);
        const auto reaching = savedLive(w);
        for (int i = 0; i < 40; ++i) w.tick({});
        ASSERT_EQ(w.heldPortable(), gem.uid);
        ASSERT_EQ(w.insertedIn(gem.uid), 0);
        ASSERT_EQ(w.script().memberBits(gem.uid, 24), 1u);
        const auto taken = savedLive(w);
        game::World restored(load, "l2_norsehub", anims, game::Spawn{gem.feet, gem.yaw});
        restored.script().setBigfile(&bf);
        restored.onCinematic = w.onCinematic;
        int signals = 0;
        restored.script().onCall = [&](int32_t from, int32_t to, int16_t vt) {
            if (from == gem.switchId && to == gem.linked && vt == 55) ++signals;
        };
        const auto check = [&] {
            EXPECT_EQ(restored.stowedPortables(), std::vector<int32_t>{gem.uid});
            EXPECT_EQ(restored.heldPortable(), 0);
            EXPECT_EQ(restored.insertedIn(gem.uid), 0);
            EXPECT_EQ(restored.script().memberBits(gem.uid, 24), 1u);
            EXPECT_EQ(signals, 1);
        };
        for (const auto* slot : {&reaching, &taken}) {
            signals = 0;
            save::apply(*slot, restored);
            EXPECT_EQ(restored.player().state().clip, slot->player.clip);
            EXPECT_EQ(restored.player().state().clipTime, slot->player.clipTime);
            ASSERT_NE(restored.anims().find(slot->player.clip), nullptr);
            for (int i = 0; i < 320; ++i) restored.tick({});
            check();
        }
        // Touch the authored checkpoint in this fixture. Its inventory must outlive both death and a manual load.
        const auto& checkpoints = restored.currentUnit().data.checkpoints;
        const auto cp = std::ranges::find_if(checkpoints, [](const auto& c) { return c.id == 2082; });
        ASSERT_NE(cp, checkpoints.end());
        placeForInteraction(restored, cp->pos, cp->yaw);
        ASSERT_EQ(restored.checkpoint(), (game::CheckpointRef{"l2_norsehub", 2082}));
        const auto manual = save::parse(save::serialize(save::captureCheckpoint(restored)));
        restored.respawn();
        for (int i = 0; i < 8; ++i) restored.tick({});
        check();
        save::apply(before, restored);
        restored.tick({});
        EXPECT_EQ(restored.insertedIn(gem.uid), gem.holder);
        EXPECT_TRUE(restored.stowedPortables().empty());
        EXPECT_EQ(restored.script().memberBits(gem.uid, 24), 0u);
        save::apply(manual, restored);
        for (int i = 0; i < 12; ++i) restored.tick({});
        check();
    }
}

TEST(StreamReal, InsertedPoleAttachmentSurvivesSaveAndClimb) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto load = [&](const std::string& n) { return game::loadUnitData(bf, n); };
    const auto anims = game::loadLaraAnims(bf);
    struct Case { const char* unit; int pole, hole; game::Spawn spot; };
    for (const auto& c : {
             Case{"l2_puzzleroom", 2967, 2969, {{-18625.463f, 40570.852f, 5537.301f}, -2.3561945f}},
             Case{"l3_chapel", 4823, 4824, {{-7210, 6100, -5057}, 0}},
         }) {
        SCOPED_TRACE(c.unit);
        game::World w(load, c.unit, anims, c.spot);
        w.script().setBigfile(&bf);
        w.onCinematic = [](const std::string&, bool) {};
        for (int i = 0; i < 50; ++i) w.tick({});
        ASSERT_EQ(w.insertedIn(c.pole), c.hole);
        const std::string owner = "@" + std::to_string(c.pole);
        const int grip = w.markupIndex(owner, 0);
        ASSERT_GE(grip, 0);
        const auto& axis = w.collision().markup.at(size_t(grip));
        ASSERT_EQ(axis.type, 6);
        ASSERT_EQ(axis.points.size(), 2u);
        EXPECT_FALSE(w.markupOwner(-1));
        // Start on an actual mounted bar. The player drives the climb and the save carries
        // its pole identity across a fresh load, even if the merged markup array changes.
        game::PlayerState h;
        h.state = game::State::PoleHang;
        h.ledge = grip;
        h.ledgeT = glm::distance(axis.points[0], axis.points[1]) * 0.5f;
        h.ledgeSide = -1;
        h.clip = "HPole_idleHangPerp";
        w.restore(h, 0, -0.25f);
        for (int i = 0; i < 10; ++i) w.tick({});
        ASSERT_EQ(w.player().state().state, game::State::PoleHang);
        const auto verify = [&](int ticks) {
            const auto slot = savedLive(w);
            ASSERT_EQ(slot.ledgeUnit, owner);
            ASSERT_EQ(slot.ledgeIndex, 0);
            game::World loaded(load, c.unit, anims, c.spot);
            loaded.script().setBigfile(&bf);
            loaded.onCinematic = w.onCinematic;
            save::apply(slot, loaded);
            for (int i = 0; i <= ticks; ++i) {
                const auto& a = w.player().state();
                const auto& b = loaded.player().state();
                ASSERT_EQ(loaded.insertedIn(c.pole), c.hole) << i;
                ASSERT_GE(b.ledge, 0) << i;
                ASSERT_EQ(loaded.markupIndex(owner, 0), b.ledge) << i;
                ASSERT_EQ(b.state, a.state) << i;
                ASSERT_EQ(b.clip, a.clip) << i;
                ASSERT_EQ(b.clipTime, a.clipTime) << i;
                ASSERT_EQ(b.ledgeT, a.ledgeT) << i;
                ASSERT_LT(glm::distance(b.pos, a.pos), 0.01f) << i;
                if (i < ticks) w.tick({}), loaded.tick({});
            }
        };
        verify(12);
        game::Actions jump;
        jump.jump = true;
        w.tick(jump);
        for (int i = 0; i < 20; ++i) w.tick({});
        ASSERT_EQ(w.player().state().clip, "hpole_to_perch");
        verify(145);
        EXPECT_EQ(w.player().state().state, game::State::Perch);
        EXPECT_EQ(w.player().state().clip, "hpole_perch_ready");
    }
}

// Shiva's pan controls markup 475. Pole 2967 comes out of hole 2969 on the hosted remove event (0x50).
TEST(StreamReal, PoleRemovalAndMarkupSurviveLiveSave) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto load = [&](const std::string& n) { return game::loadUnitData(bf, n); };
    const auto anims = game::loadLaraAnims(bf);
    const game::Spawn spot{{-18625.463f, 40570.852f, 5537.301f}, -2.3561945f};
    game::World w(load, "l2_puzzleroom", anims, spot);
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 50; ++i) w.tick({});
    const auto markup = [](const game::World& x, bool enabled) {
        const auto& u = x.currentUnit();
        const auto it = std::ranges::find_if(u.data.col.markup, [](const auto& m) { return m.id == 475; });
        ASSERT_NE(it, u.data.col.markup.end());
        const auto index = u.markupBase + size_t(it - u.data.col.markup.begin());
        EXPECT_EQ(x.markupEnabled(u.data.name, 475), enabled);
        EXPECT_EQ(x.collision().markup.at(index).type, enabled ? it->type : game::World::kMarkupDisabled);
    };
    markup(w, false);
    const auto before = savedLive(w);
    w.script().call(2063, 55);
    w.tick({});
    markup(w, true);
    ASSERT_EQ(w.insertedIn(2967), 2969);
    const auto* pole = w.script().find(2967);
    ASSERT_TRUE(pole);
    const auto* def = w.portableDef(pole->name);
    ASSERT_TRUE(def && def->clip("hosted_remove"));
    const int frame = def->frame("hosted_remove", 0x50).value_or(-1);
    ASSERT_EQ(frame, 18);
    pressInteract(w);
    for (int i = 0; i < 12; ++i) w.tick({});
    ASSERT_EQ(w.player().state().clip, *def->clip("hosted_remove"));
    ASSERT_EQ(w.insertedIn(2967), 2969);
    const auto save = savedLive(w);
    game::World loaded(load, "l2_puzzleroom", anims, spot);
    loaded.script().setBigfile(&bf);
    loaded.onCinematic = w.onCinematic;
    save::apply(save, loaded);
    markup(loaded, true);
    for (int tick = 0; tick < 100 && w.insertedIn(2967); ++tick) {
        w.tick({}), loaded.tick({});
        ASSERT_EQ(loaded.insertedIn(2967), w.insertedIn(2967)) << tick;
        ASSERT_EQ(loaded.player().state().clipTime, w.player().state().clipTime) << tick;
    }
    EXPECT_EQ(loaded.heldPortable(), 2967);
    EXPECT_GE(loaded.player().state().clipTime * 30, frame);
    EXPECT_LT(loaded.player().state().clipTime * 30, frame + 2);
    save::apply(before, loaded);
    for (int i = 0; i < 80; ++i) loaded.tick({});
    EXPECT_EQ(loaded.insertedIn(2967), 2969);
    EXPECT_EQ(loaded.heldPortable(), 0);
    markup(loaded, false);
    loaded.enterUnit("l2_norsehub", game::Spawn{{-27500, 27574, 981}, 0});
    loaded.enterUnit("l2_puzzleroom", spot);
    markup(loaded, false);
}

// The first calendar's headdress. Save both during the engagement turn and halfway through the insertion.
TEST(StreamReal, CalendarWalkAndInsertionSurviveLiveSave) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto load = [&](const std::string& n) { return game::loadUnitData(bf, n); };
    const auto anims = game::loadLaraAnims(bf);
    const game::Spawn item{{-4141.818f, 6282.425f, -911.972f}, -2.3561945f};
    game::World w(load, "l4_ballcourt", anims, item);
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 50; ++i) w.tick({});
    pressInteract(w);
    for (int i = 0; i < 200; ++i) w.tick({});
    ASSERT_TRUE(w.heldPortable() == 6498 || std::ranges::find(w.stowedPortables(), 6498) != w.stowedPortables().end());
    placeForInteraction(w, {-16392.736f, 10994.686f, 3570.320f}, 0.7853982f);
    pressInteract(w);
    for (int i = 0; i < 12; ++i) w.tick({});
    ASSERT_TRUE(w.player().state().clip.starts_with("engagement_")) << w.player().state().clip;
    const auto walking = savedLive(w);
    ASSERT_EQ(w.insertedIn(6498), 0);
    EXPECT_EQ(w.uberHiddenGroups(6506, 0), 1u);
    EXPECT_EQ(w.uberHiddenGroups(5477, 5), 2u);
    EXPECT_EQ(w.uberHiddenGroups(5477, -1), 0u);
    for (int i = 0; i < 60; ++i) w.tick({});
    ASSERT_TRUE(w.player().state().clip.starts_with("hosted:")) << w.player().state().clip;
    const auto inserting = savedLive(w);
    ASSERT_EQ(w.insertedIn(6498), 0);
    for (int i = 0; i < 180 && !w.insertedIn(6498); ++i) w.tick({});
    ASSERT_EQ(w.insertedIn(6498), 6506);
    ASSERT_TRUE(w.script().find(6498)->hidden); // same tick as the socket reveals the headdress
    ASSERT_EQ(w.uberHiddenGroups(6506, 0), 0u);
    const auto atInsert = savedLive(w);
    const auto tick = w.ticks();
    const auto at = w.player().state();
    game::World loaded(load, "l4_ballcourt", anims, item);
    loaded.script().setBigfile(&bf);
    loaded.onCinematic = w.onCinematic;
    for (const auto* slot : {&walking, &inserting}) {
        SCOPED_TRACE(slot->player.clip);
        save::apply(*slot, loaded);
        ASSERT_LT(loaded.ticks(), tick);
        EXPECT_EQ(loaded.uberHiddenGroups(6506, 0), 1u);
        const auto untilEvent = tick - loaded.ticks();
        ASSERT_LE(untilEvent, 240u);
        for (uint64_t i = 1; i < untilEvent && !loaded.insertedIn(6498); ++i) loaded.tick({});
        ASSERT_EQ(loaded.insertedIn(6498), 0);
        loaded.tick({});
        EXPECT_EQ(loaded.ticks(), tick);
        EXPECT_EQ(loaded.insertedIn(6498), 6506);
        EXPECT_TRUE(loaded.script().find(6498)->hidden);
        EXPECT_EQ(loaded.uberHiddenGroups(6506, 0), 0u);
        EXPECT_EQ(loaded.player().state().clip, at.clip);
        EXPECT_EQ(loaded.player().state().clipTime, at.clipTime);
        EXPECT_LT(glm::distance(loaded.player().state().pos, at.pos), 0.1f);
        EXPECT_NEAR(loaded.player().state().yaw, at.yaw, 0.001f);
        for (int i = 0; i < 120; ++i) loaded.tick({});
        EXPECT_EQ(loaded.insertedIn(6498), 6506);
        EXPECT_EQ(loaded.heldPortable(), 0);
        EXPECT_TRUE(loaded.stowedPortables().empty());
    }
    for (const auto* slot : {&walking, &atInsert}) {
        auto old = *slot;
        const bool inserted = old.ticks == tick;
        for (auto& mechanism : old.objects.at("uber")) mechanism.erase("hiddenGroups");
        if (inserted) old.script.at("6498")["hidden"] = false;
        save::apply(old, loaded);
        EXPECT_EQ(loaded.uberHiddenGroups(5477, 5), 2u);
        EXPECT_EQ(loaded.uberHiddenGroups(6506, 0), inserted ? 0u : 1u);
        if (inserted) { EXPECT_TRUE(loaded.script().find(6498)->hidden); }
    }
    auto corrupt = atInsert.objects;
    auto& groups = corrupt.at("uber").at("6506").at("hiddenGroups");
    groups.at(0) = uint64_t{1} << 32;
    EXPECT_THROW(loaded.restoreObjects(corrupt), std::runtime_error);
    groups.clear();
    EXPECT_THROW(loaded.restoreObjects(corrupt), std::runtime_error);
}

// Units loaded by the background streamer are the ones a synchronous load gives: same units, offsets and collision.
TEST(StreamReal, AsyncLoadsMatchSync) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto loader = [&](const std::string& n) { return game::loadUnitData(bf, n); };
    game::World sync(loader, "l4_pool", game::loadLaraAnims(bf)), async(loader, "l4_pool", game::loadLaraAnims(bf));
    async.setAsyncStreaming(loader);
    sync.enterUnit("l4_ragnarok_room", std::nullopt), async.enterUnit("l4_ragnarok_room", std::nullopt);
    ASSERT_EQ(sync.units().size(), 3u); // + l4_pool, l4_staircase_mictlan
    ASSERT_EQ(async.units().size(), sync.units().size());
    for (size_t i = 0; i < sync.units().size(); ++i) {
        EXPECT_EQ(async.units()[i].data.name, sync.units()[i].data.name);
        EXPECT_EQ(async.units()[i].offset, sync.units()[i].offset);
        EXPECT_EQ(async.units()[i].data.drm->sections.size(), sync.units()[i].data.drm->sections.size());
    }
    EXPECT_EQ(async.collision().vertices, sync.collision().vertices);
    EXPECT_EQ(async.collision().markup.size(), sync.collision().markup.size());
    EXPECT_EQ(async.warnings, sync.warnings);
}

// Lara runs back out of l4_pool through its doorway into l4_ragnarok_room on continuous floor; then a
// save in the new unit, more running, and a load land on the saved state.
TEST(StreamReal, PoolToRagnarokOnFootThenSaveLoad) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l4_pool", game::loadLaraAnims(bf));
    ASSERT_EQ(w.units().size(), 2u);
    EXPECT_TRUE(w.warnings.empty());
    const float startZ = w.player().state().pos.z;
    game::Actions back;
    back.move.y = -1; // away from the camera: Lara turns and runs west
    int crossed = -1;
    const float yaw0 = w.camera().yaw; // the camera drags after her: steer by the starting view
    for (int i = 0; i < 300 && crossed < 0; ++i) {
        w.tick(fixedCamera(w, back, yaw0));
        const auto& s = w.player().state();
        ASSERT_NE(s.state, game::State::Fall) << "tick " << i;
        ASSERT_NEAR(s.pos.z, startZ, 80) << "tick " << i;
        if (w.currentUnit().data.name == "l4_ragnarok_room") crossed = i;
    }
    ASSERT_GE(crossed, 0);
    std::vector<std::string> names;
    for (const auto& u : w.units()) names.push_back(u.data.name);
    EXPECT_EQ(names, (std::vector<std::string>{"l4_pool", "l4_ragnarok_room", "l4_staircase_mictlan"}));
    for (int i = 0; i < 30; ++i) w.tick(fixedCamera(w, back, yaw0));
    EXPECT_EQ(w.currentUnit().data.name, "l4_ragnarok_room");
    ASSERT_TRUE(w.collision().groundProbe(w.player().state().pos + vec3(0, 0, 50), 200)); // ragnarok floor under her

    const auto saved = w.player().state();
    const vec3 offset = w.currentUnit().offset;
    const auto bytes = save::serialize(save::capture(w));
    const auto target = w.camera().target;
    std::vector<game::PlayerState> after;
    std::vector<uint64_t> digests;
    for (int i = 0; i < 40; ++i) {
        w.tick(fixedCamera(w, back, yaw0));
        after.push_back(w.player().state());
        digests.push_back(w.stateHash());
    }
    save::apply(save::parse(bytes), w);
    EXPECT_EQ(w.currentUnit().data.name, "l4_ragnarok_room");
    EXPECT_EQ(w.currentUnit().offset, offset);
    EXPECT_EQ(w.camera().target, target);
    expectSame(w.player().state(), saved);
    // Preserving the original frame avoids a camera jump on load and a drift in every following tick.
    for (int i = 0; i < 40; ++i) {
        w.tick(fixedCamera(w, back, yaw0));
        const auto& s = w.player().state();
        ASSERT_EQ(s.state, after[size_t(i)].state) << "tick " << i;
        ASSERT_EQ(s.clip, after[size_t(i)].clip) << "tick " << i;
        ASSERT_EQ(s.pos, after[size_t(i)].pos) << "tick " << i;
        ASSERT_EQ(w.stateHash(), digests[size_t(i)]) << "tick " << i;
    }
}

// Level loads dress Lara in the unit's outfit object (GAMEPLAY.md "Outfits"); streaming keeps it; a load restores the
// saved one (tru.exe 0x5DE2B0 LEVEL_SelectPlayerOutfit).
// Thor's gear per chapter start (GAMEPLAY.md "Thor's gear", checked in the original under Wine): none before Jan
// Mayen, both gauntlets and the belt from it on, Mjolnir from the Andaman Sea on (GAMEPLAY.md "Mjolnir"); the gear draw
// groups 10-12 stay hidden in every chapter (the original's mask +0x23C keeps 0xE00 while she carries them); saves
// keep both.
TEST(StreamReal, ChapterThorGear) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    const std::set<std::string> none, gear{"g_belt", "g_gauntletleft", "g_gauntletright"},
        hammer{"g_belt", "g_gauntletleft", "g_gauntletright", "wp_thorhammer"};
    for (int c = 0; c < int(game::kChapters.size()); ++c) {
        w.startChapter(c);
        EXPECT_EQ(w.script().playerObjects(), c >= 6 ? hammer : c == 5 ? gear : none) << c;
        EXPECT_EQ(w.hasHammer(), c >= 6) << c;
        EXPECT_EQ(w.script().playerHiddenGroups(), 0x7u << 9) << c; // carried gear is still put away
    }
    w.startChapter(6);
    auto saved = save::capture(w);
    w.startChapter(2);
    save::apply(saved, w);
    EXPECT_EQ(w.script().playerObjects(), hammer);
    saved.script.erase("player"); // a chapter-start slot written before gear state was saved
    saved.chapter = 1;
    save::apply(saved, w);
    EXPECT_TRUE(w.script().playerObjects().empty());
}

// Every chapter start: after 5 s standing still no enemy is out of its medium. Sharks (aquatic) sense Lara only
// while she swims, so l2_cliffclimb's three placed sharks stay under the start boat (they used to chase her onto the
// deck); none is hunting at any start and every one stays below a Lara who is not in the water.
TEST(StreamReal, ChapterStartEnemiesStayInTheirMedium) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    int sharks = 0;
    for (int c = 0; c < int(game::kChapters.size()); ++c) {
        w.startChapter(c);
        for (int i = 0; i < 300; ++i) w.tick({});
        EXPECT_TRUE(w.script().failures().empty()) << c << testing::PrintToString(w.script().failures());
        const auto& lara = w.player().state();
        for (const auto& e : w.enemies().all()) {
            if (!e->type().aquatic()) continue;
            if (c == 2) ++sharks;
            const auto mode = e->state().mode;
            EXPECT_TRUE(mode != game::ai::Mode::Chase && mode != game::ai::Mode::Attack) << c << " " << e->uid();
            if (lara.water < 0) EXPECT_LT(e->state().pos.z + e->type().tuning.height, lara.pos.z) << c << " " << e->uid();
        }
    }
    EXPECT_GE(sharks, 3); // l2_cliffclimb 4021-4023 are loaded at the start
}

// Open sea: the watervolume intros' own boxes (intro data +0x54 half extents, World.cpp findWater). Lara starts on
// l2_cliffclimb's yacht deck (below the sea top at z 108, the deck collider exists before her first tick) and swims
// once she is put into the sea beside it.
TEST(StreamReal, OpenSeaWater) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto cliff = game::loadUnitData(bf, "l2_cliffclimb");
    int boxes = 0;
    for (const auto& m : cliff.col.markup)
        if (m.type == 10 && m.id == 2563) { ++boxes; EXPECT_NEAR(m.points[1].z, 108.0f, 1.0f); }
    EXPECT_EQ(boxes, 1);
    size_t arctic = 0;
    for (const auto& m : game::loadUnitData(bf, "l7_arctic_sea").col.markup) arctic += m.type == 10;
    EXPECT_EQ(arctic, 11u);
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    w.startChapter(2);
    for (int i = 0; i < 60; ++i) w.tick({});
    EXPECT_LT(w.player().state().water, 0) << "on the deck";
    EXPECT_GT(w.player().state().pos.z, 40.0f);
    auto s = w.player().state();
    s.pos = glm::vec3(-31000, -10000, -500); // open sea, 600 below the surface
    w.restore(s, w.camera().yaw, w.camera().pitch);
    for (int i = 0; i < 120; ++i) w.tick({});
    EXPECT_GE(w.player().state().water, 0);
    EXPECT_GT(w.player().state().pos.z, -3000.0f) << "does not sink through the sea";
}

// The open seas' waves (tru.exe 0x69DA80 Water_GetWaveHeight / 0x69DFB0 Water_SetWaveShaderParams, GAMEPLAY.md "Water"): the surface is the volume top lowered by
// sum height x (1 - sin), so the ch1 / ch2 yachts' decks stay above the water at every phase and Lara starts dry; a
// swimmer rides the waves.
TEST(StreamReal, YachtDecksAboveSea) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    for (const auto& [chapter, volume] : {std::pair{1, 1851}, std::pair{2, 2563}}) {
        w.startChapter(chapter);
        for (int i = 0; i < 60; ++i) w.tick({});
        const auto& s = w.player().state();
        EXPECT_LT(s.water, 0) << "ch" << chapter << " starts dry";
        const collision::Markup* sea = nullptr;
        for (const auto& m : w.collision().markup)
            if (m.type == 10 && m.id == volume) sea = &m;
        ASSERT_NE(sea, nullptr) << chapter;
        ASSERT_GT(sea->points.at(9).x, 0.0f) << "waves"; // first wave height (findWater layout)
        float highest = -1e9f;
        for (double t = 0; t < 628.4; t += 0.05) highest = std::max(highest, game::waterSurface(*sea, glm::vec2(s.pos), t));
        EXPECT_LT(highest, s.pos.z - 10.0f) << "ch" << chapter << " deck above the sea at every phase";
        EXPECT_GT(highest, s.pos.z - 400.0f) << "ch" << chapter;
    }
    auto s = w.player().state(); // ch2: put her into the sea beside the yacht; she surfaces and treads on the waves
    s.pos = glm::vec3(-31000, -10000, -500);
    for (const auto& m : w.collision().markup) // just under the surface there, whatever the waves' phase
        if (m.type == 10 && m.id == 2563) s.pos.z = game::waterSurface(m, glm::vec2(s.pos), double(w.ticks()) * game::kTickSeconds) - 60.0f;
    w.restore(s, w.camera().yaw, w.camera().pitch);
    std::set<int> heights;
    for (int i = 0; i < 600; ++i) {
        w.tick({});
        const auto& p = w.player().state();
        if (p.state != game::State::SwimTread) continue;
        const auto& sea = w.collision().markup[size_t(p.water)];
        EXPECT_NEAR(p.pos.z + w.player().tuning().swimSurfaceDepth,
                    game::waterSurface(sea, glm::vec2(p.pos), double(w.ticks() - 1) * game::kTickSeconds), 1.0f);
        heights.insert(int(p.pos.z / 10));
    }
    EXPECT_GT(heights.size(), 3u) << "she rides the waves";
}

// OU-CAM-005, the same rule away from the yacht: l2_cliffclimb camera trigger volume 3857 (commands 2 = distance 790.14,
// 0x18 = pitch force set -17 deg at 300 deg/s). tru.exe under Wine with her held at its centre (tpv): CameraManager +0x8C
// holds that one trigger, the distance goes to 790.1 and the camera stands 231 over the pivot (790.1 sin 17 deg = 231.0).
TEST(StreamReal, CameraTriggerVolumeSetsDistanceAndPitch) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    w.startChapter(2);
    for (int i = 0; i < 180; ++i) w.tick({}); // the self-test's 3 s start
    const auto* t = w.script().find(3857);
    ASSERT_NE(t, nullptr);
    ASSERT_EQ(t->camera.size(), 2u);
    // A floor inside the box (her root + 200 is the test point).
    const auto floor = w.collision().groundProbe(t->pos + glm::vec3(0, 0, t->shape.half.z - 200), 2 * t->shape.half.z);
    ASSERT_TRUE(floor) << "a floor under trigger 3857";
    auto s = w.player().state();
    s.pos = floor->point;
    // Looking the way tru.exe's camera looked there (pivot - camera = (459.9, 599.5) in the plane): the rock is behind
    // her on other sides, and the collider would pull the camera in.
    w.restore(s, std::atan2(599.5f, 459.9f), w.camera().pitch);
    for (int i = 0; i < 9 * 60; ++i) w.tick({}); // past the 5..7 s look-idle ramp of the forces
    ASSERT_TRUE(w.script().find(3857)->inside) << "she stays in the volume: floor " << floor->point.x << " " << floor->point.y << " "
                                               << floor->point.z << ", now " << w.player().state().pos.x << " " << w.player().state().pos.y
                                               << " " << w.player().state().pos.z << " state " << int(w.player().state().state);
    ASSERT_EQ(w.cameraMode(), 1);
    EXPECT_NEAR(w.cameraDistance(), 790.14f, 1.0f);
    EXPECT_NEAR(glm::degrees(w.camera().pitch), -17.0f, 0.5f);
    std::fprintf(stderr, "distance %.1f pitch %.2f deg, camera - pivot z %.1f\n", w.cameraDistance(), glm::degrees(w.camera().pitch),
                 w.camera().position.z - w.camera().target.z);
}

// Camera trigger commands beyond distance / pitch (docs/re/CAMERA.md §9), tru.exe under Wine 2026-11-19 (w2/CamZones7,
// camz.py: CameraManager +0x8C, Lara camera +0x90 / +0x100 / +0x160 / +0x12D0), Lara put on the floor of a volume:
// - 3859 {0x14 3}, {0x18 -6 deg at 300 deg/s with force type 5, k 2}: the pitch settles at -6.00 deg (the global on-foot
//   set would hold -7.5 only while she moves); after a mouse nudge to +13.4 it comes back at 19.5 deg/s at Wine's ~31 fps
//   (= 300 x min(1, 2 dt) per frame: 10 deg/s at our 60 Hz; without the force it would be 300 deg/s);
// - 3861 {0x12 record 7}, priority 1, on foot (mode 1): CameraManager +0x12D0 = unit 9, record 7 (type 0, one point, 0
//   deg/s, no forces): the record replaces the forces (0x5FFB00 LaraCamera_ApplyForcesAndDistance: +0x12B0 active -> 0x606B00 CameraRecord_Update, no 0x608B60 CameraForceController_Update) and turns at 0
//   deg/s, so the camera holds (13 s without a unit of motion, 58.5 deg down, at 1264.2) where it was.
static game::World& cliffWorld(const cdc::BigfileSet& bf, std::optional<game::World>& w) {
    w.emplace([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom", game::loadLaraAnims(bf));
    w->script().setBigfile(&bf);
    w->enemies().setBigfile(&bf);
    w->startChapter(2);
    for (int i = 0; i < 180; ++i) w->tick({});
    return *w;
}

TEST(StreamReal, CameraTriggerForceSetEasesPitch) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    std::optional<game::World> world;
    game::World& w = cliffWorld(bf, world);
    const auto* t = w.script().find(3859);
    ASSERT_NE(t, nullptr);
    ASSERT_EQ(t->camera.size(), 2u);
    ASSERT_EQ(t->camera[1].forces.size(), 1u);
    EXPECT_EQ(t->camera[1].forces[0].type, 5u);
    EXPECT_FLOAT_EQ(t->camera[1].forces[0].k, 2.0f);
    auto s = w.player().state();
    s.pos = {-23267.2f, -520.2f, 5096.1f}; // the floor at its centre
    w.restore(s, w.camera().yaw, glm::radians(13.4f)); // as the mouse left tru.exe's camera
    float maxRate = 0, prev = w.camera().pitch;
    for (int i = 0; i < 12 * 60; ++i) {
        w.tick({});
        maxRate = std::max(maxRate, std::abs(w.camera().pitch - prev) * 60.0f), prev = w.camera().pitch;
    }
    ASSERT_TRUE(w.script().find(3859)->inside);
    ASSERT_EQ(w.cameraMode(), 1);
    std::fprintf(stderr, "pitch %.2f deg, fastest %.2f deg/s, distance %.1f\n", glm::degrees(w.camera().pitch), glm::degrees(maxRate),
                 w.cameraDistance());
    EXPECT_NEAR(glm::degrees(w.camera().pitch), -6.0f, 0.3f) << "tru.exe -6.00";
    EXPECT_LT(glm::degrees(maxRate), 10.5f) << "type-5 force: 300 deg/s x min(1, 2 dt)";
    EXPECT_GT(glm::degrees(maxRate), 5.0f);
}

TEST(StreamReal, CameraTriggerRecordHoldsTheCamera) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    std::optional<game::World> world;
    game::World& w = cliffWorld(bf, world);
    const auto* t = w.script().find(3861);
    ASSERT_NE(t, nullptr);
    ASSERT_TRUE(t->camera[0].command == 0x12 && t->camera[0].record);
    const collision::CameraRecord* r = nullptr;
    for (const auto& u : w.units())
        if (u.data.name == "l2_cliffclimb")
            if (const uint32_t i = (t->camera[0].record->offset - u.data.col.recordsOffset) / 0x70; i < u.data.col.cameraRecords.size())
                r = &u.data.col.cameraRecords[i];
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(r->type, 0u);
    EXPECT_EQ(r->angleSpeed, 0.0f);
    EXPECT_TRUE(r->forces.empty());
    auto s = w.player().state();
    s.pos = {-23638.6f, -3509.7f, 158.0f};
    s.yaw = 0; // tru.exe 1.5708 (ours + 90 deg)
    w.restore(s, 0, glm::radians(-25.0f));
    for (int i = 0; i < 8 * 60; ++i) w.tick({}); // past the look-idle ramp (5..7 s)
    ASSERT_TRUE(w.script().find(3861)->inside);
    ASSERT_EQ(w.cameraMode(), 1);
    EXPECT_EQ(w.cameraRecordVolume(), std::optional<int32_t>(3861)) << "its record replaces the forces (priority 1, mode 1)";
    const glm::vec3 held = w.camera().position;
    for (int i = 0; i < 4 * 60; ++i) w.tick({});
    EXPECT_LT(glm::distance(w.camera().position, held), 1.0f) << "the camera holds (0 deg/s record; tru.exe: 13 s without motion)";
    s.pos = {-23267.2f, -520.2f, 5096.1f}; // out of it (3859's floor)
    w.restore(s, w.camera().yaw, w.camera().pitch);
    w.tick({});
    ASSERT_FALSE(w.script().find(3861)->inside);
    EXPECT_EQ(w.cameraRecordVolume(), std::nullopt) << "leaving drops its record (0x5F2A70)";
}

// Trigger command 0x14 (focus points, World::updateFocusPoints): l2_cliffclimb 3859 {0x14 3} flags focus point 3 of her
// unit (weight 65 %, radius 1295.8 (flag 0x02), view margin 695.3 (0x08), fades of type 2 over 1.2 s). tru.exe under
// Wine 2026-11-19 (w2/CamZones7 s3859.txt / s3859b.txt: camera +0x90, pivot +0x100, look vector +0x160, Lara put on the
// floor at the volume's centre, 1066 from the point): the look vector meets the pivot -> point segment at 0.38..0.42 of
// the way (0x5F12F0 FocusPoint_BlendLookPoint: (pivot + 0.65 point) / 1.65 = 0.394, mixed in by +0x204 = the look-idle weight); after a mouse
// nudge it looks at the pivot (0.005) until the 5..7 s look-idle ramp brings it back (0.18, 0.36, 0.41).
TEST(StreamReal, CameraTriggerFocusPointTurnsTheLook) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    std::optional<game::World> world;
    game::World& w = cliffWorld(bf, world);
    const auto* t = w.script().find(3859);
    ASSERT_NE(t, nullptr);
    ASSERT_EQ(t->camera[0].command, 0x14u);
    EXPECT_EQ(std::bit_cast<int32_t>(t->camera[0].arg[0]), 3);
    glm::vec3 point(0);
    for (const auto& u : w.units())
        if (u.data.name == "l2_cliffclimb") {
            ASSERT_GT(u.data.col.focusPoints.size(), 3u);
            const auto& f = u.data.col.focusPoints[3];
            EXPECT_FLOAT_EQ(f.weight, 65.0f);
            EXPECT_EQ(f.flags, 0xAu) << "radius + view tests, not enabled by itself";
            point = f.pos + u.offset;
        }
    // Its share of the way from the pivot to the point (the look target lies on that segment with one point gathered).
    const auto share = [&] {
        const glm::vec3 to = point - w.cameraPivot(), look = w.camera().target - w.cameraPivot();
        EXPECT_LT(glm::length(look - to * glm::dot(look, to) / glm::dot(to, to)), 1.0f) << "on the pivot -> point segment";
        return glm::dot(look, to) / glm::dot(to, to);
    };
    auto s = w.player().state();
    s.pos = {-23267.2f, -520.2f, 5096.1f}; // the floor at its centre, as in tru.exe
    w.restore(s, glm::radians(-175.29f), glm::radians(-6.0f)); // tru.exe's camera there
    for (int i = 0; i < 9 * 60; ++i) w.tick({});
    ASSERT_TRUE(w.script().find(3859)->inside);
    std::fprintf(stderr, "focus share %.3f (tru.exe 0.38..0.42)\n", share());
    EXPECT_NEAR(share(), 0.65f / 1.65f, 0.002f) << "(pivot + 0.65 point) / 1.65, fully blended in";
    game::Actions nudge;
    nudge.look = {0.5f, 0};
    w.tick(nudge);
    for (int i = 0; i < 3 * 60; ++i) w.tick({});
    EXPECT_LT(share(), 0.01f) << "look input: the blend follows the look-idle weight down (4 / s)";
    for (int i = 0; i < 3 * 60; ++i) w.tick({}); // 6 s since the nudge: the look-idle weight 0.5
    const float mid = share();
    EXPECT_GT(mid, 0.05f) << "the 5..7 s ramp brings it back";
    EXPECT_LT(mid, 0.35f);
    // A save in the middle of the ramp continues the same.
    const auto bytes = save::serialize(save::capture(w));
    for (int i = 0; i < 60; ++i) w.tick({});
    const glm::vec3 after = w.camera().target;
    save::apply(save::parse(bytes), w);
    for (int i = 0; i < 60; ++i) w.tick({});
    EXPECT_EQ(w.camera().target, after);
    for (int i = 0; i < 2 * 60; ++i) w.tick({});
    EXPECT_NEAR(share(), 0.65f / 1.65f, 0.002f);
    // Out of the volume the flag is gone (0x601D30 LaraCamera_ApplyModeAndTriggers clears it) and the point fades out over its 1.2 s: onto the floor of
    // 3857 ({2 790.14}, {0x18 -17 deg}: no focus point).
    const auto* other = w.script().find(3857);
    ASSERT_NE(other, nullptr);
    const auto floor = w.collision().groundProbe(other->pos + glm::vec3(0, 0, other->shape.half.z - 200), 2 * other->shape.half.z);
    ASSERT_TRUE(floor);
    s.pos = floor->point;
    w.restore(s, w.camera().yaw, w.camera().pitch);
    for (int i = 0; i < 2 * 60; ++i) w.tick({});
    ASSERT_FALSE(w.script().find(3859)->inside);
    ASSERT_TRUE(w.script().find(3857)->inside);
    EXPECT_LT(glm::distance(w.camera().target, w.cameraPivot()), 1.0f) << "no focus point gathered";
}

// Trigger command 0xC (a cut): l1_krakenstairs_b 599 is one of the two volumes that carry it (with l7_arctic_sea 9226).
// Entering it runs 0x601D30 LaraCamera_ApplyModeAndTriggers, which ends in 0x6017D0 LaraCamera_Cut: the focus jumps to its goal and the camera (+0x90) and its proposed
// point (+0x150) are put at the target distance +0x1320 at the angles of the active override, else the force set's
// target, else behind her, level; the distance state +0x1D4 stays, so the same frame's follow (0x600710 LaraCameraRewrite_Follow: follow speed +
// how far the proposed point moved) takes the camera straight back to +0x1D4 at those angles. Wine 2026-11-20, walked in
// from the unit start (w2/WineCheck10/b/walk1.txt): mid-frame at 474.1, at the frame's end 1097.6 = +0x1D4, yaw = hers,
// pitch -7.50, +0x1D4 then easing 1111.8 -> 939.4 toward 474.1 at ~1030 units/s while she stays in.
TEST(StreamReal, CameraTriggerCutPutsTheCameraAtItsAngles) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l1_krakenstairs_b", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    for (int i = 0; i < 30; ++i) w.tick({});
    const auto* t = w.script().find(599);
    ASSERT_NE(t, nullptr);
    ASSERT_EQ(t->camera.size(), 5u); // {2 474.08}, {0x19 / 0x1A (0, 0, -237.04)}, {0x15}, {0xC}
    EXPECT_EQ(t->camera[4].command, 0xCu);
    EXPECT_NEAR(t->camera[0].arg[0], 474.083f, 0.01f);
    // A floor her root + 200 is inside the box from (the box is unturned; the floor under its centre lies too deep).
    std::optional<collision::Hit> inside;
    for (float x = -t->shape.half.x + 50; x < t->shape.half.x && !inside; x += 50)
        for (float y = -t->shape.half.y + 50; y < t->shape.half.y && !inside; y += 50)
            if (const auto f = w.collision().groundProbe(t->pos + glm::vec3(x, y, t->shape.half.z - 200), 2 * t->shape.half.z))
                if (f->point.z + 200 > t->pos.z - t->shape.half.z + 20) inside = f;
    ASSERT_TRUE(inside) << "a floor in 599";
    auto s = w.player().state();
    std::optional<glm::vec3> outside;
    for (int k = 0; k < 8 && !outside; ++k) { // a floor beside it, out of it
        const float a = float(k) * glm::radians(45.0f);
        const auto f = w.collision().groundProbe(inside->point + glm::vec3(700 * std::cos(a), 700 * std::sin(a), 200), 400);
        if (!f) continue;
        s.pos = f->point, s.yaw = a + glm::radians(180.0f);
        w.restore(s, s.yaw + glm::radians(60.0f), glm::radians(10.0f));
        for (int i = 0; i < 60; ++i) w.tick({});
        if (!w.script().find(599)->inside && glm::distance(w.player().state().pos, f->point) < 50) outside = f->point;
    }
    ASSERT_TRUE(outside) << "a floor beside 599";
    const float distBefore = w.cameraDistance();
    s = w.player().state();
    ASSERT_GT(std::abs(std::remainder(w.camera().yaw - s.yaw, 6.2831853f)), glm::radians(30.0f)) << "the camera turned off her back";
    s.pos = inside->point;
    w.restore(s, w.camera().yaw, w.camera().pitch);
    w.tick({});
    ASSERT_TRUE(w.script().find(599)->inside);
    // The cut: behind her (yaw set 11's target), at the on-foot pitch set 4's -7.5 deg, at the distance state, which
    // stays as it was and then eases in toward 474.08.
    EXPECT_NEAR(glm::degrees(std::remainder(w.camera().yaw - w.player().state().yaw, 6.2831853f)), 0.0f, 0.1f);
    EXPECT_NEAR(glm::degrees(w.camera().pitch), -7.5f, 0.05f);
    EXPECT_NEAR(w.cameraDistance(), distBefore, 2.0f) << "+0x1D4 stays";
    EXPECT_NEAR(glm::distance(w.camera().position, w.cameraPivot()), w.cameraDistance(), 1.0f)
        << "shown at the distance state (Wine: 1097.6 = +0x1D4 at the frame's end, not 474.1)";
    const float cutDistance = w.cameraDistance();
    for (int i = 0; i < 4; ++i) w.tick({});
    EXPECT_NEAR(glm::distance(w.camera().position, w.cameraPivot()), w.cameraDistance(), 1.0f);
    EXPECT_LT(w.cameraDistance(), cutDistance - 1.0f) << "easing in toward 474.08";
    EXPECT_NEAR(glm::degrees(std::remainder(w.camera().yaw - w.player().state().yaw, 6.2831853f)), 0.0f, 0.1f);
}

// Trigger commands 4 (pitch override by id) and 8 (pitch look limits), tru.exe under Wine 2026-11-19 (w2/CamRest8,
// l3_main_bedroom after a new game; fast.py / camz.py read the Lara camera +0x1278 and +0x8C4):
// - 4468 {2 790.14}, {4 id 9 = (-5 deg, 1500 deg/s, hold 0)} inside 4476 {0x18 -10 deg 1000 deg/s}: walking in with the
//   pitch at -10.00, +0x1278 ends at cur = (0.198, 3.493, 0) = id 9's target (85 deg, 1500 deg/s) x 0.133, target 0,
//   clock 0.25, time 0.017: the override blends its speed in from 0 (0x609F10 CameraAngleOverride_Set took the switched-off one's), turns the
//   5 deg up to -5 in two frames, then switches itself off within 1 deg of it (0x609D40 CameraAngleOverride_Update, hold 0); leaving resets it;
// - 4349 (l3_bedroom_hall) {8 -10 10}: +0x8C4 = centre 1.396 (80 deg), range 0.175 (10 deg); the mouse turns the pitch
//   no further than 0.00 up and -20.00 down.
TEST(StreamReal, CameraTriggerPitchOverrideAndLimits) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    w.startChapter(0);
    for (int i = 0; i < 30; ++i) w.tick({});
    const auto floorIn = [&](int32_t uid) {
        const auto* t = w.script().find(uid);
        EXPECT_NE(t, nullptr) << uid;
        const auto floor = t ? w.collision().groundProbe(t->pos + glm::vec3(0, 0, t->shape.half.z - 200), 2 * t->shape.half.z) : std::nullopt;
        EXPECT_TRUE(floor) << "a floor in " << uid;
        return floor ? floor->point : glm::vec3(0);
    };
    // 4468: walk her in as in tru.exe, from where she started there (tru.exe (438.3, -9454.1, -1385.0); our frame = tru.exe's
    // - (9623.7, 330.8, -2977.6), from 4468's instance in both), looking the way she walks.
    const glm::vec3 centre = floorIn(4468);
    const auto start = w.collision().groundProbe(glm::vec3(438.3f - 9623.7f, -9454.1f - 330.8f, -1385.0f + 2977.6f + 200), 600);
    ASSERT_TRUE(start) << "tru.exe's start floor";
    const glm::vec3 dir = glm::normalize(glm::vec3(glm::vec2(centre - start->point), 0));
    auto s = w.player().state();
    s.pos = start->point, s.yaw = std::atan2(dir.y, dir.x);
    w.restore(s, s.yaw, glm::radians(-10.0f));
    for (int i = 0; i < 90; ++i) w.tick({});
    ASSERT_FALSE(w.script().find(4468)->inside);
    ASSERT_TRUE(w.script().find(4476)->inside);
    game::Actions walk;
    walk.move = {0, 1};
    for (int i = 0; i < 240 && !w.script().find(4468)->inside; ++i) w.tick(walk);
    ASSERT_TRUE(w.script().find(4468)->inside) << "she walks into 4468";
    ASSERT_EQ(w.cameraMode(), 1);
    const float target = glm::radians(85.0f), speed = glm::radians(1500.0f);
    auto o = w.cameraOverride(true);
    EXPECT_FLOAT_EQ(o[3], target) << "command 4 sets id 9's (-5 deg, 1500 deg/s)";
    EXPECT_FLOAT_EQ(o[4], speed);
    float peak = w.camera().pitch;
    int ticks = 1;
    for (; ticks < 30 && o[4] != 0; ++ticks) w.tick(walk), o = w.cameraOverride(true), peak = std::max(peak, w.camera().pitch);
    std::fprintf(stderr, "4468: off after %d ticks, cur %.3f %.3f, pitch peak %.2f deg, distance %.1f\n", ticks, o[0], o[1],
                 glm::degrees(peak), w.cameraDistance());
    EXPECT_EQ(o[4], 0.0f) << "it switches itself off at its target (hold 0)";
    EXPECT_EQ(o[6], 0.25f);
    EXPECT_NEAR(o[1] / speed, o[0] / target, 1e-4f) << "cur = target x 4 x clock when it switched off";
    EXPECT_NEAR(o[0] / target, 4.0f * float(ticks) / 60.0f, 1e-3f);
    EXPECT_LE(ticks, 3) << "tru.exe: 2 frames for the 5 deg from -10";
    EXPECT_NEAR(glm::degrees(peak), -5.0f, 0.5f) << "it turned the pitch up to -5";
    for (int i = 0; i < 60; ++i) w.tick({});
    EXPECT_NEAR(w.cameraDistance(), 790.14f, 5.0f);
    // 4349: the look input turns the pitch only within -10 +- 10 deg.
    s.pos = floorIn(4349);
    w.restore(s, w.camera().yaw, glm::radians(-10.0f));
    for (int i = 0; i < 30; ++i) w.tick({});
    ASSERT_TRUE(w.script().find(4349)->inside);
    game::Actions up, down;
    up.look = {0, 2}, down.look = {0, -2};
    for (int i = 0; i < 60; ++i) w.tick(up);
    EXPECT_NEAR(glm::degrees(w.camera().pitch), 0.0f, 0.3f) << "tru.exe 0.00";
    for (int i = 0; i < 60; ++i) w.tick(down);
    EXPECT_NEAR(glm::degrees(w.camera().pitch), -20.0f, 0.3f) << "tru.exe -20.00";
}

// OU-CAM-001: the camera rides what carries her. tru.exe (Wine 2026-11-16, l2_cliffclimb chapter start, idle 15 s on the
// yacht deck heaving +-203; w2/WineMeasure/s1/deck-idle.txt): the pivot and the camera (mode 1) move with her, pivot z -
// root z 451.6..457.5, camera z - root z 369.0..374.9 (5.9 wide), the camera's heave lagging hers by 0.00 s (0x609830 CameraFocus_Update
// moves the focus by the carrier's motion before its dead-zone lag, 0x5FF650 LaraCamera_CarryWithPlatform the camera position and proposed point).
// Before the carry ours swung 321..714, following 0.75 s late (tru.exe's waves, as here: no swell in the sim's sea).
// OU-CAM-005: on the deck tru.exe's camera stands at distance 948.2 (mode 1), not 1264.2, looking up 5 deg (camera -
// pivot z -84.2..-81.4): l2_cliffclimb's camera trigger volume by the yacht (Wine: CameraManager +0x8C, commands 0xD
// 948.17 and 0x18 = pitch force set 5 deg at 250 deg/s). The pitch force waits for 5..7 s without look input (0x5FFA90 LaraCamera_GetLookIdleWeight),
// so the absolute height is checked from 8 s on, as the Wine traces had no look input for long before. Its third
// command, 0x1C (0, 0, -79.01), moves the look point under the pivot: tru.exe's look vector (+0x160) stands 0.22 deg up
// where the pivot is 5.00 deg up (Wine 2026-11-19, w2/CamZones7 camz.py; look tracker +0x620 +0x20 = (0, 0, -79.01)).
// The volume rides the yacht (Wine: instance 3852 at its intro + (-36.9, 27.3, 279.0) in our frame at the sample; ours:
// anchored to ms_uo_yacht 2566 by its script, posed by World::poseAnchored, tested in that frame).
TEST(StreamReal, CameraRidesTheYachtDeck) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    w.startChapter(2);
    for (int i = 0; i < 180; ++i) w.tick({}); // the self-test's 3 s start
    std::vector<float> root, cam;
    float plo = 1e9f, phi = -1e9f, dlo = 1e9f, dhi = -1e9f, llo = 1e9f, lhi = -1e9f;
    for (int i = 0; i < 15 * 60; ++i) {
        w.tick({});
        ASSERT_EQ(w.cameraMode(), 1) << i;
        ASSERT_LT(w.player().state().water, 0) << "on the deck " << i;
        const float z = w.player().state().pos.z;
        root.push_back(z), cam.push_back(w.camera().position.z);
        plo = std::min(plo, w.cameraPivot().z - z), phi = std::max(phi, w.cameraPivot().z - z);
        ASSERT_TRUE(w.script().find(3852)->inside) << "she stays in the riding volume " << i;
        if (i >= 8 * 60) {
            const glm::vec3 look = w.camera().target - w.camera().position;
            const float deg = glm::degrees(std::asin(look.z / glm::length(look)));
            llo = std::min(llo, deg), lhi = std::max(lhi, deg);
        }
        if (i >= 5 * 60) dlo = std::min(dlo, w.cameraDistance()), dhi = std::max(dhi, w.cameraDistance());
        // OU-PLY-015: tru.exe stays in one chart state (rq 46, standing idle) all 15 s; ours fell once as a script
        // object spawned 6.5 s in and rebuilt the colliders at their intro frames before her step.
        ASSERT_EQ(w.player().state().state, game::State::Idle) << "tick " << i << " clip " << w.player().state().clip;
    }
    const auto [rlo, rhi] = std::ranges::minmax(root);
    EXPECT_GT(rhi - rlo, 300.0f) << "the deck heaves";
    float lo = 1e9f, hi = -1e9f;
    for (size_t i = 5 * 60; i < root.size(); ++i) lo = std::min(lo, cam[i] - root[i]), hi = std::max(hi, cam[i] - root[i]);
    std::fprintf(stderr, "root %.1f..%.1f, pivot - root %.1f..%.1f, camera - root %.1f..%.1f, distance %.1f..%.1f, look %.2f..%.2f deg\n",
                 rlo, rhi, plo, phi, lo, hi, dlo, dhi, llo, lhi);
    EXPECT_NEAR(llo, 0.22f, 0.3f) << "look pitch (tru.exe 0.22 deg: the pivot 5.00 deg up less the 79.01 look offset)";
    EXPECT_NEAR(lhi, 0.22f, 0.3f) << "look pitch (tru.exe 0.22 deg)";
    EXPECT_GT(plo, 451.6f - 5.0f) << "pivot - root (tru.exe 451.6..457.5)";
    EXPECT_LT(phi, 457.5f + 5.0f) << "pivot - root (tru.exe 451.6..457.5)";
    EXPECT_NEAR(dlo, 948.2f, 1.0f) << "camera distance (tru.exe 947.7..948.6)";
    EXPECT_NEAR(dhi, 948.2f, 1.0f) << "camera distance (tru.exe 947.7..948.6)";
    EXPECT_GT(lo, 369.0f - 5.0f) << "camera - root (tru.exe 369.0..374.9)";
    EXPECT_LT(hi, 374.9f + 5.0f) << "camera - root (tru.exe 369.0..374.9)";
    // The lag of the camera's heave behind hers: the shift (0..1.5 s) that best matches the two series, from 8 s on
    // (before, the trigger's pitch force is still swinging the camera down to its 5 deg).
    const auto mean = [](const std::vector<float>& v, size_t a, size_t n) { float m = 0; for (size_t i = a; i < a + n; ++i) m += v[i] / float(n); return m; };
    size_t best = 0;
    float bestR = -2;
    const size_t from = 5 * 60, n = root.size() - from - 90;
    for (size_t lag = 0; lag <= 90; ++lag) {
        const float mr = mean(root, from, n), mc = mean(cam, from + lag, n);
        float sxy = 0, sxx = 0, syy = 0;
        for (size_t i = from; i < from + n; ++i) {
            const float x = root[i] - mr, y = cam[i + lag] - mc;
            sxy += x * y, sxx += x * x, syy += y * y;
        }
        if (const float r = sxy / std::sqrt(sxx * syy + 1e-9f); r > bestR) bestR = r, best = lag;
    }
    std::fprintf(stderr, "lag %zu ticks, r %.4f\n", best, bestR);
    EXPECT_LE(best, 1u) << "camera heave lag (tru.exe 0.00 s)";
    EXPECT_GT(bestR, 0.99f);
}

// Owner report (0.74.0): on the l1_seatop yacht the camera sat at deck level looking up after the chapter start, and in
// the cabin it tilted down at her hips and jerked at the door. tru.exe 1.1 under Wine (2026-12-12, YachtCabinCam walk1 /
// walkout1, `goto l1_seatop`): on the deck (volume 1799 {2 1422.25}) distance 1422.3, camera - root 435..530, pitch
// +1.5..-3.5 deg; in the cabin (1798 {2 948.17}, {0x19 / 0x1A (0, 0, -94.82)}) distance 948.2, pivot - root 347..365,
// camera - root 420..495, pitch -4.5..-8, the view (+0x160) on the camera-to-pivot line throughout (-7.35 / -7.37), the
// pivot easing down over ~0.6 s. Ours before: 28..80 over her feet looking up 17..32 deg on the deck (the pivot clearance
// met the deck she stood on), the view 5.6 deg under the pivot line in the cabin and 4 deg of it in one tick at the door
// (the look offset on top of the pivot's).
TEST(StreamReal, CameraInTheYachtCabin) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l1_seatop", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    w.startChapter(1);
    float lastLook = 0;
    bool haveLast = false, back = false; // back: she runs at the camera, which the cabin then pulls in and swings
    // One tick with the stick toward `to` (null: released), then the checks every tick of the walk must pass.
    const auto step = [&](const glm::vec3* to, const char* where, int i) {
        game::Actions a;
        if (to) {
            const glm::vec3 p = w.player().state().pos;
            const glm::vec2 d = glm::normalize(glm::vec2(to->x - p.x, to->y - p.y));
            const float yaw = w.camera().yaw;
            a.move = {d.x * std::sin(yaw) - d.y * std::cos(yaw), d.x * std::cos(yaw) + d.y * std::sin(yaw)};
        }
        w.tick(a);
        const glm::vec3 root = w.player().state().pos, cam = w.camera().position, pivot = w.cameraPivot(), look = w.camera().target - cam;
        const float lookDeg = glm::degrees(std::asin(look.z / glm::length(look)));
        const float pivotDeg = glm::degrees(std::asin((pivot.z - cam.z) / glm::distance(pivot, cam)));
        SCOPED_TRACE(std::string(where) + " tick " + std::to_string(i));
        EXPECT_EQ(w.cameraMode(), 1);
        EXPECT_GT(pivot.z - root.z, 320.0f) << "pivot over her feet (tru.exe 347..470)";
        if (!back) {
            EXPECT_GT(cam.z - root.z, 380.0f) << "camera over her feet (tru.exe 420..545)";
            EXPECT_LT(cam.z - root.z, 680.0f) << "camera over her feet (tru.exe 420..545)";
            EXPECT_GT(glm::distance(cam, pivot), 850.0f) << "camera distance (tru.exe 948.2..1422.3)";
            EXPECT_GT(lookDeg, -12.0f) << "view pitch (tru.exe +1.5..-8)";
            EXPECT_LT(lookDeg, 5.0f) << "view pitch (tru.exe +1.5..-8)";
        }
        EXPECT_NEAR(lookDeg, pivotDeg, 0.5f) << "the view stays on the camera-to-pivot line";
        if (haveLast) EXPECT_LT(std::abs(lookDeg - lastLook), 1.0f) << "no jerk of the view in one tick";
        lastLook = lookDeg, haveLast = true;
        return !testing::Test::HasFailure();
    };
    const auto walk = [&](glm::vec3 to, const char* where) {
        for (int i = 0; i < 8 * 60 && glm::distance(glm::vec2(w.player().state().pos), glm::vec2(to)) > 60.0f; ++i)
            if (!step(&to, where, i)) return false;
        return glm::distance(glm::vec2(w.player().state().pos), glm::vec2(to)) <= 60.0f;
    };
    for (int i = 0; i < 180; ++i) { // she is put on the rear deck (from the sea the chapter starts her in) and the yacht settles
        w.tick({});
        // On the deck her pose is the standing one at once: blended from the tread-water pose she was put there in, her
        // hips were 265 / 250 / 188 under her feet, under the deck, for the first ticks (0.74.0).
        if (const auto hips = w.boneWorld(1); hips && w.player().state().water < 0)
            ASSERT_GT(hips->z, w.player().state().pos.z + 150.0f) << "hips over her feet, tick " << i;
    }
    ASSERT_TRUE(w.script().find(1799)->inside) << "on the rear deck";
    for (int i = 0; i < 60; ++i) ASSERT_TRUE(step(nullptr, "deck", i));
    EXPECT_NEAR(w.cameraDistance(), 1422.25f, 1.0f) << "the deck volume's distance";
    // Round the deck sofa to the door and up the aisle (the yacht drifts a few units; the points are generous).
    ASSERT_TRUE(walk({-19600, -3800, 0}, "to the door")) << w.player().state().pos.x << " " << w.player().state().pos.y;
    ASSERT_TRUE(walk({-20300, -3776, 0}, "through the door")) << w.player().state().pos.x << " " << w.player().state().pos.y;
    ASSERT_TRUE(w.script().find(1798)->inside) << "in the cabin";
    ASSERT_TRUE(walk({-21350, -3776, 0}, "up the aisle")) << w.player().state().pos.x << " " << w.player().state().pos.y;
    for (int i = 0; i < 3 * 60; ++i) ASSERT_TRUE(step(nullptr, "in the cabin", i));
    const glm::vec3 root = w.player().state().pos;
    std::fprintf(stderr, "cabin: distance %.1f, pivot - root %.1f, camera - root %.1f, pitch %.2f deg\n", w.cameraDistance(),
                 w.cameraPivot().z - root.z, w.camera().position.z - root.z, glm::degrees(w.camera().pitch));
    EXPECT_NEAR(w.cameraDistance(), 948.17f, 1.0f) << "the cabin volume's distance (tru.exe 948.2)";
    EXPECT_NEAR(w.cameraPivot().z - root.z, 365.0f, 12.0f) << "the pivot 94.82 lower (tru.exe 347..365)";
    // Turned round to face her the cabin pulls the camera in (tru.exe: to 105..125, and Lara is no longer drawn); the
    // view stays on the pivot (ours looked down 45..62 deg at the floor there).
    EXPECT_FALSE(w.cameraHidesLara());
    game::Actions turn;
    turn.look.x = 0.43f;
    for (int i = 0; i < 8 * 60; ++i) w.tick(turn);
    {
        const glm::vec3 look = w.camera().target - w.camera().position;
        EXPECT_LT(glm::distance(w.camera().position, w.cameraPivot()), 130.0f) << "pulled in by the cabin";
        EXPECT_TRUE(w.cameraHidesLara()) << "not drawn this near";
        EXPECT_GT(glm::degrees(std::asin(look.z / glm::length(look))), -12.0f) << "view pitch";
    }
    // Left alone it stays there in tru.exe (Wine walkout1: still 106.6 a minute later, until she moves), and in ours with
    // the camera assist off, a World's default.
    for (int i = 0; i < 4 * 60; ++i) w.tick({});
    EXPECT_TRUE(w.cameraHidesLara()) << "tru.exe's rule: it stays";
    haveLast = false;
    // And back out to the stern: the distance and the pivot ease back.
    back = true;
    ASSERT_TRUE(walk({-20300, -3776, 0}, "down the aisle")) << w.player().state().pos.x << " " << w.player().state().pos.y;
    ASSERT_TRUE(walk({-19300, -3800, 0}, "out of the door")) << w.player().state().pos.x << " " << w.player().state().pos.y;
    for (int i = 0; i < 8 * 60; ++i) ASSERT_TRUE(step(nullptr, "back on the deck", i));
    EXPECT_FALSE(w.script().find(1798)->inside);
    EXPECT_NEAR(w.cameraDistance(), 1422.25f, 1.0f);
    EXPECT_NEAR(w.cameraPivot().z - w.player().state().pos.z, 457.0f, 12.0f) << "tru.exe 451..457";
    // In again, the camera turned to face her again.
    for (const glm::vec3 to : {glm::vec3(-19600, -3800, 0), glm::vec3(-20300, -3776, 0), glm::vec3(-21350, -3776, 0)})
        for (int i = 0; i < 8 * 60 && glm::distance(glm::vec2(w.player().state().pos), glm::vec2(to)) > 60.0f; ++i) step(&to, "in again", i);
    for (int i = 0; i < 16 * 60 && !w.cameraHidesLara(); ++i) w.tick(turn);
    ASSERT_TRUE(w.cameraHidesLara());
    // With the assist (ou-game's default, config game.camera "assisted") it turns back behind her by itself, a second after
    // the last look input: no snap, Lara drawn again, the distance back at the volume's.
    w.setCameraAssist(true);
    for (int i = 0; i < 5 * 60; ++i) {
        const glm::vec3 was = w.camera().position;
        const float yaw = w.camera().yaw;
        w.tick({});
        ASSERT_LT(glm::distance(w.camera().position, was), 100.0f) << "assist tick " << i; // the distance returns at up to 79 a tick
        ASSERT_LT(std::abs(std::remainder(w.camera().yaw - yaw, 6.2831853f)), 0.05f) << "assist tick " << i;
    }
    EXPECT_FALSE(w.cameraHidesLara());
    EXPECT_NEAR(w.cameraDistance(), 948.17f, 1.0f) << "back at the volume's distance";
    EXPECT_LT(std::abs(std::remainder(w.camera().yaw - w.player().state().yaw, 6.2831853f)), 0.1f) << "behind her";
}

// The camera assist (ou-game's default, config game.camera) where it has nothing to gain: she stands across the yacht
// cabin's aisle, a side wall close in front of her and the other close behind, the camera in front of her and held
// under 300 by the wall. Behind her is no better, so the assist must leave the camera alone: no turn, no hunting
// between the two walls, no restart every second. (Its first version turned behind her whatever was there; where
// behind her is free it turns once: StreamReal.CameraInTheYachtCabin.)
TEST(StreamReal, CameraAssistLeavesABlockedCameraAlone) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l1_seatop", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    w.startChapter(1);
    w.setCameraAssist(true);
    for (int i = 0; i < 180; ++i) w.tick({});
    for (const glm::vec3 to : {glm::vec3(-19600, -3800, 0), glm::vec3(-20300, -3776, 0), glm::vec3(-21000, -3776, 0)})
        for (int i = 0; i < 8 * 60 && glm::distance(glm::vec2(w.player().state().pos), glm::vec2(to)) > 60.0f; ++i) {
            const glm::vec3 p = w.player().state().pos;
            const glm::vec2 d = glm::normalize(glm::vec2(to.x - p.x, to.y - p.y));
            const float yaw = w.camera().yaw;
            game::Actions a;
            a.move = {d.x * std::sin(yaw) - d.y * std::cos(yaw), d.x * std::cos(yaw) + d.y * std::sin(yaw)};
            w.tick(a);
        }
    ASSERT_TRUE(w.script().find(1798)->inside) << "in the cabin";
    for (int i = 0; i < 120; ++i) w.tick({}); // she stops
    const auto off = [&] { return std::remainder(w.camera().yaw - w.player().state().yaw, 6.2831853f); };
    // Standing where she is, facing `yawDeg`, the camera in front of her; then `seconds` at rest. Returns the largest
    // turn of the camera round her from where it rested after the first second, and counts its changes of direction.
    const auto rest = [&](float yawDeg, int seconds, int& reversals) {
        game::PlayerState st = w.player().state();
        st.yaw = glm::radians(yawDeg);
        w.restore(st, st.yaw + 3.1415927f, game::CameraState{}.pitch);
        for (int i = 0; i < 50; ++i) w.tick({}); // the wall pulls it in
        const float from = off();
        float turned = 0, last = from, way = 0;
        reversals = 0;
        for (int i = 0; i < seconds * 60; ++i) {
            w.tick({});
            const float step = std::remainder(off() - last, 6.2831853f);
            if (std::abs(step) > 0.002f) {
                if (way * step < 0) ++reversals;
                way = step;
            }
            last = off(), turned = std::max(turned, std::abs(std::remainder(last - from, 6.2831853f)));
        }
        return turned;
    };
    int reversals = 0;
    const float across = rest(90, 10, reversals);
    std::fprintf(stderr, "across the aisle: distance %.1f, turned %.3f rad, reversals %d\n", w.cameraDistance(), across, reversals);
    EXPECT_LT(w.cameraDistance(), 299.0f) << "held by the side wall";
    EXPECT_LT(across, 0.05f) << "nothing to gain behind her: the camera stays";
    EXPECT_EQ(reversals, 0);
}

// A floating object's frame now: its intro frame, displacement and loose body motion (identity at rest).
static glm::mat4 yachtFrame(const game::World& w, int32_t uid) {
    const auto* o = w.script().find(uid);
    if (!o) return glm::mat4(1);
    glm::mat4 m = glm::translate(glm::mat4(1), o->pos + o->offset);
    m = glm::rotate(glm::rotate(glm::rotate(m, o->rot.x, {1, 0, 0}), o->rot.y, {0, 1, 0}), o->rot.z, {0, 0, 1});
    return m * o->body;
}

// User report (0.49.0 candidate): the yacht floated in the air instead of riding the waves. tru.exe 1.1 under Wine
// (2026-11-15, section instance +0x20 / +0x30 sampled every 100 ms for 30 / 20 s): ms_uo_yacht floats (0x6AD070 WaterVolume_UpdateContents: its six
// 70 % buoyancy spheres in a volume with waves enable its body, then buoy it at the waves over each). l1_seatop: the
// origin heaves between the volume top - 320 and - 72 (mean - 201), rolls 3.9 / pitches 2.2 degrees at most;
// l2_cliffclimb: top - 379 .. - 52 (mean - 218), 3.3 / 3.7 degrees. Lara rides the deck, dry. Here: the same order of
// heave and tilt, the mean waterline within 60 units of the original's, the deck dry with her on it.
TEST(StreamReal, YachtsFloatOnTheWaves) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    struct Case { int chapter; int32_t yacht; int volume; float mean; };
    for (const Case c : {Case{1, 998, 1851, -201.1f}, Case{2, 2566, 2563, -218.3f}}) {
        w.startChapter(c.chapter);
        for (int i = 0; i < 20 * 60; ++i) w.tick({}); // settled from its intro frame
        const collision::Markup* sea = nullptr;
        for (const auto& m : w.collision().markup)
            if (m.type == 10 && m.id == c.volume) sea = &m;
        ASSERT_NE(sea, nullptr) << c.chapter;
        const float top = sea->points[1].z;
        std::vector<float> zs;
        float tilt = 0, ride = 0, lateYaw = 0; // lateYaw: 10 s before the end
        const auto frame = [&] {
            const auto* o = w.script().find(c.yacht);
            EXPECT_TRUE(o && o->loose) << "ch" << c.chapter << ": the yacht floats";
            return yachtFrame(w, c.yacht);
        };
        const glm::vec3 deck = glm::vec3(glm::inverse(frame()) * glm::vec4(w.player().state().pos, 1));
        for (int i = 0; i < 30 * 60; ++i) {
            w.tick({});
            const glm::mat4 f = frame();
            zs.push_back(f[3].z - top);
            tilt = std::max(tilt, glm::degrees(std::acos(std::clamp(f[2].z, -1.0f, 1.0f))));
            if (i == 20 * 60) lateYaw = std::atan2(f[0].y, f[0].x);
            const auto& s = w.player().state();
            EXPECT_LT(s.water, 0) << "ch" << c.chapter << " tick " << i << ": dry on the deck";
            ride = std::max(ride, glm::distance(glm::vec3(f * glm::vec4(deck, 1)), s.pos));
        }
        const auto [lo, hi] = std::ranges::minmax(zs);
        float mean = 0;
        for (const float z : zs) mean += z / float(zs.size());
        const glm::mat4 f = frame();
        const auto* o = w.script().find(c.yacht);
        std::fprintf(stderr, "ch%d yacht at %.1f %.1f %.1f yaw %.1f (intro %.1f %.1f %.1f yaw %.1f), origin - top: %.1f .. %.1f mean %.1f, tilt %.2f deg, "
                     "Lara off her deck spot %.1f\n", c.chapter, f[3].x, f[3].y, f[3].z, glm::degrees(std::atan2(f[0].y, f[0].x)), o->pos.x, o->pos.y,
                     o->pos.z, glm::degrees(o->rot.z), lo, hi, mean, tilt, ride);
        for (const auto& l : w.script().objects())
            if (l.loose) std::fprintf(stderr, "ch%d loose: %d %s\n", c.chapter, l.uid, l.name.c_str());
        const float drift = glm::length(glm::vec2(f[3]) - glm::vec2(o->pos));
        const float yaw = std::atan2(f[0].y, f[0].x), turn = std::abs(std::remainder(yaw - o->rot.z, 6.2831853f));
        // Wine: ch1 ~320 units / 12 degrees after the splash-down, then within ~5 units and 0.7 degrees a minute; ch2 3 / 2.
        EXPECT_LT(drift, c.chapter == 1 ? 400.0f : 300.0f) << "ch" << c.chapter << ": drifts about as little as the original's";
        EXPECT_LT(glm::degrees(turn), c.chapter == 1 ? 15.0f : 20.0f) << "ch" << c.chapter << ": turns about as little";
        EXPECT_LT(glm::degrees(std::abs(std::remainder(yaw - lateYaw, 6.2831853f))), 3.0f) << "ch" << c.chapter << ": its heading settles";
        EXPECT_GT(hi - lo, 150.0f) << "ch" << c.chapter << ": heaves with the swell";
        EXPECT_LT(hi - lo, 450.0f) << "ch" << c.chapter;
        EXPECT_NEAR(mean, c.mean, 60.0f) << "ch" << c.chapter << ": sits at the original's waterline";
        EXPECT_GT(tilt, 0.5f) << "ch" << c.chapter << ": rolls / pitches on the waves";
        EXPECT_LT(tilt, 8.0f) << "ch" << c.chapter;
        EXPECT_LT(ride, 40.0f) << "ch" << c.chapter << ": she rides the deck";
    }
}

namespace {
// Heave of a floating yacht's origin over the volume top, per tick, and what bounces in it.
struct Heave {
    std::vector<float> z, drawn; // origin - top; the sim's surface (game::surfaceHeight) there
    float tilt = 0;              // degrees from upright, most
    int wetTicks = 0;            // ticks Lara counted as in water (after the first second)
    // 0.4 .. 2 Hz RMS of z[a, b): the hull's own heave / roll ringing (~0.8 Hz), above the sea waves (0.05 .. 0.32 Hz)
    float band(size_t a, size_t b) const {
        const size_t n = b - a;
        double mean = 0;
        for (size_t i = a; i < b; ++i) mean += z[i] / double(n);
        double power = 0;
        for (size_t k = 1; k < n / 2; ++k) {
            const double f = double(k) * 60.0 / double(n);
            if (f < 0.4 || f >= 2.0) continue;
            double re = 0, im = 0;
            for (size_t i = a; i < b; ++i) {
                const double ph = 2 * 3.14159265358979 * double(k) * double(i - a) / double(n);
                re += (z[i] - mean) * std::cos(ph), im -= (z[i] - mean) * std::sin(ph);
            }
            power += 2 * (re * re + im * im);
        }
        return float(std::sqrt(power) / double(n));
    }
    float maxSpeed() const { // units / s
        float m = 0;
        for (size_t i = 1; i < z.size(); ++i) m = std::max(m, std::abs(z[i] - z[i - 1]) * 60.0f);
        return m;
    }
    float maxJerk() const { // change of the vertical speed in one tick, units / s
        float m = 0;
        for (size_t i = 2; i < z.size(); ++i) m = std::max(m, std::abs(z[i] - 2 * z[i - 1] + z[i - 2]) * 60.0f);
        return m;
    }
};
Heave traceYacht(game::World& w, int32_t yacht, int volume, int ticks) {
    Heave h;
    for (int i = 0; i < ticks; ++i) {
        w.tick({});
        const collision::Markup* sea = nullptr; // per tick: a collision rebuild (unit stream) moves the markup
        for (const auto& m : w.collision().markup)
            if (m.type == 10 && m.id == volume) sea = &m;
        if (!sea) return h;
        const glm::mat4 f = yachtFrame(w, yacht);
        h.z.push_back(f[3].z - sea->points[1].z);
        h.drawn.push_back(game::surfaceHeight(*sea, glm::vec2(f[3]), double(w.ticks()) * game::kTickSeconds));
        h.tilt = std::max(h.tilt, glm::degrees(std::acos(std::clamp(f[2].z, -1.0f, 1.0f))));
        if (i >= 60 && w.player().state().water >= 0) ++h.wetTicks;
    }
    return h;
}
} // namespace

// User report (0.49.1): the floating yacht bounces. tru.exe 1.1 under Wine (2026-11-15, the section instance sampled
// every frame; openunderworld-work/yb): l1_seatop's yacht heaves 239 units peak to peak in 40 s (l2_cliffclimb 339),
// 0.62 (0.78) x the sin sea waves at its origin, corr 0.989 (0.956); 0.4 .. 2 Hz RMS 4.2 (13.3), 31 in the first 10 s
// after a load with it already afloat; vertical speed at most 151 (209 later). Ours bounced on every state-less start
// (chapter starts, unit loads, saves without physics state such as the user's chapter-1 slot): from its intro pose
// (ch1 54 over the top) it fell ~400 at up to 1000 units / s and rang at 0.8 Hz with +-6 degrees of roll for seconds
// (0.4 .. 2 Hz RMS 43 / 37 in the first 10 s). Now it starts at its buoyant rest, with the record's damping.
TEST(StreamReal, YachtsSettleAfloatWithoutBouncing) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto world = [&] {
        auto w = std::make_unique<game::World>([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom",
                                               game::loadLaraAnims(bf));
        w->script().setBigfile(&bf);
        w->enemies().setBigfile(&bf);
        return w;
    };
    struct Case { int chapter; int32_t yacht; int volume; float p2p; };
    for (const Case c : {Case{1, 998, 1851, 239.2f}, Case{2, 2566, 2563, 339.4f}}) {
        auto w = world();
        w->startChapter(c.chapter);
        auto stateless = save::capture(*w); // as an older save: no object / physics state
        stateless.objects = nullptr;
        const Heave started = traceYacht(*w, c.yacht, c.volume, 40 * 60);
        auto l = world();
        save::apply(save::parse(save::serialize(stateless)), *l);
        const Heave loaded = traceYacht(*l, c.yacht, c.volume, 40 * 60);
        for (const auto& [flow, h] : {std::pair<const char*, const Heave*>{"chapter start", &started}, {"state-less load", &loaded}}) {
            ASSERT_EQ(h->z.size(), 2400u) << "ch" << c.chapter << " " << flow;
            const auto [lo, hi] = std::minmax_element(h->z.begin() + 600, h->z.end());
            const float first = h->band(0, 600), later = h->band(600, 2400);
            std::fprintf(stderr, "ch%d %s: heave %.1f .. %.1f, 0.4-2 Hz RMS %.1f / %.1f, speed max %.0f, jerk max %.1f, tilt %.1f\n", c.chapter,
                         flow, *lo, *hi, first, later, h->maxSpeed(), h->maxJerk(), h->tilt);
            EXPECT_LT(first, 20.0f) << "ch" << c.chapter << " " << flow << ": no splash-down ringing";
            EXPECT_LT(later, 18.0f) << "ch" << c.chapter << " " << flow;
            EXPECT_LT(h->maxSpeed(), 250.0f) << "ch" << c.chapter << " " << flow << ": no fall from the intro pose";
            EXPECT_LT(h->maxJerk(), 15.0f) << "ch" << c.chapter << " " << flow << ": no vertical speed spikes";
            EXPECT_NEAR(*hi - *lo, c.p2p, 0.25f * c.p2p) << "ch" << c.chapter << " " << flow << ": heaves as the original";
            EXPECT_LT(h->tilt, 8.0f) << "ch" << c.chapter << " " << flow;
        }
    }
}

// OU-WAT-006: the drawn FFT swell (render::ocean::Swell) in the sim's sea must not move the mean sea. tru.exe's sea is
// its four sin waves alone (0x69DA80 Water_GetWaveHeight; [O Wine 2026-11-16, 60 s treading at two l2_cliffclimb points: the wave surface
// mean 254.6 / 247.6 under the volume top, exact 250 = sum of heights]); with the swell's old -0.5 sigma centring the
// played sea sat ~70 units lower. Here l2_cliffclimb's waves (GAMEPLAY.md "Sea waves") without game data: over 600 s at
// the yacht and on a 9 x 9 grid the swell before the crest clip is centred on the waves (within 2 units); the clip at
// the rest plane (the original's crest bound, kept: tru.exe's sea never rises over the top, shores and decks stay dry)
// takes off the crests that reach it, ~5 units of mean (6 % of samples), so the played sea is within 6 of tru.exe's.
TEST(World, SwellKeepsTheTruSeaMean) {
    collision::Markup sea;
    sea.type = 10;
    sea.points.assign(13, glm::vec3(0));
    sea.points[1] = glm::vec3(0, 0, 108.0f);
    const float kx[4] = {1e-4f, 5e-4f, -14e-4f, -16e-4f}, ky[4] = {3e-4f, 0, -14e-4f, 2e-4f}, height[4] = {100, 75, 50, 25},
                speed[4] = {0.7f, 1.0f, 0.7f, 0.3f};
    for (int i = 0; i < 4; ++i) sea.points[size_t(5 + i)] = glm::vec3(kx[i], ky[i], speed[i]), sea.points[size_t(9 + i)].x = height[i];
    std::vector<glm::vec2> at{{-34600.0f, -14670.0f}}; // the ch2 yacht
    for (int y = -4; y <= 4; ++y)
        for (int x = -4; x <= 4; ++x) at.push_back(glm::vec2(-34600.0f + 2000.0f * x, -14670.0f + 2000.0f * y));
    double waves = 0, unclipped = 0, swell = 0, highest = -1e9;
    size_t n = 0, clipped = 0;
    game::setSeaSwell([](const void* u, glm::vec2 p, double t) { return static_cast<const render::ocean::Swell*>(u)->height(p, t); },
                      &render::ocean::swell(render::ocean::kMaxN));
    struct Reset { ~Reset() { game::setSeaSwell(nullptr, nullptr); } } reset;
    for (size_t i = 0; i < at.size(); ++i)
        for (double t = 0; t < 600.0; t += i == 0 ? 1.0 / 60.0 : 0.5) {
            const float s = game::waterSurface(sea, at[i], t), h = 108.0f + game::waveHeight(sea, at[i], t);
            const float raw = h + render::ocean::swell(render::ocean::kMaxN).height(at[i], t);
            waves += h, unclipped += raw, swell += s, highest = std::max(highest, double(s)), clipped += raw > 108.0f, ++n;
        }
    waves /= double(n), unclipped /= double(n), swell /= double(n);
    std::fprintf(stderr, "l2 sea over %zu samples: waves mean %.1f, + swell %.1f unclipped (shift %.1f), %.1f as played (shift %.1f, clip %.1f %%), highest %.1f\n",
                 n, waves, unclipped, unclipped - waves, swell, swell - waves, 100.0 * double(clipped) / double(n), highest);
    EXPECT_NEAR(waves, 108.0 - 250.0, 15.0) << "the sum of the wave heights under the top";
    EXPECT_NEAR(unclipped, waves, 2.0) << "the swell is centred on tru.exe's sea";
    EXPECT_NEAR(swell, waves, 6.0) << "the played sea: only the crest bound lowers it";
    EXPECT_LE(highest, 108.0) << "the crest bound: never above the top";
}

// With Enhanced water's FFT ocean (the user's config) the drawn sea is tru.exe's waves plus the swell (RMS ~137
// units); the yacht floated on the waves alone, so its waterline wandered against the drawn water. With
// game::setSeaSwell (ou-game: render::ocean::Swell) the sim's sea is the drawn one: the yacht rides it and Lara on its
// deck stays dry.
TEST(StreamReal, YachtRidesTheDrawnSwell) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::setSeaSwell([](const void* u, glm::vec2 p, double t) { return static_cast<const render::ocean::Swell*>(u)->height(p, t); },
                      &render::ocean::swell(render::ocean::kMaxN));
    struct Reset { ~Reset() { game::setSeaSwell(nullptr, nullptr); } } reset;
    struct Case { int chapter; int32_t yacht; int volume; };
    for (const Case c : {Case{1, 998, 1851}, Case{2, 2566, 2563}}) {
        game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom", game::loadLaraAnims(bf));
        w.script().setBigfile(&bf);
        w.enemies().setBigfile(&bf);
        w.startChapter(c.chapter);
        const Heave h = traceYacht(w, c.yacht, c.volume, 40 * 60);
        ASSERT_EQ(h.z.size(), 2400u) << c.chapter;
        double sz = 0, sd = 0, szz = 0, sdd = 0, szd = 0;
        const double n = 1800;
        for (size_t i = 600; i < 2400; ++i)
            sz += h.z[i], sd += h.drawn[i], szz += double(h.z[i]) * h.z[i], sdd += double(h.drawn[i]) * h.drawn[i], szd += double(h.z[i]) * h.drawn[i];
        const double corr = (szd - sz * sd / n) / std::sqrt((szz - sz * sz / n) * (sdd - sd * sd / n));
        const auto [lo, hi] = std::minmax_element(h.z.begin() + 600, h.z.end());
        std::fprintf(stderr, "ch%d with the swell: heave %.1f .. %.1f mean %.1f (sea mean %.1f), corr %.3f, jerk max %.1f, Lara wet %d ticks\n",
                     c.chapter, *lo, *hi, sz / n, sd / n, corr, h.maxJerk(), h.wetTicks);
        EXPECT_GT(corr, 0.9) << "ch" << c.chapter << ": rides the drawn sea";
        EXPECT_LT(h.maxJerk(), 40.0f) << "ch" << c.chapter;
        EXPECT_LE(h.wetTicks, c.chapter == 1 ? 12 : 0) << "ch" << c.chapter << ": dry on the deck (ch1: her sea ticks before 997)";
    }
}

// User report (v0.31.0): the follow camera stopped against objects. On l2_cliffclimb's yacht deck (the user's
// chapter-2 save spot) a held look turn froze: ms_uo_yacht (oflags 0x900004FE, bit 2: the camera collides with it)
// pulled the turned point in and the collider's swing (0x5EC8F0 CameraCollider_SearchSwing) swung it straight back each tick. tru.exe turns it
// with the plain pull-in only (0x600710 LaraCameraRewrite_Follow with 0x5FFB00 LaraCamera_ApplyForcesAndDistance's look flag). [O] Wine, same spot, mouse turn: full circles,
// ~845..1130 from the pivot across the cabin side (azimuth ~140..-100 deg), 1264.2 elsewhere.
TEST(StreamReal, YachtCameraTurnsRoundTheCabin) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    w.startChapter(2);
    for (int i = 0; i < 60; ++i) w.tick({});
    auto s = w.player().state();
    s.pos = glm::vec3(-34612.0f, -14793.3f, 83.2f), s.yaw = glm::radians(44.6f);
    w.restore(s, w.camera().yaw, w.camera().pitch);
    for (int i = 0; i < 60; ++i) w.tick({});
    game::Actions look;
    look.look = {1.0f, 0.0f};
    std::set<int> bins;
    float lo = 1e9f, hi = 0;
    float turned = 0, last = w.camera().yaw;
    for (int i = 0; i < 420; ++i) {
        w.tick(look);
        const auto& c = w.camera();
        const glm::vec2 off = glm::vec2(c.position) - glm::vec2(w.player().state().pos);
        bins.insert(int(std::floor((std::atan2(off.y, off.x) + 3.1415927f) / 0.34906585f)));
        const float d = glm::distance(c.position, w.cameraPivot()); // tru.exe +0x1D4 (the deck's look point sits 79 under it)
        lo = std::min(lo, d), hi = std::max(hi, d);
        turned += std::remainder(c.yaw - last, 6.2831853f), last = c.yaw;
    }
    EXPECT_GT(turned, 6.2831853f) << "a full turn";
    EXPECT_GE(bins.size(), 18u) << "every 20 deg sector";
    // Re-measured 2026-11-19 (Wine, `w2/DeckCam6/spin-deck2.txt`, Lara on the deck inside camera trigger volume 3852): a
    // mouse turn circles four times at 948.2, pulled in to 879.9..905.2 behind the cabin (azimuth 135..146 / -165 deg).
    // The older note's "1264.2 elsewhere" was taken outside the volume (OU-CAM-005).
    EXPECT_NEAR(hi, 948.17f, 1.0f) << "full distance off the cabin (the deck's trigger volume)";
    EXPECT_GT(lo, 800.0f);
    EXPECT_LT(lo, 940.0f) << "the cabin still pulls it in";
}

// User report (v0.11.0): the ch2 yacht still sat in the sea. The sim's waves were right, but (1) the sea program got
// no waves: l2_cliffclimb's sea is part of one terrain mesh (radius ~176000) centred outside the sea box, and
// fillWaves picked volumes by the mesh centre, so the drawn sea stayed at its static 107.8, above the 71..87 deck; (2)
// the under-water look took any volume whose box held Lara (the deck is under the box top 108) and its flat top. Both
// flows: `--chapter 2` and loading a save taken there. The DRAWN surface (sea vertices lowered by the VS waves) stays
// under the deck at every phase, and the camera sees no water.
TEST(StreamReal, YachtRenderedSeaBelowDeck) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto scene = formats::loadLevelScene(bf, "pc-w\\l2_cliffclimb.drm");
    std::unordered_map<uint32_t, const scene::Material*> materials;
    for (const auto& m : scene.materials) materials[m.id] = &m;
    const auto check = [&](const game::World& w, const char* flow) {
        const auto& s = w.player().state();
        const double t0 = double(w.ticks()) * game::kTickSeconds;
        EXPECT_FALSE(game::eyeWater(w, w.camera().position, t0)) << flow << ": no water look on the deck";
        std::vector<render::WaterVolume> vols; // as ou-game builds them
        std::vector<const collision::Markup*> volMarkup;
        for (const auto& m : w.collision().markup)
            if (m.type == 10 && m.points.size() >= 2) {
                auto& v = vols.emplace_back(render::WaterVolume{{m.points[0].x, m.points[0].y, m.points[0].z},
                                                                {m.points[1].x, m.points[1].y, m.points[1].z}});
                const auto r = game::waveRegisters(m, t0);
                for (int i = 0; i < 4; ++i)
                    for (int k = 0; k < 4; ++k) v.waves[i][k] = r[size_t(i)][k];
                volMarkup.push_back(&m);
            }
        size_t seas = 0;
        for (const auto& mesh : scene.meshes) {
            const glm::mat4 model = glm::make_mat4(mesh.transform);
            if (std::isnan(render::original::reflectionPlaneZ(mesh, model, materials))) continue;
            float lowest = 1e9f; // the drawn sea's static height near the yacht
            for (const auto& sub : mesh.submeshes)
                if (materials.contains(sub.materialId) && render::original::reflectionSamplers(*materials[sub.materialId]))
                    for (uint32_t i = sub.firstIndex; i < sub.firstIndex + sub.indexCount; ++i) {
                        const vec3 p = vec3(model * glm::vec4(glm::make_vec3(mesh.vertices[mesh.indices[i]].position), 1));
                        if (glm::length(glm::vec2(p - s.pos)) < 5000) lowest = std::min(lowest, p.z);
                    }
            if (lowest > 1e8f) continue;
            ++seas;
            const glm::vec4 sphere = render::original::boundingSphere(mesh.vertices, model);
            render::sm3::ObjectBlock ob{};
            render::original::fillWaves(ob, vols, vec3(sphere), sphere.w);
            ASSERT_NE(ob.waves[3][0], 0.0f) << flow << ": the sea program gets the waves";
            const collision::Markup* sea = nullptr;
            for (size_t k = 0; k < vols.size(); ++k)
                if (std::memcmp(vols[k].waves, ob.waves, sizeof ob.waves) == 0) sea = volMarkup[k];
            ASSERT_NE(sea, nullptr);
            for (double t = 0; t < 628.4; t += 0.05) { // the VS: z -= sum c63 (1 - sin(x c60 + y c61 + c62))
                const auto r = game::waveRegisters(*sea, t);
                float z = lowest;
                for (int i = 0; i < 4; ++i) z -= r[3][i] * (1 - std::sin(s.pos.x * r[0][i] + s.pos.y * r[1][i] + r[2][i]));
                ASSERT_LT(z, s.pos.z - 10) << flow << " drawn sea under the deck at t " << t;
            }
        }
        EXPECT_GE(seas, 1u) << flow;
    };
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    w.startChapter(2);
    for (int i = 0; i < 120; ++i) w.tick({});
    ASSERT_EQ(w.currentUnit().data.name, "l2_cliffclimb");
    check(w, "--chapter 2");
    const auto bytes = save::serialize(save::capture(w));
    game::World l([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom", game::loadLaraAnims(bf));
    l.script().setBigfile(&bf);
    l.enemies().setBigfile(&bf);
    save::apply(save::parse(bytes), l);
    for (int i = 0; i < 60; ++i) l.tick({});
    EXPECT_LT(l.player().state().water, 0);
    check(l, "loaded save");
    auto swim = l.player().state(); // in the sea beside the yacht the camera does see water
    swim.pos = vec3(-31000, -10000, -500);
    l.restore(swim, l.camera().yaw, l.camera().pitch);
    for (int i = 0; i < 120; ++i) l.tick({});
    EXPECT_TRUE(game::eyeWater(l, l.camera().position, double(l.ticks()) * game::kTickSeconds));
}

// The original's chapter starts (GAMEPLAY.md "Chapter starts"): startChapter Sends messagechannel 2 id = chapter, the
// start unit's script enters state 1 and activates its intro cinematic; after the stream (skipped here) World places
// Lara / the bikes at the header tails and sends cinematic event 1, whose handler mounts her (larabase 52).
TEST(StreamReal, ChapterStartIntros) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    std::vector<std::string> played;
    w.onCinematic = [&](const std::string& n, bool) { played.push_back(n); };
    const auto start = [&](int c, int ticks) {
        played.clear();
        w.startChapter(c);
        for (int i = 0; i < ticks; ++i) w.tick({});
        EXPECT_TRUE(w.script().failures().empty()) << c << testing::PrintToString(w.script().failures());
        for (const auto& p : played) std::fprintf(stderr, "ch%d played %s\n", c, p.c_str());
        const auto& s = w.player().state();
        std::fprintf(stderr, "ch%d: unit %s pos %.1f %.1f %.1f state %s clip %s water %d played %zu\n", c, w.currentUnit().data.name.c_str(),
                     s.pos.x, s.pos.y, s.pos.z, std::string(game::stateName(s.state)).c_str(), s.clip.c_str(), s.water, played.size());
    };
    start(4, 60); // l4_trailstart: 180_mex_intro, then riding bike 5482
    EXPECT_EQ(played, std::vector<std::string>{"180_mex_intro"});
    ASSERT_TRUE(w.ridden());
    EXPECT_EQ(w.ridden()->uid, 5482);
    EXPECT_EQ(w.player().state().state, game::State::Vehicle);
    start(5, 90); // l5_startsnow: 230_val_intro, 0.6 s later riding l5_valgrind_tunnel's 7229
    EXPECT_EQ(played, std::vector<std::string>{"230_val_intro"});
    ASSERT_TRUE(w.ridden());
    EXPECT_EQ(w.ridden()->uid, 7229);
    EXPECT_EQ(w.currentUnit().data.name, "l5_valgrind_tunnel");
    start(7, 120); // l7_thin_ice: 275_hel_explosion leaves her swimming under the ice in l7_arctic_sea
    EXPECT_EQ(played, std::vector<std::string>{"275_hel_explosion"});
    EXPECT_FALSE(w.ridden());
    EXPECT_EQ(w.currentUnit().data.name, "l7_arctic_sea");
    EXPECT_GE(w.player().state().water, 0);
    EXPECT_EQ(w.player().state().state, game::State::SwimUnder);
    start(2, 60); // l2_cliffclimb: 080_tha_yacht leaves her standing on the yacht
    EXPECT_EQ(played, std::vector<std::string>{"080_tha_yacht"});
    EXPECT_EQ(w.player().state().water, -1);
    EXPECT_EQ(w.player().state().state, game::State::Idle);
    start(3, 60); // l3_caverns_start: 120_man_vault's tail is over no loaded floor; she stays on the cavern stairs
    EXPECT_EQ(played, std::vector<std::string>{"120_man_vault"});
    EXPECT_LT(glm::distance(w.player().state().pos, w.currentUnit().data.spawn->pos), 200.0f);
    // l6_ship_exterior: 260_ship_intro ends in the boat, cinematic object 7652 (+140) warps her onto the deck, standing;
    // its end handler requests the autosave (uisavemenu 5) and fades in.
    const uint32_t saves = w.autosaveRequests();
    start(6, 60);
    EXPECT_EQ(played, std::vector<std::string>{"260_ship_intro"});
    EXPECT_LT(glm::distance(w.player().state().pos, vec3(5006.0f, 21948.7f, 5386.2f)), 50.0f);
    EXPECT_EQ(w.player().state().water, -1);
    EXPECT_EQ(w.player().state().clip, "ng_idle");
    EXPECT_EQ(w.autosaveRequests(), saves + 1);
    EXPECT_EQ(w.script().screenFade(), 0.0f);
    // l1_seatop: 030_med_yacht ends in the sea; 997 fn 5 then puts her on ms_uo_yacht's stern (uberobjectbase 2 anchor
    // at HInfo marker 13 -> instance 26), standing on the deck. The yacht floats (StreamReal.YachtsFloatOnTheWaves):
    // the marker rides it, near its intro place (-18829.5, -3621.6, 2025.6).
    start(1, 30);
    EXPECT_EQ(played, std::vector<std::string>{"030_med_yacht"});
    std::fprintf(stderr, "ch1 stern: %.1f %.1f %.1f\n", w.player().state().pos.x, w.player().state().pos.y, w.player().state().pos.z);
    EXPECT_LT(glm::distance(glm::vec2(w.player().state().pos), glm::vec2(-18829.5f, -3621.6f)), 600.0f);
    EXPECT_EQ(w.player().state().water, -1);
    EXPECT_EQ(w.player().state().state, game::State::Idle);
    EXPECT_EQ(w.wetness().region[6], 0.0f); // dry on deck (her sea ticks are behind the black fade)
}

TEST(StreamReal, LegacyChapterStartHandsOffToTheTunnelOnce) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    std::vector<std::string> played;
    w.onCinematic = [&](const std::string& n, bool) { played.push_back(n); };
    // The old chapter shortcut saved the idle player intro, not the pending chapter-start message.
    auto slot = save::parse(withHeader(2, R"({"chapter":5,"unit":"l5_startsnow","ticks":6,"script":{},"checkpoint":null,
        "player":{"state":"idle","pos":[712.66687,12055.27246,-640.73303],"yaw":-1.613584}})"));
    save::apply(slot, w);
    for (int i = 0; i < 15; ++i) w.tick({});
    EXPECT_EQ(played, std::vector<std::string>{"230_val_intro"});
    save::apply(save::parse(save::serialize(save::capture(w))), w); // the pending mount must resume, not replay
    for (int i = 0; i < 60; ++i) w.tick({});
    ASSERT_TRUE(w.ridden());
    EXPECT_EQ(w.ridden()->uid, 7229);
    EXPECT_EQ(w.currentUnit().data.name, "l5_valgrind_tunnel");
    EXPECT_EQ(played.size(), 1u);

    slot.player.pos.x -= 500; // a live legacy save elsewhere in the same unit
    save::apply(slot, w);
    for (int i = 0; i < 60; ++i) w.tick({});
    EXPECT_EQ(w.currentUnit().data.name, "l5_startsnow");
    EXPECT_FALSE(w.ridden());
    EXPECT_EQ(played.size(), 1u);
}

// l1_seatop's cinematic_object 997 hides ms_uo_yacht 998 for 030_med_yacht (start handler, tru.exe: SetHidden(1) on its instanceref) and shows it again at
// the end: the cutscene's own co_yacht, 5340 units away, is the one on screen, not two yachts. `--cine` starts it the same way (World::beginCinematic).
TEST(StreamReal, LevelYachtIsHiddenWhileTheOpeningCutscenePlays) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto world = [&](const char* unit) {
        auto w = std::make_unique<game::World>([&](const std::string& n) { return game::loadUnitData(bf, n); }, unit, game::loadLaraAnims(bf));
        w->script().setBigfile(&bf);
        w->enemies().setBigfile(&bf);
        return w;
    };
    const auto hidden = [](game::World& w) {
        const auto* o = w.script().find(998);
        return o ? int(o->hidden) : -1;
    };
    auto w = world("l3_main_bedroom");
    int duringStream = -1;
    w->onCinematic = [&](const std::string& n, bool) { duringStream = n == "030_med_yacht" ? hidden(*w) : -1; };
    w->startChapter(1);
    for (int i = 0; i < 30; ++i) w->tick({});
    EXPECT_EQ(duringStream, 1);
    EXPECT_EQ(hidden(*w), 0); // shown again by the end handler
    auto c = world("l1_seatop");
    c->beginCinematic("030_med_yacht");
    EXPECT_EQ(hidden(*c), 1);
}

// User report: "Chapter 1 doesn't spawn Lara at the correct location, she just falls through emptiness". The chapter-1
// slot (LOAD GAME, written at the chapter start by an older build) held her falling at (-183404, -24577, 10386): on
// l1_cineseatop's set, outside l1_seatop's sea box. An airborne save resumes at its checkpoint (l1_seatop 1000, the
// stern), else its unit's spawn. Standing / riding saves keep their exact place. This build's own chapter-start
// autosave is taken as 030_med_yacht's tail has left her at the sea's static top: one tick in she is under it, in the
// entry from the air (SwimSplash; tru.exe starts S104 once her root is under the volume's +0x58 top, docs/GAMEPLAY.md
// "Water entry"). That save keeps its place, and 997 then puts her on the stern as in the unsaved game.
TEST(StreamReal, AirborneSaveResumesAtCheckpoint) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto world = [&] {
        auto w = std::make_unique<game::World>([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom",
                                               game::loadLaraAnims(bf));
        w->script().setBigfile(&bf);
        w->enemies().setBigfile(&bf);
        return w;
    };
    auto w = world();
    w->startChapter(1);
    for (int i = 0; i < 3; ++i) w->tick({});
    ASSERT_EQ(w->player().state().state, game::State::SwimSplash) << "the chapter-start autosave tick";
    const auto early = save::capture(*w);
    auto stale = early; // the user's slot: falling, out of the water
    stale.player.state = game::State::Fall;
    stale.player.pos = vec3(-183403.84f, -24577.49f, 10386.43f), stale.player.vel = vec3(0, 0, -429.3f);
    stale.waterUnit.clear(), stale.waterIndex = -1, stale.player.water = -1;
    stale.checkpoint = game::CheckpointRef{"l1_seatop", 1000};
    for (const auto& [sg, flow] : {std::pair<const save::SaveGame*, const char*>{&early, "chapter-start autosave"}, {&stale, "older build's slot"}}) {
        auto l = world();
        save::apply(save::parse(save::serialize(*sg)), *l);
        for (int i = 0; i < 120; ++i) l->tick({});
        const auto& s = l->player().state();
        EXPECT_EQ(l->currentUnit().data.name, "l1_seatop") << flow;
        EXPECT_LT(glm::distance(glm::vec2(s.pos), glm::vec2(-18717.0f, -3775.0f)), 300.0f) << flow << ": on the yacht";
        // The yacht floats (StreamReal.YachtsFloatOnTheWaves): its deck is flat at 281.3 in the yacht's own frame
        // (l1_ship_exterior's static deck: 1745.1 - 1463.8), wherever the waves have it now.
        EXPECT_NEAR((glm::inverse(yachtFrame(*l, 998)) * glm::vec4(s.pos, 1)).z, 281.3f, 2.0f) << flow << ": standing on the deck";
        EXPECT_EQ(s.state, game::State::Idle) << flow;
        EXPECT_EQ(s.water, -1) << flow;
    }
    for (int i = 0; i < 60; ++i) w->tick({}); // on the stern: a standing save keeps its place
    const vec3 at = w->player().state().pos;
    auto l = world();
    save::apply(save::capture(*w), *l);
    EXPECT_LT(glm::distance(l->player().state().pos, at), 1.0f);
}

TEST(StreamReal, ChapterOutfits) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom", game::loadLaraAnims(bf));
    EXPECT_EQ(w.outfit, "lara_casual");
    const char* expect[] = {"lara_casual", "lara_wetsuit_warm", "lara_jungle_a", "lara_casual", "lara_jungle_heavy",
                            "lara_snow_heavy", "lara_jungle_b", "lara_wetsuit_cold", "lara_wetsuit_cold"};
    for (int c = 0; c < int(game::kChapters.size()); ++c) {
        w.startChapter(c);
        EXPECT_EQ(w.outfit, expect[c]) << c;
        // On dry land the wetsuits hide the face mask and the stowed gear and keep the harness (original: 0xE03 | 2).
        if (w.outfit.starts_with("lara_wetsuit") && w.player().state().water < 0) EXPECT_EQ(w.laraHiddenGroups() & 7u, 3u) << c;
    }
    w.startChapter(4);
    const auto saved = save::capture(w);
    EXPECT_EQ(saved.outfit, "lara_jungle_heavy");
    auto other = saved;
    other.outfit = "lara_bikini"; // a saved outfit wins over the unit's
    save::apply(other, w);
    EXPECT_EQ(w.outfit, "lara_bikini");
    // The outfit's skeleton re-rigs the pose (same bone count, its own pivots).
    const auto drm = cdc::parseDrm(*bf.read("pc-w\\lara_wetsuit_warm.drm"));
    w.setOutfitRig(drm);
    EXPECT_EQ(w.anims().skeleton.bones.size(), 153u);
    EXPECT_EQ(w.pose(1).size(), 153u);
}

// Uber section state machines (the l3_chapel shadow pillars 4837) save and load mid-puzzle: the same states, no
// default-state events re-run, timers running on alike after the load.
TEST(StreamReal, UberStateSaveLoad) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    game::World w(load, "l3_chapel", anims);
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 300; ++i) w.tick({});
    const auto* sw = w.script().find(4819);
    ASSERT_TRUE(sw);
    w.script().call(4834, 54); // the dais plate pressed frees the switches (vt 60 -> modifiable 7 (1), OU-PZL-009)
    for (int i = 0; i < 30; ++i) w.tick({});
    placeToUse(w, 4819);
    game::Actions use;
    use.interact = true;
    for (int i = 0; i < 10; ++i) w.tick(use);
    for (int i = 0; i < 300; ++i) w.tick({});
    ASSERT_TRUE(w.uberState(4837));
    const auto moved = *w.uberState(4837);
    EXPECT_NE(moved, (std::vector<uint32_t>{0, 2, 1, 0, 0, 1})); // section 1 turned
    const auto bytes = save::serialize(save::capture(w));
    for (int i = 0; i < 20; ++i) w.tick({});
    const auto expect = w.serializeObjects();

    game::World fresh(load, "l3_chapel", anims);
    fresh.script().setBigfile(&bf);
    fresh.onCinematic = [](const std::string&, bool) {};
    save::apply(save::parse(bytes), fresh);
    for (int i = 0; i < 20; ++i) fresh.tick({});
    ASSERT_TRUE(fresh.uberState(4837));
    EXPECT_EQ(*fresh.uberState(4837), moved);
    EXPECT_EQ(fresh.serializeObjects(), expect); // timers, once-events and travel ran on alike
}

// Lever post 6695 runs slot 57 inside its "attached" handler (46). Count the
// actual VM dispatch across saves on either side of the hook's arrival.
TEST(StreamReal, GrappleContactPostsOnceAcrossLoad) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    const game::Spawn start{{61161, -42611, 4948}, glm::radians(-11.0f)};
    const auto input = game::InputScript::parse("0.1 looky 0.9\n1.1 looky 0\n1.2 grapple 1\n1.3 grapple 0\n");
    int contacts = 0;
    const auto observe = [&](int32_t, int32_t to, int16_t vt) {
        if (to == 6695 && vt == 57) ++contacts;
    };
    std::string flying, attached;
    {
        game::World w(load, "l4_trailstart", anims, start);
        w.script().setBigfile(&bf);
        w.script().onCall = observe;
        for (int t = 0; t <= 80; ++t) w.tick(input.at(t));
        ASSERT_EQ(w.player().state().state, game::State::GrappleThrow);
        ASSERT_EQ(w.player().state().grappleUid, 6695);
        EXPECT_EQ(w.player().state().grappleContact(), 0);
        EXPECT_FALSE(w.player().canPullGrapple());
        EXPECT_EQ(contacts, 0);
        flying = save::serialize(save::capture(w));
        game::Actions cancel;
        cancel.grapple = true;
        w.tick(cancel);
        for (int i = 0; i < 45; ++i) w.tick({});
        EXPECT_EQ(w.player().state().grappleUid, 0);
        EXPECT_EQ(contacts, 0);
    }
    {
        game::World w(load, "l4_trailstart", anims, start);
        w.script().setBigfile(&bf);
        save::apply(save::parse(flying), w);
        w.script().onCall = observe;
        for (int i = 0; i < 50 && !w.player().state().grappleContact(); ++i) {
            EXPECT_EQ(contacts, 0);
            w.tick({});
        }
        ASSERT_EQ(w.player().state().grappleContact(), 6695);
        EXPECT_EQ(contacts, 1);
        attached = save::serialize(save::capture(w));
    }
    game::World w(load, "l4_trailstart", anims, start);
    w.script().setBigfile(&bf);
    save::apply(save::parse(attached), w);
    w.script().onCall = observe;
    for (int i = 0; i < 60; ++i) w.tick({});
    EXPECT_EQ(w.player().state().grappleContact(), 6695);
    EXPECT_EQ(contacts, 1);
}

static void windowLeverAcrossLoad(bool jump) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    const game::Spawn start{{63640, -42767, 6530}, glm::radians(180.0f)};
    const auto input = game::InputScript::load(jump ? OU_SOURCE_DIR "/tests/replays/grapple_window_jump.txt"
                                                   : OU_SOURCE_DIR "/tests/replays/grapple_window.txt");
    game::StickRateFilter filter(game::moveStickRate(bf).value());
    game::World live(load, "l4_trailstart", anims, start);
    live.script().setBigfile(&bf);
    std::map<int, std::string> snapshots;
    const int release = jump ? 736 : 712, end = jump ? 1050 : 990;
    const std::set<int> extra = jump ? std::set<int>{747, 771, 785, 791, 862, 884} : std::set<int>{};
    struct Frame {
        game::Actions input;
        uint64_t hash;
        float gate, velocity;
    };
    std::vector<Frame> frames;
    for (int t = -80; t <= end; ++t) {
        auto a = input.at(uint64_t(t + 80));
        a.move = filter.step(a.move, 0.5f);
        live.tick(a);
        if (t < release - 3) continue;
        const auto* gate = live.uberJoint(6695, 1);
        ASSERT_TRUE(gate);
        frames.push_back({a, live.stateHash(), gate->x, gate->v});
        if (t < release || t == release + 91 || extra.contains(t)) snapshots.emplace(t, save::serialize(save::capture(live)));
        if (jump && t == 785) ASSERT_EQ(live.player().state().clip, "ledge_attach_bad");
    }
    if (jump) EXPECT_LT(live.player().state().pos.x, 63000);
    ASSERT_TRUE(live.uberJoint(6695, 0));
    ASSERT_TRUE(live.uberState(6695));
    ASSERT_EQ((*live.uberState(6695))[1], 0u);
    for (const auto& [tick, bytes] : snapshots) {
        SCOPED_TRACE(tick);
        game::World fresh(load, "l4_trailstart", anims, start);
        fresh.script().setBigfile(&bf);
        const auto slot = save::parse(bytes);
        save::apply(slot, fresh);
        ASSERT_TRUE(fresh.physics().lastRestoreApplied());
        // F5 keeps the moving gate. An airborne F5 resumes at the unit intro
        // until Lara reaches the first checkpoint. Check that separately.
        const bool airborne = (tick >= release - 2 && tick <= release - 1) || tick == 747 || tick == 771;
        if (airborne) {
            ASSERT_EQ(slot.player.state, game::State::Jump);
            EXPECT_FALSE(slot.checkpoint);
            EXPECT_EQ(fresh.player().state().state, game::State::Idle);
            EXPECT_LT(glm::distance(fresh.player().state().pos, vec3(37892.5f, -52059.1f, 1471.84f)), 1);
            EXPECT_EQ(fresh.player().state().grappleUid, 0);
        }
        std::vector<int> returns;
        int t = tick;
        fresh.script().onCall = [&](int32_t, int32_t to, int16_t vt) {
            if (to == 6695 && vt == 60) returns.push_back(t);
        };
        for (++t; t <= end; ++t) {
            const auto& frame = frames[size_t(t - (release - 3))];
            fresh.tick(frame.input);
            if (!airborne) ASSERT_EQ(fresh.stateHash(), frame.hash) << "after tick " << t;
            const auto* gate = fresh.uberJoint(6695, 1);
            ASSERT_TRUE(gate);
            ASSERT_EQ(gate->x, frame.gate) << t;
            ASSERT_EQ(gate->v, frame.velocity) << t;
            if (t == release + 92) EXPECT_LT(gate->v, 0);
        }
        EXPECT_FALSE(fresh.health().dead());
        EXPECT_EQ(returns, tick < release ? std::vector<int>{release} : std::vector<int>{});
        EXPECT_EQ(fresh.serializeObjects(), live.serializeObjects());
    }
}

TEST(StreamReal, WindowLeverDropAcrossLoad) { windowLeverAcrossLoad(false); }
TEST(StreamReal, WindowLeverJumpAcrossLoad) { windowLeverAcrossLoad(true); }

// GOG recordings from the bedroom floor and from the top of the debris. This
// starts at the two measured positions, so it only tests the door interaction.
TEST(StreamReal, BedroomGrappleHingeSaveLoad) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    const auto input = [](int t) {
        game::Actions a;
        a.grapple = t >= 8 && t < 15;
        a.interact = t >= 120 && t < 245;
        return a;
    };
    struct Pull {
        bool pile;
        int wait, crossing;
        float angle, distance; // 12 ticks after pressing Interact
    };
    for (const Pull p : {Pull{false, 0, 139, 1.350f, 11.918f}, Pull{true, 0, 138, 2.099f, 15.807f}, Pull{true, 648, 140, 2.191f, 11.973f}}) {
        SCOPED_TRACE(p.crossing);
        const game::Spawn start = p.pile ? game::Spawn{{-10395.49f, -11668.50f, 2396.42f}, glm::radians(13.677f)}
                                       : game::Spawn{{-8621.92f, -10956.28f, 1591.49f}, glm::radians(7.799f)};
        game::World w(load, "l3_main_bedroom", anims, start);
        w.script().setBigfile(&bf);
        w.onCinematic = [](const std::string&, bool) {};
        std::map<int, std::string> snapshots;
        int crossed = -1, detached = -1;
        for (int t = -80; t <= 260; ++t) {
            if (t == 119)
                for (int i = 0; i < p.wait; ++i) w.tick({});
            w.tick(input(t));
            const auto& s = w.player().state();
            const auto* hinge = w.uberJoint(4526, 0);
            const auto* rail = w.uberJoint(4526, 1);
            if (t == 119) {
                ASSERT_EQ(s.grappleContact(), 4526);
                ASSERT_TRUE(hinge && hinge->onRail() && rail);
                EXPECT_EQ(hinge->payload, 5);
                EXPECT_EQ(hinge->awakeFrames == 0, p.wait > 0);
                EXPECT_NEAR(hinge->hookArm.x, -21.4f, 0.5f);
                EXPECT_NEAR(hinge->x, -0.035f, 0.004f);
                EXPECT_LT(std::abs(rail->x), 2);
            }
            if (t == 121 && p.pile) {
                ASSERT_TRUE(hinge);
                EXPECT_NEAR(hinge->x, p.wait ? -0.035f : 0.0353f, 0.004f);
            }
            if (t == 132) {
                ASSERT_TRUE(hinge && rail);
                EXPECT_NEAR(hinge->x, p.angle, 0.05f);
                EXPECT_NEAR(rail->x, p.distance, 0.4f);
            }
            if (rail && rail->x > 31.605f && crossed < 0) crossed = t;
            if (t >= 120 && !s.grappleUid && detached < 0) detached = t;
            if (t == 119 || t == 128 || t == 140 || t == 148) snapshots.emplace(t, save::serialize(save::capture(w)));
        }
        EXPECT_EQ(crossed, p.crossing);
        EXPECT_EQ(detached, crossed + 5);
        ASSERT_TRUE(w.uberState(4526));
        EXPECT_EQ(w.uberState(4526)->at(1), 2u);
        EXPECT_FALSE(w.uberJoint(4526, 1));
        const auto result = w.serializeObjects();
        for (const auto& [tick, bytes] : snapshots) {
            SCOPED_TRACE(tick);
            game::World fresh(load, "l3_main_bedroom", anims, start);
            fresh.script().setBigfile(&bf);
            fresh.onCinematic = [](const std::string&, bool) {};
            save::apply(save::parse(bytes), fresh);
            ASSERT_TRUE(fresh.physics().lastRestoreApplied());
            for (int t = tick + 1; t <= 260; ++t) fresh.tick(input(t));
            EXPECT_EQ(fresh.serializeObjects(), result);
        }
    }
}

// Isolated GOG room, matched to the CP673 two-stroke capture. Use Q and E for
// all interactions. Saves exercise the controller and Jolt continuation.
TEST(StreamReal, SerpentPullSaveLoad) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    const auto start = game::Spawn{{-954.54f, -1866.51f, 24}, glm::radians(-121.219f)};
    game::World w(load, "l1_kraken_entrance", anims, start);
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    const auto input = [](int t) {
        game::Actions a;
        a.grapple = t >= 8 && t < 15;
        a.interact = (t >= 120 && t < 133) || (t >= 141 && t < 154);
        return a;
    };
    std::map<int, std::pair<std::string, float>> snapshots;
    float nextPosition = 0, nextVelocity = 0;
    int detached = -1, pressed = -1;
    for (int t = 0; t <= 300; ++t) {
        w.tick(input(t));
        const auto& s = w.player().state();
        if (t == 119) {
            ASSERT_EQ(s.grappleUid, 751);
            EXPECT_EQ(s.clip, "grapple_idle");
            // GOG at rest: the hook hits the ring surface, not the sight point ~100 units farther away.
            EXPECT_NEAR(s.ropeLength, 1947.045f, 3.0f);
            ASSERT_TRUE(w.uberJoint(751, 0));
            EXPECT_EQ(w.uberJoint(751, 0)->payload, 30);
            EXPECT_NEAR(w.uberJoint(751, 0)->x, -0.992f, 0.01f);
            ASSERT_TRUE(w.uberJoint(751, 2));
            EXPECT_NEAR(w.uberJoint(751, 2)->x, -0.0348f, 0.001f);
        }
        if (t == 126 || t == 155 || t == 167 || t == 169 || t == 191 || t == 223 || t == 232)
            snapshots[t] = {save::serialize(save::capture(w)), s.previousRope};
        if (t == 126) {
            ASSERT_EQ(s.blendWeights.size(), 6u);
            EXPECT_GT(s.blendWeights[3], 0.5f);
            EXPECT_EQ(s.stroke.ticks, 7);
        }
        if (t == 127) {
            const auto* rail = w.uberJoint(751, 0);
            ASSERT_TRUE(rail);
            nextPosition = rail->x;
            nextVelocity = rail->v;
        }
        if (t == 155) {
            ASSERT_TRUE(w.uberJoint(751, 0));
            EXPECT_NEAR(w.uberJoint(751, 0)->x, 21.58f, 0.05f);
            EXPECT_GT(w.uberJoint(751, 0)->v, 1.5f);
            EXPECT_EQ(s.stroke.ticks, 0);
        }
        if (t == 166 || t == 167) {
            ASSERT_TRUE(w.uberJoint(751, 0));
            EXPECT_NEAR(w.uberJoint(751, 0)->x, t == 166 ? 31.753f : 32.555f, 0.05f);
            ASSERT_EQ(s.grappleUid, 751);
        }
        if (t == 169 || t == 170) { EXPECT_EQ(w.uberJoint(751, 2) != nullptr, t == 169); }
        if (t == 223 || t == 224) { EXPECT_EQ(w.uberJoint(751, 0) != nullptr, t == 223); }
        if (t >= 120 && !s.grappleUid && detached < 0) detached = t;
        const auto* plate = w.script().find(752);
        if (plate && plate->joint && plate->joint->position < -45 && pressed < 0) pressed = t;
    }
    EXPECT_EQ(detached, 168);
    EXPECT_EQ(pressed, 242);
    ASSERT_EQ(w.lastPulled(), 751);
    ASSERT_TRUE(w.script().find(751)->loose);
    const auto end = w.serializeObjects();
    for (const auto& [tick, snapshot] : snapshots) {
        SCOPED_TRACE(tick);
        const auto& [bytes, previousRope] = snapshot;
        game::World fresh(load, "l1_kraken_entrance", anims, start);
        fresh.script().setBigfile(&bf);
        fresh.onCinematic = [](const std::string&, bool) {};
        save::apply(save::parse(bytes), fresh);
        EXPECT_EQ(fresh.player().state().previousRope, previousRope);
        if (tick == 126) {
            EXPECT_EQ(fresh.player().state().stroke.ticks, 7);
            ASSERT_EQ(fresh.player().state().blendWeights.size(), 6u);
            ASSERT_TRUE(fresh.uberJoint(751, 0));
            EXPECT_EQ(fresh.uberJoint(751, 0)->payload, 30);
        }
        for (int t = tick + 1; t <= 300; ++t) {
            fresh.tick(input(t));
            if (t == 127) {
                const auto* rail = fresh.uberJoint(751, 0);
                ASSERT_TRUE(rail);
                EXPECT_FLOAT_EQ(rail->x, nextPosition);
                EXPECT_FLOAT_EQ(rail->v, nextVelocity);
            }
        }
        EXPECT_EQ(fresh.lastPulled(), 751);
        EXPECT_EQ(fresh.serializeObjects(), end);
    }
}

// Uber joints save and load mid-motion: l4_staircase_upper ramp 6045's section 0 falls on its prismatic joint (command
// 1 switches the motor off); a save during the fall restores the joint's position, velocity, motor and range watches, so
// trigger 14 at the bottom fires alike after the load.
TEST(StreamReal, UberJointSaveLoad) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    game::World w(load, "l4_staircase_upper", anims);
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 60; ++i) w.tick({});
    ASSERT_TRUE(w.sendUberCommand(6045, 1));
    for (int i = 0; i < 20; ++i) w.tick({});
    const auto* falling = w.uberJoint(6045, 0);
    ASSERT_TRUE(falling);
    EXPECT_LT(falling->x, -100.0f);
    EXPECT_GT(falling->x, -900.0f) << "mid-fall";
    const auto bytes = save::serialize(save::capture(w));
    for (int i = 0; i < 60; ++i) w.tick({});
    EXPECT_EQ((*w.uberState(6045))[0], 2u) << "down: trigger 14 at the bottom";
    const auto expect = w.serializeObjects();

    game::World fresh(load, "l4_staircase_upper", anims);
    fresh.script().setBigfile(&bf);
    fresh.onCinematic = [](const std::string&, bool) {};
    save::apply(save::parse(bytes), fresh);
    for (int i = 0; i < 60; ++i) fresh.tick({});
    EXPECT_EQ(fresh.serializeObjects(), expect);
}

// Three-axis uber joints (the Thor pillars, docs/formats/PHYSICS.md "Uber joints" type 7) save and load: l3_secretchamber's
// serpent pillar 4674, saved while Lara pushes it (moving, in contact with the floor), comes to rest bit for bit after a
// load. A save from before these joints were simulated (no `joints3`, no scene state) loads with the pillar where its
// record creates it.
TEST(StreamReal, ThreeAxisJointSaveLoad) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    const auto make = [&] {
        auto w = std::make_unique<game::World>(load, "l3_secretchamber", anims, game::Spawn{{-26322, -420, -1800}, 1.5707964f});
        w->script().setBigfile(&bf);
        w->onCinematic = [](const std::string&, bool) {};
        return w;
    };
    auto wp = make();
    auto& w = *wp;
    w.script().setPlayerObjects({"g_gauntletright"});
    for (int i = 0; i < 90; ++i) w.tick({});
    game::Actions push;
    push.interact = true;
    for (int i = 0; i < 60; ++i) w.tick(push); // grips (thor_engage)
    push.move = {0, 1};
    for (int i = 0; i < 30; ++i) w.tick(push); // gaining 0.2528 units a frame each step (her strength 3): 59 units on
    const auto* j = w.uberJoint3(4674, 1);
    ASSERT_TRUE(j);
    ASSERT_GT(glm::length(j->x), 40.0f) << "pushed";
    ASSERT_GT(glm::length(j->v), 1.0f) << "moving when saved";
    const auto bytes = save::serialize(save::capture(w));
    const auto old = w.serializeObjects();
    for (int i = 0; i < 120; ++i) w.tick({});
    const auto expect = w.serializeObjects();
    EXPECT_TRUE(expect.at("uber").at("4674").contains("joints3"));
    EXPECT_LT(glm::length(j->v), 0.05f) << "at rest";

    auto fresh = make();
    save::apply(save::parse(bytes), *fresh);
    for (int i = 0; i < 120; ++i) fresh->tick({});
    EXPECT_EQ(fresh->serializeObjects(), expect);

    auto before = make(); // a 0.44 save: the uber state without the joint, no physics scene
    nlohmann::json state = old;
    state.at("uber").at("4674").erase("joints3");
    state.erase("physics");
    for (int i = 0; i < 30; ++i) before->tick({});
    before->restoreObjects(state);
    for (int i = 0; i < 120; ++i) before->tick({});
    const auto* migrated = before->uberJoint3(4674, 1);
    ASSERT_TRUE(migrated) << "made at rest where its record creates it";
    EXPECT_LT(glm::length(migrated->x), 25.0f) << "settled on the crypt floor (its collision reaches 17 under it)";
}

// ... and l4_pool's rune pillar 5610, settling on the pool floor when saved, continues bit for bit (with the fx object
// 5596 anchored to it).
TEST(StreamReal, ThreeAxisJointAtRestSaveLoad) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    const auto make = [&] {
        auto w = std::make_unique<game::World>(load, "l4_pool", anims, game::Spawn{{-6000, 0, 2900}, 3.1415927f});
        w->script().setBigfile(&bf);
        w->onCinematic = [](const std::string&, bool) {};
        return w;
    };
    auto a = make();
    for (int i = 0; i < 60; ++i) a->tick({});
    ASSERT_TRUE(a->uberJoint3(5610, 0));
    const auto bytes = save::serialize(save::capture(*a));
    auto b = make();
    save::apply(save::parse(bytes), *b);
    for (int i = 0; i < 240; ++i) {
        if (i == 0) a->tick({}), b->tick({}); // the loaded world prepares its uber objects in its first tick
        ASSERT_TRUE(b->uberJoint3(5610, 0));
        const auto ja = *a->uberJoint3(5610, 0), jb = *b->uberJoint3(5610, 0);
        ASSERT_EQ(std::memcmp(&ja.x, &jb.x, sizeof ja.x), 0) << i << " ticks after the load: " << ja.x.x << " " << ja.x.y << " " << ja.x.z << " / "
                                                             << jb.x.x << " " << jb.x.y << " " << jb.x.z;
        ASSERT_EQ(std::memcmp(&ja.v, &jb.v, sizeof ja.v), 0) << i << " ticks after the load: v " << ja.v.x << " " << ja.v.y << " " << ja.v.z << " / "
                                                             << jb.v.x << " " << jb.v.y << " " << jb.v.z;
        a->tick({}), b->tick({});
    }
    EXPECT_EQ(a->stateHash(), b->stateHash());
    EXPECT_EQ(a->serializeObjects(), b->serializeObjects()) << "the recorded Jolt scene included";
}

// A save from before push blocks were bodies on the physics scene (up to 0.44: a pushed block's displacement was its
// script offset, its uber state had no three-axis joint and the scene no body for it) loads with the block standing
// where that save had pushed it: l4_ballcourt 6504 (docs/GAMEPLAY.md "Push and pull objects").
TEST(StreamReal, PushBlockOffsetOfOlderSavesBecomesItsJoint) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    const auto make = [&] {
        auto w = std::make_unique<game::World>(load, "l4_ballcourt", anims, game::Spawn{{-20066, 14150, 3540}, 0});
        w->script().setBigfile(&bf);
        w->onCinematic = [](const std::string&, bool) {};
        return w;
    };
    auto old = make();
    for (int i = 0; i < 30; ++i) old->tick({});
    const auto* block = old->script().find(6504);
    ASSERT_TRUE(block && old->slide(6504));
    const vec3 pushed(std::cos(glm::radians(21.0f)) * 400.0f, std::sin(glm::radians(21.0f)) * 400.0f, 0); // along the wall it stands by
    const_cast<script::Object*>(block)->offset = pushed;
    auto saved = save::capture(*old);
    ASSERT_TRUE(saved.objects.at("uber").at("6504").contains("joints3"));
    saved.objects.at("uber").at("6504").erase("joints3");
    saved.objects.erase("physics");

    auto w = make();
    for (int i = 0; i < 30; ++i) w->tick({});
    save::apply(save::parse(save::serialize(saved)), *w);
    for (int i = 0; i < 60; ++i) w->tick({});
    ASSERT_TRUE(w->slide(6504));
    EXPECT_LT(glm::length(glm::vec2(w->slide(6504)->x - pushed)), 1.0f) << "the joint stands at the saved offset";
    EXPECT_NEAR(w->slide(6504)->x.z, 0, 2.0f) << "on the court's floor";
    EXPECT_EQ(w->script().find(6504)->offset, vec3(0)) << "moved once, not twice";
    EXPECT_LT(glm::length(*w->objectOrigin(6504) - (w->script().find(6504)->pos + pushed)), 2.0f);
    for (const auto& d : w->collision().dynamics)
        if (d.id == 6504) EXPECT_LT(glm::distance(vec3(d.transform[3]), *w->objectOrigin(6504)), 1.0f) << "its collision with it";
    const auto bytes = save::serialize(save::capture(*w)); // and what it saves now loads to the same world
    auto again = make();
    save::apply(save::parse(bytes), *again);
    for (int i = 0; i < 60; ++i) w->tick({}), again->tick({});
    EXPECT_EQ(again->serializeObjects(), w->serializeObjects());
}

// A death restores the checkpoint save (Stream.DeathRestoresTheCheckpointSave) on a real level, l3_chapel: with
// checkpoint 4738 active Lara pulls switch 4819, which turns the shadow
// pillars (uber 4837), spends rounds and takes a hit; her death puts the pillars, the switch's script and her rounds
// back as the checkpoint saved them, and the switch works again afterwards. A treasure collected after the checkpoint
// saves again (0x5DB6A0 Rewards_Collect), so the pillars it found turned stay turned.
TEST(StreamReal, DeathRestoresTheCheckpointSave) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    game::World w(load, "l3_chapel", anims);
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    w.startChapter(3);
    w.enterUnit("l3_chapel", std::nullopt);
    for (int i = 0; i < 300; ++i) w.tick({});
    EXPECT_TRUE(w.script().failures().empty()) << testing::PrintToString(w.script().failures());
    const auto place = [&](vec3 pos) {
        game::PlayerState s;
        s.pos = pos;
        w.restore(s, 0, -0.25f);
    };
    const auto checkpointPos = [&]() -> std::optional<vec3> {
        for (const auto& u : w.units())
            for (const auto& c : u.data.checkpoints)
                if (c.id == 4738) return c.pos + u.offset;
        return std::nullopt;
    };
    ASSERT_TRUE(checkpointPos());
    place(*checkpointPos());
    for (int i = 0; i < 5; ++i) w.tick({});
    ASSERT_EQ(w.checkpoint(), (game::CheckpointRef{"l3_chapel", 4738}));
    const auto atCheckpoint = w.checkpointSave();
    ASSERT_TRUE(atCheckpoint.is_object());
    EXPECT_EQ(atCheckpoint.at("ticks"), w.ticks() - 4) << "saved at the end of the tick that activated it";
    ASSERT_TRUE(w.uberState(4837));
    const auto pillars0 = *w.uberState(4837);
    const auto shotgun = size_t(game::Weapon::Shotgun);
    const int reserve0 = w.combat().reserve[shotgun];
    ASSERT_GT(reserve0, 5);

    game::Actions use;
    use.interact = true;
    const auto pull = [&] {
        const auto* sw = w.script().find(4819);
        ASSERT_TRUE(sw);
        w.script().call(4834, 54); // the dais plate frees the switches (vt 60 -> modifiable 7 (1), OU-PZL-009)
        for (int i = 0; i < 30; ++i) w.tick({});
        placeToUse(w, 4819);
        for (int i = 0; i < 10; ++i) w.tick(use);
        for (int i = 0; i < 300; ++i) w.tick({});
    };
    pull();
    const auto pillars1 = *w.uberState(4837);
    ASSERT_NE(pillars1, pillars0) << "the switch turned a pillar";
    w.giveWeapon(game::Weapon::Shotgun, 5);
    w.damageLara(300, vec3(0), game::kDamageAbsolute);
    w.tick({});
    EXPECT_EQ(w.checkpointSave(), atCheckpoint);
    const auto bytes = save::serialize(save::capture(w));
    EXPECT_EQ(save::serialize(save::parse(bytes)), bytes) << "bit-exact with the checkpoint save inside";
    const auto manual = save::serialize(save::captureCheckpoint(w));

    const auto die = [&](game::World& x) { // ticks from the death to the respawn
        for (int i = 0; i < 200 && !x.health().dead(); ++i) x.kill(), x.tick({}); // once the hit's invulnerability window is over
        int ticks = 1;
        for (; ticks < 400 && (x.player().state().state == game::State::Dead || x.health().dead()); ++ticks) x.tick({});
        return ticks;
    };
    const uint64_t at = atCheckpoint.at("ticks").get<uint64_t>();
    const int fade = die(w);
    EXPECT_NEAR(fade, 181, 2) << "the 90-frame wipe (DeathState 0x75AF90)";
    EXPECT_EQ(w.ticks(), at + 1) << "the clock is the checkpoint's again";
    EXPECT_LT(glm::distance(w.player().state().pos, *checkpointPos()), 60.0f);
    EXPECT_EQ(w.health().value(), w.health().max());
    EXPECT_EQ(w.combat().reserve[shotgun], reserve0);
    while (w.ticks() < at + 4) w.tick({}); // the clock the first pull started at
    ASSERT_TRUE(w.uberState(4837));
    EXPECT_EQ(*w.uberState(4837), pillars0) << "the pillars are back";
    pull();
    EXPECT_EQ(*w.uberState(4837), pillars1) << "and the switch works as the first time";

    // The save game taken after the pull: its load has the pillars turned, its death the checkpoint's world.
    game::World l(load, "l3_chapel", anims);
    l.script().setBigfile(&bf);
    l.enemies().setBigfile(&bf);
    l.onCinematic = [](const std::string&, bool) {};
    save::apply(save::parse(manual), l);
    EXPECT_EQ(l.ticks(), at);
    EXPECT_EQ(l.respawns(), 0u);
    for (int i = 0; i < 20; ++i) l.tick({});
    ASSERT_TRUE(l.uberState(4837));
    EXPECT_EQ(*l.uberState(4837), pillars0);
    EXPECT_EQ(l.combat().reserve[shotgun], reserve0);
    save::apply(save::parse(bytes), l);
    for (int i = 0; i < 20; ++i) l.tick({});
    EXPECT_EQ(*l.uberState(4837), pillars1);
    EXPECT_EQ(l.combat().reserve[shotgun], 5);
    die(l);
    for (int i = 0; i < 30; ++i) l.tick({});
    EXPECT_EQ(*l.uberState(4837), pillars0);
    EXPECT_EQ(l.combat().reserve[shotgun], reserve0);

    // A reward collected with the checkpoint active saves again: Lara still respawns on the checkpoint, the world is
    // the pickup's.
    std::optional<int32_t> treasure; // any treasure of the loaded units lying in the open
    vec3 treasureAt{0};
    for (const auto& u : w.units())
        for (const auto& k : u.data.pickups)
            if (k.kind == game::PickupKind::Treasure && !formats::isBornUid(k.id) && !treasure) treasure = k.id, treasureAt = k.pos + u.offset;
    ASSERT_TRUE(treasure);
    const int32_t id = *treasure;
    place(treasureAt);
    const uint32_t requests = w.autosaveRequests();
    w.tick(use); // a reward with a use record walks her up first (World::collectPickups)
    for (int i = 0; i < 300 && !w.collected.contains(id); ++i) w.tick({});
    ASSERT_TRUE(w.collected.contains(id));
    w.tick({});
    EXPECT_TRUE(w.checkpointSave().at("collected").get<std::set<int32_t>>().contains(id));
    EXPECT_EQ(w.autosaveRequests(), requests + 1) << "the same checkpoint commits the reward to disk";
    save::apply(save::parse(save::serialize(save::captureCheckpoint(w))), l);
    ASSERT_TRUE(l.collected.contains(id));
    for (int i = 0; i < 20; ++i) l.tick({});
    ASSERT_TRUE(l.uberState(4837));
    EXPECT_EQ(*l.uberState(4837), pillars1);
    EXPECT_EQ(l.checkpoint(), (game::CheckpointRef{"l3_chapel", 4738}));
    die(w);
    for (int i = 0; i < 30; ++i) w.tick({});
    EXPECT_TRUE(w.collected.contains(id));
    EXPECT_EQ(*w.uberState(4837), pillars1);
    EXPECT_LT(glm::distance(glm::vec2(w.player().state().pos), glm::vec2(*checkpointPos())), 60.0f);

    // Isolate persistence across a direct chapter entry. The pending chapter announcement reaches
    // the adjacent Himalaya unit and plays 7996 (343_hel_engame). The regular campaign ending at
    // 8138 is exercised separately in ChaptersReal.EndgameSaveAndRevisit.
    w.startChapter(7);
    std::vector<std::string> endings;
    w.onCinematic = [&](const std::string& name, bool) { endings.push_back(name); };
    w.enterUnit("l7_monastery", std::nullopt);
    w.tick({});
    w.tick({});
    EXPECT_EQ(endings, std::vector<std::string>{"343_hel_engame"});
    EXPECT_EQ(w.checkpoint(), (game::CheckpointRef{"l7_himalaya_end", 7996}));
    ASSERT_EQ(w.script().takeMovies(), std::vector<std::string>{"credits"});
    const auto ending = save::parse(save::serialize(save::captureCheckpoint(w)));
    save::startTreasureHunt(ending, l);
    ASSERT_TRUE(l.treasureHunt);
    ASSERT_EQ(l.currentUnit().data.name, "l1_seatop");
    for (int i = 0; i < 10; ++i) l.tick({});
    l.startChapter(3);
    l.enterUnit("l3_chapel", std::nullopt);
    for (int i = 0; i < 30; ++i) l.tick({});
    EXPECT_TRUE(l.collected.contains(id));
    ASSERT_TRUE(l.uberState(4837));
    EXPECT_EQ(*l.uberState(4837), pillars1);
    EXPECT_FALSE(l.health().dead());
}

// A restore replaces the physics scene (physics::Scene::restore drops every hinge), so the colliders of the world
// before it must go with it: syncObjects reads the swing of the doors it had (World::colliders_ -> Scene::angle) and
// threw vector::at on the first tick after a death, or after a save loaded into a running world, in any unit with a
// hinged door or lever (l4_trailstart has them). Also after streaming on to the neighbour unit and dying there.
TEST(StreamReal, RestoreWithHingedDoorsLoaded) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    game::World w(load, "l4_trailstart", anims);
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    w.startChapter(4);
    for (int i = 0; i < 30; ++i) w.tick({});
    const size_t hinges = w.physics().hinges.size();
    ASSERT_GT(hinges, 0u) << "the unit has hinged doors";
    ASSERT_EQ(w.checkpointSave().at("vehicles").at("riding"), 0); // 5486 precedes the scripted mount
    const auto die = [&] {
        const int before = w.respawns();
        for (int i = 0; i < 200 && !w.health().dead(); ++i) w.kill(), w.tick({});
        for (int i = 0; i < 400 && w.respawns() == before; ++i) w.tick({});
        EXPECT_EQ(w.respawns(), before + 1);
        for (int i = 0; i < 30; ++i) w.tick({});
    };
    die();
    EXPECT_EQ(w.physics().hinges.size(), hinges) << "the doors hang on their hinges again";
    EXPECT_TRUE(w.physics().lastRestoreApplied());
    ASSERT_TRUE(w.ridden());
    EXPECT_EQ(w.ridden()->uid, 5482);

    // A save game loaded into the running world.
    const auto bytes = save::serialize(save::capture(w));
    for (int i = 0; i < 10; ++i) w.tick({});
    save::apply(save::parse(bytes), w);
    for (int i = 0; i < 30; ++i) w.tick({});
    EXPECT_EQ(w.physics().hinges.size(), hinges);
    EXPECT_TRUE(w.physics().lastRestoreApplied());
    ASSERT_EQ(w.checkpointSave().at("vehicles").at("riding"), 5482); // 5485 was taken on the bike

    // Streamed on: Lara stands in the neighbour unit (its joints and doors exist now), dies and is restored into the
    // checkpoint save's unit.
    ASSERT_FALSE(w.currentUnit().data.portals.empty());
    const std::string next = w.currentUnit().data.portals[0].toUnit;
    const game::LoadedUnit* n = nullptr;
    for (const auto& u : w.units())
        if (u.data.name == next) n = &u;
    ASSERT_TRUE(n && n->data.spawn);
    game::PlayerState s;
    s.pos = n->data.spawn->pos + n->offset;
    w.restore(s, 0, -0.25f);
    for (int i = 0; i < 60; ++i) w.tick({});
    die();
    EXPECT_EQ(w.currentUnit().data.name, "l4_trailstart");
    EXPECT_EQ(w.physics().hinges.size(), hinges);
    EXPECT_TRUE(w.physics().lastRestoreApplied()) << "restore the body and contacts before parking the bike";
    EXPECT_EQ(w.ridden(), nullptr);
    EXPECT_TRUE(w.bikes().contains(5482));
}

// Ragdolls save and load mid-fall: l4_ballcourt poacher 6540 (born and killed by the scripts as Lara crosses plane 6546)
// slides off its ledge as a ragdoll; a save while it falls restores its bodies (IDs, velocities, contacts) and its enemy
// state, so the fall and the settled pose come out bit for bit, for every corpse (6540-6542) and the whole world (uber
// 6045's command and the scripts' threads load as they were).
TEST(StreamReal, RagdollSaveLoad) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    const auto make = [&] {
        auto w = std::make_unique<game::World>(load, "l4_ballcourt", anims, game::Spawn{{-20066, 14150, 3540}, 0});
        w->script().setBigfile(&bf);
        w->enemies().setBigfile(&bf);
        w->onCinematic = [](const std::string&, bool) {};
        return w;
    };
    const auto poacher = [](const game::World& w) -> const game::ai::Enemy* {
        for (const auto& e : w.enemies().all())
            if (e->uid() == 6540) return e.get();
        return nullptr;
    };
    const auto pelvisZ = [](const game::ai::EnemyState& s) {
        return (game::ai::Enemy::modelMatrix(s.pos, s.yaw, 0, s.tilt) * s.ragdoll.at(0)[3]).z;
    };
    auto w = make();
    w->script().call(6546, 54); // the crossing: dispatcher 6535 births the dead poachers 6540..6542
    w->tick({});
    ASSERT_TRUE(poacher(*w));
    for (int i = 0; i < 600 && poacher(*w)->state().ragdollPhase != 2; ++i) w->tick({});
    ASSERT_EQ(poacher(*w)->state().ragdollPhase, 2);
    const float top = pelvisZ(poacher(*w)->state());
    for (int i = 0; i < 20; ++i) w->tick({});
    ASSERT_EQ(poacher(*w)->state().ragdollPhase, 2);
    EXPECT_LT(pelvisZ(poacher(*w)->state()), top - 50) << "mid-fall";
    const auto bytes = save::serialize(save::capture(*w));
    for (int i = 0; i < 400; ++i) w->tick({});
    const auto& end = poacher(*w)->state();
    EXPECT_EQ(end.ragdollPhase, 3) << "settled";
    EXPECT_LT(pelvisZ(end), top - 300) << "fell off the ledge";

    auto fresh = make();
    save::apply(save::parse(bytes), *fresh);
    ASSERT_TRUE(poacher(*fresh));
    EXPECT_EQ(poacher(*fresh)->state().ragdollPhase, 2);
    for (int i = 0; i < 400; ++i) fresh->tick({});
    EXPECT_EQ(poacher(*fresh)->state().ragdollPhase, 3);
    for (const int32_t uid : {6540, 6541, 6542}) {
        const auto find = [&](const game::World& x) -> const game::ai::Enemy* {
            for (const auto& e : x.enemies().all())
                if (e->uid() == uid) return e.get();
            return nullptr;
        };
        ASSERT_TRUE(find(*w) && find(*fresh)) << uid;
        EXPECT_EQ(find(*fresh)->state().ragdollPhase, find(*w)->state().ragdollPhase) << uid;
        EXPECT_EQ(find(*fresh)->state().ragdoll, find(*w)->state().ragdoll) << uid;
    }
    EXPECT_EQ(fresh->stateHash(), w->stateHash());
    if (fresh->stateHash() != w->stateHash()) { // which subsystem parts differ
        const auto pa = w->stateParts(), pb = fresh->stateParts();
        EXPECT_EQ(pa.size(), pb.size());
        for (size_t i = 0; i < std::min(pa.size(), pb.size()); ++i)
            if (pa[i] != pb[i]) ADD_FAILURE() << "part " << i << ": " << pa[i].first << " / " << pb[i].first;
    }
}

// Intro +0x72 hides the generator's own contact shapes, independently of its ability to spawn.
// A visible bat-generator contact at the starting point pins the new actor to an invisible wall.
TEST(StreamReal, ChapelGeneratorCollisionHonoursIntroOnRestore) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto load = [&](const std::string& name) { return game::loadUnitData(bf, name); };
    game::World w(load, "l3_chapel", game::loadLaraAnims(bf), game::Spawn{{4936, 199, -4672}, 0});
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    w.chapter = 3;
    for (int i = 0; i < 30; ++i) w.tick({});
    const auto present = [&] {
        const auto& col = w.collision();
        const auto hits = col.overlapCapsule({1422, 5205, -3664}, {1422, 5205, -3514}, 95, physics::kObjectMask);
        return std::ranges::any_of(hits, [&](const auto& hit) {
            return hit.dynamic >= 0 && col.dynamics[size_t(hit.dynamic)].id == 4846;
        });
    };
    const auto capture = [&] { return save::parse(save::serialize(save::capture(w))); };
    for (int id = 4846; id <= 4848; ++id) {
        ASSERT_TRUE(w.script().find(id));
        EXPECT_TRUE(w.script().find(id)->hidden);
    }
    EXPECT_FALSE(present());
    const auto before = capture();
    w.script().setHidden(4846, false);
    w.tick({});
    ASSERT_TRUE(present());
    const auto shown = capture();
    save::apply(before, w);
    w.tick({});
    EXPECT_TRUE(w.script().find(4846)->hidden);
    EXPECT_FALSE(present());
    save::apply(shown, w);
    w.tick({});
    EXPECT_FALSE(w.script().find(4846)->hidden);
    EXPECT_TRUE(present());
}

// Room fixture. Call the lower-ring handler and supply a lethal hit directly. The PC room scripts
// select the four generators, react to each birth and send the asynchronous death message.
TEST(StreamReal, YggdrasilBirthAndDeathMessagesSurviveReload) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto load = [&](const std::string& name) { return game::loadUnitData(bf, name); };
    game::World w(load, "l7_yggdrasil_end", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    w.chapter = 7;
    w.chapterLoadout(w.chapter);
    const auto tick = [&](int n) { for (int i = 0; i < n; ++i) w.tick({}); };
    const auto capture = [&] { return save::parse(save::serialize(save::capture(w))); };
    const auto field = [&](int uid, int offset) { return w.script().find(uid)->script->fields.at(offset); };
    const auto child = [&](int uid) -> game::ai::Enemy* {
        for (const auto& e : w.enemies().all())
            if (e->generator == uid) return e.get();
        return nullptr;
    };
    std::vector<int> effects;
    int deaths = 0;
    w.script().onCall = [&](int32_t src, int32_t dst, int16_t vt) {
        if (src >= 8675 && src <= 8678 && vt == 54) effects.push_back(dst);
        if (src == 8448 && dst == 8448 && vt == 65) ++deaths;
    };
    tick(4);
    ASSERT_TRUE(w.script().find(8448) && w.script().find(8448)->script);
    ASSERT_FALSE(child(8675));
    const auto before = capture();
    w.script().call(8448, 64);
    tick(10);
    ASSERT_EQ(effects, (std::vector<int>{8359, 8358, 8357, 8356}));
    EXPECT_EQ(field(8448, 108), 1u);
    EXPECT_EQ(field(8448, 120), 0u);
    const auto active = capture();
     const auto activeScene = w.physics().save();
     {
         // On a fresh load the generated actors resume before their room's authored scripts exist.
         game::World fresh(load, "l7_thin_ice", game::loadLaraAnims(bf));
         fresh.script().setBigfile(&bf);
         fresh.enemies().setBigfile(&bf);
         save::apply(active, fresh);
         ASSERT_TRUE(fresh.script().find(8448));
         for (int uid = 8675; uid <= 8678; ++uid) {
             ASSERT_TRUE(child(uid));
             EXPECT_TRUE(fresh.script().find(uid));
             EXPECT_TRUE(fresh.script().find(script::Runtime::kGeneratedEnemy | child(uid)->uid()));
         }
         EXPECT_TRUE(fresh.physics().lastRestoreApplied());
     }
     save::apply(active, w);
     tick(1);
     for (int uid = 8675; uid <= 8678; ++uid) {
        ASSERT_TRUE(child(uid));
        const auto id = script::Runtime::kGeneratedEnemy | child(uid)->uid();
        const auto* o = w.script().find(id);
        ASSERT_TRUE(o && o->script);
        EXPECT_EQ(o->script->typeId, 19278u);
        EXPECT_EQ(field(id, 16), script::channelId("13"));
    }

    auto& yeti = *child(8675);
    game::Hit hit{100000, yeti.position() + vec3(0, 0, 200), {1, 0, 0}, game::Team::Player};
    hit.damageClass = 13, hit.damageType = 3;
    yeti.onHit(hit);
    ASSERT_TRUE(yeti.state().deathPending);
    const auto dying = capture();
    tick(1);
    EXPECT_EQ(field(8448, 120), 0u);
    const auto posted = capture();
    tick(1);
    EXPECT_EQ(field(8448, 120), 1u);
    EXPECT_EQ(deaths, 1);
    const auto counted = capture();
    for (const auto* s : {&dying, &posted, &counted}) {
        deaths = 0;
        save::apply(*s, w);
        tick(4);
        EXPECT_EQ(deaths, s == &counted ? 0 : 1);
        EXPECT_EQ(field(8448, 120), 1u);
        EXPECT_EQ(effects.size(), 4u) << "no repeat generator effects after load";
    }
    // Leaving the encounter disables the four groups and removes existing spawns. Removing
    // the yetis is not a lethal hit. Both the pending callbacks and the resulting removal
    // requests must survive if a save intervenes before the next enemy tick.
    save::apply(active, w);
    ASSERT_FALSE(activeScene.empty());
    EXPECT_EQ(w.physics().save(), activeScene);
    w.script().call(8451, 69);
    w.script().call(8451, 70);
    const auto leaving = capture();
    for (int pass = 0; pass < 3; ++pass) {
        if (pass == 1) save::apply(leaving, w);
        if (pass == 2) {
            save::apply(active, w);
            uint32_t result = 0;
            for (int uid = 8675; uid <= 8678; ++uid) {
                ASSERT_TRUE(w.enemies().generatorNative(uid, 4, result, {}));
                ASSERT_TRUE(w.enemies().generatorNative(uid, 5, result, {}));
            }
            const auto requested = capture();
            save::apply(before, w);
            save::apply(requested, w);
        }
        deaths = 0;
        tick(4);
        EXPECT_TRUE(w.physics().lastRestoreApplied()) << "immediate save on pass " << pass;
        for (int uid = 8675; uid <= 8678; ++uid) {
            EXPECT_FALSE(child(uid));
            EXPECT_FALSE(w.script().find(script::Runtime::kGeneratedEnemy | uid));
        }
        EXPECT_EQ(deaths, 0);
        EXPECT_EQ(field(8448, 120), 0u);
    }
    const auto cleared = capture();
    save::apply(cleared, w);
    tick(4);
    EXPECT_FALSE(child(8675));
    EXPECT_EQ(field(8448, 120), 0u);
    save::apply(before, w);
    tick(4);
    EXPECT_EQ(field(8448, 108), 0u);
    EXPECT_FALSE(child(8675));
    EXPECT_FALSE(w.script().find(script::Runtime::kGeneratedEnemy | 8675));
}

namespace {
// SaveContinuesBitIdentically setups.
// The viking thrall nearest Lara killed by a bolt, ticked until it broke into chunks: `flying` ticks after its pieces
// became bodies (-1: saved between the tick that made the pieces and the step that makes their bodies).
const game::ai::Enemy* brokenThrall(const game::World& w) {
    for (const auto& e : w.enemies().all())
        if (e->type().name == "viking_thrall" && e->state().ragdollPhase == 4) return e.get();
    return nullptr;
}
void breakThrall(game::World& w, int flying) {
    w.tick({});
    game::ai::Enemy* t = nullptr;
    const auto d = [&](const game::ai::Enemy& e) { return glm::distance(e.position(), w.player().state().pos); };
    for (const auto& e : w.enemies().all())
        if (e->type().name == "viking_thrall" && (!t || d(*e) < d(*t))) t = e.get();
    if (!t) return;
    game::Hit bolt{1000, t->position() + game::vec3(0, 0, 200), {1, 0, 0}, game::Team::Player};
    bolt.damageClass = 13, bolt.damageType = 3;
    t->onHit(bolt);
    for (int i = 0; i < 120 && !(brokenThrall(w) && !brokenThrall(w)->state().pieces.empty()); ++i) w.tick({});
    for (int i = 0; i < flying + 1; ++i) w.tick({});
}
// Plane 37, as in GameReal.RevealCameraPlaysUnitSpline.
void krakenReveal(game::World& w) {
    w.tick({});
    const auto* t = w.script().find(37);
    if (!t) return;
    const glm::mat4 rot = glm::rotate(glm::mat4(1), t->rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), t->rot.y, {0, 1, 0}) *
                          glm::rotate(glm::mat4(1), t->rot.z, {0, 0, 1});
    const game::vec3 n = glm::normalize(game::vec3(rot * glm::vec4(0, 1, 0, 0)));
    const game::vec3 base = t->pos - game::vec3(0, 0, script::kTestPointHeight);
    const game::PlayerState start = w.player().state();
    game::PlayerState s = start;
    for (const game::vec3 p : {base - n * 300.0f, base - n * 300.0f, base + n * 300.0f}) s.pos = p, w.restore(s, 0, 0), w.tick({});
    w.restore(start, 0, 0); // back on the floor: an airborne save resumes at the checkpoint
}
} // namespace

// 5671 starts a reveal on the stairs above the exit key. Even if Lara didn't
// bring the bike, its end handler shows both before giving control back.
TEST(StreamReal, RagnarokRevealReturnsControlOnFoot) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    game::World w(load, "l4_ragnarok_room", anims);
    w.script().setBigfile(&bf);
    w.tick({});
    const auto* gate = w.script().find(5671);
    ASSERT_TRUE(gate);
    auto start = w.player().state();
    start.pos = gate->pos + game::vec3(150, 940, -589);
    w.restore(start, 0, 0);
    for (int i = 0; i < 60 && w.script().playerControl(); ++i) w.tick({});
    ASSERT_FALSE(w.script().playerControl());
    ASSERT_FALSE(w.script().monsterControl());
    game::World loaded(load, "l4_ragnarok_room", anims);
    loaded.script().setBigfile(&bf);
    save::apply(save::parse(save::serialize(save::capture(w))), loaded);
    ASSERT_FALSE(loaded.script().playerControl());
    for (auto* world : {&w, &loaded}) {
        for (int i = 0; i < 600 && !world->script().playerControl(); ++i) world->tick({});
        EXPECT_TRUE(world->script().playerControl());
        EXPECT_TRUE(world->script().monsterControl());
        EXPECT_FALSE(world->script().playerHidden());
        for (const auto& [key, count] : world->script().failures()) EXPECT_NE(key.first, 5681) << key.second;
    }
}

// The final key is held for one tick before the dispatcher hears that the camera is done.
// Reloading on that boundary must not notify the outgoing world as well as the restored one.
TEST(StreamReal, ReloadAtRevealEndNotifiesOnce) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l1_kraken_room", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    krakenReveal(w);
    for (int i = 0; i < 5; ++i) w.tick({});
    ASSERT_TRUE(w.splineCameraActive());
    const auto start = save::capture(w);
    std::vector<int> calls;
    w.script().onCall = [&](int32_t from, int32_t to, int16_t vt) {
        if (from == 53 && to == 53) calls.push_back(vt);
    };
    int ticks = 0;
    while (calls.empty() && ticks < 360) w.tick({}), ++ticks;
    ASSERT_FALSE(calls.empty());
    const auto expected = calls;

    save::apply(start, w);
    calls.clear();
    for (int i = 1; i < ticks; ++i) w.tick({});
    ASSERT_TRUE(calls.empty());
    const auto pose = w.camera();
    const auto last = save::capture(w);
    save::apply(last, w);
    EXPECT_TRUE(calls.empty());
    EXPECT_EQ(w.camera().position, pose.position);
    EXPECT_EQ(w.camera().target, pose.target);
    EXPECT_EQ(w.previousCamera().position, pose.position);
    w.tick({});
    EXPECT_EQ(calls, expected);
}

// Legacy saves kept the current spline's packed value, but its high word was a
// run-local unit ordinal. Simulate a save made after a reveal in another unit.
TEST(StreamReal, RevealFromSecondCameraUnit) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    game::World w(load, "l1_kraken_room", anims);
    w.script().setBigfile(&bf);
    krakenReveal(w);
    for (int i = 0; i < 5; ++i) w.tick({});
    ASSERT_TRUE(w.splineCameraActive());
    auto snapshot = save::capture(w);
    auto& value = snapshot.runtime.at("camera").at("spline").at("value");
    ASSERT_EQ(value.get<uint32_t>() & 0xffff, 9u);
    value = (1u << 16) | 9u;
    game::World fresh(load, "l1_kraken_room", anims);
    fresh.script().setBigfile(&bf);
    save::apply(save::parse(save::serialize(snapshot)), fresh);
    ASSERT_TRUE(fresh.splineCameraActive());
    for (int i = 0; i < 360 && w.splineCameraActive(); ++i) {
        w.tick({});
        fresh.tick({});
        ASSERT_EQ(w.activeCameraType(), fresh.activeCameraType()) << "tick " << i;
    }
    EXPECT_FALSE(fresh.splineCameraActive());
    EXPECT_EQ(fresh.activeCameraType(), 3u);
}

// A save continues the game exactly (docs/SAVES.md): on real units with enemies, uber objects, scripts and physics,
// ticking N, saving, loading into a fresh World and ticking M more comes out bit for bit like the uninterrupted run:
// the same World::stateHash and the same capture (every subsystem's saved state). On a mismatch the JSON patch
// between the two captures names the fields that differ.
TEST(StreamReal, SaveContinuesBitIdentically) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    struct Case {
        const char* unit;
        std::optional<game::Spawn> spawn;
        int n, m;
        game::Actions (*input)(uint64_t tick); // the same pad on both runs, by world tick
        void (*setup)(game::World&) = nullptr; // after construction, before the n ticks (the saving run only)
        bool (*saving)(const game::World&) = nullptr; // the state the save is taken in
    };
    const auto idle = [](uint64_t) { return game::Actions{}; };
    using game::State;
    const Case cases[] = {
        {"l4_ballcourt", game::Spawn{{-20066, 14150, 3540}, 0}, 60, 300, idle, // born by plane 6546, its scripts kill poachers, ragdolls fall
         [](game::World& w) { w.script().call(6546, 54); }},
        // Between l4_traprooms' second crusher pair as it slams shut: saved while the jaws move, 4 ticks before the plate
        // on jaw 5886 kills her (a solid hazard hurts only while it moves: where it stood a tick ago is saved).
        {"l4_traprooms", game::Spawn{{55, -18100, 6400}, -1.5707963f}, 192, 120, [](uint64_t t) {
             game::Actions a;
             a.move.y = t >= 111 && t < 186 ? 1.0f : 0.0f;
             return a;
         }, nullptr, [](const game::World& w) { return !w.health().dead() && !w.hazards().empty(); }},
        // (dual targeting, 0x71E490 Combat_UpdateSecondTarget: with two mercs in range each pistol takes its own, so the first falls later than under one lock)
        {"l1_ship_exterior", game::Spawn{{-71, 9794, 5706}, 0}, 240, 1400, [](uint64_t t) { // runs at the mercs, locked on, firing
             game::Actions a;
             a.move = t % 200 < 120 ? game::vec2(0, 1) : game::vec2(0);
             a.fire = a.aim = t >= 40;
             return a;
         }},
        {"l4_pool", game::Spawn{{-6000, 0, 2900}, 3.1415927f}, 60, 300, [](uint64_t t) { // runs and jumps about (west, off the goo)
             game::Actions a;
             a.move = game::vec2(std::sin(float(t) * 0.02f), 1);
             a.jump = t % 90 < 5;
             return a;
         }},
        {"l2_cliffclimb", game::Spawn{{-34749.2f, -14716.0f, 71.3f}, 2.35f}, 60, 300, idle},
        // Moving markup: hanging on a handhold of l7_yggdrasil_end's turning tower 8401 (ring section, model 1), saved
        // while it carries her round; she lets go 140 ticks after the load and leaves with the ring's velocity.
        {"l7_yggdrasil_end", game::Spawn{{-29036, 0, 7383}, 0}, 60, 300, [](uint64_t t) {
             game::Actions a;
             a.drop = t == 230;
             return a;
         }, [](game::World& w) {
             for (int i = 0; i < 30; ++i) w.tick({});
             const int index = w.markupIndex("@8401", 100);
             if (index < 0) return;
             game::PlayerState s = w.player().state();
             s.state = State::Hang, s.clip = "ledgeb_idle", s.loop = true, s.clipTime = 0;
             s.ledge = index, s.ledgeSeg = 0, s.ledgeT = 200, s.ledgeSide = -1, s.vel = game::vec3(0);
             s.pos = w.collision().markup[size_t(index)].points[0];
             w.restore(s, 0, 0);
         }, [](const game::World& w) {
             const auto owner = w.markupOwner(w.player().state().ledge);
             return w.player().state().state == State::Hang && owner && owner->first == "@8401";
         }},
        // Standing in l3_main_bedroom fire volume 4529, facing the fire: saved while the script flinch shows on her upper
        // body (anim section 1); after the load the clip plays out and restarts (GameReal.FireVolumeFlinchPlaysUpperBodySection).
        {"l3_main_bedroom", std::nullopt, 50, 200, idle, [](game::World& w) {
             w.tick({});
             game::PlayerState s = w.player().state();
             s.state = State::Idle, s.clip = "ng_idle", s.loop = true, s.clipTime = 0, s.vel = game::vec3(0);
             s.pos = {-3984.6f, 223.7f, 87.2f}, s.yaw = 3.1415927f;
             w.restore(s, s.yaw, -0.25f);
         }, [](const game::World& w) { return w.flinch().playing && w.flinch().weight == 1.0f; }},
        // Hanging on l4_temple ledge 1187 (a standing jump), then shimmying along it.
        {"l4_temple", game::Spawn{{-8771.2f, -9922.7f, 2600}, 0}, 85, 240, [](uint64_t t) {
             game::Actions a;
             a.jump = t == 5;
             a.move.x = t >= 120 && t < 260 ? 1.0f : 0.0f;
             return a;
         }, nullptr, [](const game::World& w) { return w.player().state().state == State::Hang; }},
        // On grip 1187 Lara shimmies on ticks 121..137, then hangs at the inset from tick 138.
        {"l4_temple", game::Spawn{{-8771.2f, -9922.7f, 2600}, 0}, 130, 240, [](uint64_t t) {
             game::Actions a;
             a.jump = t == 5;
             a.move.x = t >= 120 && t < 260 ? 1.0f : 0.0f;
             return a;
         }, nullptr, [](const game::World& w) { return w.player().state().state == State::Shimmy; }},
        {"l4_temple", game::Spawn{{-8771.2f, -9922.7f, 2600}, 0}, 140, 240, [](uint64_t t) {
             game::Actions a;
             a.jump = t == 5;
             a.move.x = t >= 120 && t < 260 ? 1.0f : 0.0f;
             return a;
         }, nullptr, [](const game::World& w) {
             const auto& s = w.player().state();
             return s.state == State::Hang && std::abs(s.ledgeT - 248.f) < 0.1f;
         }},
        // Free climbing on l2_cliffclimb's DICE holds, mid-step (a DICE_<s>_to_<s>_<dir> clip carrying her between holds).
        {"l2_cliffclimb", game::Spawn{{-23835, -3600, 300}, 1.5707963f}, 100, 300, [](uint64_t) {
             game::Actions a;
             a.move.y = 1;
             return a;
         }, nullptr, [](const game::World& w) {
             const auto& s = w.player().state();
             return s.state == State::Climb && s.climbWarp && s.clip.find("_to_") != std::string::npos && s.clipTime > 0.1;
         }},
        // Swinging on l4_pool's ceiling anchor 5511. She walks roped along the drained goo's floor (+y, level along y): -y
        // she reaches the 64-degree slope at y -540 and stumbles off the rope; before, the back of face 5096 (normal
        // (-0.48, -0.79, -0.38)) stopped her short of it, which the one-sided sweep (tru.exe 0x461640 COLLIDE_SegmentTriangleOneSided, Wine) no longer does.
        // The hook's throw takes its 0.2 s first (setup); saved mid walk, ~20 ticks before the slope.
        {"l4_pool", game::Spawn{{4362, -400, 3300}, 0}, 20, 300, [](uint64_t t) {
             game::Actions a;
             a.move.y = t % 120 < 60 ? -1.0f : 1.0f;
             return a;
         }, [](game::World& w) {
             uint32_t depth = 0;
             const int32_t drain[] = {0, 0}; // SetLevel(0, at once): the goo (5608 kills her in it) drained to its bottom
             w.waterNative(5608, "watervolumebase", 1, drain, depth);
             w.tick({});
             w.restore(w.player().state(), 1.5707963f, 0.7f);
             if (const auto t = w.grappleTarget()) w.attachGrapple(t->pos, t->uid);
             for (int i = 0; i < 120 && w.player().state().state == State::GrappleThrow; ++i) w.tick({}); // the hook's throw
         }, [](const game::World& w) { return w.player().state().state == State::GrappleSwing; }},
        // On l1_ship_sinking_hall's ladder 234, climbing.
        {"l1_ship_sinking_hall", game::Spawn{{1480, -120, 960}, 1.5707963f}, 40, 240, [](uint64_t t) {
             game::Actions a;
             a.move.y = t < 150 ? 1.0f : 0.0f;
             return a;
         }, nullptr, [](const game::World& w) { return w.player().state().state == State::Ladder; }},
        // On l1_ship_sinking_hall's ladder 234 mid-climb: ladder_climb_up carrying her between two rungs.
        {"l1_ship_sinking_hall", game::Spawn{{1480, -120, 960}, 1.5707963f}, 50, 240, [](uint64_t t) {
             game::Actions a;
             a.move.y = t < 150 ? 1.0f : 0.0f;
             return a;
         }, nullptr, [](const game::World& w) { return w.player().state().clip == "ladder_climb_up"; }},
        // l4_traprooms pole 1336: hand over hand along it (the stick along +x with the camera behind her, yaw 90),
        // and swinging across it.
        {"l4_traprooms", game::Spawn{{14300, -21200, 6400}, 1.5707963f}, 160, 240, [](uint64_t t) {
             game::Actions a;
             a.look.y = 1e-6f; // a look held: the look-idle clock stays 0 (a spawn starts it at 7 s, 0x5FF7F0 LaraCamera_Reset), no camera force turns the camera-relative stick
             a.move.x = t < 260 ? 1.0f : 0.0f;
             return a;
         }, [](game::World& w) { // hanging square to it facing +y (the streamed spawn stands on a slope: no jump there)
             const auto& mk = w.collision().markup;
             for (size_t i = 0; i < mk.size(); ++i)
                 if (mk[i].type == 4 && mk[i].id == 1336) {
                     game::PlayerState s = w.player().state();
                     s.state = State::PoleHang, s.clip = "HPole_idleHangPerp", s.loop = true, s.clipTime = 0;
                     s.ledge = int(i), s.ledgeSeg = 0, s.ledgeT = 80, s.ledgeSide = 1, s.vel = game::vec3(0);
                     w.restore(s, 1.5707963f, 0);
                 }
         }, [](const game::World& w) {
             const auto& s = w.player().state();
             return s.state == State::PoleHang && s.polePara && s.clip == "HPole_ParaForward";
         }},
        {"l4_traprooms", game::Spawn{{14300, -21200, 6400}, 1.5707963f}, 150, 240, [](uint64_t t) {
             game::Actions a;
             a.move.y = t < 200 ? 1.0f : 0.0f;
             return a;
         }, [](game::World& w) { // hanging square to it facing +y (the streamed spawn stands on a slope: no jump there)
             const auto& mk = w.collision().markup;
             for (size_t i = 0; i < mk.size(); ++i)
                 if (mk[i].type == 4 && mk[i].id == 1336) {
                     game::PlayerState s = w.player().state();
                     s.state = State::PoleHang, s.clip = "HPole_idleHangPerp", s.loop = true, s.clipTime = 0;
                     s.ledge = int(i), s.ledgeSeg = 0, s.ledgeT = 80, s.ledgeSide = 1, s.vel = game::vec3(0);
                     w.restore(s, 1.5707963f, 0);
                 }
         },
         [](const game::World& w) { return w.player().state().clip == "HPole_swing"; }},
        // ... and mid-fling: in the air between 1336 and 1337 (Player::poleFling)
        {"l4_traprooms", game::Spawn{{14300, -21200, 6400}, 1.5707963f}, 185, 240, [](uint64_t t) {
             game::Actions a;
             a.move.y = t < 60 ? 1.0f : 0.0f;
             a.jump = t == 60;
             return a;
         }, [](game::World& w) {
             const auto& mk = w.collision().markup;
             for (size_t i = 0; i < mk.size(); ++i)
                 if (mk[i].type == 4 && mk[i].id == 1336) {
                     game::PlayerState s = w.player().state();
                     s.state = State::PoleHang, s.clip = "HPole_idleHangPerp", s.loop = true, s.clipTime = 0;
                     s.ledge = int(i), s.ledgeSeg = 0, s.ledgeT = 80, s.ledgeSide = 1, s.vel = game::vec3(0);
                     w.restore(s, 1.5707963f, 0);
                 }
         },
         [](const game::World& w) { return w.player().state().state == State::HangJump; }},
        // l4_temple perch 1190 on pillar 1191: mid-turn on the perch, then mid-way down onto the pillar.
        {"l4_temple", game::Spawn{{-6620, -12345, -1700}, 0}, 140, 240, [](uint64_t t) {
             game::Actions a;
             a.jump = t == 5;
             a.move.x = t >= 130 && t < 132 ? -1.0f : 0.0f;
             return a;
         }, nullptr, [](const game::World& w) { return w.player().state().clip.starts_with("perch_turn_right"); }},
        {"l4_temple", game::Spawn{{-6620, -12345, -1700}, 0}, 215, 240, [](uint64_t t) {
             game::Actions a;
             a.jump = t == 5;
             a.drop = t == 200;
             return a;
         }, nullptr, [](const game::World& w) { return w.player().state().clip == "pillar_attach_perch"; }},
        // l2_puzzleroom shelf 476: walked onto from its first end, back to the wall, shuffling along it.
        {"l2_puzzleroom", std::nullopt, 150, 240, [](uint64_t t) {
             game::Actions a;
             a.move.y = t < 330 ? 1.0f : 0.0f;
             return a;
         }, [](game::World& w) {
             for (const auto& m : w.collision().markup) {
                 if (m.type != 1 || m.id != 476) continue;
                 const game::vec2 d = glm::normalize(game::vec2(m.points[1] - m.points[0])), shelf(-d.y, d.x);
                 game::PlayerState s = w.player().state();
                 s.state = State::Idle, s.clip = "ng_idle", s.loop = true, s.clipTime = 0, s.vel = game::vec3(0);
                 s.pos = game::vec3(game::vec2(m.points[0]) - d * 150.0f + shelf * 88.496f, m.points[0].z);
                 s.yaw = std::atan2(d.y, d.x);
                 w.restore(s, s.yaw, 0);
             }
         }, [](const game::World& w) { return w.player().state().clip == "Wall_Hug_Shimmy_Left"; }},
        // Walking l4_temple's balance beam 1079.
        {"l4_temple", game::Spawn{{-5500, -8099, 3100}, 0}, 100, 300, [](uint64_t) {
             game::Actions a;
             a.move.y = 0.3f;
             return a;
         }, nullptr, [](const game::World& w) { return w.player().state().state == State::Beam; }},
        // ... about to fall off it (the stick held to her right), saved mid-lean; after the load she falls onto ledge 1085.
        {"l4_temple", game::Spawn{{-5500, -8099, 3100}, 0}, 280, 300, [](uint64_t t) {
             game::Actions a;
             a.look.y = 1e-6f; // a look held: the look-idle clock stays 0 (a spawn starts it at 7 s, 0x5FF7F0 LaraCamera_Reset), no camera force turns the camera-relative stick
             a.move.x = t >= 130 ? 1.0f : 0.0f; // landed and settled first
             return a;
         }, nullptr, [](const game::World& w) { return w.player().state().balance.aboutFall && w.player().state().balance.unbal > 0; }},
        // Swimming in l2_cliffclimb's open sea (l4_pool's goo kills her).
        {"l2_cliffclimb", game::Spawn{{-31000, -10000, -500}, 0}, 30, 300, [](uint64_t t) {
             game::Actions a;
             a.drop = t == 1;
             a.move = game::vec2(std::sin(float(t) * 0.03f), 1);
             return a;
         }, nullptr, [](const game::World& w) { return w.player().state().state == State::SwimUnder; }},
        // l4_pool's goo (volume 5608) kills: its script polls larabase 3 every few ticks and calls health 2 (12345).
        // Saved on a pool rock with that loop sleeping; she runs into the goo after the load and dies in both runs.
        {"l4_pool", game::Spawn{{-4190, -183, 2900}, 0}, 10, 300, [](uint64_t t) {
             game::Actions a;
             a.move.y = t >= 20 ? 1.0f : 0.0f;
             return a;
         }, nullptr, [](const game::World& w) { return !w.health().dead() && w.player().state().state == State::Idle; }},
        // Mid-cutscene: chapter 5's start, after 230_val_intro, before its handler mounts her on bike 7229 (0.6 s).
        {"l3_main_bedroom", std::nullopt, 15, 300, idle, [](game::World& w) { w.startChapter(5); },
         [](const game::World& w) { return !w.ridden(); }},
        // Riding: chapter 4's start puts her on bike 5482 (l4_trailstart), throttle on.
        {"l3_main_bedroom", std::nullopt, 90, 300, [](uint64_t) {
             game::Actions a;
             a.move.y = 1;
             return a;
         }, [](game::World& w) { w.startChapter(4); }, [](const game::World& w) { return w.player().state().state == State::Vehicle; }},
        // A thrall broken into chunks: saved before its pieces have bodies, and with them flying.
        {"l7_yggdrasil_hall01", game::Spawn{{1000, 0, 0}, 1.5707963f}, 0, 240, idle, [](game::World& w) { breakThrall(w, -1); },
         [](const game::World& w) { return brokenThrall(w) && !brokenThrall(w)->state().pieceVel.empty(); }},
        {"l7_yggdrasil_hall01", game::Spawn{{1000, 0, 0}, 1.5707963f}, 0, 240, idle, [](game::World& w) { breakThrall(w, 20); },
         [](const game::World& w) { return brokenThrall(w) && brokenThrall(w)->state().pieces.size() == 14; }},
        // l2_junglehub's chimney (WallJump.cpp): on column B's face after the leap back off ledge 796; a jump press
        // five ticks after the load leaps on to column A, where she lets go.
        {"l2_junglehub", game::Spawn{{-12400, 23250, 5900}, 3.1415927f}, 70, 240, [](uint64_t t) {
             game::Actions a;
             a.look.y = 1e-6f; // a look held: the look-idle clock stays 0 (a spawn starts it at 7 s, 0x5FF7F0 LaraCamera_Reset), no camera force turns the camera-relative stick
             if (t == 30) a.move.y = -1;
             a.jump = t == 30 || t == 75;
             return a;
         }, [](game::World& w) {
             const auto& mk = w.collision().markup;
             for (size_t i = 0; i < mk.size(); ++i)
                 if (mk[i].type == 1 && mk[i].id == 796) {
                     game::PlayerState s = w.player().state();
                     s.state = State::Hang, s.clip = "ledgeb_idle", s.loop = true, s.clipTime = 0;
                     s.ledge = int(i), s.ledgeSeg = 1, s.ledgeT = 140, s.ledgeSide = -1, s.vel = game::vec3(0);
                     w.restore(s, 3.1415927f, -0.25f);
                 }
         }, [](const game::World& w) { return w.player().state().state == State::WallJump; }},
        // Save during the transition, then repeat from the running camera track.
        {"l1_kraken_room", std::nullopt, 5, 355, idle, krakenReveal,
         [](const game::World& w) { return w.splineCameraActive() && w.activeCameraType() == 3; }},
        {"l1_kraken_room", std::nullopt, 60, 300, idle, krakenReveal,
         [](const game::World& w) { return w.splineCameraActive() && w.activeCameraType() == 8; }},
        // Roped to l4_temple post 4951 with the rope bent round statue head 5236 (loose, its bend body pulled by a tug):
        // saved mid-tug; the taps (one every 0.5 s) go on after the load until the head falls (OU-PZL-008 b).
        {"l4_temple", game::Spawn{{-2790, -14380, 3700}, 3.1415927f}, 1, 600, [](uint64_t t) {
             game::Actions a;
             a.interact = t % 30 < 12;
             return a;
         }, [](game::World& w) {
             for (int i = 0; i < 30; ++i) w.tick({});
             game::Actions press;
             press.grapple = true;
             w.tick(press);
             for (int i = 0; i < 90; ++i) w.tick({});
             for (int i = 0; i < 600 && w.player().state().pos.y < -12940.0f; ++i) {
                 game::Actions walk;
                 const float cy = w.camera().yaw;
                 walk.move = game::vec2(-std::cos(cy), std::sin(cy));
                 w.tick(walk);
             }
             while (w.ticks() % 30) w.tick({});
             game::Actions tug;
             tug.interact = true;
             for (int i = 0; i < 5; ++i) w.tick(tug); // into the first tug, as the input goes on
         }, [](const game::World& w) {
             const auto& s = w.player().state();
             return w.player().ropeTugging() && s.ropeBends && s.ropeBendOn[0] == 5236 && w.script().find(5236)->loose;
         }},
    };
    const auto dump = [](const game::World& w) {
        const std::string s = save::serialize(save::capture(w));
        return nlohmann::json::parse(s.substr(s.find('\n') + 1));
    };
    for (size_t ci = 0; ci < std::size(cases); ++ci) {
        const auto& c = cases[ci];
        const std::string label = std::string(c.unit) + " (case " + std::to_string(ci) + ")";
        const auto make = [&] {
            auto w = std::make_unique<game::World>(load, c.unit, anims, c.spawn);
            w->script().setBigfile(&bf);
            w->enemies().setBigfile(&bf);
            w->onCinematic = [](const std::string&, bool) {};
            return w;
        };
        auto w = make();
        if (c.setup) c.setup(*w);
        for (int i = 0; i < c.n; ++i) w->tick(c.input(w->ticks()));
        if (c.saving) EXPECT_TRUE(c.saving(*w)) << label << ": not in the state to save in (" << game::stateName(w->player().state().state) << ")";
        const auto bytes = save::serialize(save::capture(*w));
        auto l = make();
        save::apply(save::parse(bytes), *l);
        const auto compare = [&](const std::string& when) {
            const auto a = dump(*w), b = dump(*l);
            if (a == b) return;
            const auto patch = nlohmann::json::diff(a, b);
            std::string lines;
            for (size_t i = 0; i < patch.size() && i < 40; ++i) {
                const nlohmann::json::json_pointer at(patch[i].at("path").get<std::string>());
                lines += patch[i].at("path").get<std::string>() + ": " + (a.contains(at) ? a.at(at).dump().substr(0, 200) : "-") +
                         " / loaded " + (b.contains(at) ? b.at(at).dump().substr(0, 200) : "-") + "\n";
            }
            ADD_FAILURE() << label << " " << when << ": " << patch.size() << " differences (uninterrupted / loaded):\n" << lines;
        };
        // A just-loaded World holds the saved physics state until its first step: compared from the first tick on.
        bool died = false; // in both runs: the per-tick hashes match
        for (int i = 0; i < c.m; ++i) {
            w->tick(c.input(w->ticks())), l->tick(c.input(l->ticks()));
            died |= w->health().dead() && l->health().dead();
            if (l->stateHash() != w->stateHash()) { // the first tick that differs, and how
                const auto pa = w->stateParts(), pb = l->stateParts();
                std::string parts = pa.size() == pb.size() ? "" : "part counts differ\n";
                for (size_t k = 0; k < pa.size() && k < pb.size(); ++k)
                    if (pa[k] != pb[k]) parts += pa[k].first + (pa[k].first == pb[k].first ? "" : " / loaded " + pb[k].first) + "\n";
                ADD_FAILURE() << label << ": the hash differs " << i + 1 << " ticks after the load in\n" << parts;
                compare("then");
                break;
            }
        }
        compare("at the end");
        for (auto* world : {w.get(), l.get()})
            EXPECT_TRUE(world->script().failures().empty()) << label << testing::PrintToString(world->script().failures());
        if (c.spawn && c.spawn->pos.x == -4190) EXPECT_TRUE(died) << label << ": the goo case dies in both runs after the load";
        if (std::string_view(c.unit) == "l1_ship_exterior") // the run did fight: a merc is down
            EXPECT_TRUE(std::ranges::any_of(w->enemies().all(), [](const auto& e) { return e->state().mode == game::ai::Mode::Dead; }));
    }
}

// Breakable urns (docs/GAMEPLAY.md "Breakables"): a Mjolnir hit on l7_yggdrasil_hall01 urn 8814 (ar_pt_weightbreak_b:
// section health 30, trigger 17 on any damage) breaks it: state 2 (collision off), fx_smash for 1 s, state 1
// (removed). A save after that loads it broken.
TEST(StreamReal, MjolnirHitBreaksUrnAndItStaysBroken) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    game::World w(load, "l7_yggdrasil_hall01", anims);
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 30; ++i) w.tick({});
    const auto* urn = w.script().find(8814);
    ASSERT_TRUE(urn);
    ASSERT_TRUE(w.uberState(8814));
    EXPECT_EQ((*w.uberState(8814))[0], 0u);
    // What the pound's outer ring (game::kPoundRings) deals 600 units away: 400 - 300 * 100 / 2500 = 388, class 13
    // (World::groundPound; Combat.MjolnirCycleSwingAndGroundPound covers the rings). A bolt hit is the same call.
    w.damageObject(8814, 388, 13);
    w.tick({});
    EXPECT_EQ((*w.uberState(8814))[0], 2u) << "broken: collision off, then fx_smash (transition 2 -> 1)";
    for (int i = 0; i < 70; ++i) w.tick({});
    EXPECT_EQ((*w.uberState(8814))[0], 1u);
    EXPECT_TRUE(w.removedObjects().contains(8814));
    EXPECT_FALSE(w.removedObjects().contains(8815)); // the hall's other urn, untouched
    const auto bytes = save::serialize(save::capture(w));

    game::World fresh(load, "l7_yggdrasil_hall01", anims);
    fresh.script().setBigfile(&bf);
    fresh.onCinematic = [](const std::string&, bool) {};
    save::apply(save::parse(bytes), fresh);
    for (int i = 0; i < 5; ++i) fresh.tick({});
    ASSERT_TRUE(fresh.uberState(8814));
    EXPECT_EQ((*fresh.uberState(8814))[0], 1u);
    EXPECT_TRUE(fresh.removedObjects().contains(8814));
    EXPECT_FALSE(fresh.removedObjects().contains(8815));
}

// The New Game flow in the prologue (tru.exe under Wine, 2026-10-30, wmem trace; l3_main_bedroom = ours + (9622, 333,
// -2977)): after 001_pro_corridor Lara stands on the player intro 4456 facing down the corridor (-y), the camera 1261
// behind her; running down the corridor she climbs onto the 253-high debris slab (ledge 974) without a jump, in 0.27 s;
// across the slab and off its far side, over the rubble (a 50 step, a 101 step), a standing jump catches the 725-high
// wall's ledge 973 and she climbs it; then up the bedroom staircase. Fire volumes on the way hurt her as in the original.
TEST(StreamReal, PrologueCorridorToStaircase) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const auto newGame = [&] {
        auto w = std::make_unique<game::World>([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom",
                                               game::AnimLibrary(anims));
        w->script().setBigfile(&bf);
        w->enemies().setBigfile(&bf);
        std::vector<std::string> played;
        w->onCinematic = [&](const std::string& n, bool) { played.push_back(n); };
        w->startChapter(0);
        for (int i = 0; i < 30; ++i) w->tick({});
        EXPECT_EQ(played, std::vector<std::string>{"001_pro_corridor"});
        w->onCinematic = nullptr;
        return w;
    };
    // Steers the camera-relative stick at a world point; true once within `reach` (120).
    const auto toward = [](game::World& w, glm::vec2 at, float stick = 1, float reach = 120) {
        const glm::vec2 d = at - glm::vec2(w.player().state().pos);
        if (glm::length(d) < reach) return true;
        const float cy = w.camera().yaw;
        game::Actions a;
        a.move = stick * glm::vec2(glm::dot(glm::normalize(d), glm::vec2(std::sin(cy), -std::cos(cy))),
                                   glm::dot(glm::normalize(d), glm::vec2(std::cos(cy), std::sin(cy))));
        w.tick(a);
        return false;
    };
    auto w = newGame();
    const auto& s = w->player().state();
    EXPECT_LT(glm::distance(glm::vec2(s.pos), glm::vec2(-4263.5f, 5958.5f)), 5.0f);
    EXPECT_NEAR(s.yaw, -1.5708f, 0.05f);
    EXPECT_GT(w->camera().position.y - s.pos.y, 1000.0f) << "camera behind her, looking down the corridor";
    EXPECT_NEAR(w->camera().position.x, s.pos.x, 50.0f);
    // Run down the corridor onto the slab, the stick straight forward in the starting view (the camera drags after her).
    int climbTicks = 0;
    bool hurdled = false;
    game::Actions run;
    run.move = {0, 1};
    const float yaw0 = w->camera().yaw;
    for (int t = 0; t < 400 && !(hurdled && s.state != game::State::ClimbUp); ++t) {
        w->tick(fixedCamera(*w, run, yaw0));
        ASSERT_NE(s.state, game::State::Fall) << "tick " << t << " at " << s.pos.x << "," << s.pos.y;
        if (s.state == game::State::ClimbUp) hurdled |= s.clip == "hurdle_low_onto" && s.clipMix == "hurdle_low_onto_100", ++climbTicks; // request 132
    }
    EXPECT_TRUE(hurdled);
    EXPECT_LE(climbTicks, 20); // 0.3 s
    EXPECT_NEAR(s.pos.z, 336, 8) << "on the slab";
    // Across it, off its far side, over the rubble to the high wall. The run loop turns at 1.755 rad/s (a circle of some
    // 700 units at the run's speed), so she comes round the last corner wide, along the wall (y -4385) on the 137-high
    // step, and the rubble's top (225 and rising from x -8370) lies a stride further in: the last point is met at 100.
    for (const glm::vec3 at : {glm::vec3(-4700, -300, 120), {-6000, -300, 120}, {-7300, -300, 120}, {-8050, -2000, 120},
                               {-8100, -3600, 120}, {-8300, -4100, 120}, {-8300, -4380, 120}, {-8470, -4330, 100}})
        for (int t = 0; t < 600 && !toward(*w, glm::vec2(at), 1, at.z); ++t) ASSERT_NE(s.state, game::State::Dead);
    EXPECT_NEAR(s.pos.z, 230, 15) << "on the rubble";
    game::Actions face; // a light stick turns her to the wall (-y)
    face.move = 0.2f * glm::vec2(glm::dot(glm::vec2(0, -1), glm::vec2(std::sin(w->camera().yaw), -std::cos(w->camera().yaw))),
                                 glm::dot(glm::vec2(0, -1), glm::vec2(std::cos(w->camera().yaw), std::sin(w->camera().yaw))));
    for (int t = 0; t < 6; ++t) w->tick(face);
    game::Actions jump;
    jump.jump = true;
    for (int i = 0; i < 2; ++i) { // a standing jump catches ledge 973; jump again climbs up
        w->tick(jump);
        for (int t = 0; t < 90; ++t) w->tick({});
    }
    EXPECT_NEAR(s.pos.z, 807, 8) << "on top of the wall";
    for (const glm::vec2 at : {glm::vec2(-8300, -5000), {-8300, -5600}, {-8100, -7600}})
        for (int t = 0; t < 600 && !toward(*w, at); ++t) ASSERT_NE(s.state, game::State::Dead);
    EXPECT_GT(s.pos.z, 1700.0f) << "up the staircase";
    // Walking into the slab: the same request 132 (the player state chart has no walk / run split for a low ledge: S958),
    // onto the top as well.
    w = newGame();
    const auto& s2 = w->player().state();
    bool walkHurdle = false;
    for (int t = 0; t < 2000 && !(walkHurdle && s2.state != game::State::ClimbUp); ++t) {
        toward(*w, {-4400, -300}, 0.3f);
        ASSERT_NE(s2.state, game::State::Fall) << "tick " << t << " at " << s2.pos.x << "," << s2.pos.y << "," << s2.pos.z;
        walkHurdle |= s2.clip == "hurdle_low_onto";
    }
    EXPECT_TRUE(walkHurdle);
    EXPECT_NEAR(s2.pos.z, 336, 8);
}



// The controller's button timing (game::Buttons: down / edge / time since the change / buffered press) is part of the
// save: a game saved with Interact held and Jump just pressed continues with the same timing, and a save without the
// block loads with every button marked held (no press edge on the first tick).
TEST(Save, ButtonTimingRoundTrip) {
    game::World w(syntheticUnit, "a", syntheticAnims(), game::Spawn{{1500, 0, 0}, 0});
    game::Actions a;
    a.interact = true;
    for (int i = 0; i < 40; ++i) w.tick(a);
    a.drop = true;
    w.tick(a);
    const game::Buttons b = w.player().state().buttons;
    EXPECT_TRUE(b.interact.down);
    EXPECT_FALSE(b.interact.edge);
    EXPECT_NEAR(b.interact.time, 40 / 60.0f, 1e-4f);
    EXPECT_TRUE(b.drop.pressed());
    EXPECT_GT(b.drop.buffer, 0);
    EXPECT_FALSE(b.jump.down);
    const auto bytes = save::serialize(save::capture(w));
    const uint64_t hash = w.stateHash();
    for (int i = 0; i < 30; ++i) w.tick({});
    EXPECT_NE(w.stateHash(), hash);
    save::apply(save::parse(bytes), w);
    const game::Buttons r = w.player().state().buttons;
    for (const auto& [x, y] : {std::pair{&r.jump, &b.jump}, {&r.interact, &b.interact}, {&r.drop, &b.drop}, {&r.grapple, &b.grapple}}) {
        EXPECT_EQ(x->down, y->down);
        EXPECT_EQ(x->edge, y->edge);
        EXPECT_EQ(x->time, y->time);
        EXPECT_EQ(x->buffer, y->buffer);
    }
    EXPECT_EQ(w.stateHash(), hash);
    const std::string text(bytes.begin(), bytes.end());
    auto doc = nlohmann::json::parse(text.substr(text.find('\n') + 1));
    ASSERT_TRUE(doc.at("player").at("controller").contains("buttons"));
    doc["player"]["controller"].erase("buttons"); // an older save
    doc["player"]["controller"].erase("droppedPole");
    doc["player"]["controller"].erase("fallStall");
    save::apply(save::parse(withHeader(save::kVersion, doc.dump())), w);
    const game::Buttons& o = w.player().state().buttons;
    EXPECT_TRUE(o.jump.down && o.interact.down && o.drop.down && o.grapple.down);
    game::Actions jump;
    jump.jump = true;
    w.tick(jump);
    EXPECT_FALSE(w.player().state().buttons.jump.pressed()) << "held through the load: no press edge";
}

// ---- planar-joint rigid bodies (World::posePlanarTurns): a load keeps l4_traprooms' thrones turned into their joint limit ----
TEST(StreamReal, TrapRoomsThroneTurnSurvivesALoad) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    const auto make = [&] {
        auto w = std::make_unique<game::World>(load, "l4_traprooms", anims, game::Spawn{{14300, -21328, 6400}, glm::radians(90.0f)});
        w->script().setBigfile(&bf);
        w->enemies().setBigfile(&bf);
        w->onCinematic = [](const std::string&, bool) {};
        return w;
    };
    const auto turn = [](const game::World& v) {
        const script::Object* o = v.script().find(5711);
        return o ? glm::degrees(std::atan2(o->body[0][1], o->body[0][0])) : 999.0f;
    };
    auto w = make();
    for (int i = 0; i < 90; ++i) w->tick({}); // its constructor waits 0.5 s
    ASSERT_NEAR(turn(*w), -88.0f, 2.5f);
    auto l = make();
    save::apply(save::parse(save::serialize(save::capture(*w))), *l);
    ASSERT_TRUE(l->physics().lastRestoreApplied());
    for (int uid : {5709, 5710, 5711, 5712}) {
        const auto shapes = [uid](const auto& d) { return d.id == uid && d.shape; };
        const auto count = std::ranges::count_if(w->collision().dynamics, shapes);
        ASSERT_GT(count, 0);
        EXPECT_EQ(std::ranges::count_if(l->collision().dynamics, shapes), count) << uid;
    }
    l->tick({}); // (one tick: far shorter than the constructor's 0.5 s wait, which does not run again)
    EXPECT_NEAR(turn(*l), turn(*w), 1e-4f);
}
