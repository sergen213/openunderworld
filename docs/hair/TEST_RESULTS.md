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
simulate independently (a strand only meets the colliders), so the reference runs the first 48 guides of each group and is
exact for those; the whole-groom CPU solve costs ~0.4 s per frame in a Debug build.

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
| `sim.length` | segment extension, every guide, walk 3 s | < 3 % |
| `sim.collision` | deepest movable point inside a collider beyond its margin | > -0.1 units |
| `sim.parity` | GPU vs RefSolver per point (reference guides) | <= 0.05 units |
| `sim.stability.spin` / `.sprint_stop` | spin 4 rev/s 2 s; 0 -> 8 m/s in 1 s, stop in one frame | extension < 5 %, speed bound, parity |
| `controller.teleport_reset` | 3000-unit root jump | `Instance::reset` set |
| `sim.stability.teleport` | every point vs its new bind position on the jump frame | <= 64 units |
| `sim.frame_rate_independence` | same 1 s of motion at 240/144/60/30 fps, fixed sim rate; GPU state at equal game time | <= 0.25 units vs 240 fps |
| `lod.continuous` | adaptive at a 0.1 ms budget: `lodScale`, `Status.strands`, resets, finiteness | never grow, no reset (skip when the GPU is already under budget) |
| `env.wetness` | wetness 0 -> 1 -> 0 over 3 s: `Instance::wetness`, resets, parity | follows, none, <= 0.05 |
| `env.underwater` | water surface over the head and back: `Instance::submersion`, resets, parity | follows `Controller`'s ramp, none, <= 0.05 |
| `reset.respawn` / `.checkpoint` / `.level_transition` | respawn count; level load + scene rebuild; level load + 5000-unit move | reset on that frame only; bind distance <= 64; parity |
| `quality.switch` | low..cinematic, then original, then back | each active with more strands; original: no `hair::Frame`, cards `Visible`; back: reset, active |
| `resources.cleanup` | `Status.bytes` after a frame at original | 0 |
| `memory.vram` | max `Status.bytes` per quality | > 0 and < 1 GiB |
| `perf.budget` | mean hair GPU ms (sim + shadow + draw) over the walk | <= spec §28 upper target (low 0.30, medium 0.50, high 0.80, ultra 1.30, cinematic 2.50; adaptive: `hair_budget_ms`). Warn-only (pass with a warning) unless `--hair-strict-budget` |
| `vulkan.validation` | `[vk error]` lines during the hair frames | 0 (skip when the layer is off) |
| `fallback.original` | renderer restarted with `OU_VK_NO_HAIR=1`, 5 frames | unsupported with a reason, not active, no frame sent, cards `Visible`, 0 bytes |

Checks that need strands skip with the reason (`strand hair never active`, `readback unavailable`, `readback layout
differs`). When strand hair is not active after the first frames, the motion sequences are cut to 4 frames (the report's
`motion_frames_capped` says so): the Controller-level parts (reset flags, environment) still run.

### Tolerances

| Tolerance | Value | Why |
|---|---|---|
| root | 0.01 units | GPU and CPU skin the same root with the same math; float rounding at a few thousand units |
| extension, walk / extreme | 3 % / 5 % | RefSolver's 2 % strain limit plus the final contact push (GPU_SIMULATION.md §4) |
| penetration | 0.1 units | the solver's contact push leaves > -0.001; slack for capsule positions taken at frame end |
| GPU vs CPU | 0.05 units | parity harness 0.01 over 151 substeps; these runs last up to 3 s |
| frame rate | 0.25 units | RefSolver < 0.1 between render rates; GPU float slack |
| reset | 64 units | GPU_SIMULATION.md §4: a teleport re-poses every point within 64 units of its new bind position |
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
