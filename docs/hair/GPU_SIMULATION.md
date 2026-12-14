# Strand hair: GPU simulation

Status (2026-12-13): **verified**. The compute shaders, the CPU reference solver and the tests are done. The shaders
run in the game every frame through `VkHair` (4b61dddb), and the self-test compares them with the reference
(`TEST_RESULTS.md`). §5 below records the wave-1 notes for that integration.
Tags: **[O]** observed (test output, code), **[I]** inferred.

Files:

| File | What |
|---|---|
| `src/render/vk/shaders/hair_common.glsl` | Data layout (descriptor set 0, structs, push constants) and **all** simulation math. Valid GLSL *and* C++. |
| `src/render/vk/shaders/hair_skin.comp` | Root frames per substep (16 influences), collider skinning, collision-mesh skinning + GPU SDF bounds. |
| `src/render/vk/shaders/hair_sim.comp` | One guide substep, every phase fused in one dispatch. |
| `src/render/vk/shaders/hair_follow.comp` | Render positions (guides interpolated + follow strands) and tangents. |
| `src/render/vk/shaders/hair_sdf.comp` | SDF build and hair-vs-SDF collision (`SDF_COLLISIONS.md`). |
| `src/hair/RefSolver.{hpp,cpp}` | CPU mirror: includes `hair_common.glsl` as C++, loops the shader phases in the same order. |
| `tests/test_hair_solver.cpp` | `ou_hair_solver_tests` (gtest, suites `HairSolver`, `HairSdf`), CPU only. |
| `tests/hair_gpu_parity.cpp` | `hair_gpu_parity` ctest (label `hair`): the shaders on a headless compute queue vs `RefSolver`; exit 77 without a Vulkan 1.3 device. |
| `tests/hair_groom_fixture.hpp` | `makeTestGroom`: a synthetic `hair::Groom` with its own explicit `SimParams` (the tolerances below were measured with them). |
| `third_party/tressfx/` | AMD TressFX 4.1 HLSL the ports were made from (MIT, not compiled). |

## 1. Provenance

The shader kernels are hand ports of AMD TressFX 4.1 (`third_party/tressfx`, commit `ba0bdacd`, MIT); every ported file
keeps AMD's MIT header and names the HLSL kernels it ports. The 5.0-class parts (two-threshold VSP, GPU SDF bounds,
16 influences, water/wetness response, substepping and interpolation, strain limit, continuous contact) are our own
implementation from the public descriptions and papers cited in the code; no AMD/UE 5.0 code exists in the tree.

| TressFX 4.1 kernel | Ours | Changes |
|---|---|---|
| `IntegrationAndGlobalShapeConstraints` | `hair_sim.comp` phase 1 | Z up; drag toward medium velocity (wind/water) and buoyancy; global stiffness per 1/60 s → per substep. |
| `CalculateStrandLevelData` | `hair_skin.comp` mode 0 | Root frame from 16 influences blended as quaternions (rigid, exact at the root point); bones interpolated per substep; vertex-1 velocity/acceleration and teleport detection kept per strand. |
| `VelocityShockPropagation` | `hair_sim.comp` phase 2 | Two-threshold ramp; acceleration in units/s² (rate independent). |
| `LocalShapeConstraints` | phase 4 | Iterations inside one dispatch; stiffness per 1/60 s spread over the iterations; correction clamped to half a segment. |
| `LengthConstriantsWindAndCollision` | phases 4b, 5, 5b, 6, 7 | Wind moved to integration; inverse-mass distance constraint; strain limit; capsules + spheres with margin and Coulomb friction; velocity clamp fixed (TressFX scaled by clamp²/\|d\|²); NaN guard. |
| `UpdateFollowHairVertices` | `hair_follow.comp` | Separate render buffer; offsets turned by the root frame (TressFX added them unrotated); wetness clumping. |
| `BoneSkinning` | `hair_skin.comp` mode 2 | Writes the SDF AABB with atomics. |
| SDF kernels | `hair_sdf.comp` | See `SDF_COLLISIONS.md`. |

## 2. Data layout (descriptor set 0)

All hair compute shaders share one set layout; each declares only what it uses. Bindings (also listed at the top of
`hair_common.glsl`):

| # | Type | Content |
|---|---|---|
| 0 | UBO `HairSimUniforms` | per group, per frame: `SimParams`, environment, counts (vec4/ivec4 only, so std140 = std430 = C++) |
| 1 | `mat4 bones[2n]` | world-space skin palette (`toWorld * anim::skinPalette`): `[0,n)` previous frame, `[n,2n)` this frame |
| 2 | `vec4 rest[]` | guide bind positions (model space), w = inverse mass (0 = pinned) — `Groom::Group::restPositions` as is |
| 3 | `HairInfluence[]` | per guide: 16 bone indices + 16 weights (128 B) |
| 4 / 5 | `vec4 pos[] / prevPos[]` | simulated guides (world) / Verlet history |
| 17 | `vec4 lastPos[]` | positions at the start of the last substep (true history for drawing) |
| 6 | `HairStrandState[]` | root frames (previous substep, current substep, render time), vertex-1 velocity, reset flag, braid inertia |
| 7 / 8 | `HairCollider[]` / `HairCapsule[]` | colliders in bind space (filtered by `groupMask` on upload) / skinned per substep |
| 9 | `vec4 followOffsets[]` | `Group::followRootOffsets` (stride `followPerGuide`, uniform `counts2.x`) |
| 10 / 11 | `vec4 renderPos[] / renderTangent[]` | strand `(g·(F+1)+j)·pps + i`, j = 0 the guide, F = active follow count |
| 12–16 | SDF | grid, bounds, collision mesh rest / skinned / indices |

Push constants: `HairPush { mode, flags (bit 0 reset), alpha, frac }` (16 bytes).
Workgroups: 64 threads; `hair_sim` / `hair_follow` put `64 / pointsPerStrand` strands in a group, threads
strand-contiguous (a 32- or 64-point strand is one wave on RDNA), so `pointsPerStrand` must be a power of two in 2..64.

`HairSimUniforms` mapping from `hair::SimParams` (all per group): `shape0 = damping, localStiffness, globalStiffness,
globalRange`; `shape1 = lengthStiffness, gravity, vspCoeff, vspAccelThreshold`; `shape2 = friction, waterDrag, buoyancy, h`;
`shape3 = windScale, wetScale, collisionMargin, maxSpeed`; `counts0 = localIterations, lengthIterations, pps, guides`;
`counts1 = bones, colliders, active follow, collision vertices`; `wind = xyz, wetness`; `water = flow xyz, submersion`;
`env = waterSurfaceZ, followTipSpread, airDrag, teleportDistance`; `limits.x = maxStretch`.

Units in the solver: world units (316.056 per metre), Z up, seconds. `RefSolver::init` (the one packing point; VkHair
uploads its uniforms) converts from the `hair::SimParams` units: `gravity` m/s² × 316.056 → units/s² (9.81 m/s² = 3100);
`vspAccelThreshold` is TressFX's pseudo-acceleration |x(n+1) − 2x(n) + x(n−1)| per 1/60 s step, × 3600 → units/s²
(TressFX default 1.208 ≈ 4350 units/s² ≈ 1.4 g); `drag` (air) is the fraction of the velocity relative to the air removed
per 1/60 s → `airDrag` = −60·ln(1 − drag) 1/s; `waterDrag` (1/s) is `RefSolver::Options::waterDrag` (default 6).
Stiffness, damping and `vspCoeff` are fractions; `damping` (TressFX: velocity × (1 − damping) per step),
`globalStiffness` and `localStiffness` are defined per 1/60 s and converted per substep (`hairStepFraction`:
1 − (1 − s)^(60h)), so the same groom behaves the same at 60, 120 and 240 Hz.

## 3. One frame

Host (`VkHair`, wave 2; `RefSolver::step` is the reference sequence; both plan substeps with `hair::SubstepClock`,
`RefSolver.hpp`, so the GPU and the CPU reference take the same substeps for the same frame times). `VkHair` packs each
drawn group through `RefSolver::init` on that group's LOD guide prefix (the uniforms and buffers are the reference's),
frame time = the difference of `hair::Frame::gameTime` (clamped to 0.25 s), bones = `toWorld · palette` of this frame and the
last:

```
setFrame:   bones[0,n) = last frame's palette, bones[n,2n) = this frame's; env into the UBO
plan:       acc += frameDt; n = floor(acc·rate + 1e-3), capped at rate/30 + 1 (60 Hz: 3, 120 Hz: 5, 240 Hz: 9);
            over the cap the excess time is dropped (no catch-up after a spike); substep k gets
            alpha_k = ((k+1)·h − acc_before) / frameDt  (the substep's end as a fraction of the frame)
            after a reset: 1 reset substep + settleSteps (30) at alpha 1, consuming no time
per substep: hair_skin mode 0 (alpha, flags)  →  barrier  →  hair_sim  →  barrier
once:       [SDF: fill bounds (min ~0u, max 0u) → hair_skin mode 2 → hair_sdf 0,1,2 → hair_sdf 3 after the last substep]
            hair_skin mode 1 (render root frames)  →  hair_follow (frac = acc·rate)  →  draws read renderPos/renderTangent
```

Paused game: `frameDt = 0` → no substep; the render frame still follows the (unchanged) pose.

`hair_sim` phases per substep (TressFX order):

1. **Integrate** (movable points): `x + (1 − damping)^(60h)·(x − x_prev) − g(1 − buoyancy·sub)·h²ẑ + Δv·h`, where
   `Δv = (1 − e^{−k h})·(flow − v)` with the axial part scaled by 0.25, `k`/`flow` = air drag/wind or water
   drag/water flow blended by the point's submersion (`UNDERWATER_SIMULATION.md`). Pinned points = skinned bind pose.
   **Global shape** for the first `globalRange·pps` points.
2. **VSP**: the root's rigid motion over the substep `D = (q_cur·q_prev⁻¹, t)` applied with coefficient c to the new
   and old positions. c = `vspCoeff` below `vspAccelThreshold`, smoothstep to 1 at 2× the threshold (acceleration of
   vertex 1, units/s²). Not converted per substep: each substep moves the strand by c of that substep's root motion.
   **Braid and front locks:** the pin's translation is carried independently of rotation. The ends follow less of a
   head turn and responds to changes in the pin's velocity. Its inertial displacement is bounded, and a reset
   clears it. Constant speed does not keep pushing the tip backwards.
   Above the forehead the pull toward the resting shape weakens from root to tip, so the ends can
   swing over the brow and settle again without changing how the crown follows the head.
3. (shared memory)
4. **Local shape** × `localIterations` (one thread walks the strand root→tip), then **4b** capsules (position only).
5. **Length** × `lengthIterations` (even/odd pairs, inverse-mass weighted), then **5b** strain limit root→tip
   (follow-the-leader, Müller et al. 2012) with a position-only capsule push per point.
6. **Capsules** with Coulomb friction on the history; 7 **finalize**: non-finite → skinned bind position at rest;
   speed clamp to `maxSpeed` by rewriting history. Store `pos`, `prevPos`, `lastPos`.

Why the strain limit: at 3100 units/s² and 4-unit segments gravity moves a point 5 % of a segment per 120 Hz substep;
the even/odd iterations then leave a steady 31 % (3 iterations) / 5 % (20 iterations) stretch on a still 16-point strand
[O: measured with the synthetic groom before the change]. The strain limit bounds it at `maxStretch` (2 %).

Why the continuous contact: a contact that starts at depth 0 must not change velocity by a finite amount. The first
version (TressFX-style "keep (1 − friction) of the tangential motion") made GPU and CPU diverge by 0.27 units at the
first grazing contact (float noise decided whether the branch ran) and made frame-rate comparisons with colliders
differ by up to 4 units; with Coulomb friction (tangential motion shrinks by at most `friction · depth`) both vanish
[O: parity 0.0008, frame-rate 0.04 units].

**Render interpolation** (`hairRenderPos`): each guide point is expressed in its root frame at the last two substeps,
interpolated by `frac = acc·rate`, and carried by the render-time root frame. The drawn root is exactly on this frame's
skinned scalp at any frame rate, between substeps the hair moves rigidly with the head, and the shape lags real time by
at most one substep (8.3 ms at 120 Hz).

**Resets**: `flags` bit 0 (load, respawn, level change, cine cut, outfit change), a strand never simulated, or vertex 1
moving more than `teleportDistance` (600 units) in one substep re-pose the strand to its skinned bind shape with zero
velocity; the host then runs `settleSteps` substeps at the frame-end pose.

## 4. Tolerances

All on the synthetic groom (`tests/hair_groom_fixture.hpp`: 64 guides × 16 points, 4-unit segments, head sphere
r 28 + body capsule r 22, roots weighted 0.7/0.3 to two bones; the fixture's explicit `SimParams`), 120 Hz unless
stated. Measured on 2026-12-12 [O]:

| Check | Tolerance | Measured |
|---|---|---|
| Extreme motion (spin 4 rev/s 2 s, 0→8 m/s, 8 m/s→0 in one 60 Hz frame ≈ 49 g, 3000-unit teleport): finite, speed ≤ maxSpeed | stretch < 5 % | 2.5 %; teleport re-poses every point within 64 units of its new bind position |
| Walking sway 3 s: segment extension | < 3 % (2 % limit + final contact push) | 2.2 % |
| Same 1 s of motion at 30/60/144/240 fps, per sim rate (with and without colliders) | < 0.1 units | ≤ 0.042 (30 fps), ≤ 0.009 (60/144 fps) |
| 60 Hz vs 120 Hz sim, same motion | < 3 units | 1.73 (no colliders), 2.17 (colliders) |
| Capsules: movable point inside a collider beyond the margin after any step | > −0.001 units | −0.00000 (8 687 contact point-frames) |
| Underwater vs air (horizontal strands released): tip z after 0.3 s / 4 s | water higher by > 5 / > 2 units, never above rest | air 123.8 / 118.4, water 157.6 / 121.5, rest 175.2 |
| Sudden 0→6 m/s, strain limit off: mean extension, tip trail | VSP < off | 0.35 vs 1.16; 90.5 vs 148.1 units |
| Wet (1.0) follow-strand tip spread | < 0.5 × dry | passes |
| GPU vs CPU, every frame of 151 substeps (reset + 30 settle + 120 in motion with wind, water band, wetness, contacts) | ≤ 0.01 units | 0.00079 positions, 0.00053 render, 0.00005 tangents (RX 7900 XTX, RADV Mesa 26.3.2); no validation messages |

Run them:

```
heavy.sh -m 8G ninja -C build-hair ou_hair_solver_tests ou_hair_gpu_parity
heavy.sh -m 8G ctest --test-dir build-hair -j2 -R "Hair|hair"
OU_HAIR_PARITY_VERBOSE=1 build-hair/ou_hair_gpu_parity      # per-frame GPU/CPU difference
VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation build-hair/ou_hair_gpu_parity
```

## 5. Notes for the renderer integration (wave 2)

- Upload once per groom version: `rest`, `infl`, `colliders`, `followOffsets` (`RefSolver` exposes them in GPU layout);
  zero `state` and set every `rootVel.w = 2` (never simulated) or send the first frame with the reset flag.
- `pos`/`prevPos`/`lastPos`/`state` persist across frames (one set per instance, not per frame in flight: the sim is
  sequential); `bones` + UBO are per frame in flight.
- Cost per substep: one `hair_skin` dispatch (guides + colliders threads) and one `hair_sim` dispatch
  (`ceil(guides / (64 / pps))` groups); local shape and the strain limit are serial per strand (pps steps on one lane).
  [I] For Lara's ~1–3 k guides × 16–32 points this is a few hundred workgroups; to measure in Phase F.
- `hairReadback` (tests only) can read `pos` or `renderPos` and compare with a `RefSolver` driven by the same palette.
