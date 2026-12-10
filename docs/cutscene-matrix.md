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
| 001_pro_corridor | 226 | yes | 0, clock runs | - | camera+bones 0-2 (CineValidate22) | ? | n/a | ? | ok (values) | ? | ? | ? | ? | CineReal.WineCapture* | CineFid23-scratch/sweep-fixed/sheets/001_pro_corridor.png |
| 010_pro_surprise | 339 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/010_pro_surprise.png |
| 030_med_yacht | 2514 | yes | 3, clock runs | - | camera+bones 0-2 (CineValidate22) | ? | fixed b6f2377c | ? | ok (values) | ? | ? | ? | ? | CineReal.WineCapture* | CineFid23-scratch/sweep-fixed/sheets/030_med_yacht.png |
| 040_med_ruin | 870 | yes | 3, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/040_med_ruin.png |
| 045_med_kraken | 1081 | yes | 1, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/045_med_kraken.png |
| 049_med_kraken_death | 451 | yes | 1, clock runs | 388 (co_kraken_death) | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/049_med_kraken_death.png |
| 050_med_thor | 781 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/050_med_thor.png |
| 051_med_thor2 | 2308 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/051_med_thor2.png |
| 052_med_shipapproach | 1401 | yes | 4, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/052_med_shipapproach.png |
| 055_med_merc | 983 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/055_med_merc.png |
| 060_med_natla | 3181 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/060_med_natla.png |
| 070_med_dive | 1281 | yes | 1, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/070_med_dive.png |
| 080_tha_yacht | 1219 | yes | 4, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | game_cine_water_clock | CineFid23-scratch/sweep-fixed/sheets/080_tha_yacht.png |
| 090_tha_ruins | 1192 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/090_tha_ruins.png |
| 091_tha_naga | 301 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/091_tha_naga.png |
| 092_tha_arch | 303 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/092_tha_arch.png |
| 095_tha_powerup | 715 | yes | 6, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/095_tha_powerup.png |
| 100_tha_thor | 2211 | yes | 6, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/100_tha_thor.png |
| 105_tha_powerdown | 436 | yes | 6, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/105_tha_powerdown.png |
| 110_tha_yachtexit | 1501 | yes | 4, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/110_tha_yachtexit.png |
| 120_man_vault | 2277 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/120_man_vault.png |
| 130_man_study | 1965 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/130_man_study.png |
| 145_man_powerdown | 251 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/145_man_powerdown.png |
| 150_man_pinned | 1812 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/150_man_pinned.png |
| 160_man_shot | 2869 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/160_man_shot.png |
| 170_man_exit | 2501 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/170_man_exit.png |
| 180_mex_intro | 301 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/180_mex_intro.png |
| 185_mex_calendar | 1001 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/185_mex_calendar.png |
| 186_mex_calendar_mirror | 1001 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/186_mex_calendar_mirror.png |
| 190_mex_mayan | 742 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/190_mex_mayan.png |
| 195_mex_lords | 601 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/195_mex_lords.png |
| 198_mex_thralls | 610 | yes | 1, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/198_mex_thralls.png |
| 200_mex_serpent | 1188 | yes | 1, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/200_mex_serpent.png |
| 210_mex_belt | 480 | yes | 1, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/210_mex_belt.png |
| 220_mex_exit | 1061 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/220_mex_exit.png |
| 230_val_intro | 1451 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/230_val_intro.png |
| 235_val_shaft | 550 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/235_val_shaft.png |
| 240_val_gate | 1019 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/240_val_gate.png |
| 242_val_traps | 100 | yes | 4, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/242_val_traps.png |
| 245_val_yeti | 901 | yes | 4, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/245_val_yeti.png |
| 250_val_hammer | 2261 | yes | 4, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/250_val_hammer.png |
| 260_ship_intro | 828 | yes | 2, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/260_ship_intro.png |
| 270_shp_escape | 3211 | yes | 0, clock runs | 1385 (co_fx_shp_escape) | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/270_shp_escape.png |
| 275_hel_explosion | 871 | yes | 11, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/275_hel_explosion.png |
| 280_hel_intro | 1915 | yes | 4, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/280_hel_intro.png |
| 290_hel_gate | 702 | yes | 4, clock runs | 8954 (fx_cine_lightning) | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/290_hel_gate.png |
| 300_hel_mother | 5405 | yes | 0, clock runs | 8810 (co_fx_hel_saved) | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/300_hel_mother.png |
| 310_hel_saved | 1370 | yes | 0, clock runs | 8810 (co_fx_hel_saved) | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/310_hel_saved.png |
| 320_hel_boss | 2221 | yes | 21, clock runs | 8259 (co_hell_thrall) | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/320_hel_boss.png |
| 330_hel_thralls | 1275 | yes | 21, clock runs | 8259 (co_hell_thrall) | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/330_hel_thralls.png |
| 340_hel_endgame | 5139 | yes | 21, clock runs | 8259 (co_hell_thrall) | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/340_hel_endgame.png |
| 342_hel_endgame | 3331 | yes | 20, clock runs | - | - | ? | fixed b6f2377c | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/342_hel_endgame.png |
| 343_hel_engame | 1701 | yes | 0, clock runs | - | - | ? | n/a | ? | ? | ? | ? | ? | ? | - | CineFid23-scratch/sweep-fixed/sheets/343_hel_engame.png |
