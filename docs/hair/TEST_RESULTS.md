# Strand hair: self-test and benchmark

`ou-game --self-test-hair REPORT.json` and `ou-game --benchmark-hair REPORT.json` check and time Lara's strand hair with
the game's own renderer (docs/hair/ENGINE_ARCHITECTURE.md §2.9, spec §33). Code: `src/app/game/HairTest.{hpp,cpp}`;
ctest `game_hair_selftest` (label `hair`) and `game_hair_benchmark` (label `perf`).

## Running

```
ou-game --game-dir DIR --renderer vulkan --hair high --self-test-hair r.json [--hair-strict-budget] [--hair-groom G.json]
ou-game --game-dir DIR --renderer vulkan --hair high --benchmark-hair b.json [--frames N] [--width W --height H]
```

- The quality under test is `--hair` (or the config); `original` tests `high`.
- Exit code: `0` every check passed; `1` a check failed; `77` skipped — no game directory, no display or renderer, or at
  least one check could not measure (for example the renderer returned no strand readback). A skip never counts as a
  pass. The benchmark exits `77` when strand hair never became active (no incremental cost to measure).
- Run inside a private compositor, never on the desktop (the window is real), one GUI run at a time:
  `flock W/ou-gui-ctest.lock W/heavy.sh -m 8G dbus-run-session -- W/CineFid23-scratch/inkwin.sh TAG ctest --test-dir
  build-hair -R '^game_hair_selftest$'` (W = `/mnt/1st4TB/Projects/openunderworld-work`).
- Vulkan validation is counted when the layer is on (Debug builds by default, `OU_VK_VALIDATION=1` otherwise): the
  runner taps stderr for the debug messenger's `[vk error]` / `[vk warn]` lines.
- GPU pass times come from `OU_VK_PRESENT_STATS` timestamps (the runner sets it) through `hair::Status`.

## Scene

Lara's outfit model (`pc-w\lara.drm`, the first of `hair::laraOutfits()`) at the origin in bind pose, no level geometry.
The test moves her world matrix (`hair::Instance::toWorld`; the palette stays the bind pose) and drives
`hair::Controller` with the same inputs `main.cpp` gives it (levelLoads, respawns, scene builds, wetness, water surface,
wind). Legacy hair follows `main.cpp`'s rule: strand hair available -> cards `ShadowOnly`, else `Visible`. The camera sits
behind her head. Strands are read back with `Renderer::hairReadback` (tests only).

**Readback layout** (agreed with VkHair): the simulated guide points of the last frame, world units, `w` = inverse mass,
concatenated in `Groom::groups` order over the groups the quality draws (`minQuality <= preset.quality`), each
`lodGuides(group, preset)` guides x `pointsPerStrand` — `hair::RefSolver::positions()` per group. A readback of any other
size is reported as a layout mismatch and its checks skip.

**CPU reference**: one `hair::RefSolver` per drawn group, built only through `RefSolver::init` (it converts `SimParams`),
`Options{simRate = Frame.simRate, follow = Frame.strandsPerGuide}`, `localIterations = Frame.iterations` when > 0, bones =
`toWorld * palette`, environment and reset from the frame's `hair::Instance`, stepped with the same frame times. Guides
simulate independently (a strand only meets the colliders), so the reference runs the first 32 guides of each group; the
whole-groom CPU solve costs ~0.4 s per frame in a Debug build. Everything the reference needs (settled rest shape after a
reset, colliders, root-contact guides) is computed from the `hair::Groom` at runtime, so a regenerated or pre-settled
groom needs no test change.

**Collision under test**: `RefSolver` models capsules only. The checks that compare with it force `hair_collision =
capsules` on the GPU too (the report's `reference_collision` says which mode the config asked for);
`sim.collision_sdf` runs the configured SDF pass and judges invariants only.

**Chaos envelope**: Lara's scalp guides start in contact with the head colliders, so a rounding-level difference can put
a point on the other side of a contact switch (or the two-threshold VSP switch) and the guide then follows another, equally
valid path. Measured with the reference itself: a world offset of 3e-5 units moves scalp points by up to 1.9 units within
5 frames, ponytail / front locks / flyaways by < 0.06 units over 3 s. A point-exact GPU = CPU comparison over long horizons
is therefore not a property of the solver. The runner steps a second, **jittered** reference in lockstep: same guides,
world translated by `1e-4 + 2.4e-7 x |translation|` units (about two float ULPs at that distance) in a new random direction
every frame — input noise of the size GPU-vs-CPU rounding produces. Per group and frame it compares GPU and jittered
reference against the reference:

- **point**: the 99th percentile of the GPU's per-point distance <= `0.05 + 4 x` the jittered reference's max distance
  (<= 1 % of points may sit across a switch; the max is reported as `gpu_point_max`);
- **centroid** of the reference guides: GPU <= `0.05 + 4 x` the jittered reference's centroid shift. Centroids are the
  rigorous part: a switch moves a point, not the group.

Near the origin with no contact switch the envelope collapses to the floors (front locks during the walk: GPU p99 0.0015,
centroid 0.0004 vs floors 0.05).

**Length**: segment extension is split in three classes, all reported:

- *free* segments (no movable end within 0.01 units of a collider surface): judged against 3 % / 5 %;
- *contact* segments: the final contact push wins over length (GPU_SIMULATION.md §4), so they are judged against the CPU
  reference's own contact extension on the same guides (`<= 1.25 x CPU + 0.02`);
- *root contact*: the root segment of guides whose first movable bind point lies inside a collider (+ margin). The push
  lifts that point every substep; the segment reaches +159 % (flyaways) / +36 % (scalp). That is a groom fit property (bind
  pose inside the collider), reported as a warning with the guide count, not judged; HairLook is moving those bind points
  out of the colliders in the generator.

## Checks

| id | what is measured | passes when |
|---|---|---|
| `asset.load` | groom generated from the game data (or `--hair-groom` loaded); groups, colliders, preset strand counts | no exception |
| `asset.validate` | `hair::validate`; presets low..cinematic | no error; every preset exists, strand counts grow |
| `binding.skeleton` | `validate(groom, skeleton bones)` + bind errors | none; `skeletonBones` = the outfit skeleton |
| `gpu.init` | `Status.supported`, `reason` (Vulkan) | supported, no reason |
| `gpu.active` | `Status.active` after 3 frames with a groom | active (shaders, pipelines, passes ran) |
| `gpu.readback` | `hairReadback` size | = reference points |
| `legacy.hidden` | built legacy mode, shadow-only card submeshes | strand hair on: `ShadowOnly`, > 0 card submeshes; off: `Visible`, none |
| `sim.root_attachment` | GPU root vs CPU skinning of the rest root, every guide, walk 3 s | <= 0.01 units |
| `sim.finite` | every position finite; movable point speed between frames | speed <= 1.05 x 4740 units/s |
| `sim.length` | segment extension classes, every guide, walk 3 s | free < 3 %, contact within the CPU's; root contact warned |
| `sim.collision` | deepest movable point inside a capsule beyond its margin | > -0.1 units |
| `sim.parity` | walk 3 s, chaos envelope | point p99 and centroid per group within the envelope |
| `sim.collision_sdf` | collision = sdf, walk 2 s: roots, lengths, depth inside the true capsules | root <= 0.01, free < 3 %, contact within the CPU's, > -0.1 units |
| `sim.stability.spin` / `.sprint_stop` | spin 4 rev/s 2 s; 0 -> 8 m/s in 1 s, stop in one frame | free < 5 %, contact within the CPU's, speed bound, envelope |
| `controller.teleport_reset` | 3000-unit root jump | `Instance::reset` set |
| `sim.stability.teleport` | the jump frame (re-pose + settle) | free < 5 %, contact within the CPU's, envelope vs the reference's settled shape |
| `sim.frame_rate_independence` | same 1 s of motion at 240/144/60/30 fps, fixed sim rate | per group: centroid shift <= 0.25 vs 240 fps; point drift <= 0.05 + 4 x the CPU reference's drift |
| `lod.continuous` | adaptive at a 0.1 ms budget during a straight walk at constant projected size: `lodScale`, `Status.strands`, resets, finiteness | never grow, no reset (skip when the GPU is already under budget) |
| `env.wetness` | wetness 0 -> 1 -> 0 over 3 s of walking: `Instance::wetness`, resets, lengths, envelope, effect | follows, none, as above, a group centroid >= 0.25 units from the same walk dry |
| `env.underwater` | water surface over the head and back while walking: `Instance::submersion` (from that frame's head), resets, lengths, envelope, effect | follows `Controller`'s ramp, none, as above, centroid >= 0.25 from the dry walk and mean z above it while submerged |
| `reset.respawn` / `.checkpoint` / `.level_transition` | respawn count; level load + scene rebuild; level load + 5000-unit move and turn | reset on that frame only; free < 5 %, contact within the CPU's, envelope vs the settled shape |
| `quality.switch` | low..cinematic, then original, then back | each active with more strands; original: no `hair::Frame`, cards `Visible`; back: reset, active |
| `quality.switch_memory` | `Status.bytes` per quality over two low..cinematic cycles (original in between) | equal per quality in both cycles (nothing accumulates), growing with quality |
| `resources.cleanup` | `Status.bytes` after a frame at original | 0 |
| `memory.vram` | max `Status.bytes` per quality | > 0 and < 1 GiB |
| `perf.budget` | mean hair GPU ms (sim + shadow + draw) over the walk | <= spec §28 upper target (low 0.30, medium 0.50, high 0.80, ultra 1.30, cinematic 2.50; adaptive: `hair_budget_ms`). Warn-only (pass with a warning) unless `--hair-strict-budget` |
| `vulkan.validation` | `[vk error]` lines during the hair frames | 0 (skip when the layer is off) |
| `fallback.original` | renderer restarted with `OU_VK_NO_HAIR=1`, 5 frames | unsupported with a reason, not active, no frame sent, cards `Visible`, 0 bytes |

Checks that need strands skip with the reason (`strand hair never active`, `readback unavailable`, `readback layout
differs`). When strand hair is not active after the first frames, the motion sequences are cut to 4 frames (the report's
`motion_frames_capped` says so): the Controller-level parts (reset flags, environment) still run. Every report line has the
seconds since start (`seconds`).

### Tolerances

| Tolerance | Value | Why |
|---|---|---|
| root | 0.01 units | GPU and CPU skin the same root with the same math; measured 0.0001 near the origin, 0.007 at 3600 units |
| free extension, walk / extreme | 3 % / 5 % | RefSolver's 2 % strain limit (measured 2.0-2.2 % on free segments) plus slack |
| contact extension | <= 1.25 x CPU + 0.02 | collision wins over length by design; the GPU must not stretch more than the reference on the same guides |
| contact | 0.01 units | a point this close to a collider surface (beyond margin) was placed by the push |
| penetration | 0.1 units | the solver's contact push leaves > -0.001; slack for capsule positions taken at frame end |
| point / centroid floor | 0.05 / 0.05 units | parity harness 0.01 over 151 substeps; float rounding of world coordinates over seconds |
| chaos factor | 4 x jittered reference | one jittered sample underestimates the spread of a chaotic system; GPU rounding is per operation, not only on input |
| point statistic | 99th percentile | a contact / VSP switch moves single points by up to the strand's width; <= 1 % may cross |
| frame rate | 0.25 units (centroid) | only the bones' sub-frame interpolation differs; measured GPU 0.02, CPU 0.02 |
| environment effect | 0.25 units | wetness / water change the centroid by 17 / 50 units in the measured run: far above noise (centroid parity <= 0.04) |
| speed | 1.05 x maxSpeed (4740 units/s) | the solver clamps velocity per substep |

## Report (spec §33)

Top level: `test`, `status`, `exit_code`, `hardware` (`cpu`, `api`, `gpu`, `driver`, `description`), `graphics`
(resolution, msaa, rt, fsr, frame generation off, vsync off, hair settings), `simulation` (sim rate, iterations, wind,
wetness), `tolerances`, `timings` (`mean_hair_ms`, `timed_frames`, `budget_ms`), `memory` (`max_bytes`, per quality),
`validation` (error / warning counts, first messages), `summary` (passed / failed / skipped), `tests[]`. Each test:
`id`, `expected`, `actual` (the measured values), `status` (`pass` / `fail` / `skip`), `pass` (bool, null when skipped),
`details` (failure or skip reason, or a warning).

Benchmark: `phases.original` and `phases.hair` (same scene, same motion, vsync off, frame generation off, 60 warm-up
frames then `--frames` (600)): `frames`, `mean_ms`, `avg_fps`, `p95_ms`, `p99_ms`, `max_ms`, `low_1pct_fps`,
`low_0_1pct_fps` (FPS of the mean frame time of the slowest 1 % / 0.1 %), `generated_frames_excluded` (frame
generation is off; generated frames are never counted as native); `phases.hair.hair_gpu_ms` (`sim`, `shadow`, `draw`,
`total`), `hair_bytes`, `strands`; `incremental_frame_ms` = hair mean - original mean.

## Results

### 2026-12-13, final run on the merged tree (agent/HairPerf at e63ab21a)

RX 7900 XTX (RADV NAVI31), radv Mesa 26.3.2, Vulkan 1.4.363, Ryzen 9 9950X3D; 1280x720, `--hair high` (collision sdf,
shadows deep, hair RT on, RT 1). Report: `hair-research/HairPerf/st/final/report.json`. **30 pass, 0 fail, 1 skip**
(exit code 77, because a skip is never counted as a pass).

- skip: `vulkan.validation`, because the validation layer was off in this run. Khronos validation with 0 errors was
  recorded separately in the HairRt and HairBraid runs (below, and `BRAID.md` §7).
- The two GPU defects of the run below are fixed: `sim.collision_sdf` (SDF sign rule and per-strand collide,
  fe5f0370) and `sim.stability.sprint_stop` (substep clock, e63ab21a).
- Measured: root error ≤ 0.00013 units; free stretch 2.05 % (CPU 2.02 %); deepest penetration −0.00006 (capsules) /
  −0.00003 (SDF) units; root-contact stretch 0 (the groom fit warning of the run below is gone); 0 non-finite frames.
- `perf.budget`: passes with a warning, 1.545 ms mean hair GPU time against the 0.80 ms target (self-test scene, every
  strand drawn; warn-only without `--hair-strict-budget`).
- Peak hair memory 118.4 MB (cinematic).

### 2026-12-13, agent/HairTest2 on agent/Hair 4b61dddb (VkHair in game)

RX 7900 XTX (RADV NAVI31), radv Mesa 26.3.2, Vulkan 1.4.363, Ryzen 9 9950X3D; Debug build, validation on, 1280x720,
`--hair high` (config collision: sdf). `ctest -R game_hair_selftest`: exit 1 in 312 s; 29 pass, 2 fail, 0 skip. The 12
failures of the previous run were the reference (SDF vs capsules, chaotic scalp, bind pose vs settled shape); the 2 left
are GPU defects.

- pass (29), measured: roots <= 0.007 units; free extension <= 2.05 % (CPU 2.03 %); contact extension = the CPU's
  (0.0349 vs 0.0349); walk parity front locks p99 0.0015 / centroid 0.0004, ponytail 0.032 / 0.0014, scalp p99 1.23 (its
  jittered reference: 3.4) / centroid 0.036; teleport and level transition re-pose to the settled shape (ponytail p99
  within the floor; one ponytail point crosses a contact switch at 5000 units: max 0.28); frame rate: centroid shift GPU
  0.022 vs CPU 0.024; wetness moves a group centroid 17.1 units from the dry walk, water 50.6 units with the hair 12.0
  units higher while submerged; quality switching holds 9.6 / 22.7 / 47.3 / 88.4 / 118.4 MB for low..cinematic in both
  cycles; 0 validation errors. `sim.length` warns: 113 drawn guides have their first movable bind point inside a collider,
  their root segment reaches +159 % (groom fit, see Length above).
- `perf.budget`: pass with warning, 2.69 ms mean hair GPU time at 1280x720 Debug (target 0.80 ms).
- **fail `sim.collision_sdf`** — the SDF collision pass tears strands. Repro: `--hair high` (SDF is the preset default for
  medium..cinematic), walk 2 s at 60 fps: a free mid-strand segment of scalp guide 327 (segment 6, rest ~4 units) is
  extended 25x (+2504 %), points sit 1.39 units inside the true capsules, the GPU drifts from the capsule reference by
  40 units (ponytail); contact segments +24.8 % vs the CPU's 3.6 %. The same walk with `hair_collision = capsules`
  (`sim.length`, `sim.parity`, `sim.collision`): free extension 2.05 %, penetration -0.0001, GPU = CPU within the
  envelope. Defect in VkHair's SDF pass (hair_sdf.comp mode 3 / its capsule proxy), handed to HairPerf.
- **fail `sim.stability.sprint_stop`** — 0 -> 8 m/s in 1 s then stop in one frame: free extension 15.1 % at scalp guide
  572 segment 0 (pinned root -> first point; not a root-contact guide, not on a collider at frame end). RefSolver on all
  973 high-LOD scalp guides (and 410 ponytail, 39 front-lock guides), same motion, same classification: <= 2.06 %. The
  32 reference guides match (contact extension 0.0987 vs CPU 0.0987, centroids within the envelope), so the extra stretch
  is GPU-only on guides outside the reference prefix.

### 2026-12-12, agent/HairTest on agent/Hair 10b362c6 (VkHair passes not implemented yet)

RX 7900 XTX (RADV NAVI31), radv Mesa 26.3.2, Vulkan 1.4.363, Ryzen 9 9950X3D; Debug build, validation on, 1280x720,
`--hair high`. `ctest -R game_hair_selftest`: exit 1 in 27 s; 8 pass, 1 fail, 20 skip.

- pass (8): `asset.load`, `asset.validate`, `binding.skeleton`, `gpu.init`, `legacy.hidden`, `controller.teleport_reset`,
  `vulkan.validation` (0 errors, 4 warnings from existing scene pipelines), `fallback.original`.
- fail (1): `gpu.active` — the renderer reports strand hair supported but `Status.active` stays false: the VkHair pass
  bodies are empty in this tree.
- skip (20): every check that needs strands (`never active`), `quality.switch` (original and back were correct),
  `resources.cleanup`, `memory.vram` (`Status.bytes` never > 0), `perf.budget` (no timed active frame).
- Benchmark (`--frames 120`): original 23.4 ms mean, hair phase 23.4 ms (nothing drawn), exit 77 "strand hair not
  active".

### 2026-12-13, agent/HairRt on agent/Hair 4b61dddb (deep opacity shadow, hair BLAS)

RX 7900 XTX, radv Mesa 26.3.2. Details: `DEEP_SHADOWS.md`, `RAY_TRACING.md`; logs and shots in
`hair-research/HairRt/shots/`.

- Khronos validation (Debug, `OU_VK_VALIDATION=1`, l2_cliffclimb yacht + 030_med_yacht f251): medium / high /
  cinematic `--rt full`, high `--rt off`, Lara in the sea with RT reflections: 0 errors; 10 warnings per run, the
  existing tessellation SPIR-V-interface warnings (`--hair original` prints the same).
- `--hair original` byte-identical to 4b61dddb (Release, l3_main_bedroom close camera, `--rt` default).
- `ou_hair_tests` (Debug): 35 pass, 2 skip.
- Hair RT cost, high, yacht close-up, Release, `--rt full`: RT trace +0.005 ms (1080p) / +0.02 ms (4K), scene
  +0.05 / +0.21 ms, hair BLAS refit +0.03–0.05 ms. Deep map passes 0.16–0.35 ms.
- Hair GPU total `--rt full` 1080p: low 0.59, medium 1.41, high 1.76, ultra 2.48, cinematic 3.12 ms; 4K high 2.09,
  cinematic 3.57 ms.
