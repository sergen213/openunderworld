// Level collision: decoded terrain collision meshes + markup of a TRU unit DRM, our own BVH and the
// queries the character controller needs. Layouts and evidence: docs/formats/COLLISION.md.
// Coordinates: Z-up game units in the render-terrain frame (the frame ou_formats emits terrain in).
#pragma once

#include "cdc/Cdc.hpp"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ou::collision {

using glm::vec3;

struct Face {
    uint32_t v[3] = {};
    uint8_t flags = 0;        // raw +0x0C adjacencyFlags (TRLAU IndexedFace); bit 0x40 = skipped by tru.exe face queries
    uint8_t mask = 0xFF;      // raw +0x0D; tru.exe ANDs it with the query mask (observed 3 on terrain)
    // raw +0x0E clientFlags. tru.exe's ground check 0x5DCE20 Instance_GroundCheck reads it through 0x5D3AF0 Collision_GetHitSurfaceFlags [O]: 0x0004 / 0x0040 slide surfaces
    // (slide kinds 2 / 1), 0x0020 never too steep to stand on, 0x0100 stood on however steep. 0x0080: no wall jump
    // (game/WallJump.cpp). Other bits unknown.
    uint16_t clientFlags = 0;
    uint8_t material = 0;     // raw +0x10; meaning unknown (surface/sound type?)
    // The terrain group's TerrainGroupExtra flags 0x800 (kSkipPlayerRays): tru.exe's player rays skip the face
    // (CollisionMesh::playerRay). loadLevelCollision sets it.
    uint8_t rays = 0;
    uint16_t group = 0;       // terrain group index in the unit
};

// tru.exe skips faces with flags bit 0x40 and faces whose mask shares no bit with the query mask.
inline bool queryable(const Face& f, uint8_t mask) { return !(f.flags & 0x40) && (f.mask & mask); }
// Query mask of the gameplay camera's collision. Terrain: tru.exe's collider queries faces with mask 2 (0x5EB9B0 CameraCollider_QueryTerrainFaces ->
// 0x5EAF60 CameraCollider_QueryMeshFaces -> 0x462E10 CollisionMesh_QueryFacesInBox) and skips terrain groups whose TerrainGroupExtra flags have 0x200 (0x5EB9B0 CameraCollider_QueryTerrainFaces / 0x5EC360 CameraCollider_RayTerrain; its
// rays 0x493330 COLLIDE_RayQuery -> filter 0x48EF50 skip 0x300), so loadLevelCollision clears bit 2 of those groups' faces (21 903
// faces in 76 groups over the 82 units; every other terrain face has mask 3 or 0). Objects: only those with ObjectBase
// oflags bit 0x02 (0x5E94C0 CameraCollider_QueryObjects / 0x5E91D0 CameraCollider_QueryObjectsInBox / 0x5E8940 Collision_GatherObjectContacts_guess), which physics::solidShape marks with bit 0x20.
// ponytail: the rays' extra 0x100-only skip (5 groups with faces, e.g. l2_norsehub 2) is not modelled.
inline constexpr uint8_t kCameraMask = 0xA2;
// Terrain groups that are no collision for Lara. tru.exe's ray filter 0x48EF50 (terrain group, ray flags) drops a
// group by its TerrainGroupExtra flags per query class: flag 0x800 for rays with class bit 0x4, 0x400 for bit 0x8,
// 0x300 for bit 0x4000 (the camera, above), 0x40000 for bit 0x800000 (the sight ray, below), ... [O disassembly].
// Every ray of the player code (0x6E7300 Engage_CheckLineOfSight, 0x6F3D40, 0x7013F0, 0x73xxxx, the hurdle and wall-hug tests 0x73DFF0 Hurdle_ClassifyPastLedge /
// 0x74B920 WallHug_ShelfClass: 64 call sites) passes flags 0x2C19E7, which have bit 0x4; the enemy code's (0x61xxxx..0x67xxxx:
// 0x42C11AB) have bit 0x8. Which class her capsule and ground check are is not decoded [U]. Two facts bound it:
// l4_traprooms group 1 (0xE004CF00: 0x400 and 0x800, two faces across the crusher aisle's doorway) cannot be hers,
// or the rattling house could not be entered; l2_junglehub group 2 (0xE005FB00: 0x800 without 0x400) is hers: under
// Wine she stands on its face at -11766.5, 8508, 5617.6 (GameReal.SlopeJunglehubRampSeries). So [I]: a group flagged
// with both bits, no character's by either ray class, is not Lara's collision; loadLevelCollision takes those
// groups' faces out of kSolidMask, the default mask of every query (Lara, her rope, the bike's probes), and leaves
// them the two bits below for the camera and the sight ray where those classes meet them. Groups flagged 0x800
// alone stay hers although her own probe rays skip them in tru.exe (l4_pool group 3 over rock 1253, the wall behind
// l2_puzzleroom ledge 476: open, COLLISION.md). [U] the classes of rigid bodies and of the bike (Jolt still builds
// its terrain from every face).
inline constexpr uint8_t kSolidMask = 0x77;
// 0x4964EB registers 0x48D2D0 for class 7 (Lara) against terrain. It rejects 0x20000
// groups even though the bike (class 11, 0x69CE70) meets them. Keep these terrain faces in
// the general solid mask for the bike's probes but outside kLaraMask and kTerrainMask.
inline constexpr uint8_t kBikeTerrainBit = 0x10;
inline constexpr uint8_t kSkipPlayerRays = 0x01; // Face::rays: TerrainGroupExtra 0x800 or 0x20000
// Objects tru.exe's player rays meet (0x493330 COLLIDE_RayQuery flags 0x2C19E7 query instances with flags & 0x180 through the filter
// 0x48EBC0 Collision_PlayerRayObjectFilter [O disassembly]): an instance body passes only with ObjectBase oflags bit 0x08 (flags & 0x40 -> (*data) & 8),
// the bit physics::solidShape marks as kSightObjectMask; Lara's own / attached / held instances, instances with +0x18
// & 0x24000000 or +0x14 flags_14 & 0x40 and object data +4 & 0x200000 are skipped too (not ours: such instances carry no
// dynamic shape).
inline constexpr uint8_t kPlayerRayObjectMask = 0x40;
inline constexpr uint8_t kNotPlayerCameraBit = 0x80, kNotPlayerSightBit = 0x08;
// Lara's own collision (her capsule, ground checks and probe rays: game::LaraCollision). Her physics proxy shape is
// class 7 (+0x9D, read under Wine from instance +0x288 -> proxy +0x71C; flags +0x9E 0x2F), and tru.exe pairs class 7
// with object primitive shapes (classes 1 and 6) through 0x48D590 Collision_ShouldProcessInstancePair (registered by
// 0x496360 Physics_InitWorld), which passes an instance only with ObjectBase oflags bit 0x08 [O]. So her terrain bits
// of kSolidMask and, of the objects, only kPlayerRayObjectMask (= that bit): l3_bedroom_hall's invisible chest guard
// ma_uo_pushblock_collision_helper (oflags 0xD0800470) does not stop her back jump off the molding (Wine: she flies
// through it onto the floor; OU-PLY-021).
inline constexpr uint8_t kLaraMask = 0x07 | kPlayerRayObjectMask;
inline constexpr uint8_t kTerrainMask = 0x07; // Lara's terrain faces only (no objects: physics::kObjectMask 0x10)
// Query mask of tru.exe's line-of-sight ray for targeting (0x713200 Targeting_CheckLineOfSight -> 0x713090 Targeting_CastSightRay: ray flags 0xC5AC1983 -> 0x4935F0 Collision_CastSegment ->
// 0x493330 COLLIDE_RayQuery): terrain faces with mask bit 1 (flags & 0x20000002 -> query mask 1), skipping terrain groups whose
// TerrainGroupExtra flags have 0x8, 0x20000, 0x40000 or 0x80000 (filter 0x48EF50 for those ray flags), so
// loadLevelCollision gives the other mask-1 faces bit 0x04 (raw face masks are only 0, 1 and 3 over the 82 units);
// objects only with ObjectBase oflags bit 0x08 (0x713090 Targeting_CastSightRay ignores a hit instance without it), which
// physics::solidShape marks with bit 0x40.
inline constexpr uint8_t kSightMask = 0x4C;
// sweepCapsule flags. kSweepOneSided: only faces the move goes against from their front (CCW winding normal n,
// dot(n, delta) < 0) are hit; faces approached from behind or moved along are passed. tru.exe's segment-triangle test
// 0x461640 COLLIDE_SegmentTriangleOneSided is one-sided the same way [O]: n = (v1 - v0) x (v2 - v0), a hit needs -dot(dir, n) > 1.19e-5; it serves
// the BIH segment queries 0x462FA0 CollisionMesh_QuerySegmentBIH and 0x46C450 BIH_SegmentQuery, the latter called by 0x4E8FC0 Terrain_RayCast, the cast behind the player-code ray
// 0x493330 COLLIDE_RayQuery (flags 0x2C19E7). [U] which query her proxy's wall contacts use.
inline constexpr uint8_t kSweepSkipLeaving = 0x01, kSweepOneSided = 0x02;

// Level camera record (unit data +0x208 cameraRecordCount count, +0x20C cameraRecords 0x70-byte records; tru.exe 0x606xxx): where the gameplay camera
// is drawn while Lara is on a markup whose camera commands select it (command 0x12, COLLISION.md "Camera records").
struct CameraRecord {
    uint32_t type = 0;                 // +0x4C: 0 nearest spline point to Lara, 1 / 2 along her markup, 3 by markup in `markups`
    std::vector<vec3> pos, tangent;    // +0x44 pointCount count, +0x48 0x20-byte Hermite points {position, tangent} (unit frame)
    std::vector<uint16_t> markups;     // +0x50 markupCount count, +0x54 markup items (as markup ids)
    float angleSpeed = 0, distanceSpeed = 0, radius = 0; // +0x58 turnSpeed deg/s, +0x5C units/s, +0x60
    bool distance = false, inside = false;               // +0x6C driveDistance drive the distance too, +0x6D radiusBypass no collision within radius
    std::vector<std::pair<uint32_t, float>> forces;      // +0x64 forceCount count, +0x68 0x44-byte force records {type, k}
};

// Focus point (unit data +0x200 focusPointCount count, +0x204 focusPoints 0x100-byte records; the `focuspoint` script type, NtFocusPoint 0x7B7A00 NtFocusPoint_ScriptType::Init):
// a point the gameplay camera's look turns toward while it is gathered (tru.exe 0x5F0B30 FocusPoint_Gather / 0x5F1540 CameraFocusPoints_Update, docs/re/CAMERA.md
// §9 "Focus points"). A fade is {type, length, curve}: per frame its weight moves by type 0 = stick x dt / length,
// 1 = her move this frame / length, 2 = dt / length, other = all at once (0x5F0F70 FocusPoints_UpdateFadeIn / 0x5F1060 FocusPoints_UpdateFadingOut).
struct FocusPoint {
    vec3 pos{0};                 // +0x00 (unit frame)
    float weight = 0;            // +0x14 percent
    float radius = 0;            // +0x18 gathered only within it of Lara (flag 0x02)
    float viewMargin = 0;        // +0x1C view test margin (flag 0x08)
    float falloff = 1;           // +0x20 falloffDistance weight x curve(|Lara - point| / falloff) (flag 0x10), curve +0x24
    std::array<uint8_t, 64> falloffCurve{};
    struct Fade {
        uint32_t type = 3;
        float length = 1;
        bool curved = false;
        std::array<uint8_t, 64> curve{};
    } in, out;                   // +0x64 fadeInType type / +0x68 fadeInLength length / +0x6C fadeInCurve curve / +0xAC fadeInCurved curved; +0xB0 fadeOutType / +0xB4 fadeOutLength / +0xB8 fadeOutCurve / +0xF8
    uint32_t flags = 0;          // +0xFC: 0x01 not hidden from the camera, 0x02 radius, 0x04 enabled, 0x08 in view, 0x10 falloff
};

// Markup polyline ("markup2" in tru.exe): ledges, landings, balance beams, ...
struct Markup {
    uint8_t type = 0;   // raw type byte; markupFlags/markupTypeName interpret it
    uint16_t id = 0;
    std::vector<vec3> points;
    std::optional<CameraRecord> camera; // item +0x64 / +0x68 camera commands: the record command 0x12 selects
    // The whole command list (0x18-byte {u32 command, 5 args}; 0x17 / 0x18 with their 0x44-byte force records): tru.exe
    // applies it through 0x6019D0 LaraCamera_ApplyCommandList as a camera "mode record" (0x5FE800 CameraMarkup_GetCommandRecord -> +0x1348) when the settings' markup-type table
    // lists the camera mode for this type (0x5F9960 CameraSettings_MarkupTypeHasMode), between the priority-0 and the priority-1 trigger volumes.
    struct CameraForce { uint32_t type = 0; float k = 0; std::array<uint8_t, 64> curve{}; };
    struct CameraCommand { uint32_t command = 0; float arg[5]{}; std::vector<CameraForce> forces; };
    std::vector<CameraCommand> cameraCommands;
    uint16_t intro = 0; // unit item +0x4A -> MarkUp +0x2C: tru.exe's "introID" of a markup box (0x5C41A0 MarkupBox_UpdatePlacement's debug text)
    // Units per second of each point as its owner moved it on the last tick (empty: static; game::World fills it for
    // object markup). tru.exe keeps the same at a ledge candidate's attach point, candidate +0x80 ownerVelocity (0x6F6C50 LedgeCandidate_Init / 0x6EC930 Markup_GetOwnerPointVelocity).
    std::vector<vec3> velocity;
    // The MarkUp box (tru.exe MarkUp +0x34 boxCentre centre, +0x40 / +0x4C mudOverride its min / max corner as offsets from the centre): unit
    // markup 0x5C9DA0 Markup_AddUnitMarkup (the points' mean and their bounds round it), object markup the model item's own +0x34 / +0x40 /
    // +0x4C (World::tickObjectMarkup places the centre with the points; the extents stay as stored). Read by the markup
    // search's point source 1 and its box-height test (0x723AB0 MarkupTest_GetPointSource case 1, 0x725870 MarkupTest_HeightDelta).
    vec3 centre{0}, boxMin{0}, boxMax{0};
    // The MarkUp box's MUD flags +0x28 as loaded (unit markup: 0x5BE650 Markup_InitBoxMudFlags; object markup: the model item's own +0x28);
    // 0 = not loaded, collision::mud derives them.
    uint32_t mud = 0;
};
// MUD flag bits tru.exe derives from the type (switch 0x5D6F90 TRMarkupManager::GetTypeMudFlags | 0x5D70A0 TRMarkupManager::GetTypeMudFlagsExtra; 0x5BE650 Markup_InitBoxMudFlags calls them through the markup
// manager's vfuncs +0x1C / +0x20).
uint32_t markupFlags(uint8_t type);
// A markup's MUD flags +0x28: Markup::mud when loaded, else 0x5BE650 Markup_InitBoxMudFlags's: the type's bits (markupFlags), 0x8 on every box,
// and 0x4 when the polyline is closed (its first point equals its last, 0x49AFA0 Vec3_IsZero within 6.1e-5) [O disassembly
// 0x5BE650..0x5BE727; Wine: beam 1031 0x00010009, a closed ledge 0x4000000D].
uint32_t mud(const Markup& m);
std::string_view markupTypeName(uint8_t type); // "ledgegrab", ..., "unknown"

inline constexpr uint16_t kClientSlide = 0x0044;      // slope-slide surface (0x04 kind 2, 0x40 kind 1)
inline constexpr uint16_t kClientNeverSteep = 0x0020; // exempt from the steep-floor test
inline constexpr uint16_t kClientStandSteep = 0x0100; // stood on although steep

struct Hit {
    float t = 0;      // raycast/closestPoint: distance; sweeps: fraction of `delta` travelled
    vec3 point{};     // contact point on the surface
    vec3 normal{};    // unit, facing the query (ray origin / swept shape)
    uint32_t face = 0; // terrain: index into faces; dynamic: index into that body's shape faces
    int32_t dynamic = -1; // index into CollisionMesh::dynamics, -1 = terrain
};

class CollisionMesh;
// A moving solid queried together with the terrain (doors, push blocks, physics bodies; src/physics): `shape`
// in its own frame, placed by the rigid `transform` (rotation + translation only). Its faces' masks filter
// it like terrain faces.
struct Dynamic {
    int32_t id = 0; // owner (intro unique id)
    std::shared_ptr<const CollisionMesh> shape;
    glm::mat4 transform{1};
};

class CollisionMesh {
public:
    std::vector<vec3> vertices;
    std::vector<Face> faces;
    std::vector<Markup> markup;
    // Every level camera record of the unit (unit data +0x208 cameraRecordCount / +0x20C cameraRecords, 0x70 bytes each, in order) and where the list
    // sits in the DRM: a camera trigger volume's command 0x12 points at record (offset - recordsOffset) / 0x70.
    std::vector<CameraRecord> cameraRecords;
    uint32_t recordsSection = ~0u, recordsOffset = 0;
    std::vector<FocusPoint> focusPoints; // unit data +0x200 focusPointCount / +0x204, in order (index = the focus point id)
    std::vector<Dynamic> dynamics; // queried with the faces by raycast/sweeps/closestPoint (not by build)

    // (Re)builds the BVH over `faces`. Queries need it; loadLevelCollision calls it.
    void build();

    // Nearest double-sided hit along `dir` (any length) within `maxDist`; frontOnly: only faces the ray meets from their
    // front (playerRayOneSided's rule), so a ray starting on a floor and going up does not meet that floor.
    std::optional<Hit> raycast(vec3 origin, vec3 dir, float maxDist, uint8_t mask = kSolidMask, bool frontOnly = false) const;
    // raycast as tru.exe's player code casts its rays (0x493330 COLLIDE_RayQuery with ray flags 0x2C19E7: terrain faces with mask bit 1,
    // and the ray filter 0x48EF50 drops terrain groups flagged 0x800 for rays with class bit 0x4 [O disassembly]): the
    // faces of those groups (Face::rays & kSkipPlayerRays) are passed. Her capsule and ground check still meet them
    // (their query class is not decoded: kSolidMask's note). Object shapes (dynamics) count only with
    // kPlayerRayObjectMask (oflags bit 0x08, tru.exe's object filter 0x48EBC0 Collision_PlayerRayObjectFilter).
    // objectFrontFaces (the chart drive): an object shape's face counts only when the ray enters through it, so a ray
    // starting inside an object's primitive box passes out of it [O-runtime: l1_ship_sinking_hall's hallway 1056 boxes
    // enclose ladder 234's lower rungs; Wine's 0x744920 Chart_LadderLookahead down / up casts from inside them miss (lad_a234_climb_down
    // S1059 -> S1088, climb_up S1055 loops to the top) where ours met their far faces at z 921 / 1419.7]. [I: tru.exe's
    // primitive ray test under 0x4EE2B0 PhysShape_InitSphere's shapes is not decoded; legacy callers keep the double-sided test.]
    std::optional<Hit> playerRay(vec3 origin, vec3 dir, float maxDist, bool objectFrontFaces = false) const;
    // playerRay one-sided as 0x493330 COLLIDE_RayQuery casts it (0x4E8FC0 Terrain_RayCast -> 0x46C450 BIH_SegmentQuery -> 0x461640 COLLIDE_SegmentTriangleOneSided: a face counts only when the ray meets
    // its front, -dot(dir, n) > 0 [O, the kSweepOneSided note]), terrain and object faces alike [I: the objects' primitive
    // test is not decoded]. The chart's ledge class tests (0x7277E0 Chart_LedgeClassRayTest's casts) use it.
    std::optional<Hit> playerRayOneSided(vec3 origin, vec3 dir, float maxDist) const;
    // First contact of a sphere / capsule (segment a-b, radius r) translated by `delta`.
    // Already-touching shapes hit at t = 0, unless `flags` has kSweepSkipLeaving: then a face touched (or overlapped)
    // at t = 0 that `delta` does not close on (moving away from it or along it) is no hit, so the faces ahead still are.
    std::optional<Hit> sweepSphere(vec3 center, float radius, vec3 delta, uint8_t mask = kSolidMask) const;
    std::optional<Hit> sweepCapsule(vec3 a, vec3 b, float radius, vec3 delta, uint8_t mask = kSolidMask, uint8_t flags = 0) const;
    // Closest surface point within `maxDist`.
    std::optional<Hit> closestPoint(vec3 p, float maxDist, uint8_t mask = kSolidMask) const;
    // Equivalent to a closestPoint hit with dynamic < 0, without testing moving bodies over open water.
    bool terrainIsClosest(vec3 p, float maxDist, uint8_t mask = kSolidMask) const;
    // Every face (terrain and dynamics) closer than `radius` to the segment a-b: Hit::t = that distance, point = the
    // face's closest point, normal = unit from it to the segment (zero when the segment passes through the face).
    std::vector<Hit> overlapCapsule(vec3 a, vec3 b, float radius, uint8_t mask = kSolidMask) const;
    // Floor below `p` (ray straight down, -Z) within `maxDrop`.
    std::optional<Hit> groundProbe(vec3 p, float maxDrop, uint8_t mask = kSolidMask) const {
        return raycast(p, {0, 0, -1}, maxDrop, mask);
    }

    vec3 faceNormal(uint32_t face) const; // unit, from winding (v1-v0)x(v2-v0)

    // NtTerrainGroup identity is the unit model-list index; group 0 has no model/extra record.
    std::optional<uint32_t> terrainGroupForModel(uint32_t modelIndex) const;
    std::optional<bool> terrainGroupEnabled(uint32_t modelIndex) const;
    bool setTerrainGroupEnabled(uint32_t modelIndex, bool enabled);
    bool groupEnabledAt(uint32_t group) const { return group >= groupEnabled_.size() || groupEnabled_[group]; }

    // Merged mesh of several built meshes (World streaming: one per loaded unit) without rebuilding a BVH over all of
    // them: appendPart adds `part`'s vertices moved by `offset`, its faces and terrain groups, and its own BVH (bounds
    // moved; a part without a current BVH is built first); finishParts puts a small top level over the parts' BVHs.
    // Queries need finishParts after the last appendPart. clearParts empties the geometry (not markup or dynamics).
    void clearParts();
    void appendPart(const CollisionMesh& part, vec3 offset);
    void finishParts();

private:
    struct Node {
        vec3 lo, hi;
        uint32_t first = 0, count = 0; // count > 0: leaf over order_[first, first+count); else children first, first+1
    };
    template <class Visit> void overlap(vec3 lo, vec3 hi, Visit&& visit) const;
    // Terrain faces only; the public queries add `dynamics`.
    // frontOnly: faces whose (CCW) normal faces the ray only
    std::optional<Hit> rayFaces(vec3 origin, vec3 dir, float maxDist, uint8_t mask, uint8_t skipRays = 0, bool frontOnly = false) const;
    std::optional<Hit> sweepFaces(vec3 a, vec3 b, float radius, vec3 delta, uint8_t mask, uint8_t flags = 0) const;
    std::optional<Hit> closestFaces(vec3 p, float maxDist, uint8_t mask) const;
    void overlapFaces(vec3 a, vec3 b, float radius, uint8_t mask, std::vector<Hit>& out) const;
    // Runs `local(shape, inverse transform)` on every dynamic and keeps the smallest t (hits mapped back).
    template <class Local> std::optional<Hit> withDynamics(std::optional<Hit> best, Local&& local) const;
    bool queryable(const Face& f, uint8_t mask) const;
    friend CollisionMesh loadLevelCollision(const cdc::Drm& drm, std::vector<std::string>* warnings);
    std::vector<Node> nodes_;
    std::vector<uint32_t> order_;
    uint32_t root_ = 0;              // nodes_ index of the root (build: 0; finishParts: the top level's)
    std::vector<uint32_t> partRoots_; // appendPart: each part's root in nodes_
    std::vector<uint32_t> groupModels_; // terrain group -> unit model-list index; UINT32_MAX = no identity
    std::vector<bool> groupEnabled_;
};

// Decodes every terrain group collision mesh (the signal/portal group is skipped) and the markup
// polylines of a unit DRM. Throws cdc::FormatError if the DRM has no unit Level root.
// Unsupported parts are reported in `warnings`.
CollisionMesh loadLevelCollision(const cdc::Drm& drm, std::vector<std::string>* warnings = nullptr);

// Appends a box of full side lengths `size`, centred at the origin of `frame` (rigid), as 12 triangles with
// the given face mask. For object collision primitives (src/physics).
void addBox(CollisionMesh& m, const glm::mat4& frame, vec3 size, uint8_t mask = 0xFF);

} // namespace ou::collision
