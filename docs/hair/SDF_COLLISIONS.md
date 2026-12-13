# Strand hair: collisions (capsules, spheres, signed distance field)

Status (wave 1): analytic capsules/spheres in the guide solver and the GPU SDF build/collide kernels are done and
tested against the CPU reference; the Lara collision mesh and the renderer wiring are wave 2.
Tags: **[O]** observed, **[I]** inferred. Code: `src/render/vk/shaders/hair_common.glsl` (shared math),
`hair_sim.comp` (capsules), `hair_skin.comp` mode 2 + `hair_sdf.comp` (SDF), CPU mirror `RefSdf` in
`src/hair/RefSolver.cpp`.

## 1. Analytic colliders (every preset)

- Source: `hair::Groom::colliders` (`Collider { kind Sphere|Capsule, bone, bone1, p0, p1, radius, groupMask }`, bind
  model space). The host uploads only colliders whose `groupMask` has the group's bit (`HairCollider`, binding 7).
- `hair_skin.comp` mode 0 skins each end with its bone (`bone1` for p1 when ≥ 0) at the substep's alpha, using the same
  per-substep bone interpolation as the roots → `HairCapsule` (binding 8). A sphere is a capsule with a = b.
- Response (`hairCollideCapsule` → `hairContact`): closest point on the segment; inside `radius + collisionMargin` the
  point is projected out to that distance along the normal (position projection: the inward motion is absorbed, the
  push becomes velocity in the next substep, as in position-based dynamics), then Coulomb friction shrinks the
  substep's tangential motion by at most `friction · depth`. The response is continuous in depth, so contacts that start
  grazing neither kick the hair nor make GPU and CPU disagree (`GPU_SIMULATION.md` §3).
- Where in the substep: after local shape (position only), inside the root→tip strain-limit pass (position only, so
  the strain limit does not drag points back into the body), and last with friction. [O] Walking sway: worst
  extension 2.2 %, no point deeper than the margin after any step (−0.00000 units over 8 687 contact point-frames).
- Margin: `SimParams::collisionMargin` (units). Lara's proxies: `LARA_GROOM.md` "Recommendation: collision proxies"
  (cranium sphere r 24 inside the cap so roots never start inside, face sphere, neck/chest/shoulder/arm capsules, back
  and pack spheres, lower-back capsule).

## 2. Signed distance field (medium and up)

Port of TressFX 4.1 `TressFXSDFCollision.hlsl` with GPU-computed bounds (OpenUnderworld implementation of the
TressFX 5.0 "GPU SDF AABB" feature; no 5.0 code).

Per frame, after the frame's last substep:

1. Host clears `sdfBounds` (binding 13): `[0..3] = ~0u` (min), `[4..7] = 0` (max).
2. `hair_skin.comp` mode 2, one thread per collision-mesh vertex: linear blend skinning (4 influences) with this frame's
   palette into `collSkinned` (binding 15), and `atomicMin/atomicMax` of the order-preserving uint of x, y, z
   (`hairOrderedUint`) into `sdfBounds` — the GPU AABB, no CPU read-back.
3. `hair_sdf.comp` mode 1 (per cell): the SDF kernels derive the grid from the bounds with `hairSdfFrame`: cubic cells,
   origin = min − `sdfParams.x` (padding), cell size so the padded box fits in cells `[0, n − 3]` on every axis
   (TressFX samples only cells < n − 2). Each cell takes, over every triangle whose AABB grown by one cell plus
   `sdfParams.z` cells (the narrow band; TressFX: 1) holds it, the signed distance (`hairSignedDistancePointToTriangle`,
   sign from the triangle normal (x1 − x0) × (x2 − x0), so the mesh must be closed with outward winding) of smallest
   `FloatFlip3` (smallest magnitude, positive on ties), starting from 1e10 (no data). Triangles are staged through
   shared memory 64 at a time. This is TressFX's init / per-triangle `atomicMin` construct / finalize (three passes) as
   one pass with the same values bit for bit: the per-triangle construct ran ~800 long serial threads and cost
   0.13–0.31 ms per frame at 32³ on the RX 7900 XTX ([O] docs/hair/PERFORMANCE.md).
4. Mode 3 (per guide vertex, movable only): trilinear distance in its cell (all 8 corners must hold data, else no
   collision), gradient by mixed forward/backward differences inside the cell (TressFX `CollideHairVerticesWithSdf`;
   our step is 0.1 cell in cell units — TressFX mixed world and cell units, which only rescaled the gradient), and the
   same `hairContact` response to `sdfParams.y` (margin) with `friction`, then shifts the history by the same push: the
   SDF runs once per frame, so a push carried into the next substeps as velocity (as the per-substep capsules do) would
   kick the strands once per frame by depth / h.

Parameters (`HairSimUniforms`): `sdfDims = cells x, y, z, triangle count`, `sdfParams = padding, margin, band, -`,
`counts1.w` = collision vertex count. Default in tests: 48³ cells, padding 4, margin 1, band 2.

[O] GPU vs `RefSdf` on a 50 × 40 × 30-unit box (12 triangles, skinned to a moving bone, 48³): 51 750 band cells,
max cell difference 0.000055 units; the collide pass touched 120 hair points and matched the CPU within 0.00054 units.
`HairSdf.PushesPointsOutOfClosedMesh`: distances within 0.2 units of the analytic box, points 0.8–1.5 units deep pushed to
the margin.

Limits:

- Narrow band only: a point deeper than about (1 + band) cells inside the mesh is "no data" and is not pushed (TressFX
  behaves the same). Hair never gets that deep in one frame when the capsules run every substep; raise `band` for coarse
  grids. [I]
- Once per frame, after the substeps (TressFX order); the capsules handle the fast per-substep cases.
- Cost: mode 1 loops over (triangle AABB + band)³ cells per triangle; keep the collision mesh coarse (a few hundred to
  a few thousand triangles) [I, to measure in Phase F].

## 3. Lara's collision mesh in the game (wave 2)

What runs [O, `src/render/vk/VkHair.cpp` `capsuleProxy`]: the SDF's closed mesh is built from the groom's colliders that
every group collides with (`assets/hair/lara_groom.json` `"groups": ["all"]`: cranium, face, neck, chest), each
tessellated as a closed capsule (12 segments around, 4 latitude rings per hemisphere; a sphere when it has one end), the
`p0` half rigid on `bone`, the `p1` half on `bone1`, outward winding checked per triangle (the sign of the SDF). About
400 vertices / 800 triangles for Lara; skinned each frame by `hair_skin` mode 2 at the frame-end pose, the SDF
(48³ cells over its padded bounds) rebuilt each frame with at least one substep, then every group's points collide
with it after the substeps (`hair_sdf` mode 3). The capsules themselves still collide every substep (`hair_skin` mode 0).
So `collision = sdf` adds a smooth, closed union of the same proxies (no gaps between overlapping capsules, a contact
normal from the field) rather than new body detail. One SDF serves every group, so the group-specific colliders (back,
shoulders, arms for the ponytail) stay capsules only: with them in the shared SDF the scalp and front locks were pushed
out of the ponytail's back proxies every frame and threw loops at 240 Hz [O, l3_main_bedroom `--hair cinematic`].

Not done [I]: the original plan was the skin of the game's body (bones 14–17, 52/53/77/78, 102–105, the back gear),
closed and decimated with 4 influences per vertex. The body submeshes are open (neck, arm and waist seams) and skinned
on the CPU each frame; closing and decimating them per outfit is the follow-up. Jolt stays the gameplay physics; hair
never feeds back.
