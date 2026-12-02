# Build / test / tooling audit (editor hook-in)

## (a) How it works now
- CMake 3.25, C++23, project VERSION 0.62.2 (CMakeLists.txt:1-2). Options: OU_BUILD_TESTS ON, OU_SANITIZE OFF, OU_LTO ON (IPO only Release/RelWithDebInfo, not with sanitizer) (:9-23). -Wall -Wextra -Wpedantic.
- Deps: ZLIB, SDL3 (CONFIG), glm, epoxy (pkg-config), shaderc, Vulkan+glslc, OpenSSL, nlohmann_json, libsodium, CURL, libav*, Qt6 Widgets/Concurrent (optional), GTest. Jolt 5.6.0 via FetchContent (:375-392), FidelityFX via add_subdirectory(third_party/fidelityfx-sdk) setting OU_HAS_FSR (:284). CORTAO vendored in third_party/cortao.
- Shaders: shared GLSL embedded as raw-string .inc at configure time into build/gen (:58-77); Vulkan SPIR-V compiled by glslc at build time into build/vk_shaders/*.inc (:122-282). New editor shaders would follow the same add_custom_command pattern.
- Libraries (all STATIC): ou_cdc, ou_placeholder, ou_render_common, ou_render_gl, ou_render_vk, ou_anim, ou_fx, ou_formats, ou_collision, ou_physics, ou_audio, ou_importer, ou_config, ou_input, ou_update, ou_locale, ou_video, ou_script, ou_cine, ou_game, ou_save, ou_ui.
- Executables: ou-game (src/app/game/main.cpp, Autopilot.cpp, SelfTest.cpp, Cinematic.cpp, Sound.cpp) links ou_game ou_save ou_ui ou_render_gl ou_render_vk ou_config ou_video ou_audio ou_fx (:539-540). Others: ou-viewer, ou-asset, ou-audio, ou-chapter-data, ou-import, ou-sign, ou-launcher (Qt), ou-movie, ou-text, ou-imgdiff, ou-golden (test).
- Install (:808-815): ou-viewer ou-game ou-asset ou-import ou-sign ou-launcher ou-audio ou-movie ou-text + desktop/svg. packaging/appimage/ builds the AppImage (contents not read); packaging/PKGBUILD exists.

## Tests (ctest)
- gtest binaries + gtest_discover_tests: ou_tests, ou_viewer_tests, ou_vk_tests, ou_anti_lag_tests, ou_shader_tests (TIMEOUT 1200), ou_anim_tests, ou_fx_tests, ou_formats_tests, ou_collision_tests, ou_physics_tests, ou_audio_tests, ou_importer_tests, ou_update_tests, launcher_gui_tests, ou_locale_tests, ou_script_tests, ou_cine_tests, ou_game_tests (also compiles SelfTest.cpp/Autopilot.cpp), ou_chart_tests, ou_ai_tests, ou_save_tests, ou_progress_tests (TIMEOUT 2400), ou_gates_tests, ou_hud_tests, ou_vehicle_tests.
- Window/GPU tests (exit 77 = skip without display): viewer_placeholder_screenshot, viewer_vulkan_*, vulkan_lavapipe (Mesa lvp ICD + validation).
- Game-data tests (need OU_GAME_DIR + DISPLAY/WAYLAND_DISPLAY, run ou-game --renderer opengl --draw-last 160x120): game_render_rate_smoke, game_input_replay_smoke, game_replay_<name> via ou_receptacle_replay() (:604-617), game_selftest_<name> per tests/selftests/*.json via ou_self_test() (:622-632), game_selftest_engine (:641-650), game_vulkan_rt_smoke (TIMEOUT 900), movie_intro_screenshot, render_ao_*/render_golden_* via tests/golden/render_check.sh.
- Labels: `protected` (ou_protected() filters :775-800 + goldens + listed smokes), `engine`.
- ou-game test-relevant CLI flags seen: --game-dir --renderer --level 'pc-w\X.drm' --spawn x,y,z,yaw --camera --input-script --replay-input --self-test --self-test-report --report-objects --draw-last --sync-loads --frames --screenshot --no-audio/--no-movies/--no-cinematics/--no-overlay --preset --rt --ao --water --config.

## XDG isolation issue
- Only ou_self_test and game_selftest_engine set XDG_DATA_HOME (absolute, under build/selftest) (:626, :644); engine also XDG_CONFIG_HOME.
- NOT isolated: game_render_rate_smoke, game_input_replay_smoke, all game_replay_*, game_vulkan_rt_smoke, vulkan_lavapipe, movie_intro_screenshot, render_* (render_check.sh not read). These read/possibly write ~/.local/share/openunderworld (saves, profile.json). Relative XDG values are ignored per spec -> silent fallback to real dirs. Any editor test must use absolute scratch XDG dirs.

## Build dirs
- build/CMakeCache.txt: CMAKE_BUILD_TYPE=Debug, OU_SANITIZE=ON, OU_FSR=ON, Ninja, source /mnt/1st4TB/Projects/openunderworld. Not a Release build.
- build-release/: no CMakeCache.txt (release.sh builds in a clean worktree, artifacts in build-release/vX/dist per memory).
- Worktree builds in /mnt/4TBNVMEXT4/openunderworld-work (build-int12, build-san) not inspected.

## Tools
- tools/release.sh (requires HEAD == origin/main, tags HEAD, Debug+ASan ctest, docker AppImage), selftest-count.py, chart-replay.sh, chart-compare.py, chart-stick-record.py, ffx_shaders.py, progress/, wine-ref/, re/, ghidra/, bench/, ou-* CLIs. Not read in detail.

## (b) Reusable for an editor
- Link set of ou-game (:540) gives World/Player/Stream/scripts/physics/renderers/UI/config; ou_config + ou_input for bindings; ou_ui renders renderer-agnostic quads (possible fallback overlay path).
- Self-test harness (src/app/game/SelfTest.cpp) and --report-objects give scripted state checks usable for editor regression tests.
- glslc .inc embedding pattern for any editor gizmo/grid shaders.
- FetchContent pattern (Jolt) for vendoring ImGui offline-after-first-fetch.

## (c) Missing
- Dear ImGui: system 1.93.0 is master (imgui.h:32), grep for Docking finds only comments; no ImGuiConfigFlags_DockingEnable, viewports single-only (imgui.h:4110 comment). No imgui_impl_sdl3/vulkan/opengl3 headers anywhere under /usr/include or /usr/share; package ships only core libimgui.so. nm -D not run (no shell). -> Vendor docking-branch ImGui + backends/imgui_impl_sdl3, imgui_impl_vulkan, imgui_impl_opengl3 (FetchContent with URL_HASH), compiled into a static ou_imgui lib.
- No editor target, option (e.g. OU_EDITOR), or install rule; renderers expose no documented overlay hook in CMake terms (check VkRenderer/GlRenderer for UI pass).
- No Release build of main currently configured.

## (d) Risks
- Do not add editor sources to ou_game/ou_render_* in a way that changes ou-game behavior; goldens (`protected`) and 70 replays must stay bit-identical.
- IPO/LTO: a vendored ImGui inherits CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE; fine, but keep it out of Jolt's determinism flags.
- ASan Debug release suite: keep editor tests short; RADV leak needs OU_VK_TEST_ENV LSAN suppressions.
- AppImage: don't install the editor unless intended; release.sh builds whatever install() lists.
- Never let editor tests touch real XDG dirs or the game dir (read-only).
- Linking system libimgui.so would add a runtime dep the AppImage may not bundle; vendoring avoids it.
