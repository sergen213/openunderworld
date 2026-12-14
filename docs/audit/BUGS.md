# Bug and regression database

Central list of known defects, deviations from tru.exe and regressions in OpenUnderworld. Baseline: `main` 9034839
(tag v0.51.0, 2026-11-16, 997 ctest entries, `game_vulkan_rt_smoke` excluded). Audit pass: no engine code was changed.
Reproduction pass (Phase 0.3): `main` a80bdb8, binaries of `build-AuditBaseline` (= v0.51.0 sources), private KWin;
results per entry under **Repro result** and in "Reproduction log" at the end.

Sources harvested: `docs/ROADMAP.md` "Known deviations" column (cited as `ROADMAP L<line>`), `docs/GAMEPLAY_AUDIT.md`,
`docs/audit/AUDIT_A.md` / `AUDIT_B.md` (rows classified incorrect / placeholder / needs refactor),
`docs/GAMEPLAY_DEVELOPMENT_REPORT.md` §7-8, `docs/REFERENCE_COMPARISON.md` "Differences to fix" and "Unmeasured",
`docs/SELFTEST.md` known-gap table and `tests/selftests/known_gaps/` (14 files), `docs/PROGRESSION.md` gate sweep,
`docs/RENDERING.md`, `docs/GAMEPLAY.md` "Deviations and open questions" (L4387), `docs/matrix/NN_*.md`,
`CHANGELOG.md`, markers in `src/`, GitHub issues, the user's run logs and coredumps.

## Legend

- **Status**: `Open` = present at 9034839; `Fixed-verified` = the fix is in HEAD and the cited code / doc / test shows
  it (this audit read the code, it did not re-run visuals or the game unless it says so); `Needs-repro` = reported or
  plausible but no evidence at HEAD either way. Reproduction pass (a80bdb8): `Reproduced` = seen on HEAD with the
  recorded command (still open); `Not reproduced` = tried on HEAD as recorded, not seen (kept for a hand-test with
  the user's settings); `Needs-Windows-ref` = ours measured, the correct behaviour needs a tru.exe capture under Wine.
- **Origin**: `pre-existing` = never implemented / present since the feature landed; `regression` = worked once (a
  green test or a release that had it), broken later; `new-feature defect` = shipped with its feature. Dates from
  `git log -S` where cheap.
- **Evidence labels**: [O] observed (file:line, command output, log), [I] inference. "tru.exe" expectations cite the
  doc that holds the measurement / decode; "unknown" where nothing in the repo establishes the original behaviour.
- Spawn / CLI: `ou-game --game-dir "$OU_GAME_DIR" --level 'pc-w\<unit>.drm' --spawn x,y,z,yaw` or `--chapter N`;
  self-tests: `ou-game --self-test tests/selftests/<name>.json` (docs/SELFTEST.md).

## Source survey results

- **GitHub issues**: `gh issue list -R sergen213/openunderworld --state all --limit 200` returned none (exit 0, empty) [O].
- **`src/` markers**: 0 `TODO` / `FIXME` / `HACK` / `XXX` in `src` and `tools` (grep, excluding `third_party`) [O].
  Uncertainty is tracked with `[U]` / `[I]` comments instead: `[U]` 94 lines (game 38, script 27, fx 12, formats 5,
  cine 3, collision 2, scene 2, app/game 2, render/shaders 1, physics 1, audio 1), `[I]` ~840 lines (game 438,
  game/ai 105, script 61, fx 43, ui 41, app/game 41, render 47, physics 28, audio 19). Themes of the `[U]` lines:
  unbound script natives and their receivers (`src/script/Script.cpp` 1301-2727: UI/HUD natives, level description,
  fade-to-white, NtSplineSequence), camera look target / default force set / moving-platform carry
  (`src/game/World.cpp` 871, 883, 912, 962), query-96 reach for obstacles (`src/game/Player.cpp` 1088, 1159), death
  types 3 / 4 (`World.cpp` 1394, `Combat.cpp` 93), uber joint corner cases with no data (`Objects.cpp` 694, 826, 3055),
  effect fields with no data (`src/fx/Fx.*`). Bugs below cite the relevant lines.
- **User logs** (`~/.local/state/openunderworld/logs`, 68 files, newest 40 scanned, plus all for script signatures) [O]:
  no `error` / `VUID` / validation / assert / fatal lines except MangoHud's own CPU-power error (15) and
  `[vk warn] VK_ERROR_OUT_OF_DEVICE_MEMORY` (3, OU-VK-004). Abnormal endings (last line not `menu action 8`): three end
  right after `cinematic 001_pro_corridor` (`game-20261106-151224`, `-20261109-214853`, `-20261110-232156`) = the
  Anti-Lag crash (OU-VK-003); others end in a pause menu / mid-play with no error line (cannot be attributed: window
  close vs crash; `game-20261116-201042`, tick 381, l1 shark, Needs-repro if the user saw a crash). Script VM stop
  signatures over all logs: `firetriggervolume` / `slowfire…` / `deathfire…` `op 0x65` 535, `anchor fn 1` 164,
  `instanceref fn 10` 64, `instance fn 27` 52, `budget` 22, `instance fn 63` 12, `gamebase fn 27` 8,
  `cinematic fn 10` 3, `unitref fn 1` 2 (OU-SCR-001..004). Level-load `stream scene` 2.0-9.0 s at tick 14 in five
  logs 2026-11-06..10, none since (OU-STR-001).
- **Coredumps** (`coredumpctl list`): 11 `ou-game` SIGSEGVs, all 2026-11-15, all agent dev builds in
  `openunderworld-work/{wt-UwDeep,int-050,int-abyss}` plus `ou_save_tests` in the YachtFix / YachtBounce worktrees;
  none from an AppImage [O]. They belong to integration work that landed as 0.50.0; no open bug is attributed to them.
- **Chapter matrices**: per-section counts and the stale rows are in OU-DOC-001.

## Index

| ID | Subsystem | Title | Status | Origin | Cluster |
|---|---|---|---|---|---|
| OU-WAT-001 | water render | Under-water floor caustics looked unnatural (white sheet / blobs) | Fixed-verified | pre-existing | — |
| OU-WAT-002 | water render | Splash spray hides the dive crater centre | Reproduced | new-feature defect (0.50.0) | C-SPLASH |
| OU-WAT-003 | water render | Whitecaps drawn as soft blobs / plates | Fixed-verified | pre-existing | — |
| OU-WAT-004 | water render | Foam / whitewater thresholds tuned on calm seas only | Not reproduced | pre-existing | C-WATERTUNE |
| OU-WAT-005 | water render | Interactive field rings only 1-3 cm (hard to see) | Fixed-verified | new-feature defect | — |
| OU-WAT-006 | water / gameplay | FFT swell lowered the sea ~70 units below tru.exe's waves; now zero-mean, treading 256.6 / 253.9 vs tru.exe 254.6 / 247.6 | Fixed-verified (0.53.0, bf9179e) | new-feature defect (0.50.0) | C-SWELL |
| OU-WAT-007 | water / gameplay | Dry-deck rule applies to any moving solid, not only floating hulls | Open (not reproduced off-hull) | new-feature defect (0.50.0) | C-SWELL |
| OU-WAT-008 | water render | Under-water sun shafts weak | Reproduced (haze, no beams) | pre-existing | C-UWPORT |
| OU-WAT-009 | water render | Marine snow specks too large | Fixed-verified | pre-existing | C-UWPORT |
| OU-WAT-010 | water render | Shaft shadow map looked up along the unrefracted sun | Fixed-verified | pre-existing | C-UWPORT |
| OU-WAT-011 | water render | Water reflections miss off-screen geometry (SSR) | Open (limit) | pre-existing | — |
| OU-WAT-012 | water render / RT | RT reflection of a shadowed cliff overhang reads too dark | Not reproduced | pre-existing | — |
| OU-WAT-013 | water render | Geometry swell small outside the tessellated window (coarse TRU sea meshes) | Open (limit) | pre-existing | C-SWELL |
| OU-WAT-014 | water render | Under-water tint over a level view while swimming at the surface | Fixed-verified (0.58.0, merge 59e367c) | pre-existing | — |
| OU-WAT-015 | water render | Original-preset l2_cliffclimb sea: smooth mirror reflection and a dark seam where tru.exe shows wave-broken teal water | Fixed-verified (0.60.0, agent/Render11 e3c340d: packed terrain normals) | pre-existing | — |
| OU-WAT-016 | water render | Enhanced l2_cliffclimb sea: flat fog-coloured band over the horizon (the sea mesh's upturned rim) | Fixed-verified (0.60.1, 1adb0e0: rim clamped to the rest height) | pre-existing | — |
| OU-REN-001 | render | Dark sky near the chapter 2 cliff | Fixed-verified (0.57.0, 471b42e: sky dome object) | pre-existing | — |
| OU-REN-002 | render | HDR off by default: bright window highlights band | Open | pre-existing | — |
| OU-REN-003 | render / cine | `co_*` cutscene actor faces render green | Not reproduced at 0.65.0 (agent/CineFaces15); one open look difference, see entry; cutscene bone-fix transpose (agent/CineLara16) fixed torn faces / sleeves | pre-existing | — |
| OU-REN-004 | render | Jointless uber sections drawn in bind pose | Open | pre-existing | — |
| OU-REN-005 | render | Under-water hair mode not switched; hair has no water response | Open | pre-existing | — |
| OU-REN-006 | render | Batches skipped "no texcoords, no material textures" (bedroom units) | Reproduced (log), needs RE | pre-existing | — |
| OU-REN-007 | render | Blended foliage receives the shadow map under RT; no roughness | Open | pre-existing | — |
| OU-REN-008 | render / FSR | Translated wind vertex animation has no motion vectors (FSR ghosting) | Open | pre-existing | — |
| OU-REN-009 | render / log | False `texture 2 not found in loaded DRMs` for back-/depth-buffer samplers | Fixed-verified (0.54.0, f6e4264) | pre-existing | — |
| OU-REN-010 | render | Finish bloom misses its `c · a` term (0x51AEF0 cdc::PCFinishEffect::EffectDrawable::Draw composite): up to half the original's bloom | Fixed-verified (0.60.0, agent/Render11 d1f21fe) | pre-existing | — |
| OU-REN-011 | render | Two-sided translucent batches drawn in one cull-off draw; tru.exe draws back faces, then front faces | Fixed (0.60.0, agent/Render11 c31d3bf; code + unit test, not visible at the capture distances) | pre-existing | — |
| OU-REN-012 | render / fx | Lit smoke material particles drawn unlit grey (prologue corridor) | Fixed-verified (0.60.0, agent/Render11 f831c65; colour, density gap R2 remains) | pre-existing | — |
| OU-REN-013 | render | l1_seatop by day: dark-blue patch with straight right / bottom edges at the left screen edge; pale strip with a hard top edge in the sky over the sea | Open (0.60.0 too) | pre-existing | — |
| OU-REN-014 | fx | Prologue fire has no sparks / embers and no flicker bloom: particle birth event lists (def `+0x150`, 0x537E90 Fx_SpawnEmitterInstance) not implemented | Fixed (agent/PrologueFx13 9e2f5af; 87 sparks in view at the corridor end vs tru.exe 82–89; periodic list modes 2–4 not run) | pre-existing | — |
| OU-REN-015 | fx | Prologue flames and rolling smoke drawn about half the size of tru.exe's (sizes sit at the late keys) | Fixed (agent/PrologueFx13 9e2f5af; relative size keys def `+0x88 & 8`; smoke median 278 vs 298–320, flames 136–222 vs 131–175) | pre-existing | — |
| OU-REN-016 | fx | Prologue stair-hall pillar flames (fx_fire defs 33–40) bright in ours, not visible in tru.exe at the same camera | Fixed (agent/PrologueFx13; points with translation w = 0 dropped l3_bedroom_hall's offset, so 50089 / 50099 burnt 449 units off, in front of the columns; Wine emitter census: all 435 point-set instances live, at the relocated points) | pre-existing | — |
| OU-REN-017 | render | 1–2 px particle sprites (fire sparks) cover different pixels on OpenGL and Vulkan | Open (agent/PrologueFx13; bedroom golden frame: sprite dumps byte-equal, 25 pixels differ by > 80 /255, PSNR 46.7 dB) | pre-existing (exposed by OU-REN-014) | — |
| OU-REN-018 | fx | Prologue corridor-end rubble flames drawn faint in ours, bright in tru.exe | Not a bug (agent/PrologueFx13; draw state, flame counts and screen filters match tru.exe; the pulse is the unit's flickering lights, which tru.exe pulses identically: Wine s12 light reads) | pre-existing | — |
| OU-REN-019 | fx | Prologue fire sparks: far more in ours than in tru.exe away from the corridor end | Partly fixed (agent/PrologueFx13; carrier lists tied to their particle and gated by the view as in 0x537E90 / 0x540B80 Fx_UpdateEmitters (Wine s7), point sets ungated as in tru.exe; sparks alive tru / ours: corridor end 69 / 132, stair 82 / 371, bed floor 486 / 458, strip 55 / 444; rest needs tru.exe's in-unit cell culling) | pre-existing (exposed by OU-REN-014) | — |
| OU-REN-020 | render | Flickering lights flickered at 1 / rate instead of rate times per second | Fixed (agent/PrologueFx13; phase = frac(s · rate) as 0x50A500 PCRenderLight_GetFlickerIntensity; `OriginalShading.FlickerRateMultipliesTheClock`) | pre-existing | — |
| OU-REN-021 | render | Screen-filter Finish (bloom) without curves drawn with the curves shader's extra `+ c`: rooms whose filter has a Finish but no curves (l1_ship_natla_room, l1_ship_engine_hall, l1_seatop, l4_ballcourt, l4_trailtube) too bright in play and cutscenes: the Natla room (Finish 1.5) about 1.5x, the others (Finish 0.14..0.21) by 7..10 % | Fixed-verified (agent/CineDrift23c; tru.exe 0x51AEF0 picks pixel shader 1 = `c * (c.a * a)` from its .shad records (file 0x4C329C / 0x4C33A0 / 0x4C34A8, drawable +0x920 from 0x51AD20); Wine natla room at tru.exe's camera walls / ceiling 29.2 / 37.4, bloom zeroed 19.3 / 25.2; ours 43.5 / 55.3 -> 29.5 / 38.6; anchored 060 frame 0 SSIM 0.908 -> 0.964, mean abs 14.2 -> 1.6; test game_natla_bloom) | pre-existing | — |
| OU-REN-022 | render / fx | Screen-filter feedback block's amount (+0) and keep (+4) read swapped: a filter with amount 0 / keep 1 replaced the frame by its half-size copy, a whole-frame smear (245_val_yeti f112 / f120 since the unit filter and Lara's stream grade reach cutscenes, 7b25b44c / 4febd125; play in units with such a filter too) | Fixed-verified (agent/CineDrift23d; 0x51A190 / 0x51A460 fill keep to 1 / 0x51A390 swap into the drawable / 0x51A530 draw; 245 f112 gradient 0.23 -> 3.35, Wine 3.14; SSIM vs Wine 0.776 Vulkan / 0.775 OpenGL; test game_cine_feedback_sharp) | pre-existing (exposed by 7b25b44c) | — |
| OU-REN-023 | render / fx | Screen filters' ColorDOF block (distance blur) drawn although tru.exe draws it only with the EnableDepthOfField display setting (off by default): water deep / surface filters, effect filters (torches, fires, glares, light rays) and Lara's stream grades blurred; only the unit's own filter had it dropped | Fixed-verified (agent/CineDrift23d; 0x516E70 PCColorDOFEffect_Accumulate gates on device manager +0x182 / +0x181; Wine Natla room setting on vs off: door gradient 2.08 vs 2.29, registry-only A/B; `Fx.ScreenFilterColorDofNeedsDepthOfFieldSetting`) | pre-existing | — |
| OU-VK-001 | Vulkan RT | `game_vulkan_rt_smoke` hangs the GPU (l1_kraken_room) | Fixed-verified (0.59.0; stale regex since 0.51.0; no hang on RADV 26.2.6; 0.12/0.13 hang cause unidentified) | test defect + unreproduced hang | — |
| OU-VK-002 | Vulkan AO | CORTAO temporal pass is camera-only (risk of halos on moving meshes) | Not reproduced | new-feature defect (0.51.0) | — |
| OU-VK-003 | Vulkan | AMD Anti-Lag crash a few frames into cutscenes / loading screen | Fixed-verified | regression (Anti-Lag support) | — |
| OU-VK-004 | Vulkan / FSR | `VK_ERROR_OUT_OF_DEVICE_MEMORY` then FSR frame generation context failed | Not reproduced | unknown | — |
| OU-VK-005 | Vulkan / FSR | FSR SDK validation messages (FG 3-component write, storage formats) | Open (upstream) | pre-existing | — |
| OU-VK-006 | Vulkan | Validation: wave field image never initialised (UNDEFINED), `shaderImageGatherExtended` not enabled, unordered attenuation-table copies, pre-pass normal transition hazard | Fixed-verified (0.59.0; 1d3b4fe, 5bcf3bc) | pre-existing | — |
| OU-STR-001 | streaming | 2-9 s `stream scene` stalls at level load | Not reproduced | unknown | — |
| OU-UI-001 | UI | Game font / button-glyph rendering missing | Fixed-verified | pre-existing | — |
| OU-UI-002 | UI | Chapter title / letterbox screens, confirmation dialogs, PDA sub-screens not drawn | Open | pre-existing | — |
| OU-UI-003 | UI / text | Game font has no Cyrillic; movie / voice subtitles English only | Open | pre-existing | — |
| OU-UI-004 | UI / interaction | No hand icon over interactable objects (pots, switches, pick-ups, blocks) | Fixed (UI.md §11; `GameReal.InteractionIconMarksTheEngagedObject`, `GameReal.InteractionSensorRuleAgreesWithTheChart`); sensor range / sight filter open | pre-existing | — |
| OU-AUD-001 | audio | No Mus! sequencer / FMOD effects | Fixed-verified (Mus!), see OU-AUD-002 | pre-existing | — |
| OU-AUD-002 | audio | Reverb is a Freeverb tank, not FMOD's I3DL2; music bus not fed to reverb | Open | pre-existing | — |
| OU-AUD-003 | audio | One global music volume fade unidentified | Not reproducible (RE item) | unknown | — |
| OU-AUD-004 | audio | Script sound wait threads, uber mover / physics-lever sounds missing | Open | pre-existing | C-VM |
| OU-AUD-005 | audio | Music loads synchronously (tracks start a few frames early) | Open | pre-existing | — |
| OU-CAM-001 | camera | Moving platforms do not carry the camera focus | Fixed-verified (lag / band 0.53.0, merge 9fdeff9; height residual 0.54.0 with OU-CAM-005) | pre-existing | — |
| OU-CAM-002 | camera | Swim camera follows the wave bob exactly | Not reproduced | new-feature defect [I] | C-SWELL |
| OU-CAM-003 | camera | Motorcycle camera distance / swing are placeholders | Open | pre-existing | — |
| OU-CAM-004 | camera | Reveal camera blend in/out ours; gamebase time scales not applied | Open | pre-existing | — |
| OU-PLY-001 | Lara / beams | Beam-walk entry into "about to fall" undecoded | Open | pre-existing | C-CHART |
| OU-PLY-002 | Lara / wall hug | Wall-hug corners reconstructed, not decoded | Open | pre-existing | C-CHART |
| OU-PLY-003 | Lara / water | No climb out of water onto a wall-hug shelf | Open: Wine (agent/WineCheck10) shows tru.exe never attaches inside the 936 notch (79.0 along, +0xEDC 2, `swim_climbout_A/_B/_C`); the 0.58.0 wall-hug climb-out removed, `_A/_B/_C` added; query point rule [U] | pre-existing | C-CHART |
| OU-PLY-004 | Lara / ladders | No ladder side jumps or reaches | Open | pre-existing | C-CHART |
| OU-PLY-005 | Lara / jumps | Ledge-aim reach: running-jump rush/arc switch 20-70 farther out | Open | pre-existing | C-MEASURE |
| OU-PLY-006 | Lara / obstacles | Low-obstacle detection distance (query 96 reach) unknown | Open | pre-existing | C-CHART |
| OU-PLY-007 | Lara / poles | Pole fling onto a platform lands 79 past the edge (tru.exe 3 short) | Fixed-verified (0.58.0, merge bd8b8e0) | pre-existing | C-MEASURE |
| OU-PLY-008 | Lara / ledges | Running safety drop lacks the 82-unit overshoot and take-back | Fixed-verified (0.58.0, merge bd8b8e0) | pre-existing | C-MEASURE |
| OU-PLY-009 | Lara / chimney | Chimney wall reach / standoff pair differs (holds 110 vs 119-131) | Open | pre-existing | C-MEASURE |
| OU-PLY-010 | Lara | Free hang (`ledgeu_*`), beam drops / sprint, pole-to-perch transitions not ported | Open | pre-existing | C-CHART |
| OU-PLY-011 | Lara | One-handed saving grab recovered by Jump instead of Interact | Fixed-verified | pre-existing | — |
| OU-PLY-012 | collision | Push-out every ground tick; one-sided ground sweep + front-only push-out (Wine: tru.exe lets her through a wall from behind); switch stand point from the nearest collision box face (Wine 4525) | Fixed-verified (placement 0.54.0; every ground tick 0.56.0, merge 3bf7288; air / hang / swim push-out open) | pre-existing | — |
| OU-PLY-013 | Lara | Slope-slide upper bound (V002) — not a bug: 0x5DCE20 Instance_GroundCheck reads the 28° limit via the query record from 0x71B910 Player_GroundCheck (fc669b5) | Not a bug | — | — |
| OU-PLY-014 | Lara | Ledge wall-side limit loosened to 0.5236 on a moving ledge (V042) | Fixed-verified (0.53.0, 21678c2) | pre-existing | — |
| OU-PLY-015 | Lara | On the dropping yacht deck Lara enters State::Land once; tru.exe stays in one state | Fixed-verified (0.54.0, merge bccdaa7: colliders posed after a mid-game rebuild) | pre-existing | — |
| OU-PLY-016 | Lara | Push / pull MustDetach: 0x73F900 PlayerSC_PushPull_MustDetach tests the PushPull proxy's speed, spin and tilt (decoded), ours her grip point's distance | Open (decoded, values from lara.drm; ours has no proxy body) | pre-existing | — |
| OU-PLY-017 | Lara | Jump-to-target solver 0x73EDC0 Player_ReaimJumpToTarget: no moving-markup lead, no speed cap | Fixed (0.60.0, agent/Contradict11: lead, re-aim every tick, cap +0xC10) | pre-existing | — |
| OU-PLY-018 | Lara | Fall-damage thresholds: the jump query's override (0x702E90 FallDamage_GetThresholds) not modelled | Partly fixed (0.60.0, agent/Contradict11: Wine-verified mechanism, the jumps ours models; the fall states' query [U]) | pre-existing | — |
| OU-PLY-019 | Lara / switches | Switch use plays where she stands (teleport), no walk-up; stand point from the collision box instead of the switch's HInfo marker | Fixed (agent/SwitchWalk13: walk-up decoded + Wine 4525, three starts; the turn-only entries' position share and lead fitted [I]; since also the reward pickups and insert records, decoded, not Wine-measured; the insert clip and pose type 2 too; the clips by the portable tables, the pick-up height blend Wine-checked, the remove clip) | pre-existing | — |
| OU-PLY-021 | Lara | Prologue hall: the back jump off molding 967 hits the invisible chest guard 4365 and drops her into the fire pit; her collision met every solid object, tru.exe's only those with oflags bit 0x08 (0x48D590 Collision_ShouldProcessInstancePair / 0x48D700 Collision_PairFilter_Instance_Lara) | Fixed (agent/RingJump13: `game::LaraCollision`, `kLaraMask`, anim-graph instance collision; selftest `ch01_hall_molding_back_jump`) | pre-existing | user hand-test 0.63.0 |
| OU-PLY-022 | Lara | Instance model collision (shape class 3, 0x496CB0 Instance_BuildModelCollision) exists in tru.exe for every placed instance with solid prims (Wine: Lara stands on health pack 4364's box top, z 138.7); ours builds it for every instance except those it already collides by other means (characters, the bike, rigid bodies, breakables, portables), and keeps it out of the physics scene (0x48D540 Collision_PairFilter_Instance_Body / 0x48D4C0 Collision_ShouldProcessPair_3_3 not ported) | Partly fixed (agent/RingJump13: every instance; the body pairs (3,1) / (3,3) open) | pre-existing | — |
| OU-PLY-024 | Lara | Push block let go a moment after the grab: a chest that rested raised (a save of the prologue chest 4363 with its joint z +20.3) dropped to the floor when her push began, and ours released on a height gap in either direction; tru.exe 0x73F9C3 (in PlayerSC_PushPull_MustDetach) releases on the anchor's speed upward only | Fixed (agent/PushBlock14: upward only; `GameReal.GrippedChestSettlingDownDoesNotLetGo`; how the chest came to rest raised is not found; ordinary pushes never released in any of ~60 runs) | pre-existing | user hand test 0.64.0 |
| OU-PLY-023 | Switches | Wall switches / levers drawn in the middle (bind) pose at rest, the pull jumped up first; the original rests in the switch's own `inactive_idle` clip (raised), pull `active_pulling` starts there | Fixed (agent/SwitchRest14: rest = clip `inactive_idle` frame 0 for all 8 switch types that have it, tests GameReal.SwitchRestsInItsIdlePose + EverySwitchRestsInItsIdlePose; the 8 state-graph levers lack the clip; `inactive_reset` not played) | pre-existing | — |
| OU-SWM-001 | swimming | Swim turn: symmetric and view-relative (d122a62); the stick is now read against the view, which trails the camera-to-pivot line (look tracker +0x620): circle 46.2 / 47.2 deg/s (tru.exe 46.7 / 48.3), 42.2° off the line (42.1) | Fixed-verified (0.53.0 d122a62; view tracker 0.58.0, merge 1a5bb3b; mode-19 look record Wine-verified, agent/WineCheck10) | pre-existing | — |
| OU-SWM-002 | swimming | Surface swim velocity lag: 4.96 / 5.07° vs tru.exe 5.44 / 5.6° (0x755A00 PSCAF_AnalogLocomotionVelocity_Update blend 0.25 = player data +0x240; the rest is the 30 Hz blend spread over 60 Hz ticks) | Fixed-verified (0.53.0, d122a62; re-measured for 0.58.0) | pre-existing | — |
| OU-SWM-003 | swimming | Scuba slot not read live; grenades under water unchanged | Open | pre-existing | — |
| OU-SWM-004 | swimming | Swim climb-out is taken on any wall top 50..400 over the water, not only at ledge markup: along the l2_cliffclimb yacht's side she climbs onto the gunwale and drops back into the sea | Reproduced | pre-existing | — |
| OU-GRP-001 | grapple | Throw uses a stand-in clip; hook attaches at once | Fixed (agent/GrappleJolt13: g_grapple equip / aim clips, hook flight, 18-tick attach as Wine) | pre-existing | — |
| OU-GRP-002 | grapple | Swing dynamics unmeasured (five failed Wine sessions) | Partly fixed (agent/GrappleJolt13: Jolt rope body, rope gravity 8.5 / frame^2; first chapel swing timed as Wine (free swing period 4.43 s against Wine 4.04, open); rope climb / slide follow the rope with Wine's lag; hall ring 4089 measured: 3.46 s, both rings fit one pendulum law whose rope end is not yet decoded) | pre-existing | C-MEASURE |
| OU-GRP-003 | grapple | Jump into the gap released the rope; leap off a wall ignored the stick | Fixed-verified | pre-existing | — |
| OU-GRP-004 | grapple | ch10 leap to wall ring 2595: a throw in the air stopped her for the throw clip; the jump's rope is taut at the least distance (Wine) | Fixed-verified (0.59.0, GapsB10; `ch10_maproom_wall_run` moved up) | pre-existing | — |
| OU-GRP-005 | grapple | ch12 lever 6695: rope attach calls vt 46, larabase 26 bound, she stays roped while Interact is held | Fixed-verified (0.53.0, f832536) | pre-existing | C-VM |
| OU-GRP-006 | grapple | Roped stick jump into the gap leaps at once (no S752 take-off): the rope is ~451 short, so the chapel jump_off lands alive on a ledge instead of tru.exe's lethal fall | Fixed (agent/GrappleJolt13: S752 take-off, S753 hang 80 under the launch, objects stop the swing, fatal landing 8 ticks; `grapple_swing` takes the Wine jump_off) | pre-existing | — |
| OU-GRP-007 | grapple | Hanging on the rope the camera used the on-foot mode: at the chapel swing's far end its collider swung it round her and pulled it inside her | Fixed (agent/GrappleJolt13: tru.exe's rope camera mode 7, data read under Wine; with OU-GRP-006 the swing stops at the stairhall door as tru.exe's) | regression (Jolt swing) | — |
| OU-GRP-008 | grapple | Missing original grapple clips: hook recoil, `lara_unequip` on release, roped ground steps, wall-run turn (no gravity, property 0x2DA) | Fixed (agent/GrappleJolt13) | pre-existing | — |
| OU-GRP-009 | grapple | Rope drawn as a 1 px pale debug line: no braid, no sag while the hook flies, no ripple on landing / tugs, no retract; Lara in the T-pose (both arms straight out) for 0.4 s after each throw and at the aim grid's middle cell whatever the ring's direction | Partly fixed (agent/GrappleVisual14: textured ribbon from her raised hand through the bends to the hook, slack sag, decaying wave on landing and tugs, 0.3 s retract; look measured from tru.exe screenshots, its texture and exact draw not decoded; recoil clip now an overlay (the T-pose); aim / hold grids blended by the ring's direction; side-by-sides in GrappleVisual14-ours/cmp, same camera, pulled-object and original put-away shots not captured) | pre-existing | — |
| OU-GRP-010 | grapple | Roped on the ground, holding forward crept at 300 units/s and never reached the ledge (user: the grapple "doesn't even react"); a run-off caught the ledge instead of hanging | Fixed (agent/GrappleRun14: walk 0.25 s then run 1070 units/s, run-off falls into the rope hang; Wine l3_main_hall ring 4089 hang by tick ~150, ours 149; the exact run curve and the walk-then-run delay are inferred) | pre-existing | — |
| OU-PZL-001 | progression | ch01: no input route into the pocket north of the bedroom beams | Open | pre-existing | — |
| OU-PZL-002 | progression | ch04: jump to perch 30 lands on pillar 29 | Fixed-verified (0.59.0, GapsA10; 43b506c) | pre-existing | C-MEASURE |
| OU-PZL-003 | progression | ch05: west recess from the T junction is shut | Not a bug (wrong route in the scenario; d66d67a) | pre-existing | — |
| OU-PZL-004 | progression | ch06: hallway roll stops on a 45° floor before plane 1203 | Not a bug (wrong route in the scenario; Wine trace 2026-11-20) | pre-existing | — |
| OU-PZL-005 | progression | ch06: bar 238 not reached from the top valve wheel | Fixed-verified (0.59.0, GapsA10; the lean goes on by itself; Wine trace) | pre-existing | C-CHART |
| OU-PZL-016 | progression | ch06: Crouch on bar 238 does not land on beam 233 | Fixed-verified (0.59.0, GapsA10; hang drop re-aimed at a beam below; Wine trace) | pre-existing | C-CHART |
| OU-PZL-006 | progression | Freed slab bodies stay in place (ch09 shrine, ch08 statue floor) | Fixed-verified (0.53.0, ecf03db); the fallen ring and the scenario fixed on agent/GapsA10 (1088550) | pre-existing | C-JOINT |
| OU-PZL-007 | progression | ch13: calendar push handle turns nothing after the mask is set | Fixed-verified (0.53.0, 2e6ef11: test bug) | pre-existing | C-JOINT |
| OU-PZL-008 | progression | ch13 temple: (c) multibody 92/93 bound (1d3a9c1); (a) ring 4951 sight ray ended 4 under the post's floor (fixed: ends at the 0xDE feature); (b) rope bends didn't tug bodies (fixed: bend bodies, tru.exe 0x699A50 RopeBend_CreateBody / 0x4E1260 Joint_BindBodies / 0x6B3570 RopeBend_UpdateAndRepin) | Fixed ((c) 0.53.0; (a) 0.56.0, merge 02b7a09; (b) 0.60.0, agent/Rope11, Wine-compared: the head falls after the fifth tug, tru.exe's after the eighth [I tension]) | pre-existing | — |
| OU-PZL-009 | progression | Switch `modifiable` 7 now honoured for every switch (ch15 exit switch locked until the key) | Fixed-verified (0.53.0, 30cc49f) | pre-existing | C-VM |
| OU-PZL-010 | progression | ch15: rune block 5609 has no joint record | Fixed-verified (0.53.0, b716e88); pull speed unverified | pre-existing | C-JOINT |
| OU-PZL-011 | progression | ch17: no pull-up onto the hammer chamber block: hang clearance met the steps' smooth ramp (group 5, flags 0x800), which tru.exe's player rays skip | Fixed-verified (0.59.0, GapsB10; `ch17_hammer_chamber` moved up) | pre-existing | — |
| OU-PZL-012 | progression | ch21: Natla platform jump from the walkway's edge: tru.exe's press (Up, Space 50 ms later) is the running jump, aimed at the passing stone met in its own frame; ours took the stick jump and tested the stone where it was | Fixed (0.60.0, agent/Contradict11: `natla_platform_ride`, `ch21_platform_ride` from 58 back, as Wine) | pre-existing | C-VM |
| OU-PZL-013 | progression | Motorcycle absent at level entries without a placing script | Open | pre-existing | C-VM |
| OU-PZL-014 | progression | Freed prologue ring-door leaf stays standing in its doorway | Fixed-verified (6d6c9eb, 0.47.0; ring rides the leaf 0.56.0; landing place chaotic: ours 1.1k flat, tru.exe 656 flat) | pre-existing | C-JOINT |
| OU-PZL-015 | progression | `multibody` 3/4 bound and saved (caller is l2_maproom planes 2637/2638, not ch08); ch14 throne native still unknown | Partly fixed (0.53.0, 171100e) | pre-existing | C-VM |
| OU-SCR-001 | script VM | Fire-volume handlers stop at opcode 0x65 (CALLU without a function pointer) | Fixed-verified (0.52.0, 8daa2ee) | pre-existing | C-VM |
| OU-SCR-002 | script VM | Native `anchor` 1 (vector values) unbound | Fixed-verified (0.55.0, merge 0846176: vector values, anchor / vector / rotation / larabase 21-22 bound; fire overlay 0.56.0, merge 8f6a440: upper-body chart S90, anim section 1) | pre-existing | C-VM |
| OU-SCR-003 | script VM | Natives `instanceref` 10, `instance` 27 / 63, `gamebase` 27, `cinematic` 10, `unitref` 1 unbound | Fixed (f9676fd and 0.77.0 for `instance` 63) | pre-existing | C-VM |
| OU-SCR-004 | script VM | Fire-volume damage loop spins to the VM budget when its sound wait does not block | Fixed-verified (0.54.0, merge b6c1b47) | pre-existing | C-VM |
| OU-SCR-005 | script VM | Level-change fade to white unsupported (always black) | Open | pre-existing | C-VM |
| OU-SCR-006 | script / sound | Fire volume 4517: the burn repeats only when flinch volume 4541 was entered first; ours then burnt every 1 s with SDL's dummy audio | Fixed (0.60.0, agent/Hazards11 d1fde0b; the "repeat" was entry order, Wine re-measured) | pre-existing | C-VM |
| OU-SCR-007 | script | Jellyfish first sting ~2 s after entry (WineSweep10) | Not a bug (Wine re-measured: at once, as ours); the 121-tick period fixed to 120 (6cecca7) | pre-existing | C-VM |
| OU-CMB-001 | combat | Head shot opened below a full adrenaline meter | Fixed-verified | pre-existing | — |
| OU-CMB-002 | AI | No enemy jump-over (NavPower links), flyers patrol straight, poacher rifle undrawn | Open | pre-existing | — |
| OU-CMB-004 | hazards | Valaskjalf rollers: tru.exe's "stop after a 4-hit burst" (WineSweep10) | Not a bug (Wine re-measured: 400 every 1.016 s for as long as she is held in any roller, as ours) | pre-existing | — |
| OU-CMB-006 | AI | l4_ballcourt panther 6532 alerts on Lara 10 950 units away at its birth and charges; tru.exe's keeps patrolling the lower court | Reproduced (Wine, three runs; senses decoded, engagement gate not) | pre-existing | — |
| OU-CMB-007 | combat | Pistols fire every 333 ms (tru.exe 281 ms) and hit 6..8 harder at 1800..3600 away | Fixed (agent/CombatFix12) | pre-existing | — |
| OU-CMB-008 | AI | l4_ballcourt poachers 6538 / 6539 never reach door 6505; in tru.exe they can walk into it and are crushed | Reproduced (Wine, two of three runs) | pre-existing | — |
| OU-CMB-009 | AI | l4_ballcourt poachers never shoot panther 6532; in tru.exe they fight it (9.6 a hit) and can kill it | Reproduced (Wine, one of two runs; the other run's poachers died at the door first) | pre-existing | — |
| OU-CMB-010 | AI | Panther blows: ours always 50 every 1.5..1.7 s; tru.exe mixes 50 / 100 / 125 every ~1.9..2.3 s | Reproduced (Wine, one run, 26 blows) | pre-existing | — |
| OU-CMB-011 | AI / combat | poacher_long_range fire: ours 3-shot bursts every 10 s with the 2nd / 3rd shot lost to Lara's 1 s window; tru.exe 40 a hit every 2..4.5 s, hits 65..186 ms apart all count | Reproduced (Wine, two runs) | pre-existing | — |
| OU-CMB-012 | AI | Poachers patrol at 264..269 units/s; tru.exe's at 199..207 | Reproduced (Wine, two runs) | pre-existing | — |
| OU-VEH-001 | motorcycle | Brake strength, slopes, coasting, top speed, pit jump unmeasured | Open | pre-existing | C-MEASURE |
| OU-VEH-002 | yacht helm | Driving the yacht (ours, not in tru.exe): borrowed seated pose, still wheel, no foam trail, undrawn sea edge, end cinematic shows the yacht at its anchorage | Open (limits of a new feature) | new-feature defect | — |
| OU-PHY-001 | physics | Body-A motion and fixed riders on a freed body A not simulated (fixed joints done, ecf03db) | Fixed-verified (0.56.0, merge 02b7a09: poses follow body A; fixed riders follow a freed body A [I: mass not merged]) | pre-existing | C-JOINT |
| OU-PHY-002 | physics | Push-block / Thor-mechanism speed fitted to one block trace | Open | pre-existing | C-MEASURE |
| OU-PHY-003 | physics | Damping of loose bodies without a physics record unproven (template 0.01 never reaches the integrator) | Needs-Windows-ref | pre-existing | C-MEASURE |
| OU-TST-001 | tests | No walkthrough section plays end to end; known-gap scenarios parked (14 at the audit, 11 at 0.58.0; `ch13_temple_block_topple` moved up 2026-11-20, `ch18_container_climb` 2026-11-28; `grapple_swing_jump_off` parked 2026-12-04, OU-GRP-006) | Open | pre-existing | — |
| OU-TST-002 | tests | The self-test autopilot does not fight (blocks combat legs ch11 / ch18) | Fixed-verified (0.60.0, batch 11: autopilot `fight`; `ch11_stairhall_spiders`, `ch18_bow_deck` `the_first_soldiers`) | pre-existing | — |
| OU-DOC-001 | docs | Chapter matrices mark implemented mechanics as NOT IMPLEMENTED | Fixed-verified | doc drift | C-DOC |
| OU-DOC-002 | docs | Contradictions between ROADMAP rows / RENDERING / REFERENCE_COMPARISON / GAMEPLAY | Open (mostly fixed) | doc drift | C-DOC |
| OU-DOC-003 | docs | Batch 10 asm checks: wrong citation addresses and branches the comments omit | Fixed (0.60.0, agent/Contradict11: comments corrected; the omitted branches noted [U]) | doc drift | C-DOC |
| OU-SAV-001 | save/load | Quickload in l3_main_bedroom reported doors 4526 / 4376 as not resumed: a false difference (two colliders per door shared one state-part name) | Fixed-verified (0.59.0, GapsB10; `save_load_bedroom_doors` moved up) | pre-existing | — |
| OU-AUD-006 | audio | Help on demand picks `sc_0<unit digit>_NN`; the lines are per chapter (`sc_CC`, CC = kChapters index), so the prologue (l3 units) plays Croft Manor's sc_03 lines instead of sc_00 | Fixed (0.60.0, agent/Respawn11: `audio::helpLinePath(World::chapter, …)`; tests `HelpOnDemand.LinePathUsesTheChapter`, `AudioReal.PrologueHelpLineIsTheBurningManorsLine`) | pre-existing | — |
| OU-SAV-002 | save/load | Checkpoint respawn at a fresh unit load: under-water intros put Lara on the floor below; 5 l7_yggdrasil_end checkpoints have no floor at the intro; the l1_seatop yacht deck settles 437 below its intro (docs/CHECKPOINTS.md) | Partly fixed (0.60.0, agent/Respawn11): under-water intros now keep her afloat on the intro as tru.exe does (Wine, l1_seafloor 234); yacht deck, arena 8242 / 8248 and slide 8844 measured under Wine: the original moves her the same way at a fresh load; spider 3833 and 8243-8245 not measured | pre-existing | — |
| OU-TST-003 | tests | Loaders lack synthetic rejection tests (corrupt / truncated input) in most formats | Fixed (agent/Formats12, cc4ee26 + 540c789: every docs/formats Validation section names a passing synthetic rejection test; e305dee fixes parsePe on a cut COFF header) | pre-existing | — |
| OU-TST-004 | tests | 0.62.x shipped with 10 ctest failures (pillar test, ch04 / grapple_swing self-tests, 4 replays, 3 cliff_water goldens) | Fixed (agent/Regress13: tests follow the tru.exe-evidenced 0.62.0 camera clock and stick filter; grapple_swing's lethal take parked as OU-GRP-006; full ctest 1205/1205) | regression | — |
| OU-TST-005 | tests | ctest entries that start ou-game / ou-viewer / ou-movie without their own XDG dirs read the user's saves/profile.json | Fixed (agent/Regress13, 657e951: per-build `xdg-test` dirs; strace shows nothing under the user's dirs) | pre-existing | — |
| OU-CAM-005 | camera | Yacht deck camera distance 1264.2 vs tru.exe 948.2 | Fixed-verified (0.54.0, merge bccdaa7: camera trigger volumes, Wine-verified at two spots) | pre-existing | — |
| OU-CAM-006 | camera | Camera trigger commands beyond distance / pitch ignored; yacht volumes stay at their intro place | Partly fixed: 0.55.0 (merge 6aa19ec: 0x12 / 0x15 / 0x17-0x1C with forces, riding volumes; Wine-verified at 3852 / 3859 / 3861), 0.56.0 (merge dece273: 1, 3-6 overrides, 7 / 8 limits; Wine-verified at 4468 / 4349), 0.58.0 (merge b9b4166: 0xC cut, 0x14 focus points Wine-verified at 3859; 9 carried by no volume); 0xC Wine-verified walking into 599, shown at the distance state (agent/WineCheck10); 0x16 (no LaraCombatCamera) and kind 1 open | pre-existing | — |
| OU-CAM-007 | camera | l1_seatop yacht: camera at deck level looking up after the chapter start; in the cabin the view tilted down at her hips, jerked at the door and dived at the floor when turned; Lara filled the view with the camera pulled in and it stayed in front of her; her hips under the deck after the chapter's placement | Fixed (agent/YachtCabinCam: one-sided pivot clearance, tracker offsets after the lag, Lara not drawn with the camera inside her, the pose reset on a script placement, the camera assist `game.camera` over tru.exe's rule; Wine-measured 2026-12-12) | pre-existing | — |
| OU-CMB-003 | AI | l2_cliffclimb sharks attack within 5 s of entering the water (tru.exe: no bite while treading; only a Lara 497+ under the top is in reach) | Fixed-verified (0.54.0, 76cc040; presence, CloseCombat slots, bite range 0.55.0, merge a57583f) | pre-existing | — |

## Root-cause clusters

| Cluster | Shared cause | Bugs |
|---|---|---|
| C-SWELL | 0.50.0 made the drawn FFT swell part of the gameplay water surface but kept the render's −0.5 σ centring offset (`src/render/Ocean.cpp:202`, measured −68.6 of the −70 mean shift) and `min(…, 0)` crest clamp (`src/render/shaders/water_surface.glsl:87-91`, `src/game/World.cpp:1710-1718`); decks that now sit under the volume top got a blanket dry-deck rule instead of a hull model; the camera focus follows Lara's bone 108 on that surface | OU-WAT-006, OU-WAT-007, OU-WAT-013, OU-CAM-002 |
| C-UWPORT | 0.49.0 replaced the under-water look with a literal port of Noniv's abyssal-garden (shafts, snow, caustics, grade); look complaints from before the port must be re-judged against it | OU-WAT-008, OU-WAT-009, OU-WAT-010 (and OU-WAT-001 via 0.49.1) |
| C-SPLASH / C-WATERTUNE | Enhanced water thresholds and opacities are ours [I] (`water.frag` 415-432, fluid composite RENDERING L744-746) and were tuned on l1_seatop / l2_cliffclimb calm-sea views | OU-WAT-002, OU-WAT-004 |
| C-VM | SCMD VM gaps: unimplemented opcode 0x65, natives without bindings, no vector values, partial `modifiable` semantics, no script UI; a stopped handler silently leaves its object idle | OU-SCR-001..007, OU-PZL-009, OU-PZL-012, OU-PZL-013, OU-PZL-015, OU-AUD-004 |
| C-JOINT | Objects whose motion the data defines outside our joint model: missing joint records, fixed joints / body A motion, freed-section bodies that never get released, joints held by rope tension | OU-PZL-006, OU-PZL-007, OU-PZL-010, OU-PZL-014, OU-GRP-005, OU-PHY-001 |
| C-CHART | Lara's player state chart is hand-ported per move (AUDIT_A L331 / L433: sub-states keyed on clip names, no transition table); every undecoded condition becomes a guessed rule or a missing move | OU-PLY-001..004, OU-PLY-006, OU-PLY-010, OU-PZL-005 |
| C-MEASURE | Numbers decoded or fitted but not measured in tru.exe under Wine (`docs/REFERENCE_COMPARISON.md`: 107 of 161 rows unmeasured, "Unmeasured" table lists the session for each) | OU-PLY-005, OU-PLY-009, OU-GRP-002, OU-PZL-002, OU-VEH-001, OU-PHY-002 |
| C-DOC | Status columns not refreshed when later work landed | OU-DOC-001, OU-DOC-002 |

## Entries

Format per entry: **Repro** / **Expected** (tru.exe) / **Actual** / **Files** / **Cause** (suspected; confirmed where
established) / **Fix** (suggested) / **Test** / **Status · Origin**.

### Water rendering and the water surface (OU-WAT)

**OU-WAT-001 Under-water floor caustics looked unnatural**
- Repro: `--chapter 1`, dive to the l1 sea bed; or any sunlit pool floor, Enhanced water.
- Expected: tru.exe draws no caustics at all [O: RENDERING.md L554, "no caustic pass or texture"]; ours are an
  Enhanced addition, judged against real caustics.
- Actual (before 0.49.1): abyssal-garden texture caustics `pow(a, 2.3) * 5` clamped at 4 left a white plateau with
  dark blotches (RENDERING.md L572-575, CHANGELOG 0.49.1).
- Files: `src/render/shaders/uw_caustics.vert/.frag`, `uw_medium.glsl` (`agCausLod`), `render::kAgCausVertices`.
- Cause (confirmed, RENDERING L572-575): the demo's shaping curve. Fix landed: Wallace caustic mesh splatted into
  `uAgWater.g` (256² grid, 6.6 m tile, mean ≈ 1) (RENDERING L554-571).
- Test: none automated for the look; user hand-test pending.
- Status · Origin: Fixed-verified (code + doc at HEAD; visual acceptance by the user outstanding) · pre-existing.

**OU-WAT-002 Splash spray hides the dive crater centre**
- Repro: `--chapter 1`, swan dive / fall from the yacht into the sea, Enhanced water, watch the entry point.
- Expected: unknown in tru.exe (its splash is its own effect, kept on top: CHANGELOG 0.50.0); goal: the crater and
  rebound jet visible as in a real entry.
- Actual: "The splash spray still covers the very centre" [O: CHANGELOG 0.50.1, L33].
- Files: `src/render/WaterFluid*` / `shaders/fluid.comp` (PBF), the screen-space fluid composite (RENDERING L704-757),
  the game's own splash particles (`src/fx`).
- Cause (suspected): spray particles (neighbour count < 0.32, RENDERING L744) composited with a haze at the crater
  centre plus the original splash's white water drawn on top.
- Fix: fade spray haze inside the crater radius for the first ~0.3 s, or draw the original splash's white water
  only around, not over, the fluid crown.
- Test: proposed `WaterFluid.CraterCentreVisible` (capture at entry + 0.2 s, centre luminance vs ring).
- Repro result (a80bdb8): **Reproduced.** Swan dive from the `swan_dive.json` cliff top, Vulkan default (Enhanced,
  FFT): `ou-game --level 'pc-w\l2_cliffclimb.drm' --spawn -29056,2361,6100,180 --input-script swan.txt --frames N
  --screenshot …` (`swan.txt`: `0.6 forward 1`, `1.25 jump 1`, `1.3 jump 0`, `1.35 drop 1`, `1.45 drop 0`,
  `1.5 forward 0`; 60 Hz fixed). Entry (`swimsplash`, z 105.5) at tick 187, as the self-test trace. At tick 199
  (entry + 0.2 s) the crater centre is a flat white patch: mean luma 236 over 80² px at the centre vs 110 in the ring
  and 108 on open water (`BugRepro/shots/swan_199.png`). Additional observation at tick 211 (+0.4 s): the follow
  camera passing down through the splash fills the frame with large translucent discs (spray / bubble particles drawn
  at screen size near the eye, `swan_211.png`) [O]; not in this entry's original report.
- Status · Origin: Reproduced · new-feature defect (0.50.0 PBF splash).

**OU-WAT-003 Whitecaps drawn as soft blobs / plates**
- Repro: `--chapter 1` surface swim, FFT ocean on.
- Actual (0.40.0): `smoothstep(0.2, 0.7, …)` drew solid soft plates on 9.6 % of the sea (RENDERING L520-523).
- Fix landed: Jacobian fold density + fine fold pattern with a pixel-wide edge (`water.frag` L235-239, L427-432);
  measured mask > 0.2 on 1.8 % of the sea, 0.4 % after 15 s (RENDERING L522-523); white, not light-tinted (0.50.0).
- Status · Origin: Fixed-verified (measured in RENDERING) · pre-existing.

**OU-WAT-004 Foam / whitewater tuned only for calm seas**
- Repro: rough-sea or wind-heavy unit (l7_arctic_sea), Enhanced + FFT, compare foam coverage with l1_seatop.
- Expected: unknown (ours [I]).
- Files: `src/render/shaders/water.frag` L415-432 (edge foam, `ouFieldFoam` churn, whitecap density),
  `water_field.comp` L231 (breaking-crest foam).
- Cause (suspected): fixed thresholds (`kEdge`, `smoothstep(-0.25, 0.15, …)`, the 55 % aged foam) independent of the
  sea state / wind of the level.
- Fix: scale thresholds with the FFT spectrum's significant wave height; verify on two sea states.
- Test: proposed coverage metric per unit in the water debug view (`--water-debug`).
- Repro result (a80bdb8): **Not reproduced as described.** There is no rough sea state to test: the FFT spectrum is
  one global parameter set, logged identically on every sea (`FFT ocean: 128^2 grid, 3 cascades (240 / 28 / 11.3 m),
  choppiness 2.24, height RMS 0.47 / 0.026 m` on l1_seatop and l2_cliffclimb); only tru.exe's own wave heights
  differ per level. l7_arctic_sea's default spawn is under the ice (no surface view). Foam pixel share (min channel
  > 190, chroma < 40) after 300 / 600 fixed ticks: l1_seatop water 0.001 %, l2_cliffclimb water 0.11 % (Original water
  0.02 %) (`BugRepro/shots/seatop.png`, `cliff_enh_fft.png`). Re-test only if a per-level sea state is added.
- Status · Origin: Not reproduced · pre-existing.

**OU-WAT-005 Interactive field rings only 1-3 cm**
- Actual (0.50.0): rings 2-4 cm, no rebound, swimmer acted as a wall (CHANGELOG 0.50.1).
- Fix landed (0.50.1): crater ~0.5 m, rebound ~20 cm at 1/3 s, rings up to 10 cm; field clipping removed
  (RENDERING L656). Status · Origin: Fixed-verified (changelog + RENDERING) · new-feature defect.

**OU-WAT-006 FFT swell lowers the sea below tru.exe's waves**
- Repro: `--chapter 1` or `--chapter 2` with Enhanced water + FFT ocean; compare drawn sea level with the level's
  water volume top / tru.exe wave height.
- Expected: tru.exe's sea is its own sine waves only, `Σ h(sin(k·x + φ) − 1)` (0x69DA80 Water_GetWaveHeight, GAMEPLAY / World.cpp
  `waveHeight`) — never above rest, mean below it. Whether a crest bound applies to an added swell is unknown (the
  FFT swell is ours).
- Actual: `ouBaseHeight` returns `min(h + ouOceanHeight(p) − 0.5·kM·w.ocean[0].w, 0.0)` and the gameplay surface
  `std::min(h + gSeaSwell(…), 0)`, where `render::ocean::Swell::height` already includes the same centring
  `offset_ = −0.5 · kMetre · σ` (`src/render/Ocean.cpp:202`).
- Repro result (a80bdb8): **Reproduced, measured.** Scratch program `BugRepro/tex2/swell.cpp` linked against the
  built libraries evaluates the exact gameplay functions (`game::waterSurface` / `waveHeight`,
  `render::ocean::swell(128)`) on the l2_cliffclimb sea (volume top 108) at the yacht (−34600, −14670), every 1/60 s
  for 600 s, and on a 9 × 9 grid (2000-unit spacing, every 0.5 s):

  | sample | tru.exe waves: mean / min / max | + swell (as played): mean / min / max | mean shift | swell's own mean | crest clip active |
  |---|---|---|---|---|---|
  | yacht point | −142.0 / −349.9 / 41.8 | −211.9 / −749.2 / 108.0 | **−69.9** | −68.6 | 2.58 % of samples |
  | 9 × 9 grid | −142.1 / −391.7 / 103.4 | −212.8 / −833.0 / 108.0 | **−70.7** | −68.8 | 2.98 % |
  | l1_seatop grid (top 1672.7) | 1451.4 / 1231.5 / 1669.6 | 1380.1 / 742.6 / 1672.7 | −71.3 | −68.8 | 3.83 % |

  The swell's RMS is 137.2 (modes 256, residual 9.2). The waves-only mean −142.0 matches the tru.exe Wine
  measurement (GAMEPLAY.md L1676: "53 and −363, mean −142") [O]. So the played sea sits ~70 units below tru.exe's,
  and ~98 % of that is the centring offset −0.5 σ = −68.6, not the crest clip (clip adds ~1.3 units; it is active
  on only 2.6-3.8 % of samples). The earlier "~35 units" note was wrong.
- Lara rest height gap (baseline z 108 Enhanced vs 250 Original): the player intro stands on the floating yacht, which
  heaves continuously in both sea models; the baseline runs were wall-clock paced (249 vs 237 ticks). With fixed
  60 Hz ticks (`--input-script idle.txt`, `0 forward 0`, `--frames 600`) Lara ends at z **−103.4** (Enhanced + FFT,
  repeated: identical sim digest `aa658bbc448797bb`), **24.8** (Enhanced + `--ocean procedural`) and **24.8**
  (Original; same digest `ba37a30333bf7b16` as procedural: the water quality itself does not touch the sim). Over a
  20 s self-test series from the chapter-2 start (80 × 0.25 s samples) her root on the deck spans −151.4 .. 420.2
  with the swell and −25.5 .. 382.3 on tru.exe's waves (with `fall` / `land` states as the deck drops away). The gap
  is a heave phase difference, not a rest-height offset; the lowered mean above is the real offset.
- Files: `src/render/shaders/water_surface.glsl:83-91`, `src/render/shaders/water.vert:51`, `src/game/World.cpp:1710-1718`,
  `src/render/Ocean.cpp:202` (`render::ocean::Swell`).
- Cause (confirmed by measurement + code): the "centring" −0.5 σ shifts the whole swell down so that, after the clip,
  decks stay above the drawn sea; with the swell in the gameplay surface (c033ab5, 2026-11-15) buoyancy, swimming and
  the under-water test all see the lowered sea. The clip is a minor contributor.
- Fix: centre the swell on zero (drop the −0.5 σ offset) and decide the crest bound separately; keep decks dry by the
  hull model (OU-WAT-007). Needs a decision with the yacht buoyancy tests.
- Test: `game_selftest_*` water scenarios with `"sea_swell": true`; proposed `World.SwellMeanAtRestPlane` (mean of
  `surfaceHeight` with swell − without, over a grid, within ±5).
- Status · Origin: Reproduced · new-feature defect (render clamp 0.4x; gameplay coupling 0.50.0, c033ab5).

**OU-WAT-007 Dry-deck rule applies to any moving solid**
- Repro: stand on any collision dynamic (moving uber section, platform, loose crate) inside a water volume below its
  top; water entry is suppressed while her feet are above the wave surface.
- Expected: tru.exe decks never sit under the volume top [I: Player.cpp:3096 comment], so it has no such rule.
- Actual: `Player.cpp:3100-3101` accepts any ground probe hit with `deck->dynamic >= 0` and a standable normal.
- Files: `src/game/Player.cpp:3093-3101`.
- Cause (confirmed by code): rule keyed on "dynamic collision", not on "floating hull" (introduced 25c5703,
  2026-11-15).
- Fix: restrict to loose bodies with buoyancy (the yacht / motorboat objects) or to bodies whose top is above the
  undisturbed rest plane; better, remove once OU-WAT-006 stops lowering the sea.
- Test: proposed `Game.DryDeckOnlyOnFloatingHulls` (a submerged moving platform still wets Lara).
- Repro result (a80bdb8): **Not reproduced off a hull; scope narrowed by code.** `Player.cpp:3092`
  (`if (s_.pos.z > (airborne ? vol.points[1].z : surf)) return false;`) returns before the rule for a grounded Lara
  above the surface, so the rule (`:3099-3101`) only changes anything while she is **airborne** with her root between
  the wave surface and the volume's static top and a dynamic standable face within the step range: landing on a moving
  solid in that band. No non-hull moving solid inside a water volume was found to exercise; the hull case works as
  designed (`ch07_cliffclimb_boat_swell`). A repro needs a dynamic platform whose top lies in that band (candidates:
  flooding-ship rooms, water-level puzzles).
- Status · Origin: Open (not reproduced off-hull) · new-feature defect (0.50.0).

**OU-WAT-008 Under-water sun shafts weak**
- Repro: under water, sun above the horizon, Enhanced water, `light_shafts` on (l1 sea, l2_cliffclimb).
- Expected: Enhanced addition (tru.exe has its own light rays drawable, 0x6D8C20 Water_DrawUnderwaterPass, RENDERING L554).
- Actual: reported weak before 0.49.0; since 0.49.0 the shafts are abyssal-garden's half-res march (RENDERING L897-915,
  `min(acc·…·0.54, 20)`, mist term 0 because no density volume exists here).
- Cause (suspected): the demo's mist term `1 + 1.2 mist²` is dropped (mist = 0), so shafts get the demo's open-water
  minimum only.
- Fix: decide after a hand-test at HEAD; if still weak, feed a mist estimate (depth / near rock) instead of 0.
- Test: none.
- Repro result (a80bdb8): **Reproduced as a look (haze, no beams); judgement left to the user.** l7_arctic_sea default
  spawn (Lara under the sunlit ice), Vulkan default, `--input-script idle.txt --frames 300`, `--shafts on` vs
  `--shafts off`: mean luma 164.7 vs 148.3 (+16.4, max +38; 93 % of pixels ≥ +5, 61 % ≥ +15). The difference image is
  a smooth veil, weakest over the bright caustic patches; no beam structure is visible
  (`BugRepro/shots/uw_shafts_on.png`, `uw_shafts_off.png`). Consistent with the suspected cause (mist term 0 → the
  demo's open-water minimum only) [I].
- Status · Origin: Reproduced (haze, no beams) · pre-existing.

**OU-WAT-009 Marine snow too large** — 0.49.0 replaced the bright cyan blobs with 9000 specks of 0.012-0.057 m
(`uw_snow.vert`, RENDERING L978-980). Status · Origin: Fixed-verified (doc + code) · pre-existing.

**OU-WAT-010 Shaft shadow map used the unrefracted sun** — the march now looks the air shadow map up at
`agShadowPoint`, the air-line point through the refracted ray's surface crossing, so hull shadows follow the shafts
(RENDERING L911-915). Status · Origin: Fixed-verified (doc + code) · pre-existing.

**OU-WAT-011 Reflections miss off-screen geometry (SSR)**
- Actual: ROADMAP L66 / L67 "SSR misses off-screen geometry". With RT the water uses `water_rt.frag` (mirror ray,
  RENDERING L203), so the limit applies to non-RT devices / `--rt off`.
- Fix: none planned (planar fallback would cost a pass). Status · Origin: Open (design limit) · pre-existing.

**OU-WAT-012 RT reflection of a shadowed cliff overhang reads dark**
- Repro: `--chapter 2` (l2_cliffclimb) with `--rt full`, look at the cliff's reflection in the sea.
- Expected: unknown in tru.exe (its water reflects by planar/screen copies); physically the overhang's underside gets
  sky / bounce light.
- Files: `src/render/vk/shaders/water_rt.frag` (= `water.frag -DOU_RT`), RT hit shading (RENDERING "Ray tracing").
- Cause (suspected): hit shading uses sun × shadow plus a small ambient; no GI / sky term at the hit, so a sun-shadowed
  surface goes near black in the reflection.
- Fix: add the irradiance/ambient (c15 / c70-c76 equivalent) at RT hits.
- Repro result (a80bdb8): **Not reproduced as an RT-specific darkening.** l2_cliffclimb player intro, Vulkan, fixed
  60 Hz (`--input-script idle.txt --frames 300/600`), `--rt full` vs `--rt shadows` (SSR water) vs `--rt off`, four
  views: Lara's default camera, `--camera -35070,-15040,1500,-31590,-12040,0`, `-33000,-13300,800,-31000,-11300,-100`
  and the grazing `-32600,-12900,250,-30600,-10900,300`. Water under the pillar overhang: luma 66.9 / 67.2 / 66.6 and
  89.8 / 89.9 / 89.6 (full / shadows / off); grazing view water strip RGB 54/111/104 (full) vs 56/112/107 (SSR), dark
  streaks (luma < 80) 17.8 % vs 17.1 %, their mean 53/71/66 vs 49/70/65: RT is not darker than SSR. RT does show the
  cliff's colour where SSR shows grey (`BugRepro/shots/refl_c_*.png`). Dark reflection streaks exist in every mode;
  they plausibly mirror the dark grey sky of OU-REN-001 [I]. Needs the user's camera / screenshot.
- Status · Origin: Not reproduced · pre-existing.

**OU-WAT-013 Geometry swell small outside the tessellated window** — TRU sea meshes are ~3.5 m quads (RENDERING L542-546);
only the wave-field window is tessellated (`water.tesc/.tese`), elsewhere relief is normals only (ROADMAP L67).
Status · Origin: Open (limit) · pre-existing.

**OU-WAT-014 Under-water tint while swimming at the surface** (player report, 2026-11-20)
- Repro: l2_cliffclimb `--spawn -31946.2,-13857.3,408,43 --camera -32600,-14500,50,-30000,-12000,-150` (a level view
  just over the sea while she treads): the whole frame was washed blue-green (mean rgb 44 / 133 / 130).
- Cause (confirmed): ours drew the full-screen under-water pass at 1 − h / 600 whenever the eye was within 600 over
  the surface. tru.exe 0x6D9DA0 Underwater_UpdateState also needs 0x5EA200 Water_GetCameraDepthUnderSurface's view angle: acos(camera matrix row 2 z) > 2.0 rad (0x431CA0 Math_Acos =
  acos: a quaternion-to-axis-angle caller doubles its result of w), i.e. only looking steeply down into the water.
- Fix (agent/SurfTint): the look-down test in `EffectsView::water` (`src/app/game/main.cpp`). [U] third gate 0x69E270 Water_HasFlag7CBit1
  (water +0x2D0 → +0x2EC flags +0x7C bit 1) not applied.
- Verified: same view after the fix shows the cliffs untinted (mean rgb 63 / 102 / 94); the default top-down treading
  camera and an under-water camera are unchanged (Vulkan and GL).
- Status · Origin: Fixed-verified · pre-existing.

**OU-WAT-015 Original-preset l2_cliffclimb sea: smooth mirror, dark seam** (render capture, 2026-11-20)
- Repro: `ou-game --preset original --level 'pc-w\l2_cliffclimb.drm' --spawn -34775.5,-14687.7,225.9,41.7 --camera
  -35002.4,-15613.9,565.2,-34746.9,-14647.1,569.1,-0.0010,-0.0038,1,45 --frames 150 --screenshot x.ppm` (the yacht
  deck view of tru.exe's capture `rendercap10/cliffclimb/shot.png`, docs/REFERENCE_COMPARISON.md "Rendering" C1/C2),
  Vulkan and OpenGL identical.
- Expected [O-runtime]: tru.exe's sea (material PS of D3D9 call 13277874, drawn in the translucent list) shows teal
  refraction broken up by small waves; the cliff's reflection is faint and distorted. Its inputs: the half-resolution
  refraction view (640x360 colour + INTZ depth, user clip plane), the half-resolution mirror view (640x360), two
  1024² normal maps (samplers 9 / 10), fog LUT; docs/re/RENDER_PIPELINE.md §13.
- Actual (before): a strong, nearly undistorted mirror image of the cliff, and a dark horizontal band where the
  reflection meets the shore.
- Cause [O]: terrain normals are SHORT4 `v = 256·n + (t + 128)` per component (MESHES.md), and the terrain / sea
  vertex shaders decode normal and tangent from it themselves (defs 1/256, 128, 1/127, 256/127; the sea VS of D3D9 call
  13364084, lib 523 slots 160–162). Ours fed them the normalized float, so they decoded normal ≈ 0 and tangent ≈
  (−1, −1, −1): the sea's normal-map ripples tilted the normal along one fixed direction only (the streaked mirror),
  and every translated terrain program had a wrong tangent frame. Not the refraction / reflection inputs.
- Fix: `formats/Model.cpp` decodes normal / tangent / binormal (= w × cross); `ShaderTranslate` repacks them for
  programs with that decode (`ouPackedNormal`), e3c340d.
- Verified: the repro view, Vulkan and OpenGL: the sea breaks into teal waves as in tru.exe's capture, the mirror and
  the seam are gone; sea region (700..1280, 450..600) 55.0 / 72.8 / 62.8 → 51.9 / 70.6 / 61.3 (tru.exe 47.7 / 66.2 /
  56.8); goldens `cliff_water_*`, `bedroom_*` re-blessed after viewing (cliffs and corridor walls gain their normal-map
  relief). Tests `Sm3Real.PackedTerrainNormalsAreRepacked`, `RealData.PackedTerrainNormalsCarryTheTangent`.
- Remaining (not this defect): tru.exe's half-resolution refraction view with its clip plane and the ripple map are
  still approximated (RENDER_PIPELINE §7.2, §7.3, §9).
- Status · Origin: Fixed-verified (0.60.0, agent/Render11) · pre-existing.

**OU-WAT-016 Enhanced l2_cliffclimb sea: band over the horizon** (user report, 2026-11-20)
- Repro: `ou-game --level 'pc-w\l2_cliffclimb.drm' --spawn -23868,-4146,400,0 --camera
  -23868,-4146,600,-23868,-24146,300 --time-of-day day|night`, Enhanced water, Vulkan and OpenGL.
- Actual (before): a flat cyan (day) / pale blue (night) strip ~1° high between the sea and the sky dome's islands,
  with or without the dome, atmosphere, ocean; `--water-debug 5` marks it as water.
- Cause: the sea is submesh 5 of terrain section 11280: flat at z 108 to ~98 000 units, then curled up to z 5062 out
  to ±172 000. The rim rises over eye level and the Enhanced shading turns it into a grazing sky-colour strip.
  (It also drags `original::reflectionPlaneZ`'s mean to 267; not changed.)
- Fix: `render::waterRestZ` (most common mesh-local z of the planar-reflection vertices), `water.vert` clamps to it
  with up normals. All 75 units swept: the only other reflective seas (l1 seatop / cineseatop / ship_exterior /
  cine_ship_sinking, z 1673) are single-height, so they are unchanged (l1_seatop old/new frames match). Original water
  still shows the rim (tru.exe frame of this view not captured).
- Status · Origin: Fixed-verified (0.60.1, 1adb0e0) · pre-existing.

### Rendering (OU-REN)

**OU-REN-013 l1_seatop daytime sky artefacts** (seen 2026-11-20, unchanged since 0.60.0)
- Repro: `ou-game --level 'pc-w\l1_seatop.drm' --time-of-day day` (default spawn view).
- A dark-blue patch at the left edge (~x 0-96, y 250-290 at 1920x1080) whose top is curved but whose right and bottom
  edges are straight: [I] far geometry cut by a portal scissor (`clipPixels` / `scissorFor`), possibly l1_cineseatop's
  sea (z 1673) through its portal. Also a pale strip with a hard top edge in the sky just above the sea horizon
  (exterior dome / horizon cards; not visible at night). Needs a tru.exe frame.

**OU-REN-001 Dark sky near the chapter 2 cliff**
- Repro: `--chapter 2` (l2_cliffclimb start), Vulkan Enhanced, look up / out along the cliff.
- Expected: original capture `screens/chapters/orig_ch2` (work dir, RENDERING L1275 sweep) [not re-viewed here].
- Files: skydome = the unit's exterior terrain drawn behind everything (`render::followExterior`, ROADMAP L29,
  RENDERING L362 sky band comparison), unit filter / fog (RENDERING L312).
- Cause: unknown; candidates: exterior terrain drawn with the wrong unit's sky in a neighbour join, or AgX / fog
  darkening the sky band.
- Fix: same-camera A/B against the original capture (RENDERING L362 method).
- Repro result (a80bdb8): **Reproduced; needs a Windows reference.** `ou-game --level 'pc-w\l2_cliffclimb.drm'
  --input-script idle.txt --frames 120 --camera -34700,-14800,600,-33000,-13000,3000` (looking up NE from the boat):
  sky top-right region mean RGB **44 / 48 / 47** (Vulkan and OpenGL identical), **21 / 24 / 30** with `--preset
  original` (`BugRepro/shots/sky_*.png`). The unit has **no exterior terrain** (0 exterior submeshes in
  `loadLevelScene`; l2_junglehub 5, l1_seatop 12, l7_arctic_sea 1; scratch `BugRepro/tex2/ext.cpp`), so the sky is
  whatever the clear / fog leaves. `screens/chapters/orig_ch2.png` shows no sky. Wine capture needed: tru.exe at the
  l2_cliffclimb start with the camera pitched up to the NE (camarg method, RENDERING L354), plus its clear colour /
  any sky draw (D3D9 Clear and the first draws of the frame).
- Cause (2026-11-19): the unit's sky dome object (Level+0x70 DTP +0x2B4 sky record → `sa_skydome_c`, offset -500;
  tru.exe 0x6D4480 SkyDome_OnUnitEnter / 0x6D4560 SkyDome_FollowCamera) was never placed; LEVELS.md "Sky dome". Fixed: ou-game draws the one dome behind
  everything at the camera + offset (sky, clouds and the horizon's island cards; GL and Vulkan).
- Status · Origin: Fixed · pre-existing.

**OU-REN-002 HDR off by default: highlights band**
- Repro: default Enhanced, any bright window / sun-lit opening (l3_main_bedroom windows).
- Expected: tru.exe writes LDR gamma-space colour (RENDERING L40, L56-60) — banding may exist in the original too [I].
- Actual: `hdr = false` default (`src/config/Config.hpp:72`), scene target UNORM8.
- Fix: dither the post output (no fidelity cost) or default `hdr` on with the Enhanced preset.
- Test: `Config.GraphicsPresets` (would change). Status · Origin: Open · pre-existing.

**OU-REN-003 `co_*` cutscene actor faces render green** — ROADMAP L45 "co_* faces render green (materials)".
Files: `src/cine`, material decode (`docs/formats/MATERIALS.md`). Fix: decode the face materials' blend / texture
stages. Test: proposed `CineReal.ActorFacesTextured` screenshot check (`ou-game --cine 060_med_natla`).
Status · Origin: Not reproduced · pre-existing.
Check (CineFaces15, 0.65.0, RelWithDebInfo, 1280x720): 060_med_natla frames 1734 (Natla), 2312 (Lara close-up), 150_man_pinned (Alister) and a
12-shot sweep of all 53 streams on Vulkan; 060 also on OpenGL and with `--preset original` on both: every face is textured with its skin /
eye / teeth materials, none green. Face skin = lara.drm material 2400 (PS lib 48 slot 6): COLOR0 `.zw` = the two wrinkle-normal weights (the face
bones' 4th palette row z / w, `Cinematic.cpp` packs them as bytes 2 / 3), `.xy` wetness / dirt; zeroing z / w only flattens the brow lines
(measured by masking the rows), hiding 2400 leaves eyes, teeth, hair: the material is bound and drawn. What remains is a pale yellow-green
cast on Lara's brow and lower cheeks / Natla's cheek in the teal l1_ship_natla_room light (stays with the rig lights off at the brow, goes
with them off at the cheeks): no original capture of these frames exists to say whether it is wrong (the Wine start into l1_seatop stalled on
the "Previously" load screen). Faces are therefore unverified against tru.exe, not fixed.

**OU-REN-004 Jointless uber sections drawn in bind pose** — their record +0x30 animations not run (ROADMAP L29).
Status · Origin: Open · pre-existing.

**OU-REN-005 Under-water hair mode not switched** — ROADMAP L31. Files: `src/anim` Verlet hair. Status · Origin:
Open · pre-existing.

**OU-REN-006 Batches skipped "no texcoords, no material textures"**
- Repro: any start in l3_main_bedroom; log lines `pc-w\l3_main_bedroom.drm#section 12025 batch 0: skipped …` (48 in
  the last 12 logs, also l3_chamberrockhall 36, l3_bedroom_hall 24) [O].
- Expected: unknown whether tru.exe draws them (likely untextured helper / shadow geometry [I]).
- Fix: check the sections' material blobs against tru.exe's draw rule (0x511810 PCRenderTerrain_DrawColourPass colour pass) before dropping them.
- Repro result (a80bdb8): **Reproduced (log).** `--level 'pc-w\l3_main_bedroom.drm'` logs 9: l3_main_bedroom sections
  12025 / 12027 / 12030 / 12032, l3_bedroom_hall 11890 / 11892, l3_chamberrockhall 12245 / 12247 / 12249 (batch 0
  each). The skip is deliberate (`src/formats/Model.cpp:303-313`: no TEXCOORD1 and no material texture = "level-enclosing
  boxes with depth/shadow/fog-only shaders (material 0xd78)", hypothesis). No visible defect attributed; whether
  tru.exe draws them (fog / occlusion volumes) needs RE of the material's passes.
- Status · Origin: Reproduced (log), needs RE · pre-existing.

**OU-REN-007 RT: blended foliage still receives the shadow map; no roughness** — ROADMAP L39. Status · Origin: Open ·
pre-existing.

**OU-REN-008 Wind vertex animation has no motion vectors** — FSR ghosting on foliage (RENDERING L1221). Status · Origin:
Open · pre-existing.

**OU-REN-009 False `texture 2 not found in loaded DRMs`**
- Repro: any l2_cliffclimb load (`--level 'pc-w\l2_cliffclimb.drm'`): the warning appears twice (scene + neighbour
  rebuild) [O, every run of this pass].
- Repro result (a80bdb8): **Reproduced; cause confirmed.** Scratch `BugRepro/tex2/tex2.cpp` (`loadLevelScene`, then
  scan every reference): the only references to id 2 are material samplers with `source 1` (engine-global table) —
  l2_cliffclimb material 8035 (reg 8, cls 9 = back buffer), material 10930 (reg 7 cls 10 = depth buffer, reg 3 cls 9);
  l2_flushtunnel material 9544 (reg 1 cls 10, reg 0 cls 9); l2_cliffhall none. Per `scene::MaterialSampler`
  (`src/scene/Assets.hpp:90-96`) source 1 binds the global slot and `textureId` is only a fallback, so the missing
  section is never needed; `loadTextures` (`src/formats/Scene.cpp:119-131`) still asks for it.
- Fix (f6e4264, agent/Depen6): `scene::readsRenderTarget` (source 1, cls 9 / 10); `loadTextures` no longer collects
  those samplers' `textureId`. Every other missing id still warns.
- Tests: `Formats.RenderTargetSamplersNeedNoTexture`, `RealData.NoMissingTextureWarningsForRenderTargets`
  (l2_cliffclimb, l2_flushtunnel). ou-game `--level` l3_main_bedroom / l2_cliffclimb and `--chapter 1`: 0 such lines
  (the BugRepro logs had 88, all id 2).
- Status · Origin: Fixed-verified (0.54.0, f6e4264) · pre-existing (cosmetic).

**OU-REN-010 Finish bloom misses its `c · a` term** (render capture, 2026-11-20)
- Expected [O-runtime]: tru.exe's Finish composite (PCFinishEffect draw 0x51AEF0 cdc::PCFinishEffect::EffectDrawable::Draw; pixel shaders of D3D9 calls 1565373
  bedroom / 13365863 l2_cliffclimb in `rendercap10/*/tru.trace`) is `oC0.rgb = M(c) + c · (c.a · a)`, `oC0.a = a`,
  blended SRCALPHA / ONE: the frame gains `a · (M(c) + α_b · a · c)`, c = the blurred half-size copy, M = the finish
  curves (identity without them), a = the quad's vertex alpha (0x38 / 255 = 0.220 in the bedroom frame), α_b = the
  alpha the last blur pass left in the copy (1 for whole blur levels; 0.865 in the bedroom frame, where the fraction
  pass blends level 2 over level 1 at 0.839). The 4-tap blur passes write their vertex alpha, not the scene's.
- Actual: `filter.glsl` adds `M(c) · amountC` (`amountC` = a): with identity curves 16 % less than tru.exe at the
  bedroom frame's a / α_b (1 / 1.19), half of it at amount 2 (a = 1: tru.exe 2c, ours c), the strength of the
  prologue fire's own filter (EFFECTS.md "Screen filters").
- Fix: `filter.glsl` adds `c · α_b · a` inside the finish term, α_b = w² + (1 − w) after the blur's fraction pass at
  w = 1 − round((ceil(r) − r)·255)/255 (0x519F20 PCRender_MipBlur: that pass blends SRCALPHA / INVSRCALPHA, alpha included; the others
  write their vertex alpha unblended), else 1; d1f21fe (GL and Vulkan share the shader).
- Verified: tru.exe's `fire_rubble_close` camera (prologue fire filter, amount 2): right wall 81 / 55 / 19 → 137 / 92
  / 32 (tru.exe 148 / 97 / 32), left wall 36 / 26 / 12 → 61 / 44 / 20 (76 / 53 / 22), frame 58 / 39 / 15 → 98 / 66 / 24
  (107 / 73 / 28), Vulkan and OpenGL; bedroom goldens re-blessed after viewing.
- Status · Origin: Fixed-verified (0.60.0, agent/Render11) · pre-existing.

**OU-REN-011 Two-sided translucent batches drawn in one cull-off draw** (render capture, 2026-11-20)
- Expected [O-runtime]: in both captures every two-sided blended batch is drawn twice in a row, the same draw with
  D3DCULL_CCW and then D3DCULL_CW (main view; the mirror view swaps them), e.g. Lara's 1315 / 136 / 114 / 208 / 96 /
  97 / 168 / 10 / 86-primitive blended batches in `bedroom/frame10d.txt` 19975112..19975238: back faces first, then
  front faces (opaque draws cull CW, so CW faces are back faces).
- Actual: `SubMesh::doubleSided` blended batches draw once with culling off (VkRenderer.cpp:1181 / 1294 / 1355,
  GlRenderer.cpp:1173 / 1638): where such a mesh overlaps itself (hair, cloth, foliage cards) the blend order follows
  the index order. Not seen at the capture distances [I: visible close up].
- Fix: `render::drawSidesApart`; Vulkan and GL draw them as a cull-front then a cull-back draw (main, reflection and
  screen-reader passes; our mirror camera keeps the winding), c31d3bf. Test `RenderCommon.TwoSidedBlendedDrawsSidesApart`;
  GL / Vulkan parity and golden tests pass. No close-up capture compared [I: the difference shows only close up].
- Status · Origin: Fixed · pre-existing.

**OU-REN-012 Lit smoke material particles drawn unlit grey** (render capture, 2026-11-20)
- Repro: the prologue corridor, `ou-game --chapter 0 --render-hz 60 --frames 2400 --camera
  -4264.2,7219.1,554.5,-4265.2,5954.9,549.1,0,-0.0043,1,45` (the new-game start, so the cinematic's fireball particles
  exist), against `rendercap10/bedroom/shot.png` (docs/REFERENCE_COMPARISON.md "Rendering" B1).
- Expected [O-runtime]: the smoke under the arch is warm brown and dense. Its material pixel shader (D3D9 call 1504259)
  normal-maps the sprite (sampler 1), lerps PS c135 → c133 by the normal's facing and adds the vertex colour, then
  applies the fog LUT (s15).
- Actual: light grey puffs: material particles of the "Others" case are drawn as texture × colour
  (docs/formats/EFFECTS.md "Material particles"), so the c133 / c135 lighting is lost.
- Fix: a fourth reduction case, lit sprites (EFFECTS.md "Material particles"): ShaderLib 655's math with c133 / c135
  = lights 0 / 1 of the emitter's light record (def `+0x170`; captured (75, 44, 14) / 255 and 0), the sprite frame of
  tru.exe's particle vertices and raw vertex colour bytes, GL and Vulkan; f831c65. Test
  `FxReal.PrologueSmokeIsLitByItsLightRecord`.
- Verified: the repro view, Vulkan and OpenGL identical: the smoke is brown, region (560..720, 150..230) R/B 1.12 → 1.33
  (tru.exe 1.60). Still thinner and darker than tru.exe's (11.9 / 10.7 / 8.9 against 22.9 / 18.6 / 14.4): the
  particle density gap of REFERENCE_COMPARISON R2 [U].
- Status · Origin: Fixed-verified (0.60.0, agent/Render11; colour) · pre-existing.

**OU-REN-014 Prologue fire without sparks / embers and flicker bloom** (agent/PrologueFx13, 2026-11-21)
- Repro: `ou-game --level 'pc-w\l3_main_bedroom.drm' --spawn -4221,1119,87,-90 --camera
  -4232.6,2380.0,563.5,-4225.1,1380.1,552.5,0.0001,-0.0110,0.9999,45` against tru.exe with Lara held at the same spot
  (docs/formats/EFFECTS.md "Prologue effect inventory").
- Expected [O]: fx_fire carrier particles (defs 4, 7, 12, 23, 24, 25) start their def `+0x150` event list at birth
  (0x540B80 Fx_UpdateEmitters → 0x537E90 Fx_SpawnEmitterInstance → 0x535EB0 Fx_StartEventSequence): sparks defs 26–29 (82–89 in view at the corridor end) and
  fire-bloom filters 1 / 2 (resource 6697); winedbg call chain and pool census in the EFFECTS.md section.
- Actual: no particle event lists in `src/fx`; no def 26–29 particle and no filter 1 / 2 in the whole prologue.
- Status · Origin: Fixed (agent/PrologueFx13 9e2f5af; test `FxReal.PrologueFireCarriersStartSparksAndFlicker`; mode-1 / 7 lists run
  as one-shot sequences at the particle, no instance rotation from its velocity; periodic modes 2–4 not run [U]) · pre-existing.

**OU-REN-015 Prologue flames and rolling smoke about half size** (agent/PrologueFx13, 2026-11-21)
- Repro: as OU-REN-014, plus the stair spot `--spawn -8141,-7553,1773,-90 --camera
  -7744.4,-6452.8,1782.0,-8057.3,-7326.5,2154.6,0.1256,0.3508,0.9280,45`.
- Expected [O, pool]: rolling smoke (fx_rolling_smoke 6945 def 0) size median 125–135 (the brown cloud over the arch);
  flames (fx_fire defs 0 / 1) median ~68.
- Actual (0.63.0): smoke median 66 at the same count; flames median 28 and about half as many in view.
- Cause [O 0x543F70 FX_StartParticleEmitter / 0x540B80, Wine pool]: the pool's `+0x20` is the base size, `+0x24` a scale; with def `+0x88 & 8`
  (emitter flag 0x40000000) each later key size adds to the previous one, so these particles grow (Step 1's "half size"
  compared `+0x20` alone). Emitter life `+0x44` is in 60 Hz ticks (0x538640 Fx_UpdatePrimLifetime), not frames.
- Status · Origin: Fixed (agent/PrologueFx13 9e2f5af; test `FxReal.PrologueSparkBurstSizeAndRelativeFlameKeys`; smoke median
  278 vs 298–320, flames 136–222 vs 131–175) · pre-existing.

**OU-REN-016 Prologue pillar flames visible in ours only** (agent/PrologueFx13, 2026-11-21)
- Repro: the stair spot of OU-REN-015.
- Expected [O]: tru.exe's pool holds ~60 flame particles of these point sets (size ~72) but its frame shows none on the
  left pillars.
- Actual: ours drew them bright, and since OU-REN-015's fix bigger, in front of the twin columns by the door.
- Cause [O]: l3_bedroom_hall point sets 50089 / 50099 store their points' translation with w = 0. 0x53F200
  FX_StartPointSetInstance copies the point matrices and adds the unit offset to +0x30..+0x38 as is; ours multiplied the
  unit-offset matrix by the point matrix, so w = 0 dropped the hall's (449.2, 49.5, 23.9) offset and those flames burnt 449
  units −x, in front of the columns. Wine evidence (`wmem emitters`, PrologueFx13-wine/ref/s7): all 435 point-set emitter
  instances of the two units are live, every hall one at its point mean + (10073.0, 380.5, −2953.5) = the bedroom's
  (9623.8, 331.0, −2977.4) + that offset; flame velocities in the pool follow the point frame's y row.
- Fix: the parsed points get w = 1 (`fx::parsePointSets`); test `FxReal.PointSetFlamesFollowTheUnitOffset`. The stair
  frame now matches tru.exe (`tmp-PrologueFx13/pair_stair.png`, work folder). The stair's extra sparks are OU-REN-019.
- Status · Origin: Fixed · pre-existing.

**OU-REN-017 Small particle sprites raster differently on OpenGL and Vulkan** (agent/PrologueFx13, 2026-12-04)
- Repro: `render_check.sh ... ao opengl` / `ao vulkan` without `--fx off` (l3_main_bedroom, 640x360, CORTAO on), then
  `ou-golden compare ao_opengl_on.ppm ao_vulkan_on.ppm`.
- Expected: the same frame within the parity limits (mean ≤ 0.15, PSNR ≥ 48); `OU_FX_SPRITES` dumps of both renderers are
  byte-equal, so the particle state is the same.
- Actual: mean 0.091, PSNR 46.7 dB; the differing pixels lie only in the burning arch (x 289–359, y 129–240): fire sparks
  (half-size ~6 at z ~2000, 1–2 px) light different pixels (e.g. (299, 151) GL 64 / Vulkan 200), plus small differences in
  the overlapped additive flames. `render_ao_*` now captures with `--fx off` (they test AO).
- Status · Origin: Open · pre-existing (exposed by OU-REN-014's sparks).

**OU-REN-018 Prologue rubble flames faint in ours** (agent/PrologueFx13, 2026-12-05)
- Repro: ou-game `--level 'pc-w\l3_main_bedroom.drm' --spawn -4221,1119,87,-90 --camera
  -4232.6,2380.0,563.5,-4222.6,1380.0,553.5,0.0001,-0.0110,0.9999,45` against Wine `ref/s2/c1.png` (corridor end).
- Expected [O]: tru.exe draws bright orange flames over the left rubble pile and along the floor.
- Actual: the same flame particles exist in ours (41 tru / 76 ours within 4000 in front of the camera, clusters at the
  same places, keys c8c8c8 / ffffff, alpha ~200, sizes 140–250, textures 1792–1794 / 2122, additive) but the frame shows
  only a pale glow, on OpenGL and Vulkan alike.
- Draw side checked [O]: tru.exe draws them with the soft-sprite material (rendercap10 bedroom D3D9 call 19974139: ps
  `0x1cd060f8` = texture × colour, alpha × sat((scene depth − sprite depth) · 0.01), c98 = 1, c100 = (2, 0, −0.01),
  DESTBLEND ONE), the same as ours. Over time (ours frames 480–720, crop grey mean): ours 83, 99, 100, 76, 75 (no view
  gate 93, 75, 72, 86, 76); Wine s10 series of 8 shots 88–90, always bright. So the first shot was a low frame of a pulse
  ours has and tru.exe does not show.
- Ruled out [O]: flame spawn (tru 39–48 flames in view over 10 pool dumps, Wine s11, alpha sums steady; ours 67–83 over 9
  frames, steady; emission rates `+0x34` of all point-set emitters match tru.exe's histogram) and filter stacking (live class-5
  filters tru 392–402, ours 390–400). Left [U]: what drives ours' frame-to-frame brightness (bloom / filter strength per frame).
- Per frame (ours, frames 480–540): filters steady and saturated (blur sum 8.1 → 4, bloom amount 4.1 → 2). With `--fx off`
  the crop alternates grey 32.3 / 27.7 every 30 frames: the unit's flickering lights (0x50A500 PCRenderLight_GetFlickerIntensity curves), amplified by the bloom.
  tru.exe does the same [O]: Wine s12 memory reads of its 32 cdc::PCRenderLight objects: clock offset `+0xF0` 0 on all, rate 1
  per second, curve 0.667–1.0, clock = device milliseconds (0x509190 cdc::PCRenderDevice::GetField0xFA4C `+0xFA4C`), so its lights pulse together once a second too.
  The "steady" Wine series was stale screenshots (3 distinct frames of 8).
- Status · Origin: Not a bug · pre-existing (the pulse is tru.exe's own light flicker).

**OU-REN-019 Prologue fire sparks: too many away from the corridor end** (agent/PrologueFx13, 2026-12-05)
- Repro: OU-REN-018's command at the stair / bed floor / rubble strip spots (EFFECTS.md "Runtime comparison").
- Expected [O]: tru.exe's pool holds 42 sparks (texture 162) in view at the stair, 419 at the bed floor, 22 at the strip.
- Actual: ours ~600, 1071 and 720; the corridor end matches (87 vs 82–89). Each fx_fire carrier particle starts its birth
  list (0x540B80 Fx_UpdateEmitters → 0x537E90 Fx_SpawnEmitterInstance, as ours).
- Not the instance pool [O Wine s9]: 768 slots (0xDBC6D0, stride 0x2F0), 429–454 used at every spot, free list never
  empty, so 0x5D07E0 INSTANCE_CreateInstance never fails there.
- Cause 1 [O]: the carriers' birth list (0x537E90, def `+0x14A` 0x41 → particle `+0xF2` 0x4400, tie 2) runs on an instance
  tied to the carrier: it follows it and is killed when the carrier is freed (0x52CAD0 FX_FreePrim), the carrier dies once the
  instance is gone (0x543B00 Particle_ProcessList_guess). Ours ran the list detached for its whole length.
- Cause 2 [O 0x540B80]: an emitter whose instance was not seen emits nothing. Instances with a drawable use the drawn flag
  `+0x14 & 0x200` (0x5BBA90 cdc::InstanceDrawable::Draw sets, 0x5C0380 Instance_ClearDrawnFlags clears): Wine s7 finds it on 425 of 434 point-set instances also outside the view,
  so point sets are not gated (the first, frustum-on-everything gate of 6abc3c74 was wrong: it thinned the bed floor to 236).
  The carriers' instances are gated [O s7]: their spark emitters carry `+0x24 & 0x20000` (no 0x80 bypass) and the drawn flag was
  set on 3 of 6 in view, 0 of 11 out of view. Ours: tick camera frustum, radius 0 [I].
- Now, sparks alive (tru whole pool / ours average of 333 samples): corridor end 69 (mean of 10 dumps) / 132, stair 82 / 371,
  bed floor 486 / 458, strip 55 / 444. The corridor end's single frame rose 101 → 137 against 6abc3c74 because sets whose
  centre is off screen emit again (point sets ungated, as tru.exe). `Fx.TiedBirthListStopsWithItsParticle`,
  `Fx.TiedListInstancesEmitOnlyInView`.
- Left [U]: tru.exe leaves 3 of 6 in-view tied instances undrawn: scene cell / portal culling (cdc::SceneCellGroup cells, their
  BSP and in-unit cdc::ScenePortal links, LEVELS.md "[U] cell BSP and portals"), not decoded, so not ported.
- Status · Origin: Partly fixed · pre-existing (exposed by OU-REN-014).

### Vulkan, FSR, streaming (OU-VK, OU-STR)

**OU-REN-020 Flickering lights: rate used as a period** (agent/PrologueFx13, 2026-12-06)
- Area: render / lights. Found while reading 0x50A500 PCRenderLight_GetFlickerIntensity for OU-REN-018.
- Expected [O]: intensity × curve[frac(ms · 0.001 · DTP `+0x420` + light `+0xF0` ms)]: `+0x420` is a rate (constant 0x8416D0 kMilliToSecD = 0.001,
  `fmul [esi]`).
- Actual: ours used frac(s / `+0x420`). Same result at rate 1 (the prologue); 58 of the 106 flickering lights in the 82 units have
  rate 0.5–8, which flickered up to 64× too slow or too fast.
- Fix: `render::original::fillLights` multiplies; `scene::Light::flickerRate` (was flickerPeriod). Test:
  `OriginalShading.FlickerRateMultipliesTheClock`.
- Status · Origin: Fixed · pre-existing.

**OU-VK-001 `game_vulkan_rt_smoke` hangs the GPU**
- Repro: `ctest -R game_vulkan_rt_smoke` = `ou-game --renderer vulkan --preset enhanced --shaders original --rt shadows
  --level 'pc-w\l1_kraken_room.drm' --spawn -2204,-15106,2212,180 --frames 40` (and the l4_ballcourt spot)
  (`CMakeLists.txt:650-663`). Not re-run in this audit (real GPU hang on the user's desktop GPU).
- Expected: 40 frames, `RT shadows … BLAS` line, exit 0.
- Actual: GPU hang in l1_kraken_room (project process rule: always excluded; `docs/audit/AUDIT_B.md:733` "excluded
  (hang, project memory)" at 0.41.0; `docs/GAMEPLAY_DEVELOPMENT_REPORT.md:95`).
- Files: `src/render/shaders/sun.glsl` (`ouRayInputsFinite`), Vulkan RT path (`VkRenderer`, `scene_rt.*`), the test in
  `CMakeLists.txt` (`game_vulkan_rt_smoke`).
- History (git + project memory): the test was added green in 671e35e (2026-10-29, 6 × 2000 RT frames clean after
  `ouRayInputsFinite`); first commit message with "(game_vulkan_rt_smoke excluded)" is 35959e6 (0.17.1, 2026-10-31);
  project memory records "skipped for 0.13.0 because it hung the GPU in l1_kraken_room" and "GPUVM fault in hidden kwin
  (also on 0.12.0)" (2026-10-30). So the hang was seen between v0.10.0 (444b276) and 0.13.0, not first at v0.41.0.
- Re-run (agent VkHang10, 2026-11-20, main 9d2935c, RX 7900 XTX, RADV Mesa 26.2.6, kernel 7.3.4-cachyos, private
  `kwin_wayland --virtual` transient service, `timeout -s KILL 120`, user-approved):
  - Safe tools first. Lavapipe with ray queries (flatpak `org.freedesktop.Platform.GL.default` 25.08 `libvulkan_lvp.so`,
    Mesa 26.2.7, loaded on the host through a custom ICD json + `LD_LIBRARY_PATH`): the test's exact command, both spots,
    40 frames, exit 0. Khronos core + sync validation (`VK_LAYER_VALIDATE_SYNC=1`): no acceleration-structure or ray
    hazard (three unrelated errors, OU-VK-006). `debugPrintfEXT` before every `rayQueryInitializeEXT` (sun / light
    shadow rays, reflection hits; positive control fired 22-30 times): **0** non-finite origins or directions in 40
    frames at either spot. GPU-AV (`VK_LAYER_GPUAV_ENABLE=1`) segfaults inside llvmpipe's JIT with every option
    subset tried (tool limit, no finding). Debug + ASan/UBSan `ou-game` on lavapipe, both spots, core + sync validation:
    no reports.
  - Real GPU, run 1 (unchanged test): l4_ballcourt ran its 40 frames, exit 0, no amdgpu kernel message; the test still
    **failed**: since 0.51.0 (CORTAO) `rtSummary` starts with the AO mode (`ou-game: AO CORTAO | RT shadows …`), the
    test greps `^ou-game: RT shadows .*BLAS`, so it failed after its first spot and never reached l1_kraken_room.
  - Real GPU, run 2 (regex fixed, 1da8102): **passed**, both spots, 15.8 s, no amdgpu kernel messages.
- Cause: of the Oct-30 hang, **not identified** — it does not reproduce on the current tree and driver (RADV 26.2.6),
  and bisecting v0.10.0..0.13.0 would need repeated real-GPU hang attempts. Candidates in that range [I]: fe4c7d2 (vFace
  sign in translated shaders), 62dc35e (planar water reflection pass), ab95165 (exterior terrain at far depth),
  2eda2ec (shadow-only terrain groups in the TLAS); none shows a non-finite ray input today (printf run above). The
  current test failure was the stale summary regex (since 0.51.0), not a hang.
- Fix: 1da8102 (test regex). 1d3b4fe fixes the validation errors found on the way (OU-VK-006).
- Test: `game_vulkan_rt_smoke` (needs `OU_GAME_DIR`, a display, a ray-query device).
- Status · Origin: Fixed-verified (one real-GPU pass at 1da8102; hang cause of 0.12/0.13 unidentified, not reproduced)
  · test defect (regex since 0.51.0) + unreproduced driver/engine hang (0.12.0-0.13.0).

**OU-VK-008 Misaligned FSR 3 upscaler context on x86-64**

The five-frame `l4_pool` scene in `vulkan_lavapipe` produced 469 UBSan reports.
The first invalid access was in `ffx_fsr3upscaler.cpp` at line 588. The
[SDK provider](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/blob/v2.4.0/Kits/FidelityFX/upscalers/fsr3/internal/ffx_provider_fsr3upscale.cpp)
stored its opaque array after 17 resource indices. Its offset was 284 in
`InternalFsr3UpscalerUContext`. The private type needs eight-byte alignment.
The allocator returned an aligned base address.

Local SDK patch 9 applies `alignas(FfxFsr3UpscalerContext_Private)` to that member.
The same compiler now places it at 288. The enclosing type is still 1,048,880 bytes.
The test rejects any sanitizer diagnostic, including those from the SDK.

**OU-VK-007 Leak report after unloading the lavapipe driver**

The 0.77.0 sanitizer build ran all nine Vulkan unit tests successfully on lavapipe.
At exit, LeakSanitizer reported 896 bytes in 16 allocations. Every stack after
`calloc` referred to an unloaded module. The same executable and test data passed
all nine tests without the report with `VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING=1`.
The [Vulkan loader setting](https://github.com/KhronosGroup/Vulkan-Loader/blob/main/docs/LoaderInterfaceArchitecture.md)
keeps driver code and data mapped during the leak check. The original stacks do
not establish ownership of those allocations.

The sanitizer configuration sets this variable for `vulkan_lavapipe` and
`game_vulkan_rt_smoke` only. No suppression was added. The test scripts propagate
Vulkan and sanitizer errors even when the process exits successfully. Release
gameplay keeps the default loader behavior.

**OU-VK-006 Vulkan validation errors in every Enhanced run (wave field layout, gather feature, staged-copy order)**
- Repro: any Vulkan run with `OU_VK_VALIDATION=1` (+ `VK_LAYER_VALIDATE_SYNC=1` for the third), e.g. the
  `game_vulkan_rt_smoke` spots on lavapipe, 20 frames.
- Actual (9d2935c): `VUID-VkShaderModuleCreateInfo-pCode-08740` (cortao_filter.comp declares ImageGatherExtended, the
  device never enabled `shaderImageGatherExtended`); 10 × `VUID-vkCmdDraw-None-09600` (wave field image `ripples_`
  sampled as GENERAL while UNDEFINED: `flush()` returned before its callback for an empty batch, so
  `createWaterField`'s clear never ran and the image was never initialised); sync `WRITE_AFTER_WRITE` on the
  attenuation table (upload() and a fog change stage it in the same frame; the two copies were unordered, either
  table could win).
  Also (Debug + ASan ctest on RADV, `viewer_vulkan_matches_gl_agx`): 2 × sync `WRITE_AFTER_WRITE` on the pre-pass
  normal target's UNDEFINED → COLOR_ATTACHMENT transition (source scope compute only, the previous frame's store
  unordered when the AO passes did not read it).
- Fix: 1d3b4fe (callback runs in its own one-shot submit; feature enabled with the other CORTAO features; repeated
  staged images wait for the earlier copy); 5bcf3bc (transition also waits for colour attachment output / writes).
- Test: both spots, lavapipe, 20 frames, core + sync validation: before 12 (kraken: 1 + 10 + 1 WAW) / 11 (ballcourt)
  errors, after 0 / 0. ASan ctest `VulkanRenderer|viewer_vulkan|game_render_rate_smoke` with core + sync validation on
  RADV: 2 errors before 5bcf3bc, 0 after (13/13 passed).
- Status · Origin: Fixed-verified · pre-existing (wave field 0.13-era 234e10f; CORTAO 0.51.0).

**OU-VK-002 CORTAO temporal is camera-only on Vulkan**
- Repro: l2_cliffclimb spawn (bobbing yacht), `--ao cortao`, Vulkan, watch the deck / Lara edges.
- Expected: no AO trails / halos (Enhanced feature).
- Actual: `cortao_temporal.comp` reprojects through the previous view-projection only (RENDERING L280); GL uses per-pixel
  motion because camera-only reprojection gave grainy halos on the CPU-moved yacht in GL [memory note]. Vulkan was
  measured stable on the deck (second-difference 17.6 / 41.1 vs 18.4 / 41.6 AO off, RENDERING L283).
- Files: `src/render/vk/shaders/cortao_temporal.comp`, `VkRenderer::recordCortao`.
- Fix: feed the pre-pass motion (GL's `prevVbo` scheme) to the Vulkan temporal pass if a hand-test shows halos on
  fast movers (Lara running, swinging objects).
- Repro result (a80bdb8): **Not reproduced in single frames.** l2_cliffclimb intro, Vulkan, `--input-script idle.txt
  --frames 400`, `--ao cortao` / `off` / `rt` (same sim digest, deck heaving): the cortao − off difference follows
  Lara's and the rail's silhouettes exactly, no displaced copy; open-water mean |Δ| 0.73 (`BugRepro/shots/ao_boat_*.png`).
  A bedroom run with Lara running did not move her (she starts against geometry; no useful frame). Temporal halos
  need a frame sequence while something moves fast: hand-test.
- Status · Origin: Not reproduced · new-feature defect risk (0.51.0).

**OU-VK-003 Anti-Lag crash in cutscenes / loading**
- Repro (pre-0.49.2): AMD GPU, `graphics.anti_lag on`, New Game → `001_pro_corridor`.
- Actual: crash in `libVkLayer_MESA_anti_lag.so+0x104e`; user logs `game-20261106-151224`, `-20261109-214853`,
  `-20261110-232156` end at the cinematic line [O].
- Cause (confirmed, CHANGELOG 0.49.2): nested present loops (cinematics, loading screen) presented without INPUT
  markers, filling the layer's 8-slot ring. Fix landed: `src/render/vk/AntiLag.hpp` pairs a marker with every present
  (it was also switched off under frame generation until 0.66.2; now both run together, see docs/RENDERING.md).
- Status · Origin: Fixed-verified (code + no recurrence in logs after 11-16) · regression (shipped with Anti-Lag support).

**OU-VK-004 `VK_ERROR_OUT_OF_DEVICE_MEMORY`, FSR frame generation context failed**
- Evidence: `game-20261031-201908.log:86` then `ou: FSR off: FSR frame generation context failed (ffx-api 3)`; also
  `game-20261102-224911` / `-230311` (MangoHud loaded) [O]. Not in logs since 2026-11-06.
- Cause (suspected): VRAM exhaustion at FG context creation with another overlay layer present.
- Fix: log heap budgets (`VK_EXT_memory_budget`) at FG creation.
- Repro result (a80bdb8): **Not reproduced.** Same GPU (RX 7900 XTX), Mesa 26.2.6 (the user's failing logs were Mesa
  26.2.5 builds of 2026-10-31 / 11-02): `--level 'pc-w\l2_cliffclimb.drm' --upscaler fsr --frame-generation on
  --frames 600` with `MANGOHUD=1` (layer loaded, log line `[MANGOHUD] [info]`) and `OU_VK_PRESENT_STATS=1`: FG active
  ("presents 1200 … real 600, generated 600"), no `OUT_OF_DEVICE_MEMORY`, no "FSR off"; also `--fsr-quality
  performance` 300 frames. Untested: the user's display resolution (the virtual output is 1920×1052) and a long play
  session. Status · Origin: Not reproduced · unknown.

**OU-VK-005 FSR SDK validation messages** — FG writes a 3-component texel to RGBA8
(`VUID-vkCmdDispatch-OpImageWrite-08795`), upscaler storage formats `Rg32f` / `R32f` over R16G16 / R16 images
(RENDERING L1222-1226). Status · Origin: Open (upstream SDK) · pre-existing.

**OU-STR-001 Multi-second `stream scene` at level load**
- Evidence: tick 14 `stream scene` 1990 / 3284 / 6793 / 3696 / 2646 / 8953 / 3286 ms in five logs 2026-11-06..10 [O];
  none above 1 s in 2026-11-15/16 logs.
- Note: ROADMAP L55 still lists the neighbour join rebuilding the whole render scene (~53 + 12 + 12 ms) next to the
  newer per-unit residency (4 + 2 + 2.5 ms).
- Repro result (a80bdb8): **Not reproduced.** Every load of this pass (async loads, Vulkan): `stream scene` ≤ 21.35 ms
  (tick 1), 0.55-1.08 ms later (`--chapter 1` / `--chapter 2 --no-cinematics --frames 300`, l2_cliffclimb, l3, l7).
  Second scene load via quicksave + quickload (`saveload.txt`: `2 save`, `4 load`, XDG dirs redirected): 0.61 ms
  (ch1) / 1.20 ms (ch2) at tick 121. Consistent with the per-unit residency having fixed it [I].
- Status · Origin: Not reproduced · unknown.

### UI and text (OU-UI)

**OU-UI-001 Game font / button glyphs missing** — fixed: text draws in the game font (generalbank DTP 46, glyph table
over textures 109 / 110, `src/ui/Art.cpp`, GAMEPLAY.md L4522-4524); button placeholders show the bound control of the
last device (keyboard names, Xbox 360 pad icons; tru.exe 0x5A7C20 UIText_ExpandButtonPrompts / 0x8A9EF8 kButtonPromptVirtualButtons) (ROADMAP L43). Test `Menus.ButtonPrompts`.
Remaining deviation: keyboard spellings are SDL's ("Space" vs "space") [I]. Status · Origin: Fixed-verified · pre-existing.

**OU-UI-002 Missing UI screens** — chapter title / letterbox screens, confirmation dialogs, PDA sonar map / weapon /
inventory / journal sub-screens, tailoring screen; Scaleform not executed (ROADMAP L60, L62, L63). Status · Origin:
Open · pre-existing.

**OU-UI-003 No Cyrillic; subtitles English only** — ROADMAP L44 (the original's font may lack Cyrillic too [I]); PL / RU /
CS / HU installs show English text (ROADMAP L43). Status · Origin: Open · pre-existing.

**OU-UI-004 Interaction hand icon** (user report: "you can break pots by pressing E in the original game, and it shows a
hand icon on top of them") — tru.exe: while Lara engages a record whose `+0x54` names an icon object (52
`fx_saving_grab_prompt` on 164 of 175 shipped records: pots / urns, switches, pick-ups, receptacles, push blocks),
`0x70E3B0` Player_UpdateHelperObject keeps that object above the record (record frame origin + `+0x58` offset, local when `+0x64`),
released when nothing is engaged or the object is in use; the object's glow draws texture 345 (hand) on keyboard, 344 (Y)
on a pad, half-size 31, depth bias −8000 (docs/formats/UI.md §11) [O decomp + Wine: urn 94 l1_baldrs_sideroom +237.1,
switch 4525 l3_main_bedroom +(−9.5, 0, 726.9)]. Fixed: `World::prompt` (record fields parsed into `physics::Engagement`) names the
instance and place; ou-game runs fx_saving_grab_prompt's glow there (in the scene, before the post-process: size, depth bias,
camera band and bloom as tru.exe's; 38 px against Wine's 37 px at 1280 × 720 from Wine's camera at switch 4525). Shown / hidden
by Lara's chart state as tru.exe does (properties 0x57A / 0x5AA, UI.md §11.6; the legacy controller mapped to chart states);
`0x704730 Engagement_StartSwitchUse`'s stand-point / clearance refusals ported. Tests `GameReal.InteractionIconMarksTheEngagedObject` (both Wine positions),
`GameReal.InteractionSensorRuleAgreesWithTheChart`. Remaining [I]: the sensor's range cone / line of sight / moving-body filter
(`0x711D00 PlayerSense_ScanInstances_guess`) and its swimming shape (0x579) are decoded but not applied (ported, they lost progression interactions; needs Wine checks).
Status · Origin: Fixed · pre-existing.

### Audio (OU-AUD)

**OU-AUD-001 No full FMOD / Mus! effects** — Mus! sequencer implemented: `.mus` scripts drive `.mul` stem gains
(`MusSequencer`, AUDIO.md L401; ROADMAP L64 "Tested"); FMOD DSP stand-ins (lowpass / highpass / EQ) in (AUDIO.md L398).
ROADMAP L46 still says "Mus! music sequencer not implemented" (stale, OU-DOC-002). Remaining gap: OU-AUD-002.
Status · Origin: Fixed-verified (Mus!) · pre-existing.

**OU-AUD-002 Reverb not FMOD's I3DL2; music bus dry**
- Expected: FMOD SFX reverb with 13 I3DL2 parameters set by 0x582270 SOUND_SetSfxReverbParams (AUDIO.md L812).
- Actual: Freeverb-style tank, density / rolloff ignored, loudness unmatched, music bus not fed (AUDIO.md L819,
  ROADMAP L46); FMOD rolloff curve and absolute levels never compared with the original (AUDIO.md L420).
- Fix: implement an I3DL2-style reverb (or port FMOD's published SFX reverb model) and A/B against a Wine capture.
- Status · Origin: Open · pre-existing.

**OU-AUD-003 One global music volume fade unidentified**
- No repo doc or code names this fade; known music fades are per stem (0x5866B0 MusStem_CmdFadeToLevel / 0x586650 MusStem_SetFade, AUDIO.md L343) and per
  slot master (+0x38..+0x44, 0x589370 MusicSlot_FadeMaster, AUDIO.md L611-619) [O]. Origin of the item: earlier session note.
- Fix: RE — trace writers of the music master besides the slot masters (e.g. pause / cinematic ducking) in tru.exe.
- Repro result (a80bdb8): **Not reproducible at runtime**: no symptom, level or log signature names this fade; it stays an
  RE item. Status · Origin: Not reproducible (RE item) · unknown.

**OU-AUD-004 Script sound waits and mover sounds** — script wait threads, uber mover / physics-lever sounds, kind-1 i16
+4 [U], 0x7B / 0x0D replay (ROADMAP L65). Status · Origin: Open · pre-existing.

**OU-AUD-005 Synchronous music loads** — tracks start a few frames earlier than in tru.exe; after a load ours replays the
saved slot requests with a 2 s fade-in [I] (ROADMAP L64). Status · Origin: Open · pre-existing.

**OU-AUD-006 Help on demand uses the unit's level digit, not the chapter**
- Evidence [O data]: generalbank's help lines (DTPs 270..999, docs/CHECKPOINTS.md "Objectives") are `sc_00_01..03` for
  the burning manor ("I need to get back inside the manor…", "…reach the Great Hall", "…floor of the Great Hall"),
  `sc_01`..`sc_07` for chapters 1..7: CC is the kChapters index (sc_06 = the Andaman Sea ship, l6 units).
- Was: `GameSound::playHelp` (src/app/game/Sound.cpp) built `sc_0<unit[1]>_NN`; in the prologue's l3 units it asked
  for `sc_03_NN` (Croft Manor's lines: l3_main_bedroom names hint_01..06 / 18, both chapters' conditions).
- Fix (agent/Respawn11): `audio::helpLinePath(World::chapter, condition, answer)` (src/audio/SoundPlex.cpp), CC = the
  chapter being played, 0..7 (the epilogue has none: no line). Tests: `HelpOnDemand.LinePathUsesTheChapter` (paths,
  bad conditions, chapter 8), `AudioReal.PrologueHelpLineIsTheBurningManorsLine` (chapter 0 hint_01 = generalbank's
  "I need to get back inside the manor…", sc_03_01 another line).
- Status · Origin: Fixed · pre-existing.

### Camera (OU-CAM)

**OU-CAM-001 Moving platforms do not carry the camera focus**
- Repro: ride moving markup (`GameReal.MovingMarkupCogWheelByInput` spot) or a yacht deck; watch focus lag.
- Expected: tru.exe carries the focus with the platform (0x7027B0 Player_GetCarrierVelocity) [O decode, comment World.cpp:959-962].
- Actual: focus eases toward bone 108 at ≤ 1896.3 units/s per axis with no carrier velocity (`World.cpp:955-978`).
- Fix: add the carrier's frame delta (already known for Lara's riding, `Objects.cpp` moving markup) to `focus_`
  before easing. Test: proposed `Game.CameraFocusRidesMovingMarkup`.
- Repro result (a80bdb8): **Reproduced on the floating yacht** (vertical axis). Self-test series from the chapter-2
  start (`BugRepro/sc/deck_series_{swell,tru}.json`: 80 steps × 0.25 s recording `player.pos.z`, `camera.pos.z`,
  `camera.mode`), Lara idle on the deck, camera mode 1: with the swell the camera z stays **597.0 for the first 5 s**
  while her root heaves 79 → 158 → 89 → 132; on tru.exe's waves it stays **611-612 for 3.75 s** while she rises
  125 → 247. Only past that does the camera move, and then late: camera z peaks at 730 (swell) 1.5 s after the deck's
  peak (158), when the deck is already down at 54; 760 (tru) 2.5 s after its peak (291). Over 20 s: deck −151 .. 420 vs camera 511 .. 946 (swell); −25 .. 382 vs
  611 .. 977 (tru). The focus behaves as a vertical dead zone plus easing, not as a carried platform [O].
- Wine reference (WineMeasure 2026-11-16, `tools/wine-ref/sessions/l2_cliffclimb_sea.sh`; REFERENCE_COMPARISON new rows):
  in tru.exe the pivot and camera ride the deck exactly. Camera minus root stays 369..375 while the deck heaves ±203,
  lag 0.00 s. Ours: camera minus root 321..714, lag 0.75 s (original waves) / 1.0 s (FFT).
- Fix (agent/PlatformCam-2 80ce86f, merged into int/brief): the carrier's per-tick translation is added to the
  focus, the camera position and the desired point before easing, as tru.exe 0x609830 CameraFocus_Update / 0x5FF650 LaraCamera_CarryWithPlatform do, and her move is
  made carrier-relative (0x5E7EF0 Camera_PlayerSelfMotion). Measured: lag 0 ticks (was 57) and band 3.7 wide (tru.exe 5.9).
- **Residual:** camera minus root was 486-490 in ours vs 369-375 in tru.exe, about 115 units higher. Cause: the deck's
  camera trigger volume 3852 (OU-CAM-005) sets distance 948.17 and a pitch force set of +5° (camera 83 under the
  pivot). With it (agent/DeckCam6) camera − root is 376.0 (tru.exe 369.0..374.9; the 1.1 over is our pivot − root
  458.6 against 451.6..457.5). `StreamReal.CameraRidesTheYachtDeck` now asserts the absolute level from 8 s on (after
  the 5..7 s look-idle ramp of the forces).
- Tilt is not carried [U], and freeze request 55 is not modelled.
- Status · Origin: Fixed-verified (lag / band 0.53.0, level 0.54.0 with OU-CAM-005) · pre-existing.

**OU-CAM-002 Swim camera follows the wave bob exactly**
- Repro: `--chapter 1` surface swim / tread on the swell (Enhanced + FFT).
- Expected: unknown; tru.exe's surface-swim camera traces exist (`camfollow-wine/`, GAMEPLAY.md camera section)
  but its focus record dead zones for mode 19 / surface swim were not compared under swell.
- Actual [I]: focus goal = bone 108 through the mode's focus record; an axis with zone ≤ 1e-3 is followed exactly
  (`World.cpp:971`), so a zero vertical zone copies her bob.
- Fix: read the swim modes' focus records (settings +0x50) and check the z dead zone; if tru.exe follows exactly,
  the bob comes from our larger swell (C-SWELL).
- Repro result (a80bdb8): **Not reproduced.** Self-test series `BugRepro/sc/tread_series_{swell,tru}.json` (the
  ch07 route over the side and into the sea, then 80 × 0.25 s samples; only `swimtread` samples with `water.depth`
  44.1 ± 3 are used, a shark interrupts after ~9 s): surface-swim camera (mode 20) z moves **132** while her root
  moves **566** with the swell (23 %); 101 vs 430 on tru.exe's waves (24 %). The camera does not copy the bob, and
  the ratio does not depend on the swell. Status · Origin: Not reproduced · new-feature defect [I] (swell in gameplay,
  0.50.0).
- Wine reference (2026-11-16, tru.exe side only): the swim pivot follows the wave bob 0.41..0.53 s late at gain
  0.87..0.91; the camera height follows at gain 0.14..0.45. Camera mode switches in the same frame as the chart request
  (dive → 19, surfacing → 20). Ours' side is not measured yet.

**OU-CAM-003 Motorcycle camera placeholder** — `kDistance = bike ? 1711` [I] (`World.cpp:993`), swing 1002 [I];
VehicleCamera not decoded (AUDIT_A L361). Status · Origin: Open · pre-existing.

**OU-CAM-004 Reveal cameras** — blend in / out ours, key event 7 [U], gamebase time scales not applied (ROADMAP L51).
Status · Origin: Open · pre-existing.

**OU-CAM-005 Deck camera distance** — on the l2_cliffclimb yacht deck tru.exe's camera distance is 948.2. Ours was
1264.2 (mode 1 `distance`, `World.cpp`). Source: WineMeasure 2026-11-16, REFERENCE_COMPARISON new rows.
- Cause (Wine 2026-11-19, `openunderworld-work/w2/DeckCam6/camtrig.py`): a camera trigger volume. With her on the
  deck, CameraManager 0xE804F0 g_CameraManager +0x10C = 1 active trigger. Its +0x8C entry is the trigger's intro data +0x18 block
  (priority 1, commands {0xD 948.17}, {0x18 inline pitch force set 5° at 250°/s, no forces}, {0x1C (0, 0, −79.01)}).
  Its intro is our l2_cliffclimb volume 3852 at (−34899, −15044, 322), half (711, 1128, 479). The earlier DTP reading
  (CAMERA.md) had paired the boxes with the wrong command lists. Code: 0x5CD520 TriggerVolume_TestInstancesInside → 0x5F29A0 CameraManager::EnterTrigger / 0x5F2A70 CameraManager::LeaveTrigger (enter / leave)
  → 0x5E85B0 CameraManager_AddActiveTrigger, applied by 0x601D30 LaraCamera_ApplyModeAndTriggers → 0x6019D0 LaraCamera_ApplyCommandList (2 / 0xD → +0x1320, 0x17 / 0x18 → 0x609C40 CameraForces_SwitchSet; with count 0 the strength
  is 1, 0x607B90 CameraForceSet_GetStrength).
- The same rule away from the deck: Lara held in volume 3857 ([2 790.14], [0x18 −17° 300°/s]) gives distance 790.1
  and a camera 231.0 over the pivot in tru.exe.
- Fix (agent/DeckCam6): `script::Object::camera` holds a volume's inline commands (Script.cpp), and
  `World::updateOrbitCamera` applies 2 / 0xD and inline yaw / pitch sets without forces of the volumes she is inside
  (priority 0 first), in every gameplay-camera mode. Measured: deck 948.2 and camera − root 376.0; 3857 790.1 and
  +231.0. Tests: `StreamReal.CameraRidesTheYachtDeck`, `StreamReal.CameraTriggerVolumeSetsDistanceAndPitch`.
- Knock-on effects: on the deck the camera is now 948.2 from her, as it is in tru.exe. `StreamReal.YachtCameraTurnsRoundTheCabin`
  was re-measured in Wine (`spin-deck2.txt`): a mouse turn circles at 948.2 and the cabin pulls it in to 879.9..905.2.
  The older "1264.2 elsewhere" was measured outside the volume. The `render_golden_cliff_water_*` goldens frame the
  deck at tick 120 and were re-blessed: Lara is drawn larger, matching the 948/1264 distance ratio.
- Not modelled [U] at the time: the other commands, kinds 1 / 2 and sets with forces; the deck volume riding the
  yacht. Followed up as OU-CAM-006.
- Status · Origin: Fixed-verified (0.54.0, merge bccdaa7) · pre-existing.

**OU-CAM-006 Camera trigger commands** — `World::updateOrbitCamera` applied only a volume's distance (2 / 0xD) and its
inline force sets without forces; the l2_cliffclimb yacht volumes (3851..3854) were tested at their intro places.
- Survey (`ScriptRealData.CameraTriggerCommandSurvey`, docs/re/CAMERA.md §9): 459 kind-0 volumes carry commands (58
  with priority); uses: 0x18 155, 2 129, 0x12 116, 0xD 109, 0x1A 73, 0x19 65, 0x16 54, 0x14 53, 0x1C 51, 0x1B 47, 0x15
  33, 0x17 24, 6 15, 4 7, 0 / 1 / 8 4, 3 / 0xC 2, 5 / 7 1; 89 force sets carry forces (types 2, 3, 5, 7). 9 kind-1 volumes
  name an AnchoredCamera record (0x5EE4A0 CameraManager_ApplyTriggerBlock); 8 of them have none, so 0x5E7BF0 CameraBlock_IsValid refuses them.
- tru.exe (0x6019D0 LaraCamera_ApplyCommandList, jump table 0x601CC0 kLaraCameraCommandJumpTable): 0x12 = a level camera record of the unit (applied as a markup's; priority-0
  volumes under the mode records, the others over them, 0x601D30 LaraCamera_ApplyModeAndTriggers); 0x15 clears +0x1338 (the on-foot ray probe,
  0x600591 (in LaraCamera_ProposePoint)); 0x17 / 0x18 sets with forces (0x609C40 CameraForces_SwitchSet, strength = the product of the forces, 0x607B90 CameraForceSet_GetStrength); 0x19 / 0x1B and
  0x1A / 0x1C add (x, y, z) to the focus / look trackers (+0x3B0 / +0x620 +0x20 via 0x608280 CameraTracker_SetOffset; 0x1B / 0x1C blend over arg 3
  when byte arg 4 is set, 0x608200 CameraTracker_SetBlendTime); the camera orbits the focus and looks at the look point (0x6009C0 LaraCamera_UpdateLookDirection / 0x600B20 OrbitCamera_UpdateFocusDistance).
  0x16 is the LaraCombatCamera's distance (0x603190 LaraCombatCamera_ApplyTriggerDistance), 0x14 flags a unit fade record (0x5ED2D0 FocusPoint_SetTriggerFlag), 3..6 drive the
  yaw / pitch override +0x1248 / +0x1278 (0x609F10 CameraAngleOverride_Set / 0x609D40 CameraAngleOverride_Update), 7 / 8 limits, 1 sets by id.
- Wine 2026-11-19 (`openunderworld-work/w2/CamZones7/camz.py`): 3852 look tracker +0x20 = (0, 0, −79.01), look 0.22°
  up with the pivot 5.00° up; 3859 pitch −6.00°, back from a nudge at 19.5°/s at ~31 fps (300 × min(1, 2 dt) per
  frame); 3861 record (unit 9, record 7) holds the camera 13 s. The yacht volumes are linked to the yacht (instance
  +0x214) and sit at its markers (3852 − yacht (1497, 1551, 811), ours at the marker (1547, 1530, 685)).
- Fix (agent/CamZones7): Script.cpp keeps the forces and the record pointer of each command; CollisionMesh keeps the
  unit's record list; `World::updateOrbitCamera` applies 0x12, 0x15, 0x17 / 0x18 with forces and the tracker offsets
  (`World::cameraPivot()`; `camera().target` is the look point); `script::Runtime` tests a volume whose body / offset is
  set (anchored: `World::poseAnchored`) in that frame. The orbit state (trigger sets, offsets, a volume's record) is saved.
- Tests: `ScriptRealData.CameraTriggerCommandSurvey`, `StreamReal.CameraRidesTheYachtDeck` (look 0.22°, stays in the
  riding volume), `StreamReal.CameraTriggerForceSetEasesPitch`, `StreamReal.CameraTriggerRecordHoldsTheCamera`.
- Knock-on effects: the `render_golden_cliff_water_*` goldens frame the deck at tick 120 and were re-blessed (the view
  now looks at the point 79 under the pivot: level, as tru.exe's 0.22°, where it looked 5° up; image-reviewed). In
  l1_ship_sinking_hall's second shaft volume 1061's yaw set (0°, force type 2 k 0.1) now holds the climbing camera
  behind her (yaw 89.5 where the hang set 15 had swung it to 117.3), so `ch06_second_shaft_valves`'s jump-up stick
  was turned to keep the old world direction (0.884 forward, −0.468 right).
- Batch 8 (agent/CamRest8, docs/re/CAMERA.md §9 "Angle overrides"): 0x601D30 LaraCamera_ApplyModeAndTriggers runs on a mode or trigger-list change, not
  per frame. 3 / 4 (global data +0x170 / +0x174 by id) and 5 / 6 (inline) set the yaw / pitch override (+0x1248 / +0x1278,
  0x609F10 CameraAngleOverride_Set): it turns its angle in place of the force set (0x609D40 CameraAngleOverride_Update, not scaled by the look-idle weight), its speed
  blending in over the 0.25 s clock from the previous override's, and switches itself off within 1° after `hold`
  seconds; look input and level records switch it off. 1 picks a pitch set by id (sets 0 / 6 / 26 read from global data
  +0x168 under Wine). 7 / 8 set the look limits {centre, range} as the mode lists' do (blend 0.25 s).
  Wine (w2/CamRest8, l3_main_bedroom): walking into 4468 ({4 id 9 = (−5°, 1500°/s, 0)}) inside 4476 the pitch went −10 →
  −5 in two frames and the override switched off with cur = target × 0.133 (+0x1278 read back), leaving reset it; 4349
  ({8 −10 10}): +0x8C4 centre 80° range 10°, the mouse stops at 0.00 / −20.00. Ours, walked in from tru.exe's start: off
  after 2 ticks with cur (0.198, 3.491), peak −5.00°; −20 / 0 limits; `StreamReal.CameraTriggerPitchOverrideAndLimits`.
  Triggers now apply in CameraManager list order (entering appends 0x5E85B0 CameraManager_AddActiveTrigger, leaving moves the last into the hole
  0x5F2A70 CameraManager::LeaveTrigger): 4468 entered inside 4476 gives 790.1 as tru.exe, where our uid order gave 948.2.
  New saved orbit state: both overrides, the limits' clock and target, the trigger list.
- Batch 9 (agent/CamCut9, docs/re/CAMERA.md §9 "Cut" / "Focus points"):
  - 0xC (l1_krakenstairs_b 599, l7_arctic_sea 9226): 0x6019D0 LaraCamera_ApplyCommandList flags a cut and 0x601D30 LaraCamera_ApplyModeAndTriggers ends in 0x6017D0 LaraCamera_Cut — trackers at
    their goals with their blends done, override / force-switch clocks done, the camera (+0x90) put at the target
    distance +0x1320 at the active override's / force set's target angles (else behind her, level), or at a level
    record's point; the distance state +0x1D4 and its speed stay, so the camera follows back out (Wine k599tp: +0x1D4
    1262.3 → 1236.3 toward 474.1). Ours on the tick the trigger list changes; `StreamReal.CameraTriggerCutPutsTheCameraAtItsAngles`.
    [I] the frame +0xD0 = her heading frame (as the force sets').
  - Wine walk-in 2026-11-20 (agent/WineCheck10, `w2/WineCheck10/b/walk1.txt`, `walk2.txt`: Forward held from the unit
    start into 599): the cut point (474.1 behind her, pitch −7.50) exists only mid-frame — 0x6017D0 also sets the proposed
    point +0x150 to it, so the same frame's 0x600710 LaraCameraRewrite_Follow step (follow speed + the proposed point's move) puts the camera back
    at +0x1D4 (1111.8 → 1097.6, repeat 1207.8 → 1193.7) at the cut angles; +0x1D4 then eases in at ~1030 units/s and the
    pitch holds −7.50 while she is inside. Ours set only +0x90 and walked the camera out over 6 ticks from 549.6 (a visible
    pop-in). Fix: the cut sets `orbit_.desired` too; ours now shows the cut at the distance state on its tick (walked in:
    1022.7, yaw = hers, −7.50). Entry / exit points agree with our box (x −8043.5 in, −8058.9..−8067.2 out; edge −8057.9):
    the old mismatch was the teleport's.
  - 0x14: focus points (unit data +0x200 / +0x204, 0x100-byte records; none enabled in the data) gathered by flags /
    radius / view / sight (0x5F0B30 FocusPoint_Gather), faded in and out (0x5F0DF0..0x5F1060, their last-comparison-only loops kept),
    blended with the look point (0x5F12F0 FocusPoint_BlendLookPoint) and mixed in by the look-idle weight (0x6009C0 LaraCamera_UpdateLookDirection); flags last until 0x601D30 LaraCamera_ApplyModeAndTriggers
    runs again (0x5F1480 FocusPoint_ClearTriggerFlags then 0x5ED2D0 FocusPoint_SetTriggerFlag). Wine-verified at l2_cliffclimb 3859 (look at 0.38..0.42 of the way to point 3;
    0.65 / 1.65 = 0.394; gone after a mouse nudge until the 5..7 s ramp): `StreamReal.CameraTriggerFocusPointTurnsTheLook`,
    `CollisionRealData.FocusPointSurvey`. Saved: both lists, the flags, the blend. [I] view frustum (our FOV, 16:9),
    sight mask, gather order.
  - 9: no volume carries it (+0x133C feeds the object at +0x2800 in 0x602690 LaraCameraRewrite::Update): nothing to model.
  - 0x16: the LaraCombatCamera's distance cap (0x603190 LaraCombatCamera_ApplyTriggerDistance / 0x603150 LaraCombatCamera_ApplyTriggerDistanceCap → +0x14C, 0x603C40 LaraCombatCamera_GetCappedDistance min) — ours has no
    LaraCombatCamera: open.
- Still open: 0x16 (needs the LaraCombatCamera); the focuspoint script type's Enable / Disable (0x775910 FocusPoint_Enable / 0x775960 FocusPoint_Disable,
  one unit's scripts); the third focus list (+0x330, 0x5F11C0 CameraFocus_UpdateThirdListWeights / 0x5ED260 CameraFocus_AccumulateThirdList); kind 1 (AnchoredCamera, one usable record
  of 9); the frame of x / y tracker offsets; a volume record of type 1 / 2 off a markup (her place 0 [I]); the look
  tracker's own lag (ours uses the focus's). OU-CAM-004 (reveal blends) not touched.
- Status · Origin: Partly fixed (0.55.0, 0.56.0, 0.58.0, agent/WineCheck10; see open) · pre-existing.

**OU-CAM-007 Yacht deck and cabin camera (l1_seatop)** — owner report on 0.74.0: walking from the rear deck into the
cabin and on to the helm the camera "lowers itself and behaves oddly". Three faults of ours; tru.exe 1.1 under Wine
(2026-12-12, `openunderworld-work/YachtCabinCam-wine/out/`) does none of them.
- What the level asks for [O data]: two camera trigger volumes ride the yacht. 1799 (rear deck) {2 1422.25}; 1798
  (cabin, from ~150 before the door) {2 948.17}, {0x19 (0, 0, −94.82)}, {0x1A (0, 0, −94.82)}. So the original brings the
  camera in to 948 and its pivot down 95 in the cabin. Wine (`walk1.txt`, `walkout1.txt`): deck distance 1422.3, camera
  435..530 over her root, pitch +1.5..−3.5°; cabin 948.2, pivot − root 347..365, camera 420..495 over her root, pitch
  −4.5..−8°, the view on the camera-to-pivot line (−7.35° / −7.37°), the pivot easing over ~0.6 s both ways.
- Fault 1, chapter start: the camera ended 28..80 over her feet, looking up 27..32°, 790..855 away, and stayed while she
  stood (`--chapter 1`, with or without the cutscene). Cause, measured with a print in the clearance (tick 15, 16, 18;
  with the cutscene tick 5043): the pivot clearance's ray up from her root (`col_.raycast`, two-sided) met the deck
  she stands on, yacht 998 face 682, at t = 0.00 (ground z == root z: no lag between the deck and her; the ray starts
  on the face) on most ticks; and on the first ticks after she is placed her hips (bone 1) are 265 / 250 / 188 under
  her root, the pose still blending out of the tread-water pose she was placed from, so the second ray, hips to pivot,
  met the deck from below: pivot 28 under her feet for a tick, the distance state 1266 → 39, the angles read back
  from there. Fix: both rays count only faces met from the front, as tru.exe's ray query does (0x5EA050
  Camera_PivotClearance → 0x493330 COLLIDE_RayQuery → 0x461640 COLLIDE_SegmentTriangleOneSided [O terrain; I objects]).
  After: 468.8 over her root, pitch −0.5°, 1422.3.
- Fault 2, cabin: the look point was lowered twice (`look = target + lookAdd` with the pivot's 0x19 already in
  `target`): view 5.6° under the pivot line, 4° of it in the one tick the volume was entered, and −45..−62° (the floor)
  with the camera pulled in by a mouse turn. tru.exe adds each offset to its own tracker's lagged point where the
  point is read (0x607F50 CameraTracker_GetPoint; Wine: focus tracker z == look tracker z, pivot = it − 94.82) and blends
  a changed offset (0x608280 CameraTracker_SetOffset restarts the blend clock +0x250). Fix: the offsets leave the lagged
  goal and are added after the lag, blending over 0.5 s [I: the tracker blend time; Wine ~0.6 s]. After: cabin 948.2,
  pivot − root 365.7, camera 484 over her root, view pitch = pivot line = −7.2°, level through a mouse turn.
- Fault 3, a camera turned to face her in the cabin is pulled in to 51..66 of the pivot and Lara filled the view.
  tru.exe pulls in to 105..125 there (`spin1.txt`) and does not draw her: Wine, 40 screenshots with the camera placed
  by memory writes: behind her head not drawn nearer than 115..116, at her back 93..97 not drawn / 129 drawn, over her
  head 51..52 not drawn / 62..71 drawn. Fix: `World::cameraHidesLara` (within 120 of the line from her root to 430 up
  it [I: the shape fitted to those samples; tru.exe's code not located]); ou-game then draws neither her nor her
  weapons, her shadow stays.
- Fault 4, the placement pose: the chapter starts her in the sea and its script puts her on the stern 12 ticks later
  (instance 26 on Lara, `World::tick`'s `takeTeleport`); her pose was blended from the tread-water one she left in, so for
  the first ticks her hips were 265 / 250 / 188 under her feet, under the deck (behind the chapter title's black fade,
  so never seen; it fed fault 1). The other
  placements (`respawn`, a level start) already reset the pose; this one now does too (`updatePose(dt, placed)`).
- Original behaviour changed on purpose, the camera assist: a camera turned to face her where she stands at the helm
  block stays there in tru.exe until she moves (`walkout1.txt`: distance 106.6 against the volume's 948.2 a minute
  later, Lara not drawn all the while). Ours by default (config `game.camera` `assisted`; `original` and
  `--camera-rule original` keep tru.exe's rule, and so do scripted runs unless told): on foot, a camera the collider
  holds under 300 and not behind her turns round her toward her back and the rest pitch, from 1 s after the last look
  input while she stands (or crouches) with both sticks at rest and no weapon out, eased; in the cabin it is behind her
  at 948.2 after 2.2 s, no step over 0.05 rad or 100 units a tick. Only if a swept sphere gets at least 100 further
  behind her than the camera is now, once per rest, ended by any input or by the collider swinging it back: across the
  cabin's aisle (wall in front at 185.7, wall behind) it stays put (`StreamReal.CameraAssistLeavesABlockedCameraAlone`;
  without that check it changed direction 20 times against the collider). Off in every other camera mode and state
  (measured identical traces: ledge, pole, swimming, ladder, rope, bike, weapons out; docs/GAMEPLAY.md "Camera").
  Scripted runs default to `original`: their sticks are camera-relative (the first version of the assist changed
  `game_selftest_kraken_kill` and `game_replay_baldrs_plates_gate`).
- Not a difference after all: "ours pulls in to 51..66, tru.exe to 105..125". What stops the camera is the same thing in
  both, the helm block: one solid box of the yacht's collision (ms_uo_yacht box id 5, 314 x 1359 x 848, the steps and
  the helm platform in one), faces 614 / 615, which is also what stops her at the steps. Ours was measured with her
  pressed against it (pivot 74 from the face, less the collider's 13.9 radius), tru.exe's `spin1.txt` with her ~55
  further back (root x 9584..9586 against 9530 pressed, `steps1.txt`). The camera is at the largest clear distance on
  its line in both.
- Not ours to fix: she cannot climb the steps to the helm (tru.exe blocks her at the same place, `steps1.txt`,
  `steps2.txt`: that box).
- Open: `--level` / `--spawn` starts drop her ~480 onto the settling yacht and leave the camera looking down 21°
  (deck) or 60..70° (under the cabin roof) until she runs or, with the assist, until it has turned back [harness path;
  the chapter start does not]. With the assist off a camera pulled in keeps the pitch it was read back with.
- Test: `StreamReal.CameraInTheYachtCabin` (chapter start with the hips check, the walk in, a turn, tru.exe's rule
  holding it there, the walk out, in again and the assist; `StreamReal.CameraAssistLeavesABlockedCameraAlone`; the first fails on 0.74.0 at "deck tick 0": camera 36 over her root,
  view +32.4°).
- Status · Origin: Fixed (agent/YachtCabinCam) · pre-existing.

**OU-CMB-003 Shark aggression**
- Repro: l2_cliffclimb, into the sea and tread (`w2/WineMeasure/ours/tread_*`): ours bit within ~7 s and every 1.5..3 s.
- Expected [O Wine 2026-11-19, `tools/wine-ref/sessions/l2_cliffclimb_sharks.sh`, traces `w2/SharkAi6/s1`, `s2`]:
  treading 300 s at the yacht and 300 s in open water: 0 bites; the sharks see her (sense flags 0x80F7) but run
  EnemyBehavior_Search, never Close / Circle. Close (vftable 0x856B3C), Circle (0x6298C0 EnemyBehavior_Circle::CanRun) and CloseCombat (0x6391F0 EnemyBehavior_CloseCombat_CanRun) need her
  reachable: 0x660640 Enemy_IsTargetReachable → 0x64A5B0 Enemy_SwimSpaceNearestPointInReach takes the nearest point of the shark's NavPower 3D space (AI +0x5030, bfx Mover3D from
  node +0x154, 0x637B20 Enemy_CreateNavSpaceMover3D) within enemy data +0x84 (948.2) across / +0x88 (395.1) up-down. That space's top: shark origins
  never above 892.2 under the sea volume's top; pinned 500 under she is engaged, treading down to 494 under not. In
  reach (dive, pinned 500..1100 under): Close 2.0..5.6 s / Circle median 7.0 s at 4164, a pass per 14 s per shark, 6
  bites of 200 in 232 s by two sharks (0.78 / min each, first 13..26 s); every pass within 370 bit. No guard zones.
- Fix (76cc040): `Enemy::reachable` / `kSwimCeiling` (out of reach she counts as unseen), sharks swim no higher than
  that top; Chase = a pass of the combat record's +4..+8 counts (0x6108A0 EnemyBehavior_CloseCombat_RollSlot), then `Mode::Circle`; bite 200 from node
  +0xC4 record +0x50; speed 1780 / circle 1492 measured. [I] calibrated: kPassBite 6/29, circle 7..13 s (EnemyBehavior_Circle
  end condition and what makes a pass come near not decoded); ours idles where tru.exe searches.
- Test: `AiReal.CliffclimbSharksSpareATreadingLara` (treading 300 s at 64 / 64 / -380: 0 bites, 0 engaged); before: 113
  bites in 120 s, first 6.7 s. `AiReal.SharksSpawnSwimBiteAndDie`, combat / ch07 self-tests, `ctest -L protected` pass.
- Follow-up (agent/EnemySpawn7, batch 7):
  - Presence [O]: shark 4023 (and 4024-4032) is a dormant intro (+0x72 & 0x80); 0x5C2360 Unit_IntroduceInstancesAtLoad skips +0x72 & 0x82 at the
    unit load and a script's Birth introduces it. The game already obeyed it (World → `script::Runtime::born`); the
    bare `ai::Enemies` the AiReal tests use spawned every dormant intro (31 units, e.g. all l1_ship_exterior mercs), so
    the 1.47 / min came from a three-shark harness. Now dormant intros wait for `birth()` there too;
    `AiReal.SharksSpawnSwimBiteAndDie` asserts the l2_cliffclimb load set {4020, 4021, 4022} (Wine list) and l1_seafloor /
    l7_arctic_sea 3 placed. The only other load-time skip, an intro dependency list (+0x80 / +0x84, 0x5BD500 Intro_BuildDependencyList / 0x5BD650 Intro_ResolveDependencies /
    0x5B43E0 Intro_IsWaitingOnDependencies), occurs once (l4_pool 5607, not an enemy).
  - Passes [O]: EnemyBehavior_CloseCombat 0x6108A0 EnemyBehavior_CloseCombat_RollSlot rolls slots of combat record +4 .. +8 counts (2 .. 4 s) and gives each
    to its Circle or its Sidestep child by record bytes +0xC / +0xD (50 / 50; rand % 101); a shark's non-Circle slots are
    passes [I: no sidestep]. Replaces the fitted 7 .. 13 s circling (Circle's own timer, record +0xBC / +0xBE, is 0).
  - Bite range [O Wine, s2 traces]: origin to origin, bites at 196 .. 405 (shark 0 .. 172 under her): 370 / 405 replace
    the flyer centre-to-head range, so 800 / 950 under now bite as in tru.exe (before only ~1100 under could); 500 under
    cannot (shark origin 392+ under hers), as tru.exe's 28 s there.
  - Measured (twelve rolls, 300 s each at 800 / 950 / 1100 under): 0.98 bites / min per engaged shark (tru.exe 0.78;
    6 bites, 95 % band 0.3 .. 1.6), a pass per 11.6 s (14), first bite median 36.2 s (13 .. 26), Circle median 4 .. 6 s
    (7.0). Test bounds 0.5 .. 1.1 / min, 10 .. 18 s per pass, first-bite median 8 .. 45 s.
  - Still [I]: kPassBite 6 / 29 (how near tru.exe's Close path comes is a NavPower 3D move, not decoded); non-biting passes
    swim by at 580 (the nearest measured); out of reach ours idles where tru.exe searches; tru.exe's short Search phases
    between passes are not modelled (our Circle runs shorter, passes slightly more often).
- Status · Origin: Fixed-verified (0.54.0, 76cc040; presence and pass timing 0.55.0, merge a57583f) · pre-existing.

### Lara's controller and traversal (OU-PLY)

**OU-PLY-001 Beam-walk entry into "about to fall" undecoded**
- Repro: l3_chapel beam 1031, Forward + Left held (REFERENCE_COMPARISON "Unmeasured", M10).
- Expected: tru.exe kind-1000 chart conditions (not decoded); controller 0x742330 BalanceController_Enter / 0x742770 BalanceController_Update and fall query 0x76D4D0 PSCAF_BeamFallSearchLedge_Update
  decoded [O] (ROADMAP L48, GAMEPLAY.md L1583).
- Actual: ours enters after 45 frames of stick across [I]; lean spring and catch ledge test [I].
- Fix: decode the kind-1000 conditions (chart transitions into the about-to-fall state), then Wine-measure M10.
- Test: `BeamOffBalanceCounterStickRecovers`, `BeamUnbalanceAndWobble` (AUDIT_A L130). Status · Origin: Open · pre-existing.

**OU-PLY-002 Wall-hug corners reconstructed** — corner trigger point and angle source (lookahead 0x74BCF0 Ledge_WallHugShelfLookahead), stand-off
88.496, MoveDir mapping [I] (ROADMAP L75, GAMEPLAY.md L2608-2650). Fix: decode 0x74BCF0's result use. Status · Origin:
Open · pre-existing.

**OU-PLY-003 No climb out of water onto a shelf**
- Expected (chart): `swim_climbout_to_wallhug` (887) onto a shelf when the clearance result is 657 (S237 T1110, conds
  0x262 = 610, stick pushed / not back, 0x28A = 657; +0xEDC = 8 from 0x76D270 Player_ComputeMarkupAttachFrame → 0x76D010 PlayerChart_MarkupAttachInit → 0x74E290 Player_ComputeHangClearanceClass → 0x74E160 Player_HangShelfClearanceTest when
  0x74BB50 Ledge_JunctionShelfTest == 1) [O chart, decomp]; GAMEPLAY.md "Climb out onto a wall-hug shelf".
- agent/ShelfOut9 (0.58.0) added it at the nearest ledge point where `shelfAt` holds (test `SwimClimbOutOntoShelf`,
  l2_cliffclimb ledge 936 seg 0, the only shelf over open water in our survey besides 936 seg 9 / l7_arctic_sea 2073).
- Wine 2026-11-20 (agent/WineCheck10; `w2/WineCheck10/a/shelf180.txt`, `c/swim1.txt`, `c/swim2.txt`, `d/a30..a110.txt`;
  treading 180 out from 936 seg 0, facing it, Forward held, `ref rec` with `PDX=EDC`): tru.exe does **not** climb into
  the hug there. From 30 / 50 / 64 / 72 along (the notch is 48..80) it attaches at **79.0** along (63 out), from 90 at
  93.9, from 110 at 109.1: no target inside the notch. Clearance +0xEDC = **2** every time (0x74E290: the box ray at 252
  missed within 139, so 0x74E160 and its shelf test never ran; our geometry agrees at 79: the wall at 252 lies ~142 in),
  and the chart plays `swim_climbout_A` → `_B` → `_C` (890 → 889 → 888): heading square to the ledge, hang 61..63 out,
  root 62 in from the line at its height after _C, still facing the wall, then on inland.
- Fix (agent/WineCheck10): the wall-hug climb-out (`tryClimbOutToWallHug`, its test) removed; `Player::tryClimbOutToLedge`
  plays `_A / _B / _C` onto a ledge 90+ over her root (player data +0x138 = 90 selects 891 under it) with the Wine
  geometry (hang placed so _C ends 62 in). [I]: the query's reach (250; tru.exe attached from 214), the 500 upper bound,
  the reference points of the 90 test, one _B cycle (cond 0xDA), _A's linear carry and the phase timing (ours 0.10 /
  0.07 / 1.36 s, tru.exe ~0.22 / ~0.15 / ~1.5 s). Test `GameReal.SwimClimbOutOntoHigherLedge` (936 approached at 79).
- Open: the swim query's point rule (ours the nearest point; tru.exe skips the notch: from 64 along ours attaches at 64,
  where our collision leaves no room to stand and depenetration moves her on), and so which targets reach T1110 /
  887 at all (no direct caller of 0x76D270 Player_ComputeMarkupAttachFrame) [U].
- Status · Origin: Open (wall-hug climb-out not ported; `_A / _B / _C` added) · pre-existing.

**OU-PLY-004 No ladder side jumps or reaches**
- Expected: ladder side jumps exist (ship escape shafts, ROADMAP L89); clips in lara.drm [I].
- Actual: not done (ROADMAP L75); blocks OU-PZL-005 / ch06 escape shafts.
- Fix: decode the ladder states' side-jump transitions (chart) and add them in `src/game/Traverse.cpp`.
- Status · Origin: Open · pre-existing.

**OU-PLY-005 Ledge-aim reach / running jump** — tru.exe switches from straight rush to re-aimed arc at 614..649, ours
at 634..719 (REFERENCE_COMPARISON M13, Differences #3); the 1233 box limit is [O] but its mechanism [I]
(GAMEPLAY.md L2567). Files `Player::aimGroundJump`. Test `RunningJumpReachAndRush`. Status · Origin: Open · pre-existing.

**OU-PLY-006 Low-obstacle detection distance unknown**
- Actual: candidates accepted within `radius + 40` (`radius + 120` after a jump) — `// [U] query 96's reach`
  (`Player.cpp:1088`, `:1159`); clearance test 0's first segment not applied [U: frame] (GAMEPLAY.md L194, `Player.cpp:1062`).
- Fix: decode query 96's reach record (property 0x21D, objdata +0x116B0) or Wine-measure hurdle onset distances on
  l2_cliffclimb step 941. Test `CliffclimbObstaclesAndLedgeGrabs`. Status · Origin: Open · pre-existing.

**OU-PLY-007 Pole fling lands 79 past the edge** — tru.exe aims the fling at the ledge's own point: the launch (35.87,
74.1) a frame from (2850.33, -416.17) solves 0x73EDC0 Player_ReaimJumpToTarget's v = (target - pos - g t^2/2) / t for l3_main_hall ledge 946's
point (3678.41, -230.93) at t = 23.09 frames to 0.2 units; she touches down 3.3 short the tick before the floor and
rests on the line, 3678.41 (`polefid2/mhsw.txt`, REFERENCE_COMPARISON M07 / Differences #5). Fix (`agent/Drop9`):
`Player::poleFling` aims at the ledge point at its floor's height (moved in to where our collision top begins, 1 unit
at 946 [I]) and State::Jump lands her there when the flight time runs out (`flight`, `climbTo`): x 2095.6 against the
line 2094.6, floor 1708.6, still on the platform 30 ticks later. Remaining: our flight time is the [I] 23.5 frames
(tru.exe's solve 23.09), so the landing tick is one later. Test `GameReal.MainHallPoleFlingLandsOnPlatform`.
Status · Origin: Fixed-verified · pre-existing.

**OU-PLY-008 Running safety drop lacks overshoot** — tru.exe's run states (S63 / S65 / S57 / S58 / S61) go on
`PSCCF_IsFalling` to S11 (T88; S59 -> S13 by T91), a state with no request whose T90 / T92 loop while the state time
(cond 0x14) is under 3 frames, ahead of T114 and the fall T89 [O-data]: 0.10 s on at her speed, feet at the top's
height, then the attach S542 blends her from where she is onto the clip's start linearly in 10 ticks (Wine, l4_temple
ledge 1155: 12.6 -> 121.4 past the line from a run start, 27.6 -> 182.6 sprinting, walking no hold, 2.5 past;
`gameplaygoal/inputrules/wine2.txt`, `w2/Drop9/s1` by `tools/wine-ref/sessions/l4_temple_safety_drop.sh`; the old
"82" was not the root's overshoot). Fix (`agent/Drop9`): `Player::groundMove` holds State::Run 3 / 30 s over an edge
the safety drop takes (`PlayerState::runOffHold`, saved), `dropToHang(..., blend)` blends 10 / 60 s:
`GameReal.TempleSafetyDropOffThePlatform` 10.1 -> 116.5 past the line at her full run, walking 5.8, blend 10 ticks.
Remaining [I]: tru.exe holds a plain run-off without a ledge too (S11 before T89), ours does not; after the blend tru.exe
moves her to the hang linearly in 24 ticks (her root (−157, −481), heading +π), ours plays `drop_to_ledgeb`'s root
motion (same end, different path). Test self-test `safety_drop`. Status · Origin: Fixed-verified · pre-existing.

**OU-PLY-009 Chimney reach / standoff** — tru.exe takes walls 24..35 nearer and holds 119..131 out of the face, ours 110
(third hold 30 high) (REFERENCE_COMPARISON Differences #10, `WallJump.cpp:43`). Test
`GameReal.JunglehubChimneyJumpClimbsColumns`. Status · Origin: Open · pre-existing.

**OU-PLY-010 Unported moves** — free hang `ledgeu_*` (decoded, not ported, ROADMAP L90), `bbeam_drop_*` with a ledge / stick back, beam sprint (measured 683 units/s, Wine) and the beam jumps
(ROADMAP L48, GAMEPLAY.md L1590, L4412), pole-to-perch / pole-to-ledge (`hpole_para_to_perch`), vaults over / down,
bad-attach of poles (ladders, pillars and perches done 2026-12), wrestle clips of poles, ladders, pillars, free-climb wrestle (ROADMAP L72). Status · Origin: Open · pre-existing.

**OU-PLY-011 Saving grab recovered by Jump** — AUDIT_A L65 (incorrect at v0.41.0); now Interact:
`Player.cpp:2557` `b.interact.buffered()` → `ledgeb_bad_attach_recover` (ROADMAP L85, tests `Game.SavingGrab*`,
`GameReal.SavingGrabClips`). Interact recover not yet Wine-traced. Status · Origin: Fixed-verified · pre-existing.

**OU-PLY-012 No depenetration pass** — "an already-touching contact being left is ignored; query mask 0xFF"
(GAMEPLAY.md L4426).
- Repro result (a80bdb8): **Reproduced for an idle Lara.** l3_main_bedroom, the wall in front of the `ledge.json`
  spawn: running into it (`wall_contact.json`, yaw −90) stops her root at y −4385.4. Spawned 35 units past that face
  (`--spawn`-style scenario `pen_stand_35.json`, `[-8470, -4420, 244, 90]`) and left alone for 1.5 s she stays at
  y −4420.0 (moved 0.0). Moving resolves it: running away (`pen_out_35`, `pen_out_75` at −4460) leaves freely
  (1598 / 1465 horizontal), running further in (`pen_in_35`) ends at the face y −4385.4 (moved 37 the other way). No
  in-play stuck case was found; the risk is placements (respawns, loads, moved platforms) that start her inside.
- tru.exe (Wine, 2026-11-19, agent Depen6; traces `re-baseline/Depen6/`): after a new game, `ref tpv` holding her
  3..15 ms at x 1152 (ours −8470), y −4076 / −4087 / −4107 / −4127 / −4152 / −4182 (10..116 past the y −4066.2 where a
  walk into this wall stops her in tru.exe's frame = ours + (9622, 333, −2977)): the next frame she is at
  y −4065.6 / −4064.5 / −4062.5 / −4062.0 / −4064.3 / −4065.3, x unchanged — pushed out along the wall normal, fully, in
  one frame, at every depth (even with the root past the face plane); afterwards a sub-unit creep. A 600 ms hold
  inside instead throws her ~4000 units (harness artefact: re-embedding every frame). The code is not decoded
  (her proxy, instance +0x288, created by 0x7018E0 PlayerProxy_Create / 0x494E60 Player_CreateProxyBody, is a physics body) [U].
- Fix (96d30d4): `CollisionMesh::overlapCapsule` + `Player::depenetrate`: the deepest overlapping terrain wall face
  pushes the capsule out by depth + 1 along its horizontal normal, up to 4 passes, in one tick. It runs once, on the
  tick after a placement (`Player::spawn` / `restore`: spawns, loads, restores, teleports) in ground states.
  Tests: `GameReal.EmbeddedLaraIsPushedOutOfTheWall` (35 and 75 past the y −4385.4 contact: at it after 1 tick, x
  unchanged, Idle 1.5 s), `Game.EmbeddedCapsuleIsPushedOutInOneTick` (synthetic wall and corner, a 0.3 touch left
  alone, the run into the wall unchanged), `Collision.CapsuleOverlaps`. Tests that put her at an object's origin
  inside its wall and relied on staying there now stand her where she can be: the l3_chapel switches 4819 / 4822
  (`test_gates` `placeToUse`, `test_save` `placeToUse`: origin, else the first side 100 out where she still engages
  it once settled) and receptacle spots (`engageSpotsIn` drops floor points whose standing capsule is inside a terrain
  wall: l5_valgrind cog 7312's nearest socket spots were ~73 units in).
- Left open: tru.exe does it every frame. Tried per tick in `groundMove`: 9 scenarios broke because our own [I] moves
  end inside our collision — the ch01 roll's stand-up under the leaning beam (`under_the_beams`), ch03's switch
  stand point 76 units into the gear room's wall (`down_to_the_lower_hall`), the chapel switch 4819's origin 24 inside
  its wall (`StreamReal.UberStateSaveLoad`), a running landing 34 into a ch06 wall, a rune block (dynamic) pushing every
  tick. Also not like tru.exe: a capsule whose axis passed through the face stays (tru.exe still came out on her side
  from 38 past the face plane), and air / hang / swim states have none. Our walk contact at this wall is 14 units short
  of tru.exe's (y −4385.4 vs −4399.2 in our frame).
- Batch 7 (agent/TickDepen7, on int/batch7): the moves that ended inside our collision were mostly `Player::slide`'s.
  (1) 1158366: a face the sweep touched or overlapped at t = 0 that the move does not close on (tangent / leaving) made
  slide() apply the whole move past every face ahead — brushing one wall walked her through the next (l2_puzzleroom shelf
  476 is 157.2 wide, her capsule 158). Sweep flag `kSweepSkipLeaving`. (2) f5c5eed: tru.exe's segment-triangle test
  0x461640 COLLIDE_SegmentTriangleOneSided is one-sided [O] (hit only when -dot(dir, (v1-v0)x(v2-v0)) > 1.19e-5; serves BIH queries 0x462FA0 CollisionMesh_QuerySegmentBIH / 0x46C450 BIH_SegmentQuery,
  0x46C450 <- 0x4E8FC0 Terrain_RayCast <- the player-code ray 0x493330 COLLIDE_RayQuery; whether her proxy's contacts use it is [U]); Lara's ground sweep
  is one-sided (`kSweepOneSided`) and the push-out only uses faces whose front her axis is on. The ch01 roll under the
  leaning beam passes the beam's faces 965 / 966 / 907 from behind, as the walkthrough plays it. (3) 91405ad: push-out on
  every ground tick (placed_ removed); the roll's end follows chart S7 (T250 low ceiling -> crouch, T253 Crouch + stick ->
  Crouch_Front), so it crawls out from under the beam. GameReal.PuzzleRoomWallHug starts clear of the 293.5-high overhang.
  Tests: Collision.SweepSkipsFacesItLeaves, Collision.OneSidedSweepPassesFacesFromBehind,
  Game.RollEndsCrouchedUnderALowCeiling. Scenario results on the merged tree: ch01_bedroom_ring_door,
  ch01_ring_door_walk_through, kraken_kill, ch06_second_shaft_valves (with CamZones7's rotated stick; its route lands on
  grate 1245 and air-attaches to hold 212 without passing through object 1245), chapel 4819 / UberStateSaveLoad,
  GameReal.PuzzleRoomWallHug pass; `-L protected` 41/41.
- Sidedness, Wine (batch 8, 2026-11-19, prologue frame = ours + (9622, 333, −2977); traces in
  openunderworld-work/w2/TickDepen7/{behind,front,behind2,behind3}.txt): l3_main_bedroom wall face 236 (plane x −10672,
  facing −x, nothing behind it, floor 1593 / 1605 both sides). Walking −x into it from 220 behind, tru.exe lets her
  through: no stop at the plane; as her axis passes it she jumps 91 in one sample to 79 in front of it (−1041.9 →
  −1133.3 tru x; plane −1051) and walks on. From the front she stops 68 short of it. Face 112 / 113 from behind: the
  same jump through (−1022.2 → −1102.9, plane −1018). A third try (face 176, −y) stopped 106 short of the plane with
  no other terrain face there (an object, [U]). So her wall contacts against terrain are one-sided and the per-frame
  push-out works from the front only — what f5c5eed / 91405ad do [O-runtime]. The routine her proxy uses is still [U]
  (0x4ECBB0 PhysBody_PointContact_guess, a body-point contact via 0x46C450 BIH_SegmentQuery, also one-sided, is a candidate).
- Slide-only (1158366 on the merged tree, without f5c5eed / 91405ad; build wt-TickDepen7s): 7 of 516 fail
  (Collision.SweepSkipsFacesItLeaves as committed in C1, GameReal.PuzzleRoomWallHug, StreamReal.SaveContinuesBitIdentically
  timeout, ch01_bedroom_ring_door, ch01_ring_door_walk_through, ch03_gear_room_east / _west) and protected_collision:
  the three commits only stand together.
- ch03 gear rooms (fixed): switch stand point. tru.exe's engagement start 0x704730 Engagement_StartSwitchUse -> 0x6F4740 Engagement_ComputeStandPoint targets the point of
  the switch's collision shapes nearest her (0x4DF090 CollisionShape_NearestPoint per shape type; box 0x46AE20 Collision_BoxClosestPoint) with the shape's normal there made
  horizontal. Wine at switch 4525 (`ma_ei_wall_switch_electric`, useDistance 135): she ends 174.0 out of its origin
  along +X, 3.0 aside; our old rule (135 out of the origin) put her 39 short. `World::useSwitchClip` now stands her
  useDistance out of the nearest point of the switch's solid boxes along that face's normal (179.4 / 1.6 at 4525; [I]
  the distance). Switch 57 / 55 (`ms_ei_switch_oneway_wall`) stand on a 2282-high pedestal; the old point (135 from the
  origin) was inside the pedestal, the new one is 249.5 out, beside a post (x −12941..−12893) that pushes her 48 west.
  ch03_gear_room_east passes unchanged; ch03_gear_room_west's `go` from there to the lower hall ran through that post:
  it now goes round its south end and joins the old line (waypoints only; expectations unchanged).
  GameReal.LaraPlaysInteractionClips pins 4525 to the Wine numbers (±6 / ±3).
- SaveContinuesBitIdentically case 9 (setup changed): she walks roped on the drained goo's floor of l4_pool; −y she
  meets the back of face 5096 (normal (−0.48, −0.79, −0.38)) at y −554 and, past it, the 64° slope at y −540, which
  stumbles her off the rope (Land), so she is not in GrappleSwing at the save. The old setup relied on the double-sided
  sweep stopping her at 5096's back. She now walks +y, where the floor is level for 700 units.
- Survey (2026-11-19): of 427 802 terrain wall faces (>= 100 sq units) 244 933 have nothing within 300 behind them and
  37 712 have a floor 150 behind at body height (walk-through from behind, as tru.exe at face 236; mostly level shells:
  l1_seafloor 4 022, l1_kraken_room 2 892, l7_arctic_sea 2 757, l4_ballcourt 2 693). Open: deep placements behind a face
  (Wine: out from 38 past the plane), air / hang / swim push-out, the walk contact (tru.exe stops her root 66.2 / 68
  from the face, under the proxy radius 79.01), our raycast is double-sided where 0x493330 COLLIDE_RayQuery is not, the switch stand
  distance (5.4 off at 4525).
- Status · Origin: Fixed-verified (0.56.0, merge 3bf7288: 1158366, f5c5eed, 91405ad + stand point / tests) · pre-existing.

**OU-PLY-013 Slope-slide upper bound** (docs/re/VERIFICATION.md V002, medium confidence)
- tru.exe: the ground check 0x5DCE20 Instance_GroundCheck reads only player data +0x100E (52°; cos read at 0x5DD3BA (in Instance_GroundCheck) / 0x5DD4F4 /
  0x5DD578). It flags a slide face when cos52 < nz < 1.
- The 28° value (+0x100C) is read only by the slide controller 0x73FF50 Player_SlideAlignAnimTarget_guess (0x740036 (in PlayerSC_Slide_Update)), 0x71B550 (in Player_InitOnSpawn) and 0x720170 (in Player_HandleMessage).
- OU: `floorKind` (`Player.cpp:394`) also requires nz <= cos 28°, so a slide-flagged face flatter than 28° is
  standable in OU but a slide in the original.
- Fix: move the 28° test into the slide controller as tru.exe does; test with a synthetic 20° slide face.
- Status · Origin: Open · pre-existing.

**OU-PLY-014 Ledge wall-side limit for fast arcs** (VERIFICATION.md V042)
- tru.exe 0x6FC6B0 Markup_TestApproachSide compares a 2-D dot (0x4898E0 Vector_Dot2D) with 0.2618. It loosens the limit to 0.5236 when the velocity at
  `[edi+0x80]` is longer than 3.1605 per frame (0x6FCAD2-0x6FCAE4).
- OU `wallSide` (`Player.cpp:1526-1530`) always uses 0.2618.
- Which object +0x80 belongs to is unresolved [U].
- Status · Origin: Open · pre-existing.

**OU-PLY-015 Land state on a dropping deck** (PlatformCam-2, 2026-11-16)
- Repro: chapter 2 start, 15 s idle on the yacht deck (tru.exe waves); test `StreamReal.CameraRidesTheYachtDeck`.
- Actual: ours enters State::Land once as the deck drops (bone 108 drops 60 for 0.7 s; pivot−root dips to 426).
- tru.exe (Wine deck traces): stays in one chart state (rq 46) for all 15 s.
- Cause: at 6.5 s a script object spawned, so `syncObjects` rebuilt every collider at its intro frame before her
  player step. The heaving deck's collider stood at its intro height for that step; her ground probe found nothing and
  she fell for one tick, then landed (`World::tick` → `syncObjects`, then `Player::tick`, then `tickObjects` poses them).
- Fix (agent/DeckCam6): after a rebuild in a running world (`ticks_ > 0`) `syncObjects` poses the colliders and uber
  models where their objects are, as it already did for a restored world. tru.exe has no such global rebuild: each
  instance's collision follows its own segment matrices. Test: `StreamReal.CameraRidesTheYachtDeck` asserts State::Idle
  on every tick for 15 s and pivot − root ≥ 446.6 (now 458.6 constant, was dipping to 425.7).
- Status · Origin: Fixed-verified (0.54.0, merge bccdaa7) · pre-existing.

**OU-PLY-016 Push / pull MustDetach releases on more than distance** (VERIFICATION.md V056, batch 10)
- Decoded (batch 11, 0x73F900 PlayerSC_PushPull_MustDetach asm and decomp): the tests are on the PushPull proxy body `[0xFAE504 g_PushPullProxyBody]`, not on a
  distance. Its velocity at the grip anchor (`0xFAE530 g_PushPullGripAnchor` through 0x4D8EA0 PhysBody_LocalToWorldPoint, then 0x4D8F70 PhysBody_GetPointVelocity: v + w x r) releases her when
  its level part exceeds player data `+0xCA0` = **63.21** (0x73F97B (in PlayerSC_PushPull_MustDetach)) or its z part exceeds `+0xCA4` = **15.80**
  (upward only, 0x73F9C3); its angular velocity (0x4D8E70 PhysBody_GetAngularVelocity) when longer than `+0xCB4` = **0.3** (0x73F9EE); each of
  these only while the gripped instance's object flag bit 21 is clear. Then, always: of the gripped instance's three
  axes the one most parallel to her axis (abs dot, 0x435090 MATH_Fabs) is signed toward it and dotted with her other two axes;
  the first beyond sin `+0xCB0` = **25°** releases, the second beyond sin `+0xCA8` = **10°** when negative or sin
  `+0xCAC` = **25°** when positive (0x73FCD1..0x73FD95). Values from lara.drm player data (every outfit).
- OU (`World::pushUberHandle`, `src/game/Objects.cpp:1155`, `kPushDetachLevel` / `kPushDetachHeight` in Game.hpp)
  compares her grip point's distance from her with `+0xCA0` / `+0xCA4`: a stand-in, now labelled [I] in both comments.
  No behaviour change: ours has no proxy body (the push drives the object's joint directly, docs/GAMEPLAY.md "Push and
  pull objects"), so the proxy's velocity and tilt do not exist to test. [U] the velocity units (taken per 30 Hz
  frame) and which of her axes are compared; a pushed block in tru.exe never reaches 63.21 a frame, so in the cases
  measured the release is the tilt / spin of a block falling off an edge, which ours approximates by the distance.
- Status · Origin: Open (decoded) · pre-existing.

**OU-PLY-024 Push block let go after a moment** (user hand test of 0.64.0, batch 14)
- Found by loading the user's own autosave (prologue, l3_bedroom_hall): the chest 4363 stood tilted (hinge -0.08) with its three-axis
  joint at z +20.3 over its resting height. The grab (obj_block_grab, 0.83 s) and the first tick of the push let it fall to the floor;
  `World::pushUberHandle` measured the body's distance from her grip point and let go on a height gap of more than 15.8 either way, so
  she released (obj_block_release) at once, took the key again and let go again while Interact stayed down.
- tru.exe 0x73F9C3 (in PlayerSC_PushPull_MustDetach) tests the grip anchor's z speed against +0xCA4 = 15.80 **upward only** (OU-PLY-016): a body falling under her hands does
  not release her. Ours now counts only the body getting away upward (`-d.z`); the level distance (63.21) is unchanged. [I] the stand-in
  is still a distance, not the proxy's velocity.
- Not found: how the chest came to rest raised in the user's session (the same pushes from a fresh start, ~60 runs in every direction, and a
  save / load in between never leave it raised); it is data in the user's save, not in the repo.
- Test `GameReal.GrippedChestSettlingDownDoesNotLetGo`: Interact held grips and pushes the chest, with its joint raised 25 as she grips it she stays in
  the grip and pushes it; Interact let go lets go. Status · Origin: Fixed · pre-existing.

**OU-PLY-017 Jump-to-target solver without lead or cap** (VERIFICATION.md V094, batch 10)
- tru.exe 0x73EDC0 Player_ReaimJumpToTarget runs every frame of an aimed flight (from the flight tick 0x752410 PlayerChart_AirborneUpdate with the time left, player
  `+0x77C`; target markup `+0xA64` / `+0xA68`): target = the markup point (0x5C9310 Markup_GetPoint) + t x the velocity of its owner
  there (0x6EC930 Markup_GetOwnerPointVelocity) − her offset `+0xA50`; v ← v + (target − (pos + v t + ½ g t²)) / t (0x73EF16..0x73EF91), only while
  |v|² is under the limit², the result clamped to it (0x73EFA0..0x73EFD6). The limit is the jump query's `+0xD4`
  when positive, else player data `+0xC10`: every one of lara.drm's 106 query records has `+0xD4` = −1, `+0xC10` =
  **18963.34** a frame, so the clamp never bites (decoded batch 11).
- The jump query's markup sweep 0x70F300 JumpQuery_TestArcMarkup meets a markup with an owner in the owner's frame: the candidate segment's
  velocity (0x5D75B0 Instance_GetSegmentPointVelocity, per frame; skipped above 500) comes off the arc's velocity and, x the query's `+0xD0` (0 for the
  ground jumps; 6 q7 / q8, 10 q9 / q28..q31, 14 q10, 13 q48 / q110, 8 q55), off its start (0x70F6F1..0x70F795).
- Fixed (agent/Contradict11): `Player::ledgeOnArc` tests moving markup in its frame for the aimed ground jumps
  (`JumpQuery::ownFrame`; per markup, [I] tru.exe per segment); the queries whose flight ours flies in the target's
  frame (HangJump: the rush, the standing leap, the hang jumps) keep meeting it where it is [I] (self-test
  `moving_markup` caught later with the own frame there); `aimGroundJump` keeps the target
  (`PlayerState::aimMarkup` / `aimSeg` / `aimT` / `aimSide` / `aimPerch` / `aimLeft`, saved as `controller.aim`) and
  aims at the point led by the flight time; `Player::reaimJump` re-aims every tick of State::Jump with the seconds
  left; `aimVelocity` applies the limit. [I] the time left counts down by the tick (the writer of `+0x77C` is not
  traced). Verified: `natla_platform_ride` / `ch21_platform_ride` (OU-PZL-012) take off at the Wine take-off point and
  hang on the passing stone; static targets solve as before (the re-aim keeps a ballistic arc's velocity).
- Status · Origin: Fixed (0.60.0, agent/Contradict11) · pre-existing.

**OU-PLY-018 Fall-damage threshold override** (VERIFICATION.md V069, batch 10)
- tru.exe 0x702F10 Player_ApplyFallDamage takes the thresholds from 0x702E90 FallDamage_GetThresholds, which starts from player data `+0x4C` / `+0x50` / `+0x54`
  and replaces all three by the `+0xC4` record of the jump query in effect (player `+0xA84`, 0x6F1950 Player_GetQueryProfile) when it has one
  (0x702EB4..0x702EE6). The maximum matches (OU's `t_.max` includes the relic factor 0x5D6170 Rewards_GetRelicHealthFactor, as 0x702F7C (in Player_ApplyFallDamage) does).
- Decoded (batch 11, lara.drm's 106 query records): `+0xC4` points at one of three triples: the player data's own
  1280.03 / 1817.32 / 2215.55 (q1..q4, q6, q10..q13, q19, q20, q26, q31, q37, q39..q41, q43, q45, q48, q52..q56, q68,
  q94, q95, q102, q103), **1912.14 / 2449.43 / 2847.66** (the hang side / back jumps q7 / q8 / q9, q16..q18, q21..q23,
  DICE q28..q30, poles q32..q36, q38, the fall states' q44 / q46 / q47, q51, q64, q69..q71, q98, q106) or 1343.24 /
  1817.32 / 2215.55 (q107); the other queries have none. `+0xA84` is the last query a state ran into the query block
  (+0x980; action 423's slots: mode 0x250 / 0x256 every frame, 0x251 on leaving, 0x254 on entering, 0x75EA50 PSCAF_ScheduledJumpTargetSearch_Preenter_guess /
  0x75ED40 PSCAF_ScheduledJumpTargetSearch_Update / 0x75EDF0 PSCAF_ScheduledJumpTargetSearch_Exit; the state change 0x787890 ChartAgent_ChangeState runs the entering slot 0x785AE0 ChartAgent_RunPreAnimEntryActions, then enter 0x785A30 ChartAgent_RunStateEntryActions) and stays until
  another runs.
- tru.exe under Wine (2026-11-20, l4_ballcourt start, floor −12790.5, `Contradict11-wine/ref/*.txt`): after the
  unit load `+0xA84` = 45; a fall from rest (`pole lara` +1500) keeps it (the fall enters S1032, which runs no
  query) and costs 204.8 (the player data's); with `+0xA84` written to 44 the same fall costs **0** and one of 2000
  costs **81.7** (= 1912.14 / 2449.43 / 2847.66); a standing jump sets 2 and keeps it after the landing; running sets
  56 every frame [O-runtime].
- Partly fixed (agent/Contradict11): `Health::fallHeights(query)` has the decoded triples, `Health::fall(height,
  query)` uses them, `PlayerState::jumpQuery` (saved, hashed) is set where ours runs the same query: the ground jumps
  (q2 / q43 / q1), the run (q56), the hang jumps (q7 / q8 / q9, q10) and the free leaps off a hang (q7 / q8 / q9).
  So a hang jump back or sideways that misses now lands with 1912 / 2449 / 2847 (`Combat.FallDamageHeightsOfTheJump
  QueryInEffect`). Open [U]: which state a walk-off fall enters (S1006..S1012 / S1030 run q44 on entering, S1028 /
  S1029 q45, S1032 none); ours keeps the query in effect through a fall, so a walk-off after a run lands with the
  run's (the player data's) heights. The ladder, DICE, pole and wall-hug jumps do not set theirs yet.
- Status · Origin: Partly fixed (0.60.0, agent/Contradict11) · pre-existing.

**OU-PLY-019 Switch walk-up** (user report 0.63.0: "she doesn't move to the place, she plays the animation where she is")
- tru.exe: Interact on a use record (kind 8) goes S38 T66 -> S1390, which uses the switch only once she is within the
  record's +0x44 useDistance (135) of the stand point and faces its facing within +0x48 (25 degrees); else S1392 plays
  lara.drm anim-graph node 173: 0x7389D0 EngagementAnim_SelectBestEntry_guess picks one of 20 engagement clip entries by the alignment they end at, action 231
  warps it onto the point; S1394 -> S1390 tests again; 3.5 s at most (action 1409). The use (S1413 -> S1411) slides her
  the rest over the record's +0x4C 3 frames while `obj_pull_lever` plays. The stand point is the switch's HInfo
  marker +0x34 (10) for pose type +0x30 3 (0x703B50 Engagement_ComputeSwitchUsePose_guess), not the nearest collision box [O decomp].
- Wine, l3_main_bedroom switch 4525 (lockstep chart traces, 60 Hz, `SwitchWalk13-wine/out/`): 44 away and facing: the
  use at once, a 6-tick slide; 270 out: `engagement_walk_one_step` 53 ticks; 166 out 40 degrees off: two
  `engagement_idle_turn_45` (21 + 22 ticks) then a 58-unit slide. All end at (-8507.17, -8314.97) facing 169.84
  (marker 10 to 2-3 units; the engagement block +0xE0 read live) [O-runtime].
- Fixed (agent/SwitchWalk13): `Player::approach` / `World::usePose`; the switch's use waits for her walk-up.
  `GameReal.LaraWalksUpToSwitch` (both walk-ups: first clip, use tick, end point), `GameReal.LaraPlaysInteractionClips`
  (the near case, now the marker point). [I]: a turn-only entry carries her 0.41 of the way over 9 ticks and the
  standing turns lead 5 ticks (fitted to the 166-out case); a second switch type not measured (the chapel switches did
  not engage under Wine). Since extended to every use record by its pose type (0x703B50: the rune symbols' section,
  the buttress mounts; `GameReal.RuneSymbolIsUsedThroughItsUseRecord`). Then the rewards and inserts: lara.drm's S1390
  tests its walk-up transitions (T2309 / T2307) before its by-engaged-kind ones (8 use, 5 insert, 4 pick-up, ...), and
  the insert / pick-up / use states all run settle action 1408 (0x72C8A0 Player_UpdateStowAlignTarget_guess; +0x4C -1 = over the whole clip) [O chart +
  decomp]. A reward with a kind-8 record (artifacts, shards, treasures, relic gear) now walks her up, then the pickup
  clip slides her onto the point and takes it (`GameReal.LaraWalksUpToReward`: l3_stairhall artifact 4701 from 180 out
  facing away, ends 158.0 out); an insert record walks her up before the portable goes in
  (`ProgressionReal.InsertRecordWalksHerUp`: l4_ballcourt headdress into calendar 6506). The pole holes' records have
  +0x50 set: inserted where she stands, as before and as tru.exe. Uber sections' markers come from the section model
  (the Valgrind cog wheel's niches put her at the wheel's origin before; `game_selftest_ch16_tower_base_panel`). Not
  Wine-measured: the l3_stairhall spawns near artifact 4701 put her at (-15944, 1478) every time (7 tries).
  Then the insert itself: the insert states (S1305 / S1306 / S1309) play the carried portable's insert clip and the
  portable goes in at its event 0x4D (0x716F30 Player_HandleAnimEvent -> message 0x165) [O chart + clip data]; ours plays `hosted_insert` /
  `hosted_swim_insert` from the portable's DRM with the walk-up's slide, the pole holes included (where she stands),
  and inserts at the event frame (`ProgressionReal.InsertRecordWalksHerUp`: during the clip, past frame 20). The clip
  now comes from the portable's request table [O tru.exe 0x75C790 PSCAF_ResolveIKTargetBone_PreEnter + data]: the state's property 213 key (3 pick up, 6
  insert, 7 insert high, 8 remove) in portable data +0x1C (swimming +0x24) gives its animation pattern; the sceptre
  weight inserts with `hosted_insert_sceptor`, and a record marker more than 553.09 above her feet (0x738E80 PlayerSC_CondStowTargetAboveHeight_guess) plays the
  poles' `hosted_insert_high` (S1306; a stowed key there: no insert); leaving the insert state early still inserts
  (action 1403's Exit). There is no height blend between insert clips: 0x76CE90 Player_UpdateStowTargetHeightBlend_guess is the pick-up state's (S1299 action
  206), and the pick-ups now blend `hosted_pickup` / `_mid` / `_high` by the portable's height
  (`ProgressionReal.PortableStateClipsComeFromItsTables`). Wine (l4_ballcourt save, headdress 6498 on the floor): the
  pick-up plays the headdress's pattern 1 with 3 sub-layers, weights 1 / 0 (x = -1, as ours). Not Wine-measured: the
  calendar insert (Interact at our engage spot kicked: no engagement there in tru.exe's save state, 3 tries).
  Taking a pole out now plays its `hosted_remove` (S1309, key 8) and the pole leaves the hole at the clip's event 0x50
  (frame 18; message 0x186), not at the press (`ProgressionReal.RemoveClipTakesThePoleOutAtItsEvent`); [I] where she
  stands (tru.exe's S1390 walks her up first, as the Wine pick-up did).
  Pose type 2 (0x703B50 Engagement_ComputeSwitchUsePose_guess, `sa_pt_kalis_crown` only): the instance origin projected along the nearest contact face, +0x34
  (float, 126.4) out along its normal, facing it (`ProgressionReal.PoseType2StandsOffTheContactFace`); the crown has no
  script in ours, so it is not engaged in play. Self-tests `ch13_ballcourt_pole_gate` / `puzzle_pole_block_door` wait
  2 s after the pole insert (the clip takes the rest, the push timing as before).
- Status · Origin: Fixed (agent/SwitchWalk13) · pre-existing.
**OU-PLY-021 Lara collides with objects tru.exe lets her pass** (user hand-test of 0.63.0, agent/RingJump13)
- User: in the prologue, after the grapple-opened door and the climb-jump left, the jump back from the left platform
  is blocked by something and Lara falls. Reproduced (walkthrough C01-09, l3_bedroom_hall): pit jump to molding 965,
  shimmy, jump up to 966, drop to 967, shimmy to its west end, lean back + Jump. Her capsule hit object 4365
  `ma_uo_pushblock_collision_helper` (one box 1659 × 111 × 709, diagonal across the pit, (-5467, -6262)..(-6798,
  -7259), z 1692..2401: the guard that keeps chest 4363 out of the pit) at (-6562, -7203, 1988); 1612 → 1222 u/s,
  pushed to -Y, died at the kill plane.
- tru.exe under Wine (`RingJump13-wine/out3`, frame offset from checkpoint 4343, helper at the same place): launched
  with our take-off point and velocity she flies straight through the helper's line and lands on the floor at
  (-6886, -7263, 1743); a control 300 units off the helper lands the same. Live memory (`out4/reads.txt`): helper
  oflags 0xD0800470 (bit 0x08 clear), chest 0x900014FA (set); Lara's proxy shape +0x9D = 7, +0x9E = 0x2F.
- Decompile: 0x496360 Physics_InitWorld pairs class 7 (her proxy) with object prims (class 1, set by 0x48E710
  Physics_CreatePrimShape) and class 6 through 0x48D590 Collision_ShouldProcessInstancePair, and with class 3 through
  0x48D700 Collision_PairFilter_Instance_Lara; both pass an instance only with ObjectBase oflags bit 0x08 [O]. (7,4) and (7,7) are never processed; (7,0xB)
  is the bike (0x69CD40 Collision_PairFilter_Lara_Vehicle).
- Fixed: Player's collision is `game::LaraCollision`, every query defaulting to `collision::kLaraMask` (terrain bits |
  0x40, the bit `physics::solidShape` sets for oflags 0x08); her contact-force native (larabase 6) uses the same object
  filter. Enemies, the rope, the bike and blocks keep `kSolidMask`. Anim-graph objects (not portables) now get their
  instance collision (class 3, see OU-PLY-022), Lara-solid by bit 0x08, enemy-solid by 0x10 (0x48D780 Collision_PairFilter_Instance_Enemy): l1_seafloor's
  eye pieces 231-233 (0x9000145E) close the doorway again while the plugs 236-238 (0xD0000010) stay enemy-only. Test:
  selftest `ch01_hall_molding_back_jump` (before: dead in the pit; after: lands at -6849, walks on).
- Scope (`ProgressionReal.LaraSolidSurvey`, OU_LARA_SOLID_SURVEY=1, every unit): 86 placed solid objects stopped
  blocking her: l1 `ms_ei_hpole_a` 7, `ms_uo_ping_map_eye_puzzle` 3, `fx_torch_puzzle_krak_ent` 3, `ms_bu_wall_flint` 2,
  `ms_uo_swinging_light`, `ms_uo_powerbox`, `ms_uo_ping_map_baldr_sideroom_block`, `ms_ani_ship_barrel_a`; l2
  `sa_ei_hpole_a/b` 13; l3 `ma_ei_hpole_a/b` 4, `ma_uo_pushblock_collision_helper` 2; l4 `floater_goo` 10,
  `portable_collide_a` 5, `ca_ei_hpole_a/b` 6, `music_control_mexico`, `ca_pt_phole_lever`; l5 `ar_uo_aux_gear_a/b` 24,
  `ar_uo_wall_lever`. Doors, push blocks, crates and moving platforms have bit 0x08 and still block. After the
  anim-graph instance shapes: 739 meet her, 151 do not (the 86 plus anim-graph objects without bit 0x08 that had no
  collision before: l1 `squib_explosion_detector` 57, l7 `natla_end` 6, `ms_ani_sunsphere_chain_shootable` 2).
- Status · Origin: Fixed (agent/RingJump13) · pre-existing.

**OU-PLY-022 Instance model collision** (agent/RingJump13)
- tru.exe: 0x496CB0 Instance_BuildModelCollision builds a class-3 shape from an instance's solid prims (flag 0x100)
  when it is introduced (0x5BB160 INSTANCE_IntroduceSavedInstance, 0x5BA650 INSTANCE_InitAfterModelChange, 0x4D0E50
  UberObject_BirthSectionInstance, 0x69AA50 Instance_SetCarried). 0x496360 Physics_InitWorld pairs it with Lara (3,7) / enemies (3,9)
  through 0x48D700 Collision_PairFilter_Instance_Lara / 0x48D780 Collision_PairFilter_Instance_Enemy (oflags 0x08 / 0x10, instance +0x18 & 0x20040000 clear), with bodies (3,1) through
  0x48D540 Collision_PairFilter_Instance_Body (oflags 0x40) and with class 3 (3,3) through 0x48D4C0 Collision_ShouldProcessPair_3_3 / 0x48D3D0 Collision_PairFilter_Instance_Instance_guess. Unregistered pairs run (0x4DD350 Collision_DefaultPairFilter: no
  callback → processed) when the shape flags +0x9E have 0x02 and not 0x40. Uber composites set +0x18 0x20000000 on
  themselves (0x4D7D50 UberObjectComposite_ctor); their sections carry the collision. No separate anim-graph path [O].
- Wine (`RingJump13-wine/out6`, `out7`): Lara put over health pack 4364 (oflags 0x900000EC, prim box 136 tall at
  z 63 above its origin 7.11 → top 138.1) stands at z 138.72; 150 units beside it she lands on the floor at -1.25.
- Ours (`ObjectCollider::instance`, `physics::solidShape(..., true)`): every scripted object outside the other collider
  paths gets it, Lara-solid by bit 0x08, enemy-solid by 0x10, camera by 0x02. Not where ours already has the object's
  own collision: characters (oflags2 0x400000, the enemy family of 0x5BF0E0 OBTABLE_SelectObjectFamily) by their capsules, which (3,9) 0x48D780
  keeps off their own instance; the bike by its vehicle (its wheels hit their own model before: `bike_ride` 0 wheels);
  rigid bodies by their body (class 1, 0x48E710 Physics_CreatePrimShape: l4_temple's statue head 5236 hid post 4951 from the east ledge);
  breakables by their pieces (0x6D4030 Breakable_SpawnPieces sets +0x18 0x20000000 as the pieces take over);
  portables and the shot-only graphs. The shapes stay out of the Jolt scene: (3,1) 0x48D540 and (3,3) 0x48D4C0 are
  not ported (l4_pool's artifact 5488 under debris 5609 held the pulled debris back) [I].
- Self-test `ch01_hall_first_aid` now walks to the kit's side (-6190, -11433) instead of its centre. `ProgressionReal.LaraSolidSurvey` (every unit): 767 solid objects meet
  her, 173 do not (bit 0x08 clear).
- Status · Origin: Partly fixed (agent/RingJump13: every instance; the body pairs (3,1) / (3,3) open) · pre-existing.

### Swimming (OU-SWM)

**OU-SWM-001 Swim turn rate** — tru.exe steering function 0x755A00 PSCAF_AnalogLocomotionVelocity_Update (properties 0x200..0x20F, speed table 512..519); turn
/ pitch rates were an unmeasured row (M29 / M85). Tests `Game.SwimCircleTurnsLikeTru`, `Game.SwimTurnLagsLikeTru`,
`Game.SwimFollowsTheCameraPitchUnderWater`.
- Wine-measured 2026-11-16 (WineMeasure, REFERENCE_COMPARISON turn rows). Forward + Right/Left held, camera free:
  tru.exe settles at 46.7/46.4 deg/s at the surface and 48.3/48.0 under water; ours (then) 43/56 and 57..60/56, snapping
  back at 118..143 deg/s on the release (tru.exe 61 over the first 0.21 s). Breath matches (4000 frames = 133.5..134.0 s
  against 133.3 s).
- d122a62 (0.53.0): heading's angle off the view at 1.755 rad/s, world cap 2765 / speed, under water too: symmetric
  48.9 / 50.0 deg/s, release 61..62 deg/s. The old left/right split was the self-test's timing: Right ran before the
  camera's look-idle swing weight was full (5..7 s without look input).
- Re-measured on main (782ea58, 2026-11-20), the same keys: the in-game self-test (`w2/Swim9/ours/turn_ours.json`, the
  WineMeasure script, l2_cliffclimb open sea) 41.1 / 49.9 at the surface (Right before the swing weight is full),
  50.7 / 49.9 under water; with 8 s of treading first (`turn_settled.json`, the weight full as in the Wine session)
  50.0 / 49.9 and 50.7 / 49.9: +3.5 deg/s (7 %) at the surface, +2.2 under water; `Game.SwimCircleTurnsLikeTru`
  48.9 / 50.0, settling 44.2° off the camera-to-pivot line where tru.exe settles 42.1°.
- Cause [O-runtime, Wine 2026-11-20, `w2/Swim9/s3`, `s4`; `ref rec` now logs the camera's look vector +0x160]: tru.exe
  reads the stick against the view, not the camera-to-pivot line: in the steady circle she is 44.45° off the view
  (42.3° off the line) at 46.8 deg/s both ways, back on the view after the release (1.5° past the line). The view
  trails the line by 2.1..2.4° because the camera looks at the look tracker (+0x620, 0x6009C0 LaraCamera_UpdateLookDirection), updated with the focus
  (0x6022F0 LaraCamera_UpdateTrackers -> 0x609830 CameraFocus_Update -> 0x609440 CameraFocus_DeadZoneLag) whose record has the right / forward dead zones swapped: memory read in camera mode
  20, +0x3B0 +0x1C0 = (3.16, 126.42, 252.84), +0x620 +0x1C0 = (126.42, 3.16, 252.84), speed 1896.33, curve equal.
- Fix (agent/Swim9): `World::updateOrbitCamera` runs the look tracker in camera modes 19 / 20 and the camera looks at
  it; `World::stickYaw` (the view's yaw while swimming) maps the stick and feeds `Player::setCamera`; the autopilot
  steers by it. After: `Game.SwimCircleTurnsLikeTru` 46.15 / 47.20 deg/s (surface / under water, both ways), 42.2° off
  the line, press 96 deg/s (tru.exe 95..97), release 64 / 63 deg/s over 0.21 s (61), back on the line in 0.43 s
  (0.40..0.43); in game (settled) 47.3 / 47.1 at the surface (+1.2 / +1.6 %), 47.8 / 47.1 under water (−1.0 / −1.9 %),
  0.5 s press 105.4 / 104.6 (104.5..104.8), release 63.2 then 76.4 (61 then 73).
- Wine-verified under water (2026-11-20, `w2/WineCheck10/a/cam-under.bin`, `cam-dive1.bin`, `cam-tread.bin`; the
  camera object read in mode 19 after a Ctrl dive and in mode 20 treading): the look tracker record +0x620 +0x1C0 is
  (126.42, 3.16, 252.84), speed 1896.33, the ease curve byte-equal in both modes, while the focus record has no dead
  zones in mode 19 (record 41): ours (the same look record in modes 19 / 20) matches. Other camera modes keep the look
  point on the pivot [U: their look records]. The in-game Right-first asymmetry remains when the self-test turns before the
  camera's look-idle clock (+0x1E4) is full; tru.exe's value of that clock at a level start is [U].
- Status · Origin: Fixed-verified (0.58.0, merge 1a5bb3b) · pre-existing.

**OU-SWM-002 Surface swim lag** — velocity lagged heading ~9° vs tru.exe ~16° (`camfollow-wine/turn1.txt`, M29 /
Differences #7). d122a62: 0x755A00 PSCAF_AnalogLocomotionVelocity_Update moves the velocity a quarter of the way to heading x speed every 30 Hz frame (player
data +0x240 = 0.25). 2026-11-20 Wine (`w2/Swim9/s4/swim-turn-long.txt`): 5.44° behind at 46.8 deg/s; ours 4.96 / 5.07°
at 46.2 / 47.2 deg/s (the 30 Hz blend spread over two 60 Hz ticks lags ~0.4° less). Status · Origin: Fixed · pre-existing.

**OU-SWM-003 Scuba slot, grenades under water** — scuba slot not read live; grenades under water unchanged; swan-dive
input window and dodge side flag [I] (ROADMAP L82). Status · Origin: Open · pre-existing.

**OU-SWM-004 Climb-out at the yacht's side** — `Player::tryClimbOut` goes by geometry (a wall within 230 ahead whose
top is 50..400 over the water), tru.exe by a ledge markup query (chart cond 0x262; docs/GAMEPLAY.md "Climb out" [O chart,
I geometry]). The l2_cliffclimb yacht has one boarding ledge (markup 382, the stern platform); ours also starts
`swim_climbout` along the hull's side, puts her on the gunwale (model z 327..353 at y −975..−1130), where nothing
holds her, and she drops back into the sea (`swim_jump_land`).
- Repro [O]: agent/YachtDrive, a temporary print in `BoatReal.DivesAndBoardsAgainAfterADrive` with the route
  "surface to starboard, swim along the hull to the stern": swimclimbout → swimsplash three times (model x 1953,
  2267, 2552), the third time she ended on the platform's level. Seen with the yacht driven away; the hull's
  colliders and the rule are the same at anchor [I: not rerun there].
- Not changed here (the test and the autopilot route approach the stern ledge from astern). Fix idea: ask the ledge
  markup first where a hull has any. Status · Origin: Reproduced · pre-existing.

### Grapple (OU-GRP)

**OU-GRP-001 Throw stand-in; hook attaches at once**
- Was: free (non-mounted) targets played `grapple_rappel_free_jumpon` as the throw; the hook held at once.
- Fix (agent/GrappleJolt13): the upper body plays g_grapple's `lara_equip` (upper chart S70, rate 2.197) then `lara_target4`
  (S72) over S723 `grapple_idle`; the hook flies from her hand at g_grapple +0xFC = 1580.28 units/frame (0x6C85C0
  Grapple_LaunchHook) and holds when it arrives; roped on the ground `lara_idle4` (S78). Wine (l3_chapel ring 4744):
  press tick 12, S72 at 19, attached at 30; ours attaches 18 ticks after the press (`GameReal.ChapelRingThrowAndSwingMatchWine`).
  [I]: the aim / hold grids' middle cells only; mounted pull targets keep their pull clips and attach at once.
  Status · Origin: Fixed · pre-existing (46b2ef4).

**OU-GRP-002 Swing unmeasured** — was: a point pendulum under her flight gravity 5.72 / frame^2, period unmeasured.
Measured (tru.exe under Wine, `chart/wine/grapple/chapel_swing_jump_off_birth_hp`, ring 4744): free decay period ~4.06 s
through her position (radius ~2975), a fit gravity of 7813 units/s^2. Decoded: 0x745D70 Grapple_UpdateSupportForces adds
-(+0x8D4 8.5 - 3) x mass to world gravity 3: 8.5 / frame^2 = 7650 units/s^2 on the rope body (0x6A4570 Rope_CreateBody, 55 kg, damping
0.022, on a rope joint to the pivot). Fix (agent/GrappleJolt13): the swing runs that body on Jolt (`physics::stepRopeSwing`)
at her position under 7650; the forward-held peak speed 5014 (Wine 5177; before 3894). With the roped stick take-off
(OU-GRP-006) she hangs on tru.exe's rope (body ~3861 from ring 4744 against Wine's 3851 at rest) and the first swing turns
at x -9907 at tick 365 (Wine -9894 at 360), but the free swing's small-amplitude period is 4.43 s against Wine's ~4.0
(the 4.06 match before came with the 451 short rope; the "radius ~2975" fit puts tru.exe's pivot ~1400 under the ring,
a rope bend or joint law not modelled [I]). Hall ring 4089 (prologue) measured 2026-12-04: born on checkpoint 4082 and
walked to the balcony end by keys (no teleport), walked off on the rope, free decay for 1343 ticks
(`chart/wine/grapple/mh_walkoff_decay_birth.tsv`): half period 103.9 ticks, period 3.46 s. Both rings fit one law: the
pendulum runs from the ring's grapple feature point (0x6FF040 Grapple_GetTargetPoint, 261 under its origin) to ~487 over her root (chapel 4.04 s,
hall 3.46 s at 7650). 0x7455C0 Grapple_UpdateSwingOrientation_guess hangs her under the rope body by her root segment's height (instance +0x90 matrix 1,
the pelvis, ~330 in the rope clips), so ~157 of that is elsewhere (where 0x6A48B0 Rope_CreateBodyAtTarget -> 0x699960 RopeBend_CreateJoint makes the joint: open).
A pelvis-only model (patch `tmp-GrappleJolt13/pelvis-rule.patch`) swings the hall 3% slow and leaves the chapel stick
jump's rope 96 long (Wine 3263.5), so it is not shipped. The "slide stops at 963 vs 986" item was a misreading: Wine's
986 is 0.8 s at 41.09 per frame, not the longest rope.
Decoded for the next step (no code yet): the swing state's enter (0x72EA00 PlayerSC_GrappleSwing_Enter_guess) makes the rope body (0x6A48B0 -> 0x6A4570 Rope_CreateBody) at
her x, y and her root segment's world z at that tick (instance +0x90 matrix 1), a 55 kg "Rappel Body" (0x6996F0 GrappleRope_CreateRappelBody, radius
3.95, fixed-point joint to the world, joint byte 0x17B = 0x14) at the anchor-side body (the "Anchor Body", 0x699450 GrappleRope_CreateBodies: the
hook's target + normal x 4.74, fixed-point to the ring's body; or the last bend), and a type-6 rope joint between them
(0x699960 -> 0x4E03F0 Joint_InitRope, length 0 given: the bodies' distance at that tick). After that only
0x6A4A40 GrappleRope_UpdateLength changes the length (bends, slide / climb rate +0xC0, clamped to the longest rope and +0x108 the least).
The rope's length is therefore her root segment's distance to the anchor body when the hang begins. Under Wine she
rests off the ring's centre towards the side she came from (hall 4089: x -58.6 against 41; chapel 4744: ~70 east),
so the hook's target is the ring's near side, not its origin or feature point [I]. Solving the hall take for that pivot
gives a pendulum of 2345 (3.48 s against Wine's 3.46), but the chapel take puts the pivot 270 higher relative to its
ring (-617 against the hall's 3335 at 371 under its origin) and swings 4.2 s against 4.04, so one more term is still
missing: the 55 kg rappel body on its 0x14 joint, the user body's mass and damping (+0x8D8..+0x8E0), or the target point. Rope climb / slide
(fixed): the data's rates (711 / 1233 units/s, +0x9E4 / +0x9E8) move the rope (0x6A4A40 GrappleRope_UpdateLength); her
body follows it with a lag — Wine: 611 down in 0.8 s, 505 up in 1 s (peaks 1017 / 525). Ours: a spring-damper on the
rope body's length fitted to those (self-test `grapple_swing` slide_rope / climb_rope).
Status · Origin: Partly fixed · pre-existing.

**OU-GRP-003 Jump into the gap / leap off a wall** — AUDIT_A L166 / L207 / L213 (incorrect). Now only a mounted pull
target releases on Jump (`Grapple.cpp:364`); roped at an edge Jump starts the jump into the gap keeping the rope
(`Grapple.cpp:430-445`, T1407 / T1409); `jumpOffRope(move)` takes the stick (`:260`, `:466`). Tests `Game.Grapple*`.
Status · Origin: Fixed-verified · pre-existing.

**OU-GRP-004 ch10 roped leap ends in the pool** — known gap `ch10_maproom_wall_run` (l2_maproom, step `leap`): rope 2670
swings her under the pool (water 870 under the bridge) where the rope is let go; what shortens tru.exe's rope is [U]
(SELFTEST.md known-gap table). Re-run 2026-11-20 (agent/GapsB10): still fails at `leap` (`water.in` true). Ruled out
[O]: a unit-level rope limit. tru.exe 0x5D3FF0 Unit_OnPlayerEnter (on entering a unit) passes Level+0x70 DTP +0x2B4 → S, S+0x18 flag,
S+0x1C range / S+0x20 rope to 0x698BC0 Grapple_SetUnitOverrides (globals 0x8AFD80 g_GrappleUnitThrowRange / 0x8AFD84 g_GrappleUnitMaxRope, read by 0x698AC0 Grapple_GetThrowRange / 0x698B40 Grapple_GetMaxRope below a target's
0x404 block); S+0x18 is 0 in all 75 units of docs/REFERENCE_LEVELS.md (l2_maproom included). Bound [O arithmetic]:
taking up the rope's slack during the jump (rope = the least distance reached) still leaves ~2420 (running jump
1975 / 1276 units/s, gravity ~5100, ring 3400 out and ~1000 over her hands), more than the ring's ~2070 over the
water, so the original shortens the rope by something else. Not the hang's rope update either [O decomp]: 0x6A4A40 GrappleRope_UpdateLength (each
frame, attached) keeps the constraint length plus what the bends give back, minus controller +0xC0 x timeMult once the
time stamp +0x44 has passed, clamped to g_grapple +0x108 .. 0x698B40's rope; +0xC0 is only the stick's climb rate
(0x746F60 PlayerGrapple_UpdateFreeSwing: stick x player data +0x9E4 up / +0x9E8 down, else 0) and +0x44 the 0x9F0-second hold after the swing
passes 0x9EC degrees (the "no reel past 40 degrees" seen in ours): no reel-in without the stick.
**Wine trace (2026-11-20, private prefix, wine-ref `rec`, tru = ours + (14287.10, -32216.28, 13540.49) in l2_maproom)
[O-runtime]:** (1) the scenario's input (Grapple from the corner, then Up + Jump): the rope comes taut at the least
distance she reached (2690 from the ring), she swings into the pool (root 416 under the surface) and swims — the
original does the same as ours there (our "bound" above was right that it cannot end on the wall). (2) The
walkthrough's first way, a running jump off the corner with Grapple 0.35 s after the take-off: the throw does not stop
her, she keeps the jump's arc (1973 units/s along), the slack rope is taken up and comes taut at the least distance
(2280, 0.4 s after the throw), and she swings onto the wall with her root ~300 under the surface, still roped (at 416
she let go: our `swimDepth` 391 lies between). Cause in ours: `Player::attachGrapple` stopped her in the air for the
1 s throw clip with the rope at its length at the press, so she swung from rest. Fix: a throw in the air (not a pull
target) keeps her velocity in the jump-with-the-rope state, whose rope follows her while she rises and takes up slack
coming down until taut (`Player::grapple` `jumping`); `ch10_maproom_wall_run` (input: running jump + air throw) passes
and moved out of `known_gaps/` (it fails without the fix at `leap`). Changed with it: the rope after a roped standing
jump (`grapple_swing` 3631.7 → 2998.2, `prologue_hall_swing` 2170 → 1850, `ch07_cliffhall_grapple_gap` drop), all
routes still played.
Status · Origin: Fixed · pre-existing.

**OU-GRP-005 ch12 lever 6695 not held by her weight** — known gap `ch12_trailstart_lever_gate` (`let_go`): lever pulled by
Interact stays out (joint 1264); tru.exe holds it by rope tension and it returns unloaded. Grapple pull heave / rope
weight unmeasured (M25 / M26). Fixed-verified (0.53.0, f832536); `tests/selftests/ch12_trailstart_lever_gate.json`
passes (4 of 4 steps, re-run 2026-11-20 on agent/GapsB10). Status · Origin: Fixed · pre-existing.

**OU-GRP-006 Roped stick jump without its take-off** — l3_chapel column top, roped to ceiling ring 4744, stick + Jump.
- Expected (tru.exe under Wine, `chart/wine/grapple/chapel_swing_jump_off_birth_hp`, cited in
  `tests/selftests/known_gaps/grapple_swing_jump_off.json`): chart S752 `combat_jumpf_takeoff` runs her ~18 ticks
  along the ground past the edge before S753's launch; the rope she then swings on is ~451 longer than ours; the later
  jump off the rope falls 2109.9 to the chapel floor, `ng_land_hard`, death 8 ticks after touchdown.
- Actual: ours leaps at once from the press (`grapple_rappel_free_jumpon`, `Grapple.cpp`), hangs higher and the
  jump off lands alive on the ledge 855 below (`ng_generic_land_forwards`).
- The tru.exe expectation came in 1e47f28 (after 0.61.0); it failed `grapple_swing` since. The shipped step now holds
  what ours and the take share (off the rope, the 1896 units/s leap, a landing); the full take is the known gap.
  An unverified draft of the take-off is on agent/Regress12 5217f31 (it did not reach the take either: the rope climb's
  easing and the delayed death are also missing).
- Fix (agent/GrappleJolt13, all from the take): S752 runs her on (797 + 5650 t units/s up to 1408, level past the edge)
  and launches on its 14th tick with 1043.0 along / 1441.2 up; S753 moves on the tick's mean speed and becomes the hang
  80 under the launch (T1387 FallDistance), the rope her distance there (ours 3461.4 against ~3456; tick 254 z -3230.4
  in both). The hang now meets objects: the closed stairhall door 4835 stops the forward-held swing (Wine x -10832
  one tick, then -10791; ours x -10783.4: objects meet the rope body, tru.exe's radius-30 sphere at her root segment
  325.7 up, not her feet's radius-100 sweep, which stopped her at -10713). A fatal landing plays 8 ticks before the death (Wine
  1661 -> 1669). `known_gaps/grapple_swing_jump_off` passes and is now `grapple_swing`'s jump_off; new test
  `GameReal.ChapelRopedStickJumpMatchesWine`. Left: the rope is >= 23 longer than tru.exe's (its slide pays the full
  986, ours stops at the longest rope after 963); the pumped swing's phase differs by ~10 ticks.
Status · Origin: Fixed · pre-existing.

**OU-GRP-007 Rope camera** — l3_chapel ring 4744, the jump into the gap and the forward-held swing.
- Expected (tru.exe under Wine, its own camera from the hang on, `tmp-GrappleJolt13/wcam.tsv`): the hang's states ask for
  camera mode 7 (S383 / S397, property 1102): focus bone 108 + (0, 0, 158.03), no dead zones (records 48 / 49), yaw set
  9 / pitch set 11 (look stick only), plain pull-in, no floor probe, distance 1264.22 (global camera data read live,
  `tmp-GrappleJolt13/gd2.py`). The camera stays 1264.2 behind her the whole swing, to x -10820 at the stairhall door.
- Actual (before): ours kept the on-foot mode; at the far end the collider's swing search and floor probe pulled the
  camera to ~80 from her and flipped it in front of her (GL and VK).
- Fix: mode 7 ported (`World.cpp`; test `GameReal.ChapelRingThrowAndSwingMatchWine` checks the mode while hanging).
  The far-end clip came from ours swinging through the closed stairhall door (and, before the take-off, 530..660 too
  high); with OU-GRP-006 the door stops her as in tru.exe and the camera stays out (test
  `GameReal.ChapelRopedStickJumpMatchesWine`: never nearer than 900 on Wine's keys).
Status · Origin: Fixed · regression (Jolt swing).

**OU-GRP-008 Missing original grapple clips** — decoded and played: the hook's launch plays
`reaction_grapple_fire_recoil` (0x6C85C0 Grapple_LaunchHook -> 0x6F1030 Instance_PlaySecondaryAnimRequest, request 1478);
letting go plays g_grapple `lara_unequip` (upper chart event 271 -> S73); roped standing, the stick off the line to
the anchor plays `grapple_idle_lfoot` / `_rfoot` / `_turn` (S722 T1417..T1426); reversing a wall run plays
`grapple_rappel_left_turn_right` / `_right_turn_left` (S358 / S359) with no gravity (bool property 0x2DA in 0x745D70 Grapple_UpdateSupportForces_guess).
[I]: upper-body masks and fades, the step sectors. Tests `GameReal.ChapelRingThrowAndSwingMatchWine`,
`GameReal.GrappleRopedStepAndWallTurn`.
Status · Origin: Fixed · pre-existing.

### Progression blockers (OU-PZL)

Each is a parked scenario in `tests/selftests/known_gaps/` (cause text in docs/SELFTEST.md) or a blocker in
docs/GAMEPLAY_DEVELOPMENT_REPORT.md §7; regression test = the scenario moved up to `tests/selftests/` once it passes.

| ID | Level / repro | Expected (original) | Actual / suspected cause | Test |
|---|---|---|---|---|
| OU-PZL-001 | l3_main_bedroom, beams north pocket | walkthrough route by input | no input route; second leg starts off-checkpoint; fire volumes cost health (REPORT §7 row 01) | ch01 legs |
| OU-PZL-002 | l1_baldrs_sideroom ledge 35 → perch 30 (1618 away, 135 up) | jump reaches perch 30 | fixed (43b506c): the ground jump query sweeps perches (record 0x2AB8C entry 3) and re-aims the flight | `ch04_column_hall_perches` |
| OU-PZL-003 | l1_ship_engine_hall west end of the hall | way to volume 1436 | the scenario's "T" was the hall's west recess; the way is down the ramp, up the engine room's corridor, its left wing | `ch05_natla_room` |
| OU-PZL-004 | l1_ship_sinking_hall after plane 1202 | roll reaches plane 1203 | the scenario turned west at y 15930 (walled off); tru.exe's route (Wine) west along y ~15420, north at the west wall, passes in ours too | `ch06_hallway_roll` |
| OU-PZL-005 | l1_ship_sinking_hall top valve wheel → bar 238 | Left held: lean, then onto the bar's end (Wine) | fixed: the lean goes on to its target without Jump; side jumps from a hold take the bar's end (360) | `ch06_second_shaft_exit` |
| OU-PZL-016 | l1_ship_sinking_hall bar 238 over beam 233 | Crouch flies her onto the beam's line (Wine) | fixed: the hang drop is re-aimed at the beam point nearest her (150 [I]) | `ch06_second_shaft_exit` |
| OU-PZL-006 | l2_shrineroom after the statue pull; l1/ch08 statue floor | slabs fall, shaft opens | fixed: slabs fall (ecf03db); the ring lies with the toppled statue (1088550) | `ch09_shrine_shaft_descent` |
| OU-PZL-007 | l4_ballcourt calendar 5477, mask set | jaguar handle turns sections | no joint moves; unlock rule after the mask not decoded | `known_gaps/ch13_ballcourt_calendar_solve` |
| OU-PZL-008 | l4_temple east ledge | ring 4951 offered; statue head topples after eight taps (Wine) | ring offered (agent/Joint8); head toppled after five tugs (agent/Rope11) | `ch13_temple_block_topple`, `ProgressionReal.TempleHeadToppledByTheRopeBend` |
| OU-PZL-009 | l4_ballcourt exit switch 5469, socket empty | locked until keyhole 6501 (modifiable 7 (2)) [O bytecode] | switch usable; ours honours modifiable 7 only for `ar_ei_switch_oneway` | `known_gaps/ch15_ballcourt_exit_switch` |
| OU-PZL-010 | l4_pool rune block 5609 | dragged | no joint record → nothing drags it | `known_gaps/ch15_pool_rune_block` |
| OU-PZL-011 | l5_valaskjalf checkpoint 7067 | reach volume 6866 | fixed: the block's 790 face is the render terrain's too (no lower steps exist); the hang clearance's rays now skip TerrainGroupExtra 0x800 groups as tru.exe's player rays (0x2C19E7) do, so group 5's smooth ramp over the steps no longer hides the first tread (class 2, pull-up) | `ch17_hammer_chamber` |
| OU-PZL-012 | l7_yggdrasil_end entry walkway | jump onto a passing stone (rig 8389) from the edge; towers / mounts | tru.exe under Wine (2026-11-20, tru = ours + (1511.94, 2620.93, 4105.71)): stones circle at radius 4924-5025, origin z 4442-4462, 13.8 degrees/s, ledge loop 401.5 over the origin (= ours); standing 58 back from the walkway's end, Up + Jump as stone 8368 passed 159 degrees: off the floor 0.07-0.11 s after the press (~25 units on), aimed flight 2430 units/s, hang from the stone's ledge (root 490 under it); a stick jump with no target there leaves after 8.3 frames / ~175 units (= our stickJumpFrames). Ours checks the q43 target only at take-off and against the ledge's present position, so from 58 back she walks off the end; from 154 back the aimed jump catches the stone. [U] how the query sees the coming stone (0x7296C0 Player_MarkupSearch, owner velocity 0x7027B0 Player_GetCarrierVelocity). Fight towers / mounts by input still open. ROADMAP L95 says Natla cannot be hit (vt 22), REPORT §7 says Mjolnir hits reach her script (OU-DOC-002) | fixed: tru.exe under Wine (2026-11-20, tru = ours + (1511.94, 2620.93, 4105.71), w-GapsB10/s2/j1.txt): stones circle at radius 4924-5025, origin z 4442-4462, 13.8 degrees/s, ledge loop 401.5 over the origin (= ours); standing 58 back from the walkway's end, Up then Space 50 ms later as stone 8368 passed 159 degrees: her run state (par 64) had begun, so the press went to the running jump S281 (request 678; the chart's T56 gives the stick jump from the run's start only under full stick, cond 0x191 != 404), off the floor at ours x -6647.0, launched 89 + 41 a frame aimed at the stone, re-aimed every frame, hanging from its ledge 12.5 frames later (root 490 under it). The earlier reading (a stick jump leaving after 3 frames) was wrong: the trace's states are the running jump's. Ours now: the same press is the running jump (`Player::tick`, T56); the query meets a moving markup in its frame (0x70F300 JumpQuery_TestArcMarkup: its velocity off the arc's), here at frame 12.39; the box catch's reach (`kRunJumpReach` 1240: l4_temple 1222.9 caught / 1243.4 not, here 1237.4 caught) is measured to the ledge point led by the flight; the flight aims at the led point and re-aims every tick (0x73EDC0 Player_ReaimJumpToTarget, OU-PLY-017): take-off at -6647.2, 2660 units/s level (Wine 2670). Fight towers / mounts by input still open. ROADMAP L95 says Natla cannot be hit (vt 22), REPORT §7 says Mjolnir hits reach her script (OU-DOC-002) | `natla_platform_ride`, `ch21_platform_ride` (from 58 back); `ProgressionReal.NatlaFightByInput` 
| OU-PZL-013 | level entries with a bike but no placing script (ch14 et al.) | bike present | placed only where a level script places it (REPORT §8.1) | ch14 legs |
| OU-PZL-014 | prologue ring door pulled by grapple | leaf thrown into the bedroom, lands flat 656 from its frame [O Wine s4.txt] | fixed (6d6c9eb): leaf and ring thrown into the room, flat (1.1k) | `ProgressionReal.PrologueRingDoorPulledOffByTheGrapple` |
| OU-PZL-015 | ch08 Bhogavati statue / lift; ch14 thrones | statue floor, lift drop, thrones run | `multibody` 3 unbound; thrones stop at an unbound native (REPORT §7) | ch08 / ch14 legs |

All: Status Open · pre-existing.

Decoded causes, 2026-11-16 ([../re/PUZZLE_BLOCKERS.md](../re/PUZZLE_BLOCKERS.md), commit 8b2543a; evidence and
proving tests there):
- **OU-PZL-007:** a test bug. The scenario grips section 0's locked lever. The jaguar handle is section 1's record
  528; with it, ours already turns ring joint j2 by −0.646 rad in 4 s.
- **OU-PZL-009:** confirmed. tru.exe's modifiable 7 posts message 0x2E (0x4A5A90 ScriptTarget_PostSetState → anim-graph 0x6B453B (in AnimGraph_HandleMessage)). Drop the
  `ar_ei_switch_oneway` name check. The regression it guarded is gate {l1_kraken_room, 498}, which needs the
  kraken-dead message first.
- **OU-PZL-010:** confirmed. `ca_pu_thor_debris` has no joint records; PushPull 0x74AC00 PushPull_StateUpdate drives the body directly.
  Fix: a world three-axis joint on first grip.
- **OU-PZL-006:** confirmed. Fixed joints (type 8) are never created, so removing them releases nothing
  (`Objects.cpp:651`, `:539`, `:797`).
- **OU-PZL-008:** split into three causes. (a) The sight ray ended at the named post's origin, 4.4 under the top face
  of its floor; tru.exe ends it at 0x6FF040 Grapple_GetTargetPoint's query-0xDE feature (117.8 up the post), the filter is not the difference.
  Fixed-verified (0.59.0, Joint8; `TempleRingOfferedFromTheEastLedge`; either end seen counts [I]). (b) Rope bends don't tug
  the bodies they wrap: tru.exe's bends are small physics bodies chained to the rope (0x6A4D40 GrappleRope_AddBend → 0x699A50 RopeBend_CreateBody / 0x699960 RopeBend_CreateJoint
  joint 0x4E03F0 Joint_InitRope); needs a Jolt rope chain. (c) multibody 92 / 93 bound. Re-run 2026-11-20 (agent/GapsB10): the
  scenario's walk (`run 90 2.5` = 750 at the roped walk's 300 units/s) ends at y −13609, where the rope (hand → ring
  4951 at −7392, −13906) passes 443 south of head 5236 (−4982, −13307); it crosses the head's x at the head only for
  her y ≥ −12763 [O arithmetic]. Walked on to y −12259 still no bend forms: the rope's ray (`ropeHit` → CollisionMesh
  raycast: terrain and `col_.dynamics`) cannot meet the head, a class-34 rigid body with no collider in
  `World::syncObjects` while it is neither loose nor jointed [I from the code path]. So (b) needs the head's own
  collision for the rope, bends round it, and the tension pushing it.
  Fixed 2026-11-20 (agent/Rope11; docs/GAMEPLAY.md "Rope bends on bodies"): a fourth cause was the rope's anchor: tied
  at the post's origin (4 under its floor's top), every rope segment from it met that floor, so no bend could form;
  the rope is now tied at the post's feature (Wine: the rope leaves the post's top). Fixed rigid bodies are rope-only
  collision; a bend rides the object it touched and enables it (0x6B3570 RopeBend_UpdateAndRepin re-pins the bend body every frame, the joint
  removal 0x4E9B00 PhysicsWorld_RemoveJoint clears the fixed bit); a Jolt bend body pinned to the head takes the rope's pull during each tug
  (one 0.215 s tug per Interact press, Wine). Wine: eight taps from y −12940 tip it off after the eighth; ours after
  the fifth (tension 87 kg fitted [I]; the type-6 rope joint's law is not decoded). Scenario moved up.
- **OU-PZL-015:** multibody 3 = set "fixed" bit 0 at physics +0x15C on every body (inverse of 2). The throne native
  is still unknown.
- **OU-GRP-005:** moves to C-VM. Vt 46 is not called on rope attach, larabase 26 (0x777C30 LaraBase_IsRopeAttachedTo) is unbound, and our heave
  releases the rope.
- **OU-PHY-001:** narrowed to fixed joints plus body-A motion. Type 5 / 7 joints never occur on moving bodies in the data.
  Body-A motion done on agent/Joint8: `World::uberSectionBody` / `uberJointPose` pose body B by body A's pose × its
  joint, live fixed joints follow body A (also freed: `ms_ani_tentacle_gearr`), freed riders hang about the carried
  pivot and leave with the freed body's velocity.
- **OU-PZL-014:** not reproduced at HEAD: 6d6c9eb (2026-11-10) added the squib's Wine-measured knock on its parent.
  Joint8 found the ring (hinge 0 on the leaf) stayed in the doorway while the leaf slid and was hinged 36 off; fixed
  with OU-PHY-001. Open detail [U]: tru.exe's leaf leaves at (−870, 0, +364) tipping ≈ 4.6 rad/s, ours (−930, −26,
  +39) tipping 1.75: the door's squib record has elevation 0, so the lift is not from the record.

Batch 10 (2026-11-20, agent/GapsA10):
- **OU-PZL-006 (the ring):** tru.exe reads a grapple target's point off the live instance at every query (0x713090 Targeting_CastSightRay →
  0x6FF040 Grapple_GetTargetPoint: instance +0x20 plus its query-0xDB offset) [O decomp]. Ours kept the intro feature. `World::liveGrapple`
  moves a pull target's feature with the section showing its model; the naga statue's ring goes down the shaft with
  the statue (z −14633). The mid-fall throw at ring 2673 already passed at HEAD; the scenario's last step jumped off
  at a fixed time over the pit and now releases at the forward swing's end over the floor.
- **OU-PZL-002:** lara.drm's ground jump record 0x2AB8C (q2 / q26 / q43) admits perches in entry 3 (types 2 / 13)
  [O-data]; 0x6FC6B0 Markup_TestApproachSide's wall test passes non-ledge markup (only MUD 0x40000000 is tested) [O decomp]; 0x73EDC0 Player_ReaimJumpToTarget
  re-aims the flight at the hit. q26's arc from ledge 35's corner meets perch 30 at frame ~16.6. Ours swept ledges
  only. [I]: the perch's own markup record (target types, insets) is not decoded; perches are met by the root's arc.
- **OU-PZL-003:** no engine fault. The walkthrough's T is the V-shaped engine room's two wings, reached east down the
  ramp onto the engine floor and north up its middle corridor; the left wing ends at volume 1436.
- **OU-PZL-004 (decoded in part):** hallway 1056's uber data [O]: state 4 plays clip `0_10` (command 1, plane 1201),
  state 1 `10_30` (command 2, plane 1202), then 1 → 2 by `30_60` and 2 → 3 by `60_90`. So at the stuck point the
  hall stands at 30° in the original too. Floor map there (self-test `map 700 50`): her floor slopes down to −y; a
  one-cell wall runs along lower-hallway x 1126 (y 15942..16292); west of it the floor is 100..300 higher (level only
  at y 15992, behind the wall), so no way west to plane 1203 (−2675 16003). The walkthrough turns right after the
  sliding cases (east from a northward run), but plane 1203 lies west. Open [U]: the original's route after the second
  tilt, the sliding cases as bodies, the hall's roll axis and sense against the clip; needs a Wine trace.
- **OU-PZL-005 (decoded in part):** bar 238 (z 11377.8, x −5586..−4551) lies 160 over hold 209's point and its near
  end 315 to her left. q28 (left side jump) needs the hit ≥ 360 from the hold point and its capsule centred 219 under
  the arc started 316 under the hold point tops out ~12 over the hold point: it meets beam ledge 253 instead. q31 (jump
  up) is straight up; the bar's end (inset 79) is ~394 off its axis, outside the 316 capsule radius. The DICE moves
  q73 / q82 (158 reach) end on holds or a beam (cond 0x262: flags 0x8000 / 0x10000), not ledges. Ours tried: jump left
  (ledge 253), jump up (back onto hold 219), move left (lean only). Open [U]: which hold the original leaves from (the
  walkthrough ends the weave "up and to the right a bit") and which query reaches the bar; needs a Wine trace.
- **Wine traces, 2026-11-20** (private prefix and game copy, `taskset -c 12-15`; traces in
  `openunderworld-work/w-GapsA10wine/o/`). tru.exe's sinking-hall frame = lower-hallway frame + (30811.6, −15683.1,
  12742) (hallway 1056's instance against its intro).
  - **OU-PZL-004:** walking the hall from the lower hallway's door (`walk.txt`) both blasts fire; held forward she
    stops at the lockers at the hall's end, (2755, 15482, −693) — ours stops there too. West along y 15480..15690 and
    at y 14880 the cabinets block her at x ≈ −950 (`west.txt`, `sw.txt`); along y 15420 she runs down the tilted
    floor to the west wall at x −3031 (`wy-263.txt`), and north from there up the slope plane 1203 fires (gone from
    the instance list) on the way to y 19190, z +207 (`nn.txt`). Ours takes the same route across plane 1203 (stage
    three, 1199 vt 64): the known gap's route turned west at y 15930, where the hall is walled off. Not a bug.
  - **OU-PZL-005:** on hold 209 Left held alone leans (state S585 under S583) and 0.66..0.72 s after the lean began
    she rushes in a straight line (0.18 s) onto bar 238's inset end, root (−4630.1, −1428.9, 10886.6)
    (`moveleft.txt`); from hold 219 Left first moves to 209, then the same (`l219.txt`). The chart [O-data]: S583's
    T702 (cond 0xC9, clip done; cond 0x262, the jump target any but a beam) → S614 → on by the target's flags. Ours
    looped the lean until Jump and the side jump refused the bar's end (394 from the hold point against +0x28's 410).
    Fix (`Climb.cpp`, `Player.cpp` kS3): the lean goes on at its clip's end (0.80 s [I]); hold → ledge is the 11-tick
    rush sideways too; entry 3 uses the record's 360 [I: the base point, source 28 = query state +0xA0 plus the
    candidate's +0x90, is not decoded, so the 410 may stand with another base].
  - **OU-PZL-016 (new, fixed):** Crouch on the bar at x −5243.5 (60 beside beam 233's line) flies her onto the
    line at (−5183.8, −1415.1, 10770.1): 116 down in 0.25 s, the flight starting 5.55 up a frame — a jump-to-target
    solve (0x73EDC0 Player_ReaimJumpToTarget, which re-aims at MUD 0x10000 markup) (`drop.txt`). Ours dropped straight, met the beam's side 50
    off its line and slid off. Fix (`Player.cpp` hang drop): the beam point nearest her root within 150 horizontally
    and 0..600 down is the target, reached at the free fall's time [I: radius and timing; tru.exe's flight time comes
    from a query not identified].

### Script VM (OU-SCR)

**OU-SCR-001 Fire-volume handlers stop at opcode 0x65**
- Evidence: `handler stopped: op 0x65` for `firetriggervolume` 505, `slowfiretriggervolume` 15, `deathfiretriggervolume` 15
  across all logs, 6 in the 0.51.0 logs [O]; AUDIO.md L527 "[U: which one]".
- Expected: tru.exe interpreter 0x57CE50 ScriptExec_Interpret executes 0x65 (meaning unknown).
- Fix: decode 0x65 in the interpreter switch (cdcEngineDXHR ByteCodeEnum.h gives numbering, RESEARCH), implement in
  `src/script/Vm.cpp`. Test: proposed `ScriptRealData.FireVolumeRunsPastOp65` (l3 fire volume uid from logs).
- Repro result (a80bdb8): **Reproduced; failing instruction identified.** `--level 'pc-w\l3_main_bedroom.drm'` logs
  23 `op 0x65` stops (fire volumes 4492-4501, 4516-4518, …); l2_cliffclimb 4080 / 4081. Bytecode dump
  (`OU_PROGRESSION_DUMP="l3_main_bedroom:4492" ou_gates_tests --gtest_filter=ProgressionReal.DumpScripts`,
  `BugRepro/logs/dump_4492.txt`): 0x65 is CALLU; the stop is the constructor (type 6516 fn 4, state 0) at word 21:
  `PUSHL32 4, PUSHLA 8, PUSHSR 16, CALLU` with **no relocated function pointer** (`in.ptrs` empty → `Vm.cpp:551`
  fail), followed by a word the dump shows as `NOP 1793` (0x701) [I: the call's own operand, a builtin / array method
  on member +16, type 55]. The constructor's loop that builds the volume's player sensors never runs. RE next: the
  0x57CE50 case for CALLU with an unrelocated operand.
- Root cause (2026-11-16, [SCRIPT_NATIVES.md](../re/SCRIPT_NATIVES.md), commit 1f71837, runtime-verified under Wine): an
  odd unrelocated CALLU operand is a builtin reference `{u8 1, u8 DataType, u16 index}` that the link pass 0x57EE20 Script_LinkCode
  rewrites. 0x701 = DYNARRAY builtin 0 `Size` (handler 0x574A30 ScriptDynArray_Native_Size, count at +0x18); the patched word was seen as
  0x02269574 at runtime. Our parser decodes it as `NOP 1793`, so CALLU loses its operand. It is the only real
  operand-length mismatch with the exe over all 82 units.
- Fix (8daa2ee, on main since 0.53.0): operands decoded per 0x57EE20, builtin CALLU `{1, DataType, index}` → DYNARRAY
  builtins in the VM. Tests `ScriptParse.OperandWordsAndBuiltinCallU`, `ScriptRealData.FireVolumeConstructorBuildsSensors`.
- Re-verified 2026-11-19 (agent/ScriptVm6, main bcdf1db): no `op 0x65` stop in `ch01_bedroom_new_game` (with and without
  audio), in a 900-tick l3_main_bedroom run standing in 4494, or in 600-tick idle runs of l3_main_bedroom and
  l2_cliffclimb (the fire volumes' constructors 4080 / 4081 finish: no handler stops at all).
- Status · Origin: Fixed-verified · pre-existing.

**OU-SCR-002 Native `anchor` 1 unbound** — 0x7966F0 Anchor_NativeVectorTo, the vector between two anchors (0x4AB870 Anchor_VectorTo); the VM has no vector
values (PROGRESSION.md L76-78). Logs: `triggervolume` 158, `triggerplane` 6 stops [O]; l7_helheim01 8945 (sound loudness
loop, not a gate). Fix: add a vec3 value kind to the VM. Status · Origin: Fixed-verified (0.55.0, merge 0846176) · pre-existing.
- Narrowed 2026-11-19 (agent/ScriptVm6): the chain the fire triggervolumes (type 6515 vt 73, e.g. l3_main_bedroom 4529)
  run is decoded (SCRIPT_NATIVES.md rows `anchor` 4, `vector` 5/8/9/11, `rotation` 0/9).
- Fixed 2026-11-19 (agent/ScriptVec7). Current implementation before: no vector values, `NativeContext` returned one
  word, `anchor` / `vector` / `rotation` / `larabase` 21-22 unbound, so every handler reaching them stopped (survey: 41
  anchor 1, 2 larabase 21). What tru.exe does [O]: vectors / rotations are 16-byte `{x, y, z, w}` values inline in the
  frame or instance data whose address the interpreter passes to the thunk (`handler(receiver*, argc, args*, result*)`,
  0x57DE34 (in ScriptExec_Interpret)); thunks 0x796540.. (get / set / copy / Set / length / scale), 0x796360 ScriptNative_rotation_fn0 → 0x4A2F40 Euler_FromVectorToVector (rotation between two
  vectors: 0x49DA10 Quat_FromVectorToVector quaternion `(a × h, a · h)`, 0x49D450 Euler_FromQuat → 0x49B440 Euler_FromMatrix euler), anchor 0x7966B0 ScriptNative_Anchor_Position / 0x7966F0 / 0x796770..
  (position, VectorTo, matrix rows of 0x49D500 cdc_Matrix_Build_XYZOrder), larabase 0x79A110 ScriptNative_larabase_fn21 / 0x79A130 ScriptNative_larabase_fn22 → 0x777B10 LaraBase_RequestUpperBodyAnim / 0x777B70 LaraBase_RequestUpperBodyAnimAlt (an `animation`
  value's pattern into Lara +0x488, INSTANCE_Post 0x1DA / 0x1DB). Also [O] the frame setup 0x57A850 ScriptFrame_Construct constructs every
  local from its record (0x579770 ScriptLocal_ConstructFromInit), so BOOL / INT / FLOAT locals start at their init (6515 fn 1's π lives there).
  Change: vectors live in four byte-offset slots (`Machine::valueAt`, `Machine::valueNative`), multi-word results
  (`NativeContext::words`), MOVEU 16 bytes, scalar local inits, anchor 0/1/3..5 and larabase 21/22 in `Script.cpp`,
  `TickInput::yaw` (Lara's rotation z = yaw + π/2: her model faces −Y). The fire volumes now pick the side as tru.exe:
  `ScriptRealData.FireVolumeFlinchSide` (volume 4529, Lara placed front / left / right / back / −63°; expected sides
  evaluated by hand from vt 73's formula; the posts are larabase 22 walk → 22 standing → 21 standing, patterns
  1501/1500/1499 and 1493/1494/1495 = Lara's `fire_walk_*` / `fire_standing_*`). Survey (`GameReal.ScriptSurvey`):
  132 → 89 handler stops (anchor 1 41 → 0, larabase 21 2 → 0, no new reason). ctest (private kwin, build-ScriptVec7):
  `-R 'Script|ProgressionReal|GameReal|StreamReal|^Game|selftest|replay'` 545 / 545, `-L protected` 41 / 41.
- Overlay played 2026-11-19 (agent/Flinch8). Before: `Runtime::playerAnimPosts` recorded the posts and nothing played
  them. What tru.exe does [O, docs/GAMEPLAY.md "Script flinch overlay"]: larabase 21 / 22 store `{kind 1, pattern}` at
  `+0x488` of her upper-body chart (`*(0xFADB58 g_PlayerData + 0xF14)`, lara.drm player data `+0x12530`). That chart's root S0 lists
  0x1DA → T11 and 0x1DB → T10 (flag 4: also re-enters from S90), into S90 under `PSCCF_OnGround` and condition 0x21B
  (`0x765FD0 PSCCF_ScriptContextualAnimAllowed`: property 0x645, type 43 = the locomotion chart's value, `0x785BF6 (in StateChart_GetPropertyValue)`; set on idle / walk / run / turns /
  landings / crouch / slopes / wall hug / hurdles). S90's entry action 0x641 = `0x760530 PSCPF_PlayScriptUpperBodyAnim` plays the pattern on anim
  section 1 (`+0x320`). Its bone mask is `0x432780 AnimObject_GetBoneMask(obj, 1)`: globalaniminfo id 1 → lara.drm ObjectBase `+0xC0` mask 1
  = segments 14..106 at weight 1. S90 returns to S0 on clip done (0xC9) or 0x645 clear; S0's request 121 fades the
  section out over the pattern's `+0x1B` frames. Wine (l3_main_bedroom 4529, `tools/wine-ref` helper `section`): walking
  `fire_walk_right` (request 1499), standing `fire_standing_right` (1495); weight +0.25 / −0.2 per 30 Hz frame; mask runs
  `{0, 0..13} {1, 14..106} {0, 107..152}`; standing, the clip restarts after one frame in S0. Change: `World::tickFlinch`
  / `flinchLayer` (a second `AnimController` blended over segments 14..106 before the weapon layer), pattern fields
  `+0x19..+0x1B` decoded, saved as runtime `flinch`. Tests: `GameReal.FireVolumeFlinchPlaysUpperBodySection` (front /
  left / right standing, walking right; fade-in, restart, mask, fade-out), `StreamReal.SaveContinuesBitIdentically`
  (new l3_main_bedroom case). ctest (private kwin, build-Flinch8): `-R
  'ProgressionReal|GameReal|StreamReal|^Game|selftest|replay|Script|Anim|Save'` 595 / 595, `-L protected` 41 / 41.
- Still open: condition 0x1F5 (the swimming entry T24 / T23) [U], so she does not flinch in water; combat mode is taken
  as a weapon out [I]; general (tilted) euler order of rotation 0 / anchor 3..5 beyond yaw is [I]; a marker anchor stored
  in a member keeps only the object's uid [I].

**OU-SCR-003 Other unbound natives seen in user runs** — `instanceref` fn 10 (unit scripts, 64), `instance` fn 27
(l2_cliffclimb 37, l1_seafloor 10, l7_arctic_sea 5), `gamebase` fn 27 (`ms_uo_yacht` 7, `co_yacht` 1), `instance` fn 63
(`sh_ei_combat_crate_a/c` 12), `cinematic` fn 10 (3), `unitref` fn 1 (2) [O logs].
- Fixed in f9676fd (on main since 0.53.0): `instanceref` 10/13/16, `unitref` 1, `gamebase` 27, `instance` 27 and
  `cinematic` 10 for every receiver (SCRIPT_NATIVES.md; test `ScriptRealData.MissingNativesBound`,
  `GameReal.UnitScriptsStoreFloatProperty`).
- Fixed in 0.77.0. `instance` 63 clears a cover cone on a planner waypoint (SCRIPT_NATIVES.md).
  The crate's script continues through its delay and hides the obstruction. Regression coverage includes
  the live collision ray, adjacent nodes, saved overrides and a chapter-start run through the first deck.
- Status · Origin: Fixed · pre-existing.

**OU-SCR-004 VM budget stops** — `firetriggervolume` 16, `dispatcher` 6 `handler stopped: budget` [O logs]; the per-resume
budget is ours (100000 instructions, `Vm.cpp:352`).
- Repro result (a80bdb8): **Reproduced deterministically; cause confirmed (fire volumes).** `ou-game --self-test
  tests/selftests/ch01_bedroom_new_game.json --self-test-trace --renderer opengl --no-audio --draw-last --sync-loads`
  (PASSED) logs `uid 4492 … budget` as she enters 4492 at tick 325 and `uid 4494 … budget` at tick 700; the same run
  **with audio** logs none. Bytecode (`dump_4492.txt`): state 1 (fn 8) is `while (true) { health damage (member +12
  = 300); log; instance fn 8; SSEQU sound fn 1 }` (`JMP −49`), whose only yield is the sound sequence; `Script.cpp:2309-2329`
  blocks only when the sound starts and reports busy, else falls through to the passive return → the loop spins until
  the budget kills the thread. Health is identical in both runs (1000 → 700 at 4492, → 400 at 4494: one hit per entry,
  none while she stays 3.2 s in 4494). User logs with audio show the same stop at times (e.g. `game-20261106-111105`
  tick 551, 4493) [I: the sound not starting / not busy]. tru.exe repeats the damage per sound length [I]. The
  `dispatcher` 2559 / 663 budget stops (l2_cliffclimb sharks) were not reproduced here.
- tru.exe (2026-11-19, agent/ScriptVm6, SCRIPT_NATIVES.md row `sound` 1 / 2): `sound` 1 / 2 (0x4AF230 ScriptSound_Play3DAndWait / 0x4AF290 ScriptSound_PlayAndWait) always
  return a SoundSequence latent (vftable 0x846F64), also when the sound did not start. SSEQU (0x57CE50 ScriptExec_Interpret case 0x6A,
  0x57E016 (in ScriptExec_Interpret) → 0x574960 ScriptVM_StartLatentNative) queues a non-null latent on the thread (0x576A30 ScriptThread_QueueLatent) and returns, so the thread always suspends.
  The thread update 0x57E970 cdc::ScriptExec::Update runs the interpreter again only once IsActive (0x4ACC30: the sound instance lives) is false,
  checked from the next update. A sound that does not play therefore costs one tick per pass, never a spin.
- Wine (tools/wine-ref, new-game prologue, Lara held with `ref tpv` inside fire volume 4494 for 14 s,
  `openunderworld-work/w2/ScriptVm6/rec4494.txt`): health 1000 → 700 once, then no further hit. The burn sound
  (Assignment → Envelope → DTP 6559) sustains, so its sequence never ends while she stays. The earlier "repeats per
  sound length [I]" is wrong. Ours with audio matched (SoundPlayer::busy stays true); without audio it spun.
- Fix (agent/ScriptVm6): `Script.cpp` `sound` 1 / 2 always wait one tick, then while `SoundBusy` reports the sound
  playing (no clock: exactly one tick). `ou-game` also builds GameSound under `--no-audio`, with the device-less mixer
  (nothing is played; it is drained once a tick so voices end), so the burn clock runs on the sound's game-time length
  with or without audio. Streamed-out units' marker sounds are now cut, not released: with the drained mixer,
  `game_selftest_ch20_helheim02_passage` crashed in `SoundPlayer::apply` on l7_helheim01's freed marker plex.
- Tests: new `ScriptRealData.FireVolumeBurnWaitsOnItsSound` (4493: a silent sound gives one pass per tick and no
  failure; a busy sound gives one hit in 600 ticks). It fails before the fix with `handler stopped: budget`.
  `ctest -R 'Script|selftest|replay|Fire'` (203, every self-test and replay with `--no-audio`) and `-L protected` (41)
  pass. No self-test or replay changed result, and none needed re-recording. ch01 health is unchanged (700 / 400) and
  no self-test log has a `budget` or `op 0x65` stop. The `dispatcher` budget stops remain unreproduced.
- Status · Origin: Fixed-verified · pre-existing.

**OU-SCR-005 Fade to white unsupported** — level changes that fade to white (0x5DAB40 GAMELOOP_ProcessModeChange) always fade black (`Script.cpp:2052`).
Status · Origin: Open · pre-existing.

**OU-SCR-006 Fire volume 4517: the burn repeats only after flinch volume 4541; ours burnt every 1 s with dummy audio**
- Repro: l3_main_bedroom (ours = tru − (9623.8, 331.0, −2977.4)). Fire volume 4517 (script 6516) and the flinch
  volume 4541 (script 6515) overlap at the old spot (ours −7540, −3890.6, 137); ours −7950, −3900 is in 4541 only,
  −7500, −3500 in 4517 only. Self-test `ch01_fire_volume_burn_order`; probes `fireA.json` / `fireB.json` /
  `fire4517.json` in `openunderworld-work/Hazards11-ours/`.
- Expected (Wine 2026-11-20, `Hazards11-wine/ref/h2-fire*.txt`, new-game prologue, `tpv` now held for wall-clock ms):
  teleported into both at once (`h2-fire4517.txt`) or into 4517 first and then 4541 (`h2-fireB.txt`): **300 at once,
  then none in 15 .. 20 s**; into 4541 first and then 4517 (`h2-fireA.txt`): **300 at once, then again after 2.16 /
  2.10 / 3.51 / 1.33 / 2.41 / 2.98 s**, the lengths of the burn sound's seven waves (`flesh_sizzle_ss_*`, 1.197 ..
  3.773 s, a shuffled ChoiceList under an Envelope; member +64's plex 401:0xAD4 -> DTP 6559).
- Cause [O]: state 1 of 6516 (fn 8) burns (`health` 2, 300), plays the burn sound as a sequence and waits on it,
  forever; entering 4541 runs 6515 vt 70, which sends `stopOthers` on the `fireanim` channel, and 6516 vt 0 answers
  it with `STATE 2` (no state function: its threads end, 0x57C830 ScriptObject_ChangeState against the type's 3 state names). tru.exe tests the
  volumes in registration order (0x5CD520 TriggerVolume_TestInstancesInside over 0xDB6BE0 g_TriggerVolumes; Wine read: ascending uid, 4517 index 31 before 4541 index
  50), so a joint entry burns first and is stopped at once. The WineSweep10 repeat came from holds that ran out early
  (iteration-counted `tpv`): she walked into 4517 after 4541. Ours already had the order and the stop (queued to the
  next tick; tru.exe's Send 0x4A2E70 MessageChannel_Send -> 0x5D0670 MessageChannel_Post -> 0x4A3800 NtMessageChannel::Receive -> 0x796140 ScriptEvent_CallReceiver runs the receivers at once [O], not changed:
  the same result here). The difference was in `GameSound`'s script sound: Play / Play3D kept the old sound while
  its mixer voice was alive (`SoundPlayer::active`), the wait ended by the data length (`busy`); with SDL's dummy
  driver the voice never drained, so the second sound never started and the loop burnt every invulnerability window
  (ours before: 300 at 1, 228, 289, 350 ticks). tru.exe's 0x4AE380 ScriptSound_Play3D and the latent's IsActive (0x4ACC30) test the same
  sound instance.
- Fix: agent/Hazards11 d1fde0b: the still-playing test of Play / Play3D is `busy` (`src/app/game/Sound.cpp`). Ours
  after: fireA 300 at 1, 228, 367, 535 ticks (wave lengths 3.78 / 2.32 / 2.80 s); fireB and fire4517 one burn.
- Test: self-test `ch01_fire_volume_burn_order` (entry order, the second burn after the first sound, no third within
  1.15 s). Under ctest's `--no-audio` the old rule passed too (that mixer drains); the dummy-driver runs above are the
  before / after evidence. Open [U]: the receiver binding of message channels (0x4A3800 needs the referrer's handle).
- Status · Origin: Fixed (0.60.0, agent/Hazards11, 2026-11-20) · pre-existing.

**OU-SCR-007 Jellyfish first sting ~2 s after entry (WineSweep10)**
- Repro: l1_seafloor, Lara held at ours (−4680, 8850, 1532) (`GameReal.JellyfishStingOnTouch` spot).
- Expected (Wine re-measured 2026-11-20, `Hazards11-wine/ref/h3-jelly.txt`, wall-clock `tpv`, three entries from 900
  under): **the first sting 26 ms after the first entry and in the same sample as each re-entry**, then every 1.981 ..
  2.018 s (mean 1.998 s). The
  WineSweep10 delay (1.72 / 1.97 s) was the iteration-counted hold: she reached the spot later than the script assumed.
- Ours: the first sting at tick 1 (matches); the period was 121 ticks (2.017 s): the VM restarted `WAIT` from 0 each
  time. tru.exe adds the seconds to the thread timer (0x57CE50 ScriptExec_Interpret case 0x7F) and takes dt off it each update (0x57E970 cdc::ScriptExec::Update),
  so the overshoot carries over and a timer at or below 0 goes on without yielding [O].
- Fix: 6cecca7 (`src/script/Vm.cpp`): the same timer; now every 120 ticks.
- Test: `GameReal.JellyfishStingOnTouch` (at once; each gap 120 ± 1 ticks, the sum 120 per sting ± 1).
- Status · Origin: Not a bug (first sting); period fixed (0.60.0, agent/Hazards11, 2026-11-20) · pre-existing.

### Combat, AI, vehicles, physics (OU-CMB, OU-VEH, OU-PHY)

**OU-CMB-001 Head shot below a full meter** — AUDIT_B L410 (incorrect). Now `if (c.adrenaline >= 1 && !c.adrenalineMode)
c.headShotReady = true` (`Combat.cpp:1206`). Status · Origin: Fixed-verified · pre-existing.

**OU-CMB-002 AI gaps** — no jump-over (NavPower links not decoded), flyers patrol straight (VolumeGraph), mercs never
sidestep, cover flags not derived, poacher rifle mesh not drawn, shark bite damage [I] (ROADMAP L57). Status · Origin:
Open · pre-existing.

**OU-CMB-004 Valaskjalf rollers: the "stop after a burst" did not reproduce**
- Repro: l5_valaskjalf, Lara 2 s at ours (−6200, −75221), then held in grinder 6965 (ours −4895.1, −75221.3), 6964 and
  6968 (tru = ours + (−5372.7, 54581.7, 70460.1)).
- WineSweep10 (`WineSweep10-wine/ref/s4-roller*.txt`, one session): 400 at 0.82 / 1.83 / 2.85 / 3.87 s, then none
  while her position read unchanged; 6964 / 6968 none. Its `tpv` counted 1 ms sleeps (several ms each on the loaded
  machine), so how long she was really held is not known; [U] why she was not hit there.
- Re-measured (Wine 2026-11-20, two fresh sessions, wall-clock `tpv`, health refilled under 700):
  `Hazards11-wine/ref/h4-roller.txt`, `h4-roller2.txt`: **400 every 1.016 s for the whole hold** (12 hits in 12 s in
  6965, 9 on re-entry, 8 in 8 s in 6964, 9 in 6968): the 30-frame invulnerability window, no stop.
  `h5-roller-free.txt` (held 1 s, then free): hit at 2.08 / 3.08 / 4.38 / 5.43 / 6.45 s while the hit reactions
  knocked her 460 along the roller, then none once she stood at the box's side. Ours hurts on every overlap once per
  window (`GameReal.RollersCost400ATouch`) and the reaction carries her out (`roller.json`): the same rule.
- Fix: none needed.
- Status · Origin: Not a bug (agent/Hazards11, 2026-11-20; 0.60.0) · pre-existing.

**OU-CMB-006 l4_ballcourt panther 6532 engages Lara from 10 950 units**
- Repro: l4_ballcourt, Lara spawned at ours (−32783, 3585), yaw −0.471, Forward 0.5..3.8 s over trigger plane 6543
  ("combat 4": dispatcher 6536 births panther 6532 and poachers 6537..6539 at 1.13 s), then standing. World probe
  output `openunderworld-work/MenuDriver11-wine/ours/idle-6543.txt` (on NVMe, `/mnt/4TBNVMEXT4/...`).
- Expected (tru.exe under Wine 2026-11-20, `tools/wine-ref/sessions/l4_ballcourt_combat.sh` from a chapter-4 save,
  tru = ours + (5881.3, −10787.3, −15435.9); traces `MenuDriver11-wine/ref/bc-idle-run1.txt`, `bc-idle-run2.txt`,
  `bc-lowercourt-run1.txt`): the same births at 1.09..1.13 s, then the panther patrols the lower court (z ≈ ours 2500)
  8500..14 000 from Lara for 70 s (two runs) and never turns to her; with Lara placed on that court it stays 2200..4600
  off for 50 s; shot with the pistols it closed to 2350 and walked away again. No blow in any run.
- Actual: Patrol, then Alert 2.5 s after the birth with Lara **10950** away, Chase, at her in 7 s, blows of 50 every
  1.50..1.72 s; she dies at 40 s.
- Files: `src/game/ai/Enemy.cpp` (senses, alert), `src/game/ai/EnemyData.cpp` (the cat's senses / guard records).
- Cause: [U], narrowed (agent/CombatFix12, decomp_all.c). The cat's senses are not the difference: its eye cone is
  11 061 / ±120° / ±60° and byte +0x44 skips the line-of-sight ray (0x664B20 EnemySense_TestTarget: no 0x493330 COLLIDE_RayQuery call when set), so tru.exe's
  own sense test would see Lara at 10 950 too, and on the lower court (2200..4600) its all-round body cone (2370) has
  her, yet it never engaged there in 50 s. tru.exe senses only targets in a sense slot: 0x664E80 EnemySense::Update returns at once
  while slot +0xA8 is empty. Slots are filled by AddSenses 0x6647C0 (each instance the PositionTracker, process +0x3730,
  active byte +0x3770, returns within max(eye +0x10, body +4, s16 +0x16, s16 +0x38) = 0x661000 Max4_Short, valid by 0x64C040 Senses_IsTargetValid) or
  unconditionally for Lara by 0x664A30 EnemySensesControl_SenseLara (from Investigate 0x61DD10 EnemyBehavior_Investigate_vf13_OnMessage, 0x61E630 EnemyBehavior_Search::HandleMessage, 0x623D40 Enemy_InvestigateDisturbance: a disturbance message of type 3
  from Lara inside 0x616190 Enemy_GetDisturbanceRange's range). Who sets +0x3770, and what in the Behavior tree turns a sensed Lara into an
  attack for this cat (it saw her on its court without attacking), are not traced. Ours: `perceives` → `notice`
  straight from Patrol.
- Fix: none made. Next: trace the +0x3770 writer and the patrol → combat transition (Behavior process +0x1210), or log
  slot +0xA8 / flags +0x84 of 6532 under Wine. Test: proposed: a World test of the probe's placement, the panther not in
  Chase / Attack within 60 s while Lara stands past 6543.
- Status · Origin: Reproduced (Wine, three runs) · pre-existing.

**OU-CMB-007 Pistol refire and damage**
- Repro: same encounter; Lara at ours (−20981, 9412) on the lower court, target lock + fire held (World probe:
  `MenuDriver11-wine/ours/pistols-6543.txt`, draw 7.0 s, aim 7.3 s, fire 7.5..20 s).
- Expected (Wine 2026-11-20, `MenuDriver11-wine/ref/bc-pistols-run1.txt`, G + H held 7.2 s at panther 6532, health
  700): a hit every **281.0 ms** (21 intervals, 252..302 ms), hands alternating; damage 27.28 / 28.19 / 27.99 / 27.40 /
  26.77 / 26.17 at 2350..3460 away, then 25.50..25.61 at 3623..3646, one extra 9.60 between two regular hits;
  poacher_long_range 6537 at 1834: 27.13.
- Actual: `WeaponDef::refire` = the fire clip's 10 keys / 30 = **333.3 ms** (shots exactly 20 ticks apart);
  `WeaponDef::damageAt` linear 40 → 30 over 0..4000 gives 34.1..30.9 at those distances (35.4 at 1834).
- Files: `src/game/Combat.cpp` (`refire`, `damageAt`, `strike`).
- Cause: refire: wp_handgun's anim patterns 0 / 83 play combat_fire_overlay / _left (8 keys, event 0x75 at frame 0, hand
  byte 0 / 1); combat_pistol_RfireA / LfireA (10 keys, also carrying a 0x75) have no pattern. 8 keys = 266.7 ms, the
  next shot starting on the following game frame: 281 (252..302) at Wine's ~16 ms frames [I: the frame]. Damage:
  0x6C64D0 Weapon_HitscanHit's falloff is ours (ammo data +0x1C / +0x28 / +0x2C = fire record +4 / +0x10 / +0x14 over 0 / S+0x20 / S+0x18,
  only with record byte +0x1C set; distance muzzle → hit point), but the enemy's hit handler 0x63AD50 Enemy_ApplyHitDamage_63AD50 → 0x63AAA0 Enemy_ApplyHitDamage →
  0x62DBD0 EnemyTuning_ScaleDamageByHitType then multiplies by a percentage of the record 0x620440 Enemy_GetDamageRecord returns (list node +0x5C, 0x616D70 EnemyList_FindDamageRecord): +0x838 for a
  hit with +0x6E set (head shot: 10000 for cats / soldiers), else by class +0x50 (6 / 10 / 13 / 14 / 16 → +0x820 /
  +0x824 / +0x828 / +0x83C / +0x840), else by type +0x64 (1 / 2 / 3 → +0x814 / +0x81C / +0x818). cat_panther: type 1
  (bullets) 80 %, type 2 (shotgun) 75 %; poachers 75 / 300 %; mercs 120 / 300 %; thralls 60..80 / 130..160 %; yeti 40 %
  (AiReal.Survey). Ours ignored it: 0.8 × (34.1..30.9) = 27.3..24.7 against tru.exe's 27.28..25.5, poacher 0.75 × 35.4 =
  26.5 against 27.13; the remaining ≤ 0.8 is [I] the distance (the trace has instance origins, tru.exe the muzzle → hit
  point). 0x63AD50's own factor (+0x810 for Lara within s16 +0x85C) is 0-range in every enemy record. The 9.6 hit is [U].
- Fix (agent/CombatFix12): `WeaponInfo` pistols fire clip = combat_fire_overlay (`WeaponDef::refire` 8 / 30);
  `EnemyTuning::DamageScale` decoded from node +0x5C and applied in `Enemy::onHit` (0x62DBD0 order). Tests:
  `Ai.DamageScaleByHitType`, `AiReal.DecodedSensesAttacksDeaths` (panther 80 / 75, poacher 75 / 300 / 10000),
  `CombatReal.DecodedCombatNumbers` (refire 8 / 30, the overlay's 0x75). Ours not re-probed in play; reload, draw and
  the other weapons stay unmeasured (the save carries pistols only). The regenerating thrall's down-body path
  (0x682490 EnemyState_RegenerateDeath::FilterHit) and darts are left unscaled [I: not traced].
- Status · Origin: Fixed (agent/CombatFix12, 2026-11-28) · pre-existing.

**OU-CMB-008 l4_ballcourt poachers and door 6505**
- Repro: as OU-CMB-006, 120 s standing.
- Expected (Wine 2026-11-20, `bc-idle-run1.txt`): poachers 6539 and 6538 walk to the pole-lever door 6505
  (`ca_rb_wall_hpole_door`, crush 200, GAMEPLAY.md hazards table) and die there at 27.8 s / 38.5 s, each by 200, 200 and 100
  within 33 ms, then fall to the floor below (z −12226 against −11901); in run 2 6539 came near the door again
  and both lived 70 s. No poacher fired at Lara in three runs. Batch 12 (2026-11-28, `CombatWine12-wine/ref/bc-idle.txt`,
  `tools/wine-ref/sessions/l4_ballcourt_poachers.sh start`): again, 6539 at **24.7 s**, 6538 at **42.7 s** after the
  walk began, each by 200 + 200 + 100 within 33 / 83 ms (two runs of three now).
- Actual: 6538 Idle, 6539 / 6537 Patrol elsewhere; all alive after 120 s; nobody goes near the door.
- Files: `src/game/ai/Enemy.cpp` (patrol paths / zones), `src/game/Hazards.cpp` (crush plates against enemies).
- Cause: [U]: which path / zone sends tru.exe's poachers to the door, and whether the crush comes from the door
  moving or from their walking into its plate, are not traced.
- Fix: none made. Status · Origin: Reproduced (Wine, two of three runs) · pre-existing.

**OU-CMB-009 l4_ballcourt poachers against panther 6532**
- Repro: as OU-CMB-006, Lara standing past plane 6543 for 70 s.
- Expected (Wine 2026-11-28, `CombatWine12-wine/ref/bc-infight-run1.txt`, `bc-watch-states.txt`, `bc-shot-run1.txt`;
  `sessions/l4_ballcourt_poachers.sh`): from 12.3 s after the walk began the poachers shoot the panther: **47 hits of
  9.60** to 69 s (700 → 277.6), as pairs **159..188 ms** apart (19 pairs, the fire record's gap of 5 frames) or singles,
  bursts **1.91..2.30 s** apart (median 2.04; 1.0 / 2.9 / 5.1 s once each); the panther was dead (health 0) 4 s later.
  The panther sat in EnemyBehavior_Combat (vftable 0x85686C) at 1169 from poacher_long_range 6538 (Idle) and 2375 from
  6537 (Patrol / PatrolAttack 0x85758C) and did not move from 16 s on. Run 2 (`bc-idle.txt`): the panther lost 32
  (one 40 bullet at its 80 % bullet share, enemy data +0x5C, 0x62DBD0 EnemyTuning_ScaleDamageByHitType) before 6539 / 6538 died at the door
  (OU-CMB-008); no more infight with 6537 alone.
- Actual: ours targets only Lara (`src/game/ai/Enemy.cpp`: no enemy-to-enemy target); the panther charges her
  (OU-CMB-006), the poachers never shoot it.
- Cause: [U] what makes the poachers and the panther enemies of each other (an EnemyTargeting 0x85A1E8 process,
  ctor 0x653750 EnemyTargeting::EnemyTargeting, or combat 4's script) and why a poacher hit costs it 9.60 (40 x 0.8 x 0.3?) is not traced. Probably
  also why tru.exe's panther ignores Lara (OU-CMB-006): it is busy with the poachers.
- Fix: none made. Status · Origin: Reproduced (Wine, one of two runs) · pre-existing.

**OU-CMB-010 Panther blow mix and period**
- Repro: l4_ballcourt combat 4 born, Lara at tru (−16373, 1457, −12900) (ours (−22254, 12244, 2536)) next to the
  standing panther 6532, health refilled under 300/600.
- Expected (Wine 2026-11-28, `CombatWine12-wine/ref/bc-shooter-watch.txt`, `bc-shooter-fight.txt`, run 2 of
  `sessions/l4_ballcourt_poachers.sh`): the panther 300 off, not moving, hurts her by **50 / 100 / 125**: 30 s
  `fight` 7 x 50, 7 x 100 (14 blows, mean **2.25 s** apart, 0.70..4.10); 21 s `watch` 5 x 50, 2 x 100, 6 x 125 (12
  blows over 20.7 s, mean **1.88 s**). Its decoded records: 50 static1 (cooldown 4), 100 static2 (4) / 90_right (5),
  125 moveto (5) / lunge (4) (`tools/wine-ref/ours/enemytypes.cpp` dump, `CombatWine12-wine/ours-enemytypes.txt`).
- Actual: ours plays only simple_attack_static1, **50** every 1.50..1.72 s (World probe, `MenuDriver11-wine/ours/idle-6543.txt`;
  `EnemyData.cpp` melee record pick, `Enemy.cpp` attackCooldown 0.5 s after the clip).
- Cause: [U] tru.exe's choice among the attack records (cooldown per record, distance / angle) is not decoded.
- Fix: none made. Status · Origin: Reproduced (Wine, one run, 26 blows) · pre-existing.

**OU-CMB-011 poacher_long_range fire cadence and Lara's hit window**
- Repro: as OU-CMB-010 (Lara on the lower court in view of poacher_long_range 6537 2950 off / 6538 1080 off).
- Expected (Wine 2026-11-28): every hit on her is **40** (= record +0x6C's damage; 6537 / 6538 carry +0x68 45 x 1,
  cooldown 2, without a shot clip, and +0x6C 40 x 3, gap 5, cooldown 10). Run 2 (`bc-shooter-fight.txt`, 6537 the only
  poacher alive): single 40s **2.12..4.45 s** apart (8 in 21.8 s). Run 1 (`bc-shot-run1.txt`, panther dead, three
  poachers): 40s in pairs **161..186 ms** apart (12 pairs) or singles, **1.91..2.62 s** apart, twice 4.6 / 5.0 s, once
  120 in one 5 ms sample. Hits close together all count: 40 + 40 at 161..186 ms (12 times), 40 → panther 50 after
  121 / 132 ms, panther 100 → 40 after 65 ms.
- Actual: ours fires +0x6C as a burst of 3 at 167 ms, then cooldown 10 s and reload (`Enemy.cpp` Mode::Fire, readyFire);
  `Health::damage` (`Combat.cpp`) drops a light hit inside 1 s of the last (same priority), so at most the first
  shot of a burst and no panther blow within 1 s of a shot lands.
- Cause: [U] the fire record's cooldown use (2..4.5 s observed against 10) and which hits tru.exe's 30-frame window
  (M111: hazards hit 1.0 s apart) really filters; enemy hits pass it in every trace.
- Fix: none made. Status · Origin: Reproduced (Wine, two runs) · pre-existing.

**OU-CMB-012 Poacher patrol walk speed**
- Repro: l4_ballcourt combat 4 born, 70 s.
- Expected (Wine 2026-11-28, `bc-infight-run1.txt`, `bc-idle.txt`; speeds over 100 ms samples above 30 units/s):
  poachers 6537 / 6538 / 6539 walk at median **199..207** units/s (p90 226..258) in both runs.
- Actual: ours **264..269** median (p90 272..289; `MenuDriver11-wine/ours/idle-6543.txt`): the Walk role
  `combat_walk_forward` (root 297 units/s).
- Cause: [U] tru.exe's patrol walk clip / rate (the patrol record's move set) not traced. The panther's run matches
  (tru p90 2416..2455, ours 2510; median 1825..2020 / 2030).
- Fix: none made. Status · Origin: Reproduced (Wine, two runs) · pre-existing.

**OU-VEH-001 Motorcycle unmeasured** — brake strength, slopes, coasting, top speed, pit jump, crash rules, water,
ramming, dismount position, respawn with the bike (ROADMAP L77, L96; Wine session in REFERENCE_COMPARISON
"Unmeasured"). Status · Origin: Open · pre-existing.

**OU-VEH-002 Driving the yacht: known limits** — the helm is ours (tru.exe's yachts stay at anchor), so nothing here
can be compared with the original. Limits of the first version (docs/GAMEPLAY.md "Driving the yacht"):
- Seated pose borrowed from the motorcycle's slow riding clip; the wheel does not turn; on the flybridge her shins
  sink a little into the bench cushion.
- No foam trail: the wake is the Enhanced water wave field only (five pressure patches; a faint V in the normal
  view, clear in `--water-debug 6`), nothing with Original water.
- The edge of the playable sea is not drawn: she slows and stops.
- The chapter's end cinematic 110_tha_yachtexit hides the real yacht and shows its own at the anchorage, wherever the
  yacht was left [O data: `instance` 12 on 2566 at the cinematic's start; `ProgressionReal.Chapter2EndsWithTheYachtDrivenAway`
  covers that the chapter ends, not the picture].
- The hull's own heave against the drawn sea is not part of this (OU-WAT-006 / -007).
Status · Origin: Open (limits) · new-feature defect.

**OU-PHY-001 Joint model gaps** — fixed joints and body-A motion not simulated; uber body A is the world; types 5 / 7 on
moving bodies (ROADMAP L54, "Planned: Jolt" step 1; `Objects.cpp:694`, `:826`). Plates' Havok motor numbers [I].
Fixed joints: ecf03db. Body-A motion (agent/Joint8): body B's pose follows body A's (recursively), live fixed joints pose
body B on body A also once it is freed, freed riders hang about the pivot their body A carries; [I] body A's motion is
not fed into the Jolt joint body's dynamics and a fixed rider does not add its mass. Test:
`ProgressionReal.PrologueRingDoorPulledOffByTheGrapple` (ring hinged to the leaf, < 20 apart at the pivot).
Status · Origin: Fixed-verified (0.56.0, merge 02b7a09) · pre-existing.

**OU-PHY-002 Push speed fitted to one trace** — push blocks and Thor mechanisms: proxy mass 0.125 × object mass [I], law
fitted to one block trace (ROADMAP L87, REPORT §6, §8.4). Status · Origin: Open · pre-existing.

**OU-PHY-003 Loose bodies without a physics record: damping unproven** (VERIFICATION.md V020, batch 10)
- `src/physics/Physics.cpp:734-736` gives every loose body 0.01 / 0.01 per frame, citing the template constructor
  0x4DD820 PhysicsBodyTemplate_Init (`+0x100` / `+0x104` = 0.01). The integrator 0x4EFB20 PhysBody_Integrate reads `+0x154` / `+0x158` (0x4EFC5E (in PhysBody_Integrate), 0x4EFCCB).
- No instruction path copies `+0x100` / `+0x104` there: the template is built by the physics-instance factory
  0x4E9590 PhysicsWorld_AllocBody (0x4E95C8 (in PhysicsWorld_AllocBody)), whose pooled objects use `+0x154` / `+0x158` as list links (0x4E9AA7..0x4E9AE0,
  0x4DD44C..0x4DD491); every writer of a body's damping goes through 0x4D8D00 RigidBody_SetLinearDamping / 0x4D8D20 RigidBody_SetAngularDamping and none loads a template
  field (callers listed in verification.tsv V020).
- Bodies with a record take its values (V019, 0.01 in every record read), so only record-less bodies are in doubt.
- Needed: a Wine read of `+0x154` on a body spawned without a physics record. No behaviour change made.
- Status · Origin: Needs-Windows-ref · pre-existing.

### Tests and docs (OU-TST, OU-DOC)

**OU-TST-001 No section end to end** — at the audit: chapter legs per section 6/2/2/4/3/2/3/4/3/1/3/1/4/5/3/3/1/2/4/7/0,
14 parked scenarios (ROADMAP L100, SELFTEST.md L523-551). Parked since: 11 at 0.58.0, **1** at 0.59.0
(`tests/selftests/known_gaps/ch13_temple_block_topple.json`; batch 10 unparked the rest, docs/audit/PROGRESS.md).
Batch 11: the prologue's legs do not chain (from the bedroom floor into the beam pocket, C01-05, and the molding /
chest route, C01-09 / C01-10, have no input route), so chapter 6 was chained from its start instead
(`ch18_container_climb`: bow, the first fight, two container climbs). Batch 12 unparked it: tru.exe under Wine makes
the jump to the three-high stack (take-offs 1151.3 .. 1466.3 short of its rim caught by S296's re-aimed arc, 1487.7
not: the capsule entry's 1581 from her root at the press); ours had rushed onto it (S535 for any capsule-entry hit)
and now arcs on the result record's flag-2 rule. No known-gap scenario is parked now. Status · Origin: Open ·
pre-existing.

**OU-TST-002 Autopilot does not fight** — blocked ch11 (spiders) and ch18 (deck fights) legs (REPORT §7-8). Fixed in
batch 11: autopilot line `fight [R] [SECONDS] [all]` (`src/app/game/Autopilot.cpp`, docs/SELFTEST.md): target lock +
fire on the enemies aware of her (or all), backing off / closing in when blocked, the thrall finishing move, a health
pack when low. Verified by `ch11_stairhall_spiders` (seven spiders killed on the way to checkpoint 4699) and
`ch18_bow_deck` `the_first_soldiers` (generators 7661 / 7662 killed with bolts); both fail with the fight lines
replaced by waits. The ch11 thrall fight stays unplayed (OU-CMB-005: the thralls do not appear); the ch18 container
climb was the next gap (`ch18_container_climb`, unparked in batch 12). Status · Origin: Fixed · pre-existing (test-tool gap).

**OU-DOC-001 Chapter matrices stale**
- `docs/matrix/NN_*.md` keep rows `NOT IMPLEMENTED` for mechanics that landed in 0.42-0.46: chimney jumps (C08-05,
  C08-32, C12-10, C14-14, C14-27, C17-28, C17-35, C17-38 vs ROADMAP L79), jar treasures (C08-09, C08-20, C12-02,
  C12-05, C13-18, C14-18, C16-06 vs ROADMAP L80, 179 treasures), swan dive (C03-23, C05-10, ch05 "Swimming" vs L82),
  under-water dodge / jellyfish (C02-06, C02-08 vs L82), melee (C05-06, C07-33 vs L83), situational adrenaline (C03-35,
  C06-05 vs L81) [O grep]. REPORT §7 says rows changed only where a leg exercised them, so these are "not exercised
  in the chapter", not "missing".
- Raw grep over the 21 files: VERIFIED 6, IMPLEMENTED (tested) 134, IMPLEMENTED BUT UNVERIFIED 318, PARTIALLY 323,
  NOT IMPLEMENTED 67 (counts include secondary tables, so they differ from the headline 9 / 135 / 282 / 145 / 88 in
  `docs/underworld_chapter_gameplay_matrix.md`).
- Fix: relabel with a distinct status ("implemented, not exercised here").
- Fixed 2026-11-16 (DocDrift, f3bd9d0..34535f1): chapters 02-21 and the master matrix were refreshed row by row against
  the baseline's passing tests. Totals moved from 9/135/282/145/88 to 9/146/398/99/7 (+2 n/a) of 661 rows. The 7 rows
  still NOT IMPLEMENTED are C03-31, C10-06, C11-27, C12-08, C13-22, C15-02 and C16-21.
- Status · Origin: Fixed-verified · doc drift.

**OU-DOC-002 Contradictions between docs** [O]
- ROADMAP L46 "Mus! music sequencer not implemented" vs L64 music row Tested and AUDIO.md L401.
- REFERENCE_COMPARISON M17 status "differs: slide trigger" vs Differences #4 "done 2026-11-10".
- GAMEPLAY.md "Deviations" (L4387-4428): grapple "Not done: wall-running/rappel, pulling mounted objects", "Hair is
  rigid", "aiming from ledges / poles / ladders" missing, "Saves do not store weapons" vs ROADMAP L74 / L86 (grapple
  rappel, wall run, pulls), L31 (Verlet hair), L81 (one-handed hang shooting), L92 (loadout saved).
- ROADMAP L66 "enhanced water does not use the RT reflection path" vs RENDERING L203 (`water_rt.frag` replaces SSR).
- ROADMAP L54 "Lara does not push loose bodies" vs "Planned: Jolt" step 1 ("Lara's velocity-driven proxy shoves loose
  bodies").
- ROADMAP L95 "Natla cannot be hit (script vt 22)" vs REPORT §7 "Mjolnir hits do reach Natla's script".
- ROADMAP L55 lists both the whole-scene neighbour join cost and the per-unit residency numbers.
- `tests/selftests/ch07_cliffclimb_boat_swell.json` note and GAMEPLAY.md L1726-1727 "deck between z 78 and 154 (150–159
  on the waves alone)": a 20 s series from the same start measures her root on the deck −151 .. 420 (swell) and
  −25 .. 382 (waves alone) (OU-WAT-006 repro); the quoted ranges cover only the first seconds.
- Fix: one doc pass correcting each against the code.
- Mostly fixed 2026-11-16 (DocDrift, 550830a, b4c1dba, 4b58147): ROADMAP L46/L51/L54/L55/L66/L95/L102, GAMEPLAY
  Deviations, the ch07 deck range, RENDERING/SHADERS, TIMING, FUNCTIONS, and the Havok and CameraManager comments.
- Still open: REFERENCE_COMPARISON M17 vs Differences #4; the note in
  `tests/selftests/ch07_cliffclimb_boat_swell.json`.
- From VERIFICATION.md:
  - V049: 0x622418 is not an instruction start. The world-time-scale divide is at 0x7228E0 Lara_Update. It is cited wrongly in
    `World.cpp:580`, `Combat.hpp:376`, `SCRIPTS.md:435` and `GAMEPLAY.md:4185`.
  - V074: the `Combat.hpp:32-33` comment says difficulty table +0x08 / +0x14 are unread. They are read, by 0x6E7960 Tailoring_GetLaraMaxHealth,
    0x702F5E (in Player_ApplyFallDamage) and 0x75E600 (in PSCAF_GrabHelperObject_Enter) (behaviour is already correct).
- tru_gog.csv rows 24 / 78 were fixed in 207426b.
- The World.cpp:877 comment edit in 207426b was itself wrong. CameraManager "+0x54" is both the field holding the
  committed mode and vtable slot 21 (docs/re/CAMERA.md). STRUCTURES.md and ENGINE_ARCHITECTURE.md were corrected on
  main. The World.cpp / Game.hpp comments are being corrected on branch agent/PlatformCam-2.
- Status · Origin: Open · doc drift.

**OU-DOC-003 Batch 10 assembly checks: citation errors and unmentioned branches** (VERIFICATION.md, batch 10)
- Wrong addresses (behaviour right): mirror negation `0x4428A0 AnimLayer_PlayPattern` → 0x441FB0 AnimLayer_StartClip (`src/game/Player.cpp:306`,
  Game.hpp:422; V048); time-scale ramps `0x5DA1C0 GAMELOOP_DrawFrame` → 0x5DA230 GAMELOOP_UpdateTime (`World.cpp:618`, `Combat.hpp:374`; V050); the
  world-scale divide `0x622418` → 0x7228E0 Lara_Update is still cited (`World.cpp:619`, `Combat.hpp:376`; V049, also OU-DOC-002).
- Wrong description: `Physics.cpp:734` calls 1.1538 "30 / 26 frames" of step; in 0x492B80 PHYSICS_StepWorld it is the lag threshold
  that feeds the overrun accumulator `[0xA0381C g_PhysicsOverrunAccum]` (V024).
- Incomplete chains: 0x5CD520 TriggerVolume_TestInstancesInside reaches 0x5F29A0 CameraManager::EnterTrigger / 0x5F2A70 CameraManager::LeaveTrigger through CameraManager vtable slots 27 / 28 (0x5CD683 (in TriggerVolume_TestInstancesInside) /
  0x5CD6AE), not direct calls (`World.cpp:971`); 0x6391F0 EnemyBehavior_CloseCombat_CanRun reaches 0x660640 Enemy_IsTargetReachable through 0x60E4C0 Enemy_IsTargetReachableAquatic (`Enemy.hpp:137`).
- Branches the comments omit [U each]: 0x601D30 LaraCamera_ApplyModeAndTriggers applies one more record, the trigger list's vt+0x14, after the
  priority != 0 triggers (0x601E91..0x601EAF); the active trigger list holds at most 4 (0x5E85B9 (in CameraManager_AddActiveTrigger)), ours is
  unbounded; 0x6FF040 Grapple_GetTargetPoint lets queries 0xDE / 0x159 (before) and 0x158 (after, player flag bit 6) replace the instance's
  `+0x20` plus query-0xDB grapple point (`Combat.cpp:1130`); 0x6108A0 EnemyBehavior_CloseCombat_RollSlot gives both children the slot when r ≥ +0xC + +0xD
  (1 in 101 for blueshark 50 / 50).
- Fix: comment corrections only, plus a decode of each [U] branch before any behaviour change.
- Done (agent/Contradict11): Player.cpp / Game.hpp cite 0x441FB0 AnimLayer_StartClip (0x442786 (in AnimLayer_StartClip) / 0x44278E fchs); World.cpp / Combat.hpp
  cite 0x5DA230 GAMELOOP_UpdateTime for the ramps and 0x7228E0 for the divide; Physics.cpp calls 1.1538 the lag threshold of the overrun
  accumulator and labels the record-less damping [I] (OU-PHY-003); World.cpp names the vtable slots 27 / 28 and the
  vt+0x14 record [U], and the 4-entry trigger list [U]; Enemy.hpp gives 0x6391F0 -> 0x60E4C0 and the both-children
  slot (Enemy.cpp already took Circle there [I]); Combat.cpp notes 0x6FF040's query 0xDE / 0x159 / 0x158 overrides [U].
  No behaviour change; the [U] branches stay undecoded.
- Status · Origin: Fixed (0.60.0, agent/Contradict11) · doc drift.

**OU-TST-003 Loaders lack synthetic rejection tests** — listed per format in each `docs/formats/*.md` "Validation"
section (FormatDocs, 2026-11-16): UI font / RAW / UTF-8, bigfile index, texture palette / format, mesh index /
primgroup / declaration, skeleton parents and counts, anim graph, script parse, level nav / portal / irradiance, `.sch`,
corrupt movies.
- Fix (agent/Formats12, cc4ee26): synthetic tests build the bytes, corrupt one field at a time and check the loader
  rejects it (throws `cdc::FormatError`, returns nullopt or drops with a warning), then loads again once restored:
  `Texture.RejectsPaletteAndUnknownFormat`, `Model.CorruptMeshesAreDroppedWithAWarning`,
  `Model.MaterialTextureEntryOutOfRange`, `Level.RejectsMalformedNavPortalsIrradianceAndLightDtps`,
  `AnimGraph.RejectsMalformedRecords`, `Anim.SkeletonRejectsBadCountsAndParents`, `Collision.LoaderRejectsMalformedMeshes`,
  `Physics.LoaderRejectsBadCountsAndParents`, `ScriptParse.RejectsMalformedScriptTypes`,
  `MovieSchema.MalformedLinesAreSkippedNotFatal`, `Video.RejectsMissingAndCorruptFiles`,
  `Bigfile.RejectsCorruptIndexAndRecords`, `Art.ParseFontRejectsBrokenDtps`, `Art.DecodeUtf8EdgeCases`,
  `Art.LoadRawRejectsBrokenImages`, `Art.LoadSonarMapRejectsBrokenMaps`, `Art.LoadArtAndRewardsRejectMissingData`,
  `Fx.ObjectFxRejectsMissingOrShortObjects`, `Importer.ParsePeRejectsCorruptImages`. All pass in RelWithDebInfo and
  under Debug + ASan/UBSan. Each Validation section names its test (540c789).
- Loader bug found: `importer::parsePe` dereferenced an empty optional when the image ended right after `PE\0\0`; it
  now returns "not a PE image" (e305dee). No other loader crashed or accepted the corrupt input.
- Left without a synthetic test (named in the Validation sections): hair-chain index rejections, skin-palette and
  terrain rejections, the ZIP deflate path; effects still read out-of-range values as zero by design.

Status · Origin: Fixed (agent/Formats12) · pre-existing.

**OU-TST-004 Ctest failures 0.62.x shipped with** — main 3fc7761 failed 10 entries that passed at 0.61.0. Each was
checked against the two 0.62.0 changes by disabling one at a time (agent/Regress13):
- `render_golden_cliff_water_{original_vk,enhanced_vk,enhanced_gl}`: mean_abs 28, 15.9 dB. With the spawn camera
  clock line disabled (`World::updateOrbitCamera`, 7 s at a reset, tru.exe 0x5FF7F0 LaraCamera_Reset, Wine camclock_birth, f348752)
  all three pass, so the clock alone moved them: the camera is pitched flatter from the spawn. Re-blessed (6fb6b3e),
  old | new viewed: same deck and water per mode, horizon lower.
- `GameReal.PillarJumpLeavesASolidShaft`: the camera now turns at once, and the pillar reads the stick as on screen
  (cond 0x195); the test steered with world +x. It climbs with screen up now (abf512e).
- `game_selftest_ch04_gate_room` `roll_through_the_door`: x -4001.9 for min -4000, the step ending mid-roll; passes
  with the clock disabled. The step waits 1 s for the roll to end (abf512e).
- `game_replay_{valgrind_cog_gem_insert,ballcourt_pole_lever_block,ballcourt_calendar_handle_turn,baldrs_plates_gate}`:
  still failed with the clock disabled, so the move-stick filter (tru.exe 0x483520 StickRateFilter_Update) moved them; re-recorded from
  their plans, every downstream expectation unchanged (4463ad7).
- `game_selftest_grapple_swing` `jump_off`: not a regression; the expectation was set to the Wine take in 1e47f28
  without the mechanism behind it. Parked as OU-GRP-006 (de56541).
- Result: full ctest `-E game_vulkan_rt_smoke` in a private KWin, 1205 / 1205 passed (18 skipped by design).
  `--traversal chart` over every self-test JSON but engine (same binary): 86 / 136 with main's JSONs, 87 / 136 with
  these (grapple_swing passes; nothing else changed).
Status · Origin: Fixed (agent/Regress13) · regression.

**OU-TST-005 Ctest ou-game entries read the user's XDG dirs** — `game_replay_*`, `game_render_rate_smoke`,
`game_input_replay_smoke`, `game_vulkan_rt_smoke`, `vulkan_lavapipe`, `movie_intro_screenshot` and `viewer_*` ran
with the caller's XDG environment, so ou-game read (and could write) `~/.local/share/openunderworld/saves/profile.json`.
Fix (657e951): `XDG_DATA_HOME` / `XDG_CONFIG_HOME` / `XDG_STATE_HOME` under `<build>/xdg-test`, appended to each
entry's ENVIRONMENT. Checked with `strace -f` over three of them with no XDG variables set: profile.json opened under
`xdg-test/data`, nothing under the user's dirs.
Status · Origin: Fixed (agent/Regress13) · pre-existing.

### Save / load (OU-SAV)

**OU-SAV-001 Bedroom doors not restored exactly after quickload** (fixed on agent/GapsB10)
- Repro: self-test `tests/selftests/save_load_bedroom_doors.json` (SelfTestBrief, 4594f2c; was in `known_gaps/`).
- Actual: `save.differs = ["dynamic 4526", "dynamic 4376"]` (`ma_uo_bedroom_door`). Their own motion is tiny
  (body.z −0.003 / −0.006), but the difference persists 2, 5 and 30 ticks after the load. Every other state part
  matches.
- Comparison: the same steps on the l1_seatop yacht and in l1_baldrs_tomb restore exactly.
- Cause [O, hex dump of both snapshots]: no state differed. Each door has two colliders (the leaf on its slide and the
  ring hinged to it), and `World::stateParts` named both `dynamic <uid>`; SelfTest's `save.restored` pairs parts by
  name, so the leaf's part after the save was compared with the ring's after the load. Both transforms were
  bit-identical after the load at every tick dumped (73, 120).
- Fix: parts are `dynamic <uid> <ordinal>` (the collider's ordinal among its object's). `save_load_bedroom_doors`
  passes and moved out of `known_gaps/`; `save_load` still passes.
- Status · Origin: Fixed · pre-existing.

**OU-SAV-002 Checkpoint respawn at a fresh unit load** (found by `ChaptersReal/CheckpointRespawn.*`, P4-1)
- Repro: `OU_GAME_DIR=… ou_progress_tests --gtest_filter='ChaptersReal/CheckpointRespawn.*'`; each checkpoint goes
  through a save game into `World::setCheckpoint` and `World::respawn` loads its unit in a World of its own. 288 of 313
  rows stay; the 25 others are listed with their observed reason in docs/CHECKPOINTS.md.
- tru.exe reference [O-runtime, Wine 2026-11-20, `tools/wine-ref/sessions/checkpoint_respawn.sh`]: the checkpoint id
  written to the player's level data (*0xC59264 g_GameState +0x90, which 0x5D40C0 LEVEL_SpawnPlayerAtCheckpoint reads) before a `wmem goto` births her exactly on
  that intro at a fresh load; `ref rec` from the goto on. Traces in `/mnt/4TBNVMEXT4/openunderworld-work/Respawn11-wine/ref/`.
- (a) Fixed: under-water intros (l1_seafloor 234, l1_norse_hallway_a 779, l2_flushtunnel 2505 / 2506, l2_maproom 2593,
  l7_arctic_sea 9112 / 9221 / 9222 / 9224, l7_helheim_hall01 9170) put Lara on the floor 490..970 below the intro
  (`Player::spawn` dropped every spawn onto the floor up to 1000 below). tru.exe at l1_seafloor 234: born swimming on
  the intro (air counting down from 4000, water top found), velocity −2.84 / frame decaying to 0, 13.4 units lower
  after 0.9 s. Ours now keeps a spawn inside a water volume, under the swim surface and more than a step over its floor,
  where it is (dry spawns unchanged); all ten stay within 1 unit of the intro's height after 60 ticks, and the test
  asserts swimming within 128 of it (was: not above it).
- (b) Measured, the original does the same (not deviations at a fresh load): l1_seatop 1000 — she falls 197 onto the
  deck in 0.3 s and the sinking yacht carries her 586 below the intro by 0.7 s (ours: 437 below after 2 s, the deck
  settled); l7_yggdrasil_end 8242 — drops and hangs from a handhold 414 below (ours 416, hanging); 8248 — falls 4650,
  slides off a face, lands 15889 below (ours falls 14927); l7_helheim03 8844 — slides 1890 down the face (947 lower) in
  2.4 s (ours slides). After a death the checkpoint save restores these units, which this fresh-load test leaves out.
- Expected by context: cinematics a fresh load plays (145_man_powerdown, 195_mex_lords ×5, 240_val_gate ×2,
  300_hel_mother) place her at their end; the l4_pool eitr kills at its fresh-load level (×8, docs/matrix/15 C15-01).
- Open: 8243-8245 (same pattern as 8242, not measured [I]); l2_cliffclimb 3833, small brown spider 4029 bites: under
  Wine the chapter start takes over 1.4 s after the birth (player instance gone, she is placed on the yacht), so the
  method cannot watch the spider there (spiders 4028-4030 stand 350-380 from the checkpoint at the load, as ours).
  No pinned row stays now: the list of 25 is unchanged.
- Status · Origin: Partly fixed · pre-existing.

## Triage

**Safely addressable next** (small, evidence in hand, no RE needed):
1. OU-WAT-007 dry-deck rule → restrict to buoyant loose bodies (`Player.cpp:3100`), with a test.
2. OU-WAT-006 swell clamp → decide (unclamped swell + hull rule) and rerun the `sea_swell` self-tests; pairs with 1.
3. OU-CAM-001 carry the camera focus with the platform frame Lara already rides (`World.cpp:955-978`).
4. OU-REN-002 dither the post output (no change to the LDR look).
5. OU-WAT-002 spray haze fade at the crater centre.
6. OU-DOC-001 / OU-DOC-002 doc corrections.
7. OU-PLY-003 shelf climb-out: added on agent/ShelfOut9; the Wine check of ledge 936 (agent/WineCheck10) contradicted it (tru.exe attaches at 79.0 along, plays `swim_climbout_A/_B/_C`), so it was removed and `_A/_B/_C` added; the swim query's point rule is open.
8. OU-GRP-001 throw clip lookup in the grapple DRM (data search, no exe work).

**Needs RE first** (tru.exe decode before code):
- OU-SCR-001 opcode 0x65; OU-SCR-002 vector values / `anchor` 1; OU-SCR-003 the listed natives; OU-PZL-009
  `modifiable` 7 semantics; OU-PZL-015 `multibody` 3 and the throne native; OU-SCR-005.
- OU-PLY-001 kind-1000 beam conditions; OU-PLY-002 lookahead 0x74BCF0 Ledge_WallHugShelfLookahead; OU-PLY-004 ladder side jumps; OU-PLY-006
  query 96 reach; OU-PLY-010 free hang / beam drops; OU-SWM-001 port 0x755A00 PSCAF_AnalogLocomotionVelocity_Update.
- OU-PZL-006 / -007 / -008 / -010 / -014 (joint and freed-section rules: C-JOINT), OU-CAM-002 (swim focus records), OU-CAM-003 VehicleCamera,
  OU-AUD-003, OU-REN-003 face materials, OU-REN-006.

**Needs Windows / Wine runtime measurement** (sessions listed in REFERENCE_COMPARISON "Unmeasured"):
- OU-GRP-002 swing, OU-GRP-005 rope weight on lever 6695, OU-SWM-001 / -002 turn rates, OU-PLY-005 / -007 /
  -008 / -009, OU-PZL-002 take-off spot, OU-VEH-001 bike, OU-PHY-002 push speeds, OU-AUD-002 reverb A/B,
  OU-REN-001 sky A/B against `orig_ch2`.

**Needs a hand-test / repro on current HEAD** (no code change until seen): OU-WAT-012 and OU-VK-002 (not reproduced
headlessly), OU-VK-004 (user's resolution), OU-WAT-008 (look judgement), OU-VK-001 (bisect only in a GPU-reset-safe
session). Reproduced in this pass and ready for a fix decision: OU-WAT-002, OU-WAT-006, OU-CAM-001, OU-SCR-004
(OU-REN-009 fixed, OU-PLY-012 partly fixed on agent/Depen6).

## Reproduction log

Pass of 2026-11-16 on `main` a80bdb8 (agent BugRepro). Binaries: `build-AuditBaseline` (read-only). Scratch:
`openunderworld-work/re-baseline/BugRepro/` (`inner{1,2,3}.sh` = the exact runs, `sc/` scenarios and input scripts,
`logs/`, `rep/` self-test reports, `shots/` PNGs, `tex2/` scratch probes `tex2.cpp`, `ext.cpp`, `swell.cpp`).

- Session: `systemd-run --user --scope --unit=ou-bugrepro{1,2,3} -q -p MemoryMax=14G -- env -u DISPLAY dbus-run-session
  -- kwin_wayland --virtual --socket ou-bugrepro --width 1920 --height 1080 --exit-with-session ./innerN.sh`; env
  `OU_GAME_DIR`, `QT_QPA_PLATFORM=offscreen OU_DISABLE_UPDATES=1`, XDG dirs under the scratch dir (user saves untouched).
  Scopes stopped afterwards; the leaked `ksecretd` / `xdg-desktop-portal-kde` of each session went with its scope.
- Shots: `ou-game --game-dir … --renderer vulkan|opengl --width 1920 --height 1080 --no-vsync --no-overlay --no-audio
  --screenshot X.ppm …`; every gameplay-dependent shot uses `--input-script` (60 Hz fixed ticks, so `--frames N` = tick N
  and reruns give the same `sim` digest — checked: `cliff_enh_fft` twice, `aa658bbc448797bb`).
- Self-tests: `ou-game --self-test X.json --self-test-trace --renderer opengl --no-audio --no-overlay --draw-last
  --sync-loads --width 160 --height 120`; time series by steps of 0.25 s whose expectations always hold and record the
  probes' values in the report.
- Not run: `game_vulkan_rt_smoke`, anything in l1_kraken_room with RT.

| ID | Result | Key measurement |
|---|---|---|
| OU-WAT-002 | Reproduced | crater centre luma 236 vs 110 ring at entry + 0.2 s; camera-in-splash discs at + 0.4 s |
| OU-WAT-004 | Not reproduced | one global FFT sea state; foam share ≤ 0.11 % |
| OU-WAT-006 | Reproduced | played sea mean −70 vs tru.exe waves; −68.6 of it the −0.5 σ centring; clip active 2.6-3.8 % |
| z 108 / 250 gap | Explained | yacht heave phase: fixed-tick z −103.4 (FFT) vs 24.8 (procedural = Original) at tick 600 |
| OU-WAT-007 | Not reproduced off-hull | rule only reachable airborne between surface and top |
| OU-WAT-008 | Reproduced (haze) | shafts +16.4 mean luma, no beam structure |
| OU-WAT-012 | Not reproduced | RT vs SSR water luma within ±1 at four views |
| OU-REN-001 | Fixed 2026-11-19 | the unit's sky dome object (`sa_skydome_c`) was never placed; now drawn |
| OU-REN-006 | Reproduced (log) | 9 sections skipped at the bedroom start |
| OU-REN-009 (new) | Reproduced | texture 2 = fallback id of back/depth-buffer samplers (materials 8035, 10930, 9544) |
| OU-VK-002 | Not reproduced | AO difference aligned with geometry on the heaving deck |
| OU-VK-004 | Not reproduced | FG active with MangoHud, 600 generated frames, no OOM |
| OU-STR-001 | Not reproduced | stream scene ≤ 21.35 ms; after quickload 0.6 / 1.2 ms |
| OU-AUD-003 | Not reproducible | no runtime symptom |
| OU-CAM-001 | Reproduced | camera z flat for 5 s (swell) / 3.75 s (tru) while the deck heaves 79-158 / 125-247 |
| OU-CAM-002 | Not reproduced | tread camera moves 23-24 % of the bob in both sea models |
| OU-PLY-012 | Reproduced (idle) | embedded 35 units: idle 1.5 s, moved 0.0 |
| OU-SCR-001 | Reproduced | 23 stops in l3_main_bedroom; CALLU without function pointer, constructor word 21 |
| OU-SCR-004 | Reproduced | ch01 self-test, `--no-audio`: 4492 @ tick 325, 4494 @ tick 700; with audio: none |
