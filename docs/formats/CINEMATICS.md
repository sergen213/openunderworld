# In-engine cutscenes: cinstream CINE streams

Code: `src/cine/Cine.{hpp,cpp}` (`ou_cine`: demux, header, frame decoder, playback, unit binding),
`src/app/game/Cinematic.{hpp,cpp}` (ou-game playback), CLI `ou-text cine <name>` (subtitles, counts).
Tests: `tests/test_cine.cpp`. Subtitle text and the ticker: [TEXT.md](TEXT.md) §3–4. Audio packets: [AUDIO.md](AUDIO.md) §4.

Labels: **[O]** observed in the GOG data, in a render, or in our tru.exe 1.1.0.0 decompile (VAs below); **[I]**
inferred; **[U]** unknown.

**Endianness:** little-endian (CINE header, channel values, frames; the `.mul` packets that carry them) [O].

## 1. Files and binding

- [O] A cutscene is `pc-w\cinstream\<nnn_name>.mul` (MultiplexStream: sound packets + cinematic packets, one record per
  voice language) plus `pc-w\cinstream\<nnn_name>.drm`, an object DRM (ObjectBase DTP res 32 whose effect list holds
  e.g. 59 screen-filter records over 0x31C0 tables in 060_med_natla, light DTPs in 220_mex_exit). Who starts those
  effects is [U]; the camera filter and the light templates of the stream come from `globalaniminfo.drm` (§4). 53 streams.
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
rotations: 0x453F80 CinePlayer_SlerpRotation converts both Euler triples to quaternions, flips each to w ≥ 0, then slerps). The handler decodes
until the current frame is `floor(pos) + 1`, so subtitles of frame n appear at position n − 1 (as the exe).

### Area markers → scene origin

[O] 0x457100 CinematicHandlerImpl::DecodeFrames: for the marker whose unit is the player's unit, `origin = markerIntro · inverse(M(marker channels))`
(handler `+0x80` origin); `markerIntro` = the `co_cinetest_marker` intro matrix. Bones without a parent and the camera are
relative to it. [O] 51 streams have identity marker channels; 230_val_intro's second marker carries the offset
between its two units (translation −15 980, −40 809, −37 156). We use the first marker found among the loaded units,
the stream's unit first [I].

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
  player (−1) the count is clamped to the model's; for others a stream with more bones than the model is skipped with
  "CONTENT MISMATCH". The instance position becomes bone 0's.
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
| 7 (p) | `round | 0x83000000` → SceneLight `+0x18` shadowMask_18 (0x74); `ch7 != 0` → SceneLight 0x58 → PCRenderLight `+0xC5` bit 2 [U: shadow mask] |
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
  bedroom terrain] and unit lights all bits, so a rig light with ch6 16 lights the actors only, 17 also the level.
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
the cut frames jump 119–3970 units (test `CineReal.NatlaSubtitlesCameraAndVoiceLines`). Across a cut our playback holds
the old shot until the frame boundary instead of interpolating into the new one [I] (the exe resets per-instance
interpolation state on cuts).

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
- [O] Subtitles: TEXT.md §3; shown with the exe ticker (TEXT.md §4) at y 352 / 374 of 640×480.

## 6. Playback in ou-game

- `ou-game --game-dir DIR --cine NAME [--render-hz 30 --frames N --screenshot out.ppm [--cine-shots N]]`: loads the stream's unit (with
  its portal neighbours), plays the cutscene, exits. Esc or gamepad Start skips.
- [O run] When a script activates a `cinematic_object` that has a stream (`UnitData::cinematics`), `World::onCinematic`
  plays it first; a level end's chapter change follows. Replay check: spawning in l4_ballcourt's volume 6407 activates
  5483 → 220_mex_exit plays (1061 frames), then chapter 5 starts in l5_startsnow. [I] each cinematic plays once per
  session.
- The game scene is re-used: Lara's skinned meshes are posed from the stream, other actors come from their object DRM
  (render model 0; rigid models follow bone 0; light rigs only for their bones), the actors' static level copies and
  the pistols are hidden, game music is muted, the camera comes from the stream (with roll), the `.mul` track plays as a
  voice started with frame 0 and clocks the frames (§5); lights, depth of field and the palette rows as in §4.
- Lara (instance −1) is the player instance, so she wears what she wears in play: the unit's outfit or the EXTRAS
  costume (GAMEPLAY.md "Outfits"). Her hair is simulated on the stream's pose (`anim::HairSim` with `game::laraHair()`,
  60 Hz steps on the frame clock), reset at the first frame and [I] when her root jumps more than 200 units in a frame
  (the exe resets at frame 1 and at instance record `+0x3C` resetFrame's frame [U]).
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
  The `cinstream\*.drm` files hold no GenericFXObject (`fx::parseObjectFx` finds none in all 53); their birth records
  that are disabled (info 0x2005, e.g. all 10 of co_fx_hel_saved) are started by nothing we run [U].
- Not done: events / vars (no retail stream has events; vars only on the light rigs).
- Sweep 2026-11-06 (`../openunderworld-work/cinesweep`, `run.sh`: Vulkan, invisible KWin, `--render-hz 30
  --cine-shots 6`, contact sheets `sheets/*.png`): all 53 play to their last frame. Triggers (test
  `CineReal.EveryStreamPlaysWithItsActors` prints them): 52 streams have a `cinematic_object` intro; 310_hel_saved has
  none (only listed by l7_yggdrasil_hall01/02, no cinematic member names it) and 091_tha_naga's intro 2937 is named by
  no script or link — a static placeholder (Lara in the bind pose at the marker, fixed camera); 343_hel_engame plays
  only when l7_himalaya_end is started directly.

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
- [O] tru.exe keeps its game loop running under a cutscene (0x4579A0 Cinematic_PlatformUpdate decodes frames from the platform update), so the wipes, scripts and clocks run during it;
  a FadeIn that event 0 starts is seen over the first seconds of the stream. Ours plays the stream inside one tick (`World::checkLevelEnd`), so the script
  does not run during it [I: not changed], but the wipe now does: `CineView::fade` steps it per frame and the wipe is drawn over the cutscene.
- Held input: ours' cutscene loop takes every SDL event, so a key or button released during it stayed "held" after it (Lara kept walking). `platform::DeviceState::sync`
  re-reads the devices when the cutscene is over (not with `--replay-input`).
- Prep ("load hitch"): the cutscene's actor scenes are built and uploaded when it starts; `ou-game` logs `ready after N ms` (RelWithDebInfo, `--cine`:
  82-271 ms for 001, 010, 060, 220, 260, 290 [O run]); the world is frozen on its last frame meanwhile. The original creates the stream when its preload volume is entered (script vt 63, `Cine preloaded`) [I: no pre-built scene here].
- [U] Music / sfx: ours mutes both buses at once while a stream plays and restores them at once; music requests the scripts post during the tick are handled after
  the cutscene. What tru.exe does to the world sounds and music during a stream could not be observed (no audio capture of the Wine run); not changed.
- [U] Skipping: the script has a 0.4 s skip clock and a skip prompt widget (vt 9, function 6 of type 3523); ours skips at once on Esc / Start.
- [U] `uigamedata` 17 / 18 (g_FadeToWhiteFlag): 0x5DAB40 GAMELOOP_ProcessModeChange makes a level change fade to white and keeps the world sounds when the flag is set; ours' level change is black.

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
Differences: a frame with a mirror has no water reflection (no unit has both); the target is 75 % of the screen as tru.exe's, at the scene's MSAA count (Vulkan); c135 / c136 (T's 4th row, the camera position; ps 678 reads neither) are not set.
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
cinematic_object's script (type 12097, vt 45) handles **event 8** with `terraingroup` SetEnabled(true), and nothing in the unit or the stream sends it
(`001_pro_corridor` lists no events; actor 4490 `co_ma_main_bedroom_rubble` only holds ~900 debris vertices at the stairs, not the pile). [O] The stream is three shots, cuts at frames 0 / 70 / 117 (every channel jumps together). The camera faces the stairs (+y) in shots 1 and 3 and away from them
in shot 2, the explosion at the other end of the corridor; at frame 117 the rubble actor's pieces also jump onto the pile terrain's area (y 7500-8300; rasterised
against the terrain pile, they cover a few stones of it, the pile itself is the terrain). [O Wine] tru.exe's frames (CineLook15 `orig/001`, 0.27 s apart) show the stairs clear
for the whole first shot (frames 0-69; the "clear until frame 23" in earlier notes was only the sampling of ours) and the pile in the shot after the explosion. [I] ours sends
event 8 at frame 70 (`kStreamEvents` in `src/app/game/Cinematic.cpp`, `World::cinematicStreamEvent`, `CineView::streamEvent`): nothing in the unit, the stream or
tru.exe (0x457556 is the only caller of StreamTracker_SendEvent, from the header's event table) sends it, so the exact frame inside 70-116, where no shot sees the stairs, is not
observable; a skipped stream sends what is pending, the cutscene redraws terrain whose group is switched back on, and the group stays on in play.
030_med_yacht (CineYacht17): [O data] the stream's `co_yacht` actor (intro 1824, at (-21277, -9094, 1466)) is the cutscene's own yacht; the level's `ms_uo_yacht` 998 (loose
body, at (-21327, -3753, 1728), 5340 units off) is another instance of the same model, and ours drew both (two white yachts at frame 167). [O bytecode] l1_seatop's cinematic_object 997
(script 5790) hides 998 in its start handler (vt 58, event 0: `instance` 60 SetHidden(1) on its `instanceref` 998) and shows it in the end handler (vt 60, event 1). Ours already ran
both handlers but the cutscene drew the scene uploaded before the tick's hide: `playCinematic` now collapses the level meshes of every script object that is hidden then, besides the actors'
static copies; `ou-game --cine` starts the stream's cinematic_object event 0 too (`World::beginCinematic`), so it hides what the game hides (the 001 rubble pile, 998). The cutscene ends with
Lara in the sea beside where co_yacht stood, then 997 puts her on 998's stern (World.cpp "12 ticks"). Test `StreamReal.LevelYachtIsHiddenWhileTheOpeningCutscenePlays`.
Still open [U]: the original's large yellow fireball/debris/smoke at frames ~91-138 (ours: small flames) and a soft shadow under Lara
(actor 4491 `co_shadow_card` is a static card at z -1872, not under her).

## 7. Tests (`tests/test_cine.cpp`)

Synthetic: header fields, run-length decode of every value, out-of-sequence frames, every truncation (throws, or a
frame-boundary end), interpolation, camera basis and FOV, bone FK with a fix matrix and a rigid extra bone, cut
holding, origin, end of stream. Gated on `OU_GAME_DIR`: all 53 streams decode to a clean end (3253 subtitle entries on
845 frames), 060_med_natla subtitles + camera continuity + a voice-line stream, the chapter-end bindings, Lara's bones
against lara.drm.

## 8. Validation

| Data | Loader rejects (`cdc::FormatError`) | Enforced by |
|---|---|---|
| `.mul` demux (`cine::demux`) | header < 2 048 bytes; a packet past the data | `Cine.DemuxesAndParsesSyntheticStream` |
| CINE header (`cine::parseHeader` / `scan`) | magic ≠ `ENIC`; header size disagreeing with the bytes read; > 2²⁰ channels; truncation | `Cine.DemuxesAndParsesSyntheticStream` (bad magic, frame out of sequence) |
| Frames (`cine::Decoder`) | a frame number out of sequence; a frame whose size disagrees with its content; no frames. A truncation exactly at a frame boundary ends the stream (voice-line streams end that way) | `Cine.TruncationThrowsOrEndsAtAFrame` (every prefix), real `CineReal.AllStreamsDecodeToTheEnd`, `CineReal.EveryStreamPlaysWithItsActors` |
| Unit cinematic table | an entry without relocation; a name out of range | `CineReal.ChapterEndCinematics` |

## 9. Tools

`ou-asset cine <gameDir> <name> [channel [count]]` (`<name>` = a `pc-w\cinstream` stream such as `045_med_kraken`,
or a full bigfile path): the header (unit, markers, instances with their channel bases, lights, vars and end
positions, cameras, events), the frame count, the subtitle entry count and whether the stream ends cleanly; with a
channel, one line per decoded frame with `count` channel values from there. [O] `045_med_kraken`: 3 063 channels,
1 081 frames (36.03 s), 7 instances, 1 camera, 18 subtitle entries, clean end. Subtitle text: `ou-text cine`.
