// Debug line emitters for level collision (editor overlays, docs/EDITOR_HOOKS.md "Physics and collision debug"):
// terrain faces by terrain group state, the moving solids, markup polylines and boxes by type, camera records and focus
// points, and capsule / sphere / box / probe shapes. Pure functions over the decoded data: nothing is changed or
// queried beyond what the arguments hold.
#pragma once

#include "collision/Collision.hpp"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <cstddef>
#include <optional>
#include <cstdint>
#include <span>
#include <vector>

namespace ou::collision {

// A world-space line, colour RGBA8 little-endian (byte 0 = red; as render::DebugLine).
struct DebugLine {
    vec3 a{0}, b{0};
    uint32_t color = 0xFFFFFFFF;
};
constexpr uint32_t rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    return uint32_t(r) | uint32_t(g) << 8 | uint32_t(b) << 16 | uint32_t(a) << 24;
}
namespace debug_color {
inline constexpr uint32_t kSolid = rgba(0x40, 0xE0, 0x80);    // a face in kSolidMask (Lara's collision)
inline constexpr uint32_t kPassable = rgba(0x90, 0x90, 0x90); // a face outside kSolidMask (camera / sight only, or none)
inline constexpr uint32_t kDisabled = rgba(0xC0, 0x30, 0x30); // a face of a disabled terrain group (no query meets it)
inline constexpr uint32_t kDynamic = rgba(0xFF, 0xA0, 0x30);  // a moving solid (CollisionMesh::dynamics)
inline constexpr uint32_t kCamera = rgba(0xFF, 0x60, 0xFF);   // camera record splines and their markup links
inline constexpr uint32_t kFocus = rgba(0xFF, 0xFF, 0x60);    // focus points
} // namespace debug_color
// The colour of a markup type (markupTypeName): ledges yellow, water blue, poles orange, ladders brown, ...; types
// past the named ones a stable hashed colour.
uint32_t markupColor(uint8_t type);

// What an emitter draws: elements with any point within `radius` of `eye` (radius <= 0: all) and, with `clip` (a
// view-projection, OpenGL clip space), not wholly outside one side of its frustum; at most `maxLines` new lines per call
// (the rest are skipped). Each emitter returns the lines it appended.
struct DebugFilter {
    vec3 eye{0};
    float radius = 0;
    size_t maxLines = 300000;
    std::optional<glm::mat4> clip;
    bool near(vec3 p) const;
    // Some point of a, b, c is near and the triangle (or segment: c = b) is not wholly outside one frustum plane.
    bool shows(vec3 a, vec3 b, vec3 c) const;
    bool shows(std::span<const vec3> points) const;
};
// Every terrain face's edges: kDisabled when its terrain group is disabled, else kSolid / kPassable by its mask.
size_t terrainLines(const CollisionMesh& m, std::vector<DebugLine>& out, const DebugFilter& f = {});
// The moving solids' faces (each `Dynamic::shape` placed by its transform), coloured `color`.
size_t dynamicLines(std::span<const Dynamic> dynamics, std::vector<DebugLine>& out, const DebugFilter& f = {},
                    uint32_t color = debug_color::kDynamic);
// Markup polylines in their type colour with a cross on the first point; `boxes`: also the MarkUp box (centre +
// boxMin / boxMax, axis-aligned) where it has extent (water volumes are type 10's).
size_t markupLines(std::span<const Markup> markup, std::vector<DebugLine>& out, const DebugFilter& f = {}, bool boxes = true);
// Camera records: the polyline through their points with a tangent tick at each, and a line from each markup that
// selects a record (Markup::camera) to the record's first point. Focus points: a cross, and their radius circle when
// the radius flag (0x02) is set.
size_t cameraLines(const CollisionMesh& m, std::vector<DebugLine>& out, const DebugFilter& f = {});

// Shapes (16-segment circles).
void boxLines(std::vector<DebugLine>& out, const glm::mat4& frame, vec3 lo, vec3 hi, uint32_t color);
void sphereLines(std::vector<DebugLine>& out, vec3 centre, float radius, uint32_t color);
// Capsule of axis a-b and radius r: rings at both ends and the middle, four side lines and the end caps' arcs.
void capsuleLines(std::vector<DebugLine>& out, vec3 a, vec3 b, float radius, uint32_t color);
void crossLines(std::vector<DebugLine>& out, vec3 p, float size, uint32_t color);
// A probe ray from `from` along `to - from`, and at a hit the point (cross) and its normal (40 units).
void probeLines(std::vector<DebugLine>& out, vec3 from, vec3 to, const Hit* hit, uint32_t color, uint32_t hitColor);

} // namespace ou::collision
