// hair::Binding — attaching a Groom to a skeleton (docs/hair/SKELETAL_BINDING.md).
// Roots are skinned like mesh vertices: root' = sum_i w_i * palette[bone_i] * root, palette = anim::skinPalette (bind model
// space -> posed model space), with 1..16 influences per root. Optional triangle attachment stores a scalp triangle +
// barycentrics per root; the backend then skins the three triangle corners and interpolates (follows facial / scalp
// deformation that bone weights alone miss). The bind pose has no rotations (docs/formats/ANIMATION.md), so moving a
// groom between outfits whose pivots differ is an exact per-bone translation.
#pragma once

#include "hair/Groom.hpp"

#include <glm/glm.hpp>

#include <span>
#include <string>
#include <vector>

namespace ou::hair {

// Bind `g` to a skeleton with bind positions `boneBind`: records skeletonBones / boneBind and returns validate() errors.
// If `g` already carries the boneBind of the skeleton it was authored on, strands and colliders are first moved by the
// per-bone pivot difference (rebind), so the same groom fits every outfit.
std::vector<std::string> bindToSkeleton(Groom& g, std::span<const glm::vec3> boneBind);

// Translate strands (by their weighted bone deltas) and collider ends (by their bones' deltas) from one bind pose to another.
void rebind(Groom& g, std::span<const glm::vec3> fromBind, std::span<const glm::vec3> toBind);

// Influences from the nearest candidate bones to each root: up to `maxInfluences` (1..16) bones, weights falling off
// with distance (w ~ 1 / (d + eps)^2), renormalised. Bones further than `cutoff` x the nearest distance are dropped.
void bindNearestBones(Group& gr, std::span<const glm::vec3> boneBind, std::span<const uint16_t> candidates,
                      uint32_t maxInfluences = 1, float cutoff = 1.5f);

// Triangle attachment: closest triangle of (verts, tris) to each root, barycentrics in Group::rootBarycentric.
// Returns the largest root-to-surface distance (a quality measure: roots should sit on the scalp).
float bindRootsToTriangles(Group& gr, std::span<const glm::vec3> verts, std::span<const glm::uvec3> tris);

// CPU reference of root skinning (tests, RefSolver): point `p` of guide `guide` through `palette`.
glm::vec3 skinPoint(const Group& gr, uint32_t guide, const glm::vec3& p, std::span<const glm::mat4> palette);

// Closest point on triangle (a, b, c) to p; barycentrics (b1, b2) of b and c returned in `bary`.
glm::vec3 closestOnTriangle(const glm::vec3& p, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, glm::vec2& bary);

} // namespace ou::hair
