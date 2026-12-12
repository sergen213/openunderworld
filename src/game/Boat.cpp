// The yacht she can drive (l2_cliffclimb's ms_uo_yacht 2566): taking and leaving a wheel, throttle and rudder as a push
// on the yacht's own loose Jolt body, the playable sea's edge, what rides the driven hull, its state in saves.
// tru.exe's yachts stay at anchor: this is ours. docs/GAMEPLAY.md "Driving the yacht".
#include "game/Game.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace ou::game {

namespace {
constexpr float kPi = 3.14159265f;
const BoatTuning kTuning;
constexpr std::string_view kSeated = "motorcycle:motorcycle_ride_slow"; // [I] the one seated, hands-forward pose she has
constexpr uint16_t kPromptIcon = 52; // fx_saving_grab_prompt, the icon every engagement record names (docs/formats/UI.md §11)

float wrap(float a) {
    a = std::fmod(a + kPi, 2 * kPi);
    return (a < 0 ? a + 2 * kPi : a) - kPi;
}
glm::mat4 introFrame(const script::Object& o) { // T * Rx * Ry * Rz, as Objects.cpp's introModel
    return glm::translate(glm::mat4(1), o.pos) * glm::rotate(glm::mat4(1), o.rot.x, {1, 0, 0}) *
           glm::rotate(glm::mat4(1), o.rot.y, {0, 1, 0}) * glm::rotate(glm::mat4(1), o.rot.z, {0, 0, 1});
}
// The hull's heading (bow = model -X), nose-up pitch and roll (+ = port side down), as Player::modelMatrix takes them.
struct Attitude { float yaw, pitch, roll; };
Attitude attitude(const glm::mat4& frame) {
    const vec3 fwd = -glm::normalize(vec3(frame[0])), starboard = glm::normalize(vec3(frame[1]));
    const float pitch = std::asin(std::clamp(fwd.z, -1.0f, 1.0f));
    return {std::atan2(fwd.y, fwd.x), pitch, std::asin(std::clamp(starboard.z / std::max(std::cos(pitch), 1e-3f), -1.0f, 1.0f))};
}
float approach(float v, float target, float step) { return v < target ? std::min(v + step, target) : std::max(v - step, target); }
bool standing(State s) { return s == State::Idle || s == State::Walk || s == State::Run || s == State::Stop || s == State::Turn; }

// Wheels [V-data: the two 1062-vertex rings of the yacht's mesh] with the deck spots beside them [V-data: collision
// floors at z 281 / 1129, the saloon's helm floor at z 547 and both seats from the mesh]; seat points [I], set by eye.
// The saloon's helm stands behind the collision wall that closes the cabin's corridor at x -286: its mount spot is the
// foot of the helm's steps, in front of that wall.
const std::vector<BoatSpec> kBoats = {
    {"l2_cliffclimb", 2566,
     {{{-200, -20, 281}, {-905, 45, 487}, {-1005, 50, 798}, {440, -43, 717}, {-192, -45, 739}},       // saloon
      {{430, 70, 1129}, {395, -278, 1131}, {280, -278, 1470}, {3588, 31, 1842}, {438, 45, 1587}}},  // flybridge
     {3916, 3973, 3974, 3975, 3976, 3977, 3978, 3979, 3980, 3981, 3982}, // cabin sound volume, the hull's ten foam emitters
     3835,
     // Rock the navigable test does not see (BoatReal.Trace's OU_BOAT_MAP audit): the north shore's hollow stack (its
     // collision has sides and no top) and the low landing rock east of it, smaller than the tested points' spacing.
     {{-26200, -4400, 1100}, {-23700, -3400, 1100}}},
};
} // namespace

const BoatSpec* boatSpec(std::string_view unit, int32_t uid) {
    for (const BoatSpec& s : kBoats)
        if (s.unit == unit && (!uid || s.uid == uid)) return &s;
    return nullptr;
}

const Boat* World::helm() const {
    for (const auto& [uid, b] : boats_)
        if (b.phase != BikePhase::Parked) return &b;
    return nullptr;
}

std::optional<glm::mat4> World::boatFrame(int32_t uid) const {
    const auto* o = script_.find(uid);
    if (!o || std::ranges::none_of(units_, [&](const LoadedUnit& u) { return u.data.name == o->unit; })) return std::nullopt;
    return glm::translate(glm::mat4(1), o->offset) * introFrame(*o) * o->body;
}

vec3 World::boatVelocity(int32_t uid) const {
    const auto m = physics_.looseMotion(uid);
    return m ? m->vel : vec3(0);
}

float World::boatSpeed(int32_t uid) const {
    const auto f = boatFrame(uid);
    return f ? glm::dot(boatVelocity(uid), -glm::normalize(vec3((*f)[0]))) : 0.0f;
}

std::optional<vec3> World::boatMountSpot(int32_t uid, size_t helm) const {
    const auto* o = script_.find(uid);
    const BoatSpec* spec = o ? boatSpec(o->unit, uid) : nullptr;
    const auto f = boatFrame(uid);
    if (!spec || !f || helm >= spec->helms.size() || o->hidden || o->dead || !o->loose) return std::nullopt;
    return vec3(*f * glm::vec4(spec->helms[helm].mount, 1));
}

bool World::boatNavigable(const BoatSpec& spec, vec2 xy) const {
    vec3 offset(0);
    for (const auto& u : units_)
        if (u.data.name == spec.unit) offset = u.offset;
    for (const vec3 c : spec.noGo)
        if (glm::distance(xy, vec2(c) + vec2(offset)) < c.z) return false;
    for (const auto& m : col_.markup) {
        if (m.type != 10 || m.points.size() <= kWaterIds) continue;
        const vec2 d = xy - vec2(m.points[2]), yaw(m.points[4]);
        if (std::abs(yaw.x * d.x + yaw.y * d.y) > m.points[3].x || std::abs(-yaw.y * d.x + yaw.x * d.y) > m.points[3].y) continue;
        const float top = m.points[1].z;
        vec3 from(xy, top + kTuning.overhead);
        float reach = kTuning.overhead + kTuning.minDepth + kTuning.floorReach;
        for (int pass = 0; pass < 16; ++pass) { // through the yacht's own colliders and what lies deep enough
            const auto hit = col_.groundProbe(from, reach);
            if (!hit) break;
            const bool own = hit->dynamic >= 0 && col_.dynamics[size_t(hit->dynamic)].id == spec.uid;
            if (!own && hit->point.z > top - kTuning.minDepth) break; // rock, a level object, shallows
            if (hit->dynamic < 0) return true;                        // the sea floor
            from.z -= hit->t + 1, reach -= hit->t + 1;
        }
    }
    return false;
}

std::optional<glm::mat4> World::boatCarry(const BoatSpec& spec) const {
    const auto* o = script_.find(spec.uid);
    const auto f = boats_.contains(spec.uid) ? boatFrame(spec.uid) : std::nullopt;
    if (!o || !f) return std::nullopt;
    return *f * glm::inverse(introFrame(*o));
}

vec3 World::boatCarried(const BoatSpec& spec, vec3 introWorld) const {
    const auto c = boatCarry(spec);
    return c ? vec3(*c * glm::vec4(introWorld, 1)) : introWorld;
}

// Her root on the hull: the seat, or her way between her standing spot and it. From the yacht's frame alone, so she is
// exactly where the hull is before and after its physics step.
void World::seatAtHelm(const Boat& b) {
    const auto* o = script_.find(b.uid);
    const BoatSpec* spec = o ? boatSpec(o->unit, b.uid) : nullptr;
    const auto f = boatFrame(b.uid);
    if (!spec || !f || b.helm >= spec->helms.size()) return;
    const BoatHelm& h = spec->helms[b.helm];
    const float k = b.phase == BikePhase::Ride ? 1.0f : glm::smoothstep(0.0f, 1.0f, float(b.t) / kTuning.mountTime);
    vec3 at = h.seat;
    float turn = 0, seated = 1;
    if (b.phase == BikePhase::Mount) at = glm::mix(b.from, h.seat, k), turn = b.fromYaw * (1 - k), seated = k;
    if (b.phase == BikePhase::Dismount) at = glm::mix(h.seat, h.mount, k), seated = 1 - k;
    const Attitude hull = attitude(*f);
    PlayerState s = player_.state();
    s.pos = vec3(*f * glm::vec4(at, 1));
    s.yaw = wrap(hull.yaw + turn), s.pitch = hull.pitch * seated, s.roll = hull.roll * seated;
    s.fallStartZ = s.pos.z, s.fallHeight = 0;
    player_.restore(s);
}

bool World::tickBoat(const Actions& a, float dt, bool interactPressed) {
    Boat* b = nullptr;
    for (auto& [uid, x] : boats_)
        if (x.phase != BikePhase::Parked) b = &x;
    PlayerState s = player_.state();
    // Died, respawned, loaded, a cutscene or a level change took her off it. (Not "the yacht has no frame": on a loaded
    // game's first tick the scripted objects stand only after this.)
    if (b && s.state != State::Vehicle) {
        b->phase = BikePhase::Parked, b->coast = true, b->throttle = b->rudder = 0;
        return false;
    }
    if (!b) {
        if (!interactPressed || health_.dead() || !script_.playerControl() || !standing(s.state)) return false;
        for (const auto& u : units_) {
            const BoatSpec* spec = boatSpec(u.data.name);
            const auto f = spec ? boatFrame(spec->uid) : std::nullopt;
            for (size_t i = 0; f && !b && i < spec->helms.size(); ++i) {
                const auto spot = boatMountSpot(spec->uid, i);
                if (!spot || glm::length(vec2(*spot - s.pos)) >= kTuning.mountReach || std::abs(spot->z - s.pos.z) >= kTuning.mountHeight) continue;
                b = &boats_[spec->uid];
                *b = Boat{spec->uid, BikePhase::Mount, uint8_t(i), 0, 0, 0, false, vec3(glm::inverse(*f) * glm::vec4(s.pos, 1)),
                          wrap(s.yaw - attitude(*f).yaw)};
            }
        }
        if (!b) return false;
        combat_.drawn = combat_.redraw = false, combat_.drawT = 0; // guns away, as mounting the bike
        blendFrom_ = cam_; // the helm camera eases out of the view she had (updateBoatCamera)
    }
    const auto clip = [&](std::string_view name) {
        if (s.clip != name) s.clip = std::string(name), s.clipTime = 0;
        else s.clipTime += dt;
        s.loop = true, s.clipRate = 1;
    };
    s.state = State::Vehicle;
    s.vel = vec3(0), s.ledge = -1, s.water = -1, s.grappleUid = 0;
    switch (b->phase) {
    case BikePhase::Mount:
        clip(kSeated);
        if ((b->t += dt) >= kTuning.mountTime) b->phase = BikePhase::Ride, b->t = 0;
        break;
    case BikePhase::Ride: {
        // The raw stick, as on the bike: forward / back is the engine, left / right the rudder. The engine spools.
        const vec2 stick = script_.playerControl() ? glm::clamp(a.move, vec2(-1), vec2(1)) : vec2(0);
        const bool more = stick.y * b->throttle >= 0 && std::abs(stick.y) > std::abs(b->throttle);
        b->throttle = approach(b->throttle, stick.y, (more ? kTuning.spoolUp : kTuning.spoolDown) * dt);
        b->rudder = approach(b->rudder, stick.x, kTuning.rudderRate * dt);
        clip(kSeated);
        if (interactPressed) b->phase = BikePhase::Dismount, b->t = 0, b->throttle = b->rudder = 0, b->coast = true;
        break;
    }
    case BikePhase::Dismount:
        clip("ng_idle");
        b->t += dt;
        break;
    case BikePhase::Parked: break;
    }
    player_.restore(s);
    seatAtHelm(*b);
    if (b->phase == BikePhase::Dismount && b->t >= kTuning.mountTime) { // on her feet at the mount spot
        s = player_.state();
        if (const auto g = col_.groundProbe(s.pos + vec3(0, 0, 150), 400)) s.pos.z = g->point.z;
        s.state = State::Idle, s.pitch = s.roll = 0, s.clipTime = 0, s.fallStartZ = s.pos.z;
        player_.restore(s);
        // The camera on foot takes over behind her, where the saloon has room for it (from the helm camera's own
        // angles it could start beyond the wall in front of her): at once (no tracker left from before the drive: a
        // snap), where the helm camera has just flown to (updateBoatCamera).
        cam_.yaw = s.yaw, cam_.pitch = CameraState{}.pitch;
        focus_.reset(), lookPoint_.reset();
        b->phase = BikePhase::Parked, b->t = 0;
    }
    return true;
}

// The helm camera, in place of the orbit camera while she takes and holds a wheel. Inside the cabin the camera on foot
// has no room (its boom collapses against the walls): this one orbits a point of the hull over the cabin roof, outside,
// behind the yacht. Its boom is shortened by level terrain and other objects, not by the yacht's own colliders. The
// look stick turns and tilts it; with no look input and way on it swings behind the stern, lagging the hull in a turn
// (the vehicle camera's pattern). Taking the wheel it eases out of the view she had (blendFrom_, over the mount) to
// behind the stern; once she stands beside the wheel again the camera on foot takes over (tickBoat).
bool World::updateBoatCamera(const Actions& a, float dt) {
    const Boat* b = helm();
    const auto frame = b ? boatFrame(b->uid) : std::nullopt;
    if (!frame) return false;
    const BoatTuning& t = kTuning;
    if (orbit_.valid) orbit_.valid = false, orbit_.dist = t.camDistance;
    const float bow = attitude(*frame).yaw;
    if (b->phase == BikePhase::Ride) {
        const float way = std::abs(glm::dot(vec2(b->vel), vec2(std::cos(bow), std::sin(bow))));
        const float swing = std::min(1.0f, dt * t.camSwing * std::min(1.0f, way / t.camSwingSpeed));
        cam_.yaw += a.look.x * dt;
        if (a.look.x == 0) cam_.yaw += wrap(bow - cam_.yaw) * swing;
        cam_.yaw = wrap(cam_.yaw);
        cam_.pitch += a.look.y * dt;
        if (a.look.y == 0) cam_.pitch += (t.camPitch - cam_.pitch) * swing;
    }
    if (b->phase == BikePhase::Mount) { // taking the wheel: behind the stern, looking a little down
        const float k = std::min(1.0f, dt / t.mountTime * 4.0f);
        cam_.yaw = wrap(cam_.yaw + wrap(bow - cam_.yaw) * k), cam_.pitch += (t.camPitch - cam_.pitch) * k;
    }
    cam_.pitch = std::clamp(cam_.pitch, t.camPitchLo, t.camPitchHi);
    const vec3 pivot(*frame * glm::vec4(t.camPivot, 1));
    const vec3 back = -vec3(std::cos(cam_.pitch) * std::cos(cam_.yaw), std::cos(cam_.pitch) * std::sin(cam_.yaw), std::sin(cam_.pitch));
    float reach = t.camDistance, gone = 0;
    for (int pass = 0; pass < 16 && gone < t.camDistance; ++pass) { // through the yacht's own colliders
        const auto hit = col_.raycast(pivot + back * gone, back, t.camDistance + t.camClear - gone, collision::kCameraMask);
        if (!hit) break;
        if (hit->dynamic < 0 || col_.dynamics[size_t(hit->dynamic)].id != b->uid) {
            reach = std::max(0.0f, gone + hit->t - t.camClear);
            break;
        }
        gone += hit->t + 1;
    }
    orbit_.dist = reach < orbit_.dist ? reach : std::min(reach, orbit_.dist + t.camEase * dt);
    vec3 position = pivot + back * orbit_.dist, target = pivot;
    if (b->phase == BikePhase::Mount) {
        const float k = glm::smoothstep(0.0f, 1.0f, float(b->t) / t.mountTime);
        position = glm::mix(blendFrom_.position, position, k), target = glm::mix(blendFrom_.target, target, k);
    }
    const BoatSpec* spec = boatSpec(currentUnit().data.name);
    if (b->phase == BikePhase::Dismount && spec && b->helm < spec->helms.size()) { // to where the camera on foot will sit
        const float k = glm::smoothstep(0.0f, 1.0f, float(b->t) / t.mountTime);
        const BoatHelm& h = spec->helms[b->helm];
        position = glm::mix(position, vec3(*frame * glm::vec4(h.footEye, 1)), k), target = glm::mix(target, vec3(*frame * glm::vec4(h.footLook, 1)), k);
    }
    cam_.position = position, cam_.target = target, cam_.up = vec3(0, 0, 1), cam_.fovDeg = 0;
    return true;
}

// The push on each driven yacht's body for this tick's physics step: engine thrust along the bow, the keel against
// sideways motion, the rudder's turn (only with way on) and its damping, a lean into the turn, and at the edge of the
// navigable sea a stop. All horizontal, at the centre of mass: the hull's heave, pitch and roll stay the water's.
// A yacht whose wheel was let go is braked to a stop and then left alone: afloat exactly as one never driven.
std::vector<physics::Scene::LooseDrive> World::boatDrives() {
    std::vector<physics::Scene::LooseDrive> out;
    const BoatTuning& t = kTuning;
    for (auto& [uid, b] : boats_) {
        const bool engine = b.phase == BikePhase::Ride;
        if (!engine && !b.coast) continue;
        const auto* o = script_.find(uid);
        const BoatSpec* spec = o ? boatSpec(o->unit, uid) : nullptr;
        const auto frame = boatFrame(uid);
        if (!spec || !frame) continue;
        vec2 bow = -vec2((*frame)[0]);
        if (glm::length(bow) < 1e-3f) continue; // standing on end
        bow = glm::normalize(bow);
        const vec2 starboard(bow.y, -bow.x), v(b.vel);
        const float way = glm::dot(v, bow);
        vec2 accel = -starboard * (t.keel * glm::dot(v, starboard));
        float yaw = -t.yawDamp * b.spin, lean = 0;
        if (engine) {
            const float steer = b.rudder * std::clamp(way / t.steerSpeed + t.propWash * b.throttle, -1.0f, 1.0f);
            accel += bow * (t.accel * b.throttle * (b.throttle < 0 ? t.reverse : 1.0f));
            yaw -= t.turn * steer;          // starboard rudder turns her clockwise seen from above
            lean = t.bank * std::abs(steer) * (b.rudder < 0 ? -1.0f : 1.0f); // about the bow: + = starboard side down
        } else {
            accel -= v * t.brake;
            if (glm::length(v) < t.restSpeed && std::abs(b.spin) < t.restSpin) b.coast = false;
        }
        // The edge: hull points over, or about to be over, water that is not navigable.
        const vec2 centre(*frame * glm::vec4(0, 0, 0, 1));
        vec2 edge(0);
        bool over = false;
        for (int i = -3; i <= 3; ++i)
            for (int j = -1; j <= 1; ++j) {
                const vec2 now(*frame * glm::vec4(float(i) / 3 * t.hull.x, float(j) * t.hull.y, 0, 1)), ahead = now + v * t.lookAhead;
                const bool nowBad = !boatNavigable(*spec, now);
                if (!nowBad && boatNavigable(*spec, ahead)) continue;
                const vec2 to = (nowBad ? now : ahead) - centre;
                if (glm::length(to) < 1.0f) continue;
                edge += glm::normalize(to), over |= nowBad;
            }
        if (glm::length(edge) > 1e-3f) {
            edge = glm::normalize(edge);
            accel -= edge * std::max(0.0f, glm::dot(accel, edge));           // no push further out
            accel -= edge * (t.edgeBrake * std::max(0.0f, glm::dot(v, edge))); // the speed towards it goes
            if (over) accel -= edge * t.edgePush;
        }
        out.push_back({uid, vec3(accel, 0), vec3(bow * lean, yaw)});
    }
    return out;
}

// After the physics step: she sits where the hull went, and what rides the driven yacht is where the hull is.
void World::readBoats() {
    for (auto& [uid, b] : boats_) {
        if (const auto motion = physics_.looseMotion(uid)) b.vel = motion->vel, b.spin = motion->spin.z;
        if (b.phase != BikePhase::Parked) seatAtHelm(b);
        const auto* o = script_.find(uid);
        const BoatSpec* spec = o ? boatSpec(o->unit, uid) : nullptr;
        const auto carry = spec ? boatCarry(*spec) : std::nullopt;
        if (!carry) continue;
        for (const int32_t rider : spec->riders)
            if (const auto* r = script_.find(rider)) {
                const glm::mat4 intro = glm::translate(glm::mat4(1), r->offset) * introFrame(*r);
                script_.setBody(rider, glm::inverse(intro) * *carry * intro);
            }
    }
}

// The helm's interaction icon (World::updatePrompt): the standard one, over the mount spot she can take a wheel from.
std::optional<World::Prompt> World::boatPrompt() const {
    const PlayerState& s = player_.state();
    if (helm() || health_.dead() || !script_.playerControl() || !standing(s.state)) return std::nullopt;
    for (const auto& u : units_) {
        const BoatSpec* spec = boatSpec(u.data.name);
        const auto f = spec ? boatFrame(spec->uid) : std::nullopt;
        for (size_t i = 0; f && i < spec->helms.size(); ++i)
            if (const auto spot = boatMountSpot(spec->uid, i);
                spot && glm::length(vec2(*spot - s.pos)) < kTuning.mountReach && std::abs(spot->z - s.pos.z) < kTuning.mountHeight)
                return Prompt{spec->uid, kPromptIcon, vec3(*f * glm::vec4(spec->helms[i].wheel + vec3(150, 0, 150), 1)), glm::mat3(*f)}; // over the wheel, on her side of it
    }
    return std::nullopt;
}

// The checkpoint on a driven yacht's deck is where the deck is: her respawn there (World::respawn, after the
// checkpoint save put the yacht back where it was when the save was taken).
void World::boatRespawn() {
    const BoatSpec* spec = checkpoint_ ? boatSpec(checkpoint_->unit) : nullptr;
    const auto carry = spec && spec->deckCheckpoint == checkpoint_->id ? boatCarry(*spec) : std::nullopt;
    if (!carry) return;
    for (const auto& u : units_)
        for (const auto& c : u.data.checkpoints) {
            if (u.data.name != spec->unit || c.id != spec->deckCheckpoint) continue;
            const vec3 at(*carry * glm::vec4(c.pos + u.offset, 1)), ahead(*carry * glm::vec4(std::cos(c.yaw), std::sin(c.yaw), 0, 0));
            player_.spawn(at, std::atan2(ahead.y, ahead.x));
            exteriorOrigin_ = at, prev_ = player_.state();
            cam_.yaw = player_.state().yaw;
            updateCamera({}, 0);
            prevCam_ = cam_;
            updatePose(0, true);
        }
}

nlohmann::json World::serializeBoats() const {
    nlohmann::json out = nlohmann::json::array();
    for (const auto& [uid, b] : boats_)
        out.push_back({{"uid", uid}, {"phase", std::string(bikePhaseName(b.phase))}, {"helm", b.helm}, {"t", b.t}, {"throttle", b.throttle},
                       {"rudder", b.rudder}, {"coast", b.coast}, {"from", {b.from.x, b.from.y, b.from.z}}, {"fromYaw", b.fromYaw},
                       {"vel", {b.vel.x, b.vel.y, b.vel.z}}, {"spin", b.spin}});
    return out;
}

void World::restoreBoats(const nlohmann::json& j) {
    boats_.clear(); // no entry (an older save, one from before the first drive): never driven
    for (const auto& e : j) {
        Boat b;
        b.uid = e.at("uid").get<int32_t>();
        const std::string phase = e.value("phase", std::string("parked"));
        for (int p = 0; p < 4; ++p)
            if (bikePhaseName(BikePhase(p)) == phase) b.phase = BikePhase(p);
        b.helm = e.value("helm", uint8_t(0)), b.t = e.value("t", 0.0);
        b.throttle = e.value("throttle", 0.0f), b.rudder = e.value("rudder", 0.0f), b.coast = e.value("coast", false);
        if (const auto f = e.find("from"); f != e.end()) b.from = vec3(f->at(0).get<float>(), f->at(1).get<float>(), f->at(2).get<float>());
        b.fromYaw = e.value("fromYaw", 0.0f), b.spin = e.value("spin", 0.0f);
        if (const auto f = e.find("vel"); f != e.end()) b.vel = vec3(f->at(0).get<float>(), f->at(1).get<float>(), f->at(2).get<float>());
        boats_[b.uid] = b;
    }
}

} // namespace ou::game
