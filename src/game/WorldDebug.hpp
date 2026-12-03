// Read-only debug geometry of the game's collision for the editor (docs/EDITOR_HOOKS.md "Physics and collision debug"):
// Lara's capsule and ground probe as the controller casts them this tick. Nothing in the world changes.
#pragma once

#include "collision/CollisionDebug.hpp"
#include "physics/Physics.hpp"

#include <glm/vec3.hpp>

#include <optional>
#include <vector>

namespace ou::game {

class World;

struct LaraCollisionDebug {
    glm::vec3 a{0}, b{0}; // capsule axis, world (feet + stepUp + radius .. the standing or crouched top - radius)
    float radius = 0;
    glm::vec3 probeFrom{0}, probeTo{0};    // the ground probe (Player: stepUp above the feet, down stepUp + stepDown)
    std::optional<collision::Hit> ground;  // what it meets (World::collision(), kSolidMask)
};
LaraCollisionDebug laraCollisionDebug(const World& world);
// The capsule (white) and the probe (cyan; its hit point and normal green), returning the lines appended.
size_t laraDebugLines(const World& world, std::vector<collision::DebugLine>& out);
// The intro uid a body of World::physics() belongs to, by World's keys (stepPhysics, Objects.cpp): loose bodies their
// uid (pieces and freed uber sections: -(uid * 64 + k + 1)), joints / plates / three-axis joints uid << 32 | index,
// ragdolls and vehicles their uid, colliders their Dynamic owner; 0: none (terrain, hinge bodies, rope bends, Lara's
// proxy and ragdoll).
int32_t bodyOwner(const physics::Scene::BodyDebug& b);

} // namespace ou::game
