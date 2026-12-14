# Lara's braid (hair style option)

Lara can wear a braid instead of her Underworld ponytail, like the classic games (TR1-3) and Underworld's own
Doppelgänger. The option is cosmetic: it changes no gameplay, replay or save data.
Tags as in `ENGINE_ARCHITECTURE.md`: **[O]** observed (file, tool output), **[I]** inferred.

## 1. Setting

| Where | Name | Values |
|---|---|---|
| Config JSON | `"graphics"."hair_style"` | `"ponytail"` (default), `"braid"` |
| Command line | `--hair-style ponytail\|braid` | |
| Launcher, Graphics page | "Hair style" | Ponytail, Braid |
| In game | pause → AUDIO/VISUAL → APPEARANCE → HAIR STYLE; also GRAPHICS → QUALITY → HAIR STYLE | PONYTAIL, BRAID |

`config::kHairStyles`, `GraphicsConfig::hairStyle`, `GraphicsSettings::hairStyle` (0 ponytail, 1 braid; the struct's
last field). An unknown value fails config validation ("hair style must be ponytail or braid").

Both hair modes support the braid:

* **Strand hair** (`--hair low`..`adaptive`): a generated, simulated strand braid (section 3).
* **Original hair** (`--hair original`): the Doppelgänger's own braid mesh on Lara (section 4).

`--hair original --hair-style ponytail` renders byte-identically to the build before this option: captures of
`l3_main_bedroom` (two fixed cameras) compared with `cmp` against a build of `agent/Hair` 4b61dddb.

## 2. Reference: the Doppelgänger's braid

Underworld ships a braid of its own: the Doppelgänger, `pc-w\co_doppelganger.drm` (skinned actor,
`docs/formats/cinematics/actors.tsv`). It is the artistic reference: same game, same artists, same skeleton.
Measured with `ou-lara-hair` (`tools/hair/lara_hair_dump.cpp`) on its bind pose [O]:

| Part | Source | Measurement |
|---|---|---|
| Plait | model 2 submesh 4, material 7074, texture 2214 (opaque, 853 vertices; bones 17, 116..122) | 119.2 units long (y 36.7 → 155.9) |
| Width / thickness | same | width 11.4 at the top → about 5.5 at the bottom (y 46-50: 11.1; y 140-144: 6.2); thickness 8 → 3.7 |
| Tie band | model 2 submesh 3 (body material 7073, texture 2210) | y 153.1-156.8, 7.1 wide |
| Tuft | model 2 submesh 0 alpha cards (material 7070, texture 2205; bones 121-123) | 29.2 units (y 156.4 → 185.6), up to 8 wide |
| Whole braid | | 148.9 units; the tie at 0.80 of the length |
| Plait period | texture 2214's V repeats every 20 units with about 5.8 lobes per side | ≈ 10.4 units per crossing cycle |
| Chain | bones 116..123, spacing 20.43 (Lara: 116..122, 116 at y 39.4) | head bone 17 identical to Lara's (0, 7.96, 448.11) |
| Colour | 2214 mean RGB (72.8, 11.3, 2.7), 2205 (28.6, 0, 0): dark red | Lara's card texture 306: (49.4, 34.3, 23.1) |

The Doppelgänger skeleton has 154 bones: one more chain bone (123) than Lara, so its front-lock chains are Lara's
index + 1.

## 3. Strand braid (`hair != original`)

`src/hair/LaraBraid.{hpp,cpp}`, parameters `assets/hair/lara_braid.json` (embedded at build time).

* **Groom.** `generateLaraBraidGroom` builds Lara's normal groom and replaces its `ponytail` group (same index, name
  `ponytail:braid`) with the braid group. Scalp groups are unchanged: they already converge into the tie, which is
  where the braid starts. Collider masks and quality presets keyed by the group name apply as before.
* **Guides = the braid's centre line.** 96 guides of 64 points trace the same 165-unit rope. They share a
  centre line so contact cannot send separate parts of the braid down opposite sides of the back. It starts bending
  at the rear rim of the tie. Only the first 6 units beyond the rim are pinned to head bone 17.
  The plait leaves the band in the centre, sweeps toward Lara's right shoulder blade, then hangs down
  the right side of her back. The lower braid and tip are not pinned to the shoulder or torso.
  Only local contact displaces the rope: an arm or accessory extending farther back no longer sets the bend
  at the band. The arc and tail are free to swing under gravity.
  The tie travels with the head, but the lower braid trails turns and swings on after the head stops.
  Changes in speed drive this swing, not a looping animation or a constant pull during steady travel.
* **Rendered strands = three plaited bundles.** Each guide has 31 follow strands. A follow strand belongs to bundle
  `k = (guide + f) % 3`, so the first follow layer already contains all three bundles. Its position within the
  bundle is a small disc offset. The follow pass places it on a 3-strand plait
  around the guide in the guide's local frame (`hairBraidOffset`, `src/render/vk/shaders/hair_common.glsl`; CPU
  mirror `braidOffset`, `src/hair/RefSolver.cpp`):
  lateral `W·sin(2πs/P + 2πk/3)`, depth `0.56·W·sin(4πs/P + 4πk/3)`, bundle radius and `W` tapering towards the
  tie, a slight per-strand phase jitter. Over the first 6% of the length a single filled lock at the head band
  divides into the three bundles. They gather at the lower tie and open into a curved tuft with staggered ends. Strand colour,
  roughness and thickness match the ponytail.
* **Group data.** `hair::Group::followBraid` (x = plait cycles over the length, y = tie fraction; the struct's last
  field) travels in the follow uniforms' `limits.yzw`; the plait half-width reuses `followCurl`, the taper
  `followTipSpread`. The binary groom sets header flag bit 0 and appends the vec2 per group only when a group has a
  braid, so grooms without one keep their v1 bytes and hash. JSON writes `followBraid` only for braid groups.
* **Strand silhouette.** The [Anniversary rear view](https://tombraiders.net/stella/walks/TRAwalk/screenshots/caves4.jpg)
  and [classic TR2](https://tombraiders.net/stella/walks/TR2-classic/screenshots/greatwall1.jpg) guide the proportions:
  a broad plait falling close to the nape, a sideways sweep and a loose tip. The strand version is about
  14 units wide near the head and 8 near the lower tie. Original quality retains the mesh described in section 2.
* **Deviation: the plait period is 36 units, not 10.4.** With 64 points per strand this gives about 14 samples
  per cycle. The depth wave runs twice as fast, so a 20-unit period gave only 4.2 samples per depth wave and
  visible sawteeth from the side. The painted reference would give only 2.2. The strand plait is looser.

## 4. Original-hair braid (`hair == original`)

`hair::addLegacyBraid` (`src/hair/Legacy.cpp`) builds a copy of Lara's scene model with the Doppelgänger's braid in
place of her ponytail cards. `StreamedScene::build` (`src/app/game/main.cpp`) uses it while the braid is selected and
the legacy hair is visible, cached per outfit.

1. Lara's ponytail = the card triangles whose three vertices are at least 50 % weighted to chain bones 116..122;
   they are removed.
2. From the Doppelgänger: every submesh that is mostly on its chain (the plait) whole, plus, elsewhere, the triangles
   whose three vertices are at least 50 % on 116..123 (tie band, tuft cards).
3. Retarget: each vertex moves by the weighted sum of (Lara bind − Doppelgänger bind) of its bones; bone 123 rides
   122 rigidly, bones above 123 map to index − 1. The braid is skinned to Lara's chain bones, so the original chain
   cloth (gameplay `HairSim`, cutscene `ChainCloth`) swings it.
4. Recolour: the plait and tuft textures are dark red. Each texel becomes Lara's card mean colour × its own
   brightness relative to the texture's mean red (new texture ids, RGBA8). Materials are cloned with the new
   texture ids; the plait's material class multiplies by a tint in `psParams[0..2]`, which is set to 1 so the
   recoloured texture shows as is. The tie band keeps the body texture.

If the Doppelgänger model cannot be read, the game logs a warning and keeps the ponytail.

Cutscenes draw the scene's Lara meshes, so both braids also appear in cutscenes (checked in `030_med_yacht` frame 251).
In Underworld's own cutscenes the Doppelgänger is drawn as a dark silhouette, so her braid's shape is hard to see
there; the original-hair braid on Lara is that mesh, recoloured, and serves as the in-game side-by-side reference.

## 5. APPEARANCE menu and live switching

pause → AUDIO/VISUAL → APPEARANCE has OUTFIT, HAIR STYLE and HAIR QUALITY. The pause ring has no free slot, hence
the AUDIO/VISUAL list. OUTFIT opens the EXTRAS OUTFITS list with its rules (unlocked outfits only, `Action::Outfit` →
`World::wear` and a profile save); it is greyed while rewards are unavailable.

All three apply without a level reload:

* **Outfit**: the scene rebuilds with the new outfit's meshes, and in the same loop iteration the hair controller
  switches to that outfit's groom (`Controller::useOutfit`) and resets the simulation; legacy cards are hidden for
  strand hair or swapped for the braid as the new outfit needs.
* **Hair style**: the strand groom key is `<outfit>#braid`; a style change resets the simulation. For original hair
  the scene rebuilds with or without the braid model.
* The first use of an outfit + style generates its groom synchronously on the main thread (a one-frame hitch);
  afterwards it is cached.

## 6. Other braids (reference only)

No assets from these are used; they show the look players asked for. None simulates strands: as far as we know this is
the first strand-simulated braid for Underworld, and it is generated, not modelled.

* Nexus, Tomb Raider: Underworld mod 40, "Long Ponytail and braid and doppelganger ponytail":
  https://www.nexusmods.com/tombraiderunderworld/mods/40
* Nexus, Tomb Raider I-III Remastered mod 121, "Real Braid for Lara" (uses the TRU Doppelgänger's braid):
  https://www.nexusmods.com/tombraidertrilogyremastered/mods/121
* Nexus, Tomb Raider IV-VI Remastered mod 2 (braid hairstyle):
  https://www.nexusmods.com/tombraidertrilogy2remastered/mods/2
* Core Design community animated braid mod: https://core-design.com/community_tombraiderbraidmod.html

## 7. Verification

Original 0.76.0 captures, before the band and plait changes above: private KWin, Vulkan, Debug build (Khronos
validation on), `l3_main_bedroom` and `030_med_yacht`:

* Strand braid (`--hair high --hair-style braid`) and original braid from behind, close behind and from the side; a
  300-frame running sequence (run, turn right and left, stop) with the strand braid swinging and staying plaited.
* APPEARANCE flow at `--hair high` and `--hair original`: outfit casual → wetsuit warm → jungle shorts, then hair
  style braid → ponytail, all from the pause menu, one capture after each switch. No crash, no validation errors,
  the hair stays on the new outfit after every switch.
* `--hair original --hair-style ponytail` captures are byte-identical to the build before this option.

## 8. Tests

`tests/test_hair_braid.cpp` (in `ou_hair_tests`): config parse/validation/round trip, clearance at the tie,
a common rope, no deflection by an out-of-reach arm, first-layer width, bundle separation between the ties,
the binary/JSON formats keeping `followBraid`,
the braid groom for three outfits (valid, deterministic,
other groups identical to the ponytail groom, length 165 ± 3 %, width at the top and near the tie within tolerance
of section 2, clear of colliders), and the original-hair braid model on Lara (ponytail removed, braid present,
retargeted to Lara's chain).
