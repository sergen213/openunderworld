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
| 2 | Missing environment | 275 (under-ice void), 055 (floor), 260/001/170 (rain) | **fixed** 32da4f15 (clips from the camera unit), cafd38d9 (weather); tests `game_cine_camera_unit`, `game_cine_weather`; open [I]: 030 fish, 245/320-340 hidden objects, 230 [U] |
| 3 | Character glitches | 17 streams with NPC cloth (010 060 070 120 150 160 170 245 270 280 300 310 320 330 340 342 343) | **fixed** 86011aec (cloth for every actor with cloth data); bones match tru.exe; tests `CineReal.WineCaptureAllBonesMatchOurs`, `CineReal.ActorCloth*` |
| 4 | Camera projection / framing | all | matches tru.exe; near plane fixed d0ce6f49, test `game_cine_frame_settings` |
| 5 | Cutscene frames drop play's graphics settings (FSR, atmosphere was off) | all | **fixed** (atmosphere with #1; upscaler 405bd7ce), test `game_cine_frame_settings` |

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

### 2. Missing environment — main causes fixed (CineEnvironment23)

- Loading and scene assembly drop nothing in any of the 53 streams (`OU_CINE_SCENE_LOG=1` names the stage per object). Objects left out
  are dormant co_* actors of other cutscenes, which tru.exe never activates either.
- [O static + Wine 260] tru.exe starts portal clips and the unit look from the unit under the camera (0x5D4480 -> cinematic handler
  +0xE0, written at 0x455D71 from probe 0x4540E0; kept when the probe finds nothing). Ours started from the stream's unit: 275_hel_explosion
  f671-871 (under the ice) drew one flat colour, 055 f786 lost its floor. Fixed 32da4f15 (clips only), test `game_cine_camera_unit`
  (one colour covered 18560 of 19200 pixels before, 12 after).
- [O static + Wine 260] tru.exe runs weather under streams (0x5DFBE0 -> 0x547220 -> 0x546FC0). Ours never ticked or drew it: no rain in
  260 (script 50 %), 001 and 170 (20 %). Fixed cafd38d9, test `game_cine_weather`. 260's "black void" was mostly this; its near sea is dark
  in tru.exe too.
- [O static] Effect proxies "with no model" (049, 270, 290, 300-340): their birth records are disabled (info & 4); every tru.exe record
  runner skips those, so skipping them matches.
- [O static] Look (fog, draw distance, ambient): 0x5D9F90 calls 0x5C7CA0 every drawn frame, which blends at the player instance (0x5E7920;
  the cutscene camera's 0x79C670 returns none), moved by the stream from Lara's root bone (0x455104). Ours took it once at the start.
  Fixed b96a8efb (`game::unitLook(..., at)`, re-blended per frame); changes within 001, 060, 275, 300, 310 (largest 300 f4100, SSIM 0.979).
  Test `game_cine_player_look`. Not compared with Wine frames yet.
- [O Wine 245] Objects a script hides at the first world tick were still drawn (two yetis in 245). Fixed f9f637ec (`syncHiddenObjects`
  after each frame's ticks), test `game_cine_hidden_objects`. Enhanced rain in cutscenes: 00929b15, test `game_cine_enhanced_weather`.
- Open: 030 fish a script activates mid-cutscene are not in the cutscene scene [I]; snow coat on Lara only in play; 230 dark slab [U].

### 3. Character glitches — cause fixed (CineCharacters23)

- [O Wine, hook 0x4550ED] Every bone tru.exe poses matches ours: 19 513 matrices over 001, 030, 242, 270, rotation <= 1e-6, position
  <= 0.08 units (`CineReal.WineCaptureAllBonesMatchOurs`). Bones past the stream's count, outfit skeletons and root motion match.
- [O Wine 270] Cause: tru.exe builds chain cloth for every character whose object has cloth data (+0x94; 0x5BA810 -> 0x45D0D0, run every
  frame by 0x45C820). Ours simulated only Lara's hair; Amanda's hair stayed rigid (0 vs 41 units median swing). Fixed 86011aec
  (`cine::actorCloth` decodes +0x94 per 0x45CAE0 / 0x459730 / 0x458DB0, collision ends on bones or HInfo markers). Swing median 39.7 vs
  41.1 in the exe (`CineReal.ActorClothSwingsLikeTheExe`). Lara/gameplay byte-identical.
- [O Wine 242] Lara's torn arm in 242_val_traps is in the original: the stream's 98-bone rig does not match her skeleton, posed the same.
- [O Wine 270] Wind under streams is exactly 0 (26 398 cloth updates), so none to apply. The rest gap was a guessed drive and shrunk
  capsules: drive now from the exe solver (0x45FAB0 / 0x4601C0), capsule radius as stored (0x459730); a2e3aa46. Rest offset 9.8 vs 11.3.
- [O Wine 270] Cloth resets on the frame after each camera cut (armed by 0x457100, reset in 0x454BD0, 15-frame settle 0x45CA90); the
  200-unit root-jump reset is not in the exe and is gone. 33d9b7dd, test `CineReal.ActorClothResetsAtTheExesCutFrames` (27 cut frames).
- [O Wine 270, CineCloth23] The exe's own chain cloth solver is ported for cutscene actors (5d7a2d8d, src/cine/ChainCloth.cpp: driver
  0x45D680, substeps 0x45FAB0 / 0x4601C0, collision 0x45ED20 / 0x45F600 / 0x45E7F0, bone writer 0x45AB00). Every chain bone over 6425
  frames within 0.04 of the exe (median; old solver up to 24.8); test `CineReal.ActorClothMatchesTheExePerBone`. Lara keeps her play hair.
  The scheduler (0x45C850) never freezes cutscene actors (flag 0x200000 from 0x4561C0), so none is needed.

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
  Vulkan 1080p: frames 220 / 700 drawn with Enhanced water (`CineFid23-scratch/fsr700.png`); [O run] 001 Enhanced Vulkan 1080p across the cut at 69/70: frame 70 (first of the new shot) shows no trace of the old shot
  with FSR; SSIM FSR vs native 0.91 / 0.97 / 0.98 at 69 / 70 / 71 (`CineFid23-scratch/cut70.png`). The test runs on Vulkan, the only FSR backend.

## Decisions taken without asking

- The cutscene uses the player's water quality (Original or Enhanced preset), as play does; the Original preset still gives Original water.
- The inspector's hold and the pause give no world ticks, so the water holds with the stream (tru.exe's pause, game mode 6, freezes the world).

## Original reference frames (Wine)

- `tools/wine-ref/sessions/cine_frames.sh STREAM F,F,...` (CineWineRef23) plays any stream in tru.exe under Wine (level jump, then
  0x4ADB50 Cinematic_Play inside the main loop, one stream frame per update via flag 0xE7F0A4 bit 2) and logs camera + projection per frame.
- [O] The first screenshot grabber (X window grab) sometimes returned an older frame: 080 PNGs at 100 / 557 / 1000 do not match the logged
  camera (which matches ours to 1e-7). Those PNGs are void; captures are being redone through the compositor. Until then only the logged
  numbers (camera, projection) count as evidence.

## Round 2: differences against Wine frames (CineWineRef23, 30 frames of 030 / 060 / 080 / 160 / 220 / 260)

Framing matches on every frame (camera <= 4.5e-7, scale 1.000), so these are content differences [O pictures; causes open]:

| # | class | frames | lead |
|---|---|---|---|
| 6 | Lighting on characters and scenes: ours brighter / warmer, hair red-orange, fire light weak, fog on the boat and in Amanda's tank thin | 030, 060, 080, 160, 220, 260 (most frames) | light records / ambient / fog per frame; captured before the look-at-Lara fix (b96a8efb) |
| 7 | Props and outfit on Lara: camcorder in hand (080 f800), rifle / cylinder on her back (060, 160, 220, 260), backpack in 030 that the original lacks | 060, 080, 160, 220, 260, 030 | attachments from stream events vs player inventory [I] |
| 8 | Missing effects: braziers (220 f355), flames (160), tank frost (060), birds (030 f251) | 030, 060, 160, 220 | effect birth from level objects / clips under streams |
| 9 | Overlays only the original draws: camcorder viewfinder (080 f100), "ONE WEEK EARLIER" title (030 f251) | 030, 080 | script-driven HUD under streams |
| 10 | Monitor / photo: laptop video mirrored (030 f1759), photo greyscale in the original, sepia in ours (030 f1107) | 030 | monitor UV / material |
| 11 | 060 f600: ours draws an empty dark frame | 060 | scene / clip for that shot |

Not captured: 052 (only fog under Wine), 060 shot 360-590 (black under Wine). Pictures: `../openunderworld-work/CineWineRef23-scratch/refs/`.

### Round 2 status

| # | status |
|---|---|
| 6 lighting | causes fixed: probe colour 102b348b, level light masks vs actors ee97b35d, shadow-light count 4ca58f7d, probe table order a36d952c, spot shadow maps for rig lights (Original, GL + VK) 2ae49653; mean SSIM vs Wine 0.696 -> 0.758, 030 f1107 photo 0.458 -> 0.904. Open: 220 hair brighter [U]; level-object receiver masks; spot shadow maps in play (tru.exe uses the same pass; play left unchanged) |
| 7 props | 030 harness hidden (draw groups after the start script) f4323b46; carried weapons with tru.exe's hidden slots 3ee04254. Open: gear models (grapple, PDA, belt, gauntlets) in cutscenes and play |
| 8 effects | seabirds 9e1e4ba3 (particle birth animation, also play; bedroom goldens re-blessed c6b18352 for the fire). Open: 220 braziers, 160 flame walls, 030 ship smoke [U] |
| 9 overlays | loading-screen text over a chapter's first cutscene and the camcorder viewfinder: drawing code not found [U] |
| 10 monitor | laptop picture mirrored as stored 6a04bdee; photo was lighting (fixed with 6) |
| 11 060 f600 | fixed: animated level objects (script objects, uber sections, plants: 0-100 per cutscene, incl. the 080 macaws) posed from the world each frame fdee7abe; door 1291 opened by its script d791d381; test `game_cine_world_pose`. Open: 080 bird fly-away behaviour (type 8425, play too); 220 fires need the statue raised earlier in play |

Particle birth animations (9e1e4ba3) in play [O run]: fx count after 600 / 1800 / 3600 / 7200 ticks stays bounded — l3_main_bedroom
1221 / 1507 / 1657 / 1327, l2_cliffclimb 544 / 541 / 603 / 561, l1_seatop 49 / 572 / 59 / 61 — so instances kept alive past their clip
do not accumulate. The bedroom fire's new look is not yet compared with the original [I].

### Play vs cutscene at the same camera (drift check)

- Graphics settings now come from one function for both (`applyGraphicsSettings`, main.cpp); the world fill (`fillWorldRenderState`,
  `fillWeatherState`) was already shared.
- [O run, CineDrift23] 080 f100 at the exact stream camera in play vs the cutscene: the whole brightness difference was the unit's own
  screen filter ("Finish": bloom 0.065, blur 4, colour matrix). Play drew it, cutscenes only its haze; tru.exe draws it every frame,
  streams included (0x5C7CA0 -> 0x5C78A0, no stream check) [O static]. Fixed 7b25b44c (unit filter and DoF filter through one
  fx::System::screenFilter; `game_cine_frame_settings` checks it). Cutscene vs play now SSIM 0.998 / mean abs 0.13 (was 0.995 / 3.50);
  vs Wine 0.721 / 8.43 (was 0.714 / 10.18), the same as play. The earlier 0.58 was a rounded play camera. Remaining gap to Wine (luma 56
  vs 60) is in play too. Effects' own screen filters (sun glare) still draw only in play [open].
- [O Wine, CineWineRef23 refs/bedroom_gameplay] tru.exe's l3_main_bedroom fire has a brown smoke layer along the vault ceiling over the
  first archways; the re-blessed goldens (c6b18352) gained smoke above the arch, the direction of the original.

All 53 streams (2026-12-11, `CineWineRef23-scratch/refs/index.md`, per-stream status table; ours re-shot at int/batch23 3734baba):
37 valid, 9 partial (early frames only: the Wine picture goes black ~33-48 s after a harness play; 242 opens black; 300 / 340
miss a frame), 6 BLOCKED (052; 092, 190, 210, 240 end at once in their own unit [U]; 105 unreachable after 100's level load),
060 INVALID (unanchored). Every Wine frame there was taken in step mode, where effect records run ahead of the camera: effects
and overlays in frames marked "unreliable" need a `STEP=0` re-take (done for 080, 186, 280: 280's viewfinder windows 735-1008 /
1078-1290 / 1368-1788 and 186's f375 viewfinder match ours in normal playback). Leads at 3734baba: sun shafts and haze missing in
100 / 195; the camcorder missing from Lara's hand in 080 f800; waterfalls missing in 198; laptop video dark in 110; a dark-red
blob in 330 f796; the skin-coloured block in 342 f1600; the altar cracks and flare in 280 f1196.
