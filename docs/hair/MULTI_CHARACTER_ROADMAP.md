# Strand hair beyond Lara: roadmap

Phase 1 gives strand hair to Lara only. This page lists what already supports more characters, what assumes one, and
the order to extend it in. Status: **planned**, nothing here is built beyond Phase 1. Tags: **[O]** observed in code or
docs, **[I]** inferred, **[U]** unknown.

## 1. Candidates in Underworld

Characters whose hair or cloth the original game simulates in cutscenes, through `cine::ChainCloth` with each
character's own cloth data (CHANGELOG 0.72.0, `src/app/game/Cinematic.cpp` `cine::actorCloth`):

| Character | Model (`docs/formats/cinematics/actors.tsv`) | Where | Why it is a good next step |
|---|---|---|---|
| Doppelgänger | `pc-w\co_doppelganger.drm` | late cutscenes | same skeleton as Lara plus one chain bone (bone 123), so her braid has already been measured and generated (`BRAID.md` §2–3) [O] |
| Amanda | `pc-w\co_amanda.drm`, `pc-w\amanda.drm` (render model 6070) | 060_med_natla, 070_med_dive and others | long simulated hair in the original [O] |
| Natla | `pc-w\co_natla.drm` (render model 7120) | 060_med_natla and later | simulated hair and cloth in the original [O] |
| Others with hair cards (Zip, Alister, Winston, ...) | `actors.tsv` | cutscenes | short or no simulated hair; low value [I] |

Lara stays the only character on screen in play. Other characters with hair appear in cutscenes [I: from
`actors.tsv`].

## 2. What already handles several characters

| Part | State | Evidence |
|---|---|---|
| Renderer contract | `hair::Frame::instances` is a span of `hair::Instance` (groom, palette, world matrix, environment) | [O] `src/hair/HairTypes.hpp` |
| GPU simulation and drawing | `VkHair` keeps one resource set per instance and simulates and draws each one | [O] `VkHair.cpp` `beginFrame` (`live_` sized to `instances`) |
| Groom asset | any number of groups, materials and colliders; binary, JSON and `.tfx` import (AMD's Ratboy samples import) | [O] `ASSET_PIPELINE.md` |
| Skeletal binding | 1–16 bone influences per root, nearest-bone binding, triangle attachment for roots on deforming skin, rebinding between skeletons | [O] `SKELETAL_BINDING.md` |
| Collision | colliders per groom (capsules, spheres) with group masks; the SDF proxy is built from them | [O] `SDF_COLLISIONS.md` §3 |
| LOD | screen-coverage fraction per instance and view | [O] `CONTINUOUS_LOD.md` §3 |
| Authoring | Blender add-on: import and export grooms, nearest-bone and triangle binding | [O] `ASSET_PIPELINE.md` "Blender" |

## 3. What assumes one character

| Part | Assumption | Change needed |
|---|---|---|
| `hair::Controller` | builds one instance, Lara's, from the player outfit; reset rules follow her | one entry per character: groom key, palette source, environment inputs; cutscene actors from `Cinematic.cpp` |
| Groom generator | `generateLaraGroom` reads Lara's hair cap, cards and tie and her chain bones 116–152 | a per-character generator or an authored groom per character (Blender add-on); parameters next to `assets/hair/lara_groom.json` |
| Legacy hair hiding | `hair::stripLegacyHair` picks the card submeshes by material and Lara's hair bones (113–152) | a card rule per character model |
| Deep opacity map | one map, with the bounds of one groom cached in `HairDeep::beginFrame` | one map per instance, or an atlas; a bounds cache per groom (`DEEP_SHADOWS.md` "Limits") |
| Hair BLAS | one BLAS and one TLAS instance for all hair; 8 reserved geometry-record slots | either one geometry per group of every instance (the slot count limits this) or one BLAS per instance (`RAY_TRACING.md` "Limits") |
| Adaptive budget | one `lodScale` for the frame | share the budget across instances, nearest first [I] |
| Self-test | Lara's outfit model, one readback layout | a second groom in the scene; readback per instance |

## 4. Order of work (planned)

1. **Doppelgänger in cutscenes.** She shares Lara's skeleton and her braid is already generated, so this mainly
   exercises the multi-instance paths: a second instance in `Controller`, a per-instance deep map and BLAS geometry.
2. **Per-instance shadows and RT.** Deep map per instance, BLAS geometry per instance. Measure the cost with two grooms
   on screen.
3. **A groom source that is not Lara's generator.** Either generalise the card-to-strand generator to any hair-card
   model, or author Amanda's groom in Blender against her skeleton. Pick after trying the generator on her cards [U].
4. **Amanda and Natla.** Collision proxies from their skeletons, cards hidden per model, colour calibration against
   their textures as in `MARSCHNER_SHADING.md` §5.
5. **Budget across characters.** Adaptive LOD shared over the instances.

The editor's Hair & Groom panel (`KNOWN_ISSUES.md` T3) is the natural place to author and tune these grooms once the
engine hair is on the editor's branch.
