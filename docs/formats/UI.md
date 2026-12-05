# UI art: game font (DTP 46), front-end atlas, PDA art, cdc RAW images

Code: `src/ui/Art.{hpp,cpp}` (`ui::parseFont`, `ui::loadArt`, `ui::loadRaw`, `ui::loadSonarMap`, `ui::loadRewards`,
`ui::decodeUtf8`), text layout in `src/ui/Ui.cpp` (`ui::Canvas::fontWidth`), HUD in `src/ui/Hud.cpp`. Screen layouts,
text scales and the prompt glyphs: [GAMEPLAY.md "Progression … menus"](../GAMEPLAY.md) (the "Menus" paragraphs).
Containers: [CONTAINERS.md](CONTAINERS.md) (bigfile, CDRM, DRM v19, relocations). Texture sections: [TEXTURES.md](TEXTURES.md).

Labels: **[O]** observed in the GOG 1.1 data or in our tru.exe 1.1.0.0 decompile (`decomp_all.c`, VAs below), **[I]**
inference, **[U]** unknown. Data facts marked [O-probe] come from the read-only probe
`openunderworld-work/w2/FormatDocs/uiprobe.py` (2026-11-16; parses patch.000 + bigfile with the CONTAINERS.md layouts).

**Endianness:** little-endian throughout (x86 PC data; every multi-byte field below is LE) [O].

## 1. Where the data lives

| Asset | Container | Content | Evidence |
|---|---|---|---|
| `pc-w\generalbank.drm` | CDRM-wrapped DRM v19; the **patch.000** copy overrides bigfile.000 (CONTAINERS.md §2) | 1 261 sections: 627 DTP, 398 script, 118 wave, **117 textures (ids 1..117)**, 1 object. DTP 46 = the game font | [O-probe] |
| `pc-w\g_pda.drm` | CDRM DRM v19 (also patched) | PDA picture windows / tab bars / frame icons / first-aid picture: textures **680..706** (27 sections, ids clear of generalbank's) | [O-probe] |
| `pc-w\g_binoculars.drm` | CDRM DRM v19 | texture 649 (1024 × 512), the field camera viewfinder (`ui::kViewfinder`) | [O] `MenusReal`/HUD use |
| `pc-w\image\<name>.raw` | bare bigfile record (no CDRM), magic `!WAR` | full-screen images: loading screens, PDA bezel, EXTRAS concept art | [O] 270 records [O-probe]; path built by tru.exe 0x4779F0 LOAD_BuildImagePath `"%simage\\%s.raw"` |
| `pc-w\<unit>_map.drm` | DRM v19 whose first section is PDA_MAP (type 13) | PDA sonar map (§6) | [O] |

## 2. Font DTP (generalbank.drm DTP section id 46)

Section header: type 7 (DTPDATA), `resourceType` 11, data size 2 507 bytes [O-probe]. Relocations: one internal
pointer (+0x10 → +0x30) and two resource16 relocations at +0x00 and +0x04, both of section type 5 (texture) [O-probe].

### 2.1 Header (0x30 bytes before the glyph table)

| off | type | field | generalbank value | tru.exe use (0x475260 Font_Init font init, confidence) |
|---|---|---|---|---|
| 0x00 | u32 | texture (resource16 → texture section id) | 109 (1024 × 256 A8R8G8B8) | `*font+0x04`; width/height via its vtable +0x1C/+0x20 → reciprocal texel size at +0x08 invTexWidth/+0x0C invTexHeight [O] |
| 0x04 | u32 | texture2 (resource16 → texture section id) | 110 (512 × 256 DXT5) | `+0x10`, reciprocals at +0x14 invTex2Width/+0x18 invTex2Height [O] |
| 0x08 | u32 | cell height in texels | 46 | glyph quad height [I from the draw path; ours uses it as the cell top] |
| 0x0C | u32 | glyph count | 205 | binary-search bound `count × 12` in 0x475260 Font_Init / 0x475350 Font_FindGlyph [O] |
| 0x10 | ptr | glyph table (internal relocation; raw value `0xBEEBBEEB` before relocation) | → +0x30 | font `+0x20` glyphTable [O] |
| 0x14 | i16 | spacing (added to every glyph width) | 4 | `Font_GetTextWidth` 0x4758C0 reads DTP+0x14 [O] |
| 0x16 | i16 | [U] | 0 | no reader found [U] |
| 0x18 | f32 | scaleX | 0.5 | copied to font `+0x424`, multiplies every advance [O] |
| 0x1C | f32 | scaleY | 0.5 | copied to font `+0x428` [O]; vertical use [I] |
| 0x20 | u8[16] | [U] | `00 00 26 00` then 12 zero bytes | not read by 0x475260 Font_Init [O]; meaning [U] |

### 2.2 Glyph record (12 bytes, `count` records, sorted by code)

| off | type | field | observed |
|---|---|---|---|
| 0x00 | u32 | code point (Unicode; U+1800..U+18FF = private controller/button glyphs) | 0x20..0x221E [O-probe] |
| 0x04 | u8 | width in texels (advance before spacing/scale) | `'A'` = 29 (`MenusReal.ArtAndFontMetrics`) |
| 0x05 | u8 | [U] | 0 in all 205 [O-probe] |
| 0x06 | u16 | x of the cell in its texture | `'A'` = 1 |
| 0x08 | u16 | y of the cell | |
| 0x0A | u8 | [U] | 0xFF in all 205 [O-probe] |
| 0x0B | u8 | [U] pad; **the last record's byte is not stored** (the section ends at +0x9CB, table end +0x9CC) | 0 in the 204 stored [O-probe] |

- Indexing [O]: the table is sorted ascending by code with no duplicates (205/205 [O-probe]); tru.exe binary-searches it
  (0x4751E0 Font_GlyphLowerBound, a lower-bound over 12-byte records with comparator 0x4F1BA0 [I: compares the leading u32]).
  0x475260 Font_Init pre-resolves codes 0..0xFF into a 256-entry cache at font `+0x24` glyphCache; 0x475350 Font_FindGlyph maps 0xA0 to the cached space,
  uses the cache below 0x100 and the binary search above, and when the found record's code differs it sets font
  byte `+0x00` missingGlyphSeen (a "missing glyph seen" flag) and returns U+18AF, else the first record [O].
- Counts [O-probe]: 161 codes below 0x100, 39 in U+1800..U+18FF, U+18AF present, U+00A0 absent (the remap above
  covers it).
- Texture choice [O ours, I mapping]: codes U+1800..U+18FF are cut from texture2 (110), every other code from texture
  (109) (`Glyph::second`); the tru.exe draw path that picks the texture (0x4759B0 Font_ExtendTextBounds family) was not traced field by field.

### 2.3 Runtime interpretation

- Advance per glyph [O 0x4758C0 Font_GetTextWidth / 0x475960]: `(spacing + width) × textScale(0x9CE6B8) × scaleX − 1`, summed over the
  decoded string; codes 1, 2 and 0x1B are control codes with no advance (0x1B toggles the key highlight,
  GAMEPLAY.md). Strings are UTF-8 decoded by 0x597BF0 Utf8_GetSequenceLength / 0x597C40 Utf8_DecodeCodepoint; ours: `ui::decodeUtf8` (invalid bytes → U+FFFD).
- Ours: `ui::Font::find` (0xA0 → space, missing → U+18AF, then nullptr), `ui::Canvas::fontWidth`; menu text scale
  0.625 × the font's 0.5, half-texel inset (GAMEPLAY.md "Menus").

## 3. Front-end atlas (`ui::loadArt`, ours)

Not an on-disk format: the loader packs every texture section of generalbank.drm (ids 1..117: 59 DXT5, 55 A8R8G8B8,
3 DXT1 [O-probe]), g_pda.drm 680..706 and g_binoculars.drm 649 (both optional) into one RGBA8 atlas, 2 048 texels wide,
shelf-packed tallest first, each texture with a 2-texel repeated-edge gutter so bilinear taps never cross textures.
`Art::textures` maps the **texture section id** to its normalised atlas rect; ids do not overlap across the three DRMs
(generalbank 1..117, binoculars 649, PDA 680..706 [O-probe]). Cube maps and textures without mips are skipped. The atlas
is `render::FrameOptions::uiImages[0]`. HUD / menu code addresses art by these ids (e.g. 17 is 1 024 wide).

g_pda 680..706 [O-probe]: 680..695 512 × 256 DXT5 (picture windows: 680 + chapter for AREA INFO, 688 sonar, 689
weapons, 690 inventory, GAMEPLAY.md "PDA"), 696 512 × 128 DXT5, 697 512 × 16 DXT1 with 5 mips (flags 3), 698..700
32 × 32 / 32 × 16 / 16 × 32 DXT5 (frame icons), 701..706 512 × 256 DXT5.

## 4. cdc RAW image (`pc-w\image\*.raw`, magic `!WAR`)

"RAW!" stored byte-reversed. 0x80-byte header, then uncompressed 32-bit pixels, top row first, no mips, no padding.

| off | type | field | observed |
|---|---|---|---|
| 0x00 | char[4] | `!WAR` | all 270 [O-probe] |
| 0x04 | u32 | header size = pixel data offset | 0x80 in all 270 [O-probe] |
| 0x08 | u32 | pixel byte count = width × height × 4 | consistent in all 270 [O-probe] |
| 0x0C | u32 | [U] | 3 in all 270 [O-probe] |
| 0x10 | u32 | [U] flags | 0x10 (267), 0x70 (3) [O-probe] |
| 0x14 | u32 | width | 16..1 280 |
| 0x18 | u32 | height | 4..720 |
| 0x1C | u32 | row pitch in bytes = width × 4 | consistent in all 270 [O-probe] |
| 0x20 | u32 | bits per pixel | 32 [O samples] |
| 0x24..0x30 | u32 × 4 | channel bit counts | 8, 8, 8, 8 [O samples] |
| 0x34..0x40 | u32 × 4 | channel masks | 0xFF000000, 0x000000FF, 0x0000FF00, 0x00FF0000 [O samples]: A, B, G, R as an LE u32 [I names] |
| 0x44..0x7F | | [U] | not read |

- Pixel byte order is B, G, R, A (`MenusReal.RawImagesAndPdaArt`: the PDA bezel is blue only that way) [O]; record size
  = 0x80 + pixel bytes exactly (270/270 [O-probe]). Sizes [O-probe]: 135 × 640 × 480, 49 × 570 × 320, 20 × 16 × 21,
  15 × 480 × 185, 11 × 1 280 × 720, … Language: 260 records have specMask 0xFFFFFFFF; 2 images exist once per voice
  language (EN, FR, DE, IT, ES: 10 records; CONTAINERS.md §1.4).
- Field semantics beyond size/width/height/pitch follow cdcengine.re `/docs/files/image/` [S]; not cross-checked in the exe.
- tru.exe [O, medium]: `LOAD_ImageFile` 0x54F430 builds the path (0x4779F0 LOAD_BuildImagePath), streams the file into a
  `cdc::ImageLoader` (vtable 0x0087CF28 g_vtbl_cdc_ImageLoader: 0x54F390 cdc::ImageLoader::WriteChunk forwards chunks, 0x54F3B0 cdc::ImageLoader::BeginLoad asks the render device, `g_pcRenderDevice`
  vfunc +0xB8, for an image object of the file size) and calls `ERROR_Fatal("Cannot open image: %s")` when the file is
  missing. **The `!WAR` header parse lives in that render-device image object and was not located [U]** (no
  `0x52415721` / `0x21574152` constant in `decomp_all.c`).
- Ours: `ui::loadRaw` swaps B/R and forces alpha 255 (backgrounds are opaque), result in `uiImages[1]` (menu/PDA/loading
  background) or `uiImages[2]` (EXTRAS preview).

## 5. EXTRAS rewards (generalbank DTP 36) and costumes

Layout in `src/ui/Art.hpp` (`ui::Rewards`) and GAMEPLAY.md "EXTRAS" / "reward table": `{u32 count, record*}` lists
indexed by category (stride 8), 0x1C-byte records `{u32 locals id, i32 unlock, u32, char* path, char* image, …}`, list 9
0x18-byte records with the `Movies\` name at +8. Images name `pc-w\image\<image>.raw` (§4); names index locals.bin
([TEXT.md](TEXT.md) §1).

## 6. PDA sonar map (`pc-w\<unit>_map.drm`)

Two sections; section 0 (PDA_MAP) `+0` is an external pointer to the map header in section 1: bbox min / max (vec4 each),
`+0x30` vertices* (vec4, unit frame), `+0x34` triangles* (20-byte `{u32 a, b, c, u32 flags, u32}`), `+0x38` kdNodes kd nodes*
(16 bytes), `+0x40` nodeCount u32 node / `+0x44` triangleCount triangle / `+0x48` vertexCount vertex counts [O l1_seafloor_map, l4_trailstart]. Neighbour
unit list in section 0 not read [U].

## 7. Relationships

generalbank DTP 46 → textures 109/110 (resource16, same DRM) → atlas rects; locals.bin strings → UTF-8 → glyph codes
(U+1800 + i placeholders → bound control names, GAMEPLAY.md); DTP 36 rewards → locals ids + RAW image names + movie
names; unit name → `<unit>_map.drm`. Compression: only the DRM wrappers (CDRM zlib blocks); font table, RAW pixels and
the atlas inputs are otherwise uncompressed (textures may be BCn, TEXTURES.md).

## 8. Validation

| Loader | Rejects (returns nullopt / reason in `why`) | Enforced by |
|---|---|---|
| `parseFont` | section missing; data < 32 bytes; glyph pointer +0x10 not relocated; `count == 0`; table + (count − 1) × 12 + 11 past the section end | `Art.ParseFontRejectsBrokenDtps` (synthetic: each rejection, and the 11-byte last record accepted); real data: `MenusReal.ArtAndFontMetrics` (texture 109, cell 46, `'A'` width 29 / x 1, U+1800 on texture2, missing → U+18AF, "PLAY GAME" width 66 at 1920 × 1080) |
| `loadArt` | generalbank.drm absent; font does not parse; font textures 109/110 missing from the atlas. CDRM/DRM corruption throws `cdc::FormatError` (CONTAINERS.md §7) | `Art.LoadArtAndRewardsRejectMissingData` (synthetic: no generalbank, no font DTP), `MenusReal.ArtAndFontMetrics`, `MenusReal.RawImagesAndPdaArt` (680..694 are 512 wide), `MenusReal.GraphicsRowsFit` |
| `loadRaw` | record missing; < 32 bytes; magic ≠ `!WAR`; width or height 0 or > 8 192; pixel bytes ≠ w × h × 4; header size + pixel bytes past the record | `Art.LoadRawRejectsBrokenImages` (synthetic bigfile: each rejection, B,G,R,A → R,G,B,255), `MenusReal.RawImagesAndPdaArt` (sizes, B,G,R,A order, every reward image and loading image loads, unknown name → nullopt) |
| `loadSonarMap` | absent; < 2 sections or section 0 not PDA_MAP; header pointer missing; vertex/triangle pointers missing; header or arrays past the section; triangles with an index ≥ vertex count are dropped; `FormatError` → nullopt | `Art.LoadSonarMapRejectsBrokenMaps` (synthetic DRMs: each rejection, a cut and a version-18 DRM, the dropped triangle), `PdaReal.SonarMapFrameRevealAndModels` (l4_trailstart map inside the unit's collision bounds) |
| `loadRewards` | generalbank absent; DTP 36 absent; any of the five read lists empty; records past the section are cut | `Art.LoadArtAndRewardsRejectMissingData` (synthetic: no generalbank, an unrelocated list; one record per list accepted), `MenusReal.RawImagesAndPdaArt` (9 gear, 3 trailers prevontr…credits, every image exists) |
| `decodeUtf8` | invalid lead / continuation / truncated sequence → U+FFFD | `Art.DecodeUtf8EdgeCases` (1–4-byte sequences, lone continuation, bad lead, bad continuation, cut sequence); indirectly `Menus.ButtonPrompts` / `Canvas::fontWidth` |

Not validated by our loader: the glyph table's sort order (we use a hash map, the exe needs it sorted), the resource16
relocation types at +0x00/+0x04 (we read the stored ids), RAW header fields 0x0C/0x10/0x20.. .

## 9. Open questions

- [U] Font header +0x16 unknown16 and +0x20..+0x2F; glyph bytes +0x05 unknown05 / +0x0A unknown0A / +0x0B unknown0B.
- [U] RAW header +0x0C unknown0C (3) and +0x10 unknown10 (0x10 vs 0x70 on 3 records), and where tru.exe parses the header.
- [I] Which tru.exe draw function selects texture2 for controller glyphs (we assume the U+1800..U+18FF range).

## 10. Tools

`ou-asset font <gameDir> <drm> [dtpId]` (game font: `pc-w\generalbank.drm`, DTP 46, the default id): textures,
cell height, spacing, scale and every glyph (code, width, atlas position, second texture). [O] generalbank: textures
109 / 110, cell height 46, spacing 4, scale 0.5 × 0.5, 205 glyphs.

## 11. Interaction indicator (the hand icon, "Meta Icons")

When Lara can interact with something (break a pot, pull a switch, pick up or insert an item, grab a block), tru.exe
shows an amber round button above it: a hand on the keyboard, the pad's Y on a gamepad. It is not a HUD sprite: it is a
world object, `fx_saving_grab_prompt` (objectlist id 52), born above the object and drawn by its glow effect. The same
object is the saving-grab and wrestle button prompt (PLAYER_CHART actions 411 / 1053).

### 11.1 Which object, when [O decode + Wine]

- Every frame `0x7228E0` Lara_Update runs `0x719520` Lara_FindEngagementRecord then `0x70E3B0` Player_UpdateHelperObject on her
  engagement tracker (player data `+0x854`). The scan picks the record she engages (in its shape, line of sight,
  `0x704480` Engage_CompareCandidates) and `0x704730` Engagement_StartSwitchUse stores the instance at tracker `+0xA0`, the record at
  `+0xAC` and the record frame's origin (the record segment / HInfo marker's world position, else the instance origin)
  at `+0xB0`. An instance the stand-point / clearance tests (`0x6F4740`, `0x6F3D40`) refuse is not stored.
- `0x70E3B0` Player_UpdateHelperObject: no engaged instance (`+0xA0` = 0), or the engaged instance is the one in use (`+0xA0` == `+0x12C`)
  → release the icon (`0x70CDE0` Player_ReleaseHelperObject). Else, with record `+0x54` iconObject (u16) ≠ 0: birth it if
  absent (`0x70CC50` PlayerHelperObject_Spawn), else move it each frame (`0x6E64C0` InstanceHandle_SetInstancePosition); an icon
  of another instance is released first (re-born next frame).
- Icon position = tracker `+0xB0` + record `+0x58` iconOffset (3 floats, centimetres × 3.1605, `0x6E7010` Vec3_ScaleBy3_1605); when record `+0x64`
  iconOffsetLocal ≠ 0 the offset is turned by the instance's segment-0 matrix (instance `+0x90`, `0x4351D0`). Not attached to a
  segment (segment −1); the icon instance takes the object's rotation [O Wine].
- `+0x12C` (the instance in use) is set by state property 0x5AA (handler `0x7682F0`, table 0x8B26A0): a state with
  it true copies `+0xA0` into `+0x12C`, false clears it. So the icon goes while she uses the object (the states: §11.6).
- `0x70CC50` PlayerHelperObject_Spawn: nothing when game state `+0x3EFB0` metaIconsToggle is 0 ("Meta Icons", locals 369; not in
  the PC menu, always 1 after `0x6E7500` Tailoring_ResetDefaults) or when `0x5B3AD0` refuses the instance (instance flags
  0x800 and 0x20000000 with object flag 0x400000 or instance flag 0x40000) [I: a hidden / fading-out instance]; one icon at a time (handle `+0x120`). The born icon runs object event
  0x78 when an XInput pad is the active device (`0x483240` Input_IsActiveDeviceXInput and the device call `+0x20`) [I: exact device test],
  else 0x79.
- Wine [O, 2026-12-04, `InteractIcon13-wine` s2 / s3]: urn 94 of l1_baldrs_sideroom (`ar_pt_weightbreak_reward`): the icon
  instance at the urn + (0, 0, 237.1) with Lara 150 west (−X side) and 150 south; none on the north side (Lara 80 away,
  outside the record's test [I: shape or line of sight]). Switch 4525 of l3_main_bedroom (`ma_ei_wall_switch_electric`, record shape 2 cone): at
  the switch + (−9.5, 0, 726.9) from the front (+X side) and +Y side; none behind the wall (−X) or −Y. List `0xFAE134`
  holds it while shown. Screenshots: hand only (keyboard), drawn over Lara (no depth hide), 35..39 px wide at 1280 × 720.

### 11.2 Records that carry it [O data survey, every object in objectlist.txt]

Record +0x54 = 52 on 164 of the 175 engagement records of the shipped objects: every kind — 1 push / pull blocks (38),
3 breakables (28: `*_pt_weightbreak_*` urns, `ma_ei_breakable_*` pots), 4 pick-up (25), 5 insert (30), 8 use (39) — and
4 records of kind 0. Without: 10 kind-0 records and one kind-8 record of `ms_ei_resetting_switch`. Common offsets: 75 cm
above (urns, pots, rewards; local 1), (−3, 0, 230) cm (wall switches; local 0), 160 cm (push blocks), 150 cm (cheat
buttons), 30..70 cm (receptacles, pick-ups).

### 11.3 The icon object [O data + EFFECTS.md "Glows"]

`pc-w\fx_saving_grab_prompt.drm`: object events 0x78 → command 6 glow 0, 0x79 → glow 1. Both glows: kind 1 sprite on
segment 0, offset (0, 0, 90), half-size 31 × 31 (constant: end −3), life forever, fade in / out 0 (pops on and off),
colour 0x7F808080 (white, opaque), flags 0x45 (alpha blend, ignores the instance fade), depth bias −8000 (so walls and
Lara in front do not hide it), camera-distance fade band 1580 / 0 (fades out when the camera comes closer than 1580),
no facing test. Glow 0 texture 344 (Y on an amber disc), glow 1 texture 345 (hand on an amber disc), 128 × 128 DXT5.
The object's 24-vertex box mesh (renderresource 2492) carries no drawn surface of its own [I: nothing of it visible in
the captures].

### 11.4 When it does not show

No engaged record (out of the shapes, facing cone, line of sight, a carried object that the record does not accept:
`0x6F3C60` Engagement_TestRecord), the object in use (`+0x12C`), the toggle off, the instance hidden. It belongs to Lara's
update, so it is absent while Lara_Update does not run its scan (cinematics take her out of play [I]), and while her chart
state has turned the engagement sensor off (§11.6: balance-beam wobbles, perches, wall hugs, grapple, combat stance, ...).

### 11.5 Ours

`physics::Engagement` reads +0x54 / +0x58 / +0x64 (`iconObject`, `iconOffset`, `iconLocal`) and +0x68 (`clearance`). Each tick
ends with `World::updatePrompt` (src/game/Objects.cpp): `World::updateSense` (§11.6), then, unless an instance is in use or the
sensor is off, `World::engaged`; a record with an icon object gives `World::prompt()`: the instance, the icon instance's
point (record frame origin + offset) and the instance's rotation. `ou-game` (`EffectsView::prompt`, src/app/game/main.cpp) runs
fx_saving_grab_prompt's event 0x79 (0x78 with a pad) at that point as an effect of its own owner, moves it with the
instance (`fx::System::moveOwner`, which now also moves glows without flag 0x20, as tru.exe's glows ride their segment)
and stops it when the prompt goes or marks another instance (re-born the next tick, as `0x70E3B0` does). So the icon is
the real glow: drawn in the scene before the post-process (it blooms like tru.exe's), sized and faded by the glow rules
(§11.3). GAME OPTIONS > HELPER BUTTONS is the toggle (`World::setHints` → script `metaIcons`).

`0x704730` Engagement_StartSwitchUse's refusals are ported in `World::engaged` (`World::refusesUse`), after each instance on the
pick so far: kinds 1 / 2 without a physics body (`0x6F4740`: no usable body [I: ours counts primitives, the per-body
flags of `0x6E73C0` are not read]), and records with +0x68 and pose type 3 / 2 whose stand point has no room (`0x6F3D40`:
at the record centre's height a ray from the instance's position to the stand point + 94.8, then two rays from the stand
point 94.8 to either side; any hit but the instance refuses).

[I] Open: the sensor that feeds the scan (`0x711D00` PlayerSense_ScanInstances) is decoded but not used. Per active sense
entry (Lara's sense +0x64 count / +0x6C 0x60-byte entries: +0 category, +4 shape, +0x10 matrix, +0x50 sight on, +0x51
range on) and instance it keeps the instance when (a) it is within player data +0xCB8 (9481.67) of her, (b) the
category's filter passes (category 3 `0x715B90`: empty-handed, its physics body does not move off her faster than +0xCBC
(126.42 units/s)), (c) a point (category 3 `0x6F4070`: each record centre, +0x14 × 3.1605, in its +0x04 HInfo marker's
frame by id, `0x46DA20`; up to 32) lies in the entry's shape (`0x6FEE60`, shape type 1: in front, forward distance ≤
range, within half the cone, 0 < height ≤ shape height, all in the entry's frame), unless a record has +0x08
(`0x6E7280`: no shape test), and (d) a ray from her root + 31.6 to that point + 31.6 (mask 0x2C19E7) meets nothing but the
instance (`0x6ECB30`; terrain blocks), unless a record has +0x0C (`0x6E72C0`). Kept instances go to the sense list (+0x7C
count, +0x84 16-byte items {timestamp, category, instance}); an item whose timestamp stops advancing is no longer seen.
Standing (root S0) the category-3 entry uses shape 0: range 800, cone 100, offset (0, 25, −25), height 225 (cm × 3.1605);
the entry's frame is her root moved by that offset [O Wine: entry at root + (0, −79, −79) for heading π].

Checked in Wine (2026-12) at the objects whose tests the port broke:

- l4_ballcourt lever 6502: its record (kind 5, marker 10, centre (0, 10, −120) cm, no +0x08 / +0x0C; query 0x53 →
  `0x6C7A60` case 0x53: the physics data +0x170 set, identical to ours) and marker 10 (18.68, 1.92, 1062.76; rot z −π/2)
  match ours, so its point is 683 above the lever's origin. From the floor beside it (25 above / 43 below the origin) that
  point is 737 / 805 above the entry: over the 711 height. tru.exe agrees: carrying pole 6503 at 150 in front, facing it,
  E did nothing, nothing was engaged, and the lever's sense item never refreshed. So the pole goes in from higher up
  (the 410-high block 6504) [I: not yet tried in Wine]; our tests insert it from the floor, which tru.exe refuses.
- l5_valaskjalf_entryb lever 7189 (same object): point 790 above its origin; the tests stand her on the floor (dz 869);
  the stair steps in front (407 / 692 up) are in range [I: Wine check started, not finished].
- l4_ragnarok_room key 5695: tru.exe snaps it onto holder 5696 (same position and rotation); from 260 away on three sides
  she stands on a flat floor 19.7 below the holder and the key is sensed and engaged. Ours has that floor (terrain group
  4, −19.7) but also a sloped terrain group 1 surface 30..80 above it there, which she stands on and whose faces block the
  ray. In tru.exe she drops through group 1 [I: why is not known: its enable state at load and any script that turns it
  on are not checked; the ch15 rubble self-tests touch that room].

So the decoded rule holds; what fails is where our tests put her (levers) and our collision at the key. The port
(`World::senses`, `Engagement` +0x08 / +0x0C, the loose body's velocity) is kept out of the tree until those are fixed.
The category-3 shape switch of 0x579 (§11.6) is not applied to her query points either (swimming uses shape
{−125, 160, 250} in tru.exe). `0x6E7300` Engage_CheckLineOfSight is not ported.

Tests: `GameReal.InteractionIconMarksTheEngagedObject` (the Wine positions at switch 4525 and urn 94, out of range, behind
the switch, Meta Icons off, during the use), `GameReal.InteractionSensorRuleAgreesWithTheChart` (§11.6).

### 11.6 Show / hide by Lara's state [O decode + data]

The scan only finds instances while her sensor's category 3 is on, and the icon is gone while an instance is in use.
Both are chart state properties (`0x785E70` ChartAgent_ApplyProperties runs their handlers on each state entry, the most
derived state's value winning, the root S0's last):

- 0x57A → `0x6ECAF0` PlayerSense_SetTypeEnables (sense `+0x5C + category`): value 0 turns categories 1..4 on, value t
  (1..3) turns category t off, 4 all off; so category 3 stays as it was under value 1. S0 has 0. Value 3 or 4 in 45
  states: balance-beam wobbles (S1240..), perches (S856), DICE idles (S1401 / S1403), wall hugs (S1235..), grapple (S312..,
  S722 / S723), the combat stance (S710..S718), wall jump (S1294), ledge bad attach (S566 / S567), edge stop (S777), ...
- 0x579 → `0x6FEDE0` PlayerSense_ActivateShape: which sensor shape of a category is active (lara.drm player data +0xFFC, five
  0x28-byte shapes; category 3: {800 range, 100° cone, offset (0, 25, −25), 225 high}, {500, 160°, (0, 0, −125), 250}
  (swimming, S101 / S107 / S159), {300, 60°, (0, 0, 150), 90} (S617 / S629)).
- 0x5AA → `0x7682F0`: true makes the engaged instance the one in use (tracker +0x12C), false clears it. True in S1389 / S1390
  (the walk-up), S1297..S1310, S1353, S1411 / S1416 (the use), S629.

Wine (s4): standing S39 / S40, running and crouching S82 keep category 3 on (crouching turns category 1 off: value 1); the
use S1411 sets +0x12C and the icon goes. Ours (`World::updateSense`): the driving chart's state with `--traversal chart`
(`PlayerDriver::chartState`, none past the chart boundary; interactions stay mapped), else the legacy controller's state
mapped to a chart state (`World::chartStateFor`): the walk-up to a use S1390, a use S1411, standing / walking / running with
a weapon drawn S718, else the first chart state whose anim request plays her clip; no match keeps the last state's values
[I: the mapping]. A state re-entered without a change does not rerun the handlers [I].
