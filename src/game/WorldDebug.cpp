// Read-only debug geometry of the game's collision (WorldDebug.hpp).
#include "game/WorldDebug.hpp"

#include "game/Game.hpp"

namespace ou::game {

LaraCollisionDebug laraCollisionDebug(const World& world) {
    const Player& p = world.player();
    const Tuning& t = p.tuning();
    const PlayerState& s = p.state();
    // the capsule of Player::depenetrate on the ground; its top as Player::capHeight (crouched / rolling lower)
    const float top = s.state == State::Crouch || s.state == State::Roll ? t.crouchHeight : t.capsuleTop;
    LaraCollisionDebug d;
    d.radius = t.radius;
    d.a = s.pos + glm::vec3(0, 0, t.stepUp + t.radius), d.b = s.pos + glm::vec3(0, 0, std::max(top - t.radius, t.stepUp + t.radius));
    d.probeFrom = s.pos + glm::vec3(0, 0, t.stepUp), d.probeTo = d.probeFrom - glm::vec3(0, 0, t.stepUp + t.stepDown);
    d.ground = world.collision().groundProbe(d.probeFrom, t.stepUp + t.stepDown); // as Player's ground check
    return d;
}

size_t laraDebugLines(const World& world, std::vector<collision::DebugLine>& out) {
    const size_t before = out.size();
    const LaraCollisionDebug d = laraCollisionDebug(world);
    collision::capsuleLines(out, d.a, d.b, d.radius, collision::rgba(0xFF, 0xFF, 0xFF));
    collision::probeLines(out, d.probeFrom, d.probeTo, d.ground ? &*d.ground : nullptr, collision::rgba(0x40, 0xFF, 0xFF),
                          collision::rgba(0x40, 0xFF, 0x40));
    return out.size() - before;
}

int32_t bodyOwner(const physics::Scene::BodyDebug& b) {
    using K = physics::Scene::DebugKind;
    switch (b.kind) {
    case K::Loose: {
        const int32_t id = int32_t(uint32_t(b.key));
        return id > 0 ? id : id < 0 ? (-id - 1) / 64 : 0; // pieceId(uid, k) = -(uid * 64 + k + 1)
    }
    case K::Joint: case K::Plate: case K::Joint3: return int32_t(b.key >> 32);
    case K::Ragdoll: return std::max(int32_t(uint32_t(b.key >> 32)), 0); // Lara's: -1
    case K::Vehicle: return int32_t(uint32_t(b.key));
    case K::Collider: return b.owner;
    default: return 0;
    }
}

} // namespace ou::game
