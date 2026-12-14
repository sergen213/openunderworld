# Strand hair: known issues and open work

What strand hair does not do yet, or does wrong, on `agent/Hair` (2026-12-13). Each entry says what you would see,
what the evidence is, and where the details live. When an item is fixed, update its owning document and delete the
row here. Tags: **[O]** observed, **[I]** inferred, **[U]** unknown.

None of these items affect `hair = original` (the default), which renders byte-identically to the build before strand
hair (`TRESSFX_5_INTEGRATION.md` "Technical decisions").

## Look

| # | Issue | Evidence | Owner doc |
|---|---|---|---|
| L1 | **Close-up quality pass still in progress.** In direct sun, the crown reads lighter and more golden than the original cards (crown box Y 77 against 68 on the yacht deck), and dark gaps show between the swept-back clumps. In cutscene 030 frame 251 the front locks fan out in front of the ear. | [O] `LARA_GROOM.md` "Open points"; captures in `hair-research/HairLook/shots/` | `LARA_GROOM.md`, `MARSCHNER_SHADING.md` §5 |
| L2 | **Cutscene hair a little dark; Ultra colour not tuned.** High: bedroom 1.09 / ΔE 0.5, yacht 1.06 / 2.9 (in tolerance), cutscene 030 f251 0.86 / 3.1 (2 % below the ±12 % band: there the hair gets only ambient light and a quarter of the strand pixels are near black). Ultra (blended): bedroom 1.15, cutscene 0.78, outside the band. The thin original lock in front of the ear is not reproduced, and a few short wisps touch the top of the ear in close-ups. | [O] `MARSCHNER_SHADING.md`, `hair-research/HairLook3/shots/pair_*_a00_*.png` | `LARA_GROOM.md` |
| L3 | **Blended transparency costs more and is a little less steady under FSR.** `hair_transparency blended` (auto on ultra and cinematic) softens edges, tips and thin strands and is the steadiest path without an upscaler (frame-to-frame change 3.3 % against 4.1 % opaque), but with FSR balanced it changes 2.4 % per frame against 1.9 % opaque, and it adds 0.4–2.2 ms of hair drawing at 4K. High and adaptive therefore stay opaque by default. | [O] `OIT.md` §5 (`hair-research/HairOit/flick/`, `t4k/`) | `OIT.md` |
| L5 | **Reflections show simplified hair.** RT reflections show ~1–2 k traced tubes with a flat groom albedo, without Marschner lobes. | [O] `RAY_TRACING.md` "Limits" | `RAY_TRACING.md` |
| L6 | **Local lights shade the hair only roughly.** The game's slot lights reach the hair as SH lobes plus one key highlight. Only the sun has full Marschner direct lighting and a shadow. | [O] `MARSCHNER_SHADING.md` §7 | `MARSCHNER_SHADING.md` |

## Ray tracing and shadows

| # | Issue | Evidence | Owner doc |
|---|---|---|---|
| R1 | **Hair is not fully ray traced.** Primary visibility is rasterised. The sun's hair shadow always comes from the deep opacity map, even under RT sun shadows: tracing the tubes there cost +1.25 ms (trace) / +2.1 ms (scene) at 4K. RT AO / GI leave the hair out. Only local-light shadows and RT reflections trace the hair, through a proxy of procedural tubes over a strand subset. | [O] `RAY_TRACING.md` "Rays", "Profile" | `RAY_TRACING.md` |
| R2 | **Hair in water reflections is not shown on screen yet.** The Enhanced ocean pass does not trace reflection rays, so the sea cannot show the hair tubes. With Lara in the sea, hair RT on vs off changes ~100 pixels, all from the ocean's own reflections. The raster planar reflection view (shared by tru.exe's water reflection and the monitor / mirror pass) does draw the strands (`VkRenderer.cpp` `hair_.drawMain` with `refl.camera`), but no capture shows them there yet. A mirror or glass surface next to Lara is still needed as proof. | [O] `RAY_TRACING.md` "Limits"; [I] planar path from code only | `RAY_TRACING.md` |
| R3 | **Without RT, local lights cast no hair shadow.** The deep opacity map covers only the sun. The original's spot-light PSSM tiles still draw the strands. | [O] `DEEP_SHADOWS.md` "Limits" | `DEEP_SHADOWS.md` |
| R4 | **A strand flung far from the head casts no sun shadow there.** The deep map covers the groom's bind bounds × 1.5, so a hard landing can throw a strand outside it. | [O] `DEEP_SHADOWS.md` "Limits" | `DEEP_SHADOWS.md` |

## Performance

| # | Issue | Evidence | Owner doc |
|---|---|---|---|
| P1 | **4K face close-up is over the spec's GPU target from medium up.** RT off: medium 0.84, high 1.62, ultra 2.67, cinematic 3.72 ms. Every strand is wider than a pixel there, so the LOD keeps them all, and the cost is triangle setup and depth writes of ~1.75 M thin triangles per pass (high). The gameplay camera is within the targets at every preset with RT off. With RT full, medium on the yacht is 0.03 ms over because of the deep map. `adaptive` holds a budget in close-ups by thinning the strands. | [O] `PERFORMANCE.md` §2 "4K on the merged tree", §4 | `PERFORMANCE.md` |
| P2 | **First use of an outfit + hairstyle stutters; how long is not measured.** The groom is generated synchronously on the main thread (`hair::Controller::useOutfit`) at the level load or on the first APPEARANCE switch, then cached. `ou-hair-groom` takes ~0.3 s per outfit in a Release build (~5 s in Debug), DRM read included. The in-game hitch has not been timed. | [O] `BRAID.md` §5, `ASSET_PIPELINE.md`, `LARA_GROOM.md` "Silhouette check"; [U] in-game duration | `BRAID.md` |
| P3 | **The self-test's GPU budget check only warns.** At 1280×720 the high preset averaged 1.545 ms of hair GPU time against the 0.80 ms target (self-test scene: no level geometry, camera behind the head, so every strand is drawn). | [O] `TEST_RESULTS.md` 2026-12-13 final run | `TEST_RESULTS.md` |

## Simulation and collision

| # | Issue | Evidence | Owner doc |
|---|---|---|---|
| S1 | **The SDF collision body is a smooth union of capsules, not Lara's real body.** Her body submeshes are open at the neck, arm and waist seams and are CPU-skinned. Closing and decimating them per outfit has not been done. | [O] `SDF_COLLISIONS.md` §3 | `SDF_COLLISIONS.md` |
| S2 | **No water currents.** `Instance::waterFlow` stays 0 because no current source exists yet. | [O] `UNDERWATER_SIMULATION.md` "Inputs" | `UNDERWATER_SIMULATION.md` |
| S3 | **The strand braid is looser than the painted reference.** Its 32-unit period gives 6.8 samples per depth wave at 64 points per strand. Matching the Doppelgänger's ~10.4 units would give only 2.2, producing angular turns from the side. | [O] `BRAID.md` §3 | `BRAID.md` |

## Platform, tools, packaging

| # | Issue | Evidence | Owner doc |
|---|---|---|---|
| T1 | **Vulkan only.** OpenGL always shows the original hair cards. | [O] `Renderer::hairStatus` default "OpenGL: original hair" | `ENGINE_ARCHITECTURE.md` §2.7 |
| T2 | **Tested on one GPU and driver only:** RX 7900 XTX, RADV Mesa 26.3.2. | [O] `TEST_RESULTS.md`, `PERFORMANCE.md` | this file |
| T3 | **Editor Hair & Groom panel not done.** The editor (separate repository) needs to fill `hair::Frame` in its own frame build and register a panel. That waits until the engine hair lands on the editor's `int/editor` branch. Until then the editor shows the original hair. | [O] `ENGINE_ARCHITECTURE.md` §1.9, §2.10 | `ENGINE_ARCHITECTURE.md` |

| T5 | **Fixed:** `third_party/tressfx/LICENSE.txt` (and the other vendored licences) now installs to `share/licenses/openunderworld/<dep>/` (CMakeLists.txt install rules; checked with `cmake --install`). | [O] | `LICENSING.md` |
| T6 | **One character.** The deep map and the hair BLAS each hold one groom. Only Lara has a groom generator. | [O] `VkHairDeep.cpp` bounds cache, `RAY_TRACING.md` "Limits" | `MULTI_CHARACTER_ROADMAP.md` |
