# Building and running

## Dependencies (Arch / CachyOS package names)

- Required: `cmake ninja gcc` (or clang; C++23: GCC 14 or newer, built with GCC 14 and 16 and Clang 23), `zlib` (or `zlib-ng-compat`), `sdl3`, `libepoxy`, `glm`, `gtest`
  (with tests), `vulkan-headers vulkan-icd-loader shaderc` (glslc; the Vulkan backend is always built),
  `openssl nlohmann-json` (importer), `libsodium curl` (updater, `ou-sign`), `ffmpeg`
  (libavformat/libavcodec/libswscale/libswresample: `ou-movie`, `ou_video`).
- Optional: `qt6-base` 6.5 or newer (`ou-launcher`; skipped with a CMake notice if Qt 6 is missing),
  `python` and DXC for AMD FSR (below).
- One line, as used by CI (`.github/workflows/ci.yml`):

  ```sh
  sudo pacman -S --needed base-devel cmake ninja sdl3 glm libepoxy zlib openssl nlohmann-json gtest \
    libsodium curl qt6-base vulkan-headers vulkan-icd-loader shaderc ffmpeg
  ```

Launcher and updater: `docs/LAUNCHER.md`, `docs/UPDATES.md`.

Runtime: a GPU/driver with OpenGL 4.5+ core (4.6 requested; developed on Mesa radeonsi) or Vulkan 1.3
(see "Vulkan backend" below). `--renderer auto` (the default) uses Vulkan and falls back to OpenGL.

Vendored: the AMD FidelityFX SDK subset in `third_party/fidelityfx-sdk` (FSR upscaling and frame
generation, Vulkan) and the FSR 4 provider in `third_party/fsr4up-vk`. OpenGL entry points come from libepoxy; the overlay font is SDL3's built-in 8x8 debug
font (`SDL_RenderDebugText`) rasterised once into a texture atlas.

### AMD FSR (optional)

`-DOU_FSR=ON` (default) builds FSR when DirectX Shader Compiler is available: a system `dxc`, or else on
x86_64 Linux CMake downloads the pinned official DXC v1.9.2609 release (SHA-256 checked). FSR shaders are
then compiled from HLSL with `tools/ffx_shaders.py`, which needs Python 3. Without DXC, CMake prints
"FSR disabled" and the build continues without FSR. `-DOU_FSR=OFF` skips it (and the download).

`-DOU_FSR4=ON` (default, needs FSR) adds FSR 4.1 INT8. CMake downloads AMD's 36 MB Vulkan upscaler DLL from the
FidelityFX SDK v2.4.0 (SHA-256 checked) and `third_party/fsr4up-vk/tools/setup.py` takes its shaders and weights; the
DLL is not run or shipped. `-DOU_FSR4=OFF` skips it; offline, point `-DFETCHCONTENT_SOURCE_DIR_OU_FSR4_DLL` at the
folder that holds the DLL.

## Build

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DOU_SANITIZE=ON   # ASan+UBSan
cmake --build build
ctest --test-dir build --output-on-failure
```

Release: `-DCMAKE_BUILD_TYPE=Release -DOU_SANITIZE=OFF`; `-DOU_BUILD_TESTS=OFF` skips the tests. Debug builds
request a GL debug context and print `KHR_debug` messages (non-notification severities) to stderr.

Link-time optimisation: `-DOU_LTO=ON` (default) turns on CMake IPO for Release and RelWithDebInfo builds only,
our code, Jolt and the FidelityFX subset alike (GCC `-flto=auto`, Clang ThinLTO), when `CheckIPOSupported`
accepts the toolchain; Debug and `OU_SANITIZE` builds never get it. `-DOU_LTO=OFF` for faster Release links.
Measured on 2026-11-06 (GCC 16, Release, `--frames` report, 3 runs each, invisible KWin, Vulkan 640x360, no vsync):
`merc_squad` replay frame 4.88 → 4.56 ms, tick median 0.659 → 0.635 ms; `bike_ride` frame 3.41 → 3.42 ms, tick
median 0.172 → 0.160 ms (noise ±0.3 ms); same `sim` hashes; `ou-game` 12.5 → 10.8 MB.

The programs are written to `build/`: `ou-game` (the game), `ou-launcher`, `ou-viewer`, and the tools
`ou-movie`, `ou-audio`, `ou-import`, `ou-asset`, `ou-text`, `ou-sign`, `ou-imgdiff`. `cmake --install build`
installs all of them except `ou-imgdiff`, plus the desktop file and icon.

`viewer_placeholder_screenshot` opens a real window for 5 frames and writes
`build/viewer_placeholder.ppm`; it is reported as *skipped* (exit 77) when SDL finds no
video device (e.g. `env -u WAYLAND_DISPLAY -u DISPLAY`).

Tests that need the original game read `OU_GAME_DIR` and skip when it is unset.

After every change, `ctest --test-dir build -L protected` runs one quick check per protected system of
[docs/audit/PROTECTED_SYSTEMS.md](audit/PROTECTED_SYSTEMS.md) (gtest filters as `protected_<system>`, the SDL /
render-rate / input-replay / self-test / movie / launcher smokes, `vulkan_lavapipe`) plus the AO and golden-image
render checks of [RENDERING.md](RENDERING.md) "Testing": 41 tests, 2-3 minutes (116-164 s measured with
`OU_GAME_DIR` set on an RX 7900 XTX; game and GPU tests skip without the game data or a display).

## ou-game

`build/ou-game --game-dir "/path/to/Tomb Raider Underworld"` opens the main menu. Options, controls and
input scripts: [GAMEPLAY.md](GAMEPLAY.md) "Running" and "Controls".

## ou-viewer

```sh
build/ou-viewer                                   # placeholder scene (labelled PLACEHOLDER)
build/ou-viewer --game-dir "/path/to/Tomb Raider Underworld" --drm 'pc-w\lara.drm'
build/ou-viewer --game-dir "/path/to/Tomb Raider Underworld" --level --drm 'pc-w\l4_pool.drm'
build/ou-viewer --width 3440 --height 1440 --fov 60
build/ou-viewer --frames 5 --screenshot out.ppm   # render N frames, save PPM, exit
```

`ou-viewer --help` lists every option, including the graphics flags shared with `ou-game` (`--preset`,
`--msaa`, `--rt`, `--water`, `--brightness`, …; [LAUNCHER.md](LAUNCHER.md)).

| Option | Meaning |
|---|---|
| `--game-dir DIR` | install containing `bigfile.000` (read-only access) |
| `--drm PATH` | bigfile path, e.g. `pc-w\lara.drm` (quote the backslash in the shell) |
| `--width W --height H` | initial window size in logical pixels (HiDPI scaling applies) |
| `--fov DEG` | vertical FOV; horizontal FOV follows the aspect ratio (Hor+, ultrawide-safe). Default: the config's, else the preset's (ou-game: Original 45°, Enhanced 60°) |
| `--frames N` | exit after N frames |
| `--screenshot FILE` | after the last frame, save the back buffer as binary PPM (implies `--frames 1`) |
| `--no-vsync` | start with vsync off |
| `--cam X,Y,Z,YAW,PITCH` | initial camera position (game units) and yaw/pitch in degrees |
| `--renderer auto\|opengl\|vulkan` | render backend (default `auto`: Vulkan, else OpenGL); unavailable backend → exit 77 |
| `--level` | load `--drm` as a whole level (unit, stream groups, objects) instead of a single object file |
| `--show-collision` | draw collision faces and markup as debug lines |
| `--no-overlay` | start with the diagnostics overlay hidden (used for GL/Vulkan image diffs) |
| `--fullscreen` | start fullscreen |
| `--anim ID\|#INDEX\|NAME` | play a clip of `--drm` on its skinned meshes (anim id, anim-list index or name), looping on the 60 Hz tick, in place (`docs/formats/ANIMATION.md`) |
| `--anim-time SECONDS` | start time of `--anim` (deterministic screenshots with `--frames 1`) |
| `--anim-list` | print the object's animation list (index, id, keys, seconds, name) and exit; no window |
| `--config FILE` | launcher config JSON (`docs/LAUNCHER.md`), applied first; other flags override |

Controls: hold the right mouse button for mouse look (relative mouse mode); WASD move, Q/E
down/up, Shift ×4 speed, mouse wheel scales speed; gamepad left stick move, right stick
look, triggers up/down; `V` vsync, `L` lambert/unlit, `C` backface culling, `F1` overlay,
`Esc` quit.

Without `--cam` the camera frames the bounds of all meshes from outside; use `--cam` to
start inside a level.

What is shown:
- no `--drm`, or loading fails → **PLACEHOLDER SCENE** (checker cubes; RGBA8, BGRA8 and a
  synthetic BC1 texture; BC3 is exercised by `lara.drm`, BC2 by no tested file yet). The
  overlay names the failure.
- textures decode but no meshes → **REAL TEXTURES on PLACEHOLDER quads**.
- otherwise the decoded meshes with their textures.

Convert a screenshot: `ffmpeg -i out.ppm out.png`.

## Renderer notes (first viewer, 0.1.0)

These notes and the verification below record the first OpenGL viewer. The current renderers, presets,
ray tracing and FSR are described in [RENDERING.md](RENDERING.md).

- Backend interface `src/render/Renderer.hpp`; OpenGL 4.6 (DSA) in `src/render/gl/`, Vulkan 1.3 in
  `src/render/vk/`. App and scene code never include GL or Vulkan headers.
- World is Z-up (cdc convention, confirmed by the format parsers), units are game units.
- Simulation (camera movement) runs at a fixed 60 Hz (`src/engine/FrameClock.hpp`) and is
  interpolated by `alpha()` for rendering; mouse/stick look is applied per rendered frame.
- **sRGB decision:** textures are uploaded as UNORM (not `*_SRGB`) and the default
  framebuffer is written without `GL_FRAMEBUFFER_SRGB`, i.e. shading happens in gamma
  space, matching how a Direct3D 9 game without explicit sRGB read/write states renders
  [INFERENCE: TRU's D3D9 sampler/render states are not yet verified]. Revisit when the
  original shader pipeline is understood; switching later means `GL_COMPRESSED_SRGB_*` /
  `GL_SRGB8_ALPHA8` internal formats plus `GL_FRAMEBUFFER_SRGB`.
- BC1/BC2/BC3 use `GL_EXT_texture_compression_s3tc` (checked at runtime; missing → warning
  and the texture is skipped). DXT1 is uploaded as RGBA (1-bit alpha, as in D3D9).
- Anisotropic filtering at the driver maximum (core in 4.6, or ARB/EXT extension).
- Texture alpha is ignored (opaque draw); TRU alpha channels are often masks [INFERENCE].

## Verification status (2026-10-18, GOG build, RX 7900 XTX / Mesa 26.2.4)

Observed:
- Placeholder scene renders (checker ground + 25 tinted cubes, RGBA8/BGRA8/BC1 textures),
  overlay legible; `viewer_placeholder_screenshot` passes; exits 77 with no display.
- `--width 2560 --height 720 --fov 50` (32:9) gives hFOV 117.8°, undistorted (Hor+).
- `--drm 'pc-w\lara.drm'`: 7 meshes, 24 textures (18 BC1, 5 BC3, 1 BGRA8); Lara in bind
  pose, fully textured, correct Z-up orientation.
- `--drm 'pc-w\l4_pool.drm'`: 8 meshes, 18 BC1 textures. Default framing shows the whole
  textured level block (walls, pillars, tiled floor, lower colonnade); with
  `--cam -3595,-160,9000,53,-35` the interior shows textured stone pillars, floor tiles and
  walls. The loader skips 3 untextured batches (no texcoords, depth/fog-only material;
  likely occlusion/fog volumes [INFERENCE]) that otherwise enclosed and hid the level.
- Fixed tick: 240 vsync'd frames → 88 ticks over ~1.5 s (~60 Hz); `--no-vsync` raises FPS.
- No ASan/LSan reports and no `KHR_debug` messages in these runs.

Not exercised: interactive window resize (viewport is set from the pixel size every
frame), gamepad input (no pad attached), runtime `V` toggle.

## Vulkan backend

`build/ou-viewer --renderer vulkan [...]` selects the Vulkan 1.3 backend
(`src/render/vk/`, architecture in [RENDERING.md](RENDERING.md)). Build requirements:
`vulkan-headers`, `vulkan-icd-loader` (linked as `libvulkan`; no volk) and `glslc` (package
`shaderc`). The GLSL shaders in `src/render/vk/shaders/` are compiled at build time into
`build/vk_shaders/*.inc` and embedded; editing a shader rebuilds only the backend.

Runtime:
- Needs a Vulkan 1.3 device with a graphics+present queue and `VK_KHR_swapchain`. If the
  loader, an ICD or such a device is missing, `ou-viewer` prints "vulkan renderer unavailable"
  and exits 77 (ctest skip); `VK_DRIVER_FILES=/nonexistent.json` reproduces it.
- Validation: `VK_LAYER_KHRONOS_validation` is enabled automatically in Debug builds when it is
  installed (`OU_VK_VALIDATION=0` disables, `=1` enables in Release). Messages of warning
  severity and above, from the layer and from the loader, go through a `VK_EXT_debug_utils`
  messenger to stderr as `[vk warn]` / `[vk error]`. If the layer is not installed, only loader
  messages appear; install `vulkan-validation-layers` and rerun the tests below once to validate.
  Loader errors about third-party implicit layers (e.g. `liblsfg-vk-layer.so`) come from the
  local layer setup, not from this project; `VK_LOADER_LAYERS_DISABLE='~implicit~'` silences them.
- Pipeline cache: `$XDG_CACHE_HOME/openunderworld/vk_pipeline_cache.bin` (default
  `~/.cache/...`), written at shutdown.
- The overlay line `RT detected: ...` reports `VK_KHR_acceleration_structure`,
  `VK_KHR_ray_query` and `VK_KHR_ray_tracing_pipeline`. Ray tracing uses ray queries
  (`--rt`, [RENDERING.md](RENDERING.md)).

Tests (all skip without a display or a usable Vulkan device):
- `viewer_vulkan_placeholder_screenshot`: 5 frames + PPM, like the GL test.
- `viewer_vulkan_matches_gl`: renders the placeholder with both backends (`--no-overlay`) and
  requires `ou-imgdiff` mean |Δ| ≤ 2/255.
- `VulkanRenderer.ResizeRecreatesSwapchain` (`ou_vk_tests`): draws, resizes the SDL window
  320x240 → 640x200, feeds `SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED` into `resize()` as the viewer
  does, checks the read-back size and content on the new swapchain; also checks re-upload and
  `updateVertices`, and that red `debugLines` appear only when passed.

`ou-imgdiff a.ppm b.ppm [MAX_MEAN]` prints mean absolute channel error, the share of pixels
off by more than 16 and PSNR; exit 1 above `MAX_MEAN` (default 4).

ASan note: Mesa RADV 26.2.4 leaks one 256-byte `pthread_once` allocation per process (a bare
`vkCreateInstance`/`vkDestroyInstance` program reproduces it). The Vulkan tests run with
`LSAN_OPTIONS=fast_unwind_on_malloc=0:suppressions=tests/lsan_vulkan.supp`; use the same for
manual ASan runs. With `SDL_VIDEO_DRIVER=x11` (XWayland) the Vulkan viewer additionally reports
~50 KB of leaks whose stacks all start in `SDL_Init` (none in project code); Wayland, the
default here, is clean.

### Vulkan verification status (2026-10-18, RX 7900 XTX, RADV Mesa 26.2.4, KDE Wayland)

Observed (Debug + ASan/UBSan, Khronos validation layer 1.4.363 active):
- Placeholder scene and `pc-w\lara.drm` render the same as GL. Without the overlay the
  1792x1008 frames differ from GL by mean |Δ| 0.001/255, 0.001 % pixels > 16, PSNR 61 dB
  (lara) and 0.015/255, PSNR 50 dB (`pc-w\l4_pool.drm`, 18 BC1 textures); with the overlay
  the description line differs (0.5/255). BC1, BC3 and BGRA8 (lara) and RGBA8 (placeholder)
  upload with full mip chains.
- `--width/--height` 800x600, 2560x720 (32:9), 333x777 and an XWayland 1000x500 run render
  at the matching HiDPI pixel sizes; the runtime resize test passes.
- Zero validation messages and, with the RADV suppression, zero LSan/UBSan reports in these
  runs; clean shutdown (all child objects destroyed before `vkDestroyDevice`, checked by the
  layer).
- Exit 77 with no display (`env -u WAYLAND_DISPLAY -u DISPLAY`) and with no ICD.
- `--show-collision` on `pc-w\l4_pool.drm` (6043 collision faces, 73 markup polylines as
  debug lines): GL vs Vulkan mean |Δ| 0.009/255, PSNR 49 dB. `--anim '#0' --anim-time 0.5` on
  `pc-w\lara.drm` (CPU skinning via `updateVertices`): mean |Δ| 0.001/255, PSNR 66 dB; both
  screenshots viewed (lines over the level, Lara posed).

Not exercised: interactive mouse-drag resize and minimise, the `V` vsync toggle at runtime
(both go through the same recreate path as the tested resize), non-AMD drivers, BC2 data.

## Sanitizer + validation runs

One run per release (recipe: [RELEASING.md](RELEASING.md) "Sanitizer + validation run"): Debug + ASan/UBSan
(`-DOU_SANITIZE=ON`), Khronos validation with synchronization validation (`OU_VK_VALIDATION=1 VK_LAYER_VALIDATE_SYNC=1`),
LSan with `tests/lsan_vulkan.supp`. Report count = lines matching `[vk error]`, `ERROR: AddressSanitizer`,
`ERROR: LeakSanitizer` or `runtime error` in ctest's `LastTest.log` / the run logs. Reports become BUGS.md entries.

Useful layer settings (environment, layer 1.4.363): `VK_LAYER_VALIDATE_SYNC=1` (sync validation),
`VK_LAYER_PRINTF_ENABLE=1 VK_LAYER_PRINTF_TO_STDOUT=1` (shader `debugPrintfEXT`), `VK_LAYER_GPUAV_ENABLE=1` (GPU-AV;
crashes llvmpipe's JIT with ray queries, so RADV only). The older `VK_KHRONOS_VALIDATION_*` names are ignored.
Lavapipe with ray queries (CPU, cannot hang the GPU): the flatpak GL runtime's
`/var/lib/flatpak/runtime/org.freedesktop.Platform.GL.default/x86_64/25.08/<hash>/files/lib/libvulkan_lvp.so`
(Mesa 26.2.7) through an ICD json naming that path, `LD_LIBRARY_PATH` = that `lib/`, `VK_DRIVER_FILES` = the json,
`SDL_VIDEO_DRIVER=offscreen`; `-DOU_LAVAPIPE_ICD=<json>` plus that `LD_LIBRARY_PATH` runs ctest `vulkan_lavapipe`.

| Date | Commit | Driver | Run | Result |
|---|---|---|---|---|
| 2026-11-20 | 9d2935c (0.58.0) | lavapipe 26.2.7 | Release `ou-game`, `game_vulkan_rt_smoke` spots (l1_kraken_room, l4_ballcourt), 20 frames, core + sync | 12 / 11 errors → OU-VK-006 |
| 2026-11-20 | agent/VkHang10 (1d3b4fe) | lavapipe 26.2.7 | same | 0 / 0 |
| 2026-11-20 | agent/VkHang10 (1d3b4fe) | lavapipe 26.2.7 | ASan/UBSan `ou-game`, both spots, 10 frames, core + sync | 0 / 0 reports |
| 2026-11-20 | agent/VkHang10 (1d3b4fe) | lavapipe 26.2.7 | Release ctest `vulkan_lavapipe` (validation, FSR frame) | passed |
| 2026-11-20 | agent/VkHang10 (5e41a6c) | RADV 26.2.6, RX 7900 XTX | ASan/UBSan ctest `-L protected` (41) | 0 ASan/UBSan/LSan; 2 sync errors (prepass normal transition, `viewer_vulkan_matches_gl_agx`) → OU-VK-006 (5bcf3bc); 4 timeouts at the 300 s limit (`render_ao_vulkan`, `render_ao_rt_vulkan`, `render_golden_cliff_water_{original,enhanced}_vk`: Debug + ASan too slow; all pass in Release), `render_ao_parity` not run (depends on them), `vulkan_lavapipe` skipped (no system lavapipe) |
| 2026-11-20 | agent/VkHang10 (5e41a6c) | RADV 26.2.6, RX 7900 XTX | ASan/UBSan ctest `VulkanRenderer\|viewer_vulkan\|game_render_rate_smoke` (13) | 13 passed; 0 ASan/UBSan/LSan; the same 2 sync errors |
| 2026-11-20 | agent/VkHang10 (5bcf3bc) | RADV 26.2.6, RX 7900 XTX | same 13 | 13 passed; **0 reports** |
| 2026-12-12 | agent/RtGi (0.74.0 tree) | RADV 26.3.2, RX 7900 XTX | ASan/UBSan ctest `VulkanRenderer` (8), core + sync; ASan/UBSan `ou-game` l3_main_bedroom, `rt full`, RT AO + GI, 20 frames, core + sync | 8 passed, 0 reports; game: 0 vk errors, 0 ASan / LSan, 469 UBSan misaligned-access reports, all inside `third_party/fidelityfx-sdk` (`FfxInterface`) |
| 2026-12-14 | 0.77.0 candidate, `src` tree `7dec4989b1c5`, CMakeLists `a40b9de1f398` | RADV 26.3.2 RX 7900 XTX and lavapipe 26.2.6 | ASan/UBSan, core + sync, `protected` (41), then `VulkanRenderer\|viewer_vulkan\|game_render_rate_smoke` (13, overlaps the first set) | 41/41 and 13/13 passed, no skips, zero reports. Includes the FSR 3 and driver unload checks in OU-VK-007 and OU-VK-008. |
| 2026-12-14 | 0.77.0 candidate, same source | RADV 26.3.2 RX 7900 XTX | ASan/UBSan, core + sync, enhanced preset, original shaders, RT shadows, 640 × 360, 10 frames each at the `game_vulkan_rt_smoke` spawns | Both passed with active ray queries and zero reports. Ballcourt had 9,848 BLAS, Kraken chamber 189. The test group peaked at 4,002 MiB. |
| 2026-12-14 | 0.77.0 candidate | lavapipe 26.2.6 | Separate software RT smoke with sanitizers | Incomplete. The ballcourt exceeded its private memory budget. A reduced-resolution diagnostic with on-demand pipelines still crossed the 5,300 MiB non-cache stop threshold. The pipeline experiment was discarded. The ordinary `vulkan_lavapipe` test passed. |
| 2026-12-14 | 0.78.0 first AppImage candidate, `src` tree `659365ddc684`, CMakeLists `0ec7901104eb` | RADV 26.3.2 RX 7900 XTX and lavapipe 26.2.6 | ASan/UBSan, core + sync, `protected` then the overlapping `VulkanRenderer\|viewer_vulkan\|game_render_rate_smoke` selection | 41/41 and 13/13 passed, no skips, no sanitizer or Vulkan errors. Peak 5,461 MiB. Separate software RT with sanitizers left untested due to the memory limit above. |
| 2026-12-14 | 0.78.0 first AppImage candidate, same source | RADV 26.3.2 RX 7900 XTX | ASan/UBSan, core + sync, enhanced preset, original shaders, RT shadows, 640 × 360, 10 frames per spot | Active ray queries at both spawns. Ballcourt 9,848 BLAS, Kraken chamber 189. No sanitizer or Vulkan errors. Each log contains the same ten unused shader output warnings as 0.77.0. Peak 3,845 MiB. |
| 2026-12-14 | 0.78.0 revised candidate, `src` tree `a4ae7b18b2c6`, tests `98370182138c`, CMakeLists `0ec7901104eb` | RADV 26.3.2 RX 7900 XTX and lavapipe 26.2.6 | ASan/UBSan, core + sync, `protected` (41) and `VulkanRenderer\|viewer_vulkan\|game_render_rate_smoke` (13, three overlap) | 41/41 and 13/13 passed, no skips or errors. Serial runs took 1,682 and 167 seconds. The group peaked at 5,501 MiB with 17,953 MiB available at the lowest sample. Ordinary lavapipe passed. Separate software RT with sanitizers remains untested under this memory limit. |
| 2026-12-14 | 0.78.0 revised candidate, same source | RADV 26.3.2 RX 7900 XTX | ASan/UBSan, core + sync, enhanced preset, original shaders, RT shadows, 640 × 360, 10 frames per spot | Ballcourt and Kraken chamber passed with active ray queries, 9,848 and 189 BLAS respectively. No Vulkan or sanitizer errors. Both emitted the same ten shader output warnings as 0.77.0 (sorted warning SHA-256 prefix `1fe49ac0fda44042`). The cgroup peaked at 3,804 MiB. |
| 2026-12-14 | 0.78.1 candidate, `src` tree `371ca070c6f3`, tests `923654ccc625`, CMakeLists `63fff6bb2e80` | RADV 26.3.2 RX 7900 XTX and lavapipe 26.2.6 | ASan/UBSan, core + sync, `protected` (41) and `VulkanRenderer\|viewer_vulkan\|game_render_rate_smoke` (13, three overlap) | 41/41 and 13/13 passed in 1,675.50 s and 166.21 s. No skips, sanitizer findings or Vulkan errors. Both warning lists matched 0.78.0. Tick 360 at 30 and 240 Hz had simulation hash `0af1e7b8cc70079f`. The protected group peaked at 5,506 MiB. Ordinary lavapipe passed. The separate software RT test remains unverified under the memory limit. |
| 2026-12-14 | 0.78.1 candidate, same source | RADV 26.3.2 RX 7900 XTX | ASan/UBSan, core + sync, enhanced preset, original shaders, RT shadows, 640 × 360, 10 frames per spot | Ballcourt and Kraken chamber passed with active ray queries, 9,849 and 185 BLAS respectively. No Vulkan or sanitizer errors. Both logs had the same ten shader output warnings as 0.78.0 (SHA-256 prefix `1fe49ac0fda44042`). The group peaked at 3,730 MiB. |
| 2026-12-14 | 0.79.0 candidate, `src` tree `41ca42a051ba`, tests `01faa60fd70b`, CMakeLists `e29dedab5821` | No driver run | ASan/UBSan build interrupted | The host froze before the validation runs. The final build batch stopped at 42/50. No sanitizer, Vulkan validation or RT result for this version. See [the focused release tests](puzzles/TEST_RESULTS.md). |
