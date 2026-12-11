# In-engine cutscenes: cinstream CINE streams

Code: `src/cine/Cine.{hpp,cpp}` (`ou_cine`: demux, header, frame decoder, playback, unit binding),
`src/app/game/Cinematic.{hpp,cpp}` (ou-game playback), CLI `ou-text cine <name>` (subtitles, counts).
Tests: `tests/test_cine.cpp`. Per-stream inventory (trigger, counts, actors, models, the Bink movies): [cinematics/](cinematics/README.md)
(`inventory.tsv`, `actors.tsv`). Subtitle text and the ticker: [TEXT.md](TEXT.md) §3–4. Audio packets: [AUDIO.md](AUDIO.md) §4.

Labels: **[O]** observed in the GOG data, in a render, or in our tru.exe 1.1.0.0 decompile (VAs below); **[I]**
inferred; **[U]** unknown.

**Endianness:** little-endian (CINE header, channel values, frames; the `.mul` packets that carry them) [O].

## 1. Files and binding

- [O] A cutscene is `pc-w\cinstream\<nnn_name>.mul` (MultiplexStream: sound packets + cinematic packets, one record per
  voice language) plus `pc-w\cinstream\<nnn_name>.drm`, an object DRM (ObjectBase DTP res 32 whose effect list holds
  e.g. 59 screen-filter records over 0x31C0 tables in 060_med_natla, light DTPs in 220_mex_exit). Its section 0 is the stream's
  effect event list, which starts those effects ("Stream effect events", §6); the camera filter and the light templates of the stream
  come from `globalaniminfo.drm` (§4). 53 streams.
- [O] Concatenating the type-1 packet payloads gives the CINE stream (`cine::demux`).
- [O] Each unit lists its cinematics: `Level+0x70` → level data, `+0x1DC` cinematicCount u32 count, `+0x288` cinematicNames `char*` table
  (`cine::unitCinematics`; 0x4A4D10 Cinematic_CreateUnitStream opens `table[index]` through 0x5B2460 CinStream_Create / 0x58ACE0 CineStream_OpenMul "%s%s.mul"). l4_ballcourt:
  185_mex_calendar, 190_mex_mayan, 220_mex_exit, 186_mex_calendar_mirror.
- [O] A `cinematic_object` intro script has one member of native type `cinematic` (script section 3521 in
  cinematic_object.drm, "game/script/game/cinematic") at instance offset 4 with the initial value
  `{u32 index into the unit's table, u32 stream unit id}` (0x4A4D60 CinematicRef_ReadIndexU16 reads the index as u16) → `cine::introCinematic`.
  Chapter ends (test `CineReal.ChapterEndCinematics`):

  | unit | cinematic_object | stream |
  |---|---|---|
  | l3_main_hall | 4106 | 010_pro_surprise |
  | l1_cine_ship_sinking | 1005 | 070_med_dive |
  | l2_cliffclimb | 2565 | 110_tha_yachtexit |
  | l3_mansion_exterior_afterburn | 4070 | 170_man_exit |
  | l4_ballcourt | 5483 | 220_mex_exit |
  | l5_valaskjalf | 6846 | 250_val_hammer |
  | l6_ship_natla_room | 1387 | 270_shp_escape |

  Each of these streams' header unit name is that unit (case-insensitively).

## 2. CINE header (tru.exe 0x4537A0 + 0x456580, `cine::parseHeader`)

All little-endian u32 / f32. The channel count is the running total kept at handler `+0xCC` channelCount; channels are numbered in
header order and every channel holds one float per frame.

```
char  magic[4] = "ENIC"; u32 version (9); u32 headerSize      // bytes after magic + version
char  unitName[64]
u32   unitId                                                  // stream unit id (handler +0x20)
u32   nMarkers; {u32 unit, i32 intro, u32 channel} x n        // 9 channels each
u32   nInstances; per instance (handler record 0xB0 bytes):
        i32 intro            // unit intro unique id; -1 = the player
        i32 alt              // != -1: bind 0x4D12D0(alt) instead [U]; -1 in all 53
        u32 bones, u32 channel
        f32[16] x bones      // per-bone fix matrix; the exe zeroes its 4th column -> rotation/scale only. Read as glm columns it maps the stream's bone frame
                                  // to the skeleton's, so the pose multiplies by its transpose [O: with it a child's joint lands on one point under its
                                  // own and its parent's palette matrix, zip's arm chain (stream +z along the bone, skeleton +x) 105 units apart without]
        u32 nLights, u32 lightChannel; {u32 bone, type, flag, ?, ?, table} x nLights   // 10 channels each
        u32 nVars, u32 varChannel                              // nVars channels
        // channels: 3 + 14 x bones
u32   nCameras; u32 channel x n                               // 16 channels each
u32   eventTarget; u32 nEvents; {u32 id, u32 channel} x n     // 1 channel each
u32   0
if (pos < headerSize + 8): per instance {f32 pos[3], f32 rot[3], u32 unit}  // placement after the cinematic
```

[O] Every one of the 53 English streams parses with `pos == headerSize + 8` and has the tail. Survey (all 53): 1 marker
(230_val_intro: 2, units 74 and 21), 1 camera (040_med_ruin, 245_val_yeti: 2), 0 events, 1–21 instances.

## 3. Frames (0x457100 CinematicHandlerImpl::DecodeFrames, `cine::Decoder`)

```
u32 size (bytes after this field); i32 frame (0, 1, ... ; -1 ends)
per channel: when its run is exhausted: u32 (bits 28-31 animated, 0-27 run length) + f32 first value;
             otherwise an f32 only if the run is animated (a constant run repeats its value)
u32 subtitleLength; subtitleLength bytes (TEXT.md §3); pad to 16
```

- [O] After the −1 frame the muxer keeps emitting `{12, -1, 0, 0}` frames in the remaining cinematic packets; all 53
  streams end with nothing else (`Summary::cleanEnd`, test `CineReal.AllStreamsDecodeToTheEnd`).
- [O] Voice-line `.mul` streams use the same format with 0 channels and end at a frame boundary without −1.
- [O] 30 frames per second (debug overlay `frame / 30` as mm:ss).

## 4. Channel semantics

### Transforms (9 channels)

[O] `scale xyz, rotation xyz (Euler radians), translation xyz` (0x454970 CinePlayer_BuildTransformLerp / 0x454A90 CinePlayer_BuildTransform). [O] 0x454970 builds the
rotation matrix from a quaternion, then multiplies its columns by the scale and stores the translation in row 3:
column-vector `M = T · R · S`. [O] tru.exe matrices are column-major for column vectors (0x49CF90 Matrix_FromQuaternion puts
`2(xy + wz)` at element 1), so `glm::make_mat4` reads them directly.

Euler order: [O] 0x49C6F0 Quaternion_FromEuler converts the three angles to a quaternion; [O data] `R = Rz(z) · Ry(y) · Rx(x)`: with that
order the camera's forward axis points at Lara's pelvis (median 13°, 34°, 29° in 001/060/010) while `Rx · Ry · Rz`
gives 14°, 124°, 94°, and 060's 180°-yaw shots are only consistent with Z applied last.

Interpolation: [O] between the previous and the current frame by the fraction of the frame position (0x453F30 CinePlayer_LerpChannel lerp;
rotations: 0x453F80 CinePlayer_SlerpRotation converts both Euler triples to quaternions, flips each to w ≥ 0, then slerps, snapping to the current frame
when the float dot product is exactly 1: §8 "Runtime comparison"). The handler decodes
until the current frame is `floor(pos) + 1`, so subtitles of frame n appear at position n − 1 (as the exe).

### Area markers → scene origin

[O] 0x457100 CinematicHandlerImpl::DecodeFrames: for the marker whose unit is the player's unit, `origin = markerIntro · inverse(M(marker channels))`
(handler `+0x80` origin); `markerIntro` = the `co_cinetest_marker` intro matrix. Bones without a parent and the camera are
relative to it. [O] 51 streams have identity marker channels; 230_val_intro's second marker carries the offset
between its two units (translation −15 980, −40 809, −37 156). Ours takes the marker found in the player's unit (World::currentUnit()),
else none (identity origin), as the exe does ("Missing environment": 230_val_intro anchoring).

### Instances (3 + 14 per bone)

- Instance channels 0–2 [O 0x454BD0 CinematicHandlerImpl::PoseInstance at 0x455096]: ch1 rounded → instance `+0xA1` cineBoneIndex when it is a valid bone index, else
  0 (values 0 or 1, constant per instance; meaning [U]); ch2 rounded → the instance's render component `+0x20` lightReceiverMask
  (values 1..65, 16 for most actors) — [I] the light receiver mask the light masks below test (the rig lights' ch6 is
  16 / 17 / 32); ch0 (−1 in 468 of 469 instances) is not read by 0x454BD0 CinematicHandlerImpl::PoseInstance. Not used by our playback (no receiver
  masks; LEVELS.md "Lights").
- Per bone, relative to `channel + 3 + 14·b` (`Instance::boneChannel`): 0–8 transform; 9 flags; 10–13 the bone's
  skin-palette 4th row. [O] Flags: bit 0 = divide the local matrix's columns by the
  parent's scale (translation kept), bit 1 = parent is bone 0; observed values 1 (roots), 5 (16 289 bones), 0 once;
  bone 0's bit 2 moves the instance to the handler's unit (0x5B3A20 INSTANCE_SetUnitRecursive). The exe reads the flags from the previous frame
  value, not interpolated.
- [O] Channels 10–13: when the instance has a render component whose `+0x14 → +0x49` is 0, 0x454BD0 CinematicHandlerImpl::PoseInstance lerps the four
  values of every stream bone into a zeroed 1000-entry vec4 table and hands it to 0x5B60F0 ModelInstance_SetBoneParamRows (mask 0xF), which writes the
  instance's per-bone rows, uploaded as the 4th row of each skin-palette bone (GAMEPLAY.md "Wetness": x wetness,
  y dirt). Survey: Lara's face bones 22–30 animate z / w (0..1) in 060, 070, 110, 220; 220_mex_exit's 5464 holds
  constant x / y (2.37, 6.48 / −1.35, −5.36) on 20 bones. Ours writes the weighted rows into COLOR0 of the skinned
  meshes whose materials read them (`Material::skinParams`; Lara always), as in play.
- [O] 0x454BD0 CinematicHandlerImpl::PoseInstance (per instance, per frame): `world[b] = (parent < 0 ? origin : world[parent]) · local[b]`, the parent
  index from the instance's model skeleton; the instance matrix = `world[b] · fix[b]` with world's translation. Model
  bones beyond the stream's count take their parent's matrix with the translation moved to the bind pivot. For the
  player (−1) there is no count check (every stream bone is posed by index; CineCharacters23, Wine all-bones capture); for others a stream
  with more bones than the model is skipped with "CONTENT MISMATCH". The instance position becomes bone 0's.
- [O] Lara (−1) has 113 animated bones; their offsets match lara.drm's bind pivots (test
  `CineReal.LaraBonesMatchHerSkeleton`: > 90 % of the compared offsets within 5 %); fix matrices are non-identity for
  248 instances (Lara included). Scales ≠ 1 occur on 834 bones.
- Instances are unit intros of `co_*` objects (co_natla, co_amanda, co_wp_handgun, co_recorder, …), most parked at
  z ≈ −10 723 in the level until the cinematic moves them.

### Lights (10 per light)

Header entry (24 bytes, `cine::Light`): `{bone, type, flag, ?, ?, table}`. [O] all 53 streams: 6 lights per stream,
on a `co_light_rig` / `co_light_rig_two` instance, bones 1–4, 6, 7, type 2 (spot), flag 0/1, `?` 1/2,
`?` 512/1024/2048 [U], table 0/1.

[O] 0x454BD0 CinematicHandlerImpl::PoseInstance at 0x4551B0, per light and frame (p = the frame-floor(pos) value, i = interpolated):

| ch | use |
|---|---|
| 5 (p) | bit 0: create the scene light (else destroy it); bit 2 → PCRenderLight 0x58 (`+0xC5` lightFlags bit 0) [U] |
| 0–2 (i) | colour → PCRenderLight 0x24 |
| 8 (i) | intensity → PCRenderLight 0x20 (`+0xB0`) |
| 3, 9 (i) | SceneLight 0x54 (0x574320 cdc::SceneLight::SetSpotAngles) `(ch3, ch3 + ch9)` → PCRenderLight 0x34 (0x50A280 cdc::PCRenderLight::SetSpotAngles): inner / outer cone, full angles (0.35–2.44 / 0.08–0.79 rad) |
| 6 (p) | `round | 0x83000000` → SceneLight `+0x14` receiverMask_14 (vfunc 0x6C): receiver mask (16 / 17 / 32) |
| 7 (p) | `round | 0x83000000` → SceneLight `+0x18` shadowMask_18 (0x74); `ch7 != 0` → SceneLight 0x58 → PCRenderLight `+0xC5` bit 2 (0x50A3A0 SetCastsShadows: a shadow light, "Cutscene lighting") |
| 4 | not read |

- Template [O]: `globalaniminfo.drm` ObjectBase `+0xC8` data (0x4533A0 cdc::CinematicHandlerImpl::Init keeps it at handler `+0x10C` lightTemplate): `+0x14` lightDtpIds 20 light DTP
  ids (`table` picks one: 804 spot radius 40 000, 805 point radius 2741, 806 spot), `+0x64` filterId0 / `+0x68` filterId1 two 0x31C0
  filter ids (807, 808). The 0x14E4-byte DTP is copied, its type replaced (entry type 0 → 2 directional, 1 → 0 point,
  2 → 1 spot) and created through the render device (vfunc 0xC0). No template: radius 5000, intensity 1, falloff
  `1 − (k/255)²`.
- Matrix [O]: the instance bone's matrix × the quaternion (x, y, z, w) = (1, 0, 0, 0) (0x49CF90 Matrix_FromQuaternion), i.e. Rx(180°): a spot
  shines along the bone's −Z. Test `CineReal.LightRigsAimAtTheActors`: an actor root lies inside 89 % of the lit cones
  (2179 / 2444 samples of 001, 010, 030, 220), 35 % with +Z.
- Ours: one environment light slot per entry at the front of the cinematic scene's lights (OriginalShading takes the
  first that reach an object), posed per frame through `FrameOptions::dynamicLights`; off = dark and far away.
  Masks [O Wine, TerrainLightsPssm]: a light reaches a receiver when `light mask & receiver mask != 0` (entities
  0x55FB60 RenderEntity_SetupLights: entity `+0xE4` lightReceiverMask; terrain 0x56ABF0 Terrain_BuildLeafLightMasks: cell terrain data `+0x08` lightMask, 1 in l3_main_bedroom); unit lights carry
  0x8300000F. Ours (original shaders, `original::lightSet`): `scene::Light::mask` = the rig light's ch6 mask, the
  cinematic actors' meshes take instance ch2 as `MeshData::lightMask`, every other mesh 1 [I: level objects as the
  bedroom terrain], so a rig light with ch6 16 lights the actors only, 17 also the level. Unit lights test their record mask
  against the actors' receivers only ("Cutscene lighting" below).
  Not applied by the generic shading or the RT light shadows.

### Cameras (16 channels)

| ch | meaning | evidence |
|---|---|---|
| 0–8 | transform; world = `origin · M · Rx(−90°)` (the exe camera looks along +Y): forward = −Z of M, up = +Y of M | [O] 0x455910 CinematicHandlerImpl::UpdateCamera |
| 9 | horizontal FOV, radians; vertical = `2 atan(tan(ch9/2) / aspect)`, aspect = device `+0x170` / 10000 | [O] 0x455910 CinematicHandlerImpl::UpdateCamera disassembly: `x·0.5`, 0x813870 CRT_tan, `/ aspect`, 0x814E10 CRT_atan, `·2` [I that these CRT helpers are tan/atan]; e.g. 0.21–1.36 in 060 |
| 10 | flags: bit 0 cut (this frame starts a shot), bit 2 active camera (first such camera, else camera 0), bit 3 light-region probe under the camera (0x4540E0 CineCamera_ProbeLightRegion), bit 6 depth of field (0x4547D0 Cinematic_ApplyDofFilter) | [O] 0x453CE0 CinePlayer_IsCutAhead, 0x455910 CinematicHandlerImpl::UpdateCamera, 0x4547D0; values 8/9, 12/13, 76/77 |
| 11–13 | depth of field: focus (60–4827), f-stop (1–14.8), focal length (25–600) → 0x4545C0 Cine_ComputeDepthOfField | [O] |
| 14 | time scale multiplied into `gameTracker_timeMult` when ≠ 1 | [O] 0x454550 CinePlayer_ApplyTimeScale; 1.0 in all 55 cameras |
| 15 | [U] | 0 except one stream (100) |

[O] 060_med_natla: 24 cut frames; inside shots the camera moves at most 8.9 units and turns at most 1.04° per frame,
the cut frames jump 119–3970 units (test `CineReal.NatlaSubtitlesCameraAndVoiceLines`). Across a cut the exe and our
playback hold the old shot (fraction 0, camera and actors) until the frame boundary instead of interpolating into the new
one [O runtime: 001_pro_corridor frames 69 and 116; the hold's timing is in §8 "Runtime comparison"].

Depth of field [O]: with camera flag bit 6 (045_med_kraken, 110_tha_yachtexit, 150_man_pinned: every frame; no other
stream) 0x4547D0 Cinematic_ApplyDofFilter copies globalaniminfo's filter 808, applies 0x4545C0 Cine_ComputeDepthOfField (`cine::depthOfField`, focus a, f-stop N,
focal f) and hands it to the render device (vfunc 0x5C → 0x517D60 RenderDevice_SetDepthOfField, weight 1):

```
blur (+0x1300) = clamp(4 / N, 0, 4);  k = 0.1 blur;  F = k N (a − f) / f²
nr = a / (1 + clamp(F, ±0.99));  fr = a / (1 − clamp(F, ±0.8));  +0x1310 = 3.1605 nr, +0x1314 = 3.1605 fr
curve[i] (+0x1200) = clamp(trunc(255 |D − a| f² / (D N (a − f)) / k), 0, 255),  D = lerp(nr, fr, i / 256)
```

So the alpha of the blurred overlay is 0 at the focus and saturates away from it over the depth range; a < f (all the
other cameras: 5 / 5.6 / 25..600) gives an all-zero curve. [O] Filter 808 has both ColorDOF blocks off (`+0x130E`,
`+0x262E` colorDofEnabled2 0; `+0x130C` dofEnabled DOF 1, `+0x130F` useOwnRange 1 = use its own range) and its fog, noise, feedback and finish blocks off, and
0x516E70 PCColorDOFEffect_Accumulate tests `+0x130E` colorDofEnabled first: the retail PC game draws no cutscene depth of field. Ours: off by default in every
preset; graphics setting `cine_dof` (launcher "Cutscene depth of field", in-game DISPLAY SETTINGS ▸ Water & Sky
"CUTSCENE DEPTH OF FIELD", with effects on) draws 808 with the ColorDOF block on (its scene matrix off) through the
screen-filter pass (`fx::System::screenFilter`). Shallow cameras blur most of the frame (150_man_pinned: f/1).

### Events

[O] `{id, channel}` pairs: on a rising channel the handler sends `id` to the event target (0x5B2120 StreamTracker_SendEvent). No retail stream
has any.

### Placement after the cinematic

[O] 0x455D90 CinematicHandler_PlaceInstancesAtTails puts every instance back at the header tail: position + the marker intro position of the tail's unit,
rotation as stored. ou-game moves Lara there after cinematics that are not level ends (heading = rot.z − 90°, as the
player intro).

## 5. Audio and subtitles

- [O] The sound packets of the same `.mul` hold the whole sound track (voice, music, effects; 44.1 kHz stereo IMA,
  AUDIO.md §4), one record per voice language (`0xFFFFFFE1` English). [O] Audio sample 0 = frame 0: in 060_med_natla
  the speech-band (300–3400 Hz) energy rises a median 5 frames (0.17 s) after each English subtitle's frame (27 lines
  between frames 109 and 1500; envelope plot viewed). The English track outlasts the frames (060: 110.3 s of audio, 106.0 s of frames).
- Frame clock: the exe runs the frame position off the stream's playback clock. Ours (`cine::Clock`, test
  `Cine.ClockFollowsTheSoundTrack`): seconds of the track the mixer has played (`audio::Mixer::position`), carried on
  by wall time between the mixer's chunk updates for at most 0.1 s, never backwards; wall time without a track and a
  fixed step with `--render-hz` (replays, screenshots). The mixer's position moves in 1024-frame chunks (21.3 ms), so
  following it directly gave clock steps of 16.7 / 4.7 / 21.3 / 21.3 ms at 60 Hz (a fifth of the frames moved less than
  half a step); the clock now runs on wall time and is pulled towards the audio estimate (time constant 0.25 s), steps
  16.7 ± 1 ms. `Mixer::position` subtracts the audio already mixed but still queued for the device. The track starts
  after the first frame is drawn (that frame compiles pipelines, 20-370 ms on Vulkan, which used to skip the first 4-10
  stream frames). Measured with `OU_CINE_PERF=file` (per-frame phase times) and `OU_CINE_PACE_HZ=60` (vsync stand-in).
- [O exe] Stream bus: 0x5B2460 CinStream_Create (8 slots × 0x30 at 0xDA5030: +0x10 stream from 0x58ACE0 CineStream_OpenMul, +0x14 id from
  the counter 0x8AA5B0 (+2 per stream), +0x18 unit, +0x28 timeout 450.0 s (0x8536F8), +0x2C category) gives a stream that has sound the
  category the globalsoundinfo index names as "movie" (index +0x14 = **category 25**, a child of voice 7; AUDIO.md §9.15). 0x5B22A0 (named
  Music_Update, really the cine stream update) hands every audio channel that category's volume through 0x595EC0 with no 3D position
  (argument 0) [I: plays 2D, at the category's volume, no own gain]. The cutscene duck (Transitions) never touches 25, 7 or the voice
  categories, so the track always plays at full volume. When the stream ends and 0xD98F98 (set by 0x5B2520 CineStream_Play) still holds its
  id, it asks 0x594320 Music_RequestPlay(slot 0, 0xD98F64 g_CurrentLevelMusicName, 2 s, 2 s) — that name is always empty (AUDIO.md §9.9),
  so nothing plays. The language record is picked by the bigfile spec mask like every `.mul` (AUDIO.md §4); the stream code has no choice of its own [I].
- [O] Subtitles: TEXT.md §3; shown with the exe ticker (TEXT.md §4) at y 352 / 374 of 640×480.

## 6. Playback in ou-game

- `ou-game --game-dir DIR --cine NAME [--render-hz 30 --frames N --screenshot out.ppm [--cine-shots N]]`: loads the stream's unit (with
  its portal neighbours), plays the cutscene, exits. The skip prompt and the pause work as in play ("Skipping").
- [O run] When a script activates a `cinematic_object` that has a stream (`UnitData::cinematics`), `World::onCinematic`
  plays it first; a level end's chapter change follows. Replay check: spawning in l4_ballcourt's volume 6407 activates
  5483 → 220_mex_exit plays (1061 frames), then chapter 5 starts in l5_startsnow. [I] each cinematic plays once per
  session.
- The game scene is re-used: Lara's skinned meshes are posed from the stream, other actors come from their object DRM
  (render model 0; rigid models follow bone 0; light rigs only for their bones), the actors' static level copies and
  the pistols are hidden, the cinematic object's script ducks the game sound (Transitions), the camera comes from the stream (with roll), the `.mul` track plays as a
  voice started with frame 0 and clocks the frames (§5); lights, depth of field and the palette rows as in §4.
- Lara (instance −1) is the player instance, so she wears what she wears in play: the unit's outfit or the EXTRAS
  costume (GAMEPLAY.md "Outfits"). Her hair is her outfit's chain cloth on the stream's pose, run as the exe runs it
  ("Characters: tru.exe's chain cloth solver"; play keeps `game::laraHair()`), reset at frame 1 and at the cuts.
- Actors: `cine::actorScene` (render model 0's skinned meshes; [I] the model whose skeleton has exactly the stream's
  bones when model 0's has fewer: ms_ani_sunsphere_plat's 33-bone model 1 in 049_med_kraken_death). Meshes with Mesh
  flags bit 0x40 or primgroup `+0x1C` bit 0 are left out of the colour pass (0x50F7C0 cdc::PCRenderModelInstance::BuildDrawLists [O]): `co_shadow_card` (38
  instances, flags 0x41) no longer draws as a grey plane (186, 230, 235, 275, 290). Effect proxies (`co_fx_*`,
  `fx_cine_lightning`: ObjectBase oflags `0x40000000`) draw nothing (`cdc::InstanceDrawable` 0x5B5CA0 cdc::InstanceDrawable::GetDrawFlags returns no draw
  flags, 0x5B5BE0 cdc::InstanceDrawable::GetBounds no bounds) [O]: their 24-vertex white box (270 near the pod, 290) is gone, the skeleton still carries
  their effects. Batch LODs apply to actors as in play (MESHES.md).
- `co_lightning` (oflags 0x90000014, no proxy bit) is drawn in the original too: its one batch (231 vertices, a tube
  ~3160 long) has material 7045, blend 0, no textures, pixel shader lib 685 = a rim gradient from c100 (1, 1, 1) to c101
  (0.69, 0.78, 1) by `pow(1 − N·R, c102.x = 0.5)` [O shader + constants]: the white-to-pale-blue bolt in 290 is the data.
- 010_pro_surprise ends white by design: at frame 247 the stream moves `co_white_flash` 4130 (1 bone) in front of the
  camera and leaves it there to the last frame 338 (3 s); no channel changes after that, the material (11858) is blend 0
  (opaque), its PS multiplies the texture by c100 = (1, 1, 1, 1) and only alpha by MaterialOpacity c98, and the stream has
  no events or vars to fade it [O]. Kept as the data has it (a cut to white before chapter 1) [I that the original shows the same].
- 275_hel_explosion: the T-posed figure on the ice is `amanda` 9070, a dormant intro of l7_thin_ice at the marker origin
  (intro `+0x72` flags_72 0x80; not one of the stream's 9 actors, named by no script): tru.exe never introduces it (0x5C2360 Unit_IntroduceInstancesAtLoad),
  ou-game does not draw it (LEVELS.md "Dormant intros"). Lara's arms-out pose at the last frame is the
  stream's (her bone rotations are animated through frame 870).
- Effects: the game's running effects (`EffectsView`) tick on the frame clock and draw with the cinematic camera
  (torches, the burning manor in 170); actors that own effects (`co_fx_hell_gate`, `co_fx_shp_escape`,
  `co_fx_hel_saved`, `fx_cine_lightning`, `co_lightning`) carry their emitters on bone 0 and are moved back afterwards
  (a meshless proxy that owns none is skipped: 1385 in 270, 8954 in 290).
  The `cinstream\*.drm` files hold no GenericFXObject of their own as an object (`fx::parseObjectFx` finds none in all 53): their
  section 0 is the stream's effect event list, run every update ("Stream effect events" below); actors' disabled birth records
  (info 0x2005, e.g. all 10 of co_fx_hel_saved) stay unstarted unless such a record starts them.
- Header events: no retail stream lists any (the script events a stream sends are effect event records, command 0x33). Vars (only on the
  light rigs) drive the light probes ("Cutscene lighting" below).
- Sweep 2026-11-06 (`../openunderworld-work/cinesweep`, `run.sh`: Vulkan, invisible KWin, `--render-hz 30
  --cine-shots 6`, contact sheets `sheets/*.png`): all 53 play to their last frame. Triggers (test
  `CineReal.EveryStreamPlaysWithItsActors` prints them): 52 streams have a `cinematic_object` intro; 310_hel_saved has
  none (only listed by l7_yggdrasil_hall01/02, no cinematic member names it) and 091_tha_naga's intro 2937 is named by
  no script or link — a static placeholder (Lara in the bind pose at the marker, fixed camera); 343_hel_engame plays
  only when l7_himalaya_end is started directly.

### Inspecting a cutscene (F9, `--cine-inspect`)

A debug view of ours only (tru.exe has no such view; `app/game/CineInspect.{hpp,cpp}`). F9 while any cutscene plays shows it (also for the
ones a script starts); `--cine-inspect` starts every cutscene with it shown, `--cine-inspect-at FRAME` also holds the stream at that frame
from the start (with `--frames N --screenshot out.ppm` a still of the panel at that frame).

- Panel (top-left text): stream name, frame / total frames, position and seconds, state (playing on the sound-track clock, or held /
  playing on the inspector's time); the camera playback uses (index, channel base, flags with CUT and the bit-3 light-region probe,
  horizontal FOV, position, yaw / pitch from its forward vector, up, the DOF focus / f-stop / focal length when bit 6 is set); the shot
  (frames between cuts, from the camera flags' bit 0) and the next cut; the two subtitle lines on screen and the next subtitle frame of
  the language; header events (with their channel values) and the script calls still ahead (effect event records with command 0x33,
  e.g. 001_pro_corridor's id 8 at frame 85); one row per actor (intro id, -1 = Lara, objectlist name, stream bones / skeleton bones, meshes, bone 0 position, lights
  and how many are on).
- Lines: every actor's skeleton (parent to bone; Lara magenta, others cyan), an x / y / z axis triad at bone 0, the lights that are on
  (spots as their outer cone up to 1500 units, others as a cross), and the current shot's camera path (yellow, from the stream decoded
  once more when the panel first shows).
- Keys while shown: Space / P pause, Right / `.` and Left / `,` one frame, PgDn / PgUp 30 frames, Home / End first / last frame,
  digits + Enter seek to that frame, R restart from frame 0 with sound, Esc / Start still skip. Pausing, stepping or seeking stops the
  sound track and runs the stream on the inspector's time (no sound until R); at the last frame it holds instead of ending. Going back
  decodes the stream again from frame 0 (`cine::Player::restart`; the decoder is sequential). Stream events already sent stay sent
  (the world's state does not rewind).
- Off (the default) nothing changes: no lines, no extra text, the clock and the sound track as before.

### Frame dump (`--cine-dump FILE.json`)

The Linux side of the original-vs-ours comparison (the Wine side reads the same values from tru.exe 0x455910
CinematicHandlerImpl::UpdateCamera and 0x454BD0 CinematicHandlerImpl::PoseInstance). `ou-game --game-dir DIR --cine NAME --render-hz 30
--cine-dump out.json` writes one record per stream frame number when the stream ends (also a skipped or script-started one; when several
play in a run the file holds the last). With `--render-hz 30` every drawn frame is the next stream frame; at other rates frames the clock
jumps over have no record, a frame drawn twice has one. Code: `cine::FrameDump` (`src/cine/Dump.{hpp,cpp}`), test
`Cine.FrameDumpRecordsTheChannelValues`.

```
{"format": "ou-cine-dump", "version": 1, "cutscene_id": NAME, "subtitle_language": N, "frames": [
  {"cutscene_id": NAME, "frame": F, "time": seconds (position / 30), "position": frame position (fractional),
   "actors": [{"instance_id": intro unique id (-1 = Lara), "object": objectlist name or null, "root_position": [x, y, z],
               "root_rotation_euler": [x, y, z], "bone_count": stream bones, "model": render model section id or null}],
   "camera": {"index", "position", "rotation_euler", "forward", "up", "fov_h", "fov_v", "aspect", "flags", "cut",
              "depth_of_field": {"focus", "f_stop", "focal_length"} or null} or null,
   "events": [event ids sent since the last record], "subtitles": [{"frame", "language", "text"}],
   "world": {"render_clock", "water_clock", "water_volumes", "water_quality"}}]}
```

- Every header instance has a row, drawn or not: bone 0 needs no skeleton (no parent: scene origin x its channels x its fix matrix,
  `Player::bones`), so `root_position` / `root_rotation_euler` are known for all; `object` / `model` only for the actors playback drew
  (null for Lara, whose object is the player's, and for intros that are not loaded) [O ours].
- Rotations are Euler angles in radians in the stream's order, R = Rz · Ry · Rx (0x49C6F0 Quaternion_FromEuler), taken from the posed
  world matrix with scale removed (`cine::eulerXyzOfRotation`); `forward` / `up` give the camera unambiguously.
- `fov_h` is channel c+9; `fov_v` = 2 atan(tan(fov_h / 2) / aspect) for the window's aspect. `flags` / `cut` are read from the frame
  ahead (the decoder's current frame), as `Player::camera` and 0x453CE0 CinePlayer_IsCutAhead read them [I]: `cut` true on frame F means
  frame F + 1 starts a shot.
- `events`: the script events the frame's effect event records sent (command 0x33; retail headers list none). `subtitles`: the entries of the subtitle language
  (`--lang`) at their own frame, text as stored (speaker prefix kept).
- `world`: what the frame drew of the world (below, "Water and clocks"): `render_clock` = `FrameOptions::time` (seconds; the shaders'
  TimeVector), `water_clock` = `FrameOptions::oceanTime` (the sea's wave clock), `water_volumes` = the water boxes drawn with their waves,
  `water_quality` = `original` / `enhanced`.
- `--cine-frames F,F,...` (with `--screenshot out.ppm`) writes the first drawn frame at or past each listed stream frame as
  `out-<frame>.ppm`, for aligned comparisons (`tools/cine-compare.py`, §9).
- Fields we cannot know stay null; nothing is filled in.

### Transitions (start, end, join with play)

What tru.exe does around a cutscene, and what ou-game does (CineTrans15, 2026-12-06; Wine captures `../openunderworld-work/CineTrans15-wine/ref/s1`,
ours `../openunderworld-work/CineTrans15-scratch`):

- [O Wine] New game (explode.bik, then the prologue): the movie ends, the screen goes black, the loading screen ("TOMB RAIDER: UNDERWORLD ...") shows,
  then `001_pro_corridor` starts **by a hard cut** from the loading screen at full brightness (no fade-in), runs 226 frames and ends **by a
  hard cut** to the dark corridor in play (no fade-out, no black frame; Lara stands, the 5 s corridor camera follows). The dark moments inside the cutscene are
  the stream's own light rig. Ours (`--chapter 0`, captured every frame): the same two cuts, no black frame.
- [O data] The fades around a cutscene are authored in the script, not done by the engine: the cinematic base object (script type 3523, `cinematic_object.drm`)
  runs its vt 45 handler with event 0 at the start and event 1 at the end. Event 0 ends with `globaleffect` FadeIn (member `+0x84` seconds x 30
  frames; a no-op unless the screen was black). Event 1, when its flags `+0x81` / `+0x8C` are set (init 1 / 0), does FadeOut(1 frame) = black at once, optionally
  warps Lara (`+0x8C`: after 0.1 s, then 0.1 s more), then FadeIn(`+0x88` seconds x 30 frames, init 0.5 s); the flags and times are per instance.
- [O decomp] The screen wipe (0x52E8B0 GAMELOOP_SetScreenWipe(10, 100 | 0, frames), `globaleffect` 5 / 6): `step = (target - current) / frames`, **frames < 2 jumps to the target at once**,
  and every frame moves the wipe by `step x timeMult` (0x5DA230 GAMELOOP_UpdateTime: timeMult = frame time / 33 333 us), so frames are **30 fps frames**, whatever the
  render rate. (The death wipe's 90 frames are 3 s, as `World::screenFade` already had.) Ours stepped 1 / frames per 60 Hz tick: every scripted fade ran twice as fast, and a FadeOut(1) took a tick,
  so the first frame after a cutscene could show the world before the black. Now `script::Runtime::stepFade` (frames x 30 fps, `< 2` immediate).
- [O] tru.exe keeps its game loop running under a cutscene (see "Game loop during a stream" below), so the wipes, scripts and clocks run during it;
  a FadeIn that event 0 starts is seen over the first seconds of the stream. Ours ticks the world under the stream (`CineView::tickWorld`, below), and the wipe the
  ticks step is drawn over the cutscene (`CineView::fade`).
- Held input: ours' cutscene loop takes every SDL event, so a key or button released during it stayed "held" after it (Lara kept walking). `platform::DeviceState::sync`
  re-reads the devices when the cutscene is over (not with `--replay-input`).
- Prep ("load hitch"): the cutscene's actor scenes are built and uploaded when it starts; `ou-game` logs `ready after N ms` (RelWithDebInfo, `--cine`:
  82-271 ms for 001, 010, 060, 220, 260, 290 [O run]); the world is frozen on its last frame meanwhile. The original creates the stream when its preload volume is entered (script vt 63, `Cine preloaded`) [I: no pre-built scene here].
- [O data] Music / sfx (CineAudio22, 2026-12-10): the duck is script data, not engine code. The cinematic base type 3523 calls vt 58 from event 0 (word 139,
  after the setup) and vt 60 from event 1 (word 265, after "post cine fadeOUT"). vt 58 runs `soundgroup` FadeVolumeTo(target 0.0, 2.0 s) and vt 60
  FadeVolumeTo(1.0, 2.0 s) on three soundgroup members that hold the categories **10 (game music), 14 (world sfx: Lara's footsteps and body sounds,
  ambience, objects) and 64 (Lara's vocal efforts, unit object sounds)** (AUDIO.md §9.15). Sounds keep playing, silent: no pause, no stop.
  Voice and help lines (7, 57/70), menu sounds (53) and the stream (25) are not ducked. The fade is linear in game seconds (0x589880 SoundCategories_UpdateFades).
- [O data] The duck is per cinematic: 49 subtypes of 3523 override vt 58 / vt 60 (survey of all units, `CineAudio22-scratch/cinesub.txt`). Some fade the same
  three categories (most chapter streams), some others (12, 13, 17, 21, 45, 11), some at once (5790, 030_med_yacht's object: 14 and 64 at 0 s, plus music Stop),
  some only call the base, and some fade nothing (l3_main_hall 11568-11570, l5_valgrind 17412). 12097 (`cinematic_001`, l3_main_bedroom / l3_chamberrockhall)
  replaces vt 58 without a fade and calls the base vt 60: no duck at the start, a 2 s fade back to 1 at the end.
- [O Wine] Category volumes read from tru.exe memory every 10 ms (`../openunderworld-work/CineAudio22-wine/ref/s1`, `s2`; game sound in a private null sink):
  - 001_pro_corridor (s1 and s2): the stream handler 0xE7F1C0 is live for 8.0 s; categories 10 / 14 / 64 stay at 1.000 the whole time, and at the stream
    end a 2.0 s fade to 1.0 starts on all three (1.98 s left at the first read) — exactly the 12097 data above.
  - 030_med_yacht (s2, after `goto l1_seatop`; stream id 9045, live 84.3 s = its 2514 frames): 0.43 s after the handler appears, 14 and 64 drop to
    0.000 in one step while 10 stays 1.000 (5790's vt 58 stops the music instead [O data; music slots not read at runtime]); at the end all three fade linearly 0 → 1 over 2.0 s (+0.0083 per 60 Hz update).
    Exactly 5790's vt 58 / vt 60. Category 25 (the track), 7 and 1 never move. The duck starts with the script's start event, not with the stream.
- Ours (CineAudio22): the `soundgroup` natives run (`script::Runtime::soundCategories`, stepped by each tick's game time) and the mixer scales every voice by its
  category's volume times its parents' (`Mixer::setCategoryGains`, `audio::categoryGains`): music stems play in 10, SoundPlex voices in their Assignment's
  category (none: 14 [I]), the stream track in no category. The old hard mute of the Music and Sfx buses is gone. The world now ticks under the stream (CineLoop22,
  "Game loop during a stream"), so the fades run during it as in tru.exe. Tests `ChaptersReal.YachtCutsceneDucksWorldSoundAsTheOriginal`, `Mixer.CategoryGainsDuckOnlyTheirVoices`.
  [O run] `--chapter 1` in a private KWin, audio captured from a private sink (030_med_yacht at the chapter start; 0.5 s windows after the
  stream ends, old build corrected for its −20.8 dB stream volume): old 0.5 s of silence then the world at once (−159, −67, −32, −25 dB);
  now no gap and a rise over 2 s (−32, −24, −23, −20, −19 dB); the cutscene itself −19.7 dB in both. The music requests the start handler posts
  (5790 vt 58 stops every slot) are handled before the stream plays.
- Skipping and pausing: see "Skipping" below (CineLoop22).
- [O exe] `uigamedata` 17 / 18 (0x77BB70 UIGameData_SetFadeWhiteFlag / 0x77BB90 getter, byte 0xFAE8DB g_FadeToWhiteFlag; setting it also sets 0x8B40F0
  g_LevelLoadFadeWhiteHold). At the level change 0x5DAB40 GAMELOOP_ProcessModeChange always sets the fog to black (0x5BFE10(0,0,0),
  0x5BFE40(0,0,0, near 37887, far 37888)), then reads the flag (0x5DABAD): clear → 0x593D10 SOUND_StopAllWorldSounds (music slots and world sounds stop, 0x5895F0 resets the category volumes);
  set → **no stop** and the fog colour becomes white (0x5BFE40(255,255,255, 37887, 37888), 0x5BFE10(255,255,255)) [I: a fog that starts at 37887 units, so
  the far view / background turns white, not a timed fade]. The level change itself (0x5DF760 GAMELOOP_LevelChange at 0x5DF7FE, 0x5DF8C0
  GAMELOOP_RequestLevelChangeByName at 0x5DF8E0) tests the flag the same way and skips StopAllWorldSounds and 0x5874D0 Sound_UnpauseWorld [O bytes]. 0x5DE040 GAMELOOP_LoadLevelAndWait then reads and clears 0x8B40F0 and keeps the loading loop for at least 15 s (0x3A98 ms,
  0x5DE211) while 0x9DE714 is set [U: what 0x9DE714 means]. Ours: a level change with the flag set keeps the world sounds, the music and the category
  volumes and clears the flag (`World::onLevelChange` in ou-game; test `ChaptersReal.PrologueEndKeepsTheWorldSoundThroughTheLevelChange`); the white fog is not drawn [U].
  [O data] Only one script sets the flag (survey of every unit, generalbank and cinematic_object DRM, `CineAudio22-scratch/fadewhite_calls.txt`):
  l3_main_hall type 11568 vt 60 [I: the end of 010_pro_surprise, intro 4106] posts "startIntroMusic", calls uigamedata 17 (1) and then level change
  (uigamedata 0x358) to `l1_seatop` ("*** ABOUT TO DO SPECIAL LOAD INTO LEVEL L1_SEATOP"); it has no soundgroup fade. generalbank object 6 clears it
  (17 (0)). So the prologue's white flash carries on through the load into chapter 1 with the started music kept.

### Game loop during a stream

CineLoop22, 2026-12-10. Static: zword + instruction bytes of tru.exe 1.1.0.0; script bytecode of `cinematic_object.drm` (`ou-asset script ... 3523`).

- [O static] Per frame 0x5E0190 MainG2 runs 0x5E0090 MAIN_ProcessMainState (the world: 0x5DFBE0 GAMELOOP_Process), then 0x5C1DA0 STREAM_PollLoadQueue,
  then 0x47AFD0 MainG2_PlatformUpdate. The platform update runs, in this order: 0x5904D0 Sound_DrainPendingQueue, **0x4579A0 Cinematic_PlatformUpdate**,
  0x5954D0 Sound_Update, 0x5AB9E0 Platform_UpdateFrame, 0x5CD520 TriggerVolume_TestInstancesInside, 0x4AFF70 Input_DispatchScriptEvents,
  0x77A020 NtPlayerSensor_UpdateAll, 0x5790B0 ScriptManager::Update. None of them is gated on a cutscene: **scripts, script clocks, input-to-script events,
  trigger volumes and sounds run every frame while a stream plays.** The stream decodes once per frame, after the world update of that frame.
- [O static] 0x4579A0 Cinematic_PlatformUpdate: with the stream object at 0x9CDFB0 and its handler (`+8`): unless `+0x2F`, 0x453D30 flushes queued
  chunks; 0x453520; 0x457100 decodes the due frames; then handler vtable slot 3 (0x454540 IsFinished: handler `+0x2C` current frame == -1) ends the
  stream through the stream object's vtable slot 5 (`+0x14`). The writer of 0x9CDFB0 was not found statically [U].
- [O static] The current cutscene is the global **0xE7F1C0 currentCinematicHandler** (set at 0x58A7F0 when a MultiplexStream starts its cinematic: an older
  handler's stream is stopped first, log "!! STOPPING old cinematic %s to play %s"; cleared at 0x580011 in 0x57FFE0 MultiplexStream_ReleaseCinematic; also
  written at 0x5D3E8C GAMELOOP_ResetLevelTime). "Playing" = handler `+0xDD` playing flag and `+0x2C` != -1 (0x453B50; 0x453F00 Cinematic_IsGlobalPlaying,
  0x77BC40 `uigamedata` IsCinematicPlaying). What changes in the world while it plays:
  - 0x5DA4AB GAMELOOP_UpdateTime: 0x454BB0 applies the stream's time scale, and the global / world time scales (0xE7F1D4, 0xE7F1A0) are held at 1 (their ramps are skipped).
  - 0x5DFC6C GAMELOOP_Process: while the camera is in mode 0xB (cinematic camera, 0x5E7BC0) the "player moved into another stream unit" step is skipped.
  - 0x5DFF77: while playing and 0xE7F208 is set, the unit 0xE7F148 is looked up (0x5C1B50 StreamTracker_FindLoadedUnit) and 0x5D2940 STREAM_LevelLoadAdjacentUnits loads its neighbours (then 0xE7F208 = 0).
  - Readers that switch to the stream's data: 0x5E8910 CinematicCamera::Update, 0x5DA132 GAMELOOP_FillMainScene (0x454BC0 depth of field), 0x5B8242 INSTANCE_BuildMatrices,
    0x5B22B2 Music_Update, 0x773D3F ColourRamp_Update, 0x6C2A64 AnimGraphObject_MessageHandler, MonitorDrawable (render targets only while playing).
- [O static] Physics (0x492B80 PHYSICS_StepWorld), instances (0x5B3090 INSTANCE_ProcessAll), AI and the water / wetness clocks are **not** gated on a cutscene in
  0x5DFBE0 (it gates only on game pause 0xE7F0B8 & 0x1000 and 0xE7F098 & 0x100000): the world keeps simulating. Control is taken away by the script, not the engine:
- [O bytecode] The cinematic base (type 3523) start, `StartCinematic` (function 12): hides the HUD; if `+0x97` playerPreAnim: Lara message 0x1D6 and WAIT 0.5 s; if `+0x80`
  preFadeOut (init 1): FadeOut(`+0x84` seconds x 30 frames) and WAIT `+0x84` s (init 0.5); message "LaraFireAnim_Disable"; `cinematic` Play (0x4ADB50 Cinematic_Play:
  creates the stream if needed, 0x5B2520 makes it the current stream 0xD98F98 and plays it).
- [O bytecode] Event 0 (vt 45, `Cine_Start`): `gamebase` 32 (0x776820 -> 0x714DE0 GlobalEffect_FreeList), `gamebase` 30(false) (0x7761B0 -> 0x60F5B0: gameTracker flags 0xE7F0B4 |= 0x4000, monsters' control off),
  `corebase` 29 (0x775D60 -> 0x698810 Player_PostSlot7ItemMsg1A5), `corebase` 28 (0x775D50 -> 0x6A3060, [U] meaning), `corebase` 33(0) (0x775DA0 -> 0x6D0CB0), `larabase` 28 (0x777CB0: player message 0x106), Lara's script 205 `SetControlEnabledForReveal(false)` (vt 58 -> `larabase` 56 0x777FC0), or, when
  `+0x280` useCinematicControl is 1 (2 types of 139), `SetControlEnabledForCinematic(false)` (vt 54 -> `larabase` 31 0x776EF0, plays an animation on false);
  weapon slots hidden (`larabase` 16 x3), wetness reset, cinematic lighting on (3523 vt 62(1)), **`+0x3D` cinePlaying = 1, skip clock `+0x90` Start**, FadeIn(`+0x84` s x 30).
- [O bytecode] Event 1 (vt 45, `Cine_End`): cinePlaying = 0; "LaraFireAnim_Enable"; if `+0x81` postFadeOut (init 1) or `+0x8C` warpLara: FadeOut(1) (black at once);
  skip prompt hidden; weapons shown; if `+0x8C`: WAIT 0.1 s, Lara warped to the marker, WAIT 0.1 s; cinematic lighting off; Lara's control on (same vt 54 / 58 with true);
  monsters on (`gamebase` 30(true): clears 0xE7F0B4 & 0x4000); if `+0x81`: FadeIn(`+0x88` s x 30, init 0.5) else if `+0x8C`: FadeIn(1); if `+0x99`: checkpoint + autosave.
- Data (139 cinematic types derived from 3523 in the units, `ou-asset script`; each type re-declares the members it changes): `+0x81` 1 in 73 types / 0 in 1;
  `+0x8C` 1 in 65 / 0 in 2; `+0x97` 1 in 40; `+0x280` 1 in 2; `+0x98` 1 in 4 (below).
- Ours: `World::checkLevelEnd` runs event 0, `onCinematic`, event 1, then `Runtime::endCinematic`. `onCinematic`'s player (`playCinematic`) runs one 60 Hz world tick
  (`World::tickWhileCinematicPlays`: scripts, clocks, wipes, physics; no player input) per 1/60 s of stream time, so with `--render-hz` the ticks stay deterministic; the inspector's
  hold / seek and the pause give none. A cinematic activated in those ticks plays after the current one ends [I: tru.exe stops the old stream for the new one, 0x58A7F0; not seen in
  retail scripts]. Monsters: `gamebase` 30(false) holds `World`'s enemies until 30(true) [I: tru.exe puts them in their puppet behaviour]. `--no-cinematics` and the
  tests' `onCinematic` without ticks play nothing, as before. Not done: stream-preload while the world runs (the prep hitch above).

### Water and clocks

CineFid23, 2026-12-10. [O ours, code] Up to 0.71 every cutscene frame was a copy of `CineView::frame`, filled once with the graphics
settings when the stream started: `FrameOptions::time` and `oceanTime` stayed 0 (the shaders' TimeVector and the sea's wave clock), no water
volume was passed (so no wave registers, no water box for the look, caustics or Enhanced water) and the water quality was always Original,
whatever the preset. Water surfaces stood still in every cutscene; what still moved was effect particles (waterfalls, splashes), which tick
on the frame clock [I: that is the "water animates in some" report].
[O static] tru.exe does not stop the water under a stream: 0x5DFBE0 GAMELOOP_Process runs the water / wetness clocks with the rest of the world
("Game loop during a stream" above). Ours now fills the world's part of every cutscene frame with the same code as play
(`fillWorldRenderState` in `app/game/main.cpp`, `CineView::worldFrame`): water quality and colour, the loaded units' water volumes with their
waves at the world's sea clock (60 Hz ticks run under the stream plus the part of the next one), the wave field, splash bursts, fading
instances, the atmosphere; the frame clock carries on from play's last frame. The inspector's hold and the pause give no world ticks, so the
water holds with the stream, as the world does in tru.exe's pause (game mode 6).
- [O run] 080_tha_yacht, Original and Enhanced, Vulkan 1080p (`../openunderworld-work/CineFid23-scratch/shots/080-*`): before, frame 220 drew the
  sea with Original water even in Enhanced; now Enhanced draws its own ocean. `--cine-dump`: 4 water volumes on every frame, sea clock 0 -> 40.6 s
  over the 1219 frames (before: 0 volumes, both clocks 0).
- Test `game_cine_water_clock` (GPU, needs `OU_GAME_DIR`): 080_tha_yacht's first 60 frames must each draw a water volume and move both clocks
  on; it fails on the old code ("frame record 0: no water volume").
- Play frames are unchanged by the move: l2_cliffclimb deck, Enhanced, 90 frames, 0.71.0 vs now: mean difference 0.000.

### Stream end and return to play

CineLoop22, 2026-12-10. [O runtime]: Wine, new game -> `001_pro_corridor`, entry detours on the functions below logging the game frame counter
(0xE7F0AC, one per game loop frame), the handler's stream frame (`+0x2C`) and arguments (`../openunderworld-work` -> `/mnt/4TBNVMEXT4/openunderworld-work/CineLoop22-wine/ref/s1-natural/hooks.txt`).

| game frame | what (tru.exe) |
|---|---|
| 239 | `StartCinematic`: FadeOut(15 frames) (0x4A4EB0; `+0x80` preFadeOut, `+0x84` 0.5 s x 30) |
| 269 | 30 game frames later (the WAIT 0.5 s): `cinematic` Play (0x4ADB50) |
| 294 | the stream is playing: event 0 handled (vt 45), FadeIn(15) (0x4A4EF0) in the same frame |
| 471 | event 8 handled at stream frame 85 (the rubble pile's terrain group comes back) |
| 751 | stream frame -1: 0x5901A0 MultiplexStream_Update -> 0x57FFE0 MultiplexStream_ReleaseCinematic -> handler vt 1 0x456FA0 -> 0x455D90 PlaceInstancesAtTails, **then** event 1 handled, FadeOut(1) and FadeIn(15) — all in this one frame |

- [O runtime] The stream's 226 frames took 457 game frames (the game ran at about 60 frames a second, the stream at 30): the world and the scripts ran every frame in between.
- [O runtime] Event 1 comes after the end placement and in the same frame; with `+0x8C` warpLara 0 (001) there is no WAIT, so FadeOut(1) and FadeIn(15) are issued together:
  FadeOut(1) jumps to black (frames < 2) and the FadeIn then starts from black, so play returns through a 0.5 s fade from black [I: what the screen shows on the first frame after, not captured here;
  CineTrans15 saw a hard cut for 001, which a FadeIn from a 1-frame black looks like at 0.27 s sampling].
- [O runtime] Event 8 of `001_pro_corridor` arrives at stream frame 85: [O data] the stream DRM's frame-85 record, command 0x33 a1 8 on 4483 ("Stream effect events").
- [O bytecode] Control comes back through the script's event 1 only (Lara's control, monsters, weapons, cinematic lighting off); the camera leaves mode 0xB when the handler is released [I: the camera code was not traced].

### Skipping

CineLoop22, 2026-12-10. [O bytecode] unless marked; actions from the input map (generalbank DTP 47, `W/gameplaygoal/melee/am.txt`).

- The engine has no skip key: skipping is the cinematic base script reacting to input actions. 0x4AFF70 Input_DispatchScriptEvents sends each input action pressed this
  frame (controller 0; actions 1..144, flag 0x10) to the scripts' vt 9 OnInputAction(action, controller) through 0x7982E0.
- 3523 vt 9 (function 6) opens the prompt when **all** hold: `+0x3D` cinePlaying, `+0x94` skipClockDone == 1, the game is not paused (`uigamedata` 10 = 0x77BC30:
  game mode 0xE7F143 != 6), `+0x98` skipDisabled == 0, and the action is **13** (input map: control 1 = virtual button 2, Crouch / Roll: Left Ctrl, pad B; [O runtime] Left Ctrl sends action 13, Space action 14).
  First press: the skip prompt screen (`+0x278`, type 3581, `cinematic_object.drm` section 18) is shown (3581 vt 2: `uigamedata` 3 0x77BC00 sets the UI flag 0xFAE8DE, `uiscreen` 6 show),
  `+0x95` promptShown = 1. Action 13 again while it is shown: prompt hidden, skip clock Stop, alarm **0.4 s** (0x3ECCCCCD), Start, skipClockDone = 0, promptShown = 0.
- Skip clock `+0x90` (`clock`, init2 1.0 [I: first alarm 1 s after event 0]); its alarm calls 3523 vt 1 (function 9), which sets skipClockDone = 1 ("Cine Skip Clock Done").
  So the prompt cannot open in the first moment of a stream nor within 0.4 s of being dismissed.
- The prompt (3581 vt 14, function 3) takes action **14** (control 0 = virtual button 3, Jump: Space, pad A): the cinematic object's `+0x96` skipConfirmed = 1, `+0x81`
  postFadeOut = 1, skipClockDone = 0, FadeOut(FTOI(1/30) = 0 frames: black at once), `cinematic` 5 (0x4ADBB0: when 0x4ABD80 the stream is playing,
  0x5B2550 CineStream_Release releases it), "Skipping Cine, A was pressed", prompt hidden (3581 vt 3), `corebase` 36 (0x775E90 -> 0x4829A0 Input_ResetAllDevices: no key stays held). Action 13 on the prompt only hides it.
  A skip therefore always ends black and fades in after event 1 (`+0x81` forced to 1), even for a stream whose type has no post fade.
- Unskippable: `+0x98` skipDisabled = 1 in types 12097 (l3_main_bedroom / l3_chamberrockhall, stream unit 1 index 0: `001_pro_corridor`, [O runtime] the 001 instance reads 1) and 8003 (l1_seatop / l1_cineseatop,
  unit 6 index 0). [O test] l1_seatop's 030_med_yacht (997, type 5790) reads 0: the chapter-1 intro can be skipped; the 8003 instance is none of l1_seatop's
  stream-playing cinematics [U: which stream it plays].
- [O runtime] Wine run (`/mnt/4TBNVMEXT4/openunderworld-work/CineLoop22-wine/ref/s1-skip`: `keys.txt` script flags after each key, `hooks.txt`, screenshots `f*.png`), 001 with its
  instance's `+0x98` set to 0 by hand so it can be skipped (game frame = 0xE7F0AC, about 60 a second; stream frame in brackets):
  1. 295: event 0. 310 (5): Left Ctrl while skipClockDone = 0 and skipDisabled = 1 — nothing. About 1 s after event 0 skipClockDone reads 1 (the 1.0 s first alarm).
  2. 424 (62): Space with no prompt — nothing. 442 (71): Left Ctrl — the prompt shows: a dark strip at the bottom, "space YES   SKIP CINEMATIC?   Control NO"; the stream keeps playing under it.
  3. 485 (92): Left Ctrl — the prompt closes. 502 (101, 0.28 s later): Left Ctrl — nothing (the 0.4 s clock). 545 (122, 1 s after the close): Left Ctrl — the prompt shows again.
  4. 587 (143): Space — in that one frame: FadeOut(0) (from the prompt's script), `cinematic` 5 -> 0x5B2550 CineStream_Release -> 0x57FFE0 -> handler vt 1 0x456FA0 -> **0x455D90 PlaceInstancesAtTails**
     (the stream's instances are put where the stream leaves them, as at a natural end), then event 1: FadeOut(1), FadeIn(15). The next screenshot is black with the prompt strip still drawn,
     then play (Lara in the corridor where the stream ends) fades in from black over 0.5 s.
  - The gameplay dispatch 0x7982E0 logged action 14 one game frame after the skip (588): the prompt screen gets its action 14 through another path [I: the UI screen input].
- [U] Events still pending in the stream when it is skipped (001 has none after frame 85): whether tru.exe sends them is not observed or traced.
- Pausing (Esc) during a stream. [O runtime] (`ref/s1-esc`): Esc at stream frame 47 sets game mode 0xE7F143 = 6 and shows a bottom strip "space RESUME" (not the full pause menu);
  the stream frame stays at 47 for the 3.5 s sampled while game frames keep counting; a second Esc does not resume (mode stays 6) [I: Space resumes, from the strip's text; not pressed].
  [O static] 0x5D4780 PauseMenu_Open does nothing while the skip prompt is open (UI flag 0xFAE8DE, 0x77BC10) or Lara is dead (0x6E7860 Player_GetHealth), else sets mode 6,
  0xE7F0B4 |= 0x10000000, pauses the world sounds (0x5874B0 SOUND_PauseWorldSound) and the input state (0x4834D0); while paused, 3523 vt 9 refuses the skip prompt (mode 6).
- Ours (`World::cinematicSkipInput`, `playCinematic`): the same logic on the instance's own members (`+0x3D`, `+0x81`, `+0x90` clock, `+0x94`..`+0x96`, `+0x98` from the data):
  Crouch / Roll (`drop` binding) opens / closes the prompt, Jump confirms it; black at once, the player returns and `World::checkLevelEnd` runs the end as for a natural one
  (pending stream events, placement, event 1 with its fades, the end helper; a level end's next chapter). The prompt strip draws locals.bin 1284 / 1283 / 1285 with the bound
  controls [I: placement by eye from `s1-skip`]. Esc / Start (`pause`) pauses the stream, its sound track and the world with the "<jump> RESUME" strip (103); Jump resumes
  (the track restarts from the stream time); no pause while the prompt shows. `OU_CINE_SKIP_AT=FRAME` (captures, tests) presses Crouch/Roll at that stream frame
  and Jump 15 frames later through the same input. With `--replay-input` the cutscene takes no input. Not ours: the prompt's own UI script (3581, its fade-in
  animation [U]), `corebase` 36's device reset (ours re-reads the devices afterwards).

### Video screens (the yacht laptop)

CineVideo17, 2026-12-07. [O] The laptop of the yacht cutscenes (`co_zip_laptop`, objectlist 318) has a screen material (8142, `ps` library 816 / `vs` 817) whose only texture is
the class-1 instance sampler (`src 2, cls 1`, fallback texture 143: a flat 64x64 (79, 87, 115)); drawn as is it is the blue-grey rectangle. The picture is not a movie: tru.exe's only Bink caller is
the full-screen player (0x4A0C70 MOVIE_Open, called by 0x4A12B0 MOVIE_Play from the menu / New Game / extras movie / credits, not from any cinematic or object code), `Movies\` holds only
`intro`, `prevontr`, `explode`, `medsea_loop`, `credits` (docs/formats/VIDEO.md), and neither the bigfiles (no `BIKi` magic in `bigfile.00x` / `patch.000`) nor any `.mul` packet (types 0 audio / 1 cine only)
carry another video.
- [O data] The call partners are ordinary stream instances of the same cutscene: `zip` (118 bones) and `co_alister` (93 bones), animated for the whole stream at about (-18700, -8400, 26900) in
  `030_med_yacht` (z 26610 floor .. 27216 head: about 25000 above the yacht deck, x -18900..-18400, y -8750..-7920, over the whole 2514 frames), where nothing else is. Their `co_light_rig_two` is a normal light rig
  (6 lights near the laptop). `co_wp_handgun` x2 / `co_recorder` / `co_lara_backpack` / `co_yacht` are props of the same stream.
- [O, CineMirror22] The original renders the world from a camera record into the laptop's instance texture (MonitorDrawable in camera mode, next section): `l1_seatop` intro 1816 names camera record 1,
  `l2_cliffclimb` intro 3925 record 2, field of view 27° / 30°. The partners stand in front of that camera.
- Ours (CineMirror22, 2026-12-10; replaces CineVideo17's rasterised stand-in, `cine::SoftView` / `src/cine/ScreenVideo.*` removed): `playCinematic` turns the laptop actor's `src 2` instance samplers into
  `render::kMonitorViewTexture` and, every frame its posed bounds are in view, asks the renderer for a `MonitorView::Mode::Camera` view from the record (rows x right, y up, z the look, position + the unit offset [I: row order as the
  game camera's matrix]; field of view taken as vertical [I]). The renderers draw it in their planar-reflection pass (75 % of the screen, the whole scene; RENDERING.md "Planar reflection"). Viewed (030_med_yacht frames 1733 and others,
  Vulkan and OpenGL, 1080p, Original preset): Alister and Zip at their desk with the monitors behind them fill the laptop screen, upright, the same on both renderers. [U] no Wine frame of the laptop to compare with.
- Where an in-world video / render-to-texture appears (all 53 streams scanned for screen-like objects, `co_zip_laptop`, `co_laptop_blank`, `co_monitor_frame`, `co_pda`, `co_cine160_mirror`, `co_mirror_rig`):
  `030_med_yacht` (intro 1816), `080_tha_yacht` (3925), `110_tha_yachtexit` (3925; the closed laptop `co_laptop_blank` 3924 shows nothing). Not videos: `co_pda` in `220_mex_exit` has its own static texture (5424);
  `060_med_natla`, `160_man_shot` and `270_shp_escape` have planar mirrors (next section). `186_mex_calendar_mirror` has no mirror object despite its name (its 6 actors are the light rig, Lara, two `co_wp_handgun`, `co_recorder`, `co_shadow_card`) [O data, CineValidate22].

### Mirrors and monitors (MonitorDrawable, intro data type 18)

CineMirror22, 2026-12-09, static (tru.exe bytes + zword, data read with a throwaway probe over 112 units); not yet checked under Wine.

**Creation.** [O] An intro whose intro data (intro +0x78) has type 18 gets a MonitorDrawable when its instance is born: 0x5DA230 GAMELOOP_UpdateTime registers 0x6D1AC0 (call it
`MonitorDrawable_CreateFromIntroData`) for type 0x12 through 0x5B4310 (`IntroDataHook_Register`: table 0xDA2020, count 0xD98FA4); 0x5B42C0 (`IntroDataHook_Dispatch`, called from instance birth 0x5BB51F / 0x5BCF92) calls the hook with
(instance, intro data + 4). The other registered types: 7 / 8 / 9 0x69EAB0, 0xB 0x6AC720 WaterVolume_TypeHookInit, 0x400 0x780D20, ... 0x6D1AC0 allocates a 0x3E0-byte MonitorDrawable (ctor 0x6D0C20, vtable 0x85D468) and fills, with `p` = intro data + 4:

| MonitorDrawable field | from | meaning |
|---|---|---|
| +0x38C `monitorMode` | unit data (Level +0x74) +0x130 count of the instance's own unit | [O] 0 ("camera" mode) when the unit has camera records, 1 ("mirror" mode) when it has none. [I] the records are the unit's fixed cameras (0x60 bytes: 4x4 matrix, then 45, 45, ...; `l1_kraken_room` has 22) |
| +0x368 `useAuthoredMirrorCamera` | byte `p`+0x2C | [O] mirror mode only: 0 = reflect the scene camera in the plane (0x6D10B0); else use rig bone 4 as is. All 6 type-18 intros in the game have 0 |
| +0x370 `cameraRecord` | s16 `p`+0x34 | [O] camera mode: index into the camera records (unit data +0x134, 0x60 each); -1 on every mirror |
| +0x37C `mirrorRigHandle` | u16 `p`+0x2E intro uid | [O] the rig whose bones give the mirror (on every mirror: the rig itself) |
| +0x374 `mirrorSurfaceHandle` | u16 `p`+0x30 intro uid | [O] the instance that shows the reflection (the next intro: `co_cine160_mirror` / `co_test_tube`) |
| +0x384 `ownerHandle` | the birthing instance | [O] |
| +0x390 `unknownMaterialId` | u32 `p`+0x38 | [O] 6988 on all six (the mirror material's id, also on the laptops); no reader found [U] |
| +0x394 `introParams` | `p` | [O] read later: +0x3C `maxOpacity`, +0x40 `fadeNearDistance`, +0x44 `fadeFarDistance`, +0x48 `fieldOfViewDegrees` (camera mode) |
| +0x36C `renderTarget` | created on first use | [O] `g_pcRenderDevice` (0xA1407C) vtable +0xCC 0x508410 cdc::PCRenderDevice::CreateRenderTarget(75, 75, 0x1B): flag 0x10 makes the sizes percent of the back buffer (0x50FEC0: size x back buffer x 0.01), so **75 % x 75 % of the screen**, colour + depth (flags 1 / 2) |

In camera mode 0x6D1AC0 also replaces the instance's own drawable (+0x244) with the MonitorDrawable and remembers it in 0xED3464 (`g_lastCameraMonitor`); every MonitorDrawable goes into the list 0x8AFDEC/0x8AFDF4.
Unknown fields: `p`+0x0E u16 (an intro uid, e.g. 4301 for the 160 mirror, 1864 on the l1_seatop laptop) and `p`+0x32 u16 (same value), `p`+0x24 relocated pointer, `p`+0x4C (0x10 / 0x403), `p`+0x58 (0x300) [U].

**The six type-18 intros** [O data]:

| unit | intro | object | mode | surface | maxOpacity / fade near..far (units) / fov | cutscene |
|---|---|---|---|---|---|---|
| l1_seatop | 1816 | co_zip_laptop | camera, record 1 | - | (fade unused) / 27° | 030_med_yacht |
| l2_cliffclimb | 3925 | co_zip_laptop | camera, record 2 | - | (fade unused) / 30° | 080_tha_yacht, 110_tha_yachtexit |
| l1_ship_natla_room | 1370 | co_mirror_rig | mirror | 1371 co_test_tube | 1.0 / 500..2500 | 060_med_natla (both are actors) |
| l6_ship_natla_room | 1398 | co_mirror_rig | mirror | 1399 co_test_tube | 0.681 / 500..2500 | 270_shp_escape (both are actors) |
| l3_main_hall | 4124 | co_mirror_rig | mirror | 4125 co_cine160_mirror | 0.955 / 500..1000 | 160_man_shot (both are actors) |
| l1_ship_engine_hall | 1430 | co_mirror_rig | mirror | 1431 co_test_tube | 1.0 / 500..2500 | none (same placement as 1370) |

**Each frame.** [O] 0x6D1A70 (MonitorDrawable draw, vtable slot 7) runs when the owner is drawn: if a monitor pass is being drawn (0x5C0560 render pass mode != 0) it does nothing; in camera mode it draws the
owner's own mesh (0x5BBA90 cdc::InstanceDrawable::Draw), in mirror mode it does **not** (the rig, an opaque 2571 x 1453 plane, is never visible); then it stores the draw matrix (+0x3A0) and adds itself to the frame list (0x6D1A00 `Monitor_AddToRenderList`, 0x8AFDE0/0x8AFDE8).
So a mirror is rendered only in frames where the rig is drawn (in view); [I] not tied to cutscenes at all. During a cutscene (0x453F00 Cinematic_IsGlobalPlaying) with the flag 0xED3468 set (script `corebase` function 33, 0x796060 -> 0x775DA0 -> 0x6D0CB0, a bool) the last camera monitor is added even when not in view.
0x6D1C70 (Monitor_RenderTargets_guess; called from the frame function 0x773BF0) first runs 0x6D1770 (`Monitor_UpdateList`: drops monitors whose owner died; in mirror mode resolves the rig by uid (0x5B3950 INSTANCE_Find) and hands it the MonitorDrawable), then for each listed monitor:
1. Saves the scene camera's matrix (camera +0x30) and field of view (+0x20).
2. Camera mode: fov = `p`+0x48 degrees; 0x6D1680 (`Monitor_ApplyCameraRecord`) sets the camera matrix to the record's matrix with its translation moved by the unit's offset (0x5C1E20 Unit_GetOffset). No clip plane.
3. Mirror mode: 0x6D1450 (`MirrorMonitor_BuildQuadAndPlane`) reads the rig's bone matrices (instance +0x90): corners A = bone 1, B = bone 2, C = bone 3 translations, D = A + C - B;
   plane normal = normalize(cross(D - A, B - A)) (0x49D270 Vector4_Normalize), plane point = bone 0 translation; the plane is (n, -n.point). It also fills a 4-vertex quad A, B, C, D with uv (1,0) (0,0) (0,1) (1,1), triangles (3,1,0) and (3,2,1)
   (0x78E5A0 / 0x78E5B0 / 0x78E6B0 BasicRenderMesh at MonitorDrawable +0x24; [U] nothing found that draws it) and a candidate camera = bone 4's matrix with its third row negated (used only when `useAuthoredMirrorCamera` != 0).
   With `useAuthoredMirrorCamera` = 0 (every mirror), 0x6D10B0 (`MirrorMonitor_ReflectCamera`) reflects the scene camera in the plane: each axis row v -> v - 2 (n.v) n, the position p -> p - 2 (n.p + d) n (no handedness fix [U: cull mode]),
   and builds the lookup matrix T = transpose(reflected rotation) x 0x5129D0 Matrix_PerspectiveFovLH(scene camera's fov / aspect / near / far, camera +0x18..+0x24) x bias (x 0.5, y -0.5, + 0.5) (0x49AAA0, 0x49B650 Matrix_Multiply4x4_guess). The scene camera becomes the reflected one.
4. 0x773390 (`Monitor_RenderView`) renders the scene into the target: viewport (0, 0, 1, 1), the clip plane copied to camera +0xD0..+0xDC with enable byte +0xC9 (mirror mode: the plane, so nothing behind the mirror is drawn), render pass mode 1 (0x5C04C0(1): pass mask 0x2000000 [I]), scene draw through 0xDBA164 vtable +4, then restores everything.
5. Restores the camera matrix and fov.
6. Camera mode: binds the target as the owner's instance texture (owner drawable vtable +0x20(-1, 0, target texture)).
   Mirror mode: 0x6D0CC0 (`MirrorMonitor_SetSurfaceParams`) on the surface instance (`mirrorSurfaceHandle`): opacity = `maxOpacity` x (1 - clamp((|n.(lara - point)| - fadeNear) / (fadeFar - fadeNear), 0, 1)), Lara = 0xE7F094 g_PlayerInstance bone 1 (+0x70 of her bone matrices);
   sets InstanceParams (drawable vtable +0x50) 0..3 = rows of T as (x, y, z, 1), 4 = the main camera position (0x5E7850 Camera_GetMatrix +0x30), 5 = (opacity, n.x, n.y, n.z), 6 = (point.x, point.y, point.z, 0), and binds the target as its instance texture.
The list is emptied after the loop (0x8AFDE0 = 0).

**The surface's material** [O]. `co_cine160_mirror` and `co_test_tube` share material 6988: additive blend, one sampler `source 2 / class 1` (the instance texture; fallback texture 121), 7 pixel InstanceParams (material +0x71 = 7: c132..c138), shader libraries vs 679 / ps 678. ps 678 (all 4 slots the same):
with v0 = the world position: eye ray r = normalize(cameraPos (c1) - v0); its reflection in n (c137.yzw): q = 2 (n.r) n - r; uv = (q.x c132 + q.y c133 + q.z c134).xy / (...).z; colour = texture(uv) x MaterialParams.x (c100) x opacity (c137.x), fogged (AttenuationSampler s15, FogColor c0), alpha MaterialOpacity (c98).
(c138.w = 0, so the step that would first project v0 onto the plane is off.) This is the same direction-only lookup as the water reflection (`original::reflection`, RENDERING.md "Planar reflection": 0x5CE800 Reflection_RenderMirroredScene, target 50 % CreateRenderTarget(50, 50, 0x19)).
Without a monitor the instance texture is the fallback 121, so the surface adds the plain texture x opacity [U: what 121 looks like].

**Ours** (CineMirror22, 2026-12-10). `formats::Intro::monitor` holds the type-18 fields above (`Unit::cameraRecords` the records). In a cutscene (`playCinematic`) the mirror rig actor keeps its bones but
not its meshes; each frame `cine::mirrorPlane` builds the glass from its bones 0-3 (0x6D1450) and `cine::mirrorOpacity` the strength from Lara's bone 1 (0x6D0CC0); while the glass quad is in view
`FrameOptions::monitorView` (Mode::Mirror) asks the renderer for the reflection. The surface actor's `src 2` instance samplers read `render::kMonitorViewTexture`: both renderers draw the scene from the camera reflected in the
plane (`original::monitorReflection`, oblique near plane on the glass) into the planar-reflection target and give the surface draws c132-c134 (the eye-ray rows) and c137 / c138 (`ObjectBlock::waves[2..3]`, material flag 32).
Differences: the monitor view is a second pass beside the water's reflection (both in the yacht cutscenes); the target is 75 % of the screen as tru.exe's, at the scene's MSAA count (Vulkan); c135 / c136 (T's 4th row, the camera position; ps 678 reads neither) are not set.
Viewed (Vulkan and OpenGL, 1080p, Original preset; the two renderers match): 060_med_natla frame 1644 (Lara's face reflected in the tube behind Natla), 160_man_shot frames 882 / 1029 (the burning hall reflected over the glass wall Lara walks along; the second Lara behind the glass is an actor, there before the change too),
270_shp_escape frames 664-1217, e.g. 885 (Lara reflected in the tube in front of Natla). 186_mex_calendar_mirror has no type-18 intro, so no monitor view (8 frames viewed).
[U] Wine frames of the mirrors were not captured: the harness reaches units by `wmem goto`, not cutscenes.

Viewed renders (`../openunderworld-work/screens/cine`): 001_pro_corridor frames 40 and 150 (Lara walking into the
corridor, the rubble actor flying; "My god!"), 060_med_natla frames 130 ("Damn, it's too small..." close-up), 420
(Amanda on the walkway), 700 (Lara close-up, two-line ticker), 850 (Natla in the cage, wings folded); 220_mex_exit frame
300 (Lara with the headset in l4_ballcourt, "Zip, I have everything I need to get Thor's hammer."). Faces of co_*
characters were reported green; not reproduced at 0.65.0 (BUGS OU-REN-003: faces textured, Vulkan and OpenGL, both presets; a pale yellow-green cast in teal light is unverified against tru.exe [U]).

Sweep note (CineLook15, tru.exe Wine frames vs ours, 001_pro_corridor): [O] the original shows the corridor stairs
until the explosion (frame ~91); ours drew l3_main_bedroom's rubble-pile terrain (render section 12029, cell
terrainData group 1) from frame 0. The cinematic_object script (4483) runs `terraingroup` SetEnabled(false) before
the stream; the render side now skips terrain sections of a disabled group (`World::terrainDrawn`, cells'
`{ref,0,1,TerrainGroup*}` array parsed into `Unit::terrainGroupOf`). The pile comes back (CinePrologue16): [O data] the
cinematic_object's script (type 12097, vt 45) handles **event 8** with `terraingroup` SetEnabled(true), sent by the stream's effect event record at frame 85
(command 0x33 a1 8 on 4483, "Stream effect events"; the .mul header lists no events; actor 4490 `co_ma_main_bedroom_rubble` only holds ~900 debris vertices at the stairs, not the pile). [O] The stream is three shots, cuts at frames 0 / 70 / 117 (every channel jumps together). The camera faces the stairs (+y) in shots 1 and 3 and away from them
in shot 2, the explosion at the other end of the corridor; at frame 117 the rubble actor's pieces also jump onto the pile terrain's area (y 7500-8300; rasterised
against the terrain pile, they cover a few stones of it, the pile itself is the terrain). [O Wine] tru.exe's frames (CineLook15 `orig/001`, 0.27 s apart) show the stairs clear
for the whole first shot (frames 0-69; the "clear until frame 23" in earlier notes was only the sampling of ours) and the pile in the shot after the explosion. [O Wine]
tru.exe handles event 8 at stream frame **85** (CineLoop22, breakpoint on the 12097 vt 45 handler in a natural playback, s1-natural), inside the explosion shot
(70-116) whose camera faces away from the stairs; ours sends it from that record (`CineView::streamEvent`, `World::cinematicStreamEvent`). A skipped stream
sends the script calls still ahead [I: 0x57FFE0 releases the stream without them], the cutscene redraws terrain whose group is switched back on, and the group stays on in play.
030_med_yacht (CineYacht17): [O data] the stream's `co_yacht` actor (intro 1824, at (-21277, -9094, 1466)) is the cutscene's own yacht; the level's `ms_uo_yacht` 998 (loose
body, at (-21327, -3753, 1728), 5340 units off) is another instance of the same model, and ours drew both (two white yachts at frame 167). [O bytecode] l1_seatop's cinematic_object 997
(script 5790) hides 998 in its start handler (vt 58, event 0: `instance` 60 SetHidden(1) on its `instanceref` 998) and shows it in the end handler (vt 60, event 1). Ours already ran
both handlers but the cutscene drew the scene uploaded before the tick's hide: `playCinematic` now collapses the level meshes of every script object that is hidden then, besides the actors'
static copies; `ou-game --cine` starts the stream's cinematic_object event 0 too (`World::beginCinematic`), so it hides what the game hides (the 001 rubble pile, 998). The cutscene ends with
Lara in the sea beside where co_yacht stood, then 997 puts her on 998's stern (World.cpp "12 ticks"). Test `StreamReal.LevelYachtIsHiddenWhileTheOpeningCutscenePlays`.
Still open [U]: the original's large yellow fireball/debris/smoke at frames ~91-138 (ours: small flames) and a soft shadow under Lara
(actor 4491 `co_shadow_card` is a static card at z -1872, not under her).

### Stream effect events

[O static + Wine runtime, CineOverlay23] Section 0 of `pc-w\cinstream\<name>.drm` (resource type 0) is the stream's effect event list. tru.exe loads
it with the .mul (0x58AA40, cinstream case: 0x551470 into MultiplexStream +0x79C) and runs it through 0x5BBFD0 AnimEvent_RunEffectRecords:
every update the records whose frame lies in [previous stream frame, current) (0x5901A0 MultiplexStream_Update, variant 0), the variant-1
records when the stream starts (0x585CE0) and the variant-2 records when it is released (0x57FFE0; natural end or skip). All 53 streams have
one (2 to 191 records; `fx::parseStreamEvents`).

- Record: `u16 info, u16 frame, u32 target intro uid, u16 uber index (0xFFFF none), u8, u8 event byte, command (u16 type, u16 a1, a2, a3,
  ...)`, 12 + (info >> 12) * 4 bytes, ended by 0xFFFF. info as object event records (EFFECTS.md): & 3 kind (1 effect command, 2 camera pad
  command 0x5B69C0, 0 / 3 sounds: none in the data), & 4 disabled, & 0x3F0 material (0 in every record), bits 10-11 the variant.
- Target: 0x5B3950 INSTANCE_Find(uid); uid 1 is globalaniminfo's player id, Lara. The command runs with the target's own object effects
  (0x548850 FX_RunEffectCommand_Flagged -> 0x547B40), so `0x0B 22` on 3942 is fx_cinematics' filter 22. Ours: a stream actor runs it on
  its posed bones (its new effects then ride on bone 0 like those it owned at the start), a level instance at its intro; Lara's get
  owner 1, not play's transient owners < 0, whose endless filters last 1 s: her start-record filter lasts until the release record.
- Ours runs them in `playCinematic` (src/app/game/Cinematic.cpp) on `fx::System`; script calls (0x33) also with effects off.

Commands the 53 lists use (enabled records; v0 / v1 / v2 = variant):

| cmd | records | what it does | ours |
|---|---|---|---|
| 0x03 particles | 1201 v0 | particle emitter def a1 on segment a2 (0x543F70) | yes |
| 0x06 glow | 26 v0, 2 v2 | class 2 glow a1 | yes |
| 0x09 lightning | 150 v0 | class 3 bolt a1 (4 in 340_hel_endgame name uber section 1 of 8401) | yes (uber index not followed) |
| 0x0B screen filter | 137 v0, 48 v1 | class 5 filter a1 (0x535CC0); every v1 one is the player's cutscene grade (080: lara 23, 030: 12, 001: 9) | yes; a filter's second-effect material (the camcorder quads) is drawn by the render side (CineLight23) |
| 0x0E / 0x0F rumble | 2 / 2 v0 | pad shock (045 / 049 kraken) | yes (`System::rumble`) |
| 0x11 light | 3 v0 | class 6 light a1 | yes |
| 0x15 fade by id | 81 v0, 2 v1, 3 v2 | prims with id a1 (0xFFFF all) fade out (0x53D070) | yes |
| 0x18 remove by id | 29 v0, 56 v2 | prims with id a1 removed (0x52F4D0: every prim type, emitters and particle chains too); every stream's release removes the player's (0xFFFF); 030's f350 one ends the funnel plume on 1808 | yes (emitters / particles only on 0xFFFF) |
| 0x22 instance fade | 26 v0, 2 v2 | class 7 fade record a1 (0x52C920) | runs; cutscene actors are not drawn with instance fades [open] |
| 0x32 event sequence | 91 v0 | 0x535EB0 Fx_StartEventSequence on the stream DRM's list DTP a2:a3 (u32 GenericFXObject DTP, then 8-byte records; 055_med_merc's 57 muzzle flashes) | yes (`fx::Library::effectList`, `System::play`) |
| 0x33 script call | 46 v0, 52 v1, 65 v2 | 0x799800: the target's script event a1 (vt 45). v1 a1 0 / v2 a1 1 on the cinematic_object are its start / end events (all 52 triggered streams); others e.g. 001's 8 at 85 (rubble), 030's 9 at 10, 080's 22 at 245 | yes; 0 / 1 stay `World`'s (sent around the stream) |
| 0x34 unit filter weight | 52 v1, 52 v2 | 0xAE3C94 g_ScreenFilterUnitWeight = f32 a2:a3 (eased over a u32 frame count at +8, always 0 here): v1 0.0, v2 1.0 | yes |
| kind 2 0x6C | 5 v1, 5 v2 | 0x5B69C0 AnimEvent_RunCameraPadCommand (145, 180, 245, 320, 340) | no [U: what it does] |

Disabled only (never run): 0x05, 0x21, 0x2C and the player's v1 0x32 in 49 streams.

- Unit filter weight [O static]: 0x5C78A0 Unit_ApplyOwnScreenFilter queues the units' own filters at their weight x 0xAE3C94; the start
  records set it 0, so under a stream the original draws no unit filter (water filters aside) [O Wine runtime: 0xAE3C90..0xAE3C9B
  (target, weight, rate) read 0 throughout 080_tha_yacht, `weight080b` session polled every 0.3 s: 1.0 in play, 0.0 from stream frame 5 to 1112, 1.0 after; asm 0x5C7B41 multiplies the
  slot weight by it before 0x52C480]: the player's v1 filter (a resource filter, endless, removed by the release's `0x18 0xFFFF`) stands
  in for it. In 080 that is lara 23, whose resource is byte-identical to l2_cliffclimb's own filter DTP 11093 [O data: Finish 0.13 /
  blur 4 / curves, ColorDOF blur 4 alpha 1, fog b4aca4 0..56890], so the look is play's; the weight-1 queue entry CineDrift23 read at
  0xADB694 during 080 is this filter (same resource pointer). Ours: `fx::System::unitFilterWeight` multiplies the unit's own filter
  (and its fog block) in cutscenes; play keeps weight 1 (it never runs a stream's records). 060_med_natla frame 924 against Wine
  (Vulkan Original 1280x720): mean abs 107.6 -> 26.6, SSIM 0.515 -> 0.718 (the washed-out white is gone). 080 after the viewfinder (760): mean colour
  78.4 / 84.8 / 69.8 with the events, the same as with the unit filter; frame 100 with the viewfinder 60.1 / 63.4 / 51.6 against Wine's
  59.3 / 62.4 / 50.6 (inside the icons; the play-like grade alone 55.9 / 59.4 / 47.4). Test `game_cine_play_parity`.
- Camcorder viewfinder (080_tha_yacht frames 0-300) [O Wine]: frame-0 records start fx_cinematics (objectlist 133, l2_cliffclimb intro 3942)
  filters 22 and 19, the frame-301 record `0x18 0xFFFF` on 3942 removes them. Both have no filter resource but a second effect (+0x1C
  material): 22 = material 4204 (texture 945, 1024x1024 DXT5 icon sheet: REC, SP, tape, battery, 12bit, A; alpha-blended), 19 = material 847
  (texture 158, 64x64 scan lines tiled 6x6, over a copy of the screen with red / green / blue shifted -0.003 / -0.001 / +0.002 in x, + 0.03 x
  line; constants c100 (6, 6, 0.03, 0.002), c101 (-0.001, -0.003, 1, 0)). tru.exe draws them as full-screen quads after the post filters
  (0x5469A0 FX_DrawScreenFilter -> 0x546340 FX_DrawFilterSecondEffect, alpha = colour alpha x weight -> 0x53EF30, D3D9 trace of frame 100).
  Runtime: a hook on 0x535CC0 saw 22 and 19 start on 3942 at stream frame ~1, filter 20 at ~1215, the player's 23 at the start.
  Test `FxReal.CamcorderStreamEventsStartAndStopTheViewfinder`, `game_cine_effect_events`.

### Loading screen over the opening stream

[O Wine runtime, real time, CineOverlay23; `wmem goto l1_seatop` / `l2_cliffclimb`, the UI clock 0xCDCA34 polled every 20 ms] A chapter's
loading screen (ScriptLoadScreen, script type 6 "uiloading", 0xA13F4C) stays up, still animating, while the level loads and until its opening
stream runs. Then 0x5DFBE0 GAMELOOP_Process's deferred block (cinematic playing, fast-load flag 0xE7F208 set by 0x5D330F) clears the flag and
calls 0x4BDD60 (vt 0x10, the screen's "about to fade out" function), whose colour timeline +0x3B0 runs 0.85 s; the screen is destroyed at its
end. 030: stream frame 0 at 405.688 s, fade from 406.087, gone 406.939 (stream frame 23); 080: 409.704, 410.120, 410.974 (frame 23). The
stream stood at frame 0 for the first ~0.4 s, under the opaque screen. Up to 0.72 ours hid it the moment the stream started.

Ours: a loading screen still up over the game when a stream starts (`fadingChapter`, its load just done) is handed to the cutscene
(`CineView::loadingScreen`), which draws it (`ui::drawLoading`, under the subtitles) fading out linearly over 0.85 s of the frame clock from
the stream's first frame [I: the curve]; a direct `--chapter` start shows it as the menu's New Game would. Test
`game_cine_chapter_loading_screen`. [I] 030's "ONE WEEK EARLIER..." (locals 1307, white at the bottom centre over stream frames ~26-145 in
Wine) is not this screen (gone at frame 23) nor a subtitle; it is likely the chapter title card l1_seatop's start handler (script 5790,
"Opening Chapter Title Screen...") opens [U: its drawing code]; ours shows that text as a HUD title in play only.

### Missing environment

`OU_CINE_SCENE_LOG=1` (any value; logging only, nothing drawn changes) names the stage that leaves an environment
piece out of a cutscene: the loaded units (mesh range, terrain meshes off, which one is the stream's unit), the level
copies the cutscene collapses, every drawable intro of the loaded units the cutscene's scene never had (enemy, dormant
and not introduced, script-hidden), and per shot the camera unit as tru.exe probes it next to our per-unit portal
clips (whole / through a portal / hidden), level objects the world shows or hides under the stream while the
cutscene keeps the start's state, and the script weather. Sweep of all 53 streams: `../openunderworld-work/CineEnvironment23-report.md`.

- Camera unit [O static]: 0x5D4480 Camera_GetCurrentUnit returns the unit at cinematic handler `+0xE0` while a stream
  plays (0xE7F1C0 set), else the active camera's target / the player's unit. 0x455910 writes `+0xE0` (0x455D71) only when
  the camera's ch10 bit 3 is set (every camera in the data) and 0x4540E0 finds one: a 65536-unit segment down (0x4935F0
  Collision_CastSegment), the hit terrain's unit, overridden by the highest portal of a loaded unit above the hit
  (0x5C0630); no hit keeps the last value (0 from the handler's constructor, 0x454347). 0x5D9F90 starts the scene
  (0x5CC6A0, unit `+0xD0`) from that unit. [O Wine] 260_ship_intro: `+0xE0` reads 0 until
  stream frame ~357, then unit 24 (l6_ship_exterior); ours probes it from frame 344 (the shot change). `playCinematic`
  holds that unit the same way (by name, empty at the start, kept on a frame without a hit, probed only with bit 3) and
  starts the portal clips (`unitClips`) from it, else from the stream's unit (standing in for the player's). Up to 0.71
  the clips always started from the stream's unit: in 275_hel_explosion frames 671-871 (the camera under the ice, over
  l7_arctic_sea) l7_arctic_sea was clipped away and the frame was the clear colour (test `game_cine_camera_unit`).
- Look / fog [O static, O capture]: not the camera unit. 0x5D9F90 GAMELOOP_FillMainScene calls 0x5C7CA0
  Unit_BlendNeighbourLooks every drawn frame; it never reads the unit pushed for it (no `8(%ebp)` load) and takes its unit and
  blend point from 0x5E7920 Camera_GetUnitOrDefault (active camera vslot 0x48, else the player instance 0xE7F094).
  CinematicCamera's vslot 0x48 is 0x79C670 `xor eax,eax; ret`, so under a stream it blends the player's unit (instance `+0xE0`,
  or the loaded unit 0xE7F148) at the player instance's position, which the stream writes from Lara's bone 0 every frame
  (0x455104, CineValidate22). Up to 0.71 `cineView` took the look once, at play's Lara. Now `CineView::playerLook` blends it
  each frame at Lara's streamed bone 0 (`game::unitLook(..., at)`): fog set, Original far plane, ambient; streams without a
  Lara track keep the start's look [I: no track moves the player instance]. Sweep (OU_CINE_SCENE_LOG `look at Lara`
  lines): within a stream it changes in 001, 060 (fog 4613..4727 / 17390..17516), 275, 300 and 310 (far plane 37927..42391,
  ambient); 300 frame 4100 SSIM 0.979 against the old look (Vulkan, Original). Test `game_cine_player_look`.
- Unit screen filter [O static, I image]: 0x5C7CA0 Unit_BlendNeighbourLooks calls 0x5C78A0 Unit_ApplyOwnScreenFilter (0x5C85BD) every
  drawn frame, streams included; it adds the unit's own filter at its slot weight x 0xAE3C94 g_ScreenFilterUnitWeight (0x52C480 -> device 0x5074E0) with
  no stream test; every stream's start record (command 0x34) sets that weight 0 and its release record 1 again ("Stream effect events"), so
  under a stream the unit filter is off; 080's start record runs Lara's filter 23 instead, whose resource is byte-identical to
  l2_cliffclimb's own (DTP 11093), so what follows still holds there. The filter is the
  whole resource in one call: its fog block (the 080 haze Wine read under the stream, CineLight23) and its Finish bloom / matrix.
  Up to 0.71 `playCinematic` summed only the fog block; play drew the Finish too (`EffectsView::frame`). 080_tha_yacht frame 100
  (cliffs, no actor in view) against play at the exact same camera and frame clock: SSIM 0.995 / mean abs 3.50 before, 0.998 /
  0.13 after (l2_cliffclimb: bloom 0.065, blur 4, Finish matrix); against Wine (viewfinder masked) mean abs 10.18 -> 8.43,
  SSIM 0.714 -> 0.721, mean luma 52.6 -> 56.2 (Wine 59.8). The unit filter and the DOF cameras' filter now go through one
  `fx::System::screenFilter`; the running effects' own filters (sun glares) are still play-only [open]. Test
  `game_cine_frame_settings` (`screen_filter_bloom`), and the drift guard `game_cine_play_parity`: frame 100 against play at the
  exact stream camera and frame clock (320x180: SSIM 0.998 / mean abs 0.10; without the filter 0.995 / 3.49, fails on mean abs > 1).
- Level objects hidden under the stream [O Wine, O capture]: scripts keep running under a stream (tickWorld), and the
  cinematic_object of 245_val_yeti hides the level's ar_uo_lying_yeti 7036 at the first world tick (320-342: natla_end 8403);
  up to 0.71 the cutscene's level scene kept the start's state, so 245 drew the level yeti lying inside the stream's own
  (frames 30-420 and 570-660). tru.exe's frames 60 / 300 / 660 show one yeti. `playCinematic` now syncs the level copies
  with the world every frame after the world ticks (`syncHiddenObjects`: collapsed while an actor's copy or script-hidden,
  vertices restored when shown again). 245 against Wine, SSIM old -> new: f300 0.660 -> 0.689, f660 0.648 -> 0.656, f60 0.521 ->
  0.518 (one yeti now; lighting differences dominate there) (Vulkan; OpenGL alike). 320-340: natla_end is never in view (no
  pixel change). Test `game_cine_hidden_objects`. Not done:
  dormant objects a script introduces under the stream (030_med_yacht's fish 955 / 956 / 961) are not in the scene at all
  [I, no Wine frame shows them].
- Weather [O static, O Wine]: 0x5DFBE0 GAMELOOP_Process runs 0x547220 -> 0x546FC0 Weather_Process every frame unless
  0xE7F0B8 & 0x1000, streams included; tru.exe's 260_ship_intro shows rain streaks in every outdoor shot. Up to 0.71 ours
  ticked (`weatherTick`) and built (`weather.build`) the original rain only in play, so script rain 50% (260), 20% (001,
  170) was not drawn. `cineView` now ticks it with each world tick under the stream (from the camera the last cutscene frame
  drew; music variable 2 as in play) and builds it with the frame's camera; the first falling drops are logged once
  (`cinematic weather: N rain drops falling`, test `game_cine_weather`).
- Enhanced weather (graphics.weather, `fx::Precip`, Enhanced preset only; not a tru.exe feature): up to 0.71 only play
  built it, so an Enhanced cutscene showed the original rain instead. Play's state (unit / script weather, shelter, wet
  look, the cover query) moved into `fillWeatherState`, which `cineView`'s `worldFrame` calls with the cutscene camera;
  `drawFx` draws the particles (`EffectsView::precipitation`) and logs the first ones (`cinematic weather: N Enhanced rain
  particles`, test `game_cine_enhanced_weather`). Original (weather `auto` = off) is byte-identical (260 frames 20 / 377 /
  802, Vulkan and OpenGL). The snow coat on Lara (`fx::SnowCoat`) stays play-only [open].
- Particle birth / death animations (gulls) [O static + data, O capture]: a particle def's +0x148 / +0x149 byte is an index
  into its object's animation list (0x543F70 -> emitter +0x136 / +0x137, 0x540B80 -> particle +0xF0 / +0xF1). When the def
  has no event list (list id 0), 0x537E90 Fx_SpawnEmitterInstance still creates the instance at the particle (0x5D07E0) and
  plays that animation (0xFF: the first) on it (0x5C5260), so the clip's events run there. fx_seabird's carrier (def 1,
  mode 1, anim 1 `spawn`) starts the gull sprites (defs 0 / 2, texture 2576, anim 2 `bird_call`); ours ran only event lists,
  so the sky of l1_seatop and of 030_med_yacht had no gulls. `fx::System::particleList` now falls back to the animation's
  clip events (`ParticleDef::birthAnim` / `deathAnim`, `ObjectFx::animNames`); a particle tied to such an instance lives
  its own life [I: its instance outlives its clip's events]. Census (all objectlist objects): 145 mode-1 / mode-7 defs now
  run a clip: gulls, flying bugs and butterflies (bird_call / buzz sounds), surf splashes (seatop, cliffclimb, storm ship),
  bubbles, goo pools, falling dust and snow, torches, sparks, grenade / fireball trails. 030 f251 now shows three gulls as
  tru.exe does (positions are random); l1_seatop play shows them (`--camera` at the seabird 1828). l2_cliffclimb play
  frame 90: sim hash unchanged, fx 532 -> 531, SSIM 1.0000. Tests `Fx.BirthAnimationRunsTheClipEventsWithoutAnEventList`,
  `FxReal.SeabirdCarrierSpawnsGulls` (0 particles on the old code).
- Animated level objects under the stream [O static, O capture]: 0x5DFBE0 GAMELOOP_Process runs 0x5B3090 INSTANCE_ProcessAll
  under a stream too, so every instance keeps animating and its clip events run (0x5BA0D0 AnimEvents_RunKeyFrameRange). Up to
  0.72 the cutscene drew the level's script objects, uber sections and bending plants in the pose they had when it started
  (after `--cine` or a load: the bind pose) and ran no object clip events. 080_tha_yacht frame 280: the two macaws on the
  ledge (l2_cliffclimb 2567 `sa_uo_ambient_bird_a`, 2568 `_b`) stood with their wings spread flat. `CineView::poseWorld`
  now poses them every frame as play does (`ScriptedMeshes::pose` / `poseSections`, `BendMeshes::pose`), leaving the stream
  actors' level copies and script-hidden objects to `syncHiddenObjects`; each world tick under the stream runs the enemies'
  and objects' clip events (`EffectsView::events(world, underStream)`; Lara's own stay with the stream, which poses her [I]).
  `OU_CINE_SCENE_LOG` names each object posed (`level object N NAME posed from the world`). Sweep of all 53 streams:
  `../openunderworld-work/CineEnvironment23-scratch/posesweep/` (most: crates, gears, runestones, fish, jellyfish, switches
  that were drawn in the bind pose). Test `game_cine_world_pose`.
- l1_ship_natla_room door 1291 (060_med_natla) [O data, O Wine]: its type 6571's constructor calls `modifiable` 7 (1)
  (member +8 = 1), the door graph's state id 1 = anim `idle_open`; the cinematic's start (type 6556 vt 58) calls 7 (4) on it
  (anim -1: keep the pose), its end 4 (2) (close). tru.exe at 060 frames 600 / 620 (Wine, `goto l1_ship_engine_hall`): 1291's
  leaf segments 1043 units off its root, 1290's 552 [I: open / shut]. Ours handled modifiable 7 only for anim-graph objects and
  graph-less switches, so 1291 started shut and stood in front of the frame-600 camera. A door (`Kind::Door`) now takes the
  state's animation: its open idle → open (state 2), an `idle_close` clip → shut, no animation → unchanged.
- l4_ballcourt statue fires (220_mex_exit) [O data, O Wine]: tru.exe's frames 300-420 hold 10 persistent statue (5466)
  emitters beyond the 12 dust ones of its birth list; they are exactly the enabled effect records of `initialraise` frame 350
  (effects 11-13, 25-27, 40-43). That clip is the statue's raise, which temple 5464 vt 54 (`ReopenFromXibalba`) starts; the
  Xibalba exit switch 5469 (type 13914 vt 55) and debug cheats call it, the cinematic's own start does not. `--cine` starts
  from a fresh load where nothing ran it, so the statue stays on `initial` [O ours, World probe]; with `ReopenFromXibalba` run
  first our world plays `initialraise` (12.67 s) through the stream, and its frame-350 events now run under it. How tru.exe's
  `goto` harness reached the raised state is [U]. Callers of 5464's `ReopenFromXibalba` (290:29ac) in l4_ballcourt [O bytecode]:
  the exit switch's use (13914 vt 55), the unit script's cheat handler (13918 vt 21, cheats 1 / 2) and `is_cheat_button` 6512
  (type 15646 vt 20; not in the Wine session's instance list); the temple's own vt 20 ("on modifiable state changed",
  "Reveal: both calendars solved") is the untested lead for a goto that keeps the prologue's chapter state.
- 060_med_natla frame 600 background [O static, O Wine, O capture]: tru.exe's reference frame (wall with safety signs and a
  gas bottle behind Lara) against ours (pipes and a grating) is a harness artifact, not a missing piece. 0x457100
  CinematicHandlerImpl::DecodeFrames anchors the stream only to a marker whose unit is `g_PlayerInstance->unit` (else the
  origin stays identity, "Area markers → scene origin"). The Wine session jumped with `goto l1_ship_engine_hall`, so the
  player stood in the engine hall while 060's one marker (1364) is in l1_ship_natla_room: the stream played at its raw
  coordinates in a world the goto had moved (every unit +(62.3, 5684.9, -284.5) against ours with the engine hall at 0;
  marker 1364 at (205.8, 8229.1, -284.4)), i.e. in the engine hall's corridor. Ours started from the engine hall with that
  identity origin reproduces the Wine frame (SSIM 0.85, against 0.50 for the anchored view). In play the stream starts from
  cinematic object 1288 in the natla room, the player's unit holds the marker, and the anchored view (ours) is what shows.
- 080_tha_yacht macaws [O data, O Wine, O capture]: the two birds on the ledge (2567 / 2568, sa_uo_ambient_bird_a / _b) are uber
  objects with one section: state 0 loops `idle`; command 1 (trigger 0x10, parameter 0) runs `fly_01`, command 0 (parameter 1)
  `fly_02` (root climbs ~15 000 units over 6.4 s), then state 2 removes the section. Their script (type 8425) sends one of the two
  at random from vt 55, which its player sensor (radius 1264) or the cinematic object calls. l2_cliffclimb's cinematic object 2562
  (type 9512) holds both as `instanceref`s and, in its vt 45, on cinematic event 22 (member +0x23C) calls bird_a's vt 55, waits 20,
  then bird_b's ("Birds flying away done"). tru.exe (Wine, hook on 0x4A4D70 cinematicevent.Equals, `080h`): events 0 at frame 0,
  22 at frame **245**, 1 at the end, none through 0x5B2120 StreamTracker_SendEvent (the header lists no events): [O data] the
  stream DRM's frame-245 effect event record, command 0x33 a1 22 on 2562, sends it ("Stream effect events"); bird_a's section leaves
  its perch between frames 250 and 260, bird_b's between 270 and 280; at frames 100-250 both sit at their intros. Ours runs that record.
  [I] Ours lifts off a few frames earlier (the command and the chained transitions run in one 60 Hz update; Wine's lockstep
  harness takes one update per stream frame), and the clip is random in both. Test `game_cine_stream_events`.
- 230_val_intro anchoring [O static, O Wine, O capture]: 230 is the one stream with two markers, l5_valgrind_tunnel's 7379 (stream
  unit 74) listed first, then l5_startsnow's 7531 (unit 21); every other engine stream has one, in its header unit. 0x457100 uses
  the marker whose unit is the player's (cmp at 0x457671). Wine (`230u`, l5_startsnow's script plays 230 at load): player instance
  `+0xE0` = 21 at frames 100-1400, its position fixed (−56955.4, 9467.0, −60599.0), the handler's camera unit 21 until frame 1240 and
  74 from 1269. Up to 0.72 ours took the first marker it found in any loaded unit, 7379, which put the whole cutscene in the
  tunnel's ice cliffs with no snowfall; anchored to 7531 it is the open snow plain in the blizzard: against Wine frame 648 SSIM
  0.749 -> 0.804 (mean abs 29.6 -> 9.4), 922 0.675 -> 0.808 (68.7 -> 40.6), 205 mean abs 38.1 -> 10.7; the dark slab under the
  jumping bike (sweep frames ~1160 / 1305) is gone (it was tunnel geometry). Test `game_cine_marker_unit`.
  Open [U]: inside the tunnel (frame 1269) ours is hazier than tru.exe (Wine mean RGB 62/71/82, std 24/28/34; ours 76/93/106,
  std 11/13/16). Not the look's unit: 0x5C7CA0 never reads the unit 0x5D9F90 pushes (no `8(%ebp)` load) and blends the player
  instance's unit at its position, both l5_startsnow's under this stream (Wine values above), as ours. Not the unit's own screen
  filter either: ours without it is no closer (frame 1269 SSIM 0.687 -> 0.683, frame 648 worse).
- Bedroom fire after 001 (play) [O Wine, O D3D9 capture, O disasm]: tru.exe gets the colour of a material particle to its pixel
  program unscaled, 0xFF = 1.0: 0x54A510 (the material path of 0x54AEC0 FX_DrawParticleSprites, particle `+0xC0`) unpacks the
  colour bytes / 255 (0x52AD80) and repacks them x 255 (0x54A567..0x54A618); the vertex programs pass it through (`mov o1, v1`)
  and the pixel programs read it as is: ShaderLib 652 (the soft fire, materials 6603-6605 / 6691) rgb = texture x colour, alpha =
  texture alpha x colour alpha x soft fade x c98; lib 17 the same; the distortion libs 21 / 159 / 228 take texture alpha x colour
  alpha (census of every objectlist particle material: libs 17, 21, 151, 159, 163, 167, 174, 181, 207, 221, 228, 260, 286, 483, 487,
  629, 652, 655, 658, 758, 1624; none scales the colour by 2 except lib 151's alpha). rendercap10 bedroom (same camera as the Wine
  shots below): the VB of call 19971575 holds the flame keys C8C8C8 / alpha D7 as vertex colour 0xD7C8C8C8 for soft-sprite draw
  19974139. Ours drew every non-lit material sprite through the sprite renderer's 0x80 = 1.0 scale, i.e. at twice its colour and
  at full alpha; `fx::System::build` now halves (rounded) a material sprite's bytes (lit sprites already read theirs as they are).
  State gap removed first: ours after 001 (`--chapter 0`, no `--no-cinematics`) at tru.exe's camera (45 degrees), 6 / 9 / 12 / 15 s
  after 001 ends, against Wine `bedroom5` / `bedroom6` (8 shots 3 s apart, 6-15 s after 001). Point-set emitters 2470 ours / 2471
  tru.exe (`wmem emitters`); flame particles per 92x80 screen cell (alpha x projected px^2, Wine `wmem fxparts` pool dump, with
  the particle's `+0x1C` scale where `+0x2C & 0x80`) match cell by cell (largest: 5 ours / 6 Wine, 4 / 3), sizes q25/med/q75
  ours 101/124/142 vs 105/135/174 (flames), 269/306/337 vs 266/305/336 (smoke). Flame pixels (R > 170, R - B > 60) in the arch box
  x 520-800, y 200-460: Wine 1070-1757 (mean 1378), ours before 877 / 3000 / 4014 / 853 (mean 2186, 1.59x), after 344 / 2011 / 3295
  / 44 (mean 1424, 1.03x); box luma Wine 23.0-27.3, before 26.5-35.6, after 24.5-31.4 (the spread is the rolling smoke drifting
  over the arch, which both games show). 9e1e4ba3 (particle birth animations) is not involved: with the clip fallback disabled the
  same 221 point-set owners live at tick 989, and in the bedroom the fallback runs only for fx_dust_chunk_fall defs 17 / 18 in the
  chamber rock hall. Test `FxReal.MaterialFlamesReachTheRendererUnscaled` (fails on the old code: alpha 0xFF).
  Open [U]: ours' floor and walls are brighter than tru.exe here also with `--fx off` (floor luma 18.2 without effects, 20.7 with;
  Wine 15.3-16.4 with), i.e. the level lighting, not the fire particles.
- One stream at a time (340_hel_endgame / 320_hel_boss / 342_hel_endgame) [O Wine hook, O disasm, O bytecode]: tru.exe's stream open
  stops a playing stream first: 0x58A7B0 logs "!! STOPPING old cinematic %s to play %s. THERE CAN BE ONLY ONE" (0x850E10; old name
  handler `+4` -> `+0x24`, new name `+0x24`) and calls the old one's Stop (0x58A7E8 -> 0x585980 MultiplexStreamImpl::Stop -> 0x585A37 ->
  0x57FFE0 release, the same release as a natural end: placement at the tails, then event 1 to its cinematic_object). Wine
  (`CineEnvironment23-wine/ref/hook340n`, names read at 0x58A7D3): 340 started by the harness on a fresh l7_yggdrasil_end load
  carries Lara into the boss-arena volume 8303 at stream frame 1350; 320_hel_boss has not played in that state, so its object opens
  320 and that stops 340 (340's frame-1355 event 23 is never delivered); 340's event 1 runs 8263 (script 18669) vt 61 (the
  cinematic base 3523 calls vt 61 at the end of its event-1 path), whose state 3 ": Warping to monastery" puts Lara on l7_monastery's
  8138 and plays 342 through it (Cinematic_Play called from the script thunk, ret 0x796FA4) 47 ticks later, stopping 320. This early
  end of 340 is a harness state, not play: in a game 320 is done long before, and 340 runs to its end (dialogue to frame 5055),
  then the same vt 61 chain plays 342. Ours up to 0.73 kept a stream activated under a playing one for after its end; now
  `World::cinematicReplaced` stops the playing stream (the player ends it within the tick, without its later script calls; a skip
  still runs them), World runs its end (placement, event 1) and plays the new one. Streams started by `ou-game --cine` are not
  replaced [I: tool mode]. Ours starts a stream at its activation (no 0.5 s StartCinematic wait), so 342 replaces 320 after 18 ticks
  (tru.exe 47). Tests `GameReal.ScriptStartedStreamStopsThePlayingOne` (the Wine sequence) and
  `GameReal.EndgameStreamPlaysToItsEndThenTheMonasteryOne` (natural play: 340 all 5139 frames, then 342 in l7_monastery).

Effects on stream actors and lightning end instances (round 7):

- [O] Stream effect records whose target is a stream actor start on that actor's posed bones (tru.exe runs them on the instance
  segments, 0x547B40 FX_RunEffectCommand). Ours set up a per-actor flag for this but never set it (since the effect-event commit), so
  every record effect on an actor started at the actor's intro, often the world origin, and was not seen: 290_hel_gate's hammer 7148
  glow and the arcs in Lara's hand (Wine frame 263), 250_val_hammer's hammer, 055's rifle flashes. 52 of the 53 streams have such
  records (45 on actors other than Lara). Test `game_cine_effects_on_posed_actors` (scene log line).
- [O] 0x537230 FX_StartLightning: LightningDef +0x5C endTargetMode, +0x5A endTargetUid -> prim +0x7C end instance. Mode 0: uid via
  0x5B3950 INSTANCE_Find (then the spawned-instance pool 0x5BEE10); uid 0 or not found -> the owner. Modes 2 / 3 -> the owner; other
  modes -> the player 0xE7F094. 0x53F8C0 Lightning_Draw reads endpoint A from the owner's segment and endpoint B from the end
  instance's segment every frame. Ours: `fx::System::boltEndInstance` (the cinematic resolves stream targets; play has no end
  instances). fx_cine_lightning bolts 1 / 4 end on co_thorhammer 7148 (290); before both ends sat on the proxy (zero length). Test
  `Fx.LightningEndFollowsItsTargetInstance`. [U] def +1 owner redirect through instance links (+0x214/+0x218/+0x21C, 0x5B36F0) is not
  done; mode 1 (player) ends only resolve when Lara is a stream target.
- [O] Non-material particle sprites draw with PS NULL and VS 0x1E373110 (`mov oD0, v1.zyxw`, no scale); stage 0 comes from state block
  0x126D1A38: COLOROP and ALPHAOP D3DTOP_MODULATE2X (TEXTURE, DIFFUSE), so the output is saturate(2 x texture x vertex colour) for
  rgb and alpha (rendercap10 bedroom trace, calls 39240-39248, applied 2334952, draw 20004190). Our rgb x2 matched; alpha was
  t.a x min(2a, 1) (render side, CineLight23).
- [O] 340_hel_endgame frame 3211's arcs and blue glow at the right statue (Wine) come from 320_hel_boss: co_lightning 8293 is born at
  320's start and its birth list starts particle 0 three times (segments 5 / 10 / 15, mode 1, endless, texture 160; Wine hooks on
  0x543F70). 340 never stops it. `ou-game --cine 340_hel_endgame` alone cannot show it. [I] In play, parity needs dormant stream
  actors kept in the world at their tail (0x455D90) with their effects; ours moves actor effects back to the intro after a stream.
- [O] 290_hel_gate frames ~400-450 (the hammer glow on Lara's hand, camera ~250 units from it) are near-saturated in tru.exe too.
  Wine, STEP=0, frame 434 in three runs: mean 0.49, 0.66 and 0.83 (that one r/g/b 0.53 / 0.95 / 1.00, cyan-saturated); frame 400:
  0.56. Ours: 400 0.84, 434 1.00. Sprite-for-sprite against tru.exe's particle pool at 434 (detours at 0x54AEC0
  FX_DrawParticleSprites entry and 0x54B17E, 7186 records): the glow is co_thorhammer particle 0 (texture 163 BC1, key 0 size 316
  +-252, +0x30 & 7 = 2 -> 0x52AE60 mode 5 additive, screen-size fade off: +0xA4 / +0xA5 = 0), 6 alive in tru.exe (sizes 66-414),
  5 in ours (261-468); colours, blend, texture and the size distribution match (ours over 400-450: 76..567, uniform). The draw is
  the same: SRCALPHA / ONE, stage 0 MODULATE2X for rgb and alpha (rendercap10, CineLight23). Composited on the same background
  (ours without particles, texture 163 decoded): ours set -> mean 0.89, tru.exe's set -> 0.61. So the white is this moment's random
  draw of glow sizes and ages; tru.exe itself spans 0.49..0.83 at the same frame. Skipping that particle alone takes ours to
  0.44 / 0.51 / 0.59 (r/g/b).
- [O] The glow sat 61 units nearer the camera in ours. tru.exe's six particles (one shared position, re-derived every frame) are at
  bone 1 x (0.08, 69.54, 0.02), Wine pose records at 434 (bone 1 = bone 0 + (0, -61.7, 0) in bone 0's frame, so bone 0 + (0, 7.81, 0)).
  Particle 0 is attached: def +0xA8 (`ParticleDef::attachSegment`, emitter +0xFC) = 1. At spawn 0x541E37 sets particle +0x2C |=
  0x1008000, +0x10C the instance, +0xD0 the tracked segment slot (0x52D550) and +0x80 the local position, the def offset plus the
  shape offset, not turned by +0xAA's frame; every update (0x54C952) recomputes the world position as the segment's current matrix
  x +0x80 (0x435220). A line (shape 7, 0x541EF2) keeps its world spot, stored in the segment's frame. Ours added the offset to segment
  0 once and left the particle there. Now attached particles live in their segment's frame and follow it (`Particle::attachLocal`);
  the glow is at (67, -24842, 2444), tru.exe's (66.8, -24841.6, 2444.7). [I] velocity and acceleration move the local position (no
  attached particle with a velocity was compared). Users: co_thorhammer particles 0-3, 5, 7, 13-16, 22-24, 28-32, 36, 41, 43-45,
  50-53, co_hell_thrall 26 and 31. Test `Fx.AttachedParticleLivesInItsSegmentFrame`.
- [O] An effect proxy whose effects only start from the stream's records was dropped from the actors: co_hell_thrall 8259 in
  330_hel_thralls (no meshes, 7 stream and model bones; no birth effects, so `fx::System::hasOwner` was false when the scene was
  built). Its records (frame 628) then started at its intro, and at frame 796 its dark-red smoke (particles 4 and 11) filled the
  bottom of the frame (Wine has none there). The actor list now keeps every instance the stream's effect records target
  (0x454BD0 PoseInstance poses every stream instance); the smoke follows its posed bones to the thralls in the doorway, where
  tru.exe shows the red. Test `game_cine_effects_on_posed_actors` (now also 330, uid 8259).
- [O] amanda's particle 14 in 330_hel_thralls (dark wisps from her hand toward the doorway, texture 1378, key blend 4 -> 0x52AE60 mode
  6, SRCALPHA / ONE reverse-subtract) drew long dark streaks at random angles across the doorway at frame 796; Wine shows one dark
  vertical smear below the thralls. Its def has +0x05 & 2 -> emitter +0x24 |= 0x2000 (0x544AA9) -> particle +0x30 |= 0x400
  (0x542ABC, 0x543209; Wine particle pool at 796: the 19 live ones carry 0x8404). 0x54AEC0 FX_DrawParticleSprites tests 0x400 first
  (0x54B6F6) and builds the quad with 0x549EF0 in the world: A = the velocity (+0x60, = +0x40 in the pool), C = A x (0, 0, -1)
  ((-1, 0, 0) when A is vertical), D = A x C, corners +-width on C, +-height on D, turned by +0x94 (0 on all 19 [U: its source]),
  not by the sprite's random rotation; no velocity: not drawn (0x4354D0). Width (f20 x f24 = 3 x 6..86) and height scale
  (+0xB4 / 4096) match ours. Ours drew it camera-facing and rotated; now `ParticleDef::facesVelocity` draws that quad. Test
  `Fx.VelocityFacingParticleIsAQuadSquareToItsVelocity`.
- [O] amanda (330, frame 157) and co_hell_thrall 8259 (628) report (0, 0, 0) on their first effect frame because bone 0 of these
  rigs is the stream origin on every frame (our dump: root_position [0, 0, 0] at 150, 157, 300, 628, 796); the bodies hang on bones
  1+. Actors are posed before the frame's effect records run (`Cinematic.cpp`: the posing loop fills the bones, then
  `runStreamEvents`), so the records already read this frame's bones. No particle of theirs is near the origin: sprite dumps at
  158, 160, 170, 200, 300, 500, 629, 631, 640, 700 and 796 have none within 2000 units of it (only fx_goo_tubes_bowl_ist, a world
  effect placed there). Not a defect.
- [U] 330_hel_thralls frame 796: Wine shows a large orange-white glow in the doorway that ours lacks. Wine particle pool at 796 (STEP=0): about 77
  co_hell_thrall smoke sprites around (-29500, 0, 8000) (+0x30 0x8802: key blend 2 -> mode 5 additive, as ours), in three colour sets:
  27 of RGB (0x70, 0x38, 0x2D) fading out (particle +0x34 life left 1-8 ticks), 25 of (0x80, 0x5E, 0x2B) fading in (life left
  39-73 ticks, so born in the last ~15 frames) and about 25 at alpha 0x80 with colours between the two; sizes 534-1014. Those are
  particles 11 / 12 (keys 0x2B5E80 -> 0x2D3870, life 30, rates 2 and 1/2 per frame) and maybe 19 (key 0 alpha 0x80). Ours at 796:
  18 of particle 11, all fading out, and none of 12 or 19. The stream's records on 8259 (ours, `runStreamEvents`) start 12 at
  frame 650 and 11 at 700, then nothing until 828; with def +0x44 counted in 60 Hz ticks (EFFECTS.md) 11 stops at 775 and 12
  at 750. tru.exe still emits both at 796 (2 game frames per stream frame in the pool records, so its effect clock runs at 60 Hz).
  So tru.exe either keeps these emitters running past +0x44 in a stream (e.g. a record that spans frames), or starts them from
  something our record list lacks; particle 19 is started by no record before 828 in ours. Next: hook the emitter start
  (0x543F70) and the stream record dispatcher in Wine over 330 frames 640-800 to read each start's frame and life.

### Lara's outfit and carried items (CineProps23)

- Draw groups [O Wine, O script run]: the cinematic's start handler (event 0) can hide groups of Lara's outfit through
  `instance` 61 on the player (0x798F10 -> 0x5B3DD0 INSTANCE_HideUnhideDrawGroup). Every traced start (030, 060, 080, 160,
  220, 260) hides group 1; l1_seatop's 997 also hides group 3, the dive harness and tank, for 030_med_yacht. Wine, player
  +0x23C: 0xE07 at every probed 030 frame, 0xE03 four seconds after its end and in 060 / 080 / 260 (+0x240 = 2). The game
  scene ours draws Lara from is built before event 0 runs (World::checkLevelEnd and `--cine` both run it first), so
  `playCinematic` drops the primgroups of `World::laraHiddenGroups()` from its copy of Lara's meshes at the start and
  collapses a mesh left empty (`OU_CINE_SCENE_LOG`: `Lara draw groups hidden 0x...`; test `game_cine_lara_draw_groups`).
  A group changed while the stream plays is not followed [shortcut: no traced stream does]. Open [U]: at 030 f2279 ours
  shows the suit's zipper pull (group 0, texture 438) on her chest, where tru.exe shows none (posing, not a draw group).
- Weapons [O Wine, O script run]: tru.exe keeps Lara's carried items in 15 handle slots (g_PlayerData 0xFADB58 -> +0x500, slot * 0x10 + 4
  and + 0xC: two {instance, serial} handles, 0x6E7B90 Player_GetHandleSlotInstance). Wine, every probed cutscene: 0 wp_handgun x2, 1 the
  secondary (030 / 060 wp_speargun, 080 wp_uzi x2, 260 wp_assault_rifle), 2 wp_thorhammer, 3 g_grapple, 4 g_grenade_thrower, 6
  g_personal_light, 7 g_binoculars, 8 / 14 the gauntlets, 9 g_belt, 10 g_divinggear, 11 g_lighter, 12 g_pda. Each sits at one of her
  HInfo markers (instance +0x222; handguns 4 / 6, uzis 36 / 37, rifles 15, Mjolnir 31). The cinematic base 3523 fn 10 (every start) calls
  larabase 16 (0x79A090 -> 0x779480 Lara_SetWeaponSlotVisible, flag 0x800 on both models) for its `invslot` locals 0, 2 and 7; 030's start
  (997, type 5790) also for 1. Wine: hidden = exactly those slots plus 4 (the grenade thrower is never shown). Ours' VM left `invslot` locals
  0 (their record's value, 0x778770, as `soundgroup`'s), so nothing was hidden and the cutscene drew no weapon at all. Now
  `Runtime::playerHiddenSlots` keeps the slots larabase 16 hid (cleared at the stream's end, not saved) and `playCinematic` poses Lara's
  weapon meshes (CombatView's) at their play mounts (`World::gunMount`) on her stream bones, slot 0 for the pistols, 2 for Mjolnir, 1 for
  the rest (`OU_CINE_SCENE_LOG`: `Lara carries rifle@15 (weapon slots hidden 0x85)`; test `game_cine_lara_weapons`). `--cine` takes the
  chapter of the stream's unit (it took the prologue's: a shotgun in 080). Open [U]: the gear (grapple, PDA, lighter, light, belt and
  gauntlet objects, diving gear) has no model in ours outside its outfit draw groups, in cutscenes and in play (080's grapple at her hip).
  0xE03 vs ours 0xE01 in 080 / 260 (group 2) shows nothing: the jungle outfits have no group-2 primgroup.
- Camera monitors [O static, O data, O Wine]: 0x6D1680 copies the unit camera record into the monitor camera's matrix unchanged; every
  record is left-handed (row 0 = row 1 (up) x row 2 (look); the play camera's row 0 is look x up), so the laptop's picture is the mirror
  image of a camera built from look and up, as ours built it (030 f1759: the hooded figure stands left of Zip in tru.exe, right in ours).
  `cine::recordMirrorsPicture` tells the handedness; `cine::mirrorPictureU` flips u on the screen submeshes (copying vertices the frame
  shares). The laptop shader's scrolling noise reads the same u and is mirrored too [I: not visible]. Tests
  `CineReal.LaptopCameraRecordsMirrorThePicture`, `Cine.MonitorPictureMirrorsOnlyTheScreen`.

### Cutscene lighting (CineLight23)

Compared with tru.exe under Wine (own detours after 0x55FDF2 SetLights and 0x55FE93 SampleIrradiance; 080_tha_yacht frames 450 / 800 /
1000, 220_mex_exit 106 / 355) and against the 30 reference frames of "Frame captures" (SSIM per frame in `../openunderworld-work/CineLight23-report.md`).
Ambient (0xDBA290), fog (near 0xDB6A54, far 0xDB73E0, colour 0xDBC690), the colour ramps and 0xDBA300 match ours exactly [O]; the
differences were in what lights the actors.

- **Light probes x the rig's vars** [O]: 0x454BD0 PoseInstance hands every var channel, interpolated as the bones (held: the frame's
  value), to `g_CineVarChannelCallback` 0x773190, which stores vars 0–2 at 0xFAE690 (index > 2 ignored). 0x773BF0 ColourRamp_Update
  copies 0xFAE690 to 0xAD7CB0 (0x529D10 ColourRamp_SetGlobalColor) while a cinematic handler plays, else (1, 1, 1); 0x52ABF0
  Irradiance_ApplyRegionTintScaleOffset multiplies every sampled probe by it. Wine: 0xAD7CB0 = 0xFAE690 = (0.2730, 0.2740, 0.2721) in
  080 (frames 450–1000), (1, 1, 1) in 220. Rig vars: 080 0.273, 030 0.216, 160 0.26 (0 on frames 364–736), 260 0.26, 060 / 220 1;
  091, 242, 310 have none (the exe keeps the last value [U]; ours 1). Up to 0.71 ours ignored vars (probes at full strength). Ours:
  `cine::Player::probeColour` (vars 0–2 of the instances in header order, the last writer wins, 1 where none) multiplies
  `render::Sky::probes` for the frame (on top of the time of day's scale). Test `CineReal.ProbeColourMatchesTheExe`.
- **Unit lights miss the actors** [O]: 0x55FB60 RenderEntity_SetupLights adds a light to an entity only when `entity +0xE4 & light +0x2CC`
  (`test [esi+0xE4], ecx` at 0x55FD6A); the unit light's mask comes from its record, one byte per bit (0x5C6530 Light_ApplyRecordOverrides:
  +0x97/+0x96/+0x95/+0x94 bits 0–3, +0x9C..+0x9F bits 4–7, +0xA0..+0xA3 bits 8–11, +0x98..+0x9B bits 12–15, +0x8C/+0x8D/+0x8E 0x1000000 /
  0x2000000 / 0x80000000). 080's and 030's unit lights carry 0x8300000F (030 also 0x8100000F, 0x83000005, 0x01000008): none has bit 0x10, the
  receiver of Lara and most actors (instance ch2). Wine 080 frame 450: every receiver-0x10 entity gets exactly the 5 rig lights with mask 0x10,
  the receiver-0x20 one only rig light #3. Up to 0.71 unit lights had every bit, so the level's lamps lit the actors too (080 Lara and the deck
  much brighter). Ours: `scene::Light::recordMask` (formats::parseUnit); a cutscene sets each unit light's mask to `recordMask | ~actorBits`
  (actorBits = the actors' receiver bits except bit 0), so actors are tested as tru.exe does and the level meshes (receiver 1, their own masks not
  decoded) and play keep every unit light. Test `CineReal.UnitLightMasksMissTheActors`.
- **Shadow lights of the rig** [O static, Wine slot choice not read]: 0x504CC0 PCRenderLight_BuildSpecialLightSet keeps at most 3 "special"
  lights (cookie spots and shadow casters) and 3 plain ones per object; a shadow caster is 0x50A080 PCRenderLight::CastsShadows = `+0xC5` bit 2
  AND resource `+0x1878` (= DTP +0x144C, the DTP sitting at resource +0x42C). Bit 2 is 1 from the constructor (0x50B120) and set by 0x50A3A0
  (SetCastsShadows; named deleting_dtor in the export), which the rig's SceneLight 0x58 calls with `ch7 != 0`. Every rig template has +0x144C,
  so a rig light is a shadow light only with ch7 set: 220_mex_exit lights 0 and 1 (key and orange back light), lights 2–5 plain. Up to 0.71 ours
  took the template flag alone: all 6 were shadow lights and an actor kept the first 3, losing the cool fill lights. Ours: `cine::poseLight`
  sets `shadow = template +0x144C && ch7 != 0`. Test `CineReal.RigShadowLightsFollowChannel7`.
- **Probe states for the actors** [O ours]: tru.exe samples the probes for every drawn entity (0x55F530 SceneEntity_SampleIrradiance) and has no
  table; ours keeps the distinct states of a frame in `original::IrradianceSlots` (`sm3::kIrradianceSlots` - 1 = 127), and a mesh placed once it is
  full falls back to slot 0 (the ambient alone). The cutscene scene appends the actors after the level, so in 080_tha_yacht (161 states) and
  220_mex_exit (399 or more) every actor mesh got the ambient only (48 760 and 335 276 placements lost over the streams; 030 / 060 / 160 / 260 never
  fill the table). Wine 220 frame 106: the actors' L00 is about (0.236, 0.263, 0.276). Ours: `IrradianceSlots::assign` places the meshes with a
  receiver mask other than the level's 1 (the actors, instance ch2) first. Play never has such a mesh, so it is unchanged, though 15 of the 38
  self-test levels also fill the table (l2_*, l4_ballcourt, l4_temple, l5_valaskjalf*, l5_valgrind, l7_helheim02/03; level meshes only) [open].
  Test `OriginalShading.CutsceneActorsKeepTheirProbeStateInAFullTable`.
- **Spot shadow maps** [O static + Wine frames, map size and placement [O] decompile]: 0x5050C0 PCShadowManager_RenderShadowMaps gives every
  frame shadow light (CastsShadows, drawn receiver +0x64, a caster +0x65) tiles of the 4096 x 3072 atlas with 0x504F30
  ShadowAtlas_AllocateLightTiles, in list order while they fit: DTP +0x1454 texels (<= 2048, 0x50B5F0 halves it by distance only with `+0xC5`
  bit 1, a unit-record option), <= 16 tiles, <= two of 2048, the pixel budget 0xC00000 (the whole atlas; the sun's 4 tiles first).
  0x504800 sorts them by (size << 16 | tile) descending and packs them into a free-square stack (two 2048² at the top, four 1024² below),
  splitting squares into quadrants. 0x50C420 PCRenderLight_RenderSpotShadowMap draws each: from the cone apex (0x50B910: position moved back
  by DTP +0x14 / tan(outer / 2)) along the light's rows X, Y, direction, 0x509E90 Matrix_BuildPerspectiveFov(outer cone, 1,
  max(far · 1e-5, apex), far = radius + apex) whose z is the *linear* (z − near) / (far − near); the spot caster programs (VS slot 0x10, set
  by 0x505A50) write `o0.z = |w| · z`, so the map holds linear depth; D3DRS_DEPTHBIAS / SLOPESCALEDEPTHBIAS = light +0x10C / +0x110 (0x50B120 /
  0x50A450 defaults 1.52587890625e-5 and 2.2; only unit records change them), casters = drawable list 2 (model instances with material
  0x40000000, 0x504EE0; terrain groups, 0x512400; not exterior terrain). The receivers' WorldToShadowMap (stored at registers +0x140,
  uploaded as PS c158 + 4·slot for slots 0–2 by 0x50A5F0) = tile texture matrix x projection x view; the composite programs divide u, v by w
  and compare the undivided linear depth with 4 hardware-PCF taps (variant 6). Gameplay uses the same pass for level shadow spots (Wine
  §13 of RENDER_PIPELINE.md: 3 atlas tiles in l3_main_bedroom, 8 in l2_cliffclimb). Up to 0.71 the Original preset drew no light shadow
  maps, so rig lights with ch7 lit what tru.exe shadows: 030_med_yacht's photo (frame 1107, rig light 2, intensity 2.15: Wine mean luminance
  25, ours 91, now 22, SSIM 0.458 -> 0.904) and the cabin wall behind Lara (703, 0.523 -> 0.744). Ours: `original::pssm(…, lightMaps)` /
  `original::LightMap` (tiles in the PSSM atlas, light table rows 9–12 = WorldToShadowMap), the backends' PSSM pass draws the tiles with
  linear depth; `FrameOptions::lightShadowMaps` is set for cutscenes only, so play stays unchanged [open: enable for play's level spots].
  Shortcuts: tiles at most 1024 in the 8 blocks the splits leave; "frame shadow lights" = lit shadow spots whose sphere meets the view, in
  scene order (rig lights first). 220_mex_exit frame 106: rig light 1 (orange back light) gets its map, yet Lara's hair stays brighter than
  Wine's (region mean 48 vs 36.5) [U]. Tests `OriginalShading.ShadowSpotMapsUseTheExeProjection`, `game_cine_spot_shadows`.
- **Effect screen filters and the five-entry queue** [O static + Wine prim list]: 0x5D9F90 GAMELOOP_FillMainScene runs under a stream as in
  play: 0x5C7CA0 → 0x5C78A0 queues the unit's own filter first, 0x548CF0 FX_DrawEffects → 0x5469A0 FX_DrawScreenFilter then queues every
  running effect filter with a non-zero weight, 0x52C480 ScreenFilter_QueueResource keeps only the first five of the frame (count 0xAE4D74,
  entries 0xADB694 {resource, weight}), 0x52C4C0 flushes them to the device; 0x4547D0's DOF filter goes to the device after the flush, outside
  the queue. Cutscenes now run the effects' filters through `fx::System::screenFilter` with the cinematic camera and the player instance at
  Lara's streamed root (Wine 160 frame 852: player (2919.6, −4776.2, −1981.0) = ours (1336, −6687, −41) + the level origin), their fog
  blocks into the frame's fog; play gets the cap too. Queue order of the effects' filters: start order [I: 0x52B130 FX_InsertEffect links a
  new prim behind the update list's head, 0x547220 rebuilds the draw list reversed]. Wine 160_man_shot frame 852 (`wmem filters`): 499
  filter prims (495 fire point sets, 2 fx_fire carriers, one of Lara's, one fx_cinematics tint), of which only Lara's (resource 888,
  weight 1) and one point set (4·10⁻⁵) weigh anything at that camera; ours runs the same 495 + 2. 30 reference frames (Vulkan, Original):
  unchanged except 220_mex_exit 106, where a rainfx_mex lightning flash (object event 0x30, 0x53A650 Weather_LightningFarLight; random timing)
  now reaches the cutscene. The warm wash of 160's burning hall comes from fx_cinematics filter 57 and Lara's endless resource-888 filters,
  started by the stream's own effect records (next bullet).
  Tests `Fx.ScreenFilterQueueKeepsFiveWeights`, `FxReal.PrologueFireScreenFilter`.
- **Filter material quads** [O static + Wine 080]: fx_cinematics 57 and Lara's filter 8 are not tints: their record names material
  4211 / 863 (+0x1C), which 0x546340 draws as a full-screen quad over a copy of the frame (EFFECTS.md "Material quads"): the warm
  grade of 160's burning hall (2 c101.w (0.5 − |c − 0.5|) toward 2 × colour 80576b79, then 10 % of the way to it). 080's camcorder
  viewfinder is filters 22 (4204, icons) and 19 (847, scan lines). The 160 fire filters (fx_fire 6603-6605 records) have no material:
  they are resource filters only (above). Started by the cinstream effect records (160: fx_cinematics 57 at frames 1209 and 1394,
  Lara filter 33 at the start; CineOverlay23's record runner). Checked in play with the filters forced on (l2_cliffclimb, VK and GL
  agree within 0.5 of a level: icons placed as in Wine's 080 frame 100, scan lines and colour fringes visible); gameplay without
  them byte-identical. The `screen_overlays` field of `--cine-dump` lists a frame's quads (kind, texture, alpha). Tests
  `Fx.ScreenFilterMaterialDrawsAQuadNotATint`, `FxReal.CinematicFilterMaterials`.
- **Neighbour exteriors are not drawn** [O static + Wine]: only the current level's exterior terrain draws (0x5C5B80 at 0x5C5D46 against
  GameTracker +0x34 0xE7F0BC; RENDERING.md "Portal clipping"). 030_med_yacht frame 251: l1_cineseatop's exterior (section 7996 vb 1)
  drew a blue rectangle over the horizon; Wine's cell draw submits l1_seatop's exterior entry and not l1_cineseatop's. Fixed through the
  unit clips (`app::unitClips` takes the scene meshes; current unit = `World::currentUnit`). SSIM 030 f251 0.828 → 0.832 (mean 167.7 →
  168.4, Wine 160.8); the other 29 reference frames unchanged.
- **Spot cones wider than half a turn reach nothing** [O Wine + static]: 220_mex_exit rig light 2 (greenish fill, outer 190°,
  mask 0x30) is on no entity's light list at frames 106 and 355 (Lara's parts list the other 5 rig lights). 0x558FF1 stores tan(outer / 2)
  (the render light's field reads 0.268 / 1.428 / 2.145 for 30 / 110 / 130°), 0x572DB0 builds the cone volume with it; a negative tangent
  never passes the volume test [I mechanism inside 0x4FBF40]. `original::pickLights` skips such spots (cutscenes and play). Lara's hair at
  frame 355 (box 600..760 × 100..260): ours 69.5 → 54.8, Wine 49.5. 30 reference frames (Vulkan, Original), SSIM: 220_mex_exit
  0.702 → 0.748 (frame 404 0.719 → 0.798), 060_med_natla 0.595 → 0.615 [I: a wide rig light there too, not Wine-checked], others
  unchanged; all 0.7312 → 0.7431. Gameplay frames unchanged. Test `OriginalShading.SpotWiderThanHalfATurnReachesNothing`.
- **Lightning during streams** [O Wine 220]: tru.exe keeps rainfx_mex's lightning running under a stream. The timer 0xAE5144 counts down
  one per 30 Hz frame through the stream (0x16A at frame 1 → 2 at frame 361), fires at about frame 363 (new timer 0x2A2 from 0x597780
  Rng_LaggedFibonacciNext, interval 0xAE5148..0xAE514C = 600..900), and the flash filter shows (2 filter prims, frame mean 38 → 55 at 376).
  Nothing reseeds or pauses it at the stream start, so when a flash lands depends on how long the level ran before the cutscene. Ours
  runs the same timer (`Weather::lightning`, reset on level load as 0x539A60); ours flashed at frame 93 because `--cine` starts the stream
  sooner after the load than the Wine capture. Left as is. [U] ours draws the interval with `Weather::rand`, not the lagged-Fibonacci
  generator 0x597780 (state 0x8A9C78).
- **Camcorder scan lines line up with tru.exe** [O Wine 080 frame 100]: material 847's pixel program draws 1 − line at the D3D9 texcoord
  (EFFECTS.md "Material quads"); ours drew line, half a pixel off, so the dark rows sat between Wine's (row profile r −0.55 → 0.98). 080
  frame 100 SSIM 0.614 → 0.798 (Vulkan and OpenGL); this frame was the whole 080 drop after the stream effect events came in (0.718 → 0.697).
- **Wine references and stream effect records** [O Wine 160]: the stream's effect records run on the multiplex stream's own clock
  (0x5901A0 passes its +0x384 time to 0x5BBFD0), which follows the audio, not the camera frame. The reference harness's step mode advances
  the camera one stream frame per drawn frame, so under Wine the records run ahead of the camera: in 160_man_shot the runner's time was
  2206 at camera frame 1200 (hook on 0x5BBFD0), so fx_cinematics filter 57 (records at 1209 and 1394, faded at 1322 and 1587) had come and
  gone before the reference frame 1434 was taken. Natural playback (step mode off, one held frame) at 1434 has filter 57 on 4150 (colour
  80576b79, weight 1) and a warm frame (mean 58.6, the step-mode reference 23.8); ours 55.5, SSIM 0.878 against it. So the 160 frame 1434
  drop after the effect events came in (SSIM 0.893 → 0.602 against the step-mode reference) is the reference, not the game. Reference
  frames after a mid-stream effect record need a step-off capture (`STEP=0`, one frame per session).
- **Effect sprites in cutscenes** [O static + D3D9 trace; EFFECTS.md "Rendering"]: plain sprites draw sat(2 · texture · colour) for alpha
  too, particles draw group by group (emitter start order) and back to front inside a group, and the explosion atlas material 4188
  (ShaderLib 286, no colour input) draws its texture as is. 055_med_merc frame 630 (natural-playback Wine reference, box x 250–900,
  y 0–380): fire-coloured pixels 0 % → 39 % (Wine 74 %); the doubled alpha alone moves that frame by at most 3 levels, the draw order by at
  most 7. Ours is now brighter than Wine there (box 181 vs 126) [U: MaterialOpacity c98, the atlas frame at that instant]. Earlier
  side-by-sides of this frame against `ou-game.r6s` mixed in CineEnvironment23's material colour halving (merged at 3734baba), which is
  what greyed its fire: compare against a build of the merge base.
- **Probe scale and the region offset** [O static + Wine 110]: 0x52ABF0 Irradiance_ApplyRegionTintScaleOffset scales the probe by the region
  tint, its scale and 0xAD7CB0 (the rig's var colour in a cutscene), then adds the region's L00 offset unscaled. Wine 110_tha_yachtexit
  frame 920, Lara (vars 0.26): L00 (0.0242, 0.0619, 0.0708), her L1 terms ours × 0.26 exactly, so the offset (−0.052 there) stays out of the
  var scale. `original::IrradianceSlots::fill` keeps it (state float 28, from `formats::sampleIrradiance`); before, L00 came out 0.064 for 0.024.
  `OriginalShading.ProbeScaleLeavesTheRegionOffset`. Whole frame 562: mean 83.1 → 81.9 (Wine 59.2).
- **The sun and the actors** [O Wine 110 + static]: the sun record carries a light mask like the unit lights (0x5C6530
  Light_ApplyRecordOverrides; l2_cliffclimb: bit 8 set, 0x10 clear). Wine 110 frame 920 (hook after SetLights in 0x55FB60 RenderEntity_SetupLights,
  both entity lists +0x120 / +0x118): the sun (colour 0.96, 0.98, 0.69, intensity 1.5) is in the light list of the receiver-8 objects only; the
  actors (receivers 0x10, 0x20, 4) never get it and draw with SunLightEnabled (b6) off. A cutscene tests the actors' bits only, as for the unit
  lights: `Environment::sunMask = sunRecordMask | ~actor bits`; `original::lightSet` marks slot 6 `sm3::kSunMissed` for a receiver outside
  it and the translated pixel shaders test that next to the frame's b6. Play keeps every bit (no change). 110 frame 562 laptop body 65 → 23
  (Wine 22), frame 920 seat 221 → 161 (Wine 161), Lara's skin 185 → 94 (Wine 86). `OriginalShading.CutsceneSunMissesActorsOutsideItsMask`.
- **Cutscene light switches** [O static + Wine 110]: 0x5CF190 GAMELOOP_FlushLightAndStreamUpdate passes "a cinematic plays" (0xE7F1C0
  handler, CinematicHandler_IsPlaying) to 0x5CC190 SceneLight_UpdateDistanceSwitch, which then reads record +0x8B instead of +0x8A for
  "on". The cutscene switches each unit light to `Light::litInCinematic`. l2_cliffclimb's lab light over Zip (ours −14247, 2364, 2538,
  colour 1) is off in play and on in 110: Wine frame 920 lists it on the receiver-4 entity (Zip). The laptop's view of the lab, frame 562
  screen mean 29 → 62 (Wine 58). `OriginalShading.CutsceneLightsSwitchByTheirCinematicFlag`, GPU `game_cine_yacht_lighting` (both renderers).

## 7. Tests (`tests/test_cine.cpp`)

Synthetic: header fields, run-length decode of every value, out-of-sequence frames, every truncation (throws, or a
frame-boundary end), interpolation, camera basis and FOV, bone FK with a fix matrix and a rigid extra bone, cut
holding, origin, end of stream. Gated on `OU_GAME_DIR`: all 53 streams decode to a clean end (3253 subtitle entries on
845 frames), 060_med_natla subtitles + camera continuity + a voice-line stream, the chapter-end bindings, Lara's bones
against lara.drm, the inventory TSVs in `cinematics/` against a fresh generation and their totals
(`CineReal.InventoryMatchesTheDocs`), and our camera, FOV, bones and intro binding against tru.exe's own numbers
captured under Wine (`CineReal.WineCapture*`, §8 "Runtime comparison").

## 8. Validation

| Data | Loader rejects (`cdc::FormatError`) | Enforced by |
|---|---|---|
| `.mul` demux (`cine::demux`) | header < 2 048 bytes; a packet past the data | `Cine.DemuxesAndParsesSyntheticStream` |
| CINE header (`cine::parseHeader` / `scan`) | magic ≠ `ENIC`; header size disagreeing with the bytes read; > 2²⁰ channels; truncation | `Cine.DemuxesAndParsesSyntheticStream` (bad magic, frame out of sequence) |
| Frames (`cine::Decoder`) | a frame number out of sequence; a frame whose size disagrees with its content; no frames. A truncation exactly at a frame boundary ends the stream (voice-line streams end that way) | `Cine.TruncationThrowsOrEndsAtAFrame` (every prefix), real `CineReal.AllStreamsDecodeToTheEnd`, `CineReal.EveryStreamPlaysWithItsActors` |
| Unit cinematic table | an entry without relocation; a name out of range | `CineReal.ChapterEndCinematics` |

### Runtime comparison with tru.exe (Wine)

[O runtime] `tools/wine-ref/sessions/cine_capture.sh` plays the original under Wine (New Game → `001_pro_corridor`, then
`wmem goto l1_seatop` → `030_med_yacht`) with three detours from `tools/wine-ref/py/cine_capture.py` writing one record
per call into a ring in a code cave: 0x455AFD (in 0x455910 UpdateCamera, after 0x49CE80: frame fields, origin and the
stack matrices), 0x4550ED (in 0x454BD0 PoseInstance, after the bone loop: track record, instance, its first 6 bone
matrices) and 0x455D49 (after 0x5EA1D0: vertical FOV argument, handler +0x7C, device aspect). `testdata` keeps every
6th (001) / 100th (030) game frame plus every held frame as `tests/data/cine/wine_<stream>.json` (floats at 9 digits,
exact); `CineReal.WineCapture*` feed our `cine::Player` the same frame position and origin and compare. Captured:
001_pro_corridor 455 game frames (84 kept), 030_med_yacht 5 031 (89 kept, to frame position 2 497.7 of 2 514 frames),
60 Hz fixed step, aspect 1.7778. Worst differences after the fixes below:

| Compared (per kept game frame) | Exe source | Ours | Tolerance | 001_pro_corridor | 030_med_yacht |
|---|---|---|---|---|---|
| Track intro id == bound instance's unique id (+0x58); Lara (−1) == player instance `*0xE7F094`; tracks == header instances | track record +0, +0x34 | `Header::instances` | exact | 7 / 7 bound | 11 / 11 bound |
| Active camera channel | handler +0x6C | `header().cameras` (camera()'s pick) | exact | 2879 | 5313 |
| Camera transform M | 0x454A90 → stack | `Player::transform(c)` | 2e-4 per rotation element, 0.05 units | 3.6e-7, 0 | 4.8e-7, 0 |
| World = origin · M · Rx(−90°), and camera position / forward (+Y) / up (+Z) | 0x49B650 → stack | `origin * transform * Rx(−90°)`, `camera()` | same | same | same |
| Horizontal FOV, vertical FOV for the device aspect | handler +0x7C, 0x5EA1D0 argument | `camera().horizontalFov`, `verticalFov(aspect)` | 1e-5 rad | 6e-8 | 6e-8 |
| Bones 0–2 of every actor (world · fix, world's translation) | `*(instance + 0x90)` | `Player::bones()` | 2e-4, 0.05 units | 1 764 matrices: 7.2e-7, 0.002 | 2 581: 6e-7, 0.031 (z ≈ 1.9e5: 2 float steps) |

Three exe behaviours the comparison found and `cine::Player` now copies (before: camera rotation off by up to 5.2e-4 per
element on 4 of 73 frames of 001; every actor wrong at 001's frame position 0.64; 030 actor bones off by up to 7.2e-4 /
0.35 units on held frames):

- [O static + runtime] **Slerp snap.** 0x453F80 CinePlayer_SlerpRotation → 0x49D860 (cdc quaternion slerp): the dot product
  is summed in float as SSE does (x + (y + (z + w))); exactly 1.0f returns the second quaternion unchanged, ≥ 0.99999
  (double constant 0x845490) a normalised linear blend, below a true slerp (0x49D130 normalises). A rotation that moves
  less than ~0.03° a frame therefore jumps to the next frame's value instead of interpolating. Reproducing which frames
  snap needs the exe's float arithmetic in 0x49C6F0 Quaternion_FromEuler: its x87 runs at 24-bit precision (Direct3D 9's
  default FPU control word [I: the per-step float model fits all 73 frames to 4e-7, an extended-precision model misses 4]).
- [O static + runtime] **Hold timing.** 0x457100 DecodeFrames sets the hold byte +0xDC (0x453CE0: round-toward-zero of
  channel `+0x6C + 10`, bit 0) only when it decodes frames, with +0x6C still the camera UpdateCamera picked on the
  previous update; the constructor 0x4542F0 zeroes +0x6C, so the first decode tests channel 10 whatever it is. In
  001_pro_corridor (channel 10 = an instance channel of intro 4488) and 030_med_yacht it is 1: the exe holds frame 0 for
  camera and actors until frame 2 is decoded. The camera's own cut flags hold the frame before each cut as before.
- [O static + runtime] **Held frames skip the slerp.** 0x454A90 CinePlayer_BuildTransform: with +0xDC set it builds the
  matrix straight from the previous frame's values (rotation by 0x49DD70 from the Euler angles, scale 0x49BAC0,
  translation copied); only without it does it call 0x454970 (lerp / 0x453F80 slerp), so a held frame never snaps.

Instance +0x20 is set from bone 0's translation only after the pose hook (0x455104), so it is not compared. Not compared
yet: lights, bones beyond 2, the origin's derivation from the marker intro (the capture feeds it in), events, any stream
reached by a level's own trigger rather than New Game / `goto`.

### Characters: every bone against tru.exe (Wine)

[O runtime] `tools/wine-ref/sessions/cine_bones_capture.sh [STREAM]` (New Game → `001_pro_corridor`, then `wmem goto` the
stream's unit; streams other than `030_med_yacht` start with `cine_bones_capture.py play`, 0x4ADB50 Cinematic_Play called from
the game thread) with two detours from `tools/wine-ref/py/cine_bones_capture.py` for every actor with ≥ 50 stream bones:
0x454C73 (in 0x454BD0 PoseInstance before any bone is posed: the matrices as the rest of the previous frame left them) and
0x4550ED (after both bone loops). `CineReal.WineCaptureAllBonesMatchOurs` compares every matrix of the second against
`Player::bones()` (`tests/data/cine/wine_bones_<stream>.json`):

| Stream | Actors (stream bones / matrices the exe fills) | Matrices | Worst rotation / position |
|---|---|---|---|
| 001_pro_corridor | Lara 113 / 153 | 1 530 | 7.7e-7 / 0.003 |
| 030_med_yacht | Lara 113 / 153, co_alister 93 / 126, zip 118 / 118 | 9 925 | 1e-6 / 0.078 (z ≈ 1.9e5: 5 float steps on deep chains) |
| 242_val_traps | Lara 98 / 153 | 1 530 | 6e-7 / 0.018 |
| 270_shp_escape | Lara 113 / 153, amanda 106 / 156, co_doppelganger 116 / 154, co_natla 195 / 198, co_natla_cell_b_shatter 155 / 155 | 6 528 | 7.7e-7 / 0.006 |

- [O static + runtime] Past the stream's bones the exe fills the model's bone-table count (0x432430: `+0x68 ? *(+0x68) : +4`;
  bones `+0x68 → +4`, else `+0xC`): each bone copies its parent's matrix with the translation moved to parent · pivot (0x49BA20),
  exactly what `Player::bones()` does. For the player track (−1) 0x454BD0 skips the bone-count check altogether (no clamp, no
  "CONTENT MISMATCH"): it poses every stream bone index-for-index.
- [O runtime] Lara's skeleton is her outfit's: the hair pivots 116–122 differ per outfit (`lara_casual` 116 = (0, 6.84, 0.99),
  `lara` (0, 7.40, 0.99)); the 242 and 270 captures (reached by `wmem goto` from the prologue) show `lara_casual`, the capture
  JSON names it (`laraOutfit`).
- [O runtime] **The exe simulates the chain cloth of every character whose object has cloth data, not only Lara's.** In the
  0x454C73 records of 270_shp_escape the bones past the stream count sit off parent · pivot: amanda 49 of 50 (106–155, her
  hair: chain root 103 hangs from the head 17; frames 72–3210: per-bone maximum median 41.1 units, largest 135.3, mean 11.3 in
  the median frame), co_doppelganger 32 of 38 (ponytail), co_natla 2 of 3, Lara 32 of 40 (hair); in 030_med_yacht co_alister's
  93–125 stay exactly at parent · pivot (every sampled frame). [O static] 0x5BA810 INSTANCE_InitFromObject constructs a chain
  cloth (0x45D0D0 ChainCloth_Construct, attribute 0xE) only when the object base's +0x94 cloth data is set; 0x45C820
  ChainCloth_UpdateAllInstances then runs it every frame for every instance with attribute 0xE, cutscene or not. Object base
  +0x94: set in lara, lara_wetsuit_warm, amanda, co_amanda, co_doppelganger, co_natla, alister, winston, co_yeti_thrallc,
  co_amelia_temp; null in co_alister, zip, co_divercaptain — matching the runtime split. Affected streams (ours drew these
  characters' hair, dresses and rags rigid until the fix): 010 060 070 120 150 160 170 245 270 280 300 310 320 330 340 342 343.
- [O static] The +0x94 cloth data (0x45CAE0 ChainCloth_SetMode, 0x459730 ChainClothGroup_BuildCollisionShapes, 0x458DB0
  ChainCloth_UpdateCollisionShapes): u32 default mode (0 in every object), f32 +4 / +8 the scheduler's near / far distance
  (5000 / 20000, 0x45C850), modes (+0xC, count
  +0x10: {u32 count, u32* parameter-set indices}), parameter sets (+0x14, count +0x18, 0x34 bytes: f32 gravity m/s², damping,
  u32 [2] velocity iterations, [3] position iterations, [4] [U] (never read), [5] substeps per update (group +0x30 / +0x34 / +0x38 / +0x3C),
  f32 [6] wind scale (0x45D680 ChainCloth_Update multiplies Wind_GetAtPoint by it), f32 [7] drive (> 0: the
  group is pulled to its animated target), u32 [8] bone write mode (0x45AB00), u32 group count, u8* chain groups, u32 shape-list
  count, u32* shape lists), shape lists (+0x1C, count +0x20: {u32 count, 0x14-byte shapes: u8 kind 0 sphere / 1 capsule,
  u8 +4 collide against particles (0, 0x45ED20) or links (1, 0x45F600), two ends u8 kind + u16 index at +8 / +0xC (1 bone
  origin, 2 HInfo marker found by its +6 id through 0x46D7D0 Model_FindHInfoMarkerById), f32 +0x10 radius, copied as is: no
  clamp}). Groups outside the mode's sets are not simulated. Lara's mode 0 is the set
  pair game::laraHair approximates in play; amanda: mode 0 = set 0 {9.8, damping 0.2, iterations 4 / 3, substeps 3, wind 0.3, drive 0.15,
  groups 0 2 1}, shapes: sphere on head marker 1, capsule head 17 → neck 16, capsule head marker 4 → 17.
- **Fix** (`cine::actorCloth`, `cine::ChainCloth`, `cine::ActorCloth`): every actor except the player gets its object's cloth in
  the default mode, run by a port of the exe's own solver (next section), Lara her outfit's (play keeps game::laraHair). [O runtime] Wine, 270,
  every 0x45D680 call after Wind_GetAtPoint (26 398 updates of Lara, amanda, Natla, the doppelganger): wind is exactly 0, step
  0.5 frame; no unit of the cloth streams has wind records, so there is no wind to apply.
- [O runtime] **Cloth resets at cuts.** 0x457100 CinematicHandlerImpl::DecodeFrames arms every track's +0x3C = decoded frame
  + 1 when 0x453CE0 CinePlayer_IsCutAhead is true (the test that holds the camera, +0xDC); 0x456580 sets −1. 0x454BD0 after
  posing resets the cloth while `0 < +0x3C ≤ decoded frame` or the decoded frame is 1, then sets −1: 0x45BAA0 puts the
  particles on the animated bones, 0x45CA90 ChainCloth_SimulateImmediate runs one 0x45D680 update of 15 frames (substep
  factor 15) on that pose, so a shot starts with the cloth already hanging. Wine, 270: armed at 2 655 782 1284 1514 1552 1601
  1733 1891 1959 2033 2132 2177 2195 2243 2291 2332 2353 2395 2476 2518 2568 2758 2831 2876 2926 3053, each while the decoded
  frame is one less; amanda right after the reset at 655 hangs 11.0 units off the rigid bones (held pose: 11.31). There is no
  reset on a root jump: Natla's root moves 1 000–1 400 units within frames 2212–2214 without a cut and her cloth whips
  (bone 196: 18.8 → 225.5 → 4.2 units off). Ours (`cine::Player::clothResetFrame`, `cine::ActorCloth::pose`) arms and resets
  the same way (the settle: next section); the earlier root-jump rule is gone. Test `CineReal.ActorClothResetsAtTheExesCutFrames`.
- [O data + runtime] 242_val_traps animates Lara with 98 bones exported against another rig (stream 71 = skeleton 72,
  72–90 = 77–95, 91 = 97, 92–96 = 102–106, 97 ≈ 113), so her left arm is torn in that stream. The exe poses those 98 bones
  index-for-index exactly as ours (table above), so the original shows the same torn arm: the stream's data, not a port bug.
- Open [U]: the first PoseInstance of a stream started by `play` (270: frame position 71.9, the clock ran during the load) is
  up to 14.5 units off ours; every later frame matches. The capture keeps that frame (decoded, `"compare": false`).

### Characters: tru.exe's chain cloth solver

`cine::ChainCloth` (src/cine/ChainCloth.cpp) ports it for the stream's actors, Lara included (her outfit's cloth: ponytail 116–122, 7
particles, bone mode 2, damping 0.1, 9 shapes; front strands 123– and 138–, 15 particles each in strands of 5, bone mode 1, damping 0.25,
4 shapes; 4 / 2 passes, 3 substeps, no drive). Play keeps game::laraHair. [O static] unless noted.

- **Order in a 60 Hz game frame** (GAMELOOP_Process 0x5DFBE0): 0x45C850 the distance scheduler, the stream poses every bone
  rigidly (0x454BD0, resets at cuts), 0x45D680 ChainCloth_Update (targets, collision shapes 0x458DB0, then 0x4601C0 runs
  0x45FAB0 Cloth_SolveSubstep [5] × multiplier times with s = h / [5], h = 0.5), then 0x45C820 → 0x45AB00
  ChainCloth_ApplyToBones writes the chain bones. The long-step doubling of the substeps never fires at 60 Hz.
- **Scheduler 0x45C850: no effect on stream actors.** It ranks the cloth instances by the distance of their position (+0x20,
  which 0x455104 PoseInstance sets to bone 0 every frame; the player's is Lara's bone 0, as `CineView::playerLook`): nearer
  than object +0x94 +4 (5000) always, beyond +8 (20000) never, between by a per-instance budget, and clears +0x3C on the rest.
  0x45D680 takes the frozen path (0x459230) only when +0x3C is clear and instance +0x14 lacks bit 0x200000, which 0x4561C0
  Cinematic_IntroduceActors sets on every actor. [O runtime] Wine, 270: Natla stays 2 146–10 167 units from Lara (median 2 906),
  so her +0x3C is clear on about 1 240 of 6 400 updates, and every one of them still simulated (the hook sits past the gate;
  flags 0x00314200). Ours simulates every actor every game frame.
- **Particles and links** (0x45D0D0 → 0x459660): per group strands of length L (u16 +0x10); invMass 1/(1 − depth / (2L)), 0
  when pinned (depth 0, placed each update on the weighted influences 0x458AF0); links carry mass 1 / (invMass a + invMass b) and
  a warm-started impulse that only 0x459660 clears: a reset keeps it (0x45BAA0 writes only particle position and velocity).
  Drive target: the particle's bone parent · pivot on this frame's pose (written inline in 0x45D680).
- **Substep 0x45FAB0**: velocity ×= (1 − damping)^s, gravity ((−g · 100 · 3.1605) / 30) / 30 per frame², drive pull
  (target − position) · drive · k with k = (1 − 0.9^s) / s; [2] velocity passes of clamped link impulses (active within 0.2 of
  the rest length, bias −(length − rest) · k) and collision impulses (0x45ED20 per particle: spheres / capsules with margin
  (r + 2)²; 0x45F600 per link: closest points of segments, the full change on both ends); position += velocity · s; [3]
  position passes that only shorten stretched links, invMass-weighted, then push particles out of shapes (0x45E7F0).
  Planes (shape kinds 2 / 3) are not ported: no cutscene actor uses them.
- **Bone writer 0x45AB00**, set [8]: mode 0 places the bone at its particle, keeping its rotation; mode 1 (Natla) turns the bone
  by the rotation fitted from the bind directions of its links to the current ones (Σ bind ⊗ now, 0x49D720), mode 2 (amanda,
  the doppelganger) swings each bone from its predecessor's direction to its own (0x49DA10) on top of the predecessor's
  rotation; a tip copies its predecessor. A reset (0x454BD0 at a cut, or the first frame) copies the matrices over the last
  frame's, puts the particles on parent · pivot, runs 0x45CA90 (15 frames of [5] substeps at h 1) and then the frame's own update.
- [O runtime] **Against the exe** (test `CineReal.ActorClothMatchesTheExePerBone`, tests/data/cine/wine_cloth_270_shp_escape.json
  from `cine_bones_capture.py clothdata`: 6 400 game frames of 270, replayed at the exe's own frame positions; a prePose record
  holds the matrices of two frames before). Median distance of each chain bone from the rigid pose, ours vs exe, worst bone:
  amanda 0.01 units (old Verlet chain: 24.8), Natla 0.04 (0.24; bone 196 20.9 vs 20.9), the doppelganger 0.02 (3.6). Link
  length over rigid length, worst median: 0.003 (old 4.16), 0.0001, 0.002. Every bone right after each of the 27 resets: worst
  0.91 / 0.23 / 1.73 units (the first frame's matrices before the intro differ [U]; old 44.3 / 2.5 / 8.1). Lara (lara_casual, 40
  chain bones, also wine_cloth_001_pro_corridor.json: 440 game frames, no reset records): worst bone median 0.03 in 270, 0.30 in 001
  (her play hair, `anim::HairSim` with `game::laraHair()`: 7.0 and 13.0); after the resets 1.47 (play hair 31.2).

### Characters: Lara in a stream without her track

CineCharacters23, 2026-12-10.
- [O Wine] A stream whose instance list has no player instance (intro -1; of the 53 retail streams only 049_med_kraken_death and 330_hel_thralls, actors.tsv) does not take Lara over: the
  game loop keeps posing the player instance in its play animation where play left her, and she is drawn with the stream's actors.
  Wine 330_hel_thralls after `wmem goto l7_yggdrasil_end` (player at -26744.7 2546.4 11479.5): she stands in front of the thrall at
  frames 159 / 1115 and in the doorway at 796, each at that spot projected through the exe's camera of the frame (796: predicted
  screen 0.433 / 0.34, seen 0.43 / 0.34).
- Ours (playCinematic): with no intro -1 actor, Lara's meshes take the world's pose each update (World::pose / interpolated at the
  fraction of the next 60 Hz tick tickWorld runs, as play's LaraMeshes::pose), with her per-bone wetness, and her weapons ride
  those bones at their play mounts (the slots the cinematic hides stay hidden). Before, her meshes were never posed without a
  track, so she was missing. Ours spawned at Wine's spot (`--spawn -28256.6,-74.5,7373.8,0`: Wine's world minus the stream
  origin of l7_yggdrasil_end) matches Wine's frames 159 / 796 / 1115 (SSIM 0.786 / 0.911 / 0.821 -> 0.860 / 0.917 / 0.823).
  Test `game_cine_lara_without_track` (frame 159: Lara's box differs by 15.1 with her there vs the unit's own spawn; 0.38 before).
- [O] Where `--cine` starts her (CineCharacters23, 2026-12-11; 330 f796 "no Lara in the doorway"): Wine's spot is l7_yggdrasil_end's start
  checkpoint 8176 (-28256.7 -74.6 7357.2), not the 'player' intro 8175 784 units west that ours spawned on. tru.exe's fresh load without a
  checkpoint id (0x5D40C0 LEVEL_SpawnPlayerAtCheckpoint, game state +0x90 = 0) walks the intros for `checkpoint` / `invis_checkpoint` and
  takes the one at index renderSettings +0x2B4 -> +8 (`formats::Unit::startIntroIndex`; 22 in l7_yggdrasil_end = 8176), else the last
  one listed; the 'player' intro only names the player record. `--cine` of a stream without a player instance now spawns there (log
  "spawn start checkpoint 8176", at -28256.7 -74.6 7373.8 after the drop, Wine's z). 330 f796: Lara in the doorway left of the thralls'
  middle, as in Wine (`r15/330door.png`: Wine | before | now). [U] Streams with a Lara track and plain unit loads keep the 'player' intro
  spawn (findSpawn); tru.exe's rule would move every fresh-load start (l4_ballcourt 6120, l2_junglehub 3219, l4_traprooms 5704).

### Level instances' birth animation (310's T-pose figure)

CineCharacters23, 2026-12-10.
- [O static] 0x5BA810 INSTANCE_InitFromObject starts every new instance on an animation unless ObjectBase +4 & 0x400 is set or the
  object has an anim graph (+0x74 byte 0 and +0x64 set, 0x5BAA53: the graph component instead): ObjectBase s16 +0xB8 (-1: 0,
  0x5BAD15) through 0x5B1EA0 G2EmulationInstanceSetAnimation(instance, section 0, index, frame 0). 0x5BCC30 INSTANCE_IntroduceInstance
  then plays the intro's s16 +0x60 instead when it is not -1 (no retail intro sets it; `formats::Intro::animation`).
  `formats::birthAnimation`.
- [O Wine] l7_yggdrasil's co_amelia_temp 8790 (oflags 0x90001014, not dormant) stands at the 310_hel_saved stream origin. Wine after
  `goto l7_yggdrasil`: its bone 0 at the intro (36.28 4610.10 -683.21), bone 1 at (42.85 2161.55 -354.81) = the intro + clip "pose"
  (+0xB8 = 2) frame 0 root track (6.57, -2449, 328.4): she stands 2449 units off her intro, out of every 310 shot and of play's view
  at the spawn. Frame 0 exactly (the clip's keys give z 328.4 / 325.7; Wine 328.40), so the 2-key clip does not advance [I: held].
- Ours drew every level instance in its bind pose: Amelia T-posed at the stream origin, behind 310's fighters, and at Lara's spawn in
  play. Now formats::loadLevelScene stores each placed skinned instance's birth pose (`MeshData::birthPalette`, frame 0 of that
  animation; empty when frame 0 is the bind pose) and ou-game's level objects draw it while no script object poses the instance (a
  script pose under a rigid motion takes the birth pose under that motion). 310 vs Wine (84869ada -> this): SSIM 171 0.826 -> 0.848,
  564 0.857 -> 0.892, 1198 0.813 -> 0.855. Test `CineReal.LevelInstanceStandsInItsBirthAnimation`.
- Survey (the 82 units of the chapter routes): 703 placed instances in 59 units get a birth pose, 520 of them dormant (enemies and
  cinematic objects, drawn by their own posers once born); the 183 others include fish_medsea, ca_ei_flame_trap, sharks, the ambient birds (posed by their uber sections),
  natla_end, ar_ani_* / ca_ani_* props and switches (their rest clip still wins).

### Play: far enemies T-posed at the world origin (l7_yggdrasil start)

CineCharacters23, 2026-12-11. Found while checking the 310 birth-pose fix at the l7_yggdrasil spawn; a play draw fault, not a stream one.
- [O Wine] `goto l7_yggdrasil`: Lara alone in the hall, tru.exe camera (36.3 5871.2 -193.8) looking at her (35.3 4607.0 -199.1),
  1264 units back; no figure near her (`loaded.png`).
- [O ours, e1b5abbf] a giant yeti thrall and a viking thrall in T-pose, arms out, stood around Lara's spawn (the unit origin). Hiding
  meshes by source pinned them to `yeti_thrall.drm` / `viking_thrall.drm` appended by EnemyMeshes (not intro meshes: hiding every
  intro uid, Amelia 8790 included, changed no pixel). The enemies are the thralls of l7_yggdrasil_hall01 / l7_helheim03, ~14000
  units away. EnemyMeshes' view-cone skip ("keep their last uploaded pose") also skipped entries never posed since the scene was
  composed, and composed enemy meshes sit in their bind pose at the world origin.
- Now an entry is skinned at least once after every scene composition (`EnemyMeshes::posedSinceCompose`); the cone skip applies only
  after that. Spawn frame vs Wine: no figure, hall and waterfall behind Lara. Test `game_far_enemies_posed` (hall back wall mean
  blue 155 now, 59 with the figures; 320 x 180 gate >= 100).
- [O] Lara looks smaller at this spawn than in tru.exe, but the camera is in the same place: ours distance 1264.22, camera = her
  root + (0.0, 1260.0, 469.5) after 1 s (Wine: 1264.2, + (0.0, 1261.1, 468.0)). The difference is the field of view: tru.exe 45°
  vertical, ours the configured `--fov`, default 60° (docs/GAMEPLAY.md camera table, REFERENCE_COMPARISON R16). With `--fov 45`
  the spawn frame matches Wine's framing (SSIM vs Wine 0.480 at 60° -> 0.593 at 45°, 1280 x 720 Original Vulkan). Self-test
  `camera_spawn_distance` pins the camera's place (not the view angle).

### Characters: Lara's grapple (080_tha_yacht)

CineCharacters23, 2026-12-11. Reported as "camcorder missing from Lara's hand" at 080 f800.
- [O Wine] the silver object at Lara's right hip at f800 is her grapple (carried slot 3, tru.exe 0x6E7B90), drawn in play and in
  every stream that does not hide it. The co_recorder actor is there in both games, at her left hip, mostly hidden by her arm.
- [O ours] no `g_grapple` model was ever drawn (play or stream). `g_grapple.drm` is one rigid mesh on bone 0; its object data
  +0xB4 markers are {in hand 30, stowed 9} (pelvis, segment 3).
- Now the grapple is the last entry of Lara's carried models (`World::grappleMount`): the stowed marker, the in-hand marker while a
  grapple line is out [I: switch time]. Streams pose it like the weapons (`poseLaraWeapons`; the "Lara carries" log keeps weapons
  only). Test `game_cine_lara_grapple` (080 f800, hip box 320 x 180: Wine mean 107.8 / bright 0.288, ours now 104.0 / 0.268,
  before 42.0 / 0.004).
- When it is in her hand, settled under Wine (CineCharacters23, 2026-12-11; l3_main_hall ring 4089 thrown from the ground, 60 Hz
  `chart trace` with `VARS` reading the g_grapple instance's +0x20 position and her segment matrices each tick): at the hip (44.3
  from segment 3) from the press through S70's equip (press +0..+6), in her hand (40.3 from segment 80) from S72's aim (+7) through
  the hook's flight, back at the hip 9 ticks after the upper body takes up the rope (S78 at +17, hip at +26), and at the hip while
  she stands roped, swings, lets go and falls [O]. Ours had it in her hand the whole time the rope was out; now
  `Player::grappleInHand` uses that window, from the end of our equip. Open: ours' equip (lara_equip at rate 2.197) ends after 4.6
  ticks where S70 lasts 7 [U]; lengthening it shifts every throw by 3 ticks and broke selftest ch04_kraken_swing (the swing
  across falls short), so it is left for a gameplay pass.
  What moves it back in tru.exe is not traced [U]; the in-air throw and pull targets follow the same window [I].
  Test `GameReal.GrappleDeviceLeavesTheHipOnlyForTheThrow`.

### Level objects: l4_traprooms' active thrones (195_mex_lords)

CineCharacters23, 2026-12-11. Reported as "a broken slab where tru.exe has a seated statue" at 195 f75.
- [O] The slab is throne 5711 (`ca_rb_active_throne_b`, class-34 rigid body, script type 14816 -> 14785) seen side-on. Wine
  instance dump after `goto l4_traprooms` (+0x30 rotation z): 5709..5712 stand at their intro positions, each turned -88.0° from
  its intro yaw (5711: 45.0° -> -43.0°), all facing the seal 5701. Ours stood them at the intro.
- [O bytecode] Type 14785 fn 0 (constructor): after 0.5 s, `multibody` 79 watches (joint 0, limit 3, 89..100) and (0, 2,
  -2100..-1420); while its sticky int (+0x28) reads 0 (member +0x44: its first state), `multibody` 77 (0, 3, -90, -90) (0x4A9C40 Multibody_SetJointLimit),
  then 2 (enable). CALLU offsets map to native index (offset - 4) / 0x1C - 4 (0x8E0 = 77, 0x918 = 79, 0xAC = 2, 0x950 = 81).
- [I] The model's first marker (the joint, 0x6B6440 RigidObject_CreatePhysics) is kind 3 at (0, 0, 316.1), rot 0: a planar joint,
  limits 1 / 2 its slides, 3 its turn about the marker's Z. The -2° left by tru.exe is Havok's limit settling [U].
- Now `multibody` 77 limit 3 on a planar-joint body without a hinge is kept (`World::planarTurnLimits_`, saved as `planarTurns`)
  and `World::posePlanarTurns` turns the body from its intro to the nearest bound about the marker (5711 -> -90°). Its slides are
  not simulated [U]. 195 f75 vs Wine: the seated statue faces the camera (`r15/195cmp.png`). Tests
  `GameReal.TrapRoomsThronesTurnToTheirJointLimit`, `StreamReal.TrapRoomsThroneTurnSurvivesALoad`.
- [O Wine] tru.exe's statue holds a sceptre in its right hand: the throne's model 1 (688 vertices, object space beside the right
  armrest), whose joint marker 1 is a hinge (kind 0) linked to atom 0. Ours drew model 0 only. Of the eight class-34 objects with
  several models (survey of objectlist.txt: falling bridge / columns, crusher, calendar centre, tomb gate, grapple wall, this throne)
  only this one has a marker per model with a hinge on atom 0. [I] tru.exe's multibody has one atom per model, each joined by its
  marker; such atoms now ride model 0 (`formats::rigidBodyModelsOnBody`, placed with the intro's meshes, posed by its body). Models
  2 / 3 (rail rollers, hinged to the world) stay undrawn [U]. 195 f75: Wine | before | now `r15/195sceptre.png`. Test
  `CineScenes.ThroneStatueHoldsItsSceptre`.

### Frame captures of any stream (CineWineRef23)

CineWineRef23, 2026-12-10. `tools/wine-ref/sessions/cine_frames.sh STREAM F,F,...` (`py/cine_frames.py`, tools/wine-ref/README.md)
plays any stream in tru.exe under Wine and stops on the listed frames; output `frame_F.png` (1280×720) and `STREAM.json`.

- Start [O run]: after New Game and `wmem goto <unit>`, 0x4ADB50 Cinematic_Play(create) is called in the game thread (detour at
  0x5E003F, the end of 0x5DFFE0 GAMELOOP_Frame) on a `cinematic` member `{index in the unit's table (level data +0x1DC / +0x288), 0,
  unit id}` — the script's StartCinematic call without its fades, HUD hiding and control changes. 080_tha_yacht (unit 9): returns 1,
  all 11 actors bound and posed (roots equal ours to 0.1 unit). `001_pro_corridor` is captured as the prologue plays it.
  Some units' scripts play the stream themselves right after a `goto` [O run: 080_tha_yacht in l2_cliffclimb, 030_med_yacht in
  l1_seatop, 260_ship_intro in l6_ship_exterior; first frame within ~1 s of the load]: the frames are armed and served from before
  the goto, and a stream already playing when the unit is in is not started again. l1_cineseatop's script plays 030_med_yacht
  at load (cameras equal our 030 to 1e-7) and then moves on to l1_seatop; `LOADPLAY=wait` / `replace` play the requested stream
  after / over it, but 052_med_shipapproach still showed only sea fog (no actors, no yacht; tutorial "Press Control to dive" and
  camcorder overlays) [U]: no 052 reference. 060_med_natla, 210_mex_belt and 240_val_gate started in their own unit
  (l1_ship_natla_room, l4_pool, l5_valgrind; anchored) stop after 2–17 decoded frames, also 60 s after the load (`PLAYDELAY=60`)
  [U why; other streams of the same units, e.g. 235_val_shaft, play through]: no reference. A `GOTO` to another unit lets 060 play
  through but unanchored (below), so those pictures are not valid. Twice the goto stayed pending (gameTracker flags bit 0 set,
  nothing loaded: l1_cineseatop, l4_ballcourt; a second session loaded) [U why]; the session then stops with exit 3.
- Outfit [O run]: a `goto` keeps the prologue's sweater (game state `*0xC59264 +0x20C` override, 10); `unit-outfit` clears it before
  the goto and 0x5DE2B0 LEVEL_SelectPlayerOutfit dresses her in the unit's own outfit (l2_cliffclimb: the same top as ours).
- Step mode [O static + run]: gameTracker debug flags 0xE7F0A4 bit 2 is tru.exe's own frame step: 0x5DA230 takes a fixed 33 333 µs step,
  0x5800C0 / 0x5901A0 run the stream clock on game time, and 0x457100 (test at 0x457258) decodes exactly one frame per update with fraction
  +0xD8 = 0. Captured: fraction 0 and one game frame per stream frame, except frame 0 (held, fraction 0.99999, cut-hold set).
- Frame numbering [O run, 001 and 080]: while the handler's current frame (+0x2C, the next frame to decode) is k, the drawn frame is
  stream frame k − 1: the camera equals ours at frame k − 1 to 4.5e-7 (forward / up), and the 001 cut between frames 69 and 70 shows
  between current frames 70 and 71. `F` in the tool and in `STREAM.json` is that drawn frame, as ou-game's `--cine-frames` counts.
  The last frame (001: 225, 080: 1218) is never drawn: the stream ends as it is decoded.
- Alignment [O]: the present detour (0x524F5C, after the swap chain's Present in 0x524F20 cdc::PCRenderContext::Present) holds the
  game thread while the window is screenshot. The picture is taken from the compositor (`shotc.sh`: KWin ScreenShot2 through
  spectacle, cropped to the window): the Xwayland window grab (`shot.sh`, kept as `frame_F.x.png`) can return an older frame
  [O: 080 frame 100 held frame 0's picture, frames 450 / 557 / 676 held frame 302's; 030 frame 1107 differed from the compositor's],
  since Xwayland need not copy a presented buffer into the window's pixmap. Now and then the compositor grab was all black
  (220 frame 717, 060 frame 403; a second session showed the picture) [U]: serve grabs again up to 3 times.
- Anchoring [O static + run]: 0x457100 DecodeFrames applies a marker's origin (handler `+0x80`) only when the marker's unit id
  (handler `+0x3C` list of 12-byte {unit id, intro id, channel base}, `+0x38` count; compare at 0x457671) equals the player's
  (`*0xE7F094` +0xE0); otherwise the stream plays at raw coordinates and the capture is not valid (060 from l1_ship_engine_hall:
  identity origin). Every stream's marker unit is its header unit; 230_val_intro has two (unit 74 and l5_startsnow 21).
  `serve` writes `anchor-<handler>.json` (player unit, marker units, applied origin) at each stream's start. 230 shows why it
  matters: played by l5_startsnow's script at load it anchors to unit 21; played again after that script has moved on to
  l5_valgrind_tunnel (`LOADPLAY=wait`) it takes another origin [O] (unit 74 [I]), and 3 of 4 frames are black.
- After a goto, a unit can sit in tru.exe's world turned about the vertical [O run: l5_startsnow 0.828°, positions and cameras
  alike, framing in the image unchanged, 0–2 px]: compare cameras with that yaw taken out.
- Options: `CINE_INDEX=<n>` overrides the table index (l2_maproom: index 1 and 2 both play 095_tha_powerup [O], so no
  100_tha_thor reference); `SERVE_KEEP=1` keeps serving after a stream ends (a unit that chains streams); `PLAYDELAY=<s>` waits
  before the play.

Projection [O run, 001_pro_corridor and 080_tha_yacht, 1280×720]. tru.exe builds the scene projection in 0x513BE0
cdc::PCScene::PCScene with 0x5129D0 Matrix_PerspectiveFovLH(fovY, aspect, near, far) [O disassembly: m00 = 1 / (tan(fovY / 2) ·
aspect), m11 = 1 / tan(fovY / 2)]; the water reflection scene (0x5CE958 in 0x5CE800 Reflection_RenderMirroredScene) uses the same values.

| | tru.exe | ours (Cinematic.cpp) |
|---|---|---|
| FOV channel 9 | horizontal; fovY = 2 atan(tan(ch9 / 2) / A) is the D3D fovY | the same, `verticalFov(w / h)` as the GL fovy |
| aspect A | device `+0x170` / 10000 = 1.7778 (integer ×10 000) | window w / h = 1.777778 |
| fovY, 001 (ch9 0.848300) | 0.4974746 | 0.4974837 (+6e-6 rad: the vertical extent 1.25e-5 larger, 0.005 px at 720 lines) |
| fovY, 080 (ch9 0.497481 / 0.124791 / 0.772024 / 0.848295) | 0.283826 / 0.070256 / 0.449472 / 0.497475 | +3.5e-6 / +0.9e-6 / +5.4e-6 / +6e-6 rad |
| screen horizontal FOV | ch9 | ch9 |
| near | **16.0** (every scene: front end, play, cutscenes) | was 2.0, now 16 (`kCinematicNearPlane`); play 5.0 |
| far | 080 189 633.4 (play and stream); 001 45 200.85, but 45 066–45 567 (changing every frame) on frames 39–70 [I: the unit look's far plane; U: why it moves] | the unit look's `farPlane` at the stream start (main.cpp) |
| camera | PCScene +0x50 = world (rows x, up, forward); equal to the UpdateCamera world to 1e-7 | `camera()` |

Images (`tools/cine-compare.py`, edge correlation over scale 0.96–1.04 and shift): 001 frames 9 / 59 / 68 / 70 / 149 / 224 and 080
frames 0–1217 (10 frames) align at scale 1.000 (step 0.005) and a shift of 0–1 px: the framing is the same. The 1 px is in x and y
on most frames [I: D3D9's half-pixel raster offset]. The original's camcorder overlay ("REC SP", battery) is drawn over 080's first
shot. (An earlier note here, "at 080 frame 450 the original's Lara still holds the camcorder", was a stale Xwayland screenshot
of frame 302.) Reference frames of 001 / 030 / 080 / 160 / 260 and others with SSIM: CineWineRef23 report.

## 9. Tools

`ou-asset cine <gameDir> <name> [channel [count]]` (`<name>` = a `pc-w\cinstream` stream such as `045_med_kraken`,
or a full bigfile path): the header (unit, markers, instances with their channel bases, lights, vars and end
positions, cameras, events), the frame count, the subtitle entry count and whether the stream ends cleanly; with a
channel, one line per decoded frame with `count` channel values from there. [O] `045_med_kraken`: 3 063 channels,
1 081 frames (36.03 s), 7 instances, 1 camera, 18 subtitle entries, clean end. Subtitle text: `ou-text cine`.

`ou-asset cine-inventory <gameDir> [--tsv dir]`: every stream the units' cinematic tables list plus the five Bink movies, one row
each (trigger intro, frames, audio length and languages, header counts, cuts, depth of field, end placement, category); with
`--tsv`, `inventory.tsv` and `actors.tsv` (one row per instance: intro, object, the model ou-game draws, bone counts, fix
matrices, lights, end placement) into `dir`. Columns: [cinematics/README.md](cinematics/README.md).

`tools/cine-compare.py` (numpy, Pillow, scipy): `pair A B [--out PREFIX] [--grid 4x4] [--region X,Y,W,H]` compares two images of the same
moment (tru.exe under Wine vs ou-game, or a build before vs after a change, aligned on a cut, a subtitle or an actor event rather than a
timestamp): SSIM (luma, Gaussian window) and mean absolute difference for the frame, the region and the worst grid cells, plus side-by-side,
overlay, difference and SSIM-map images; `motion A B [--region ...] [--min M]` measures how much a region changed between two frames of one run
(exit 1 below `--min`: a still region). Capture ours with `ou-game --cine NAME --render-hz 30 --cine-frames F,F,... --screenshot out.ppm`.
