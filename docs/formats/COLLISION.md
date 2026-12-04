# TRU level collision and markup

Code: `src/collision/` (`ou::collision::loadLevelCollision(const cdc::Drm&)`, `CollisionMesh` with our own BVH and
queries). Viewer: `ou-viewer --game-dir … --drm pc-w\l4_pool.drm --show-collision`.
Tests: `tests/test_collision.cpp` (synthetic BVH/query tests; `CollisionRealData.*` with `OU_GAME_DIR`).

Labels: **[O]** observed (game data, tru.exe decompile), **[I]** inference, **[U]** unknown.
tru.exe addresses are GOG v1.1.0.0 VAs from our Ghidra export (`decomp_all.c`).

**Endianness:** little-endian (collision Mesh header, vertices, faces, BIH nodes, markup records) [O].

## Where it lives

Unit (level) DRMs only. Section 0 is a general section holding the `Level` struct [O]. Pointers are DRM
relocations; most of the collision chain uses **external** relocations (pointer into another section):
`{u32 lo, u32 hi}`, target section = `lo & 0x3FFF`, patch offset = `((lo >> 14) | (hi & 0x3F) << 18) * 4`,
target offset = `hi >> 6` [O] (relocation loop at 0x54EC60 ResolveSection_ApplyRelocations; `cdc::sectionPointers`).

```
Level (section 0)
 +0x00 Terrain*            -> 24-byte section
 +0x08 u32 markup count    \ "markup items" (0x5C bytes each, FUN_005CE4F0): count is 0 in all 82 units [O]
 +0x0C MarkUp*             /
 +0x74 unit data*          -> DTPDATA section; +0x2C u32 markup2 count, +0x30 markup2 item pointers [O]
 +0x80 float3 levelOffset  (see "Frames")
Terrain (TR8)                                  [O], layout as TRLAU-menu-hook Level.h TR8 branch
 +0x02 u16 numPortals, +0x04 StreamUnitPortal*
 +0x08 u32 numTerrainGroups, +0x0C TerrainGroup* (0x50 bytes each)
 +0x10 TerrainGroup* signalTerrainGroup        (portal/signal quads; not collision, skipped)
TerrainGroup (0x50)
 +0x00 float3 globalOffset (== Mesh+0x20)  +0x24 ID  +0x30 TerrainGroupExtra* (u32 flags)  +0x34 Level*
 +0x38 Mesh* (null for groups without collision)
```

## Collision mesh (cdc `Mesh`, TR8 layout, 0x60 bytes) [O]

| off | type | meaning |
|-----|------|---------|
| 0x00 | 2×float4 | box min/max, local (relative to +0x20) |
| 0x20 | float4 | position: world = vertex + position (+ levelOffset) |
| 0x30 | ptr | vertices |
| 0x34 | ptr | faces |
| 0x38 | ptr | BIH root (node array) |
| 0x3C | ptr | client data = owning TerrainGroup |
| 0x40 | u32 ×5 | numNodes, numFaces, numVertices, numDegenerateFaces, numNonManifoldEdges |
| 0x54 | u16 | vertex type: 1 = float4 (x, y, z, w); 0 (int16 xyz in TRL/TRA) never occurs in TRU |
| 0x56 | u16 | tree height (max 27 over all units) |

- Vertices: 16-byte float4, w = 0 [O]. All 361 meshes in the 82 units are type 1 [O].
- Face, 20-byte stride [O]: `u32 v0, v1, v2; u8 flags (+0x0C); u8 mask (+0x0D); u16 clientFlags (+0x0E); u8 material (+0x10); pad`.
  Indices are u32 (largest mesh: 71 705 faces, 40 590 vertices).
  - tru.exe face queries (0x462E10 CollisionMesh_QueryFacesInBox box query, 0x462FA0 CollisionMesh_QuerySegmentBIH ray query) skip a face when `flags & 0x40` or
    `(mask & queryMask) == 0`; callers pass query masks 0x0F, 0xFF or a parameter [O]. `queryable()` mirrors this.
  - The gameplay camera queries mask 2 and skips terrain groups whose TerrainGroupExtra flags have 0x200 (tru.exe
    0x5EB9B0 CameraCollider_QueryTerrainFaces / 0x5EC360 CameraCollider_RayTerrain); `loadLevelCollision` clears bit 2 on those groups' faces (survey 2026-10-31: every face
    is mask 3 or 0 otherwise; 76 groups, 21 903 faces). See `collision::kCameraMask`.
  - Per query class [O disassembly of the ray filter 0x48EF50 (mesh, ray flags), the callback 0x493330 COLLIDE_RayQuery hands to the
    terrain ray 0x4E8FC0]: the group's TerrainGroupExtra flags F (and the dword after them, G) drop it — always when
    F & 0x8 or F & 0x20000; F & 0x80000 unless the ray has 0x20000000; then per ray-flag bit: ray 0x10000 / F 0x4000,
    ray 0x4000 / F 0x300 (the camera, flags 0x302C5981), ray 0x4 / F 0x800, ray 0x8 / F 0x400, ray 0x2000000 /
    F 0x8000, ray 0x8000 / F 0x2000, ray 0x800000 / F 0x40000 (the sight ray 0xC5AC1983), ray 0x20000 / G 0x2. The
    player code's rays (0x6E7300 Engage_CheckLineOfSight, 0x6F3D40, 0x7013F0 and the 0x73xxxx states: 64 call sites) all pass 0x2C19E7 (bit
    0x4), the enemy code's (0x6155C0 .. 0x674FE0 EnemyBehavior_AtCoverDiveToCover::Slot4: 26) 0x42C11AB (bit 0x8). So F 0x800 = not the player's rays, F 0x400
    = not the enemies'. Which class Lara's capsule and ground check are is not decoded [U]; two facts bound it:
    l4_traprooms group 1 (0xE004CF00: both bits; 2 faces, a wall across the crusher aisle's doorway, which stopped her
    dead in ours) cannot be hers, and l2_junglehub group 2 (0xE005FB00: 0x800 without 0x400) is: under Wine she stands
    on its steep 0xA0 face (`GameReal.SlopeJunglehubRampSeries`). Ours [I]: the faces of groups with both bits
    (`(F & 0xC00) == 0xC00`) are taken out of `collision::kSolidMask`, the default mask of every query (Lara, rope,
    bike probes), and keep one bit each for the camera and the sight ray where those meet them
    (`CollisionRealData.LaraSkipsTheTerrainGroupsTruSkipsForThePlayer`; also l1_kraken_entrance group 3, the same
    flags, 5667 faces). **Open:** groups flagged 0x800 alone are still hers in every query, though tru.exe's own
    player rays skip them: l4_pool group 3 (0xE004E800, 14 faces 8.5 over rock 1253's top and ~180 out past its face:
    the reason our ledge class test calls that rock no hurdle and she stands 9 over the ledge she climbed), the wall
    behind l2_puzzleroom's wall-hug ledge 476 (groups 12 / 13 / 22). Taking them out of her probe rays only (hurdle
    class 0x73DFF0 Hurdle_ClassifyPastLedge, wall hug 0x74B920 WallHug_ShelfClass, ledge tests) needs a per-query mask in `Player` and changes
    `GameReal.PoolRockGrabNotHurdle`, `PoolDropToHang`, `PuzzleRoomWallHug`, `CombatReal.PoolLedgeHang...` (tried
    2026-11-10 with the whole group removed: those four and the junglehub series failed). The hang clearance's three
    rays (0x74E290 Player_ComputeHangClearanceClass: 0x4935F0 Collision_CastSegment and 0x7144B0 Player_CastLineQuery_7144B0 -> 0x70B5A0 Player_CastLineQuery, ray flags 0x2C19E7) do skip them (`CollisionMesh::playerRay`, faces
    marked `Face::rays & kSkipPlayerRays`): l5_valaskjalf group 5 (0x6005FB00) is a smooth ramp (mask 1, client
    flags 0xA0, material 0x14) laid over the hammer chamber's steps from ledge 1542 up; meeting it made that edge
    clearance class 1 (no pull-up), passing it finds the first tread (class 2; `ch17_hammer_chamber`). [U] which class rigid
    bodies and the bike are (the crusher wall lacks only F 0x2000: the ray class 0x8000 still meets it, [I] the
    dragged block 5884's stop); Jolt's terrain is still built from every face.
- Face and BIH sections are 3 resp. 2 bytes shorter than count × stride: the last element is stored without
    its padding [O]. Hence material is read as u8 and node bytes 0x0E–0x0F are padding [I].
- Winding: floor faces whose CCW normal points up match the render floors (see agreement below) much better than
  down-facing ones (83 % vs 47 % within 16 units in l4_pool), so [I] CCW = outward/open side. tru.exe's
  segment-triangle test 0x461640 COLLIDE_SegmentTriangleOneSided agrees: it hits a face only from its CCW front (-dot(dir, (v1-v0)x(v2-v0)) > 1.19e-5)
  [O]; it serves the BIH segment queries 0x462FA0 CollisionMesh_QuerySegmentBIH and 0x46C450 BIH_SegmentQuery (0x46C450 <- 0x4E8FC0 Terrain_RayCast <- the player-code ray 0x493330 COLLIDE_RayQuery).
  Ours: queries are double-sided except Lara's ground sweep (`kSweepOneSided`, below).

### Game BIH (bounding interval hierarchy) [O]

16-byte nodes, depth-first, root = node 0:

| | +0x00 | +0x04 | +0x08 | +0x0C | +0x0D |
|---|---|---|---|---|---|
| inner | f32 left max | f32 right min | u32 right child = this + value | u8 axis 0/1/2 | u8 0 |
| leaf | ? | ? | u32 first face | — | u8 face count (≠ 0) |

Left child = this + 1. The planes carry a ±1 unit margin over the child face bounds [O]. Traversal (0x462E10 CollisionMesh_QueryFacesInBox):
go left if `queryMin[axis] <= leftMax`, right if `rightMin < queryMax[axis]`. Checked on l4_pool mesh 0: every node
visited once, every face in exactly one leaf. The loader only verifies the leaf counts sum to numFaces; we build
our own BVH instead of using it.

## Frames [O]

- Collision vertices are stored in a frame offset from the render terrain: **render frame = vertex + Mesh.position + Level+0x80 origin**.
  l4_pool: Level+0x80 = (−4003.8, −158.0, 6637.05). Found by 1-D histogram cross-correlation of collision vs render
  vertex coordinates per axis (peaks at −4004, ~−160..−280, 6637), then an ICP fit converged to the same value
  (−4003.77, −160.67, 6637.05).
- Markup2 points, intros (LEVELS.md) and render terrain share the render frame; they need no offset.
- [U] What tru.exe does with Level+0x80 (not traced) and how the render frame relates to the streaming world.

## Markup ("markup2") [O]

Unit data (Level+0x74 unitData) `+0x2C` numMarkup2 count, `+0x30` markup2Items pointer array of 0xB0-byte items, added by 0x5C9DA0 Markup_AddUnitMarkup → 0x5BE650 Markup_InitBoxMudFlags:

| off | meaning |
|-----|---------|
| 0x00 | 4×4 matrix, rows = basis, row 3 = translation; identity in l4_pool, a half turn + translation on l4_traprooms' poles [O]. Points are transformed by it (0x49BA20 MATH_TransformPointByMatrix); row-vector convention confirmed by the poles landing on their bars [O] |
| 0x48 | u16 id (copied to MarkUp+0x2E) |
| 0x4A | u16 (copied to MarkUp+0x2C introId) |
| 0x4C | u8 kind (0 → flags from type; 1 → +0x98 flagsByte byte copied) |
| 0x4D | u8 type |
| 0x50 | u8; bit 2 → MarkUp+0 |
| 0x98 | ptr → byte (equals type in l4_pool) |
| 0x9C | u32 point count |
| 0xA0 | ptr → points, 32 bytes each: float4 position (w = 1), float4 (0, 0, 1000, 0) in every point seen [U] |

Type → MUD flags = `switch 0x5D6F90 | switch 0x5D70A0` [O] (names from the TR8 MUD flag bits in TRLAU-menu-hook):

| type | flag | name | | type | flag | name |
|---|---|---|---|---|---|---|
| 1 | 0x40000000 | ledgegrab | | 11 | 0x80000 | rope |
| 2 | 0x20000000 | jumplanding | | 12 | 0x40000 | cover |
| 3 | 0x10000000 | enemydropdown | | 13 | 0x20000 | perch |
| 4 | 0x8000000 | pole | | 14 | 0x10000 | balancebeam |
| 5 | 0x4000000 | vertpole | | 15 | 0x10 | pillar |
| 6 | 0x2000000 | horizpole | | 16–20 | 0x4000…0x400, plus 0x8000 | free-climb holds: 0x8000 markup must have exactly 3 points (0x5D6F00 Markup_DisableBadPointCount) and is a Lara attach target (0x707C60 FreeClimb_RootFromHold) [O]; TRLAU's TR8 name CONSTRAINEDGROUND and the sub-bits' meanings are [U] |
| 7 | 0x1000000 | zipline | | 10 | 0x100000 | water (volume path: no polyline bit) |
| 8 | 0x800000 | railslide | | other | 0x80000000 | disabled |
| 9 | 0x400000 | ladder | | | | |

Types 1–9 and 11–15 also get bit 0 (POLYLINE); 0x5BE650 Markup_InitBoxMudFlags then ORs 0x8, and 0x4 when the polyline has segments. [I] that
the two switches are the MarkupManager virtuals at vt+0x1C/+0x20 called there (adjacent code, matching the observed types).

l4_pool: 73 items: 61 ledgegrab, 10 balancebeam, 2 jumplanding [O]. All ledge points lie within 16 units of collision
geometry (`CollisionRealData` test), and in the `--show-collision` screenshot the yellow ledge lines run exactly along
the edges of the protruding ledge stones [O].

Markup types in all units (2026-10-18, throwaway survey over the markup2 item type bytes) [O]: 1 227 ledgegrab, 14
jumplanding, 25 pole (4), 0 vertpole, 3 horizpole, 2 railslide, 7 ladder, 34 perch, 94 balancebeam, 29 pillar, 74 / 82 /
55 / 93 / 34 of types 16–20, 6 of type 0; no zipline, rope or cover items. Units with traversal markup:

| type | units (count) |
|---|---|
| 2 jumplanding | l2_maproom 5, l7_helheim01 3, l4_pool 2, l2_junglehub 2, l2_cliffclimb 1, l5_valaskjalf 1 |
| 4 pole | l4_traprooms 15, l5_valaskjalf 6, l2_junglehub 2, l3_main_hall 1, l4_temple 1 |
| 6 horizpole | l2_upperhallway 2, l2_junglehub 1 |
| 9 ladder | l7_arctic_sea 4, l1_ship_sinking_hall 3 |
| 14 balancebeam | l3_chapel 13, l2_hubhall 10, l4_pool 10, l5_valaskjalf 8, l2_junglehub 6, l2_norsehall 6, l7_arctic_sea 6, l2_towerconnector 6, l2_towerroom 5, l4_temple 5, + 10 units with 1–3 |
| 16–20 | l2_norsehub, l7_yggdrasil_end, l2_cliffclimb, l2_puzzleroom, l4_traprooms, l1_baldrsstairs_a, l1_ship_sinking_hall, l4_temple |

The item matrix is not always identity: l4_traprooms' poles carry a translation and a half turn about Z (pole 1336:
points (11061.8, 632.1, 777.5)… with translation (25284.1, −20223.3, 6355.0) → (14222, −20855, 7133)); after the
transform every pole axis lies 11 units under the collision surface of its bar [O], which confirms the row-vector
convention. Balance beam lines lie on the beam's collision top (±0) [O]. l4_pool's ledge 1253 runs up to ~180 units
inside the collision top of its rock [O].

The 0x5C-byte "markup items" at Level+0x08 markupList/+0x0C markupItems (0x5CE4F0 MarkupManager_AddMarkupBoxes; MarkUp+0x58 → PolyLine `{int n; pad; float4 points[n]}`)
have a count of 0 in all 82 units [O]. Objects bring their own, per model [O]: 0x5D0610 Instance_AddModelMarkupItems passes
`model = object +0x40 [instance model index]` (0x5B41E0 Instance_GetModel, ECX = the instance) — the model DTP's +0x54 markupCount count and
+0x58 markupItems items — to 0x5CE4F0 MarkupManager_AddMarkupBoxes with the instance as each markup box's owner (box +0x0C owner_C; the instance's list +0x2D8 markupBoxes,
mask 0xFFFFFFFF). Every instance whose current model has items gets them (callers 0x4D78D0 UberObjectSection::UberObjectSection uber objects, 0x5BA480 INSTANCE_InitModelBirthEffects /
0x5BA650 INSTANCE_InitAfterModelChange model changes, 0x5D07E0 INSTANCE_CreateInstance instance creation). Item layout: +0x28 flags_28 u32 flags (0 = from the type byte), +0x2E u16
id, +0x30 s16 segment (the box sits in that segment's matrix, 0x5C41A0 MarkupBox_UpdatePlacement), +0x33 u8 type (the types above), +0x34
position, +0x40 box, +0x58 → polyline (points in that segment's space, moving with
the instance). Survey (2026-11-07, every object DRM): 83 models of 77 objects, all flags 0 — ledgegrab loops round the
tops of push blocks (`ca_pu_block_a` ±189.6 at 410.8, `ma_rb_pushblock_training`, `sa_rb_pushable_weight`,
`ar_pu_valaskjalf_entry` ±205.4 at 410.9, `ca_pu_block_grapple`), breakable ledges, cog wheels and the valgrind column
rings, Thor's hammers, `sh_ei_combat_crate_a`; poles (type 4 / 6) on the portable poles, hpoles, chains, snake heads.
Loops run counter-clockwise seen from above, so their hang side (right of the direction) is outside. Ours:
`physics::ObjectPhysics::markup` / `markupSegment` (every model), placed each tick by `World::tickObjectMarkup`
(GAMEPLAY.md "Moving markup"). Unit items: +0x4A is the box's "introID" (MarkUp +0x2C), 0 in every unit: no unit
markup belongs to an instance.

### Camera records [O]

A markup item's camera commands are `{u32 command, args}` × 0x18 bytes at item `+0x64` cameraCommandCount count / `+0x68` rootOffset pointer, the
same commands as the camera settings' mode list (tru.exe 0x5FE800 CameraMarkup_GetCommandRecord → 0x6019D0 LaraCamera_ApplyCommandList). Command `0x12` points at one of the
unit's camera records: unit data (Level+0x74) `+0x208` cameraRecordCount count, `+0x20C` cameraRecords array of 0x70-byte records:

| Offset | Meaning |
|---|---|
| +0x00 | 4×4 matrix (identity in every record seen) |
| +0x44 / +0x48 | point count / 0x20-byte Hermite points `{float4 position, float4 tangent}` (unit frame, like markup) |
| +0x4C | type: 0 point nearest the camera pivot (0x605A20 CameraRecord_NearestSplinePoint), 1 / 2 along her markup / one minus (0x5F7510 CameraRecord_GetMarkupFraction / 0x5F7550 CameraRecord_GetMarkupFractionInverse), 3 by the index of her markup in the list (0x605ED0 CameraRecord_PointByMarkupIndex) |
| +0x50 / +0x54 | count / markup item pointers |
| +0x58 | turn speed, deg/s |
| +0x5C | distance speed, units/s |
| +0x60 | radius (with +0x6D: no camera collision within it of the point, 0x606070 CameraRecord_IsWithinNoCollisionRadius) |
| +0x64 / +0x68 | count / 0x44-byte force records `{type, k, curve}` (0x5F2180 CameraForce_EvalStrength) |
| +0x6C / +0x6D | byte: drive the distance too / the radius bypass |

The record applies while Lara is on that markup (player +0xC94 attachedMarkup → CameraManager +0x74 +0x24) and the camera mode is
listed for the markup's type in the camera settings' table +0x14C (0x5F9960 CameraSettings_MarkupTypeHasMode). `World::updateOrbitCamera` uses it;
GAMEPLAY.md "Camera" has the behaviour. Units with records: l2_cliffclimb 47 markups (types 0 / 1 / 3), l4_pool 31,
l5_valaskjalf 28, l1_kraken_room 24, l7_arctic_sea 23, l4_trailstart 10, l3_main_bedroom 3; l1_seatop and
l4_ballcourt none.

## Our implementation

- `loadLevelCollision` merges all terrain-group meshes (signal group skipped) into one `CollisionMesh` in the render
  frame, `Face::group` = terrain group index. Groups other than 0 in l4_pool are small meshes with TerrainGroupExtra
  flags (0xE005E700 …); several do not sit on render terrain [O] (median 150–1370 units off), [I] doors/platforms
  driven by instances. They are kept; filter by `group` if needed.
- BVH: median split on the longest centroid axis, ≤ 4 faces per leaf, children allocated in pairs.
- Queries: `raycast` (Möller–Trumbore, double-sided, normal faces the origin; rays within ~1e-5 rad of a face's plane
  miss it), `sweepSphere`/`sweepCapsule`
  (conservative advancement on exact segment–triangle distance; convex distance under translation ⇒ Newton step
  never overshoots; 1e-3 unit contact tolerance; flags `kSweepSkipLeaving` = a face touched at t = 0 that the move does
  not close on is no hit, `kSweepOneSided` = faces met from behind are no hit: both used by `Player::slide`),
  `closestPoint`, `overlapCapsule`, `groundProbe` (ray −Z). All take the tru.exe query mask.

## Verification

`--show-collision` screenshots of l4_pool (GL; kept privately, not committed): red collision wireframe lies on the
render terrain edges (pillars, floor slabs, walls); yellow ledge markup on ledge edges [O].

Ground agreement, l4_pool (`CollisionRealData.PoolCollisionMarkupAndRenderAgreement`, 2026-10-18) [O]: 38 628 vertical
probes on a 100-unit grid, stepping down through every collision surface; 51 401 floor crossings (CCW normal z > 0.7);
88.6 % have a render-terrain surface within ±64 units on the same vertical; of those |Δz| median 8.4, p90 11.9,
p99 54.8; 9.1 % within 1, 19.4 % within 4, 92.3 % within 16 units. The offset is not a frame error: per height level
the main floors differ by −10/−11 (pool floor: collision −3477, render −3487/−3488), −8 (2844 vs 2836), −4 (−316 vs −320)
and 0 (−2212 vs −2212); [I] collision floors are flat planes on top of the render floor relief. Top-down first hits are
not comparable (render roofs are thick shells at ~11 000, collision has lids at ~9 000).

Survey of all 82 unit DRMs (throwaway tool over `loadLevelCollision` + `formats::loadLevelScene` render geometry,
200-unit grid, 2026-10-18) [O]:

- All 82 load with no warning or exception (leaf counts match numFaces everywhere): 875 749 faces, 1 779 markup
  polylines. `l1_cine_ship_sinking` has no collision; `l1_seatop` has a single 2-face plane at z = −548 304
  ([I] a kill/fallback plane).
- Per-unit median |Δz| of matched floor crossings: min 0.0, median 3.2, max 35.0. Units whose signed Δz histogram
  was inspected peak at exactly 0 (l4_pool levels at −2212, l2_maproom, l2_cliffclimb), the spread being render relief
  below flat collision; in l5_startsnow the render surface lies 24–58 units above collision ([I] snow Lara sinks into).
- Floors without render geometry within ±64 are common outdoors (l1_ship_exterior 1.9 %, l7_himalaya_end 27.6 %
  matched): [U] water surfaces and other render geometry we do not decode (skydome, water, object collision).

## Validation

`collision::loadLevelCollision` throws `cdc::FormatError` when section 0 is not a General section or `Level::terrain`
is missing ("not a unit DRM"), when a required pointer is missing ("missing pointer: …"), when Level (0x8C bytes),
Terrain (0x18), a mesh or an array runs past its section, and when a face references a vertex ≥ the vertex count.
`game::loadUnitData` propagates it (the unit fails to load); the viewer reports it and draws no collision.

| Check | Enforced by |
|---|---|
| loader rejections (synthetic unit): face vertex ≥ vertex count; vertices / faces / BIH / terrain groups / mesh header / Terrain past the section; missing face, group or terrain pointer; section 0 not General | `Collision.LoaderRejectsMalformedMeshes` |
| our BVH and queries (synthetic meshes) | `Collision.RaycastFloorAndWall`, `MaskAndIgnoredFaces`, `MatchesBruteForce`, `PartsMatchOneBuild`, `SphereAndCapsuleSweeps`, `ClosestPointAndMarkupFlags` |
| real units parse and agree with the render terrain / tru.exe group gates | `CollisionRealData.PoolCollisionMarkupAndRenderAgreement`, `TerrainGroupEnableGatesQueries`, `CameraSkipsTheTerrainGroupsTruSkips`, `SightSkipsTheTerrainGroupsTruSkips`, `LaraSkipsTheTerrainGroupsTruSkipsForThePlayer` |

## Open questions

- [U] Meaning of face flags (+0x0C other than 0x40), clientFlags, material; TerrainGroupExtra flags.
- [U] Level+0x80 origin in tru.exe; the second float4 of markup points; which of the five free-climb hold types (16–20)
  selects which `DICE_*` clip set.
- Face flags byte (+0x0C) [O]: bits 0x01..0x3F are set on almost every wall (99.5-100 % in l3_main_bedroom,
  l4_pool, l4_ballcourt, l2_hubhall, l2_cliffclimb, l3_main_hall, l5_startsnow; 2026-10-29 survey), consistent
  with TRLAU's `adjacencyFlags` [I]. An earlier reading of them as "climbable rock" made every wall climbable; free
  climbing now uses the markup 16–20 holds (GAMEPLAY.md "Free climbing").
- [O] `terraingroup` native SetEnabled (2) and IsEnabled (3) resolve the member's stream-unit/model identity. The
  world maps that identity through loaded portal links, updates the source unit and rebuilds merged collision with
  per-unit group enable bits; ray, sweep and closest-point queries skip disabled groups. The l2_hubhall trigger
  plane 2571 disables model 5 and enables model 1 in `GameReal.TerrainGroupNativeUpdatesMergedCollision`.
- [U] Moving terrain groups: which instance drives them, and their runtime transforms.
- Object-DRM markup: decoded (above, GAMEPLAY.md "Moving markup"). [U] per-instance collision of non-solid segments.

## Tools

`ou-asset collision <gameDir> <unit> [-o out.obj]` (e.g. `pc-w\l4_pool.drm`): walks the game BIH of every terrain
group straight from the DRM (node/inner/leaf counts, depth vs the stored tree height, leaf faces vs numFaces, a check
that every node is reached once), then prints `loadLevelCollision`'s face tables (histograms of flags, mask,
clientFlags, material, faces per group) and every markup item (id, type, points, intro, camera record). `-o` writes the
merged mesh as OBJ with one `g group<N>` per terrain group. [O] l4_pool: 7 groups with a mesh, all BIH checks `ok`
(group 0: 5 811 faces, 5 591 nodes, depth 22 = height 22), 6 043 faces, 73 markup items (61 ledgegrab, 10
balancebeam, 2 jumplanding).
