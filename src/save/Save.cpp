// Save games: World capture/apply, versioned JSON + CRC32 header, atomic file replace with a backup.
#include "save/Save.hpp"

#include "config/Config.hpp"

#include <zlib.h>

#include <fcntl.h>
#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace ou::save {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

constexpr std::string_view kMagic = "OUSAVE";

json vec(game::vec3 v) { return json::array({v.x, v.y, v.z}); }
game::vec3 vec(const json& j) {
    if (!j.is_array() || j.size() != 3) throw SaveError("expected [x, y, z]");
    return {j[0].get<float>(), j[1].get<float>(), j[2].get<float>()};
}

game::State stateFromName(const std::string& name) {
    // stateName() returns "unknown" past the last state.
    for (int i = 0; i < 256; ++i) {
        const auto n = game::stateName(game::State(i));
        if (n == "unknown") break;
        if (n == name) return game::State(i);
    }
    throw SaveError("unknown player state '" + name + "'");
}

json toJson(const SaveGame& s) {
    const auto& p = s.player;
    json ledge = nullptr;
    if (!s.ledgeUnit.empty())
        ledge = {{"unit", s.ledgeUnit}, {"index", s.ledgeIndex}, {"seg", p.ledgeSeg}, {"t", p.ledgeT}, {"side", p.ledgeSide}};
    json water = nullptr;
    if (!s.waterUnit.empty()) water = {{"unit", s.waterUnit}, {"index", s.waterIndex}};
    json reveal = json::object();
    for (const auto& [unit, points] : s.reveal) {
        json& a = reveal[unit] = json::array();
        for (const auto& q : points) a.push_back(vec(q));
    }
    json cp = nullptr;
    if (s.checkpoint) cp = {{"unit", s.checkpoint->unit}, {"id", s.checkpoint->id}};
    return {
        {"unit", s.unit},
        {"ticks", s.ticks},
        // An older build must reject a checkpoint-only save instead of placing Lara at a fictitious live position.
        {"player", {{"state", s.resumeAtCheckpoint ? "checkpoint" : std::string(game::stateName(p.state))}, {"pos", vec(p.pos)}, {"yaw", p.yaw}, {"vel", vec(p.vel)},
                    {"clip", p.clip}, {"clipTime", p.clipTime}, {"clipStart", p.clipStart}, {"clipRate", p.clipRate}, {"loop", p.loop},
                    {"ledge", ledge}, {"runJump", p.runJump}, {"regrabCooldown", p.regrabCooldown},
                    {"water", water}, {"pitch", p.pitch}, {"fallStartZ", p.fallStartZ}, {"controller", s.controller}}},
        {"camera", [&] {
             json c = {{"yaw", s.cameraYaw}, {"pitch", s.cameraPitch}};
             if (s.cameraSeenYaw) c["seen"] = *s.cameraSeenYaw;
             return c;
         }()},
        {"runtime", s.runtime},
        {"chart", s.chart},
        {"checkpoint", cp},
        {"checkpointSave", s.checkpointSave},
        {"collected", s.collected},
        {"born", s.born},
        {"chapter", s.chapter},
        {"found", s.found},
        {"grenades", s.grenades ? json(*s.grenades) : json(nullptr)},
        {"flashlight", s.flashlight},
        {"treasureHunt", s.treasureHunt},
        {"outfit", s.outfit},
        {"health", s.health ? json(*s.health) : json(nullptr)},
        {"tailoring", s.tailoring ? json{s.tailoring->enemyHealth, s.tailoring->ammo, s.tailoring->laraHealth, s.tailoring->savingGrab,
                                         s.tailoring->unknown}
                                  : json(nullptr)},
        {"script", s.script},
        {"enemies", s.enemies},
        {"vehicles", s.vehicles},
        {"combat", s.combat},
        {"objects", s.objects},
        {"reveal", reveal},
    };
}

// Version 1 (development draft, docs/SAVES.md): no camera/collected/script, checkpoint was a bare intro id in
// the save's unit, player had only state/pos/yaw.
json migrate1to2(json j) {
    if (j.contains("checkpoint") && j["checkpoint"].is_number_integer())
        j["checkpoint"] = {{"unit", j.at("unit")}, {"id", j["checkpoint"]}};
    return j;
}

// Version 2 had no checkpoint save (a death kept the world as it was): none, so the state the load's first tick ends
// with stands in for it (World::tick).
json migrate2to3(json j) {
    j["checkpointSave"] = nullptr;
    return j;
}

void validateStream(const json& runtime, uint64_t ticks, const std::string& unit = {}) {
    if (!runtime.contains("stream")) return;
    const auto& stream = runtime.at("stream");
    const auto& loaded = stream.at("loaded");
    if (!loaded.is_array() || loaded.empty()) throw SaveError("empty saved stream");
    std::set<std::string> names;
    for (const auto& row : loaded) {
        if (!row.is_array() || row.size() != 2 || !names.insert(row.at(0).get<std::string>()).second)
            throw SaveError("bad saved stream unit");
        const auto p = vec(row.at(1));
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) throw SaveError("bad saved stream origin");
    }
    if (names.contains("") || (!unit.empty() && !names.contains(unit))) throw SaveError("missing saved stream unit");
    if (stream.contains("pending")) {
        if (!stream.at("pending").is_array()) throw SaveError("bad saved stream queue");
        for (const auto& row : stream.at("pending")) {
            if (!row.is_array() || row.size() != 3 || !row.at(1).is_string() || !row.at(2).is_number_unsigned() ||
                !names.insert(row.at(0).get<std::string>()).second)
                throw SaveError("bad pending stream unit");
            const auto due = row.at(2).get<uint64_t>();
            if (due > ticks && due - ticks > game::World::kStreamTicks) throw SaveError("bad pending stream deadline");
        }
    }
}

SaveGame fromJson(const json& j) {
    SaveGame s;
    s.unit = j.at("unit").get<std::string>();
    if (s.unit.empty()) throw SaveError("empty unit");
    s.ticks = j.value("ticks", uint64_t(0));
    const json& p = j.at("player");
    auto& ps = s.player;
    const auto state = p.at("state").get<std::string>();
    s.resumeAtCheckpoint = state == "checkpoint";
    if (!s.resumeAtCheckpoint) ps.state = stateFromName(state);
    ps.pos = vec(p.at("pos"));
    ps.yaw = p.at("yaw").get<float>();
    if (p.contains("vel")) ps.vel = vec(p["vel"]);
    ps.clip = p.value("clip", std::string("ng_idle"));
    ps.clipTime = p.value("clipTime", 0.0);
    ps.clipStart = p.value("clipStart", 0.0);
    ps.clipRate = p.value("clipRate", 1.0f);
    ps.loop = p.value("loop", true);
    ps.runJump = p.value("runJump", false);
    ps.regrabCooldown = p.value("regrabCooldown", 0.0f);
    ps.buttons.hold(); // no press edge on the first tick; a controller block restores their timing
    ps.pitch = p.value("pitch", 0.0f);
    ps.fallStartZ = p.value("fallStartZ", ps.pos.z); // older saves: falls count from where she stands
    s.controller = p.value("controller", json(nullptr));
    if (!s.controller.is_null() && !s.controller.is_object()) throw SaveError("player controller is not an object");
    if (const auto w = p.find("water"); w != p.end() && !w->is_null())
        s.waterUnit = w->at("unit").get<std::string>(), s.waterIndex = w->at("index").get<int>();
    if (const auto l = p.find("ledge"); l != p.end() && !l->is_null()) {
        s.ledgeUnit = l->at("unit").get<std::string>();
        s.ledgeIndex = l->at("index").get<int>();
        ps.ledgeSeg = l->at("seg").get<int>();
        ps.ledgeT = l->at("t").get<float>();
        ps.ledgeSide = l->at("side").get<float>();
    } else if (s.controller.contains("detachedLedge")) {
        const auto& last = s.controller.at("detachedLedge");
        if (!last.is_array() || last.size() != 3) throw SaveError("invalid detached ledge");
        ps.ledgeSeg = last.at(0).get<int>();
        ps.ledgeT = last.at(1).get<float>();
        ps.ledgeSide = last.at(2).get<float>();
    }
    if (const auto c = j.find("camera"); c != j.end()) {
        s.cameraYaw = c->at("yaw").get<float>();
        s.cameraPitch = c->at("pitch").get<float>();
        if (const auto seen = c->find("seen"); seen != c->end()) s.cameraSeenYaw = seen->get<float>();
        s.runtime = j.value("runtime", json(nullptr)); // written beside the camera angles
        validateStream(s.runtime, s.ticks, s.unit);
        s.chart = j.value("chart", json(nullptr));
    } else {
        s.cameraYaw = ps.yaw;
    }
    if (const auto c = j.find("checkpoint"); c != j.end() && !c->is_null())
        s.checkpoint = game::CheckpointRef{c->at("unit").get<std::string>(), c->at("id").get<int32_t>()};
    s.collected = j.value("collected", std::set<int32_t>{});
    s.born = j.value("born", std::set<int32_t>{});
    s.chapter = j.value("chapter", std::max(0, game::chapterOfUnit(s.unit)));
    s.found = j.value("found", std::array<int, 3>{});
    if (const auto g = j.find("grenades"); g != j.end() && !g->is_null()) s.grenades = std::max(0, g->get<int>());
    s.flashlight = j.value("flashlight", false);
    s.treasureHunt = j.value("treasureHunt", false);
    s.outfit = j.value("outfit", std::string{});
    if (s.outfit.size() > 64 || s.outfit.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos)
        throw SaveError("bad outfit " + s.outfit);
    if (const auto h = j.find("health"); h != j.end() && !h->is_null()) {
        s.health = h->get<float>();
        if (!(*s.health > 0 && *s.health < 1e6f)) throw SaveError("bad health " + h->dump());
    }
    if (const auto t = j.find("tailoring"); t != j.end() && !t->is_null()) { // levels: enemy health, ammo, Lara's health, grab, ?
        const auto v = t->get<std::vector<int>>();
        if (v.size() != 5 || std::any_of(v.begin(), v.end(), [](int l) { return l < 0 || l > 2; })) throw SaveError("bad tailoring " + t->dump());
        s.tailoring = game::Tailoring{v[0], v[1], v[2], v[3], v[4]};
    }
    if (s.chapter < 0 || s.chapter >= int(game::kChapters.size())) throw SaveError("bad chapter " + std::to_string(s.chapter));
    s.script = j.value("script", json::object());
    if (!s.script.is_object()) throw SaveError("script state is not an object");
    s.enemies = j.value("enemies", json(nullptr));
    if (!s.enemies.is_null() && !s.enemies.is_object()) throw SaveError("enemy state is not an object");
    s.vehicles = j.value("vehicles", json(nullptr));
    if (!s.vehicles.is_null() && !s.vehicles.is_object()) throw SaveError("vehicle state is not an object");
    s.combat = j.value("combat", json(nullptr));
    if (!s.combat.is_null() && !s.combat.is_object()) throw SaveError("combat state is not an object");
    s.objects = j.value("objects", json(nullptr));
    if (!s.objects.is_null() && !s.objects.is_object()) throw SaveError("object state is not an object");
    s.checkpointSave = j.value("checkpointSave", json(nullptr));
    if (s.resumeAtCheckpoint && s.checkpointSave.is_null()) throw SaveError("missing checkpoint save");
    if (!s.checkpointSave.is_null()) { // World::serializeCheckpoint's shape (World::respawn reads it)
        const json& c = s.checkpointSave;
        const auto has = [&](const char* key, bool (json::*is)() const noexcept) { return c.contains(key) && (c[key].*is)(); };
        bool ok = c.is_object() && has("ticks", &json::is_number_unsigned) && has("collected", &json::is_array) && has("born", &json::is_array) &&
                  has("found", &json::is_array) && c["found"].size() == 3 && has("grenades", &json::is_number_integer) &&
                  has("flashlight", &json::is_boolean);
        for (const char* key : {"script", "enemies", "vehicles", "combat", "objects", "runtime"}) ok = ok && has(key, &json::is_object);
        ok = ok && c["runtime"].contains("playerUnit") && c["runtime"]["playerUnit"].is_string() && c["runtime"].contains("hingeLimits");
        if (ok) validateStream(c["runtime"], c["ticks"].get<uint64_t>());
        if (c.contains("startUnit")) {
            const auto unit = c["startUnit"].get<std::string>();
            ok = ok && !unit.empty() && unit.find_first_of("/\\") == std::string::npos;
        }
        if (c.contains("startSpawn")) {
            const auto& p = c["startSpawn"];
            ok = ok && p.is_array() && p.size() == 5 && p[0].is_number() && p[1].is_number() && p[2].is_number() &&
                 p[3].is_number() && p[4].is_boolean();
        }
        if (c.contains("saveTarget"))
            ok = ok && c["saveTarget"].is_number_integer() && c["saveTarget"] > 0 && c["saveTarget"] <= 65535;
        if (s.resumeAtCheckpoint) {
            // These fields also drive menu previews and Treasure Hunt protection. A mismatched header must
            // not be allowed to replace a completed archive with a different inventory on load.
            ok = ok && s.unit == (s.checkpoint ? s.checkpoint->unit : c.at("startUnit").get<std::string>()) &&
                 c.at("ticks") == s.ticks && c.at("collected") == json(s.collected) && c.at("born") == json(s.born) &&
                 c.at("found") == json(s.found) && s.grenades && c.at("grenades") == *s.grenades && c.at("flashlight") == s.flashlight;
        }
        if (!ok) throw SaveError("bad checkpoint save");
    }
    if (const auto r = j.find("reveal"); r != j.end() && r->is_object())
        for (const auto& [unit, points] : r->items())
            for (const auto& q : points) s.reveal[unit].push_back(vec(q));
    return s;
}

void fsyncPath(const fs::path& p, int flags) {
    const int fd = ::open(p.c_str(), flags);
    if (fd < 0) throw SaveError("cannot open " + p.string() + " for fsync");
    const int r = ::fsync(fd);
    ::close(fd);
    if (r != 0) throw SaveError("fsync " + p.string() + " failed");
}

json markupRef(const game::World& w, int index) {
    const auto owner = w.markupOwner(index);
    return owner ? json{owner->first, owner->second} : json(nullptr);
}

json vec2j(game::vec2 v) { return json::array({v.x, v.y}); }
game::vec2 vec2j(const json& j) { return {j.at(0).get<float>(), j.at(1).get<float>()}; }

// player.controller: the PlayerState fields the player block above leaves out. `p` in the world frame.
json controllerJson(const game::World& w, const game::PlayerState& p) {
    const game::Buttons& b = p.buttons;
    const auto& h = p.hurdle;
    json bends = json::array();
    for (size_t i = 0; i < p.ropeBends; ++i) // a bend on an object: that object and the bend in its collider frame
        bends.push_back(p.ropeBendOn[i] ? json::array({vec(p.ropeBend[i]), p.ropeBendClear[i], p.ropeBendOn[i], vec(p.ropeBendLocal[i])})
                                        : json::array({vec(p.ropeBend[i]), p.ropeBendClear[i]}));
    return {{"clipMix", p.clipMix}, {"mix", p.mix}, {"mirror", p.mirror},
            {"hurdle", {int(h.next), h.mix, h.alt, h.draw, vec2j(h.drawOff), vec(h.edge), vec2j(h.out), h.h, h.endZ,
                        markupRef(w, h.farLedge), h.farSeg, h.farT, h.farSide}},
            {"savingGrab", p.savingGrab}, {"flight", p.flight}, {"fallHeight", p.fallHeight},
            {"buttons", {{b.jump.down, b.jump.edge, b.jump.time, b.jump.buffer}, {b.interact.down, b.interact.edge, b.interact.time, b.interact.buffer}, {b.drop.down, b.drop.edge, b.drop.time, b.drop.buffer}, {b.grapple.down, b.grapple.edge, b.grapple.time, b.grapple.buffer}}},
            {"droppedPole", markupRef(w, p.droppedPole)},
            {"fallStall", p.fallStall}, {"runOffHold", p.runOffHold},
            {"landTime", p.landTime}, {"grappleRecoil", p.grappleRecoil}, {"grappleUnequip", p.grappleUnequip},
            {"prepTime", p.prepTime}, {"prepRun", p.prepRun}, {"prepInPlace", p.prepInPlace},
            {"pullWait", p.pullWait},
            {"runTime", p.runTime},
            {"airBrake", {vec2j(p.jumpVel0), p.jumpStick0}},
            {"aim", {markupRef(w, p.aimMarkup), p.aimSeg, p.aimT, p.aimSide, p.aimLeft, p.aimPerch}},
            {"jumpQuery", p.jumpQuery},
            {"aimFlags", p.aimFlags}, {"aimClass", p.aimClass},
            {"beamStopped", p.beamStopped}, {"fastAgain", p.fastAgain}, {"takeOffWait", p.takeOffWait},
            {"climb", {markupRef(w, p.climbHold), p.climbStance, p.climbWarp, vec(p.climbNormal), vec(p.climbFrom),
                       vec(p.climbTo), p.climbYawFrom, p.climbYawTo}},
            {"grapple", {p.grappleUid, vec(p.grappleAnchor), p.ropeLength, int(p.grappleKind), bends, p.ropeMax,
                         {p.stroke.ticks, p.stroke.slow, p.stroke.pitch, p.stroke.effort, p.stroke.carrierSpeed}, p.previousRope,
                         vec(p.grappleHitOffset), p.wallDriveTicks}},
            {"sprintUsed", p.sprintUsed}, {"polePara", p.polePara}, {"swimSpeed", p.swimSpeed},
            {"wallJump", {vec(p.jumpStart), p.jumpTime, p.jumpAimed, p.wallJumps, p.wallTime,
                          vec(p.jumpFromLedge ? p.jumpLedge : game::vec3(0)), p.jumpFromLedge}},
            {"balance", {p.balance.build, p.balance.aboutFall, p.balance.grace, p.balance.unbal, p.balance.bal, p.balance.notImprove,
                         p.balance.full, p.balance.clock, p.balance.lastFlip, p.balance.period, p.balance.ref, p.balance.stickYaw,
                         p.balance.blend, p.balance.lean, p.balance.side, p.balance.osc, p.balance.fall}}};
}

// Into `p` (the saved world frame). Throws json / SaveError on a malformed block.
void applyController(const json& c, const game::World& w, game::PlayerState& p) {
    const auto ref = [&](const json& r) {
        if (r.is_null()) return -1;
        const int i = w.markupIndex(r.at(0).get<std::string>(), r.at(1).get<int>());
        if (i < 0 && !r.at(0).get<std::string>().starts_with('@')) throw SaveError("markup " + r.dump() + " is not loaded");
        return i;
    };
    p.clipMix = c.at("clipMix").get<std::string>(), p.mix = c.at("mix").get<float>(), p.mirror = c.value("mirror", false);
    const auto& h = c.at("hurdle");
    auto& d = p.hurdle;
    const int next = h.at(0).get<int>();
    if (next < 0 || next > game::PlayerState::Hurdle::Down) throw SaveError("bad hurdle " + h.dump());
    d.next = game::PlayerState::Hurdle::Next(next), d.mix = h.at(1), d.alt = h.at(2), d.draw = h.at(3), d.drawOff = vec2j(h.at(4));
    d.edge = vec(h.at(5)), d.out = vec2j(h.at(6)), d.h = h.at(7), d.endZ = h.at(8), d.farLedge = ref(h.at(9));
    d.farSeg = h.at(10), d.farT = h.at(11), d.farSide = h.at(12);
    p.savingGrab = c.at("savingGrab"), p.flight = c.at("flight"), p.fallHeight = c.at("fallHeight");
    p.buttons.hold(); // older saves: as held (no press edge on the first tick)
    if (const auto bt = c.find("buttons"); bt != c.end()) {
        if (!bt->is_array() || bt->size() != 4) throw SaveError("bad buttons " + bt->dump());
        game::ButtonTime* const all[4] = {&p.buttons.jump, &p.buttons.interact, &p.buttons.drop, &p.buttons.grapple};
        for (size_t i = 0; i < 4; ++i) {
            const json& e = bt->at(i);
            if (!e.is_array() || e.size() != 4) throw SaveError("bad buttons " + bt->dump());
            all[i]->down = e.at(0), all[i]->edge = e.at(1), all[i]->time = e.at(2), all[i]->buffer = e.at(3);
        }
    }
    p.droppedPole = c.contains("droppedPole") ? ref(c.at("droppedPole")) : -1;
    p.fallStall = c.value("fallStall", 0.0f), p.runOffHold = c.value("runOffHold", 0.0f);
    p.landTime = c.value("landTime", 0.0f);
    p.grappleRecoil = c.value("grappleRecoil", -1.0f), p.grappleUnequip = c.value("grappleUnequip", -1.0f);
    p.prepTime = c.value("prepTime", 0.0f), p.prepRun = c.value("prepRun", 0.0f), p.prepInPlace = c.value("prepInPlace", false);
    p.pullWait = c.value("pullWait", -1.0f);
    p.runTime = c.value("runTime", 1.0f); // older saves: a run long enough for the running stop
    p.jumpVel0 = game::vec2(p.vel), p.jumpStick0 = 0; // older saves: the flight as it is
    if (const auto ab = c.find("airBrake"); ab != c.end()) p.jumpVel0 = vec2j(ab->at(0)), p.jumpStick0 = ab->at(1);
    p.aimMarkup = -1, p.aimSeg = 0, p.aimT = 0, p.aimSide = 1, p.aimLeft = 0, p.aimPerch = false; // older saves: unaimed
    if (const auto am = c.find("aim"); am != c.end()) {
        if (!am->is_array() || am->size() != 6) throw SaveError("bad aim " + am->dump());
        p.aimMarkup = ref(am->at(0)), p.aimSeg = am->at(1), p.aimT = am->at(2), p.aimSide = am->at(3), p.aimLeft = am->at(4);
        p.aimPerch = am->at(5);
    }
    p.jumpQuery = c.value("jumpQuery", uint8_t(0)); // older saves: none (the player data's fall heights)
    p.aimFlags = c.value("aimFlags", uint16_t(0));
    p.aimClass = c.value("aimClass", int8_t(0));
    p.beamStopped = c.value("beamStopped", false);
    p.fastAgain = c.value("fastAgain", false);
    p.takeOffWait = c.value("takeOffWait", 0.0f);
    const auto& cl = c.at("climb");
    p.climbHold = ref(cl.at(0)), p.climbStance = cl.at(1), p.climbWarp = cl.at(2), p.climbNormal = vec(cl.at(3));
    p.climbFrom = vec(cl.at(4)), p.climbTo = vec(cl.at(5)), p.climbYawFrom = cl.at(6), p.climbYawTo = cl.at(7);
    const auto& g = c.at("grapple");
    const int kind = g.at(3).get<int>();
    if (kind < 0 || kind > int(game::GrappleKind::Mounted)) throw SaveError("bad grapple kind " + g.dump());
    p.grappleUid = g.at(0), p.grappleAnchor = vec(g.at(1)), p.ropeLength = g.at(2), p.grappleKind = game::GrappleKind(kind);
    p.previousRope = g.size() > 7 ? g.at(7).get<float>() : p.ropeLength;
    p.grappleHitOffset = g.size() > 8 ? vec(g.at(8)) : game::vec3(0);
    if (!std::isfinite(glm::length(p.grappleHitOffset))) throw SaveError("bad grapple contact offset");
    const int64_t drive = g.size() > 9 ? g.at(9).get<int64_t>() : 0;
    if (drive < 0 || drive > 0x10001) throw SaveError("bad wall drive timer");
    p.wallDriveTicks = uint32_t(drive);
    if (!std::isfinite(p.previousRope) || p.previousRope < 0) throw SaveError("bad previous rope length");
    p.ropeBends = 0; // older saves: a straight rope
    if (g.size() > 4)
        for (const auto& b : g.at(4)) {
            if (p.ropeBends == game::kRopeBends) throw SaveError("too many rope bends " + g.dump());
            p.ropeBend[p.ropeBends] = vec(b.at(0)), p.ropeBendClear[p.ropeBends] = b.at(1).get<uint8_t>();
            p.ropeBendOn[p.ropeBends] = b.size() > 3 ? b.at(2).get<int32_t>() : 0; // older saves: bends in the world
            p.ropeBendLocal[p.ropeBends] = b.size() > 3 ? vec(b.at(3)) : game::vec3(0);
            ++p.ropeBends;
        }
    p.ropeMax = g.size() > 5 ? g.at(5).get<float>() : 0.0f; // older saves: g_grapple's rope
    if (g.size() > 6) {
        const auto& a = g.at(6);
        p.stroke = {a.at(0).get<int>(), a.at(1).get<int>(), a.at(2).get<float>(), a.at(3).get<float>()};
        if (a.size() > 4) p.stroke.carrierSpeed = a.at(4).get<float>();
        if (p.stroke.ticks < 0 || p.stroke.ticks > 65536 || p.stroke.slow < 0 || p.stroke.slow > 65536 ||
            !std::isfinite(p.stroke.carrierSpeed) || p.stroke.carrierSpeed < 0 ||
            !(std::abs(p.stroke.pitch) <= 1) || !(p.stroke.effort >= 0 && p.stroke.effort <= 1))
            throw SaveError("bad grapple stroke");
        if (p.stroke.ticks && p.state == game::State::GrapplePull) p.blendGrapplePull();
    }
    p.sprintUsed = c.at("sprintUsed");
    p.polePara = c.value("polePara", false); // older saves: the perpendicular hang
    p.swimSpeed = c.value("swimSpeed", -1.0f); // older saves: from the velocity, as on entering the swim
    p.roll = c.value("roll", 0.0f);
    p.jumpStart = p.pos, p.jumpTime = 0, p.jumpAimed = false, p.wallJumps = 0, p.wallTime = 0; // older saves: no chimney jump
    p.jumpLedge = game::vec3(0), p.jumpFromLedge = false;
    if (const auto wj = c.find("wallJump"); wj != c.end()) {
        if (!wj->is_array() || wj->size() != 7) throw SaveError("bad wallJump " + wj->dump());
        p.jumpStart = vec(wj->at(0)), p.jumpTime = wj->at(1), p.jumpAimed = wj->at(2), p.wallJumps = wj->at(3).get<uint8_t>();
        p.wallTime = wj->at(4), p.jumpLedge = vec(wj->at(5)), p.jumpFromLedge = wj->at(6);
    }
    p.balance = {}; // older saves: steady on a beam
    if (const auto b = c.find("balance"); b != c.end()) {
        if (!b->is_array() || b->size() != 17) throw SaveError("bad balance " + b->dump());
        auto& d = p.balance;
        d.build = b->at(0), d.aboutFall = b->at(1), d.grace = b->at(2), d.unbal = b->at(3), d.bal = b->at(4), d.notImprove = b->at(5);
        d.full = b->at(6), d.clock = b->at(7), d.lastFlip = b->at(8), d.period = b->at(9), d.ref = b->at(10), d.stickYaw = b->at(11);
        d.blend = b->at(12), d.lean = b->at(13), d.side = b->at(14).get<int8_t>(), d.osc = b->at(15).get<int8_t>(), d.fall = b->at(16);
    }
}

} // namespace

SaveGame capture(const game::World& world) {
    if (world.units().empty()) throw SaveError("capture needs a streaming World");
    const auto& unit = world.currentUnit();
    SaveGame s;
    s.unit = unit.data.name;
    s.player = world.player().state();
    if (const auto owner = world.markupOwner(s.player.ledge)) s.ledgeUnit = owner->first, s.ledgeIndex = owner->second;
    s.controller = controllerJson(world, s.player);
    if (s.player.roll != 0) s.controller["roll"] = s.player.roll;
    // Leaving a pillar or a ledge clears the markup reference but the traversal controller keeps its last
    // segment parameters. Preserve them without treating a detached player as attached to an old room.
    if (s.ledgeUnit.empty() && (s.player.ledgeSeg || s.player.ledgeT != 0 || s.player.ledgeSide != 1))
        s.controller["detachedLedge"] = {s.player.ledgeSeg, s.player.ledgeT, s.player.ledgeSide};
    s.controller["interaction"] = world.serializeInteraction();
    if (const auto owner = world.markupOwner(s.player.water)) s.waterUnit = owner->first, s.waterIndex = owner->second;
    s.player.ledge = s.player.water = -1;
    s.cameraYaw = world.camera().yaw;
    s.cameraPitch = world.camera().pitch;
    s.cameraSeenYaw = world.player().seenCameraYaw();
    s.runtime = world.serializeRuntime();
    if (const auto* d = world.playerDriver()) s.chart = d->save();
    s.checkpoint = world.checkpoint();
    s.checkpointSave = world.checkpointSave();
    s.collected = world.collected;
    s.born = world.born;
    s.chapter = world.chapter;
    s.found = world.found;
    s.grenades = world.grenades, s.flashlight = world.flashlight, s.treasureHunt = world.treasureHunt;
    s.outfit = world.levelOutfit;
    if (!world.health().dead()) s.health = world.health().value(); // [I] a save taken while dead loads at full
    s.tailoring = world.tailoring();
    s.script = world.script().serialize();
    s.enemies = world.enemies().serialize();
    s.vehicles = world.serializeVehicles();
    s.combat = world.serializeCombat();
    s.objects = world.serializeObjects();
    s.reveal = world.mapReveal;
    s.ticks = world.ticks();
    return s;
}

// The Windows menu writes the committed checkpoint buffer (0x78A3F0, 0x555B70), not a second live snapshot.
// Keep enough metadata for the slot list and profile. The checkpoint owns the world and inventory on load.
SaveGame captureCheckpoint(const game::World& world) {
    if (world.units().empty()) throw SaveError("capture needs a streaming World");
    SaveGame s;
    s.resumeAtCheckpoint = true;
    s.checkpoint = world.checkpoint();
    s.checkpointSave = world.checkpointSave().is_null() ? world.serializeCheckpoint() : world.checkpointSave();
    auto& c = s.checkpointSave;
    if (!s.checkpoint && !c.contains("startUnit")) c["startUnit"] = world.currentUnit().data.name; // older v3 save
    s.unit = s.checkpoint ? s.checkpoint->unit : c.at("startUnit").get<std::string>();
    s.ticks = c.at("ticks").get<uint64_t>();
    s.collected = c.at("collected").get<std::set<int32_t>>();
    s.born = c.at("born").get<std::set<int32_t>>();
    s.found = c.at("found").get<std::array<int, 3>>();
    s.grenades = c.at("grenades").get<int>();
    s.flashlight = c.at("flashlight").get<bool>();
    s.chapter = world.chapter;
    s.treasureHunt = world.treasureHunt;
    s.outfit = world.levelOutfit;
    s.tailoring = world.tailoring();
    s.reveal = world.mapReveal;
    return s;
}

static void restoreWorld(const SaveGame& save, game::World& world) {
    if (save.tailoring) world.setTailoring(*save.tailoring); // first: the units' enemies spawn with its health level
    if (save.resumeAtCheckpoint) {
        if (!save.checkpointSave.is_object() || world.units().empty()) throw SaveError("checkpoint load needs a streaming World and a save");
        world.chapter = save.chapter;
        world.treasureHunt = save.treasureHunt;
        world.setCheckpoint(save.checkpoint);
        world.setCheckpointSave(save.checkpointSave);
        world.loadCheckpoint();
        if (auto* d = world.playerDriver()) d->load(nullptr);
        if (!save.outfit.empty()) world.levelOutfit = save.unit == "l1_seatop" ? "lara_wetsuit_warm" : save.outfit;
        world.wear(world.costume);
        world.mapReveal = save.reveal;
        return;
    }
    world.setTicks(save.ticks); // before enterUnit: its stream timers count from the saved clock (waves run on it too)
    // An airborne save resumes at its checkpoint (else its unit's spawn), as tru.exe's loads always do (checkpoint
    // restore 0x556E90 SAVE_RestoreCheckpoint): one taken mid-fall holds no place to come down on. The chapter-1 start slot of older builds held
    // Lara on l1_cineseatop's set, 166000 units off the yacht, falling through the sky [user report].
    const bool airborne = save.player.state == game::State::Fall || save.player.state == game::State::Jump;
    bool objectLedge = false;
    if (airborne) {
        world.enterUnit(save.checkpoint ? save.checkpoint->unit : save.unit, std::nullopt, save.checkpoint ? save.checkpoint->id : 0, &save.runtime);
        // She starts on the ground but the terrain and authored constraints still belong to this slot.
        world.restoreWorldRuntime(save.runtime.is_object() ? save.runtime : json::object());
    } else {
        world.enterUnit(save.unit, game::Spawn{save.player.pos, save.player.yaw}, 0, &save.runtime);
        game::PlayerState p = save.player; // legacy slots have unit-local positions and load at the zero origin
        auto markup = [&](const std::string& unit, int index, const char* what) {
            if (unit.empty()) return -1;
            const int i = world.markupIndex(unit, index);
            // An object's markup ("@uid", World::tickObjectMarkup) exists once the object stands as saved: a ledge on it
            // is resolved at the end (World::rebuildRestoredObjects).
            if (i < 0 && unit.starts_with('@')) return -1;
            if (i < 0) throw SaveError(std::string(what) + " " + std::to_string(index) + " of " + unit + " is not loaded");
            return i;
        };
        p.ledge = markup(save.ledgeUnit, save.ledgeIndex, "ledge");
        objectLedge = save.ledgeUnit.starts_with('@'); // resolved below, once the objects stand as saved
        if (p.ledge < 0 && !save.ledgeUnit.empty() && !objectLedge &&
            (p.state == game::State::Hang || p.state == game::State::Shimmy || p.state == game::State::ClimbUp || p.state == game::State::PoleHang))
            p.state = game::State::Fall;
        p.water = markup(save.waterUnit, save.waterIndex, "water volume");
        if (!save.controller.is_null()) {
            try {
                applyController(save.controller, world, p);
                if (save.controller.contains("interaction")) world.restoreInteraction(save.controller.at("interaction"));
            } catch (const json::exception& e) {
                throw SaveError(std::string("player controller: ") + e.what());
            } catch (const std::runtime_error& e) {
                throw SaveError(std::string("player interaction: ") + e.what());
            }
        }
        world.restore(p, save.cameraYaw, save.cameraPitch);
        world.restoreRuntime(save.runtime);
    }
    // --traversal chart: the chart's state as saved (an airborne save restarts it at the checkpoint)
    if (auto* d = world.playerDriver()) d->load(airborne ? json(nullptr) : save.chart);
    world.setCheckpoint(save.checkpoint);
    world.setCheckpointSave(save.checkpointSave);
    world.collected = save.collected;
    world.born = save.born;
    world.chapter = save.chapter;
    world.found = save.found;
    if (save.grenades) world.grenades = *save.grenades;
    world.flashlight = save.flashlight;
    world.treasureHunt = save.treasureHunt;
    // tru.exe 0x5DE2B0 LEVEL_SelectPlayerOutfit: a load keeps the saved outfit (game state +0x20C currentOutfit), except l1_seatop forces lara_wetsuit_warm.
    // A chosen costume (World::costume, not saved) still wins.
    if (!save.outfit.empty()) world.levelOutfit = save.unit == "l1_seatop" ? "lara_wetsuit_warm" : save.outfit;
    world.wear(world.costume);
    world.script().restore(save.script);
    if (airborne) world.script().playerJumped(); // she resumes elsewhere: no plane crossings across the jump
    if (!save.script.is_object() || !save.script.contains("player")) // older saves: what the chapter starts with
        world.script().setPlayerObjects(game::chapterGear(save.chapter));
    try {
        // Pre-enemy saves start with the unit's own population, even if a different game was just active.
        if (save.enemies.is_null()) world.restoreEnemies(game::ai::Enemies{}.serialize());
        else world.restoreEnemies(save.enemies);
    } catch (const std::runtime_error& e) {
        throw SaveError(e.what());
    }
    try {
        world.restoreVehicles(save.vehicles);
    } catch (const std::exception& e) {
        throw SaveError(std::string("vehicles: ") + e.what());
    }
    if (save.combat.is_null()) world.chapterLoadout(save.chapter); // older saves: what the chapter starts with
    else world.restoreCombat(save.combat);
    world.mapReveal = save.reveal;
    try {
        world.restoreObjects(save.objects);
        world.rebuildRestoredObjects(objectLedge ? save.ledgeUnit : std::string{}, save.ledgeIndex);
    } catch (const std::runtime_error& e) {
        throw SaveError(e.what());
    }
    // Last, after every restore above that replaces her state (each forgets the camera): the swim turn's view yaw of
    // the tick before, so the first tick turns her with the camera as the uninterrupted game does.
    if (!airborne && save.cameraSeenYaw) world.seeCamera(*save.cameraSeenYaw);
    // The maximum follows the relics among `collected` (World::maxHealth); a save without health loads at full.
    world.syncMaxHealth();
    world.setHealth(save.health ? *save.health : world.health().max());

    // Old chapter shortcuts could save the player intro without the chapter message. Let the unit script
    // run its own handoff. Never restart an in-progress script, a checkpoint, or a live save away from the intro.
    if (save.runtime.is_null() && save.script.empty() && !save.checkpoint && save.checkpointSave.is_null() &&
        !save.treasureHunt && save.player.state == game::State::Idle && game::chapterIndex(save.unit) == save.chapter) {
        const auto& spawn = world.currentUnit().data.spawn;
        if (spawn && spawn->fromIntro && glm::distance(save.player.pos, spawn->pos) < 0.01f)
            world.announceChapter();
    }
}

std::string serialize(const SaveGame& save) {
    const std::string body = toJson(save).dump(1);
    char header[64];
    std::snprintf(header, sizeof header, "%.*s %d %08lx %zu\n", int(kMagic.size()), kMagic.data(), kVersion,
                  crc32(0, reinterpret_cast<const Bytef*>(body.data()), uInt(body.size())), body.size());
    return header + body;
}

SaveGame parse(std::string_view bytes) {
    const size_t nl = bytes.find('\n');
    if (nl == std::string_view::npos || nl > 64) throw SaveError("no save header");
    std::istringstream h{std::string(bytes.substr(0, nl))};
    std::string magic, crcHex;
    int version = 0;
    size_t size = 0;
    if (!(h >> magic >> version >> crcHex >> size) || magic != kMagic) throw SaveError("not an OpenUnderworld save");
    if (version < 1 || version > kVersion) throw SaveError("unsupported save version " + std::to_string(version));
    const std::string_view body = bytes.substr(nl + 1);
    if (body.size() != size)
        throw SaveError("body is " + std::to_string(body.size()) + " bytes, header says " + std::to_string(size) + " (truncated?)");
    const unsigned long crc = crc32(0, reinterpret_cast<const Bytef*>(body.data()), uInt(body.size()));
    if (std::strtoul(crcHex.c_str(), nullptr, 16) != crc) throw SaveError("checksum mismatch (corrupt save)");
    try {
        json j = json::parse(body);
        if (!j.is_object()) throw SaveError("body is not a JSON object");
        if (version == 1) j = migrate1to2(std::move(j));
        if (version <= 2) j = migrate2to3(std::move(j));
        return fromJson(j);
    } catch (const json::exception& e) {
        throw SaveError(std::string("bad save data: ") + e.what());
    }
}

fs::path saveDir() { return config::dataHome() / "openunderworld" / "saves"; }

fs::path slotPath(std::string_view slot, const fs::path& dir) {
    if (slot.empty() || slot.size() > 32 ||
        slot.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string_view::npos)
        throw SaveError("bad save slot name '" + std::string(slot) + "'");
    return dir / (std::string(slot) + ".ousave");
}

static void writeAtomic(const fs::path& path, std::string_view bytes, bool keepOld) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec) throw SaveError("cannot create " + path.parent_path().string() + ": " + ec.message());
    const fs::path tmp = path.string() + ".tmp", bak = path.string() + ".bak", bakTmp = path.string() + ".bak.tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(bytes.data(), std::streamsize(bytes.size()));
        f.close();
        if (!f) throw SaveError("cannot write " + tmp.string());
    }
    fsyncPath(tmp, O_RDONLY);
    // Backup: a second name for the current file, swapped in atomically (no window without a backup).
    if (keepOld && fs::exists(path)) {
        fs::remove(bakTmp, ec);
        fs::create_hard_link(path, bakTmp, ec);
        if (!ec) fs::rename(bakTmp, bak, ec);
        if (ec) throw SaveError("cannot back up " + path.string() + ": " + ec.message());
    }
    fs::rename(tmp, path, ec);
    if (ec) throw SaveError("cannot replace " + path.string() + ": " + ec.message());
    fsyncPath(path.parent_path(), O_RDONLY | O_DIRECTORY);
}

void writeFile(const fs::path& path, std::string_view bytes) { writeAtomic(path, bytes, true); }

static SaveGame readSlot(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw SaveError("cannot open " + path.string());
    return parse(std::string(std::istreambuf_iterator<char>(f), {}));
}

SaveGame readFile(const fs::path& path, bool* usedBackup) {
    if (usedBackup) *usedBackup = false;
    try {
        return readSlot(path);
    } catch (const SaveError& e) {
        const fs::path bak = path.string() + ".bak";
        try {
            auto s = readSlot(bak);
            if (usedBackup) *usedBackup = true;
            return s;
        } catch (const SaveError& e2) {
            throw SaveError(std::string(e.what()) + "; backup: " + e2.what());
        }
    }
}

namespace {

fs::path huntPath(const fs::path& dir) { return dir / "treasure-hunt" / "checkpoint.ousave"; }

// The ending writes ReachedLevel = 8 and uses uisavemenu 6 to retarget the committed buffer (0x788A70).
// The l1_seafloor portal identifies stream unit 3 as l1_seatop. A normal checkpoint in the final room
// lacks this request and must continue the campaign even if the profile already unlocked Treasure Hunt.
bool endingTransfer(const SaveGame& s) {
    if (s.treasureHunt || s.chapter != 7 || !s.resumeAtCheckpoint || !s.checkpointSave.is_object() ||
        s.checkpointSave.value("saveTarget", 0u) != 3) return false;
    const auto& script = s.checkpointSave.at("script");
    const auto fields = script.find("globalStickies");
    return fields != script.end() && fields->is_array() && std::ranges::any_of(*fields, [](const json& field) {
        return field.is_array() && field.size() == 2 && field[0] == 16 && field[1] == 8;
    });
}

bool huntSource(const SaveGame& s) {
    if (s.treasureHunt || endingTransfer(s)) return true;
    // Earlier versions had only a live autosave in the final unit. Do not promote an unrelated slot
    // from the start of the Arctic Sea when a finished profile survives a subsequent New Game.
    if (s.chapter == 8) return s.unit == "l7_himalaya_end";
    return !s.resumeAtCheckpoint && s.chapter == 7 && s.unit == "l7_monastery";
}

// Only reward IDs participate. Used health packs and ammunition legitimately vary between visits.
bool preservesHunt(const SaveGame& newer, const SaveGame& previous, bool allowSameRewards = true) {
    bool added = false;
    const auto lost = [&](int32_t id) {
        const bool had = previous.collected.contains(id), has = newer.collected.contains(id);
        if (!had && has) added = true;
        return had && !has;
    };
    for (const auto& r : game::kRevisits) {
        const auto& ids = game::chapterRewards(r.chapter);
        if (lost(ids.relic) || std::ranges::any_of(ids.treasures, lost)) return false;
    }
    return added || (allowSameRewards && newer.ticks >= previous.ticks);
}

} // namespace

bool archiveTreasureHunt(const SaveGame& save, const fs::path& dir) {
    if (!huntSource(save)) return false;
    const auto path = huntPath(dir);
    bool recovered = false;
    if (fs::exists(path) || fs::exists(path.string() + ".bak")) {
        const auto previous = readFile(path, &recovered);
        if (!preservesHunt(save, previous)) return false;
        if (!recovered && save.ticks == previous.ticks && serialize(save) == serialize(previous)) return true;
    }
    // If the previous primary was damaged, its good backup must survive an interrupted replacement too.
    writeAtomic(path, serialize(save), !recovered);
    return true;
}

SaveGame readTreasureHunt(const fs::path& dir) {
    std::optional<SaveGame> archive;
    try {
        auto s = readFile(huntPath(dir));
        if (huntSource(s)) archive = std::move(s);
    } catch (const SaveError&) {
        // Prior versions kept the completed campaign in the autosave only.
    }
    const auto autosave = slotPath("autosave", dir);
    for (const auto& path : {autosave, fs::path(autosave.string() + ".bak")}) {
        try {
            // The frontend writes the autosave first. After an interrupted archive write and another
            // rotation, only .bak may have the latest rewards. Never mix the worlds of two branches.
            auto s = readSlot(path);
            if (!archive ? huntSource(s) : (s.treasureHunt || endingTransfer(s)) && preservesHunt(s, *archive, path == autosave))
                archive = std::move(s);
        } catch (const SaveError&) {
            // The archive is independent of user-visible slots and remains available after deleting the autosave.
        }
    }
    if (archive) return std::move(*archive);
    throw SaveError("no completed campaign or Treasure Hunt save available");
}

void startTreasureHunt(const SaveGame& source, game::World& world) {
    if (!huntSource(source)) throw SaveError("Treasure Hunt requires a completed campaign");
    // A menu can reuse an existing world or start with a new one. Restore all systems in either case.
    if (source.treasureHunt) return restoreWorld(source, world);
    // The ending and the first destination have different physics scenes. Keep per-object transforms and
    // constraints but never queue the monastery's warm-start contacts for the yacht's first physics step.
    auto ending = source;
    auto& objects = ending.resumeAtCheckpoint ? ending.checkpointSave.at("objects") : ending.objects;
    if (objects.is_object()) objects.erase("physics");
    restoreWorld(ending, world);
    world.treasureHunt = true;
    world.startChapter(game::kRevisits.front().chapter);
}

void apply(const SaveGame& save, game::World& world) {
    if (endingTransfer(save)) return startTreasureHunt(save, world);
    restoreWorld(save, world);
}

static std::optional<Profile> profileFile(const fs::path& path) {
    std::ifstream f(path);
    if (!f) return std::nullopt;
    try {
        const json j = json::parse(f);
        Profile p{j.value("chapters", 0u), j.value("finished", false), j.value("treasures", false), j.value("relics", false),
                  j.value("outfit", std::string{})};
        if (p.outfit.size() > 64 || p.outfit.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos)
            p.outfit.clear();
        return p;
    } catch (const std::exception&) { return std::nullopt; }
}

Profile readProfile(const fs::path& dir) {
    if (const auto p = profileFile(dir / "profile.json")) return *p;
    return profileFile(dir / "profile.json.bak").value_or(Profile{});
}

void writeProfile(const Profile& p, const fs::path& dir) {
    const auto path = dir / "profile.json";
    writeAtomic(path, json{{"chapters", p.chapters}, {"finished", p.finished}, {"treasures", p.treasures}, {"relics", p.relics},
                           {"outfit", p.outfit}}.dump(), profileFile(path).has_value());
}

} // namespace ou::save
