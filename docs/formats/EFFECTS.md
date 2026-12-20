# TRU effects (GenericFXObject, particles)

Code: `src/fx/Fx.*` (parser, deterministic 60 Hz simulation, sprites), GL `drawFx` / Vulkan fx pipelines
(`FrameOptions::fxVertices/fxBatches`), `ou-game` `EffectsView`. Tests: `tests/test_fx.cpp` (`Fx.*`, `FxReal.*`).
Labels: **[O]** observed (data / tru.exe 1.1.0.0 decompile or disassembly), **[I]** inference, **[U]** unknown.
Evidence scripts (private work dir): `scratch/fxd.py`, `pdef.py`, `pdefsurvey.py`, `fxsurvey.py`, `fxintros.py`.

**Endianness:** little-endian (GenericFXObject, event lists, emitter definitions, point sets) [O].

## Survey [O]

- 232 `fx_*` objects in the bigfile namelist (torches, waterfalls/splashes/spouts, steam, snow, surf, sun, sparks, …),
  plus `particle.drm` (always loaded, tru.exe 0x5D4090 FX_LoadParticleObjects) and effect data on weapons, enemies, crates, Lara.
- Across all units: 424 placed objects carry particle definitions (3269 intros, 5434 definitions); heaviest units
  l6_ship_exterior 236, l5_valaskjalf 201, l2_junglehub 163 particle-object intros. `fx*` objects alone: 205 objects
  with effect data, 2011 definitions, 389 enabled birth records, 1908 particle textures (all present in their DRM).
- Other GenericFXObject classes (counts over placed objects): class 1 (0x2C) 37, class 2 (0x58) 232, class 3 (0xB8) 81,
  class 5 (0x28) 187, class 6 (0x24 lights) 37, class 7 (0x0C) 133, texture lists 1281.

## Object section [O]

Object section (type 11) +0 / +4 / +8 are DTP resource references: +0 ObjectBase (rtype 25), +4 event list (rtype 20),
+8 **GenericFXObject** (rtype 32). (`formats::objectLights` reads the light list from ObjectBase +0x3C numAnims; tru.exe
0x546710 FX_CreateEffectLight reads it from GenericFXObject +0x3C lightCount/+0x40 lights_40 — [U] whether that helper's input is right for every object.)

### GenericFXObject (tru.exe 0x547B40 FX_RunEffectCommand command switch and the per-class creators)

| off | class | record | creator |
|-----|-------|--------|---------|
| +0x04 / +0x08 | effect map | u16 n, 4-byte `{id, class, index}` | case 0x2F |
| +0x0C / +0x10 | particle emitters | 0x17C | 0x543F70 FX_StartParticleEmitter |
| +0x14 / +0x18 | class 1 | 0x2C | 0x545810 FX_CreateRibbon_545810 [U: ribbon?] |
| +0x1C / +0x20 | class 2 glows (prim 0x82) | 0x58 | 0x536B70 FX_CreateGlow, update 0x535FA0, draw 0x536280 FX_DrawGlow — implemented, "Glows" |
| +0x24 / +0x28 | class 3 | 0xB8 | 0x537230 FX_StartLightning [U] |
| +0x2C / +0x30 | class 4 | 0x64 | 0x53D100 FX_StartClass4Effect [U] |
| +0x34 / +0x38 | class 5 screen filters (prim 0x85) | 0x28 | 0x535CC0 FX_StartScreenFilter, draw 0x5469A0 FX_DrawScreenFilter ("Screen filters" below) |
| +0x3C / +0x40 | effect lights (prim 6) | 0x24 | 0x546710 FX_CreateEffectLight → 0x5C35D0 LIGHT_CreateDynamic — implemented, "Lights" |
| +0x44 / +0x48 | class 7 instance fades | 0x0C | 0x52C920 FX_StartInstanceFade: instance fade (+0x1B4/+0x1B8 fadeTarget, 4096 = 1) [O] — implemented, "Instance fades" |
| +0x54 / +0x58 | class 8 | 0x3C | 0x5310A0 FX_StartBurnMap |
| +0x5C / +0x60 | class 9 | 0x10 | 0x5471A0 FX_StartClass9Effect |
| +0x64 / +0x68 | texture lists `{u32 n, ids[n]}` | | referenced by particle +0x114 textureList |

### Event list (object +4) and commands [O]

Records `{u16 info, u16 frame, u8 event, …, command}`, size `8 + (info >> 12) * 4`, end `0xFFFF` (0x5BA000 ObjectEvents_RunMatching). `info & 3`:
1 effect callback; `info & 4` disabled; `info & 0x3F0` filter. Instance birth runs event 0 unless ObjectBase byte 3 bit 0
(oflags 0x01000000) is set (0x5BA480 INSTANCE_InitModelBirthEffects / 0x5BA650 INSTANCE_InitAfterModelChange). Animation event lists (DTP rtype 19, per clip) use the same records,
gated by key frame (0x5BA0D0 AnimEvents_RunKeyFrameRange) [not used yet]. Command: u16 type + 3 u16 args. Particles: 3 (idx, segment, segment 2),
0x1D, 0x20, 4 (on every segment). Other types: lights 0x11, sounds, camera shake, pad rumble, … [not implemented].

### Particle emitter definition (0x17C) — from 0x543F70 FX_StartParticleEmitter (emitter copy) and disassembly

| off | meaning |
|-----|---------|
| +0x00 | key 0 size (ftol → emitter key +4) [O]; sprite half-width [I] |
| +0x04 / +0x05 | flags; +0x04 & 0x80 model particle [O] |
| +0x06 | mode: 0 free, 1 attached, 2 one persistent particle [I from 0x540B80 Fx_UpdateEmitters `local_430`] |
| +0x0A / +0x0C | segment / second segment (shape 7 line), −127 none [O] |
| +0x10 / +0x6C | shell radius max / min (emitter +0x90 / +0x92, 0x5445B8) [O] |
| +0x14 / +0x20 | velocity / random range per axis; spawn velocity = (v + rand·range) × 0.5 [O 0x542112] |
| +0x2C | acceleration × 0.25 (emitter +0xA8) [O] → per 60 Hz tick: 30 Hz authoring [I] |
| +0x38 / +0x3C | first / last key colour, bytes R,G,B,A, 0x80 = 1.0 [I: plausible fire gradients] |
| +0x44 | emitter life in 60 Hz ticks (0x538640 Fx_UpdatePrimLifetime, see "Particle size keys" below); −1 forever, 0 one burst |
| +0x46 / +0x7C | particle life (30 Hz frames; key times scale ×2 ticks, 0x54223F) / ± variance [O] |
| +0x48 | rate: per 60 Hz tick rate×0.5, < 0: 0.5/−rate; < 0.5 → random spawn (0x5446EB, 0x540C0B) [O] |
| +0x4C | position offset [O] |
| +0x5A / +0x5C | camera-distance fade band (particle +0xB8 camFadeNear/+0xBA camFadeFar, 0x54B1A6) [O] |
| +0x60 / +0x64 | on-screen size fade ×255 (particle +0xA4 screenSizeFadeMin/+0xA5 screenSizeFadeMax) [O] |
| +0x68 | spawn shape: 0 sphere shell, 1 hemisphere, 2/3/4 circle XY/XZ/YZ, 7 line + sphere, 5/6 mesh, 8 camera circle, 9 ? [O switch; geometry partly I] |
| +0x74 / +0x78 | camera range for emitting (emitter +0x2C camRangeMinSq/+0x30 camRangeMaxSq squared) [O] |
| +0x80 / +0x84 / +0x86 | last size (≥ 0) / its variance / key 0 variance [O] |
| +0x94 / +0x96 / +0xAA | radial-velocity / velocity-frame / offset-frame segments (−127 none) [O] |
| +0xB1 / +0x91 | texture frame rate (0 random) / start frame [O]; 255 = over life [I] |
| +0xB8 / +0xBC / +0xC0 / +0xCE | key 1 colour / size / variance / time % [O] |
| +0xC4 / +0xC8 / +0xCC / +0xD0 | key 2 likewise [O]; key present if colour ≠ 0 or size ≥ 0; colour 0 = interpolated |
| +0xE0..+0xEC | per-key height/width ×16 [O] |
| +0x88 | `>> 5 & 3` water side (emitter `+0x3D >> 4`, particle `+0xA7 & 3`): 1 only while the camera is under water (0x5EA390 Camera_IsUnderwater → 0xAD7DBC g_CameraUnderwater, view `+0xEC`), 2 only while it is not; checked at spawn (0x540B80 Fx_UpdateEmitters, before the camera range) and draw (0x54AEC0 FX_DrawParticleSprites / 0x549C00 FX_DrawParticleWaterGated) [O]. Bubbles are 1 (wp_* fire defs 22–26, the speargun's all, fx_bubbles_*), flashes / smoke / rain / falls 2; 107 objects use it. Class 4 (0x53D100 FX_StartClass4Effect) has the same pair at its def `+0x1D` (0x5488A0 FX_DrawGlow_guess) [not implemented] |
| +0xF4 / +0xF6 / +0xF8 / +0xFC | rotation / range / spin / spin range, degrees (×4096/360) [O]; spin unit [I] |
| +0x110 / +0x114 | texture id / → texture list (list wins) [O] |
| +0x11C..+0x11F | per-key blend, low 3 bits: 1 alpha, 2 additive, 3 opaque, 4 rev-subtract, 5 DESTCOLOR/SRCALPHA (0x52AE60 FX_BlendModeFromKey) [O] |
| +0x174..+0x177 | atlas cols, rows, frames, first frame (1-based) [O] |

Runtime: emitter 0x19x bytes, particle 0x130 bytes (`JobHarness_fxParticleUpdate` 0x54D810 JobHarness_fxParticleUpdate::Run → type switch on +0xB0 & 0x1F;
draw `JobHarness_fxParticleDraw` 0x54BAB0 JobHarness_fxParticleDraw::Run → sprites 0x54AEC0 FX_DrawParticleSprites). RNG: LCG ×0x41C64E6D + 0x3039, bits 16..30 (as tru.exe).

## Rendering

Instances of objects with oflags 0x40000000 (fx proxies, bullet hits, squibs, camera anchors, …) are not drawn:
`InstanceDrawable` 0x5B5CA0 cdc::InstanceDrawable::GetDrawFlags returns no draw flags [O] (`formats::kObjectNoInstanceDraw`). Sprites are camera-facing
and depth-tested without writes.

- Colour [O]: sprites without a material draw `sat(2 · tex · colour)` for colour **and** alpha, with SRCALPHA source blend (D3D9 trace
  rendercap10 bedroom: D3DRS_SRCBLEND = SRCALPHA set once at call 1625 and never changed; state block 0x126D1A38, calls 39239–39248, stage 0
  COLOROP and ALPHAOP MODULATE2X, stage 1 off, last applied at call 2334952; the sprite draws 20004190 / 20008333 use no pixel shader and vertex
  program `mov oD0, v1.zyxw`). Colour bytes 0x80 = 1.0; key alphas above 0x80 (fx_fire / fx_ship_fire smoke 26–29, fx_sparks, wp_handgun, …:
  32 non-material defs over the install) give up to twice the texture alpha, saturated. Up to 0.73 ours capped the colour's alpha at 1 before the
  texture multiply, which drew those sprites' soft edges up to half as opaque. Material sprites keep their own programs (below), whose bytes reach
  the renderer halved, so nothing is doubled twice.
- Draw order [O static]: 0x52B000 queues one key per particle, `(particle +0x0C group << 16) | (0xFFFF − ftol((view z + bias) · 0.5))` (keys
  with depth ≤ 2 dropped; array 0xADBC90, count 0xAE4D28), 0x54BEB0 sorts them ascending and 0x54BAB0 draws them in that order through 0x54AEC0,
  a new batch whenever the group changes. The group is emitter `+0x54`, set by 0x543F70 FX_StartParticleEmitter from def `+0x89 >> 2 & 3`:
  0 a new number per emitter (0x8A37F0, counting up, 0 skipped), 1 one per owner instance (kept in instance `+0x1C8`), 2 the shared group 0.
  So group 0 draws first, back to front, then every other emitter's particles in start order, each back to front. Ours (`fx::System::build`):
  the same key; glows, ribbons and bolts in group 0 [I]; mode 1 on an owner that already has a group leaves `+0x54` as the pool slot held it
  in tru.exe, taken as the owner's group [I]; how the device orders the batches among translucent meshes (list 3) [U]. Up to 0.73 ours sorted
  every sprite by depth alone. Play check (l3_main_bedroom at tru.exe's camera after 001, 4 frames): the flames draw clear of their smoke as in
  Wine (top 1% brightness 249 vs Wine 235, before 207), but their area (4368 bright pixels vs Wine 2434, before 3347) also depends on where
  ours places them (CineEnvironment23: centred in the arch, Wine left).
- Material programs without a colour input [O]: ShaderLib 286 (material 4188, the 6×6 explosion atlas 938 of fx_cine055_bullet_hits 13–15,
  fx_cine_explosion 6, fx_sinkingship_barrel_explode 6) and 9880 (ca_pt_pole_a) declare no `dcl_color`: oC0.rgb = texture (fogged),
  oC0.a = texture alpha × c98 MaterialOpacity. The particle colour never reaches them; 0x54AEC0 still skips a particle whose colour alpha byte is
  0. Ours: `ParticleMaterial::vertexColour` (any `dcl_color` input in the pixel program), else colour 0x80808080 (1.0). 10 of the install's 2450
  particle materials. Before, the explosion drew at half colour (keys FF808080 halved) and so grey under its smoke: 055_med_merc frame 630,
  fire-coloured pixels 0 % → 39 % (Wine 74 %); ours now brighter than Wine there (box 181 vs 126) [U: c98, timing of the atlas frames].

- Flat sprites [O]: def `+0x05 & 1` → emitter `+0x24 & 1` → particle `+0x2C & 4` (spawn in 0x540B80 Fx_UpdateEmitters, unless def
  `+0x14C & 2` or mode 2); the sprite draw 0x54AEC0 FX_DrawParticleSprites then builds the quad with 0x549500 FX_BuildFlatSpriteQuad on the world XY plane at the
  particle's z (half sizes `size` × `size·yScale`, rotated), not facing the camera. TRU's water rings around a
  treading Lara or a shark use it (drawn camera-facing they stood up as a halo). Those rings (lara particles 171/172,
  176, 179–182, 190, …) are refraction materials (screen-space offset of the back buffer by a ring normal map), drawn
  after the sea: they sample the scene with the water in it. The Vulkan renderer refreshes its colour copy after the
  water for them (GL blits before the fx anyway); sampling the pre-water copy showed the seabed through the sea as
  dark brown rings.

- Depth bias [O]: def `+0x15E` depthBias (s16) → emitter `+0x10C` depthBias → particle `+0x28` depthBias, flag 0x200; the sprite draw (0x54B0E8)
  uses `z + bias` (≥ 16) for fades and, with flag 0x400, as the projected depth. Torch flames use −158 (their origin
  sits inside the sconce). We scale the quad about the eye by `(z + bias) / z`: same screen footprint, nearer depth [I].
- Segment fields < 0 name HInfo markers (slot 2, 0x20 bytes: `+4` u16 id, `+8` float3 position, `+0x14` float3 Euler,
  segment frame) by `-id` (0x46DA20 Instance_GetHInfoMarkerMatrix; ids ≥ 100 come from a runtime list and −125 from 0x538570 FX_BuildMarker125Matrix_guess [U], both fall back to
  the root as the exe does when nothing matches). Splash edges emit along the line between markers −7 and −8 with
  velocity/offset in marker −5's frame (`physics::HMarker`, `FxReal.MarkerSegmentsResolve`).

## Status / missing

- Implemented: particle definitions, birth events, emission, shapes, velocity/accel, keys (colour/size/aspect/blend),
  texture lists/atlases, fades, depth bias, marker segments, GL + Vulkan drawing, effect proxies hidden.
- Viewed (2026-10-29, `ou-game --camera`): l1_baldrs_tomb torch 215 flame in GL + Vulkan
  (`--spawn 0,-17200,2600,-90 --camera 1500,-18200,5000,2292,-19285,5300`); the hall view hides torches 214/215
  behind the serpent heads, which was the earlier "invisible" report. l2_junglehub splash-edge foam faint but present.
  Flames look thinner than remembered from the original: no Wine reference capture yet [U].

## Animation events and combat [O unless marked]

- An object's animation list (ObjectBase `+0x54` animCount count, `+0x58` animList_58 12-byte entries `{i16 anim, i16, u32 event-list DTP
  id, char* name}`) gives each clip an event list (DTP rtype 19): a u32 header, then records in the object-event
  layout (`8 + (info >> 12) * 4` bytes, end `0xFFFF`). `frame` = 30 Hz clip frame. `info & 0x3F0 >> 4` = surface
  material filter (0 any, else it must equal the instance material, instance `+0x186` material_186, tru.exe 0x5BBFD0 AnimEvent_RunEffectRecords), `info & 4`
  disabled, `info & 0xC00` variant: frame-windowed runs take variant 0 only; a run with a variant (tru.exe 0x5B26C0 AnimEvent_FireRecordsInWindow,
  `param >> 10 & 3`) takes that variant's records whatever their frame (`System::runVariant`; rewards' `pickup` lists
  keep their fade there, info 0x2401). Type-0 records with a pointer at `+0xC` are skipped.
  Parsed into `ObjectFx::clips`; `System::runEvents` (frame span) and `System::play` (one-shot instance, later frames
  fire as ticks pass).
  An effect record of event byte 0x2C runs only with the snow amount (never set); event byte 0x2D only on an instance
  not in water (material ≠ 2, 3; 0x5BBFD0 AnimEvent_RunEffectRecords): bullet_hit / bullet_hit_shotgun(_underwater) sparks 61/63 (11/14) and
  glow 2, the only users (`Event::suppressed`). The fire lists themselves carry no water condition: `fire` and
  `fire_submerged` differ only in their sounds; the water side is the particle defs' (`+0x88` flags_88 above).
- Material = collision face byte `+0x10` (tru.exe 0x6F06B0 Lara_UpdateSurfaceMaterial copies the floor face's to Lara's `+0x186` contactMaterial). From
  bullet_hit's per-material lists and Lara's footstep lists: 1 stone (most faces), 2/3 water (Lara: 2 in water),
  4 dirt, 5 ice, 6 wood, 7 metal, 8 carpet, 9 snow, 11 plaster, 12 glass, 13 unbreakable glass, 14 sand, 15 mud,
  16 pipe, 17/18/19/20 stone/unpaved variants, 21 thin metal, 22 grass, 23 flesh (dark-red blood), 24 flesh?,
  25 electrical, 26 wood, 27 stone, 28 leaves, 29 goo [names I, from bullet_hit's state names + colours].
- Hitscan impacts (0x6C64D0 Weapon_HitscanHit → 0x6B7030 Weapon_SpawnHitObject): the ammo object's data `+0x3C` hitObject (above water) / `+0xA8` hitObjectUnderwater (under water) is an
  object id (`pr_handgunbullet` 53 `bullet_hit` / 61 `bullet_hit_underwater`; shotgun 68); that object is born at
  the hit (Z on the normal) with the hit material and its `idle` clip events start the surface's particles (stone:
  87–90 + sparks 61/63; flesh: blood 20–24). Weapon data `+0xE6` ammoObject names the ammo object. Bodies use material 23 [I].
- Muzzle: the weapon object's `fire` / `fire_submerged` clip events (`wp_handgun` defs 0–7, 9, 10, 22–26 at frame
  0) run on the weapon instance, so their segment fields resolve to the gun model's own HInfo markers in the gun's
  world frame (the drawn model). Flashes sit on −10 (handgun, shotgun, speargun, rifles; −30 / −40..−45 the rifles'
  star), −1 (tranquilizer, which has no −10), −13 the ejection port, −20..−25 points along the barrel; every marker's
  −Y is the barrel. Lara's guns ride her grip markers (weapon data `+0xB8` gripMarkerRight / `+0xBA` gripMarkerLeft: 7 right, 5 left; two-handed 5)
  with the marker's frame; enemies' ride the marker their weapon record names (enemy data component `+0x20` componentListHead record
  `{+2 gun object, +8 segment field}`, 0x614950 EnemyWeapon_Attach: poachers −75 on segment 48), and ou-game draws that gun there.
  The shot origin is a separate field, weapon data S+0x14 (`+0xF4` shotOrigin_F4; 0x6ADBB0 Weapon_GetShotOrigin → 0x615930 Model_GetSegmentFieldFrame, < 0 marker, ≥ 0 segment):
  handgun / speargun −10, uzi / assault rifle −1, tranquilizer −15, akrifle −30, shotgun / Mjolnir 0 (the root
  segment). A shotgun blast's pellets share one run of the `fire` list (it is the weapon's animation, once per
  trigger pull). `CombatReal.MuzzleAtGunMarkers`, `AiReal.PoachersFireAndBatsBite`.
- `ou-game` runs Lara's and every enemy's current clip events each tick on their posed bones (Lara: `lara` object,
  floor material / 2 swimming / 3 submerged [I]); `object:clip` clips (weapon, vehicle) are skipped.
- Other commands in these lists: 6 glows and 0x11 lights (muzzle / metal-hit light), 0x15/0x1A/0x18/0x1B stops — see
  "Glows" / "Lights"; 9 (class 3), 0xD (0x481B50 Padshock_StartByName), 0xE/0xF (0x481CC0 Rumble_SetShock0/CF0) — not implemented.
- Model particles (def `+4 & 0x80`, e.g. casings) are drawn as 1.5-unit sprites in their key colour [I]. Defs with a
  material (`+0x168`, or `+0x16C` list) are material particles — see "Material particles".
- Viewed 2026-10-29 (GL + Vulkan, `tests/replays/poacher_firefight.txt`, l4_ballcourt `--spawn 17520,10383,2650,180`,
  frame 38 `--camera 17850,10550,3150,17620,10200,2980`): yellow muzzle flash + sparks at the pistol, blood mist and
  red streaks on the panther, smoke drifting. No Wine reference capture.

## Material particles [O data, I reduction]

`0x543F70` FX_StartParticleEmitter takes the material path when def `+0x168` (one material, resource relocation to a type-10 section) or
`+0x16C` material2 (pointer to `{u32 n, material ids[n]}`, picked per particle like a texture list; 993 defs) is set; `+0x110` textureId /
`+0x114` textureList are then unused. Survey of every object: 1077 `+0x168` defs over ~25 material families. The material's own
shaders draw the sprite; we reduce the composite pixel shaders (disassembled) to three cases:

- **Refraction** (a material texture entry from the engine-global table class 9 `BackBufferTexture` plus a category-3
  normal map; families 19–22 Lara / weapons ×431, 173–175 Thor's hammer ×81, 161–164 / 157–160 fireballs, 485–488,
  1622–1625, 227–229 rain sheets, 165–168, 482–484): the scene copy sampled at `vPos · ScreenExtents + (n.x, n.y·n.a)·2−1
  · mask alpha · scale`; alpha = mask alpha · colour alpha, blend SRCALPHA/INVSRCALPHA. Scale = the MaterialParams
  float the shader multiplies with (`mad r.yz, n, c10x.s, screen uv`): lib 174 c100.x, 159/163 c101.z, 487/1624 c100.w,
  others c100.z (e.g. wp_handgun 2770 = 0.3). The shaders' small tint toward the vertex colour (c100.x/y overlay) is
  not reproduced. Back-buffer materials without a normal map (lib 16–18) only blend texture × colour: plain sprites.
  Both native renderers read a single scene copy taken before particles. Draw refracting sprites first,
  then fire and other sprites, retaining group and depth order within each pass. Otherwise the Manor's
  heat haze replaces the stair fire with the bare background (`160_man_shot`, frame 281).
- **Soft sprites** (global class 10 `DepthBufferTexture`: fire 651–653, steam 657–659 / 628–630): texture × colour,
  alpha × sat((scene view depth − sprite view depth − (1 − a)·c100.y) · s) with s = −(the negative MaterialParams
  entry), e.g. fx_fire 6603 (2, 0, −0.01): fades over 100 units. Blend from the material (5 additive).
- **Lit sprites** [O]: a category-3 normal map without global targets and a pixel shader reading InstanceParams
  c133 / c135. Of the install's 15 pixel shaders reading both, only ShaderLib 655 is a sprite program (the prologue
  smoke, material 6946; rendercap10 bedroom, D3D9 call 1504259): the normal map (x, y·a)·2 − 1, z = sat(√|1 − x² − y²|),
  in the sprite frame (tru.exe's particle vertices: normal toward the viewer, tangent −∂pos/∂u, the VS's binormal
  cross(tangent, normal) = −∂pos/∂v; rendercap10 VB of call 19971575); f = sat(−n.z) (world down), t =
  sat((2f − c100.x) / (c100.y − c100.x)), s = t²(3 − 2t); rgb = texture × (mix(c135, c133, s) + vertex colour), alpha
  = texture alpha × vertex alpha, both raw bytes / 255 (0x5498C0 FxEmitter_SubmitLitDraw repacks the particle colour unscaled), then the fog
  LUT (c22 = 0 for 6946: none). c133 / c135 are the colours of lights 0 and 1 of the effect's light record: def `+0x170` lightRecord
  → three 0x18-byte lights `{u8 r, g, b, a, …, +0x14 kind}` (the GenericFXObject header holds them, e.g. 6945 `+0xD8` lights_D8:
  (75, 44, 14) and two black lights); 0x543F70 FX_StartParticleEmitter gives the emitter a slot for (owner, record) (0x52D4D0 FxLight_AcquireSlot, emitter
  `+0x18F`, particle `+0xA6`), 0x53E320 FxEmitter_UpdateLightParams fills its 0xA0-byte InstanceParams each frame (direction from the kind, colour
  bytes / 255; c132 / c134 = light directions, unread by 655), 0x5498C0 FxEmitter_SubmitLitDraw hands the slot to the draw. Captured c133 =
  (0.294, 0.173, 0.055), c135 = 0, c100 = (0, 1) in all 172 smoke draws of the frame.
- Others: the first non-normal-map texture × colour with the material's blend.

Atlas fields `+0x174..+0x177` select the frame as for textures (fire flipbooks 1792–1794 / 2122 are 8×8). Both
renderers copy the scene colour / depth once before the effects (GL `drawFx`; Vulkan through `recordWaterCopies`,
before the water surfaces), so refraction does not see the sea or earlier sprites of the same frame [I].

## FX point sets [O]

Unit data (Level `+0x74` unitData) `+0x120` fxPointSets_120 u32 count, `+0x124` fxPointSets_124 → 0x70-byte records (l3_main_bedroom: 230): `+0x00` matrix
(identity seen), `+0x40` name* ("FXPointSet50069", "fx_heat_haze50001"), `+0x44` id, `+0x58` eventListDtpId event-list DTP id,
`+0x5C` cullDistance float (12642 / 9482; cull distance [U]), `+0x60` pointCount u32 point count (2 in all), `+0x64` → points, 0x50 bytes
`{D3D row-major matrix, u8 0xFF, …}`; some points store the translation's w as 0 (l3_bedroom_hall 50089 / 50099):
0x53F200 FX_StartPointSetInstance copies the point matrices into the instance's segments 1.. and adds the unit offset to
`+0x30..+0x38` regardless, so the points sit at their translation + the unit offset (ours: w read as 1; OU-REN-016). The event list (DTP rtype 34) is `{u32 GenericFXObject DTP id, records as the
object event list}`; the GenericFXObject (here fx_fire's 6702, its materials and textures) is bundled in the unit DRM.
Records `cmd 3 (def, 1, 2)` run line emitters from point 0 (segment 1) to point 1 (segment 2); cmd 0xB starts a class-5
screen filter ("Screen filters"). This is the burning-manor fire and heat haze of the prologue corridor (ours: `ou-game` starts
each loaded set with a separate owner; in tru.exe all 435 point-set emitter instances of l3_main_bedroom +
l3_bedroom_hall are live at every prologue spot measured, `wmem emitters`; the exe's starter is not traced). fx_fire's own flame
defs are not in its birth list; it is the "Lara on fire" object (clips `fsfx_burn` / `fsfx_burst` = class-5 tints).

The point-set ID alone cannot identify a live instance. Unloading the bedroom used to stop 238 of the
258 main-hall sets with overlapping IDs. For object effects, `0x54112D` resolves markers against the
current pose. The ship's barrels (1076) and the raised statue (5466) move the source of new flames, not
the particles already in the air. `0x544893` copies the emitter ID; `0x52F58E` limits its remaining life
when a matching stop arrives. This allows one fire jet to shut off while the next remains active.

Compared 2026-10-29 with the original (`screens/fxref/fire_rubble_close.png`, Wine; our view `--level
'pc-w\l3_main_bedroom.drm' --spawn -4263,1109,87,-90 --camera -4258,2364,661,-4263,0,300`: the original's prologue
coordinates are ours + (9621, 0, −2977), the original relocates the unit): flames now burn on the rubble in GL and
Vulkan at the original's places, but smaller and dimmer. The strong amber light on the walls and the large glow are the
point sets' class-5 screen filter (finish bloom, "Screen filters"), drawn since.

## Glows (class 2) [O unless marked]

Command 6 (a1 index, a2 segment) or the effect map; at birth only records with `+0 & 1`. Record: `+0` flags (1 birth,
2 rotation jitter, 4 ignores the instance fade, 0x10 random colour phase, 0x20 fixed start position, `>> 6 == 1`
draw mode 2), `+1` kind (1 sprite; all 415 records), `+2` segment, `+8` → colour list `{n, rgba[n]}` cycled every
`+0x10` colourFrames frames (± `+0xF` colourFrameJitter) with a prev→cur lerp (0x548D40 Color_LerpRGBA), `+0xC` id (stop commands), `+0x12` facingThreshold/180 facing threshold,
`+0x14/+0x16` start size, `+0x18/+0x1A` end size (growth `(end/start − 1)/life` per frame), `+0x1C` life (≤ 0 forever),
`+0x20/+0x22` fade in/out frames, `+0x24` depthBias depth bias (z ≥ 20), `+0x26` facingMode low nibble facing mode (±1/2/3 = local ±X/Y/Z of
`+0x28`, or `+0x28 → +0x2A` vector; alpha × (dot − 1 + threshold) [I scale]), `+0x2C..+0x38` rotation / spin (degrees),
`+0x3C` textureListRate texture-list rate, `+0x3D` drawCondition draw condition on 0x5EA390 Camera_IsUnderwater (a camera mode [U]; 1 = never drawn by us), `+0x40`
texture (0 → `particle.drm` texture 130, the 0x8AA77C g_ParticleModel model's first frame), `+0x44` textureList texture list, `+0x48` offset,
`+0x4E/+0x50` camera-distance fade band. Mode 1 fades RGB (0x52AE20 Color_ScaleRGB) → drawn additive, mode 2 fades alpha → alpha
[I: D3D states]. Size [O 0x536280 FX_DrawGlow -> 0x49F820 View_ProjectPointToNDC / 0x52B670]: the sprite's NDC half-size is 2 × size × scale / z × 4/3
(x also × 1 / aspect: 0x5C59F0 Display_GetAspectXScale), with no projection term, so a glow keeps its screen size whatever the field of view;
ours draws world half-sizes of size × (8/3) tan(fov y / 2) (1.105 × at 45°). A faded instance (`+0x1B4` fade ≠ 0, not
instance flag 0x400000, glow flag 4 clear) draws its glows at 1 − fade (< 4 / 4096: not drawn) in place of their own
fade in / out.
Commands 0x15/0x1A fade out the instance's glows with id a1 (−1 all), 0x18/0x1B remove them. Glows of transient
owners (shots, characters) with no life last 1 s [I]; positions are fixed at the start (no segment tracking).
Used by: muzzle flashes (`wp_*` `fire`), impact flashes (`bullet_hit` `idle` by material), lamp glows
(`fx_light_bulb_*`), sun glares (`fx_glare_*`), light rays (`fx_lightray_*`), vehicles, Lara's gear.

## Lights (class 6) [O unless marked]

Command 0x11 (a1 index, a2 segment). Record: `+0` kind, `+2` timed life, `+6` segment, `+0xA` rgb, `+0xE` rgb2,
`+0x11 & 1` birth, `+0x12` radius_12 radius, `+0x14` radius2, `+0x16` duration (−1 forever), `+0x18/+0x1A` fade in/out [I],
`+0x20` lightDtpId light DTP id (type, cone, falloff, flicker; `formats::lightFromDtp`). Colour rgb/255 → rgb2 and radius →
radius2 over a timed life [I]. ou-game: endless lights born with placed objects are scene lights with their DTP
falloff; all others (muzzle 300 units / 2 frames, metal impacts 400) use 4 reserved slots (linear falloff, point) [I].
Fixtures switched by clips (`fx_light_chapel_fill` / `fx_light_source_chapel` / `ma_ani_dynamic_light` `on` / `off`
/ `endallfx`, the `fx_torch_med_*` `on` / `off`, `fx_light_krak_ent_*` `light_on` / `light_off`) are anim-graph
objects: their state clips run their events as other script objects' ("Script-object clip events"); a light such a
clip starts or ends rebuilds ou-game's scene lights (`EffectsView::fixtureKey`).

Viewed 2026-10-29 (GL + Vulkan `--rt off`, firefight replay frame 38 as above): the pistol's star flash glow
(texture 557/558, growing over 2 frames) and its warm muzzle light on the rocks. Vulkan with RT on loses the device at
that spawn (also at the parent commit; RenderPerf investigating).

## Screen filters (class 5) [O unless marked]

Command 0xB (a1 index) or the effect map; at birth only records with `+1 & 1` (none in the game data). Record (0x28):
`+0x02` fadeIn fade-in, `+0x04` rgba, `+0x09` id (stop commands), `+0x0A` fadeOut fade-out, `+0x0C` hold (−1 forever), `+0x0E` intensity / 128
intensity, `+0x10` radius, `+0x12` playerMix / 4096 player mix, `+0x14` filterResourceDtpId filter-resource DTP id (plain), `+0x18` screenCentreTerm screen-centre
term, `+0x1C` secondEffect second effect (0x546340 FX_DrawFilterSecondEffect); 30 Hz frames. Prim type 0x85 on the 0xAE4D04 g_FxPrimList list, drawn by 0x548BF0 FX_DrawPrimList → 0x5469A0 FX_DrawScreenFilter:
weight = intensity × fade-in / hold / fade-out × (1 − d² / radius²) when radius ≠ 0, d from mix(camera, player instance
0xE7F094 g_PlayerInstance, player mix) to the owner; `+0x18` ≠ 0 also scales by the owner's projected distance from the screen centre and
an occlusion fade (sun glares). With a resource the weight goes to `0x52C480(resource, w)` → render device vfunc 0x5C
(0x5074E0 cdc::PCRenderDevice::AddScreenFilter), which sums it into the device's effect accumulators; without one a full-screen colour quad (`0x52B860` FX_DrawScreenTintQuad,
mode 1 when alpha = 0x80, else 2). A stop fades an endless filter out from the end of its fade-in (0x52F580 FX_StopPrim type 0x85).

Filter resource (DTP rtype 16, 0x31C0 bytes; also 0x4547D0 Cinematic_ApplyDofFilter's cinematic tables, CINEMATICS.md): each block sums
weight × value (tables + round(t × w), saturating) and is topped up with the identity for what the weights leave below
1 (0x517570 PCColorDOFEffect_FillIdentity / 0x51AE50 PCFinishEffect_FillIdentity). Curves are 9 tables of 256 bytes = a 3×3 matrix: `0x519470` PCFinishEffect_PackCurveTexture packs tables 3c..3c+2 into one
256×1 texture (R, G, B) per input channel c [I which channel].

| block | effect | fields | drawn |
|---|---|---|---|
| +0x0000 | PCColorDOFEffect (sum 0x516E70 PCColorDOFEffect_Accumulate, only with the EnableDepthOfField display setting, off by default [O] (RENDERING.md "ColorDOF"), draw 0x5177E0 cdc::PCColorDOFEffect::EffectDrawable::EffectDrawable) | `+0x130E` enable, `+0x130C` useDepthCurve depth curve, `+0x130D` useSceneMatrix scene matrix, `+0x1300` blur (sum ≤ 4) × device +0x1330 blurScale [U, 1 here], `+0x1304` alpha (≤ 1), `+0x1308` tint RGB, `+0x1310` depthNear / `+0x1314` depthFar depth range (own with `+0x130F` ownDepthRange, else the scene's [U]), `+0x0000` scene matrix, `+0x0900` overlayMatrix overlay matrix, `+0x1200` depthCurve depth curve | scene through the scene matrix; half-size copy through the overlay matrix [I: ours after the blur], blurred, × tint, blended over by alpha (× depth curve over the view distance [I: distance, not z]) |
| +0x1320 | second ColorDOF accumulator | as above | not enabled by the data seen [U] |
| +0x2640 | PCFinishEffect (sum 0x51AAB0 PCFinishEffect_Accumulate, draw 0x51AEF0 cdc::PCFinishEffect::EffectDrawable::Draw) | `+0x909` enable, `+0x900` blur (≤ 4), `+0x904` amount (≤ 2), `+0x90A` useCurves curves, `+0x908` allTables all 9 tables (else the diagonal) | half-size copy blurred (0x519F20 PCRender_MipBlur: down to level ceil(r), back up by 4-tap bilinear steps, the fraction blended), composited by PS `oC0.rgb = M(c) + c · (c.a · a)`, `oC0.a = a` (rendercap10 calls 1565373 / 13365863), blended SRCALPHA/ONE with a = amount × 127.5 / 255: the frame gains a · (M(c) + α_b · a · c), α_b = w² + (1 − w) after a fraction pass blended at w = 1 − round((ceil(r) − r) · 255) / 255 (the 4-tap passes write their vertex alpha), else 1 (ours since 2026-11-20, BUGS OU-REN-010) |
| +0x2F74 | PCFeedbackEffect (sum 0x51A190 PCFeedbackEffect_Accumulate, draw 0x51A530 cdc::PCFeedbackEffect::EffectDrawable::EffectDrawable) | floats amount (<= 1, the previous frame), keep (the scene; the rest of the weight fills it to 1, 0x51A460; 0x51A390 swaps the two into the drawable), blur (<= 4), zoom x / y (<= 4), two angles; `+0x1C` colour, `+0x20` enable | scene x keep, + the (blurred, zoomed / turned) previous frame x colour x amount; ours as well: the post output (before the HUD) is copied at the end of each frame the effect runs into a persistent half-size texture with mips (0x509630 cdc::PCRenderDevice::EndFrame -> 0x51A2E0 PCFeedbackEffect_CopyFrame), the next frame draws it (nothing on the first frame: no copy yet, +0x3D) |
| +0x2F60 | PCNoiseEffect (sum 0x51B110 PCNoiseEffect_Accumulate, draw 0x51B1D0 cdc::PCNoiseEffect::EffectDrawable::EffectDrawable) | `+0` colour, `+4` alpha (<= 255), `+8` cells (<= 255), `+0xC` [U], `+0x10` enable | 10 x 8 quads of a noise texture at random offsets, alpha-blended; ours: hash noise |
| +0x2FA4 | view fog (0x512D60 ViewFog_AddFogBlock, always, also with fullscreen effects off) | `+0` enable, `+4` colour R, G, B, `+8` near, `+0xC` fogFar far, `+0x10` curve (256), `+0x110` heightFogNear/`+0x114` heightFogFar/`+0x118` heightFogCurve height fog near / far / curve | the frame's fog for TRU's shaders (`fx::FogSum`, RENDERING.md "After geometry"); height fog unused |

Material quads [O static: 0x5469A0, 0x546340, 0x53EF30, the materials' pixel programs; Wine: fx_cinematics 22 / 19 over 080]: a filter
record with a material (`+0x1C`) is never a tint (0x5469A0 draws the tint quad only when `+0x34` resource and `+0x4C` material are both 0);
with a non-zero weight (fade × distance × screen term, without the intensity) 0x546340 FX_DrawFilterSecondEffect draws the material as a
full-screen quad (0x53EF30, vertices 0x8A3730: screen (0, 0) has uv (0, 1); vertex colour = record colour, alpha × weight; render device
vfunc 0x58 flags 0x10010040), alpha-blended after the post filters over a copy of the frame, then queues the resource if there is one.
The install has 35 such records (fx_cinematics 24, every Lara outfit's filter 8, adrenaline_tracker 1) with three pixel programs:
4204 (ps 289) the camcorder icon sheet (texture 945), 847 (ps 14) scan lines with colour fringes over the copy (texture 158 tiled
6 × 6), 4211 / 863 (ps 11) a grade of the copy toward 2 × the vertex colour with R / G / B read at small offsets (863: refracted by
normal map 157, no pull to the colour); formulas in `src/render/shaders/screen_overlay.glsl`. Two D3D9 details matter for 847 [O Wine 080
frame 100, rows' high-pass profile fitted to the texture]: its scroll term frac(TimeVectorPS.x / c101.w) · c101.w − c101.w / 2 has c101.w = 0,
which D3D9's 0 × anything = 0 (DXVK's d3d9 float emulation) makes 0, so `cmp` draws 1 − line, not line; and the quad's texcoord is D3D9's
v = 1 − row / height (pixel centres at integer screen positions), half a pixel off the copy reads (vPos · ScreenExtents adds the half texel).
With both, Wine's scan lines and ours line up row for row (profile r 0.98; 080 frame 100 SSIM 0.614 → 0.798). Test `game_cine_scan_lines`. Ours: `fx::FilterDef::material`
(`fx::filterMaterial`: kind by the material's samplers) → `render::ScreenFilter::overlays` → both backends draw them after the post
pass in filter order, copying the frame before each one that reads it [I: the 080 trace shows one copy before the quads], alpha ×
(1 − the screen fade) [I]; MaterialOpacity c98 = 1 [I]. `fx::System` also starts material filters that have neither a resource nor a
tint colour (0x535CC0 FX_StartScreenFilter refuses neither).

0x52C480 ScreenFilter_QueueResource keeps only the first five non-zero weights of a frame (count 0xAE4D74, entries 0xADB694, flushed by 0x52C4C0
ScreenFilter_FlushQueued after FX_DrawEffects): the unit's own filters come first (0x5C78A0), then the running effects' in start order [I];
the cinematic DOF filter (0x4547D0) goes to the device outside the queue.

Ours: `fx::System::screenFilter` sums the running filters (camera, Lara) into `render::ScreenFilter`, the first five non-zero weights
after the caller's queued ones (unit filters), then the caller's direct ones (DOF); the post pass
(`shaders/filter.glsl`, GL + Vulkan) applies the scene matrix, the ColorDOF overlay and the finish bloom; blur level r =
trilinear mip r of a half-size scene copy (GL glGenerateTextureMipmap, Vulkan blit chain). Point sets run class 5 at
birth although no record has the birth bit, centred on the first point [I]; transient owners' endless filters last 1 s
[I]; tints and the `+0x18` sun-glare filters run (below). Survey: 6145 records with a resource (Lara's death / damage clips,
pickups, fire, explosions), 403 tints, 2 screen-centre filters.

The prologue corridor fire's point sets run fx_fire 6702 record 0 (resource 4190: finish blur 4 / amount 2, intensity
0.625, radius 1580 around Lara): the strong amber glow on the walls and Lara in the close capture, nothing in the near /
far captures (Lara > 1580 from every set), as there. Compared 2026-10-29 (`fire_rubble_close.png` vs GL + Vulkan,
`--fov 50`): the walls now glow as in the original; the flames stay smaller than its large white-hot tongues. Flame
defs scale their rate by segment distance / def `+0x164` (3160 here; 0x543F70 FX_StartParticleEmitter → 0x5386F0 FX_EmitterLineRateScale `rate × dist / v`); applied,
the fire is ~5× sparser than the capture. Resolved: 0x53F430 FX_StartPointSets / 0x53F200 FX_StartPointSetInstance build each point set as an instance of the particle object whose segments 1.. are the points (segment 0 at their mean) and run its list as an event sequence (0x535EB0 Fx_StartEventSequence, not a birth), so the factor is the line length / 3160 as applied now (`Emitter::rateScale`); the remaining density difference is not in the rate rule [U].

Tints (no resource, 0x5469A0 FX_DrawScreenFilter -> 0x52B860 FX_DrawScreenTintQuad): the record colour over the screen, added when its alpha is 0x80 (mode 1),
else blended by alpha / 128; faded in / out; intensity and radius do not apply. Sun glares (`+0x18` = s): weight x max(0,
1 - (r / 0.65) / s), r = the owner's distance from the screen centre in half-screens (x / 512, y / 448), x an occlusion
fade moving 0.25 per frame (0x535C50 FX_ScreenFilterOwnerVisible; ours: a collision ray from the camera [I]).

Lara's death / damage filters: every `death_*` clip starts filter 1 at frame 0 (resource 858: fade in 80, hold 61,
out 20 frames, intensity 70 / 128, player mix 1) and filter 2 at frame 20 (black tint `7f000000`, fade in 90, hold 120);
the drowning / shot-under-water deaths use 4 + 5 instead. No hit-reaction clip of Lara's has a filter command (the only
other is `shock_test`, filter 0), so being hit draws no filter from her lists [O]; filter 0 (resource 857, 2 + 8
frames) has no starter found. Viewed `--die 1` in l4_ballcourt at tick 200 (2.3 s into `death_toknee`), GL + Vulkan
alike: a heavily blurred, darkened warm-brown screen; `--fx off` the sharp scene. No Wine capture of a death to compare.

Prologue corridor fire density (l3_main_bedroom vs `screens/fxref`): still sparser than the capture; not re-examined
here, cause [U] (the rate rule above is applied).

## Performance (`ou-game --fx on|off`, `graphics.effects`)

`--fx off` starts no effect (particles, ribbons, lightning, glows, effect lights, screen filters; `fx::System::visuals`
false) and skips the effect draw; instance fades (class 7, pickups vanishing) and the clips' sound records still run.
Measured 2026-10-29: Release, 1920x1080, `--no-vsync --render-hz 60 --frames 1200 --no-overlay --no-audio`, default
Enhanced preset (Vulkan with RT shadows), player start camera, invisible kwin, RX 7900 XTX; ou-game prints the wall time
per frame (ticks + draw) after 30 warm-up frames; mean of 3 runs each (live effect count at the end in brackets):

| Unit | Vulkan on | Vulkan off | GL on | GL off |
|---|---|---|---|---|
| l6_ship_exterior (1249) | 3.00 ms, p95 3.39 | 2.96 ms, p95 3.37 | 3.98 ms, p95 4.17 | 3.85 ms, p95 4.03 |
| l5_valaskjalf (482) | 5.28 ms, p95 5.89 | 5.24 ms, p95 5.81 | 6.82 ms, p95 7.47 | 6.63 ms, p95 7.13 |
| l2_junglehub (2072) | 11.45 ms, p95 12.54 | 11.23 ms, p95 12.33 | 8.15 ms, p95 8.34 (*) | 7.74 ms, p95 7.99 |

(*) runs 1-2; run 3 was 10.66 / p95 15.11 (a stall in that run alone). The effects cost 0.04-0.2 ms on Vulkan and
0.13-0.4 ms on GL ([I] GL is draw-call bound: one draw per effect batch).

## Commands (0x547B40 FX_RunEffectCommand) and classes [O]

Every command type the switch dispatches; "used" = records in object birth / animation lists (survey of every object
DRM, `scratch/cmdsurvey.py`). Classes by GenericFXObject list:

| cmd | target | used | ours |
|---|---|---|---|
| 1 / 2 | 0x536070 FX_CreateGlowPrim / 0x536250 FX_CreateGlowPrimWithByte glow prims from a global colour table | 0 | — |
| 3, 0x1D, 0x20, 4 | particles (0x543F70 FX_StartParticleEmitter) | 32 512 | yes |
| 5, 0x16 | class 1 ribbons (0x545810 FX_CreateRibbon_545810) | 107 (Lara birth, tiger / merc / tentacle clips) | yes ("Ribbons") |
| 6 | class 2 glows | 563 | yes |
| 7 / 8 | 0x52E130 Weather_SetSnow / 0x53AB30 Weather_SetRain (global switches) [U] | 0 | — |
| 9, 0x19 | class 3 lightning / beams (0x537230 FX_StartLightning) | 100 | yes ("Lightning") |
| 0xA, 0xC | class 4 (0x53D100 FX_StartClass4Effect, 0x64 bytes; prim with own segments) [U: blast ring] | 0 (only particle.drm has records) | no |
| 0xB | class 5 screen filters | 369 | yes |
| 0xD | padshock sequence by name 0x481B50 Padshock_StartByName {u16 player-only, char*, f32 rate, f32 scale} | 931 | yes (GAMEPLAY.md "Vibration and camera shake") |
| 0xE / 0xF / 0x10 | pad rumble 0x481CC0 Rumble_SetShock0 / 0x481CF0 Rumble_SetShock1, distance-scaled (0x10) | 175 / 322 / 11 | yes |
| 0x11 | class 6 lights | 73 | yes |
| 0x12, 0x1F | debug print | 35 | — |
| 0x15 / 0x1A, 0x18 / 0x1B | fade / remove prims by id (self, +0x218, 0x5B36F0 INSTANCE_Query, parent) | 467 / 13 | yes (own instance) |
| 0x17 | 0x5B3EC0 INSTANCE_SetDrawGroupVisible instance model switch [I] | 41 | no |
| 0x1C, 0x2F | effect map id -> class 0..8 | 220 (Lara) | yes, classes 0-3, 5, 6, 7 |
| 0x1E | clears 0xAE5144 g_LightningTimer (weather lightning timer, 0x545950 Weather_UpdateRain) | 0 | — |
| 0x21 / 0x22 | instance fade: 0x52C890 INSTANCE_SetFadeOverFrames (to a1 / 255 over a2 frames from the current fade; a3 != 0 the instance at +0x218) / class 7 record a1 (0x52C920 FX_StartInstanceFade; a2 != 0 the +0x218 instance) | 0 / 122 (rewards, keys, chunkdolls, natla_end; none with a2 / a3 != 0) | yes ("Instance fades"; +0x218 targets: no data) |
| 0x23 | 0x52B2C0 FX_BirthChildInstanceAnim: births object list entry a1 as a child instance playing animation a2 (not a fade) | 0 | no |
| 0x25 | class 8 (0x5310A0 FX_StartBurnMap, 0x3C bytes): per-vertex burn map on the instance mesh (instance +0x1B0 burnMap) [I: BurnFX] | 0 (particle.drm records only) | no |
| 0x26 | class 9 (0x5471A0 FX_StartClass9Effect, 0x10 bytes) | 0 (no records) | no |
| 0x27 / 0x28 / 0x29 / 0x2B / 0x2C / 0x2D / 0x2E | 0x531510, 0x531430 FX_SetBurnMapSegmentValue_guess, 0x52B5C0 FX_SetInstanceSegmentByte, 0x52CE90 FX_RemovePrimsByOwner, 0x52CF30 FX_RemovePrimsByType, 0x53B780 FX_LaraSegmentEffect_unk (Lara, x a3), 0x53B650 FX_LaraSegmentEffectReset_unk [U] | 0x2C 18, 0x2D 250 | no |
| 0x32 | event sequence 0x535EB0 Fx_StartEventSequence | 1 | no |
| 0x34 | global float 0xAE3C90 g_FxEasedGlobalFloat eased over a frames (Lara clips; read by the sound code 0x5B?) [U] | 40 | no |

Scripts: the native type `effect` (NtEffect, tru.exe 0x705871) is never referenced by any script in the data (survey of
every unit and object DRM); script objects reach effects only through their animation clips (below).

Decals: tru.exe has none — no decal / footprint / bullet-hole code, RTTI or strings, and no such textures in the data;
impacts are the hit objects' particles, glows and lights. Not implemented by design.

## Ribbons (class 1) [O unless marked]

Record 0x2C: `+0` id, `+1` flags (1 birth, `>> 6` face blend: 1 alpha, else additive [I]), `+4` material (face
`+0xC0`; spears, tentacles, Natla, Amanda), `+8 / +0xA` segments (command a2 / a3 win), `+0xC` kind (1 = chain of
segments, unused), `+0xD` ownerSelect owner select, `+0xE` ribbonLife ribbon life (-1 endless), `+0x10` faceLife face life, `+0x12` startFade start fade (x2,
0x2000 = clear), `+0x14 / +0x18` colours, `+0x1C` subdivision (spline 0x52DA30 Ribbon_SplineInterpolate between frames: not done), `+0x20` texture
texture (0: particle.drm model 0 frame 4 = texture 131), `+0x25 / +0x26` fade in / out frames. 0x539500 Ribbon_Update per frame:
records both segment positions; with the last pair a quad 0x52DBC0 Ribbon_AddFaceQuad (a type-3 particle) whose edges fade from the start
fade to clear over the face life; the colour goes to `+0x18` [I]. Not added while the owner is hidden (flags 0x800 /
+0x18 & 0x4000000).

Ours: `fx::System` ribbons need their owner tracked every tick (`System::track`; ou-game tracks Lara, enemies and script
objects that have ribbons / lightning).

Who starts ribbons (survey of every object's lists, `scratch/cmdsurvey.py` with commands 5 / 0x16 / 0x1C / 0x2F): the
spears' and grenade's `fly` clips (`pr_spear*`, `pr_grenade`: projectile trails; ou-game runs neither projectile's clips
yet), the tentacle hazards' `strike_a / b`, the small spiders' `jump_*`, `natla_end` `poof_out`, and Lara's object list.
The panther / tiger (`cat_panther`, `tiger`: claws, segments 34-30 / 24-28) and merc / poacher (blades 31-41 / 11-21)
have ribbon records, but no list of theirs starts one (their attack clips hold only sound records), so the original
draws no claw or blade trails; viewed in the l4_ballcourt `panther_fight` replay (ticks 46 / 52, GL + Vulkan): none
in ours either. Lara's four arm / leg ribbons (segments 4-6, 11-9, 87-79, 62-54, gold `3c476c7c` to black, additive,
endless, face life 15) are on her object list's events 50 and 80 (with filter 8, a time-scale ease to 0.5 / 1.0 by
command 0x34, stopped by events 51 / 81), not on its birth (event 0). tru.exe runs object-list events only through
0x5BA000 ObjectEvents_RunMatching / 0x5BA0D0 AnimEvents_RunKeyFrameRange / 0x5BA1C0 ObjectEvents_RunWithMatrix (every caller in the binary: events 0 at birth, 9..0xE, 0x2E / 0x2F rain, 0x30, 0x77,
0x78 / 0x79; 0x52B1E0 FX_DispatchEventHandler's handler table holds only 0x77), so events 50 / 51 / 80 / 81 never fire and the original never
shows these ribbons [O]. Ours: only event 0 is a birth, so they do not start either (`FxReal.LaraRibbonsAreOnUnfiredEventsAndVisualsOffStartsNothing`).
The 0x539500 Ribbon_Update gate `+0x18 & 0x4000000` is never set by any code in tru.exe (no OR / write of that bit on instance +0x18).

## Lightning and beams (class 3) [O unless marked]

Record 0xB8 (0x537230 FX_StartLightning -> prim 0x84, update 0x5370C0 Lightning_Update, draw 0x53F8C0 Lightning_Draw -> 0x531770 Lightning_DrawStrip): `+0` kind (0 bolt, 2 colours along
the bolt, 3 beam: colours and widths along), `+1` owner select, `+2` life, `+4` wave phase (-1 random), `+0x10 / +0x16`
start offset / segment, `+0x18 / +0x20` end offset / segment (0x46DA20 Instance_GetHInfoMarkerMatrix: -100 - n = the n-th world-point entry, segment
-1, of the instance's runtime marker list +0x160 markerList, its position at entry +8 [O]; for a weapon that point is the shot's
end [I: the writer is not traced]), `+0x22` steps, `+0x24 / +0x52` core width start / end, `+0x26 / +0x54` glow width, `+0x28` waveAmplitude wave and
`+0x2A` jagAmplitude jag amplitude, `+0x2C..+0x38` core / glow colours start / end, `+0x4C` flags (1 birth, 0xC0 == 0x40 alpha
blend), `+0x4D` id, `+0x56 / +0x58` fade in / out, `+0x64 / +0x68` core / glow textures (0: texture 131), `+0x6C /
+0x6E randomEndOffsetB` random end offsets, `+0xA8 movingSpeed / +0xAA movingLength` moving section (speed per frame, length; handgun tracers 1300 / 1200).
0x531770 Lightning_DrawStrip steps the line, jitters each point across the view (random jag x a sine envelope, wave) every frame and draws
two camera-facing bands; alpha fades below 896 units of view depth.

Ours: `LightningDef`, drawn as quads in the effect pass (hash-random jitter per 30 Hz frame [I: the exe's sine-table
indexing]). Users: weapon tracers (`wp_handgun` / `wp_uzi` / `wp_akrifle` `fire`), Thor's hammer (`wp_thorhammer`
melee / fire, `co_fx_val_hammer`), Valaskjalf door beam (`fx_beam_val_door_unlock`), light shafts (`sa_uo_light_beams`,
`fx_glare_*`, `fx_light_ray_*`), cinematic lightning (`fx_cine_lightning`). Mjolnir as Lara's weapon: GAMEPLAY.md "Mjolnir".

Viewed 2026-10-29 (no original reference: no Wine capture of gunfire or of the door exists): handgun tracers in the
l4_ballcourt `poacher_firefight` replay (tick 38, GL + Vulkan identical): two thin moving sections (bolt 0 blue-white
`2a5480`, 1300 / frame; bolt 1 green `217f07`, 2212 / frame) from the muzzle toward the hit, faint as their 3 -> 15
unit glow widths. Valaskjalf door beams (`fx_beam_val_door_unlock` x 4 in l5_valgrind, uids 7320 / 7324 / 7327 /
7331): they start only from their `fx_on` clip (stopped by `fx_off`; no birth list), which a script plays — that native
is not identified, so in ou-game the beams never appear. Played by hand (`fx_on` at birth, a local test patch) they
draw as four pale blue vertical beams 8000 units tall with a visible seam at each of the 5 steps (width / colour
change per step), GL and Vulkan alike.

## Script-object clip events

ou-game runs the clip events of switches / doors (their pull / open and held idle clips, `World::objectClips`), of
every running uber section clip (one per section instance, in its joint frame; SCRIPTS.md "Section animations") and of
anim-graph objects' state / transition clips (light fixtures, fire 4818, plates), as the characters' (owner = intro
uid).

Clip variants [O 0x43C9C0 AnimInstance_StartClip -> 0x5B26C0]: when an animated instance starts a clip, the clip it leaves runs its
variant-2 records (info 0x800) and the new clip its variant-1 records (0x400), whatever their frame (a request for the
clip already playing runs variant 3, 0xC00); effects, sounds and slot sounds alike. Data: fixtures' `on` / `off`
(`fx_light_chapel_fill` 2 + 2, `fx_torch_med_*` `off` 5), Lara's clip-start sounds (162 clips per outfit), enemies'
and weapons'. Ours (`EffectsView::clipEvents`, `fx::System::runVariant`): Lara, enemies and script objects; a script
object's clip that ends runs its variant 2 then. Variant 3 is not run [I: re-requests are not visible to ou-game].

Frame records [O 0x43CC10 AnimLayer_AdvanceAndFireEvents -> 0x5B26C0]: each advance of a sub-layer whose events are on fires the variant-0 records
of frames in [time before, time after) (layer times in frames × 0.01), so each record fires once per pass; a clip
starts at (start − blend) frames, and the lead before frame 0 fires nothing. Ours (`fx::clipEventSpans`, test
`Fx.ClipEventSpansFireEachFrameOnceFromTheClipStart`): Lara's window counts from `PlayerState::clipStart` on a
(re)start (`clipSerial`). Before this fix a negative start fired the whole clip on its first tick and frame 0 on
every tick of the lead, a legacy start at time 0 fired frame 0 twice, and a same-name restart (chart S431 <-> S432
`ledgeb_right_3` mirror swap) fired the rest of the old pass: 16 Lara sounds per restart, 508 sounds in the chart
replay `maproom_south_run_birth` against 160 after (legacy 47 -> 38) [ours, OU_ANIM_EVENTS=1 logs; no Wine audio capture].

## Instance fades

Class 7 records (`+0x44` recordCount count, `+0x48` records of 0x0C bytes) [O 0x52C920]: `+0x00` fadeFrom / `+0x02` fadeTo s16 fade from / to
(4096 = 1), `+0x04` s16 frames (0: `to` at once), `+0x06` modelIndex model index and `+0x08..+0x0A` model parameters, `+0x0B` flags
flags (0x80: crossfade, below). The record sets instance `+0x1B4` (fade) = from, `+0x1B8` fadeTarget = to, `+0x1BC` fadeRate = (to − from) / frames and
instance flag 0x40000000; 0x5B55D0 INSTANCE_UpdateFade adds `+0x1BC × timeMult` every frame (0.5 per 60 Hz tick) until it passes the
target, and copies the fade to the instances chained from `+0x218` childList. Fade 0 = drawn, 1 = gone [O: rewards fade 0 → 1
when picked up, keys' `fx_fade_in` 1 → 0, natla_end's `poof_in` sets 1 then fades to 0]. Command 0x21 (0x52C890 INSTANCE_SetFadeOverFrames) moves
the fade from its current value to a1 / 255 over a2 frames.

Model crossfades [O 0x52C920 FX_StartInstanceFade / 0x5B55D0 INSTANCE_UpdateFade / 0x5B3EC0]: flag 0x80 stores `+0x1C0` crossfadeModel = 0x80 + model − 1, shows draw group
`model` (clears bit model − 1 of instance `+0x240` drawGroupHideMask2, and of `+0x23C` hiddenDrawGroups on child models) and moves `+0x238` crossfade instead of
`+0x1B4` from → to; at the end a value ≥ 1 hides the group again and `+0x238` returns to 0. Lara's 17 records (every
outfit) are of this kind: groups 10 / 11 / 12 (Thor's gauntlets and belt, GAMEPLAY.md), 0 → 1 or 1 → 0 over 1 / 19 /
49 / 50 frames. Nothing reaches them: no effect map has a class-7 entry and no list of Lara's has command 0x21 /
0x22 (survey of every object; `FxReal.FixtureClipVariantsAndLaraCrossfades`), and the script's gear natives switch
the groups at once (0x5B3DD0 INSTANCE_HideUnhideDrawGroup). Not implemented (unreachable).

Drawing [O 0x5066A0]: a fading instance (opacity = 1 − fade < 1) goes through the translucent pass; opaque materials
(blob mode 0) draw as mode 4 (SRCALPHA / INVSRCALPHA), the others keep their mode; MaterialOpacity (PS c98) = the
opacity; no depth writes. Ours: `FrameOptions::meshOpacity` (RENDERING.md "Instance opacity") with alpha = opacity for
opaque materials and alpha × opacity for the others [I: the opacity PS variant, composite slot 1, is not translated].
The instance's glows fade with it unless their flag 4 is set [O 0x536280 FX_DrawGlow, "Glows"]. Particles do not: neither the
particle draw 0x54AEC0 FX_DrawParticleSprites nor the emitter code reads `+0x1B4` [O].

ou-game (`EffectsView::pickedUp`): a collected reward runs its `pickup` list's variant-1 records (the 0x2401 fade,
0 → 1 over 35 frames = 70 ticks) and is hidden (meshes collapsed, its effects stopped) when the fade ends; rewards
without a fade vanish at once as before. Script objects with fade records in their clips (keys' `obj_store` /
`fx_fade_in`) fade through the same path. Viewed [O] (2026-10-29): l4_pool treasure 5489 half faded at tick 66 (pickup
tick 31) in GL and Vulkan, the floor showing through; the tablet's mean grey 3.4 → 14.8 in both.

## Missing

Classes 4, 8, 9 (above); class 7 model crossfades (unreached) and +0x218 targets (no data); ribbon subdivision;
lightning's exact jitter tables; noise uses a hash, not the device texture;
particles that follow their segment (mode 1), casing meshes, per-enemy hit materials, the line emitters' view-angle
density rule (def `+0x8C / +0x90`, 0x5386F0 FX_EmitterLineRateScale second branch: no data sets it in the fire defs checked).

Fire pair (2026-11-06, l3_main_bedroom corridor, Wine capture `postfx/orig_bed.png`, ours `effectsleft/after_bed_*`):
region |diff| 1.7 (Vulkan) / 1.8 (OpenGL), unchanged by this round (the scene has no glows). The capture's flames on
the rubble and the smoke over the arch are `fx_cine_fire` 4508's `collide` particles (13, 14) from the prologue
cinematic's fireball, which a `--spawn` start skips; ours shows only point set 50002's light, whose floor pool reads
brighter than the capture's (floor 26.9 / 21.7 / 13.5 vs 20.8 / 17.0 / 11.0) [I: one frame of a flickering light;
not re-checked with the cinematic played]. Bloom around the flames: not comparable without them [U].

## Prologue effect inventory (0.63.0, measured 2026-11-21)

User report: many effects, mostly fire, missing in the prologue (chapter 0, burning Croft Manor). Route units:
l3_main_bedroom → l3_bedroom_hall → l3_main_hall (l3_chapel is chapter 3, not on this route).

**Static inventory [O data]** (point sets: unit `+0x120 / +0x124`, "FX point sets" above; object births / clips: "Script-object clip events"):

| unit | point sets | lists (GFX object, defs started) | placed effect objects |
|---|---|---|---|
| l3_main_bedroom | 230 | fx_fire 6702: 6937 ×142 (defs 1, 0, 4, 2, 3, 24, 25, filter 0), 6940 ×26 (21, 23, 19, 20, 22, filter 0), 6938 ×15 (33–36, filter 0), 6935 ×15 (5–11, filter 0), 6939 ×8 (32), 11663 ×7 / 12166 ×6 heat haze (31 / 30), 6936 ×5 (37–40, filter 0); fx_rolling_smoke 6945: 6941 ×4, 12164, 12165 (defs 0, 1) | fx_fire_smoke_man_bedroom_ist 4502–4506 (birth defs 2, 1), fx_cine_fire 4507–4509 (clips only), fx_backdraft 4510 (clip `backdraft`: 9 defs, filters 0, 1, rumble), fx_falling_ash 4511, fx_rolling_smoke 4512, fx_fire 4513 / 4514 (births disabled, info 0x2005; clips = filters only), fx_fire_falling 4515 (birth def 0), ring door 4526 (clips fx_ambient, fx_after) |
| l3_bedroom_hall | 199 | the same fx_fire / heat-haze lists | fx_fire 4356 / 4357, ma_ani_ceiling_collapse 4358 (clip `collapse`: defs 1–5, filter 1 at frame 8, rumble; started by trigger plane 4374, script 11946), ma_ani_foor_collapse 4359 (plane 4375), breakable 4345 |
| l3_main_hall | 258 | the same, plus 11662 (defs 12–18) | fx_falling_ash 4158, fx_rolling_smoke 4159, fx_fire_falling 4161, fx_cinematics 4150 (birth disabled), fx_cine_bullet_hits |

Particle birth event lists [O data]: fx_fire defs 4, 7, 12, 23, 24, 25 (texture 178, alpha-0 carriers) have def `+0x150` =
event-list DTP 6690, 6692, 6693, 6694, 6695, 6696 (24–40-byte lists of GFX 6702): 6690 → def 29, 6692 → 28, 6694 → 26,
6693 → def 27 + filter 2, 6695 → filter 2, 6696 → filter 1. Defs 26–29 are sparks / embers (texture 162, shape 1, emitter
life 4–7 frames, rate 8–14, particle life 45–60 ± 30). Filters 1 / 2: resource 6697 (fire bloom), intensity 8 / 15 of
128, radius 1580, fade 20 / 10, hold 50 / 20 frames. No other prologue effect object has `+0x150` / `+0x152` set (fx_falling_ash,
fx_rolling_smoke, fx_fire_falling, fx_backdraft, fx_cine_fire, fx_fire_smoke_man_bedroom_ist, fx_dust_chunk_fall_*,
ma_ani_ceiling_collapse, ma_ani_foor_collapse, fx_cinematics, fx_cine_bullet_hits checked).

Mechanism [O, decompile + winedbg]: 0x543F70 FX_StartParticleEmitter copies def `+0x14A` mode bits to emitter `+0x134` and the
lists to the particles (particle `+0xEC` birth list, `+0xEE` death list, `+0xF0 / +0xF1` repeat, `+0xF2` mode bits, `+0xD2`
instance object); 0x540B80 Fx_UpdateEmitters (birth, mode 0x400 / 0x10) and 0x543B00 Particle_ProcessList_guess (death 0x1C00 /
0x70, periodic modes 2 / 4) call 0x537E90 Fx_SpawnEmitterInstance: INSTANCE_CreateInstance at the particle (rotation from its
velocity), then 0x535EB0 Fx_StartEventSequence on that list; the sequence prim (update at 0x535E10) runs the list's frame
range per frame via 0x5BA0D0 AnimEvents_RunKeyFrameRange → 0x5B9F70 AnimEvents_DispatchCommand → 0x547B40
FX_RunEffectCommand. winedbg (breakpoint on 0x543F70 with Lara at the corridor end, sessions s3 / s5): 92 of 151 and 18 of
31 starts were def 29 / 28 / 26 with this call chain, the sequence prim's `+0x28` = DTP 6690 / 6692 / 6694, the record =
the list's `part[29]` etc. Ours (agent/PrologueFx13): `ParticleDef::eventModes / birthEvents / deathEvents` read def
`+0x14A / +0x150 / +0x154`; `fx::System::tick` runs mode-1 (birth) and mode-7 (death) lists as a one-shot `play()` at the
particle (owner kept; no instance rotation from the velocity [shortcut]). Periodic modes 2 / 3 / 4 (flag 0x40000 at the key
advance, 0x54BF20) are not run [U]. Test `FxReal.PrologueFireCarriersStartSparksAndFlicker`.

**Particle size keys [O 0x543F70 / 0x540B80 / 0x54C300, Wine pool]**: the pool's `+0x20` is the BASE size (key 0 ± var) and
`+0x24` a scale starting at 1; the drawn half-size is `+0x20 × +0x24` (0x54AEC0: `proj × size × 2 / z × scale`). With def
`+0x88 & 8` (emitter `+0x28` flag 0x40000000) each later key's size ADDS to the previous set size (at least 1), so the
prologue's flames and smoke grow over their life (rolling smoke base 401, keys 395 / 158 / 79 / 32 → scale slope
0.00386 / tick over 102 ticks = 158 / 401, measured). fx_fire defs 0–3, 5–18 and fx_rolling_smoke have it, sparks 26–29
don't. Emitter life def `+0x44` counts 60 Hz ticks (0x538640 Fx_UpdatePrimLifetime subtracts the elapsed ticks, the count
that ages particles), not 30 Hz frames: a spark emitter (rate 10, life 5) sheds 25 sparks; Wine's pools show at most 24 live
per spark emitter. Test `FxReal.PrologueSparkBurstSizeAndRelativeFlameKeys`.

**Runtime comparison** (Wine: new game, cinematic played, god mode, Lara held, `wmem dump` of the pool; ours: `--level
'pc-w\l3_main_bedroom.drm' --spawn` at the same spot, the camera of `ref rec`, 600 frames, `OU_FX_SPRITES` / `OU_FX_STATS`;
tru = ours + (9623.8, 331.0, −2977.4) in this unit). Particles in view within 4000, grouped by colour keys (Wine particle
`+0x6C` first key, `+0xD8` last key, drawn size `+0x20 × +0x24`, `+0x3C` ARGB) and by object / def (ours):

| spot (ours) | effect | tru.exe | ours 0.63.0 | ours now (GL = Vulkan) |
|---|---|---|---|---|
| corridor end c1 (−4221, 1119, 87) | sparks / embers (defs 26–29, texture 162) | 82–89 from 8 emitters, drawn ~7; whole pool 25–173 over 10 dumps (s11, mean 69) | none | 137 drawn, 111 in view; 85–263 in view over frames 480–720 |
| c1 | fire flicker filters 1 / 2 | started by the carriers of lists 6937 / 6935 / 6940 | none | started |
| c1 | flames (fx_fire defs 0–3, 5–11, keys c8c8c8 / ffffff) | drawn median 131–141 / 155–175 | def 1 median 28, def 2 68 | def 1 144, def 2 222, def 3 136 |
| stair (−8141, −7553, 1773) | rolling smoke (6945 def 0, keys 161617 → 0a0a0a) | ~105, drawn median 298–320 | 137, median 66 | 131, median 278 |
| stair | pillar flames (l3_bedroom_hall lists 6936 / 6938, defs 33–40) | ~60 in the pool on the hall's door-side columns, hidden behind them (Wine `wmem emitters`: every set live) | drawn, bright | none in front of the columns: points with w = 0 now get the hall's offset (OU-REN-016 fixed) |
| stair | sparks (defs 26–29) | 78 in view (82 in the pool, s2) | none | 144 in view, 302 drawn (before tied lists 239 / 883; OU-REN-019) |
| bed floor (−9069, −9735, 1592) | sparks / flames | sparks 419 in view; point-set flames 825 | none / small | sparks 240 in view, 432 drawn (tru 437 / 486; before tied lists 382 / 1457); flames, smoke, haze, ash present |
| rubble strip (−8458, −10579, 1676) | sparks / door smoke | sparks 22; ma_uo_bedroom_door smoke (alpha ≤ 24) ~130 | none | sparks 189 in view, 322 drawn (tru 24 / 55; before tied lists 584 / 1079; OU-REN-019); door smoke 66, alpha ≤ 25 |
| stair | heat haze (def 31), ash (fx_falling_ash), lit smoke colour | size 382, ash 20 | 414, ash 18 | 401, ash 18: match |

Pictures: Wine `PrologueFx13-wine/ref/s2/{start,c1,stair}.png` against ours GL / Vulkan `tmp-PrologueFx13/pair_<spot>.png`
(work folder, not in git); the Wine shots of the bed floor and strip are stale frames of the stair (the window did not
redraw), so those two spots are compared by the pool only. Rubble flames at the corridor end (OU-REN-018): tru.exe draws
them with the soft-sprite material (rendercap10 bedroom D3D9 call 19974139: ps `0x1cd060f8`, c98 = 1, c100 = (2, 0, −0.01),
SRCALPHA / ONE), the same math as ours; a Wine series (s10, 8 shots) stays bright (grey 88–90 in the crop) while ours
pulses between grey 62 and 93 frame to frame (frames 480–720), so the faint first shot was a low frame of that pulse. Not the
flame count (tru 39–48 flames in view over 10 pool dumps, s11; ours 67–83 over 9 frames, both steady, alpha sums steady) nor
the screen filters (tru 392–402 live class-5 filters at the four spots and 392–395 over the s11 dumps; ours 390–400; ours'
summed weights were saturated every frame before the five-entry queue: blur 8.1 → 4, bloom amount 4.1 → 2). With `--fx off` ours still alternates grey
32.3 / 27.7 every 30 frames: the unit's flickering lights (DTP `+0x41C` curves, 0x50A500), which the bloom amplifies. tru.exe
pulses the same way (Wine s12, memory reads of all 32 cdc::PCRenderLight objects at the corridor end): every light's clock offset
`+0xF0` is 0, every flicker rate is 1 per second with the curve 0.667–1.0, and the clock is the device's millisecond counter
(0x509190 `+0xFA4C`, round(dt · 1000) per frame, 0x506F10), so all its torches dim and brighten together once a second as ours
do. The earlier Wine shots that looked steady were stale (3 distinct frames of 8). Not a bug.

**Particle lists tied to their particle** [O]: 0x537E90 Fx_SpawnEmitterInstance runs a birth / death list on a new instance
at the particle; def `+0x14A` bits 5–6 (birth) / 12–13 (death) (0x543F70 → emitter `+0x134` → particle `+0xF2` bits 13–14 /
7–8) say how: 1 the particle dies at once, 2 / 3 the instance is the particle's (`+0x2C & 2`, `+0xF4`; one at a time): it
follows the particle (0x543B00 → 0x5CAC30), is killed when the particle is freed (0x52CAD0 FX_FreePrim sets instance
`+0x14 & 0x20`), and the particle dies once the instance is gone. The fire carriers (defs 4 / 7 / 12 / 23, `+0x14A` 0x41,
life 3 frames) carry `+0xF2` 0x4400 and an instance each in the Wine pool (s2); their spark emitters (defs 26–29, 5–7 ticks)
start the sparks, which outlive the carrier (s11: 173 sparks in the pool with no carrier alive).

**Emitters out of view** [O 0x540B80]: Fx_UpdateEmitters emits nothing for an emitter whose instance was not seen:
instance flags `+0x14 & 0x800` skip; an instance with a drawable (emitter `+0x24 & 0x20000`) needs its drawn-last-frame flag
`+0x14 & 0x200` (set by 0x5BBA90 cdc::InstanceDrawable::Draw / 0x5B41C0, cleared every frame by 0x5C0380), others
0x5EA3D0 Camera_IsSphereInViewFrustum (instance `+0x20`, radius `+0xB0`; point sets: record `+0x54`, 0 in the prologue,
0x53F200); emitter `+0x28 & 0x80` (def `+0x04 & 4`, shape 9, 0x543F70) bypasses it. Wine `wmem emitters` (s7) finds the drawn
flag on 425 of the 434 point-set instances and on the fire objects 4502–4515 also outside the view, so ours gates only the
instances tied to carriers: their spark emitters (census rate `+0x34` 5 / 6, `+0x28` 0x86000000 without the 0x80 bypass) carry
`+0x24 & 0x20000`, and the drawn flag was set on 3 of the 6 in view and on none of the 11 out of view (s7, four spots).
Ours: `fx::System::view` (the tick camera, set by ou-game), the instance position, radius 0 [I]; a burst out of view stops.
Sparks alive in the whole pool (tru.exe) / in ours (`FxReal` average over 333 samples 18 ticks apart, both units' point sets,
the spot's camera): corridor end 69 (s11, mean of 10 dumps) / 132, stair 82 (s2, one dump) / 371, bed floor 486 / 458,
strip 55 / 444. Before tied lists and the ungated point sets, the corridor end's one frame went 101 → 137 because carriers of
sets whose centre is off screen now emit (tru.exe: those sets carry the drawn flag). The rest is tru.exe leaving in-view tied
instances undrawn (3 of 6) [U]: the scene's cell / portal culling (cdc::SceneCellGroup cells with their BSP and the
cdc::ScenePortal links inside a unit, LEVELS.md "[U] cell BSP and portals"; the instance drawable's cell), which ours lacks.
Not the instance pool: tru's 768-slot pool (0xDBC6D0, stride 0x2F0, 0x5BEB20 INSTANCE_PopFreeInstance)
held 429–454 instances at every prologue spot with the free list never empty (Wine s9), so 0x537E90's spark-emitter
instances never fail. fx_fire carriers (defs 4 / 7 / 12 / 23, texture 178) start the spark defs 29 / 28 / 27 / 26 at birth.
At the s2 captures no fx_cine_fire particle is alive (pool census), so the rubble flames in tru.exe after the opening
cinematic are point-set flames + sparks; "Fire pair" above (cinematic `collide` particles) holds only right after the fireball.
Not measured: l3_bedroom_hall, l3_main_hall and the hall collapse (4358 / 4359): a `ref tpv` teleport into another unit
leaves Lara outside the world in tru.exe (orange void); these need one `wmem goto` session per unit.
Tools: `OU_FX_STATS=T1,T2,...` (ou-game: per tick T the live effects per owner / object / kind / def,
`fx::System::inventory`), `OU_FX_SPRITES=N:path` (the N-th particle build's drawn sprites), `wmem fx` / `wmem emitters` / `wmem dump` (tools/wine-ref).

## Weather [O unless marked]

Code: `src/fx/Weather.*` (`fx::Weather`, `fx::WeatherDef`), `ou-game` `EffectsView::weatherTick`. Tests
`Fx.WeatherRainFillsFallsAndFlashes`, `Fx.WeatherSnowFlakesFillTheView`, `FxReal.WeatherObjectAndRainMap`,
`FxReal.WeatherEmittersFromData`, `Physics.SegmentQueriesStopUnderCover`.

tru.exe's weather (0x546FC0 Weather_Process each frame, after the prims) is a legacy system beside the GenericFXObject effects:
- Amounts come from scripts: `globaleffect` 11 Rain(%) (0x4A4FC0 GlobalEffect_SetRain -> 0x53AB30 Weather_SetRain, 0xAE4D84 g_WeatherRainAmount = % x 1024 / 100), 8
  Snow(%) (0x4A4F90 GlobalEffect_SetSnow -> 0x52E130 Weather_SetSnow, 0xAE4D80 g_WeatherSnowAmount; each clears the other), 12 Lightning(min s, max s) (0x4A4FD0 GlobalEffect_SetLightning -> 0x52E080 Weather_SetLightningInterval;
  default 20 / 30 s, 0x539A60 Weather_Reset). Command types 7 / 8 of 0x547B40 FX_RunEffectCommand call the same setters (no data uses them). Under Wine
  l4_ballcourt runs rain 40 % (0x199) with 509 of the 512 drops alive; `script::Runtime::weather` keeps the values
  (saved). Every level load resets them (0x5DDED0 GAMELOOP_ResetAndLoadLevel / 0x5DE480 GAMELOOP_LevelLoadWait / 0x5D5680 MAIN_State7_ResetEffectsAndReload -> 0x53CAF0 FX_ResetEffectsSystem -> 0x539A60 Weather_Reset: rain, snow 0, the
  pool cleared, lightning 600 / 900 frames) and the new level's scripts set their own: under Wine the prologue
  bedroom reads rain 0xCC (l3_mansion_exterior_afterburn's Rain 20) and a `wmem goto` away reads 0 (2026-11-21). Ours:
  `script::Runtime::resetWeather` from `World::enterUnit`, `fx::Weather::clear` on `World::levelLoads` (before, the
  prologue's rain carried into every later chapter). No script sets snow in the snow units: `ou-game` logs every
  script weather change, and l5_startsnow / l5_valaskjalf / l7_thin_ice / l7_himalaya_end and the chapter 5 / 7 starts
  log none (2026-11-21); the snow there is the placed `fx_snow_*` particle objects (below).
- The weather object: Level+0x70 renderSettings DTP +0x290 weatherObjectId (objectlist id; l4_ballcourt / temple / templepath / trailstart
  `rainfx_mex`, l6_ship_upper_hallway `rainfx`), else the always-loaded `rainfx` (0x8AA774 g_RainFxObject, the 0x8AA768 g_WeatherObjectNameTable name table).
  Its ObjectBase +0xC8 data block (Object +0x5C at run time) is `fx::WeatherDef`: +0x00 sheetTextures three sheet textures (3711 /
  757 / 3712: 256x256 DXT1 tiles of white streaks on black), +0x0C..+0x18 rain levels of the tiers (0, 0.2167, 0.6067,
  1), +0x20 minHalfWidth min half-width 160, +0x24 width 256, +0x28 streakLength streak length 10, +0x2C nearDist near 448, +0x30 farDist far 6000, +0x34 wind
  3, +0x38 colour0 / +0x3C colour1 colours 0x141414, +0x40 farColour far colour 0x101010, +0x44 alpha 0x80, +0x48 flags (1 cross-fade, 2
  lightning), +0x4C lightColour light colour, +0x50 lightDtp light DTP 4214, +0x54 lightRadius radius 100000, +0x64 lightPlacement0 / +0x68 lightPlacement1 light placement [I].
- Drops (0x545950 Weather_UpdateRain, pool 0xAD7E00 g_WeatherDropPool, 28 bytes): refilled to 512 at up to 32 a frame at screen y 5 of the 512 x 448
  virtual screen (0x539C00 Weather_ScreenToWorld: x' = (sx - 256) / ((4/3) / aspect) x d tan(fov/2) / 192, y' = (sy - 224) x the same, along
  the camera's right / down / forward), depth `rand & 0x1FFF` scaled down when the camera pitches past +-1500 / 4096
  rad (looking down also widens x). A drop starts only above the unit's precipitation height map (Level+0x54 precipitationHeightMap,
  tru.exe's frame = unit frame - Level+0x80 origin; the max over the loaded units, 0x5C32C0 Level_GetPrecipitationHeight) and a water surface below it
  (0x5C8F50 Weather_FindWaterSurfaceZ), else retries once anywhere in view. Velocity z (-14 - rand & 3) x 8 / 3 per 60 Hz frame (x depth / 4096
  beyond 4096), x / y = the unit wind x +0x34 (0x53C9F0 Wind_GetAtPoint), life 30 + depth x 45 / 8000 frames; it ends at the map
  height (0x52DFA0 Weather_UpdateRainDrops).
- Drawn (0x5346A0 Weather_DrawRainDrops, from the effect draw 0x548CF0 FX_DrawEffects unless 0x5EA390 Camera_IsUnderwater): each drop a quad from its head to head - velocity
  x 10 + the camera's motion, in tru.exe's scaled view space (x x (4/3)/aspect, y x 7/6 [I: one 16:9 sample]), half
  width max(256 x 512 / head depth, 160) across the (dy, dx) of the streak, one of four UV flips (rand & 3); only
  where the tail is deeper than 448. The rain level picks two tier textures: drops below a split index (slot order)
  take the denser one, the split = (1 - (level - lo) / (hi - lo)) x live drops; flag 1 or the lightest tier: half and
  half, cross-faded by alpha. Colour 0x80141414 | far colour x depth / 6000. Ours: additive FxBatches (tex x colour x 2)
  [I: the device flags 0x611045 are not decoded; the black tiles need additive]; drawn unless the Enhanced weather
  layer shows the unit's rain / snow.
- Splashes (0x53A860 Weather_SpawnRainSplashes): (ramp x level x 10) >> 22 a frame (3 at 40 %): a vertical screen line at depth 512..4607 meets
  the height map, a segment +-128 there finds the surface; the weather object's event 0x2E runs on Lara at the hit,
  filtered by its material (rainfx_mex: particles 0 and 2, 1 on material 2, and a sound); half as many behind the
  camera run event 0x2F (sounds only). Ours: `fx::System::runEvent`. The segment (0x4935F0 Collision_CastSegment, flags 0x10003) is the only
  geometry query of tru.exe's weather; ours casts it with Jolt (`physics::Scene::castSegments`: TransformedShape::CastRay
  on face-indexed copies of the physics scene's terrain and collider mesh shapes, faces filtered by
  `collision::queryable(kSolidMask)` like `CollisionMesh::raycast`; no body is added) [I: Jolt as the backend; the
  0x10003 class is not decoded beyond terrain + level solids]. A few segments a frame: well under the 0.01 ms
  resolution of the tick timings.
- Snow (0x539EF0 Weather_SpawnSnowFlakes spawn, 0x539CD0 Weather_UpdateSnowFlakes fall, 0x534DF0 Weather_DrawSnowFlakes draw), in the same 28-byte pool as the drops (they share its 512
  records): up to snow / 2 flakes (512 at 100 %), at most 20 + |yaw change| x 2048 (<= 50) new a frame; a flake starts
  at screen y 5 (anywhere while the camera turns faster than 16 / 4096 rad a frame), x `rand & 0x1FF`, 1024 .. 13311
  deep (0x539C00 Weather_ScreenToWorld; 0x401910 Vehicle::ReturnOne, its y divisor, returns 1), falls 14 .. 17 units a 60 Hz frame for 300 frames with a sway
  phase (+0x10) walking by `rand & 63` - fall / 2 and drawn at x + cos(phase) / 128, y - cos(phase) / 128 (0x52EF50 Math_Cos12:
  cos x 4096), its two twinkle bytes (+0x18 twinkle0 / +0x19 twinkle1, one 127 .. 253, the other 0) stepping by 8. The draw keeps a
  flake only within +-1.1 of the projected view and 1024 .. 12288 deep and otherwise sets z = ground, so the next fall
  restarts it at a random point of the view (0x52DF00 Weather_RandomFlakeViewPoint): the pool always fills the view. A glow-texture quad
  (particle.drm model 0 frame 3), half size 12 x proj / depth + 0.5 virtual pixels (<= 2.5), x / y scaled by the
  twinkle bytes' triangle wave / 128 (>= 16, more nearer than 1536), grey 0x40, alpha 0x80, faded in over 8 frames.
  Coordinates are kept as s16 in tru.exe's frame (ftol + movsx), so they wrap beyond +-32768. tru.exe calls the
  height map 0x5C32C0 Level_GetPrecipitationHeight at every start but drops its result (asm 0x539E18, 0x53A0AE, 0x53A159: the x87 compare reads the
  point's own z): flakes only need z > -29968 there and fall through roofs; the camera's z >= -29872 turns 80 % of
  the flakes started nearer than 1536 into "drift" flakes with screen coordinates, which 0x534DF0 Weather_DrawSnowFlakes draws unprojected,
  so they never show and only hold records. Ours: `fx::Weather::setSnow` and the flake pool, 1:1 [I: 0x49F730 Camera_ProjectPoint_49F730's
  projection taken through the rain sheets' view space (y x 7/6); additive like the drops].
- Placed snow / rain emitters (`fx_snow_*`, `fx_rain_*`, `rainfx*` particle defs) do not collide with the level in
  tru.exe: the particle update (0x54D810 JobHarness_fxParticleUpdate::Run -> 0x54C300 Particle_Update) clips a particle only at a floor height found at its birth
  (particle +0xBC floorHeight, flag 0x4000000: a water instance's surface from the 0x5C3FA0 Collision_RayQueryInstances rays down 3160 / 12642 / 25284,
  0x540B80 Fx_UpdateEmitters), and kills it inside / outside instance-relative boxes (flags 0x4020, +0x8C killBox). The emitter flags for
  rain-driven rates (def +0x88 flags_88 & 0x80: rate lerped by the rain %, stopped without rain) and for open-sky emission
  (def +0x89 flags89 & 2: only while the height map at the instance is not above it) exist in 0x540B80 Fx_UpdateEmitters but no particle
  definition in the data sets either (survey of every object, 2026-11-21) [O]. l5_startsnow's snow is its 17
  `fx_snow_blizzard_arc_startsnow_ist` intros (`FxReal.WeatherEmittersFromData`): veils of speckle sheets (defs 1 / 3:
  textures 349 / 165 alpha-blended, key blend 1 [O 0x52AE60]; 146 / 150 additive) blown 79 units a 30 Hz frame along
  the emitter's +y through its segment -3 frame (yaw -2.6 rad), plus faint texture-145 dots within 4741. At the
  snowlight camera ours draws about 277 speckle sheets and 95 additive dot sheets in view after 400 ticks. Live
  tru.exe pool at the same spot (particle pool `*(0xAD7D08)`, 4096 × 0x130: +0x10 position, +0x20 size, +0x38
  texture, +0x3C ARGB, +0x112 owner; Wine 2026-11-21): ~1460 snow particles, 349 / 165 ~510 / ~530 with median size
  ~315 and alpha up to 0x4F, 146 / 150 ~170 each (alpha up to 0x31), 145 ~85 (size 63) [O]: the counts, sizes and
  alphas match ours. The sheets' textures are white with the dots in alpha only (349: 5 % of texels above alpha 32,
  peak 115; 165: 4.6 %, peak 232; 146 / 150: 0.3 %). Their PCD9 flags are address modes, not a filter (TEXTURES.md:
  0 = clamp for 349 / 165 / 145, 3 = wrap for 146 / 150); the filter is the BestTextureFilter setting for every
  texture (2 = trilinear in the capture prefix). Speck shape matches: the mean peak profile has 0.35 of the peak at
  ±1 px in tru.exe and 0.29 / 0.31 in ours (trilinear); point sampling would give 0.15. Speck counts per 10 000 px
  (local maxima of a 9-px high-pass above 4 / 8 / 12 / 16 / 24) over the far ice wall at the snowlight camera:
  `orig_snow.png` 224 / 140 / 77 / 41 / 12, ours 210 / 122 / 73 / 42 / 13, ours without effects 186 / 103 / 65 /
  40 / 12 [O measured]: the remaining gap is the faint specks (up to −13 % above 8) [U: no cause found in counts,
  sizes, alphas, blend, filter or addressing]. The 2026-11-21 capture at the Wine-pinned camera
  (`weather/wine/cap4/shot2.png`) shows far more specks, but over the black, fogless background of a partly streamed
  l5_startsnow, so it does not compare with a loaded, fogged scene. Under Wine the chapter-5 start plays the
  l5_startsnow intro into l5_valgrind_tunnel with script snow and rain both 0 (2026-11-21).
- Lightning (0x545950 Weather_UpdateRain -> 0x53A650 Weather_LightningFarLight, 0x53A550 Weather_UpdateLightningFlicker): every min..max seconds a flash of one of six patterns (0x8A3804 kLightningFlickerIntensities
  intensities / 4096 per 30 Hz frame; 2-4 twice, 5 reversed, 6 short) on a light of the +0x4C colour and +0x54
  radius, and the object's event 0x30 there (particles 3 and 6, bolt 0, screen filter 1, thunder). Ours: the light
  takes the first effect-light slot; it stands flashDistance ahead of the camera and flashHeight above it [I: the
  0x4532A0 Vector4_SetXYZ placement from the camera's angles is not decoded].
- Rain starting from none (0x53AB30 Weather_SetRain) runs event 0x2E on every instance (0x5BA000 ObjectEvents_RunMatching): only rainfx / rainfx_mex have such
  records (3 effects and a sound), and only l6_ship_exterior places one (rainfx 7719); ours runs them on placed
  instances (`EffectsView::rainIntros`, `fx::Weather::started`).
- The rain sound bus 0x583D30 Music_SetVariable(2, x) is music variable 2 (AUDIO.md §5.3): 0 when rain stops or snow starts, 1 when
  it starts, then every rain / snow frame unit flag 2 (Level+0x2C unitFlags, 0x545950 Weather_UpdateRain / 0x539EF0 Weather_SpawnSnowFlakes). No unit sets the flag (all
  82 read 0) and no `.mus` reads variable 2: in retail it stays 0. Ours writes it from `Weather::musicVar`.
- Unit flag 0x20000 (Level+0x2C, also none set): drops start rand % 18000 deep and fall faster only beyond 8192
  (× depth / 8192). Ours: `Weather::World::unitFlags`.
- Not done: the other two callers of the reset (0x5D5680 MAIN_State7_ResetEffectsAndReload, main state 7; 0x5DE480 GAMELOOP_LevelLoadWait, a load wait) [I: whether either is
  a save load]; ours restores a save's own amounts (saved since 0.30).

Same-camera pair l4_ballcourt (Wine capture `orig_bc.png`, 1280x720, `postfx/cmp.py`): region |diff| 8.8 -> 8.2
(Vulkan), 7.9 (OpenGL); the streak sheets now show as in the capture.

## Validation

The FX readers (`src/fx/Fx.cpp`) are deliberately lenient: an out-of-range scalar read yields 0, arrays are clipped to
their section, and a particle definition past its section is skipped with a warning ("particle definition k past the
end of its section"); a point-set list past its section is warned too. `parseObjectFx` returns nullopt when the DRM has
no object section (or < 12 bytes) or neither an event list, a generic-FX DTP nor clips; `parseEffectList` returns
nullopt for a missing list / generic DTP. Any exception while loading an object's effects (including physics segment
errors) becomes a warning and the object has no effects.

| Check | Enforced by |
|---|---|
| every `fx*` object in objectlist.txt parses **without warnings** | `FxReal.EveryFxObjectParses` |
| definitions, births, markers, glows, lights, filters, material particles, point sets on real data | `FxReal.TorchDefinitionsAndBirthEffects`, `MarkerSegmentsResolve`, `GlowsAndEffectLights`, `PrologueFireScreenFilter`, `MaterialParticlesAndUnitPointSets`, `BulletHitPicksParticlesBySurfaceMaterial` |
| key interpolation, deterministic simulation (synthetic) | `Fx.ParsesKeysAndInterpolatesMiddleColour`, `Fx.BirthSkipsDisabledEventsAndSimulatesDeterministically` and the other `Fx.*` |
| nullopt without an object section, for one under 12 bytes, without DTP references or with absent DTPs (synthetic) | `Fx.ObjectFxRejectsMissingOrShortObjects` |

Gap (by design): the lenient zero-read path hides truncation inside an object; only the no-warning survey above would
notice a malformed one.
