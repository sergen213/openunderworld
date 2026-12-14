# Lara groom

Tags: **[O]** observed in the game data or tru.exe code, **[I]** inferred, **[U]** unknown.

## Original asset reference

Everything below was measured from the retail PC install with the engine's own readers. Nothing from the game is in
the repository; the dumps live in `openunderworld-work/hair-research/lara/` (not committed).

### How to reproduce

```sh
cmake --build build --target ou-lara-hair                       # tools/hair/lara_hair_dump.cpp
build/ou-lara-hair "<game dir>" <dumpDir>                       # every lara* outfit + co_lara_backpack, ~3 s
python3 tools/hair/lara_hair_report.py <dumpDir>                # numpy + Pillow, ~10 s
```

`ou-lara-hair` loads each outfit DRM with `formats::loadDrmScene` (meshes with skin influences, skeletons, materials),
`anim::decodeHair` (render-model chains) and `cine::actorCloth` (tru.exe's chain-cloth parameters and collision
shapes). Per outfit it writes `outfit.json` (every skinned submesh: bone weights, material state, textures, shader
constants; skeletons; chains; original cloth shapes), `head_hair.obj` (head and hair submeshes, one OBJ object per
submesh), `<group>.skin.json` (per-vertex position, UV, 4 bones + weights, triangles), `chains.obj` (cloth particles
as vertices, constraints as lines), `body_points.json` (bind position of every skinned vertex by dominant bone) and
raw textures. The report script adds PNGs of the hair/tie textures (`tex_<id>.png`, `tex_<id>_alpha.png`), previews
(`preview_{front,side,back,top}.png`: hair textured, head grey, pinned cloth roots yellow, free particles red) and
`summary.json` with every number quoted here. Shader listings: `ou-asset shader-dis <game> pc-w\lara.drm 56|57|52`
(saved in `hair-research/lara/shaders/`).

### Axes and units

- [O] Model space, bind pose (Lara's T-pose, no bone rotations: a bone's bind position is the sum of the pivots up
  its chain, docs/formats/ANIMATION.md). +Z up, Lara faces −Y, so +Y is behind her. +X is her **left** side
  (left hand = bone 55, docs/GAMEPLAY.md "weapon data +0xB8").
- [I] 1 m = 316.05 game units (tru.exe converts cloth gravity m/s² with ×100×3.1605, docs/formats/ANIMATION.md
  "Hair"), so **≈3.16 units per cm**. The top of the hair is at z 511 (≈1.62 m).

### One hairstyle for every outfit

- [O] Cutscenes have no separate Lara model: every Lara actor in the 2026 cutscene inventory is the "(player)"
  instance, i.e. the current outfit (docs/formats/cinematics/actors.tsv). `co_lara_backpack` (render model 8129,
  11 bones) is a prop with no hair. `lara_doppelganger` and `lara_mom_thrall` have no DRM.
- [O] All ten outfit DRMs carry the **same hair asset**: materials 2404 / 2405 / 2406 with textures 306–312 in every
  one (texture bytes identical: `md5(tex_306)` and `md5(tex_309)` match across all ten). The hair is split into
  2–5 submeshes differently per outfit (the render model's batches differ), but the cap, tie and ponytail vertex
  counts and bounds are identical.
- [O] Only the skeleton pivots of the chain bones and the cloth parameters differ (tables below).

### Hair submeshes per outfit

Hair parts: **cap** = material 2404 (opaque, two-sided), **cards** = 2406 (alpha-blended, two-sided), **tie** = 2405
(opaque, one-sided). Batch/submesh = position in the render model (`origin` in outfit.json).

| outfit (render model) | cap 2404 (batch.submesh: verts) | cards 2406 (batch.submesh: verts) | tie 2405 | cards total v / tris |
|---|---|---|---|---|
| lara, lara_jungle_a (2366) | 2.1: 200, 2.4: 942, 3.1: 21 | 2.3: 1271, 2.6: 348, 3.2: 216, 3.8: 93 | 2.2: 132 | 1928 / 1941 |
| lara_bikini (2621) | 3.30: 1156, 4.3: 12 | 3.31: 154, 4.2: 1364, 4.4: 373 | 4.1 | 1891 / 1941 |
| lara_casual (2649) | 3.5: 942, 3.8: 200, 4.1: 21 | 3.4: 356, 4.0: 132, 4.2: 1361 | 4.3 | 1849 / **1893** |
| lara_jungle_b (2673) | 3.0: 21, 3.5: 1142 | 3.1: 518, 3.9: 100, 5.3: 950, 6.0: 367 | 5.4 | 1935 / 1941 |
| lara_jungle_heavy (2683) | 3.4: 1142, 4.4: 21 | 3.0: 365, 3.3: 56, 4.3: 106, 4.5: 1364 | 4.6 | 1891 / 1941 |
| lara_snow_heavy (2696) | 2.6: 942, 2.10: 200, 3.1: 21 | 2.0: 100, 2.5: 321, 3.0: 106, 3.2: 93, 4.3: 1271 | 4.4 | 1891 / 1941 |
| lara_snow_light (2719) | 2.13: 1142, 3.7: 21 | 2.14: 156, 3.6: 1364, 3.8: 282, 4.0: 104 | 3.5 | 1906 / 1941 |
| lara_wetsuit_cold (2736) | 2.1: 21, 2.7: 942, 2.13: 200 | 2.0: 93, 2.2: 525, 4.22: 1271 | 4.23 | 1889 / 1941 |
| lara_wetsuit_warm (2758) | 2.5: 200, 2.8: 942, 3.2: 21 | 2.9: 156, 3.1: 93, 3.3: 371, 4.1: 1271 | 2.6 | 1891 / 1941 |

- [O] Cap: 1163 unique vertices, 2521 triangles in every outfit; tie: 132 vertices, 160 triangles. Vertex totals of
  the cards differ only by vertices duplicated at batch splits.
- [O] `lara_casual` has 48 card triangles fewer than the others [U which strip; no draw group hides it, all hair
  submeshes are draw group 0].
- [O] The second skeleton in every outfit (render model 2367, 113 bones, no chain bones) has no batches our loader
  decodes [U what it is].

### Materials, textures and shading

| material | blend (cdc mode / alpha ref) | two-sided | casts sun shadow | textures (id: category: slot) | PS constants c100.. |
|---|---|---|---|---|---|
| 2404 cap | opaque (0 / 0) | yes | yes | 306:0:0, 307:0:1, 308:0:2, 309:3:3, 255:0:4 | (1, 1, −1, 0.65) (1, 0.5, 0, 0) |
| 2406 cards | alpha (4 / 1), no depth write | yes | **no** (mode ≥ 4) | same as 2404 | (1, 1, +1, 0.65) (1, 0.5, 0, 0) |
| 2405 tie | opaque (0 / 0) | no | yes | 310:3:1, 311:7:2, 311:2:3, 312:1:4, 121:5:0 | (0.224, 0.137, 0.047, 0) (0.380, 0.353, 0.314, 1) (0, 20, 1, 1) |

(`ou-asset materials`; shadow rule docs/formats/MATERIALS.md.) Vertex shader lib 57, pixel shader lib 56 for the hair;
53 / 52 for the tie.

| texture | size | format, mips | content |
|---|---|---|---|
| 306 | 256×256 | DXT5, 9 | hair colour + coverage alpha: strands run along V; V = 0 dark root band, alpha fades into strand tips toward V = 1 [O: ponytail-card V correlates +0.5 with distance behind the head, side cards −0.93 with height] |
| 307 | 256×256 | DXT5, 9 | grey noise (RGB ≈ 90, alpha 37–150) — **never sampled** by any slot of PS lib 56 [O] |
| 308 | 256×256 | DXT5, 9 | specular strand mask (grey ≈ 38) with the same tip alpha as 306 |
| 309 | 256×256 | DXT5, 9 | tangent-space normal map, two-channel: X in R, Y in A (G = 255; the PS uses A × G), Z rebuilt [O] |
| 310 / 311 / 312 | 128×64 | DXT5 / DXT1 / DXT1, 7 | tie normal map / tie specular map / tie colour (plain white) |
| 255 | 4×4 | DXT1 | white placeholder (multiplies the final hair colour) |

Hair pixel shader (lib 56 slot 0, 4852 bytes; slots 2, 4, 6 sample the same textures and none samples s1) [O]: normal from 309 (scaled by c100.z: −1 flips it on the cap, +1 on
the cards; back faces flip via `vFace`); albedo = 306.rgb × c100.y; diffuse = Σ lights N·L + ambient c15 + SH
irradiance × c100.x; specular = Σ lights `pow(saturate(R·V), c101.x = 1)` × light colour × 308.rgb × c100.w (0.65); result ×
255 (white); alpha = 306.a × MaterialOpacity c98; fog last. So: Phong with exponent 1 (a very broad sheen) masked by
the strand map, **no** Kajiya-Kay / Marschner, no anisotropy, no shift map (307 is unused).

Tie pixel shader (lib 52) [O]: albedo = 312 (white) × c101 = **(0.380, 0.353, 0.314)**, a grey-beige band; specular
= 311 × c100 (0.224, 0.137, 0.047), exponent c102.y = 20.

### Hair colour

From texture 306, texels with alpha ≥ 128 (69.8 % of the texture) [O]:

| statistic | sRGB 0–255 |
|---|---|
| mean of sRGB values | **(49.4, 34.3, 23.1)** ≈ `#312217` |
| linear mean re-encoded | (50.9, 35.5, 23.8); linear (0.0330, 0.0172, 0.0090) |
| median | (54, 37, 24) |
| by V quarter, root → tip | (37.0, 24.3, 17.0), (56.4, 39.8, 26.4), (55.8, 39.8, 26.5), (46.4, 30.9, 20.7) |

[I] The game multiplies this by 1 (c100.y) with no tint, so the on-screen colour is this dark brown under the scene
light; roots are about 30 % darker than mid-lengths.

### Scalp, hairline, parting

All in model space (lara.drm; identical in every outfit) [O]:

- Cap bounds: x −23.4 … 23.9, y −28.7 … 34.4, z 450.5 … 511.0.
- Least-squares sphere through the cap: centre **(0.2, 5.2, 481.7)**, radius 28.0. Cap vertex distance from it: 5th /
  50th / 95th percentile 22.8 / 28.3 / 31.8 — the cap is layered: an inner shell (submesh of 200 vertices, median
  25.5) and the main shell (942 vertices, median 28.5); the cards sit 0.5–6 units over it at the sides
  (median 28.6–32.9) and up to 9 units out at the fringe (median 36.4).
- Front hairline (lowest cap vertex in front of the ears, per 4-unit x slice): z 487.2 at x −17 (temple, y −11),
  488–494 across the forehead (y −21 … −28), 490.4 at x +16, 484.8 at x +20 (temple).
- Crown ridge (highest cap vertex per 4-unit y slice): z 499 at the front (y −20), top **z 511 at y 5**, 492.7 at y 32
  just above the tie; its x stays within ±3 of the midline (one outlier −8.3).
- Nape: lowest cap vertex z **450.5** at y 15.7 (centre back); sides: z 465.1 at x 18.2, y 15.5 (behind the ear).
- Face skin (bones 18–51) for reference: front-most y −29.0, chin z 443.3.
- Parting [I, from `preview_front.png` / `preview_top.png`]: no explicit parting line in the cap geometry; the hair is
  swept back into the ponytail with a side fringe that falls from a slightly off-centre point on her left (+x ≈ 3–6)
  across the forehead to her right (−x), down to eye level. The fringe is the front-strand group 2 lock rooted at
  bone 138 (x −4.8, y −31.2, z 493.6) hanging to z 466.

### Ponytail and tie

- Tie (material 2405) [O]: a ring x −8.9 … 8.9, y 31.6 … 38.3, z 478.5 … 493.2 (≈18 units across, 6.7 long), 96 of
  132 vertices on bone 17 only, 36 with a little weight on 116/117.
- Ponytail mesh [O] (card vertices with ≥ 50 % weight on bones 116–122: 516 in every outfit, 7 connected sheets):
  x −9.2 … 9.9 (19 units wide), z 475.9 … 494.3 (18 thick), from y 51.9 to the tip at **y 168.9**. In the bind pose it
  sticks straight back horizontally. Length from the tie to the tip ≈ 131 units ≈ **41 cm** [I units].
- Chain (group 0, attach bone 113 at (0, 32.03, 484.86), a child of the head 17) [O]:

| outfit | root 116 bind | segment lengths 116→117→…→122 | chain length |
|---|---|---|---|
| lara, bikini, jungle_a | (0, 39.43, 485.85) | 7.71, 20.30, 21.48, 22.68, 23.37, 27.84 | 123.38 |
| casual | (0, 38.87, 485.85) | 8.27, then as above | 123.94 |
| jungle_b | (0, 39.74, 485.85) | 7.40, then as above | 123.07 |
| jungle_heavy | (0, 39.67, 485.85) | 7.48, then as above | 123.14 |
| snow_heavy | (0, 39.49, 485.85) | 7.65, then as above | 123.32 |
| snow_light | (0, 39.62, 485.85) | 7.52, then as above | 123.19 |
| wetsuit_cold | (−0.92, 39.69, 485.65) | 13.58, 23.04 × 5 | 128.80 |
| wetsuit_warm | (−0.94, 39.70, 485.62) | 21.11 × 6 | 126.65 |

  [O] The wetsuits' chain bones are evenly spaced while their ponytail mesh is the same, so the same vertices hang
  from different bone positions there.

### Front strands

[O] Two chain groups (attach 114 at (11.70, −16.79, 489.19) and 115 at (−11.70, −16.79, 489.19)), each three locks of
5 particles (root pinned), 36 distance constraints per group (the locks are cross-linked). Same in every outfit:

| group | lock (bones root → tip) | root | tip | segment lengths | length |
|---|---|---|---|---|---|
| 1 (+x, her left) | 123, 131, 128, 129, 125 | (10.74, −28.46, 493.76) | (12.65, −29.63, 464.27) | 7.74, 7.29, 7.32, 7.60 | 29.95 |
| | 124, 132, 127, 130, 126 | (24.16, 9.94, 480.85) | (17.66, 8.03, 451.52) | 7.22, 7.70, 7.78, 7.78 | 30.48 |
| | 133, 134, 135, 136, 137 | (20.95, −13.11, 486.96) | (18.66, −13.35, 456.50) | 7.35, 7.32, 8.06, 8.06 | 30.79 |
| 2 (−x, her right) | 138, 146, 143, 144, 140 | (−4.78, −31.20, 493.64) | (−12.62, −28.90, 466.38) | 7.45, 6.29, 6.53, 9.64 | 29.91 |
| | 139, 147, 142, 145, 141 | (−22.56, 10.64, 475.38) | (−17.52, 12.57, 451.52) | 7.37, 5.87, 5.69, 5.69 | 24.61 |
| | 148, 149, 150, 151, 152 | (−21.52, −13.30, 483.51) | (−18.77, −12.73, 457.54) | 6.77, 6.76, 6.42, 6.42 | 26.37 |

Locks per side: fringe/forehead (y ≈ −29), temple (y ≈ −13), behind the ear (y ≈ +10).

### Hair bones

The data has no bone names [O]; roles from the hierarchy and skinning:

| bones | role | parent |
|---|---|---|
| 16 | neck, bind (0, 7.05, 434.68) | 15 (upper spine) |
| 17 | head, bind (0, 7.96, 448.11); the cap, tie and every non-chain hair vertex are skinned to it alone | 16 |
| 18–51 | face (jaw, lips, brows, eyes); no hair vertex uses them | 17 |
| 113 | ponytail attach point (0, 32.03, 484.86) | 17 |
| 114 / 115 | left / right front-strand attach points | 17 |
| 116–122 | ponytail chain (116 pinned) | 113 → 116 → … |
| 123–137 | left front locks (roots 123, 124, 133 pinned) | 114 → … |
| 138–152 | right front locks (roots 138, 139, 148 pinned) | 115 → … |

- [O] Animation clips carry 113 segments, so 113–115 never move relative to the head: **all hair roots are rigid on
  bone 17**. Facial bones never touch the hair.
- [O] Skin: up to 4 influences per vertex (D3DCOLOR weights/indices). Cards: 575 vertices touch 116–122, 516 have
  ≥ 50 % there; 818 touch the front chains but never more than **0.569** of their weight (the front cards mostly
  follow the head, the chains only bend them); 535 are head-only. Cap: 17 vertices touch front chains (≤ 0.494).

### Original simulation and collision

[O] tru.exe runs these chains as cloth (docs/formats/ANIMATION.md "Hair", docs/formats/CINEMATICS.md "Characters:
tru.exe's chain cloth solver"); `cine::actorCloth` reads the object's default-mode parameter sets:

| outfit | group | gravity m/s² | damping | velocity / position passes | substeps | bone mode | drive | shapes |
|---|---|---|---|---|---|---|---|---|
| all except jungle_a | ponytail (113) | 12 | 0.1 | 4 / 2 | 3 | 2 | 0 | 9 |
| lara_jungle_a | ponytail (113) | **4** | 0.1 | 4 / 2 | **2** | 2 | 0 | 9 |
| all | front (114, 115) | 12 | 0.25 | 4 / 2 | 3 | 1 | 0 | first 4 |

Collision shapes, identical in every outfit (bone + offset in the bone's frame; bind = model-space centre):

| # | shape | bones / offset | bind position(s) | radius | used by |
|---|---|---|---|---|---|
| 1 | sphere | 17 + (0, −0.45, 28.66) | (0, 7.5, 476.8) | 25 | all |
| 2 | capsule | 16 → 17 | (0, 7.0, 434.7) → (0, 8.0, 448.1) | 18 | all |
| 3 | sphere | 17 + (0, −17.28, 29.38) | (0, −9.3, 477.5) | 25 | all |
| 4 | capsule | 104 → 102 (chest) | (−5.2, −9.7, 386.3) → (5.2, −9.7, 386.3) | 34 | all |
| 5 | capsule | 53 → 78 (across the shoulders) | (35.4, 8.7, 418.1) → (−35.4, 8.7, 418.1) | 23 | ponytail |
| 6 | capsule | 78 → 79 (right upper arm) | (−35.4, 8.7, 418.1) → (−109.2, 14.3, 418.3) | 12 | ponytail |
| 7 | capsule | 53 → 54 (left upper arm) | (35.4, 8.7, 418.1) → (109.2, 14.3, 418.3) | 12 | ponytail |
| 8 | sphere | 15 + (0, 25.6, 34.5) (back / pack) | (0, 24.8, 390.2) | 33 | ponytail |
| 9 | sphere | 15 + (0, 31.1, 56.8) (upper back) | (0, 30.3, 412.6) | 27 | ponytail |

- [O] The original head sphere is coarse: 247 of the 1163 cap vertices lie inside it (closest 18.6 from its centre),
  and sphere 3 pokes 3–5 units out in front of the face. Fine for 7 + 30 particles, not for roots on the scalp.
- Ours today: gameplay uses `game::laraHair()` (src/game/World.cpp `laraHair`, mode-0 gravity and damping, two body
  capsules, `follow` 0.8); cutscenes use `cine::ChainCloth` with the shapes above.

### Wetness

- [O] No wet look on the hair: no slot of the hair VS lib 57 outputs COLOR0 and the hair PS lib 56 reads no COLOR0
  and no wetness constant (c104 / c110), unlike Lara's skin/clothes materials (docs/GAMEPLAY.md "Wetness"). The chain bones
  113–152 are also absent from tru.exe's wetness bone lists (0x85DC60, `Wetness::tick`); the head 17 is in region 6
  but the hair shader ignores it.
- [O] The only hair change under water is the cloth parameter mode 1 (lara.drm: ponytail gravity 0.1 m/s², damping
  0.25, 2 / 6 passes, substeps 1; front 9.8 m/s²; docs/formats/ANIMATION.md "Hair").
- [O] Drips: `swim_climbout` emits particle 208 on segment 17 for 65 frames (docs/GAMEPLAY.md "Wetness").

### Body around the hair (for proxies)

[O] Bind-pose skin of all outfits, measured by `lara_hair_report.py` (`proxies` in summary.json):

| part | measurement |
|---|---|
| scalp | sphere fit centre (0.2, 5.2, 481.7), r 28.0 (cap 5th percentile 22.8) |
| face (bones 18–51) | centroid (0, −19.9, 466.2), 75th-percentile radius 15.0 |
| neck 16 → 17 | 50th / 75th-percentile radius 13.4 / 14.0 (wetsuit and bikini collars: 75th 18.9 / 19.1) |
| shoulders 52 → 53, 77 → 78 | 75th-percentile radius 22–24 |
| upper arms 53 → 54, 78 → 79 | 75th-percentile radius 11.9–12.3 |
| lower spine 14 → 15 | 75th-percentile radius 28.5–32 |
| back gear (bone 15, y > 25) | backpack / harness: x ±32.5, y 25 … 56.9, z 372.3 … 437.7 (lara); wetsuit tank and bikini gear reach z 450.5 (draw groups 1–3, shown per situation, docs/GAMEPLAY.md) |
| back surface (max y of non-hair skin, \|x\| < 30) | z 330–350: y 19–24; z 370–410: y 50–57 (the pack) |

[I] A hanging ponytail (≈131 units from the tie at z ≈ 485) reaches down to z ≈ 355, the middle of the back, and
sweeps the shoulders and upper arms when she turns her head: that is why the original gives the ponytail shapes 5–9.

### Recommendation: groom groups

Constraints that shape it: TressFX 4.1 needs one vertex count per asset that divides 64 (8, 16, 32, 64) and pads
guide counts to multiples of 64 (TressFX `src/TressFX/TressFXAsset.cpp:110-125`, commit ba0bdac); Lara's roots are
rigid on bone 17 (above), so bone skinning with one influence (17) is exact for every root and triangle attachment
is not needed for the scalp.

| group | roots | ends | length (units) | verts / strand (segment) | guides Master / High / Low | follow per guide (High) | strands High |
|---|---|---|---|---|---|---|---|
| scalp | cap inner shell (r ≈ 25.5 from (0.2, 5.2, 481.7)) above the hairline, minus the fringe patch; bone 17 | gathered into the tie ring (y 32–38, z 478–493) | 45–95 | 16 (3–6) | 4096 / 768 / 256 | 8 | 6144 |
| ponytail | disc of radius 8 at the tie (centre (0, 35, 486)), bone 17 (113 for reference) | tip at y ≈ 169 in the bind pose | 125–135, spread ±10 | 32 (≈4.2) | 2048 / 384 / 128 | 12 | 4608 |
| tie | keep the original mesh (material 2405) rigid on 17 | — | — | — | — | — | — |
| front locks | 6 locks at the original roots 123, 124, 133, 138, 139, 148 (patches of radius ≈4), bone 17 | the original tips (z 451–466) | 25–31 | 8 (≈4) | 192 / 96 / 48 | 8 | 768 |
| hairline fly-aways (Cinematic only) | along the front hairline (z 485–494) and nape (z 450–465) | — | 5–15 | 8 (1–2) | 256 / 0 / 0 | 4 | — |

- High ≈ 1250 guides, ≈ 11.5 k rendered strands; Ultra / Cinematic double the follow strands (≈ 23 k); Low ≈ 430
  guides, ≈ 2 k strands. Scalp and ponytail are separate assets because their vertex counts differ.
- The scalp group ends where the ponytail starts, so the tied look survives fast motion if the scalp group has high
  global/local shape stiffness and the ponytail roots follow the tie ring rigidly [I].
- Colour: base (49, 34, 23) sRGB with ~30 % darker roots (above); thickness and volume from the shell offsets:
  0.5–6 units over the cap at the sides, up to 9 at the fringe.
- Keep the original chains as references: 116–122 for the ponytail's rest shape and fallback (`Original` hair
  preset), 123–152 for the fringe/temple lock directions.

### Recommendation: collision proxies

Start from the original nine shapes (exact data above), with these changes for strands rooted on the scalp [I]:

| proxy | bone(s) | bind centre / ends | radius | why |
|---|---|---|---|---|
| cranium sphere | 17 | (0.2, 5.2, 481.7) | 24 | inside the cap (5th percentile 22.8, inner shell 25.5) so roots never start inside; the original 25 at (0, 7.5, 476.8) contains 21 % of the cap |
| face sphere | 17 | (0, −19.9, 466.2) | 15 | measured face; replaces the original r 25 sphere that sticks out of the face |
| neck capsule | 16 → 17 | (0, 7.0, 434.7) → (0, 8.0, 448.1) | 14 (18 with collars) | original 18 is fine for collared outfits |
| chest capsule | 104 → 102 | as original | 34 | original |
| shoulder capsule | 53 → 78 | as original | 23 | original; matches the measured 22–24 |
| upper-arm capsules | 53 → 54, 78 → 79 | as original | 12 | original; measured 11.9–12.3 |
| back / pack spheres | 15 | (0, 24.8, 390.2) r 33 and (0, 30.3, 412.6) r 27 | as original | cover the pack to y 57.8; outfits with the tank (draw groups) reach z 450: add a third sphere (0, 35, 440) r 18 while it is shown |
| lower back capsule | 14 → 15 | (0, −1.0, 333.0) → (0, −0.8, 355.7) | 28 | new: the hanging ponytail reaches z ≈ 355 |

For a signed-distance collider (TressFX SDF) the same region as a mesh: the skin of bones 14–17, 52/53/77/78,
102–105 and the back gear, which `body_points.json` already lists per bone.

### Open questions

- [U] Which 48 card triangles `lara_casual` lacks, and whether that is visible in play.
- [U] What render model 2367 (113 bones) is.
- [U] On-screen hair colour under the original lighting has not been compared with a tru.exe capture.
- [U] The parting is read from previews, not measured.

## Generated groom

Lara's strand groom is **generated at runtime** from the outfit's own hair mesh plus authored parameters
(`assets/hair/lara_groom.json`, our own data); no game geometry or anything derived from it is in the repository.
Code: `src/hair/LaraGroom.{hpp,cpp}`; format and tools: `ASSET_PIPELINE.md`; binding: `SKELETAL_BINDING.md`.

### Inputs read from the game

`hair::loadLaraHairSource(bigfile, outfit)` reads `pc-w\<outfit>.drm` with `formats::loadDrmScene`, takes the skeleton
with the chain bones (153 bones) and sorts that skeleton's skinned submeshes: hair materials are those touching a
chain bone (113..152); among them alpha-blended = **cards**, two-sided opaque = **cap**, one-sided opaque = **tie**;
opaque submeshes mostly skinned to 16..51 = **head** (previews only). It also decodes the cards' texture (306: colour,
coverage alpha, V = 0 at the root) [O "Materials"].

### How each group is built

| group | built from | result (every outfit) |
|---|---|---|
| scalp, swept back | 2048 roots Poisson-disc sampled on the outer cap layer (0.6 under its surface), minus the tie disc; grown over the cap along the **card direction field** (the 3D gradient of texture V on each visible card triangle = the authored strand direction) and a parting push (x ≈ +4, LARA_GROOM "Scalp"), steered into the tie ring from 30 % to 80 % of the way; height between the cap and the alpha-tested card surface less `volumeInset` 2 (the original volume, ≤ 5 units; the inset leaves room for the follow strands and the ribbon width, which otherwise grew the silhouette ~1.5 units a side); each strand ends inside the band | 16 points, lengths 6–85 |
| scalp, hanging | 768 seeds on visible card area hanging off the cap (fringe over the forehead, hair over the ears), traced up the field to a root on the scalp (ends: no card within `endRadius` 2 or field under `minField` 0.05) and down it until the cards end (tighter: `endRadiusDown` 1, `minFieldDown` 0.1; the looser test carried the fringe past the card tips over the eye) or enter the ear clearance (`earClear`: \|x\| > 15, y −12…14, z < 490, mirrored; the ear spans z 458–478, \|x\| ≤ 22.8, y −3…10: the thin alpha wisps of the cards over and around the ear had made a dense dark sheet hiding it; with the clearance the side strands are the scalp's, swept back above the ear into the tie). Direction smoothing 0.7 (0.5 left hooks where the trace turned at the parting: curled clumps above the brow in the face close-up); 384 seeds at High's 40 % left separate clumps with sky between them | the fringe sweep from the parting across her right temple, side strands to the jaw |
| ponytail | 1024 roots on a Vogel disc (r 7) inside the tie; centre line = the outfit's chain 116..122; cross-section per 5-unit slab = 85th percentile of the visible ponytail card vertices around it, smoothed, tapering after its thickest point; most strands end at the visible end (y ≈ 150), a thinning few at the card tips (y 168.9); slight twist and wave | 32 points, 99–117 units (31–37 cm) to the visible end, 19 × 16 cross-section |
| front locks | the two fringe locks on the original chains (123/131/128/129/125, 138/146/143/144/140), rooted on the scalp 4 units up from each chain root; the centre line follows the **cards** weighted to the lock, not the bare chain: per fifth of the chain the cards' mean offset shifts it, and the lock ends after the last fifth with ≥ 8 card vertices (left fringe: cards 26 / 19 / 4 / 1 / 0, so 40 % of its chain, ending at the brow; its chain hangs on over the eye); optional authored `tipShift` sweeps the end (right fringe (−3, 6, 6): out to the temple, back and up, clearing the eye); width / depth from the cards (≤ 2.5 / 1.2), clumping to the tip. The ear (124…, 139…) and temple (133…, 148…) chains make no locks: built the same way they hung as wavy and V-kinked dark bundles over the ear and across the cheek (face close-up; `hair-research/HairLook3/pv_*`, ou-hair-groom previews), where the game shows the ear clear and at most a few thin wisps | 16 points (8 showed polygonal kinks at the temple), 16 guides per lock, 16–46 units |
| fly-aways | short, lifted wisps along the hairline, from High quality up | 8 points |

Then per group, in bind pose with the colliders below:

1. **Collider clearance**: every movable point is moved out of each collider of its group to radius + `collisionMargin`
   + 0.05 (roots stay). Points the solver found inside were pushed out on its first step, stretching the pinned root
   segment (RefSolver at bind: scalp +36 %, fly-aways +117 %) and making the root contact chaotic.
2. **Gravity settle** (ponytail; `settle` in the parameters; the front locks keep their card shape, held at runtime by a
   global shape constraint 0.5 over the whole strand: settled they dropped over the face): the bundle's centre line (the
   ponytail's slab centres root → longest tip) is simulated alone with RefSolver (the group's
   parameters, no global shape constraint, collision margin = the bundle's half thickness 6; 3 runs of
   3 s at 60 Hz, each run's end shape the next run's rest), then every strand of the bundle keeps its offset from the
   nearest centre-line point, turned with the line's tangent onto the settled line (`sweepBundle`). The ponytail so hangs
   from the tie down her back as one bundle and the runtime global constraint (ponytail 0.2 over 60 %) holds that hanging
   shape: [O] `HairGroomLara` 2 s of simulation from the rest pose at bind moves no ponytail point more than 8.4 units
   (was ~90: the authored bind shape stuck straight back) and no lock point more than 2.6. Settling the strands one by
   one splayed the ponytail over the back spheres (51 units wide) and took 3 min per outfit in Debug; the bundle settle
   costs ~1 s.
3. Follow-strand offsets (radius 1.4 scalp, 0.9 ponytail, 0.6 locks, 0.4 fly-aways). Scalp followers sit in a band
   across their guide on the scalp (the lateral axis scalp normal × root-to-tip, constant along a strand sweeping over
   the head) and inward from it down to `followDepth` 1.0 × the radius, never outward: disc offsets around the first
   segment turned radial along the arc and stood off the head (the puffy crown). The radius is set for High's 40 % of
   the guides (spacing ~2.3 units on the scalp): at 1.0 the 2-unit bands left the cap showing between them as black
   stripes in front sun (the cap sits in the hair's deep shadow), and with the old 0.25 depth each band was a flat
   ribbon; 1.4 / 1.0 bands overlap and fill the layer under each guide (face close-up crown: pixels darker than L* 15
   in the original's proportion, 4–7 %).
4. Deterministic LOD shuffle; every root bound to bone 17 with one influence. Colliders come from the outfit's bone pivots (table below), so
each outfit's groom fits its own skeleton.

| collider | bones | radius | groups |
|---|---|---|---|
| cranium sphere | 17 + (0.2, −2.76, 33.59) → (0.2, 5.2, 481.7) | 24 | all |
| face sphere | 17 + (0, −27.86, 18.09) → (0, −19.9, 466.2) | 15 | all |
| neck capsule | 16 → 17 | 14 | all |
| chest capsule | 104 → 102 | 34 | all |
| shoulder capsule | 53 → 78 | 23 | ponytail, front locks |
| upper-arm capsules | 78 → 79, 53 → 54 | 12 | ponytail |
| back capsule | 15 + (0, 27, 30) → 15 + (0, 26, 57) | 30.5 | ponytail or braid |
| lower-back capsule | 14 → 15 | 28 | ponytail |

A single capsule follows the broad back and pack surface (bind y ≈ 56.7, top z ≈ 443), without a seam between
two spheres. It does not enclose raised accessories: extending the capsule up behind the neck forced both tails
to hang well away from the torso. `tests/test_hair_clearance.cpp` checks both tails at the neck, shoulders and pack.

The swept crown includes a layer of strands along the temples and nape underneath the raised locks.
The outer locks converge at the band. Each fibre's curl affects its shape and the direction of its highlights.
The hanging hairs in front of the ears move with the forehead locks rather than the combed crown.
Their roots stay on the head; the loose ends trail starts and turns in both opaque and blended transparency modes.

During strand rendering the outer locks and fringe of the original cap are removed along with the visible cards.
The band and a recessed scalp surface remain to close the opening in the head. When the camera hides Lara,
the strands disappear with her while their motion and shadows continue. Original mode keeps the outfit mesh intact.

### Original strand counts (before enabling High and Ultra fly-aways)

| preset | quality | guides kept | follow / guide | guides | rendered strands | vertices |
|---|---|---|---|---|---|---|
| low | 1 | 15 % | 15 | 582 | 9 312 | 188 416 |
| medium | 2 | 25 % | 23 | 968 | 23 168 | 468 992 |
| high | 3 | 40 % | 31 | 1 550 | 49 392 | 1 000 192 |
| ultra | 4 | 75 % | 31 | 2 904 | 92 544 | 1 873 920 |
| cinematic | 5 | 100 % | 31 (+ fly-aways) | 4 128 | 124 416 | 2 506 752 |

(the two fringe locks keep at most 15 follow strands, fly-aways 3; spec §27 targets 5–10 k / 15–25 k / 30–50 k / 60–100 k /
100–150 k.) Groups are separate TressFX assets with their own simulation, material and collision masks: the scalp is
stiff (global 0.55 over 90 % of the strand) so the tied look holds, the ponytail holds its settled hanging shape loosely
(global 0.2 over 60 %, local 0.55) with higher buoyancy under water.

### Silhouette check

`ou-hair-groom preview <game> <outfit> - <dir>` renders the original (head, cap, tie, alpha-tested cards) and the
groom (head, cap and tie kept as in game, High preset with follow strands) with the same framing, side by side
(`compare_{front,side,back,top}.png`). Checked for lara, lara_casual and lara_wetsuit_warm [O, 2026-12-12]: dome,
hairline, nape, the tied-back crown, the right-side fringe sweep, side strands over the ears, ponytail length and taper
match; the generated hanging side strands are somewhat fuller than the original's few cards, and the front locks read
as thin wisps. Timing: ~0.3 s per outfit in a Release build (DRM read included), ~5 s in Debug (settle included).

[O] 2026-12-13, lara, back view (900 px, ~9.5 px per unit), silhouette width per row original / groom: crown 242 / 273,
dome 360 / 372 and 478 / 490, ears 533 / 551, below the ears 538 / 573 (the hanging side strands); before the shell
follow offsets and the inset: 242 / 292, 360 / 394, 478 / 506. So the dome is within ~3 % of the original's, the sides
by the ears ~6 % wider. The ponytail now hangs down the back (side view), as in game.

### Open points

- Colour under game lighting: compared in-engine, MARSCHNER_SHADING.md "Calibration in game".
- Cutscene 030 frame 251 (side view): the front locks fan out in front of the ear and the side of the crown is still
  a little fuller than the cards; the ponytail and its colour match.
- Yacht deck, face lit from the front (`hair-research/HairLook/shots/z_face_compare.png`: before, high, high + FSR, original): the fringe now sweeps to the temple and
  leaves the eye clear; the crown still reads lighter and more golden than the cards in direct sun (crown box Y 77 vs
  68) with dark gaps between the swept-back clumps where the cap below, shadowed by the strands, shows through.
