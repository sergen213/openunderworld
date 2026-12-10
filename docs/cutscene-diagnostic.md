# Cutscene fidelity: diagnostic report

Started 2026-12-10 (CineFid23, on 0.71.0 + branch `int/batch23`). This file is the running diagnosis; the per-cutscene state lives in
[cutscene-matrix.md](cutscene-matrix.md), the format and playback details in [formats/CINEMATICS.md](formats/CINEMATICS.md).
Labels: **[O]** observed (capture, value, test, disassembly), **[I]** inferred, **[U]** unknown.

## How we compare

- Ours: `ou-game --cine NAME --render-hz 30 --cine-frames F,F,... --screenshot out.ppm` (exact stream frames), `--cine-dump out.json`
  (per frame: camera, actor roots, events, subtitles, the world's clocks and water), `--cine-inspect` (skeletons, lights, camera path).
  Runs only inside a private invisible KWin (`../openunderworld-work/CineFid23-scratch/cap.sh`, `inkwin.sh`) through `heavy.sh`.
- Original: tru.exe 1.1.0.0 under Wine (tools/wine-ref; detours read the cutscene handler's camera and bones, CineValidate22). Frames are
  aligned on the stream frame number (the handler's current frame), not on wall time: tru.exe's startup and stream start differ from ours.
- Numbers: `tools/cine-compare.py pair` (SSIM on luma, mean absolute difference, worst grid cells, side-by-side / overlay / diff / SSIM
  images) and `motion` (how much a region changed between two frames of one run).
- Whole-set sweep: every stream, 6 shots + frame dump, Original preset, Vulkan (`CineFid23-scratch/sweep.sh`, results in
  `CineFid23-scratch/sweep-fixed/`).

## Already known (recalled, then checked)

- [O, CineValidate22] Camera matrix, FOV value and bones 0-2 of every actor match tru.exe to 1e-6 in 001_pro_corridor and 030_med_yacht.
  Not yet compared: the projection built from that FOV (axis, aspect), bones past 2, lights, materials.
- [O, CineLoop22] tru.exe keeps its whole game loop running under a stream (scripts, physics, water and wetness clocks); ours ticks the
  world under the stream since 0.71.0.
- [O, CineMirror22] Mirrors and the yacht laptop are MonitorDrawables; ours renders them since 0.71.0 (no Wine frame of them yet).

## Defects, ranked by reach

| # | class | reach | status |
|---|---|---|---|
| 1 | Static water | every cutscene with water (all 53 streams drew frozen frames) | **fixed** (b6f2377c), test `game_cine_water_clock` |
| 2 | Missing environment | several (260_ship_intro opening shot, others to be listed) | investigating (CineEnvironment23) |
| 3 | Character glitches | to be listed | investigating (CineCharacters23) |
| 4 | Camera projection / framing | all, if wrong | checking against Wine (CineWineRef23) |
| 5 | Cutscene frames drop play's graphics settings (FSR, atmosphere was off) | all | **fixed** (atmosphere with #1; upscaler next commit), test `game_cine_frame_settings` |

### 1. Static water — fixed

- [O code] Up to 0.71.0, `playCinematic` (src/app/game/Cinematic.cpp) built every frame's `FrameOptions` as a copy of `CineView::frame`,
  which `cineView()` in src/app/game/main.cpp fills once with graphics settings. So in every cutscene frame: `time` = 0 and `oceanTime` = -1
  (falls back to `time`, 0): the shaders' TimeVector and the sea's wave clock never moved; `waterVolumes` was empty: no wave registers, no
  water box for the look / caustics / Enhanced water; `water` = Original whatever the preset.
- [O run] `--cine-dump` of 080_tha_yacht before the fix: 0 water volumes, both clocks 0 on all 1219 frames. After: 4 volumes on every frame,
  sea clock 0 -> 40.6 s.
- [O run] 080_tha_yacht frame 220 in the Enhanced preset drew the Original water before and draws Enhanced water now
  (`CineFid23-scratch/w080_220.png`).
- [I] "Water animates in some cutscenes": effect particles (waterfalls, splashes, the actors' emitters) tick on the frame clock and kept moving;
  water surfaces did not move anywhere.
- [O static] tru.exe does not stop the water under a stream (0x5DFBE0 GAMELOOP_Process gates only on game pause; CINEMATICS.md "Game loop
  during a stream").
- Fix: play's per-frame world fill is one function, `fillWorldRenderState`, used by play and by `CineView::worldFrame` for every cutscene
  frame; the frame clock carries on from play's by the world ticks run under the stream. Play frames are unchanged ([O] l2_cliffclimb deck,
  Enhanced, 90 frames, 0.71.0 vs now: mean difference 0.000).
- Regression test: `game_cine_water_clock` (fails on the old code: "frame record 0: no water volume").
- Not shown visually yet: a frame pair where the cutscene camera is exactly still and water is in view. Only 080 (1105-1218, no water in
  view) and 210_mex_belt (no water in view) have still shots longer than 20 frames; the clock evidence is the dump. Original-vs-ours water
  look: pending Wine frames.

### 2. Missing environment — open

- [O sweep, Nov sheets and now] 260_ship_intro's first shot draws a black lower half where the sea and ship should be. Others: to be listed
  from the sweep.
- Hypotheses: the stream's unit is loaded with its portal neighbours only (`--cine`), but in play the cutscene starts in whatever is loaded;
  portal clips are computed from the cutscene camera's unit (`unitClips`), which may drop units the original draws; dormant / hidden intros;
  terrain groups. Diagnostics will say which stage dropped each object.

### 3. Character glitches — open

- [O data] Streams animate fewer bones than the models have (Lara 113 of 153, co_alister 93 of 126, winston 94 of 139, co_amanda 106 of 156);
  ours poses the rest on their parents at the bind offset (`cine::Player::bones`). To check against 0x454BD0 and a Wine capture of all bones.
- To check: outfit skeletons vs lara.drm's bone order, palette limits, stale skin buffers, root motion, a frame of pose lag.

### 4. Camera — projection matches; near plane fixed

- [O, CineValidate22] The stream's FOV value matches.
- [O Wine, CineWineRef23: tru.exe's projection logged per frame, 001_pro_corridor and 080_tha_yacht at 1280x720] Channel 9 is the horizontal
  FOV, made vertical as 2 atan(tan(ch9 / 2) / aspect), aspect 17778 / 10000: ours uses the same formula (vertical FOV within 6e-6 rad);
  images line up at scale 1.000. Near plane: tru.exe 16 in every scene, ours 2 in cutscenes -> now 16 (`kCinematicNearPlane`, test
  `game_cine_frame_settings`; near 2 vs 16 on 12 frames of 001 / 080: SSIM >= 0.990, worst 080 f450). Far plane: 080 189 633 in both [O]; 001's far plane moves
  on frames 39-70 in tru.exe [U cause]. Play's near plane (5 in ours, 16 in tru.exe) is outside this cutscene work.

### 5. Graphics settings not passed to cutscenes

- [O code] `cineView()` copies msaa, shadows, pssm, fxaa, hdr, RT, AO, shaders, brightness and tonemap, but not the upscaler (FSR), its quality
  and sharpening, or anti-lag; frame generation is off by design in cutscenes (their present loop has no generated frames). Atmosphere and light
  shafts now come with #1. Decision: cutscenes take play's upscaler, quality and sharpening (not anti-lag; no frame generation). The Vulkan
  renderer already resets FSR's history on a camera jump of more than 500 units, which covers cuts. [O run] 080_tha_yacht, Enhanced, FSR,
  Vulkan 1080p: frames 220 / 700 drawn with Enhanced water (`CineFid23-scratch/fsr700.png`); frames right after a cut not inspected yet.

## Decisions taken without asking

- The cutscene uses the player's water quality (Original or Enhanced preset), as play does; the Original preset still gives Original water.
- The inspector's hold and the pause give no world ticks, so the water holds with the stream (tru.exe's pause, game mode 6, freezes the world).

## Original reference frames (Wine)

- `tools/wine-ref/sessions/cine_frames.sh STREAM F,F,...` (CineWineRef23) plays any stream in tru.exe under Wine (level jump, then
  0x4ADB50 Cinematic_Play inside the main loop, one stream frame per update via flag 0xE7F0A4 bit 2) and logs camera + projection per frame.
- [O] The first screenshot grabber (X window grab) sometimes returned an older frame: 080 PNGs at 100 / 557 / 1000 do not match the logged
  camera (which matches ours to 1e-7). Those PNGs are void; captures are being redone through the compositor. Until then only the logged
  numbers (camera, projection) count as evidence.
