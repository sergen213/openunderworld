// Editor placement edits on a running world (Game.hpp "editor"; docs/EDITOR_HOOKS.md "Live placement edits"). The game
// never calls these: its intro placements come from the unit data alone (with the published unit overrides,
// formats/Overrides.hpp, applied when the units are parsed).
#include "game/Game.hpp"

#include "anim/AnimOverrides.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>

namespace ou::game {

std::optional<World::PlacementEdit> World::setIntroPlacement(const std::string& unit, int32_t uid, vec3 pos, vec3 rot, vec3 scale) {
    LoadedUnit* u = findUnit(unit);
    if (!u) return std::nullopt;
    auto& d = u->data;
    // Every intro has a marker record (loadUnitData): the unit's intro list without re-parsing it.
    const auto marker = std::ranges::find(d.markers, uid, &UnitData::IntroMarker::uid);
    if (marker == d.markers.end()) return std::nullopt;
    PlacementEdit edit;
    marker->pos = pos;
    for (auto& c : d.checkpoints)
        if (c.id == uid) c.pos = pos, c.yaw = rot.z - glm::pi<float>() / 2; // heading as loadUnitData
    for (auto& p : d.pickups)
        if (p.id == uid) p.pos = pos;
    for (auto& p : d.weaponPickups)
        if (p.id == uid) p.pos = pos;
    const auto stale = [&](bool hit, const char* what) {
        if (!hit) return;
        edit.needsReenter = true;
        edit.reason += edit.reason.empty() ? what : std::string(", ") + what;
    };
    // Records derived from the intro matrix at load (feature points, piece frames, rest frames): rebuilt by a reload.
    stale(std::ranges::any_of(d.grapples, [&](const GrappleTarget& g) { return g.uid == uid; }), "grapple target");
    stale(std::ranges::any_of(d.breakables, [&](const UnitData::BreakableIntro& b) { return b.uid == uid; }), "breakable");
    stale(std::ranges::any_of(d.vehicles, [&](const VehicleIntro& v) { return v.uid == uid; }), "vehicle");
    stale(std::ranges::any_of(d.bends, [&](const BendIntro& b) { return b.uid == uid; }), "bend");
    stale(std::ranges::any_of(d.births, [&](const formats::BirthIntro& b) { return b.parent == uid; }), "birth marker");
    stale(std::ranges::any_of(enemies_.all(), [&](const auto& e) { return e->uid() == uid; }), "enemy");
    if (const script::Object* o = script_.find(uid)) {
        // Physics bodies made where the object stood (Scene::setLoose keeps a body once made; uber joints hold theirs)
        // stay there; the hinge doors and levers are rebuilt by syncObjects below.
        const auto rt = uberRuntime_.find(uid);
        stale(o->loose, "loose body");
        stale(rt != uberRuntime_.end() && (!rt->second.joints.empty() || !rt->second.joints3.empty() || !rt->second.fixed.empty()),
              "jointed body");
        edit.scriptObject = script_.setPlacement(uid, pos, rot);
        if (edit.scriptObject) syncObjects(); // now: the editor's world does not tick, its picking must see the move
    }
    const vec3 at = pos + u->offset;
    edit.world = glm::translate(glm::mat4(1), at) * glm::rotate(glm::mat4(1), rot.x, {1, 0, 0}) *
                 glm::rotate(glm::mat4(1), rot.y, {0, 1, 0}) * glm::rotate(glm::mat4(1), rot.z, {0, 0, 1}) *
                 glm::scale(glm::mat4(1), scale);
    return edit;
}

void World::reenterUnit() {
    const LoadedUnit& cur = currentUnit();
    const std::string name = cur.data.name;
    const Spawn at{player_.state().pos - cur.offset, player_.state().yaw}; // enterUnit puts the unit at offset 0
    const float camYaw = cam_.yaw, camPitch = cam_.pitch;
    // A same-unit enterUnit keeps the unit's script objects and enemies (a teleport): drop them so the next tick
    // introduces the unit's intros anew. Their script state comes back as when a unit streams back in (Runtime stash).
    script_.setUnits({});
    enemies_.setUnits({});
    enterUnit(name, at);
    cam_.yaw = camYaw, cam_.pitch = camPitch;
    updateCamera({}, 0);
    prevCam_ = cam_;
}

std::unique_ptr<World> World::reloaded(const std::string& unit, std::optional<Spawn> spawn) const {
    // The order ou-game sets a world up in (app::gameMain): constructed (a synchronous level load), then configured.
    AnimLibrary lib = anims_; // animation overrides published since it loaded (the editor) reach the new world
    if (lib.overridesVersion != anim::animOverridesVersion() && script_.bigfile()) refreshLaraAnims(lib, *script_.bigfile(), outfit);
    auto w = std::make_unique<World>(loader_, unit, std::move(lib), spawn, player_.tuning());
    w->setPlayerDriver(driver_);
    w->enemiesFrozen_ = enemiesFrozen_;
    w->stickYawPin_ = stickYawPin_, w->cameraRowsPin_ = cameraRowsPin_, w->cameraPin_ = cameraPin_, w->cameraSeed_ = cameraSeed_;
    if (background_) w->setAsyncStreaming(background_);
    w->fovDeg = fovDeg;
    w->targeting = targeting;
    w->script_.setBigfile(script_.bigfile());
    w->script_.onCall = script_.onCall;
    w->enemies_.setBigfile(enemies_.bigfile());
    w->rumble.setLibrary(rumble.library());
    w->cameraShake.setLibrary(cameraShake.library());
    w->setTailoring(tailoring_);
    w->script_.setExperience(script_.experience());
    w->treasureHunt = treasureHunt;
    w->onCinematic = onCinematic, w->onLevelChange = onLevelChange, w->onLoadWait = onLoadWait, w->onScriptTick = onScriptTick;
    w->wear(costume);
    return w;
}

bool World::placePlayer(const std::string& unit, Spawn spawn) {
    const LoadedUnit* u = findUnit(unit);
    if (!u) return false;
    const vec3 at = spawn.pos + u->offset;
    player_.spawn(at, spawn.yaw); // standing (ng_idle), on the floor below
    prev_ = player_.state();
    script_.playerJumped(); // no plane crossings across the jump
    water_.reset(), air_ = 1.0f, submerged_ = false;
    recentre(unit);
    cam_.yaw = spawn.yaw, cam_.pitch = CameraState{}.pitch, cameraCut_ = true; // the camera behind her
    updateCamera({}, 0);
    prevCam_ = cam_;
    updatePose(0, true);
    return true;
}

} // namespace ou::game
