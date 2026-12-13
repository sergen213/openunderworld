# Hair asset pipeline

How strand grooms are made, stored, checked and edited. Code: `src/hair/Groom.{hpp,cpp}` (asset, formats, validation),
`src/hair/Binding.{hpp,cpp}` (skeleton binding, `SKELETAL_BINDING.md`), `src/hair/LaraGroom.{hpp,cpp}` (Lara's generator,
`LARA_GROOM.md` "Generated groom"), `tools/hair/ou-hair-groom/` (CLI), `tools/hair/blender/` (Blender add-on).

## The asset: `hair::Groom`

| level | contents |
|---|---|
| `Groom` | `version`, `name`, `skeletonBones` + optional `boneBind` (bind positions of the authoring skeleton), `groups`, `colliders`, `presets` |
| `Group` (one TressFX asset) | `pointsPerStrand` (power of two, 4..64), `minQuality` (lowest hair quality that draws it), guide strands `restPositions` (`vec4`: xyz bind-pose model space, w = inverse mass, 0 = pinned root), per guide 1..16 bone influences (`influenceCount`, `influenceBone` / `influenceWeight` at a fixed stride of 16), optional scalp triangle + barycentrics, optional root UV, follow strands (`followPerGuide`, `followRootOffsets`, `followTipSpread`, `followCurl`), `SimParams`, `Material` |
| `Collider` | sphere or capsule; `p0` rides `bone`, `p1` rides `bone1`; `radius`; `groupMask` (bit i = collides with group i) |
| `Preset` | `name`, `quality` (1 low .. 5 cinematic), `guideFraction`, `followCount` |

Units: game units (316.056 per metre), +Z up, the character faces −Y, +X is her left. Gravity in m/s².

**LOD order.** Guides are stored in a deterministic shuffled order (`hair::shuffleForLod`, splitmix64): a level of
detail keeps the *first* N guides of each group and the first k follow strands of each guide, so changing quality never
reorders or re-seeds strands (no popping from reshuffles; the simulation can keep the prefix it already has).
`lodGuides(group, preset)` = ⌈fraction × guides⌉ (≥ 1); `stats(groom, &preset)` gives guides / strands / vertices.
[I] When a preset keeps few guides the backend may scale follow offsets by 1/√fraction to keep the volume.

**Follow strands.** `followStrand()` is the CPU reference of the follow pass: point k = guide point k + offset ×
(1 + tipSpread × s) + curl × s × (a cos(φ + 6πs) + b sin(φ + 6πs)), s = k / (n − 1), a = offset direction,
b = tangent × a, φ = 2π × offset.w. Offsets lie in the plane perpendicular to the root tangent (TressFX 4.1
`GenerateFollowHairs` scheme, our own code).

## Formats

| format | use | notes |
|---|---|---|
| binary `.ouhair` | runtime cache | magic `OUHAIRGR`, version, then fields in a fixed order; every array is `u32 count, u32 element size` + data at a 16-byte boundary; little-endian; FNV-1a 64 checksum at the end. `saveBinary` is deterministic (same groom → same bytes). `loadBinary` checks magic, version, element sizes, counts, bounds, alignment, trailing bytes, checksum, then `validate()`. |
| JSON | description / interchange | `"format": "ou-hair-groom", "version": 1`; arrays flattened (`restPositions` = x, y, z, w, …). Same content as the binary; `loadJson` validates. |
| TressFX 4.x `.tfx` / `.tfxbone` | import / export | `.tfx` header = `third_party/tressfx/TressFXFileFormat.h` (MIT, vendored unmodified); `.tfxbone` = what `TressFXAsset::LoadBoneData` reads (bone names, then 4 × {bone, weight} per strand). Import options: scale and Y-up → Z-up. Strands with duplicate points are respaced along their length, strands with no length dropped (both occur in AMD's own Ratboy sample). Export writes the first 4 influences renormalised (TressFX 4.x limit). 4.1 and 5.0 binary layouts are not assumed identical: 5.0's (UE-only) format is not read. |

Saving goes through a temporary file and a rename (`saveFile`), so an interrupted write never leaves a broken groom.

**Versioning.** `kGroomVersion = 1`. A future version adds an upgrade step in `loadBinary` / `loadJson` (read old,
convert, validate); writers always write the current version.

**Validation** (`hair::validate`, also run by every loader): group count ≤ 32; pointsPerStrand; array sizes; finite
positions, parameters, offsets; roots pinned; no zero-length segment; influence count 1..16, weights ≥ 0 summing to 1
(± 1e-3), unused slots zero, bone < skeletonBones; barycentrics inside the triangle; collider kind / radius / bones;
preset fraction and quality. Errors name the group, strand and point.

## `ou-hair-groom`

```sh
ou-hair-groom generate <gameDir> <outDir> [--outfit NAME|all] [--params FILE] [--json]   # Lara: <outfit>.ouhair (+ .json)
ou-hair-groom validate <groom> [--bones N]
ou-hair-groom stats <groom>                                    # per group lengths, master + per-preset totals
ou-hair-groom convert <in> <out> [--lod-shuffle SEED]          # .json <-> binary; shuffle authored grooms into LOD order
ou-hair-groom export <groom> <out.obj|out.ply> [--preset NAME] [--follow]   # polylines for inspection
ou-hair-groom preview <gameDir> <outfit> <groom|-> <outDir> [--preset NAME] [--size N]
ou-hair-groom tfx-import <in.tfx> [in.tfxbone] <out> [--scale S] [--y-up] [--bone-names a,b,..] [--group NAME]
ou-hair-groom tfx-export <groom> <groupIndex> <out.tfx> [out.tfxbone]
```

`preview` renders front / side / back / top views (CPU rasteriser, framing and background of
`tools/hair/lara_hair_report.py`): `original_<view>.png` (the game's head, cap, tie and alpha-tested cards),
`groom_<view>.png` (head, cap and tie with the strands of a preset, default `high`, follow strands included) and
`compare_<view>.png` (both side by side). `-` instead of a groom file generates one in memory. Output goes wherever
`<outDir>` points: keep it out of the repository (it contains game-derived images).

## Regenerating Lara's groom

```sh
cmake --build build --target ou-hair-groom
build/ou-hair-groom generate "<game dir>" <scratch>/grooms --outfit all --json   # ~0.3 s per outfit (Release)
build/ou-hair-groom preview "<game dir>" lara <scratch>/grooms/lara.ouhair <scratch>/preview_lara
```

The game does the same at runtime (`hair::loadLaraHairSource` + `hair::generateLaraGroom` with the embedded
`assets/hair/lara_groom.json`), so nothing generated is shipped. Debug and Release builds produce identical bytes
[O: `cmp` of both builds' `lara.ouhair`].

## Blender (Linux-native authoring)

Blender's hair curves (Curves object, Blender ≥ 4.2; tested headless with 5.3.1) replace Maya's XGen for editing.
Add-on: `tools/hair/blender/ou_hair_groom.py` (File > Import / Export > OpenUnderworld groom), also a headless script.

```sh
ou-hair-groom convert lara.ouhair lara.json
blender -b --python tools/hair/blender/ou_hair_groom.py -- import lara.json --save lara_groom.blend
# ... edit in Blender: comb, cut, add curves, move collider empties ...
blender -b lara_groom.blend --python tools/hair/blender/ou_hair_groom.py -- export edited.json [--scalp MESH] [--candidates 17]
ou-hair-groom convert edited.json edited.ouhair --lod-shuffle 1     # validate + LOD order
ou-game --hair-groom edited.ouhair ...                               # dev flag (Controller), see ENGINE_ARCHITECTURE.md §3
```

| step | what happens |
|---|---|
| coordinates / units | game units ↔ metres by 1 / 316.056; axes are the same (+Z up, character faces −Y = Blender's front view) |
| groups | one Curves object per group in collection `ou_groom`; group order kept in `ou_group_index` (collider masks) |
| parameters | group parameters (sim, material, follow, pointsPerStrand, minQuality) as JSON custom property `ou_group`; skeleton bind positions, name, presets on the collection (`ou_groom`) |
| binding | per-curve attributes `ou_influence_count`, `ou_bone_<i>`, `ou_weight_<i>`; curves without weights (newly drawn) get the nearest candidate bone (default the head 17) |
| triangle attachment | `--scalp MESH`: closest loop triangle of that mesh (BVH) + barycentrics per root |
| resampling | curves with a different point count are resampled by arc length to `pointsPerStrand` (root pinned); curves edited in place keep their points |
| follow strands | kept while the curve count is unchanged, regenerated (seeded) otherwise |
| colliders | sphere empties (capsules: two), radius = display size; positions and radii are read back |

Verifying the pipeline: `blender -b --factory-startup --python tools/hair/blender/test_roundtrip.py -- in.json out.json`
imports, adds a curve, exports with and without a scalp proxy and checks positions (≤ 1e-3 units), binding, follow
offsets, triangle attachment and colliders; `ou-hair-groom validate out.json` must pass.

## Tests

`ou_hair_groom_tests` (`tests/test_hair_groom.cpp`, suites `HairGroom*`): validation catches each class of bad data,
binary / JSON round trips are exact and deterministic, corruption is rejected, `.tfx` round trip and Y-up conversion,
resampling keeps length and ends with even spacing, LOD prefix ordering is stable and keeps strands intact, skinning and
re-binding, nearest-bone and triangle binding, follow strands. `HairGroomLara.*` needs `OU_GAME_DIR` (skips without):
every outfit generates a valid groom, deterministic bytes, ponytail length / width, roots rigid on the head, preset
strand totals inside spec §27.
