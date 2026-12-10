# Cutscene inventory

Generated, do not edit by hand: `ou-asset cine-inventory <gameDir> --tsv docs/formats/cinematics` (code `src/cine/Inventory.cpp`).
Test `CineReal.InventoryMatchesTheDocs` (needs `OU_GAME_DIR`) regenerates both tables and fails when they differ from these files, and
checks the totals: 53 streams (52 started by a `cinematic_object`), 5 movies, 469 instances (51 of them Lara), 248 instances with
non-identity bone fix matrices, 306 lights, 3253 subtitle entries. Format and labels: [../CINEMATICS.md](../CINEMATICS.md).

Labels: everything in the tables is **[O]** read from the GOG install (tru.exe 1.1.0.0 data), except the columns marked **[ours]**,
which say what ou-game does with it.

## inventory.tsv: one row per cutscene stream, then one per Bink movie

| column | meaning |
|---|---|
| stream | `pc-w\cinstream\<stream>.mul`; the stream set is the union of every unit's cinematic table (`Level+0x70` → `+0x288` cinematicNames, 0x4A4D10 Cinematic_CreateUnitStream), units from `\tr8\pc-w\unitlist.txt`. Movies: `Movies\<name>.bik` |
| unit, unit_id | the CINE header's unit name (lower case) and stream unit id (0x456580 CinematicHandlerImpl::ParseHeader, handler `+0x20`) |
| triggered_by | `unit:intro` of every `cinematic_object` intro whose script's `cinematic` member (script type 3521, 0x4A4D60 CinematicRef_ReadIndexU16) indexes this stream in its unit's table (`cine::introCinematic`); `none` when no intro names it (310_hel_saved). Listed is not the same as played: 091_tha_naga's intro 2937 is named by no script or link (CINEMATICS.md §6). Movies: who plays them (tru.exe 0x4A12B0 MOVIE_Play callers as in VIDEO.md §2, GAMEPLAY.md "EXTRAS") |
| listed_in | units whose cinematic table holds the stream |
| frames, seconds | decoded frames to the −1 frame; seconds = frames / 30. Movies: Bink header frame count, frames / fps |
| audio_seconds | English record's MultiplexStream header `numSamples / sampleRate` (AUDIO.md §4.1); usually longer than the frames |
| audio_languages | bigfile records of the `.mul` by spec mask (CONTAINERS.md §1.4): `en,fr,de,it,es` = one dub per language, `any` = one language-independent record (`0xFFFFFFFF`, no speech). Movies: Bink audio track count |
| channels, markers, instances, cameras | CINE header counts |
| cuts | frames after frame 0 whose active camera (first with flags bit 2, else camera 0) has the cut flag (flags bit 0, 0x453CE0 CinePlayer_IsCutAhead); shots = cuts + 1 |
| lights, events, vars | header light entries, event entries (none in retail), var channels (light rigs only) |
| subtitles, subtitle_languages | subtitle entries of all languages in the English record, and the number of languages among them (TEXT.md §3) |
| dof | any frame with camera flags bit 6 (0x4547D0 Cinematic_ApplyDofFilter) |
| end_placement | every instance has the header tail (0x455D90 CinematicHandler_PlaceInstancesAtTails): `yes` / `partial` / `no` |
| category | `engine-rendered stream` (drawn by the engine from the stream), plus per actor whose intro data has type 18 (0x6D1AC0 MonitorDrawable_CreateFromIntroData, CINEMATICS.md "Mirrors and monitors"): `video screen (camera monitor <intro> <object>, camera record <n>)` in camera mode, `mirror (rig <intro> <object>, surface <intro> <object>)` in mirror mode; movies `pre-rendered video (Bink …)` |

## actors.tsv: one row per stream instance

| column | meaning |
|---|---|
| stream, index | stream and header instance index |
| intro | unit intro unique id; −1 = the player (Lara) |
| object, object_drm | the intro's objectlist name in the stream's unit and its object DRM; `(player)` / `pc-w\lara.drm` for −1 |
| model_ours **[ours]** | what ou-game draws (`cine::actorScene` as `app/game/Cinematic.cpp`): `skinned render model <section id>, N meshes`, `rigid meshes on bone 0`, `light rig (skeleton only)`, `effect proxy (draws nothing)` (oflags 0x40000000, 0x5B5CA0 cdc::InstanceDrawable::GetDrawFlags), or the player model (unit outfit / EXTRAS costume) |
| bones_stream, bones_model | animated bones in the stream vs bones of the skeleton the model uses (Lara: lara.drm skeleton 0). A stream with more bones than a non-player model is skipped by 0x454BD0 CinematicHandlerImpl::PoseInstance |
| fix_non_identity | bones whose fix matrix (rotation/scale part; 0x453630 CineReader_ReadBoneMatrix) differs from identity by more than 1e-4, of all bones |
| lights, light_bones | header light entries of the instance and the bones they ride on (light rigs) |
| vars | var channels |
| end_position, end_rotation, end_unit | header tail: position (added to the tail unit's marker intro position), rotation (radians, as stored), unit id |

## What the tables show (2026-12-09)

- [O] 186_mex_calendar_mirror has no mirror object: its actors are 185_mex_calendar's five (light rig 6395, Lara, `co_wp_handgun`
  6392 / 6393, `co_recorder` 6397) plus `co_shadow_card` 6398. `co_cine160_mirror` appears only in 160_man_shot (intro 4125).
  `co_mirror_rig` (skinned model 7102, an opaque 2571 × 1453 plane tru.exe never draws) is the mirror-mode MonitorDrawable rig of
  060_med_natla (1370, surface `co_test_tube` 1371), 160_man_shot (4124, surface `co_cine160_mirror` 4125) and 270_shp_escape
  (1398, surface `co_test_tube` 1399); the camera-mode monitors are the `co_zip_laptop`s of 030 (1816) and 080 / 110 (3925).
- [O] 15 streams have one language-independent sound record (`any`): 049, 052, 070, 091, 180, 210, 235, 242, 260, 275, 280, 290,
  310, 330, 343; all but 242 (9 subtitle entries), 310 (49) and 343 (8) carry no subtitles either.
- [O] 049_med_kraken_death and 330_hel_thralls have no Lara instance; 091_tha_naga and 242_val_traps are Lara alone (1 instance,
  no light rig, no vars).
