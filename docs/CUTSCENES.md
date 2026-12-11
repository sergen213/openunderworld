# Testing cutscenes from the launcher

Every in-engine cutscene can be played on its own, including the ones in the middle of a chapter. In the launcher's
**Game** page, put the arguments from the table into **Launch options** (`launcher.game_args`) and press **Play**.
`--cine NAME` loads the cutscene's own level unit, plays the stream with its sound and subtitles, and exits when it
ends; your graphics settings from the launcher apply. Clear the Launch options afterwards to play normally.

While a cutscene plays (as in the original game): **Esc** pauses (Space resumes); **Left Ctrl** opens "SKIP
CINEMATIC?" and **Space** confirms (001 cannot be skipped). Add `--cine-inspect` to open the cutscene inspector
(F9 toggles it; Space pauses, arrow keys step frames, Page Up / Down jump 30 frames, R restarts), or
`--cine-inspect-at FRAME` to start held at a frame, e.g. `--cine 110_tha_yachtexit --cine-inspect-at 562`.

How each cutscene compares with the original: [cutscene-matrix.md](cutscene-matrix.md).
Regenerate the list: `ou-asset cine-inventory <gameDir>` (stream, unit, seconds). The 5 Bink movies (opening,
credits) are video files and play from New Game / the chapter flow, not with `--cine`.

### Prologue: Croft Manor (burning)

| # | cutscene | level unit | length | launcher arguments |
|---|---|---|---|---|
| 001 | `001_pro_corridor` | `l3_main_bedroom` | 0:08 | `--cine 001_pro_corridor` |
| 010 | `010_pro_surprise` | `l3_main_hall` | 0:11 | `--cine 010_pro_surprise` |

### 1 Mediterranean Sea

| # | cutscene | level unit | length | launcher arguments |
|---|---|---|---|---|
| 030 | `030_med_yacht` | `l1_seatop` | 1:24 | `--cine 030_med_yacht` |
| 040 | `040_med_ruin` | `l1_kraken_entrance` | 0:29 | `--cine 040_med_ruin` |
| 045 | `045_med_kraken` | `l1_kraken_room` | 0:36 | `--cine 045_med_kraken` |
| 049 | `049_med_kraken_death` | `l1_kraken_room` | 0:15 | `--cine 049_med_kraken_death` |
| 050 | `050_med_thor` | `l1_baldrs_tomb` | 0:26 | `--cine 050_med_thor` |
| 051 | `051_med_thor2` | `l1_baldrs_tomb` | 1:17 | `--cine 051_med_thor2` |
| 052 | `052_med_shipapproach` | `l1_cineseatop` | 0:47 | `--cine 052_med_shipapproach` |
| 055 | `055_med_merc` | `l1_ship_upper_hallway` | 0:33 | `--cine 055_med_merc` |
| 060 | `060_med_natla` | `l1_ship_natla_room` | 1:46 | `--cine 060_med_natla` |
| 070 | `070_med_dive` | `l1_cine_ship_sinking` | 0:43 | `--cine 070_med_dive` |

### 2 Coastal Thailand

| # | cutscene | level unit | length | launcher arguments |
|---|---|---|---|---|
| 080 | `080_tha_yacht` | `l2_cliffclimb` | 0:41 | `--cine 080_tha_yacht` |
| 090 | `090_tha_ruins` | `l2_puzzleroom` | 0:40 | `--cine 090_tha_ruins` |
| 091 | `091_tha_naga` | `l2_puzzleroom` | 0:10 | `--cine 091_tha_naga` |
| 092 | `092_tha_arch` | `l2_norsehall` | 0:10 | `--cine 092_tha_arch` |
| 095 | `095_tha_powerup` | `l2_maproom` | 0:24 | `--cine 095_tha_powerup` |
| 100 | `100_tha_thor` | `l2_maproom` | 1:14 | `--cine 100_tha_thor` |
| 105 | `105_tha_powerdown` | `l2_maproom` | 0:15 | `--cine 105_tha_powerdown` |
| 110 | `110_tha_yachtexit` | `l2_cliffclimb` | 0:50 | `--cine 110_tha_yachtexit` |

### 3 Croft Manor

| # | cutscene | level unit | length | launcher arguments |
|---|---|---|---|---|
| 120 | `120_man_vault` | `l3_caverns_start` | 1:16 | `--cine 120_man_vault` |
| 130 | `130_man_study` | `l3_secretchamber` | 1:06 | `--cine 130_man_study` |
| 145 | `145_man_powerdown` | `l3_secretchamber` | 0:08 | `--cine 145_man_powerdown` |
| 150 | `150_man_pinned` | `l3_main_hall` | 1:00 | `--cine 150_man_pinned` |
| 160 | `160_man_shot` | `l3_main_hall` | 1:36 | `--cine 160_man_shot` |
| 170 | `170_man_exit` | `l3_mansion_exterior_afterburn` | 1:23 | `--cine 170_man_exit` |

### 4 Southern Mexico

| # | cutscene | level unit | length | launcher arguments |
|---|---|---|---|---|
| 180 | `180_mex_intro` | `l4_trailstart` | 0:10 | `--cine 180_mex_intro` |
| 185 | `185_mex_calendar` | `l4_ballcourt` | 0:33 | `--cine 185_mex_calendar` |
| 186 | `186_mex_calendar_mirror` | `l4_ballcourt` | 0:33 | `--cine 186_mex_calendar_mirror` |
| 190 | `190_mex_mayan` | `l4_ballcourt` | 0:25 | `--cine 190_mex_mayan` |
| 195 | `195_mex_lords` | `l4_traprooms` | 0:20 | `--cine 195_mex_lords` |
| 198 | `198_mex_thralls` | `l4_pool` | 0:20 | `--cine 198_mex_thralls` |
| 200 | `200_mex_serpent` | `l4_ragnarok_room` | 0:40 | `--cine 200_mex_serpent` |
| 210 | `210_mex_belt` | `l4_pool` | 0:16 | `--cine 210_mex_belt` |
| 220 | `220_mex_exit` | `l4_ballcourt` | 0:35 | `--cine 220_mex_exit` |

### 5 Jan Mayen Island

| # | cutscene | level unit | length | launcher arguments |
|---|---|---|---|---|
| 230 | `230_val_intro` | `l5_startsnow` | 0:48 | `--cine 230_val_intro` |
| 235 | `235_val_shaft` | `l5_valgrind` | 0:18 | `--cine 235_val_shaft` |
| 240 | `240_val_gate` | `l5_valgrind` | 0:34 | `--cine 240_val_gate` |
| 242 | `242_val_traps` | `l5_valaskjalf` | 0:03 | `--cine 242_val_traps` |
| 245 | `245_val_yeti` | `l5_valaskjalf` | 0:30 | `--cine 245_val_yeti` |
| 250 | `250_val_hammer` | `l5_valaskjalf` | 1:15 | `--cine 250_val_hammer` |

### 6 Andaman Sea

| # | cutscene | level unit | length | launcher arguments |
|---|---|---|---|---|
| 260 | `260_ship_intro` | `l6_ship_exterior` | 0:28 | `--cine 260_ship_intro` |
| 270 | `270_shp_escape` | `l6_ship_natla_room` | 1:47 | `--cine 270_shp_escape` |

### 7 Arctic Sea

| # | cutscene | level unit | length | launcher arguments |
|---|---|---|---|---|
| 275 | `275_hel_explosion` | `l7_thin_ice` | 0:29 | `--cine 275_hel_explosion` |
| 280 | `280_hel_intro` | `l7_helheim01` | 1:04 | `--cine 280_hel_intro` |
| 290 | `290_hel_gate` | `l7_helheim01` | 0:23 | `--cine 290_hel_gate` |
| 300 | `300_hel_mother` | `l7_yggdrasil` | 3:00 | `--cine 300_hel_mother` |
| 310 | `310_hel_saved` | `l7_yggdrasil` | 0:46 | `--cine 310_hel_saved` |
| 320 | `320_hel_boss` | `l7_yggdrasil_end` | 1:14 | `--cine 320_hel_boss` |
| 330 | `330_hel_thralls` | `l7_yggdrasil_end` | 0:43 | `--cine 330_hel_thralls` |
| 340 | `340_hel_endgame` | `l7_yggdrasil_end` | 2:51 | `--cine 340_hel_endgame` |

### Epilogue

| # | cutscene | level unit | length | launcher arguments |
|---|---|---|---|---|
| 342 | `342_hel_endgame` | `l7_monastery` | 1:51 | `--cine 342_hel_endgame` |
| 343 | `343_hel_engame` | `l7_himalaya_end` | 0:57 | `--cine 343_hel_engame` |
