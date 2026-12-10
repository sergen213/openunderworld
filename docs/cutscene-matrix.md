# Cutscene matrix

One row per in-engine cutscene (53 cinstream streams; the 5 Bink movies are video files, not engine-rendered). Source of truth for what is
verified per cutscene; diagnosis and root causes: [cutscene-diagnostic.md](cutscene-diagnostic.md). A cutscene is **done** only when its row has
original-vs-ours comparison evidence and regression coverage, not when it plays to the end.

Reproduce ours: `ou-game --game-dir DIR --cine NAME --render-hz 30 --cine-frames F,... --screenshot out.ppm --cine-dump out.json`
(private KWin: `../openunderworld-work/CineFid23-scratch/cap.sh`). Original: tru.exe under Wine (tools/wine-ref; see the diagnostic report).

Columns: **plays** = runs to its last frame in ours (sweep, Vulkan, Original preset); **water** = water volumes the frame draws (0 = none in its
units) and whether the sea clock runs; **actors** = actors ours could not draw (log); **orig ref** = Wine reference frames exist; the per-area
columns hold `ok` (compared, matches), `fixed <commit>`, `bug` (seen, open), `?` (not compared). Evidence paths are under
`../openunderworld-work/`.

Areas tracked per row: resources/environment/visibility, water, characters/skinning/animation/root motion, camera, materials/lighting/shadows/
reflections/AO, particles, audio sync, transitions.

| stream | frames | plays | water | actors not drawn | orig ref | environment | water fix | characters | camera | look | particles | audio/subs | transitions | regression tests | evidence |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 001_pro_corridor | 226 | yes | 0, clock runs | - | camera+bones 0-2 (CineValidate22) | ? | n/a | ok (all bones vs Wine, 1530 matrices) | ok (Wine projection, FOV axis; near 16 d0ce6f49) | fixed b96a8efb (look blended at Lara's streamed position each frame) [not compared to Wine] | fixed cafd38d9 (script rain 20%), not compared [I] | ? | ? | CineReal.WineCapture*; CineReal.WineCaptureAllBonesMatchOurs; game_cine_player_look | CineFid23-scratch/sweep-fixed/sheets/001_pro_corridor.png |
| 010_pro_surprise | 339 | yes | 0, clock runs | - | - | ? | n/a | fixed 86011aec (NPC cloth simulated; Wine-checked only 270 Amanda) [I wind missing] | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/010_pro_surprise.png |
| 030_med_yacht | 2514 | yes | 3, clock runs | - | camera+bones 0-2 (CineValidate22) | bug [I]: fish 955/956/961 activated at f1 never drawn (scene copied at start) | fixed b6f2377c | ok (all bones vs Wine, 9925 matrices) | ok (values) | ? | ? | ? | ? | CineReal.WineCapture*; CineReal.WineCaptureAllBonesMatchOurs | CineFid23-scratch/sweep-fixed/sheets/030_med_yacht.png |
| 040_med_ruin | 870 | yes | 3, clock runs | - | - | ok (2 intros name object 0 = no object [I]) | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/040_med_ruin.png |
| 045_med_kraken | 1081 | yes | 1, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/045_med_kraken.png |
| 049_med_kraken_death | 451 | yes | 1, clock runs | 388 (co_kraken_death); effect proxy; disabled records, tru.exe skips them too [O static] | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/049_med_kraken_death.png |
| 050_med_thor | 781 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/050_med_thor.png |
| 051_med_thor2 | 2308 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/051_med_thor2.png |
| 052_med_shipapproach | 1401 | yes | 4, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/052_med_shipapproach.png |
| 055_med_merc | 983 | yes | 0, clock runs | - | - | fixed 32da4f15 (f786 floor) | n/a | ? | ? | ok (look at Lara: no change) | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/055_med_merc.png; CineEnvironment23-scratch/ba/ |
| 060_med_natla | 3181 | yes | 0, clock runs | - | - | ok (clips identical) | n/a | fixed 86011aec (NPC cloth simulated; Wine-checked only 270 Amanda) [I wind missing] | ? | fixed b96a8efb (look blended at Lara's streamed position each frame) [not compared to Wine] | ? | ? | ? | game_cine_player_look | CineFid23-scratch/sweep-fixed/sheets/060_med_natla.png |
| 070_med_dive | 1281 | yes | 1, clock runs | - | - | ? | fixed b6f2377c | fixed 86011aec (NPC cloth simulated; Wine-checked only 270 Amanda) [I wind missing] | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/070_med_dive.png |
| 080_tha_yacht | 1219 | yes | 4, clock runs | - | Wine camera+projection (CineWineRef23; PNGs void, X grab stale) | ? | fixed b6f2377c | ? | ok (Wine projection, FOV axis; near 16 d0ce6f49) | ? | ? | ? | ? | game_cine_water_clock; game_cine_frame_settings | CineFid23-scratch/sweep-fixed/sheets/080_tha_yacht.png |
| 090_tha_ruins | 1192 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/090_tha_ruins.png |
| 091_tha_naga | 301 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/091_tha_naga.png |
| 092_tha_arch | 303 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/092_tha_arch.png |
| 095_tha_powerup | 715 | yes | 6, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/095_tha_powerup.png |
| 100_tha_thor | 2211 | yes | 6, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/100_tha_thor.png |
| 105_tha_powerdown | 436 | yes | 6, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/105_tha_powerdown.png |
| 110_tha_yachtexit | 1501 | yes | 4, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/110_tha_yachtexit.png |
| 120_man_vault | 2277 | yes | 0, clock runs | - | - | ? | n/a | fixed 86011aec (NPC cloth simulated; Wine-checked only 270 Amanda) [I wind missing] | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/120_man_vault.png |
| 130_man_study | 1965 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/130_man_study.png |
| 145_man_powerdown | 251 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/145_man_powerdown.png |
| 150_man_pinned | 1812 | yes | 0, clock runs | - | - | ? | n/a | fixed 86011aec (NPC cloth simulated; Wine-checked only 270 Amanda) [I wind missing] | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/150_man_pinned.png |
| 160_man_shot | 2869 | yes | 0, clock runs | - | - | ? | n/a | fixed 86011aec (NPC cloth simulated; Wine-checked only 270 Amanda) [I wind missing] | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/160_man_shot.png |
| 170_man_exit | 2501 | yes | 0, clock runs | - | - | ? | n/a | fixed 86011aec (NPC cloth simulated; Wine-checked only 270 Amanda) [I wind missing] | ? | ? | fixed cafd38d9 (script rain 20%), not compared [I] | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/170_man_exit.png |
| 180_mex_intro | 301 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/180_mex_intro.png |
| 185_mex_calendar | 1001 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/185_mex_calendar.png |
| 186_mex_calendar_mirror | 1001 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/186_mex_calendar_mirror.png |
| 190_mex_mayan | 742 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/190_mex_mayan.png |
| 195_mex_lords | 601 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/195_mex_lords.png |
| 198_mex_thralls | 610 | yes | 1, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/198_mex_thralls.png |
| 200_mex_serpent | 1188 | yes | 1, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/200_mex_serpent.png |
| 210_mex_belt | 480 | yes | 1, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/210_mex_belt.png |
| 220_mex_exit | 1061 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/220_mex_exit.png |
| 230_val_intro | 1451 | yes | 0, clock runs | - | - | bug [U]: dark slab under jumping bike f~1160/1305 | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/230_val_intro.png |
| 235_val_shaft | 550 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/235_val_shaft.png |
| 240_val_gate | 1019 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/240_val_gate.png |
| 242_val_traps | 100 | yes | 4, clock runs | - | - | ? | fixed b6f2377c | ok (all bones vs Wine; torn arm is the original data) | ? | ? | ? | ? | ? | CineReal.WineCaptureAllBonesMatchOurs | CineFid23-scratch/sweep-fixed/sheets/242_val_traps.png |
| 245_val_yeti | 901 | yes | 4, clock runs | - | Wine 60/300/660 (CineEnvironment23) | fixed f9f637ec (level yeti hidden by script no longer drawn; one yeti as in Wine 60/300/660) | fixed b6f2377c | fixed 86011aec (NPC cloth simulated; Wine-checked only 270 Amanda) [I wind missing] | ? | ? | ? | ? | ? | game_cine_hidden_objects | CineFid23-scratch/sweep-fixed/sheets/245_val_yeti.png |
| 250_val_hammer | 2261 | yes | 4, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/250_val_hammer.png |
| 260_ship_intro | 828 | yes | 2, clock runs | - | Wine 260 frames (CineEnvironment23) | ok vs Wine (near sea dark in both) | fixed b6f2377c | ? | ? | ? | fixed cafd38d9 (rain 50%), 00929b15 (Enhanced rain); wake behind yacht ? [U] | ? | ? | game_cine_weather; game_cine_enhanced_weather | CineFid23-scratch/sweep-fixed/sheets/260_ship_intro.png; CineEnvironment23-scratch/bw/rain.png |
| 270_shp_escape | 3211 | yes | 0, clock runs | 1385 (co_fx_shp_escape); effect proxy; disabled records, tru.exe skips them too [O static] | - | ? | n/a | fixed 86011aec + a2e3aa46 + 33d9b7dd (NPC cloth, exe drive, reset at the 27 cut frames as Wine); all bones vs Wine; solver stretch [U] | ? | ? | ? | ? | ? | CineReal.WineCaptureAllBonesMatchOurs; CineReal.ActorClothSwingsLikeTheExe; CineReal.ActorClothResetsAtTheExesCutFrames | CineFid23-scratch/sweep-fixed/sheets/270_shp_escape.png |
| 275_hel_explosion | 871 | yes | 11, clock runs | - | - | fixed 32da4f15 (f671-871 under-ice void: clips start at camera unit) | fixed b6f2377c | ? | ? | fixed b96a8efb (look blended at Lara's streamed position each frame) [not compared to Wine] | ? | ? | ? | game_cine_camera_unit; game_cine_player_look | CineFid23-scratch/sweep-fixed/sheets/275_hel_explosion.png; CineEnvironment23-scratch/ba/ |
| 280_hel_intro | 1915 | yes | 4, clock runs | - | - | ? | fixed b6f2377c | fixed 86011aec (NPC cloth simulated; Wine-checked only 270 Amanda) [I wind missing] | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/280_hel_intro.png |
| 290_hel_gate | 702 | yes | 4, clock runs | 8954 (fx_cine_lightning); effect proxy; disabled records, tru.exe skips them too [O static] | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/290_hel_gate.png |
| 300_hel_mother | 5405 | yes | 0, clock runs | 8810 (co_fx_hel_saved); effect proxy; disabled records, tru.exe skips them too [O static] | - | ? | n/a | fixed 86011aec (NPC cloth simulated; Wine-checked only 270 Amanda) [I wind missing] | ? | fixed b96a8efb (look blended at Lara's streamed position each frame) [not compared to Wine] | ? | ? | ? | game_cine_player_look | CineFid23-scratch/sweep-fixed/sheets/300_hel_mother.png |
| 310_hel_saved | 1370 | yes | 0, clock runs | 8810 (co_fx_hel_saved); effect proxy; disabled records, tru.exe skips them too [O static] | - | ? | n/a | fixed 86011aec (NPC cloth simulated; Wine-checked only 270 Amanda) [I wind missing] | ? | fixed b96a8efb (look blended at Lara's streamed position each frame) [not compared to Wine] | ? | ? | ? | game_cine_player_look | CineFid23-scratch/sweep-fixed/sheets/310_hel_saved.png |
| 320_hel_boss | 2221 | yes | 21, clock runs | 8259 (co_hell_thrall); effect proxy; disabled records, tru.exe skips them too [O static] | - | fixed f9f637ec (natla_end hidden by script; never in view) | fixed b6f2377c | fixed 86011aec (NPC cloth simulated; Wine-checked only 270 Amanda) [I wind missing] | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/320_hel_boss.png |
| 330_hel_thralls | 1275 | yes | 21, clock runs | 8259 (co_hell_thrall); effect proxy; disabled records, tru.exe skips them too [O static] | - | fixed f9f637ec (natla_end hidden by script; never in view) | fixed b6f2377c | fixed 86011aec (NPC cloth simulated; Wine-checked only 270 Amanda) [I wind missing] | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/330_hel_thralls.png |
| 340_hel_endgame | 5139 | yes | 21, clock runs | 8259 (co_hell_thrall); effect proxy; disabled records, tru.exe skips them too [O static] | - | fixed f9f637ec (natla_end hidden by script; never in view) | fixed b6f2377c | fixed 86011aec (NPC cloth simulated; Wine-checked only 270 Amanda) [I wind missing] | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/340_hel_endgame.png |
| 342_hel_endgame | 3331 | yes | 20, clock runs | - | - | ? | fixed b6f2377c | fixed 86011aec (NPC cloth simulated; Wine-checked only 270 Amanda) [I wind missing] | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/342_hel_endgame.png |
| 343_hel_engame | 1701 | yes | 0, clock runs | - | - | ? | n/a | fixed 86011aec (NPC cloth simulated; Wine-checked only 270 Amanda) [I wind missing] | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/343_hel_engame.png |
