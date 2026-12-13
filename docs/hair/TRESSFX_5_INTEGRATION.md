# Strand hair for Lara (TressFX 5.0-class): start here

OpenUnderworld can draw Lara's hair as tens of thousands of simulated strands instead of the game's hair cards. It runs
on the Vulkan renderer only. This page explains what the feature is, how to try it, what you need to build and run it,
and which document covers each part.

Status on `agent/Hair` (2026-12-13): implemented and switched off by default (`hair = original`). Tags as in the other
hair docs: **[O]** observed (test, capture, log), **[I]** inferred, **[U]** unknown.

## What it is, in one paragraph

The simulation and SDF collision are hand ports of AMD TressFX 4.1 (MIT). On top of those ports, OpenUnderworld adds
its own versions of the features AMD describes for TressFX 5.0: up to 16 bone influences, GPU-computed SDF bounds, a
two-threshold velocity shock, continuous LOD, Marschner shading, deep opacity shadows and ray-traced hair. We wrote
these from AMD's public documents and the research papers. The repository contains no TressFX 5.0 code and no Unreal
Engine code (`LICENSING.md`). Lara's groom is generated from her own Underworld hair mesh and skeleton every time an
outfit loads, so no game asset is redistributed. The original hair keeps simulating underneath, so saves, replays and
gameplay are unchanged.

## Try it

You need a Vulkan GPU, the game installed, and an OpenUnderworld build (see "Build requirements" below).

1. Start the game on Vulkan with strand hair:

   ```
   ou-game --game-dir "/path/to/Tomb Raider Underworld" --renderer vulkan --hair high
   ```

2. In game, open the pause menu, then AUDIO/VISUAL, then APPEARANCE. There you can change OUTFIT, HAIR STYLE
   (PONYTAIL / BRAID) and HAIR QUALITY without reloading the level. HAIR QUALITY also sits under GRAPHICS > QUALITY.
   It is greyed out when the renderer cannot run strand hair, for example on OpenGL.
3. To keep the setting, choose it in the launcher's Graphics page ("Hair quality", "Hair style" and the rows under
   them) or put it in `config.json` (next section).

When strand hair cannot run, the game shows the original hair cards instead. The F1 overlay prints the reason on the
line `!hair: original (<reason>)`, for example `OpenGL: original hair` or `OU_VK_NO_HAIR=1`. When Lara's groom cannot be
generated, stderr also gets `ou-game: strand hair off, original hair: <reason>`.

### Quality presets

| `hair` | Rendered strands (high LOD, every outfit) | Sim rate | Shape iterations | Collision | Hair sun shadow | Hair ray tracing |
|---|---|---|---|---|---|---|
| `original` (default) | the game's hair cards, no strand work | | | | | |
| `low` | 8 424 | 60 Hz | 1 | capsules | shadow map (deep map under RT sun shadows) | off |
| `medium` | 20 928 | 120 Hz | 2 | capsules + SDF | shadow map (deep map under RT sun shadows) | off |
| `high` | 44 568 | 120 Hz | 3 | capsules + SDF | deep opacity map | on when RT is on |
| `ultra` | 83 520 | 120 Hz | 4 | capsules + SDF | deep opacity map | on when RT is on |
| `cinematic` | 112 384 | 240 Hz | 5 | capsules + SDF | deep opacity map | on when RT is on |
| `adaptive` | high's groom, thinned each frame to hold `hair_budget_ms` | as high | | | | |

Sources: preset table `src/config/Config.cpp` `kHairPresets`; strand counts `LARA_GROOM.md` "Strand counts". The count
drawn per view is lower at a distance (`CONTINUOUS_LOD.md`).

### Settings reference

Every setting lives in `"graphics"` in `config.json`. Each has a command-line flag and a launcher row. A value of `auto`,
`0` or unset uses the preset's value (`config::resolve`).

| Config key | CLI flag | Values | What it does |
|---|---|---|---|
| `hair` | `--hair` | `original` `low` `medium` `high` `ultra` `cinematic` `adaptive` | quality preset (above) |
| `hair_style` | `--hair-style` | `ponytail` (default), `braid` | Lara's hairstyle; cosmetic only (`BRAID.md`) |
| `hair_sim_rate` | `--hair-sim-rate` | 0, 60, 120, 240 | simulation substep rate in Hz |
| `hair_iterations` | `--hair-iterations` | 0..20 | local shape constraint iterations |
| `hair_thickness` | `--hair-thickness` | 0.25..4.0 (default 1) | strand width scale |
| `hair_collision` | `--hair-collision` | `auto` `capsules` `sdf` | body collision (`SDF_COLLISIONS.md`) |
| `hair_shadows` | `--hair-shadows` | `auto` `off` `map` `deep` | how the hair casts the sun's shadow (`DEEP_SHADOWS.md`) |
| `hair_rt` | `--hair-rt` | `on` `off` | hair in ray-traced local-light shadows and reflections; needs `--rt` on (`RAY_TRACING.md`) |
| `hair_wind` | `--hair-wind` | `on` `off` | the level's wind moves the hair |
| `hair_wetness` | `--hair-wetness` | `on` `off` | wet and underwater response (`UNDERWATER_SIMULATION.md`) |
| `hair_budget_ms` | `--hair-budget` | 0, 0.1..5.0 (default 0.8) | GPU time target of `adaptive` |
| `hair_transparency` | `--hair-transparency` | `auto` `opaque` `blended` | `opaque`: opaque strands (per-strand dither) plus a soft blended edge pass; `blended`: every strand with its real coverage, order-independent (`OIT.md`). `auto`: blended on ultra and cinematic, opaque below |

Developer switches (not in config):

| Switch | Effect |
|---|---|
| `--hair-groom FILE.json` | load a groom file instead of generating Lara's (`ASSET_PIPELINE.md`) |
| `--self-test-hair REPORT.json` (`--hair-strict-budget`) | run the hair self-test (`TEST_RESULTS.md`) |
| `--benchmark-hair REPORT.json` (`--frames N`) | time the original hair against strand hair on the same scene |
| `OU_VK_NO_HAIR=1` | make the Vulkan device report strand hair as unsupported (tests the fallback) |
| `OU_VK_PRESENT_STATS=1`, `OU_HAIR_PROFILE=1` | print per-pass hair GPU times at shutdown (`PERFORMANCE.md` §1) |
| `OU_HAIR_RT_STRANDS=N`, `OU_HAIR_RT_REBUILD=N` | traced strand count per group, BLAS rebuild interval (`RAY_TRACING.md`) |

## Build requirements

Strand hair is part of the normal build. There is no separate option to turn it on.

- The repository's usual toolchain: CMake 3.25+, a C++23 compiler, Ninja, the Vulkan SDK headers and loader
  (`find_package(Vulkan REQUIRED COMPONENTS glslc)`).
- `glslc` (shaderc) compiles the hair shaders. DXC is **not** needed: the TressFX HLSL files in `third_party/tressfx/`
  are reference copies and are not compiled.
- Lara's authored groom parameters (`assets/hair/lara_groom.json`, `assets/hair/lara_braid.json`) are embedded in the
  binary at build time.

Development build with the hair tests:

```
cmake -S . -B build-hair -G Ninja -DCMAKE_BUILD_TYPE=Debug -DOU_BUILD_TESTS=ON
ninja -C build-hair ou-game ou_hair_tests ou_hair_gpu_parity ou-hair-groom
```

## Shader compilation

- Sources: `src/render/vk/shaders/hair_*.comp`, `hair_*.vert` and `hair_*.frag`. The include files are
  `hair_common.glsl` (simulation data layout and math, also compiled as C++ by `hair::RefSolver`), `hair_shading.glsl`
  (the fibre BSDF, also compiled as C++ by `tests/test_hair_shading.cpp`) and `hair_strands.glsl`. The hair fragment
  shaders also include `src/render/sun.glsl`.
- CMake globs these files and runs `glslc --target-env=vulkan1.3 -O -mfmt=num` on each one. The output is an `.inc`
  file of SPIR-V words that `VkHair.cpp`, `VkHairDeep.cpp` and `VkHairRt.cpp` embed (`OU_VK_HAIR_SPV`,
  `CMakeLists.txt`). Nothing is compiled at run time.
- If you add a shader named `hair_*`, the glob picks it up. Re-run CMake after adding a file.

## Hardware requirements

- **Vulkan 1.3**, core features only. Every hair stage is compute work plus vertex pulling from storage buffers
  (`vkhair::probe`). Without such a device, or on OpenGL, the game keeps the original hair.
- **Hair ray tracing** additionally needs the scene ray tracing (`VK_KHR_acceleration_structure` +
  `VK_KHR_ray_query`, `--rt shadows|full|auto`). The hair is added to the scene's acceleration structure as a
  procedural AABB BLAS. Without RT the hair still has its deep opacity sun shadow.
- **GPU memory** held by hair at 1280×720 [O, `TEST_RESULTS.md`]: low 9.6 MB, medium 22.7 MB, high 47.3 MB, ultra
  88.4 MB, cinematic 118.4 MB. The deep map adds 3 MiB at high and 12 MiB at cinematic.
- **Tested hardware**: one machine only, an AMD RX 7900 XTX with RADV (Mesa 26.3.2) and a Ryzen 9 9950X3D. Other
  vendors and drivers are untested [U].
- **Cost** (4K, Release, RX 7900 XTX; full tables in `PERFORMANCE.md`): gameplay camera (yacht deck), high 0.55 ms with
  RT off and 0.57 ms with RT full; face close-up, high 1.62 / 1.56 ms. The close-up is over the spec's 4K target from
  medium up (`KNOWN_ISSUES.md`).

## Where each part is documented

| Topic | Document |
|---|---|
| What TressFX 4.1 and 5.0 contain; the public sources | `UPSTREAM_RESEARCH.md` |
| Feature-by-feature comparison with TressFX 4.1 / 5.0, and our status per feature | `TRESSFX_5_FEATURE_PARITY.md` |
| Licences and the clean-room rule for Unreal code | `LICENSING.md` |
| Where every hair file came from (reused, ported, our own) | `SOURCE_PROVENANCE.md` |
| Shader compilers, Vulkan adaptation of the HLSL | `LINUX_VULKAN_COMPATIBILITY.md` |
| How hair plugs into the engine (contract, passes, settings, naming) | `ENGINE_ARCHITECTURE.md` |
| Groom asset, formats, `ou-hair-groom`, Blender add-on | `ASSET_PIPELINE.md` |
| Lara's original hair and the generated groom | `LARA_GROOM.md` |
| Braid hairstyle option | `BRAID.md` |
| Compute simulation and the CPU reference solver | `GPU_SIMULATION.md` |
| Roots following the skeleton | `SKELETAL_BINDING.md` |
| Capsule and SDF body collision | `SDF_COLLISIONS.md` |
| Fibre shading and colour calibration | `MARSCHNER_SHADING.md` |
| Hair sun shadow (deep opacity map) | `DEEP_SHADOWS.md` |
| Hair in ray tracing | `RAY_TRACING.md` |
| Wet hair and hair under water | `UNDERWATER_SIMULATION.md` |
| Strand count by screen size, adaptive budget | `CONTINUOUS_LOD.md` |
| GPU cost per pass, before and after | `PERFORMANCE.md` |
| Self-test, benchmark and recorded results | `TEST_RESULTS.md` |
| What is open or wrong today | `KNOWN_ISSUES.md` |
| Hair on characters other than Lara | `MULTI_CHARACTER_ROADMAP.md` |
| Renderer-side summary in the engine docs | `docs/RENDERING.md` "Strand hair" |

## Technical decisions (short)

- **Render side only.** Hair reads Lara's pose, wetness, water and wind. Nothing reads the hair back, so saves,
  replays, `stateHash` and Jolt are unaffected (`ENGINE_ARCHITECTURE.md` §2.1).
- **`hair = original` changes nothing.** The renderer receives no hair frame and records no hair work.
  `--hair original` renders byte-identically to the build before strand hair [O: `cmp` on `l3_main_bedroom` captures,
  commits 4b61dddb, 8e6a90ed, 91a7fd7a].
- **Hand ports to GLSL, not compiled HLSL**: hair works on every Vulkan build without the optional DXC
  (`ENGINE_ARCHITECTURE.md` §2.1).
- **A CPU mirror of every GPU phase** (`hair::RefSolver`) lets the tests compare the GPU result with a reference
  (`GPU_SIMULATION.md`, `TEST_RESULTS.md`).
- **Opaque core plus a weighted blended fringe** instead of TressFX's ShortCut / PPLL lists (`hair_transparency
  blended`, `OIT.md`): bounded memory, nothing to overflow, the front layers weighted by their distance behind the
  pixel's nearest strand. Opaque strands with a stable per-strand dither and a soft edge pass remain the default up to
  high (`MARSCHNER_SHADING.md` §5).
- **The groom is generated, not authored.** It is rebuilt from the user's game data for each outfit
  (`LARA_GROOM.md`).
