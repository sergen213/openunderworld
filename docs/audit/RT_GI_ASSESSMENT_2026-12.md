# Ray tracing and global illumination: technical assessment (2026-12)

Initial assessment for the ray-traced lighting work on branch `agent/RtGi`. Evidence labels as elsewhere in the docs:
[O] observed (code read or measured on this machine), [I] inferred, [U] unknown. Measurements: RX 7900 XTX (24 GB), RADV
Mesa 26.3.2, Vulkan 1.4.363, Release build of `main` a8678f42, 3840×2160 output, the user's configuration with frame
generation off (FSR balanced: 2258×1254 render resolution, `rt full`, `rt_quality high`, `ao rt`), 300 frames per scene,
`OU_VK_PRESENT_STATS`, in a private headless KWin.

## 1. Current rendering architecture [O]

- Two backends behind `render::Renderer`: OpenGL 4.6 (`gl/GlRenderer.cpp`) and Vulkan 1.3+ (`vk/VkRenderer.cpp`, dynamic
  rendering, one 7000-line file). Forward renderer. No G-buffer; with RT or CORTAO a depth + octahedral-normal pre-pass.
- Surfaces are drawn with the game's own D3D9 pixel shaders translated to GLSL (`ShaderTranslate.cpp`,
  `OriginalShading.cpp`); a small generic shader (`scene.frag`) is the fallback. Lighting of a level-mesh pixel:
  `albedo × (Σ ≤6 slot lights + sun + light map × scale + g_Ambient) + specular`, then fog. Dynamic objects take an L2
  SH probe instead of the light map.
- Frame order (Enhanced, RT full): vertex uploads + BLAS refits → water compute → TLAS update → shadow atlas → planar
  reflection → sky/exterior → opaque pre-pass → **AO / GI compute** → opaque colour (rays traced in the fragment
  shaders) → water → blended → post → FSR 3.1 → overlay.

## 2. Existing ray tracing: what it really is [O]

It is genuine hardware ray tracing, not a screen-space imitation: `VK_KHR_acceleration_structure` +
`VK_KHR_ray_query`, one BLAS per moving mesh, merged static BLASes, one TLAS (masks: 1 solid, 2 water, 4 sun casters,
8 detail casters), alpha test in the candidate loop through a 4096-slot bindless texture array. `OU_VK_NO_RT=1` or a
device without the extensions falls back to the shadow map and says so (`rtStatus().reason`). OpenGL has no RT and
reports it.

| Feature | Real rays? | State |
|---|---|---|
| Sun shadows | yes, 1–4 rays per pixel in the fragment shader, cone tan 0.012 | works; 2×2-quad average only, no temporal filter |
| Local-light shadows | yes, first 4 shadow lights per object, 15-unit disc | works; translated shaders only |
| Water reflections | yes, one mirror ray | works; water only |
| RT AO | yes, half resolution, 1 ray, temporal + à-trous | works |
| "RT GI" | yes, but see below | **one bounce of the sun only** |
| Glossy reflections on other surfaces | no | absent |
| World-space radiance cache, multi-bounce | no | absent |

## 3. Why it does not look ray traced [O]

1. **The GI only knows the sun.** A GI ray's hit is shaded `texture × vertex colour × sun × sun visibility`
   (`rt_indirect.comp`). The 560 point and spot lights, the sky, and every further bounce contribute nothing. 59 of 82
   units have no sun at all: there the pass bounces a made-up grey sun (`vec3(0.7)`, fallback direction).
2. **GI rays stop after 2000 units (about 7 m)** and then count as sky: `0.15 × fog colour`, black in several units.
3. **Arbitrary gains**: bounce × 1.5 (`kGiStrength`), AO strength 0.85, and reflection hits lifted with grey.
4. **Double counting**: the traced bounce is added on top of the baked fill (light map, g_Ambient, SH probes), which
   already is the designers' indirect light. So the traced term had to stay small to not wash scenes out.
5. **Receiver albedo is guessed**: one extra primary ray per half-res pixel fetches a single texture layer; the
   translated multi-layer materials differ (the reason for the grey lift in reflections).
6. **No roughness-dependent reflections**; nothing but water reflects.

## 4. Lighting data facts that shape the design

- Light attenuation is an authored 256-texel curve per light over d / radius (239 linear, 307 custom, 0 quadratic), hard
  zero at the radius [O]. Direct light keeps these curves: they are the level designers' intent. Inverse-square falloff
  enters through transport: bounced light is traced geometrically.
- Light maps are a fill / sky / occlusion layer, not the run-time lights' direct term (vertex-sampled correlation with
  predicted direct light ≈ 0 in 4 of 6 units, 0.28 with the sun in the jungle) [O measured, I reading]. Shading hits
  with sun + local lights therefore does not double count; the *receiver's* baked fill is what overlaps traced GI.
- No sky radiance record exists; per unit there is a fog colour and an ambient colour [O]. No emissive flag in
  materials; fire is additive sprites paired with effect lights [O].
- Material roughness / specular data: audit in progress [U].

## 5. Baseline performance [O]

Frame time mean / p95 (ms), 4K output:

| Scene | RT off + CORTAO | RT full (existing) | of which AO/GI pass | scene pass |
|---|---|---|---|---|
| l2_cliffclimb deck (sea) | 4.97 / 5.69 | 10.35 / 11.26 | 1.46 | 5.1 |
| l2_junglehub (jungle) | 4.99 / 6.60 | 20.86 / 21.80 | 2.68 | 16.8 |
| l3_main_bedroom (torch-lit interior) | 2.62 / 2.82 | 5.47 / 5.84 | 1.06 | 3.3 |
| l1_kraken_room (dark hall) | 4.07 / 6.65 | 6.93 / 10.52 | 1.04 | 4.3 |
| l4_temple (temple, foliage) | 3.65 / 3.79 | 15.95 / 15.68 | 2.83 | 12.2 |
| l1_seafloor (under water) | 6.00 / 7.79 | 11.19 / 14.09 | 1.55 | 6.7 |

- Acceleration-structure upkeep: BLAS refits 0.04–0.10 ms, TLAS update 0.07–0.19 ms (new per-pass timers): inside the
  0.45 ms budget. Rigid movers used to get a full BLAS rebuild every frame (19–29 per frame); they now refit
  (pixel-identical on a held cutscene frame, uploads segment −0.3 to −0.6 ms).
- **The bottleneck is the shadow rays traced inside the fragment shaders**: 4 rays per pixel × 2.8 M pixels through
  alpha-tested foliage (jungle 16.8 ms, temple 12.2 ms scene pass). Against the 0.9 ms shadow budget this needs a
  different structure, not a smaller constant.
- The existing RT at this setting misses 4K / 60 only in the jungle; it is far from the 120 and 240 Hz budgets.

## 6. Hardware and API limits

- RADV exposes ray query and the ray-tracing pipeline. Ray queries from compute and fragment shaders fit a forward,
  hybrid renderer; a ray-tracing pipeline would add shader-binding-table plumbing for no gain here. Not adopted.
- RADV hangs the GPU on non-finite ray origins / directions: every new ray needs `ouRayInputsFinite` [O, known].
- A device loss was recorded with RT + FSR frame generation at 4K (cause unknown): frame generation stays off in
  the measurements.
- NRD is not needed: the denoiser is the project's own vendor-neutral compute (temporal reprojection + à-trous).

## 7. Proposed architecture

One hit-shading function, used by every ray type, in the game's own light units (no gains):

`L(hit) = albedo × ( sun × V + Σ lights(curve, cone) × V + E_cache(hit) )`, escaping rays: sky radiance in units that
have an exterior, zero in closed interiors.

1. **Light list for rays**: the frame's 64-light table and the attenuation LUT bound to the compute passes; per hit the
   lights in reach are resampled to one shadow ray (importance by unshadowed contribution).
2. **World-space irradiance cache** (DDGI-style probe volume, two camera-centred cascades, octahedral irradiance +
   visibility moments, Chebyshev test against leaks). Probes shade their hits with the cache itself: every frame adds a
   bounce, so multi-bounce light converges over time at one-bounce cost. Screen independent.
3. **Per-pixel final gather** (the existing half-resolution pass and denoiser, kept): rays shade hits with the function
   above, so interiors receive torch light, coloured bounce and light through openings.
4. **Composite through the ambient registers**: traced irradiance replaces the baked fill inside the original shaders
   (`g_Ambient` / SH constant term), so the material's own full-resolution albedo multiplies it. Removes the
   receiver-albedo ray, the double counting and the separate AO multiply on that term.
5. **Shadows**: move sun and local-light visibility out of the fragment shaders into a denoised screen-space
   visibility pass (1 ray per pixel or less, temporal accumulation), which is what the 0.9 ms budget requires.
6. **Reflections**: glossy rays on surfaces whose material data marks specular response (after the material audit),
   hits shaded by the same function and the cache.
7. **Profiles** `quality | balanced | high_refresh`: ray counts, tracing resolution, cache update rate; per-pass GPU
   timers, ray counters and RT memory accounting printed with `OU_VK_PRESENT_STATS`; debug views per term.

## 8. Priorities

1. Hit lighting + ambient-register composite (interiors gain real one-bounce GI).
2. Irradiance cache (multi-bounce, far field).
3. Profiles, timers, ray counters, memory accounting, debug views.
4. Shadow visibility pass (the largest performance item).
5. Glossy reflections and material mapping.
6. Water / under-water integration, full-game validation, performance report.


## 9. Status after the first implementation round (2026-12-12)

Measured at 3840x2160 output, FSR balanced (2258x1254 render), frame generation off, 300 frames, RX 7900 XTX, RT
quality high, profile `quality`. Baseline = main a8678f42. Scene = GPU ms of the scene pass including the screen pass.

| Scene | Baseline scene / frame ms | Now scene / frame ms | Screen pass ms (probes + trace + filter) |
|---|---|---|---|
| l2_junglehub | 16.40 / 20.37 | 7.97 / 11.13 | 4.09 (1.04 + 2.69 + 0.36) |
| l4_temple | 12.00 / 14.79 | 8.37 / 10.76 | 4.24 (0.95 + 2.93 + 0.35) |
| l1_seafloor | 6.74 / 11.20 | 4.15 / 7.84 | 2.12 (0.13 + 1.63 + 0.36) |
| l1_kraken_room | 4.25 / 7.07 | 3.37 / 5.89 | 1.73 (0.34 + 1.04 + 0.35) |
| l3_main_bedroom | 3.30 / 5.52 | 2.83 / 4.64 | 1.92 (0.43 + 1.14 + 0.35) |
| l2_cliffclimb | 4.85 / 10.20 | 4.96 / 9.42 | 2.48 (0.58 + 1.55 + 0.35) |
| l1_ship_sinking_hall | 4.50 / 6.72 | 5.13 / 6.91 | 2.74 (0.53 + 1.85 + 0.36) |

Against the section-13 budget (Quality, RT average 6.0 ms): the screen pass alone is 1.7-4.2 ms; the fragment shaders'
remaining rays (edges, blended surfaces, reflections) are inside the scene pass and not separately timed. RT-off scene
pass is 2.30 ms in the jungle and 1.03 ms in the ship hall, so total RT cost there is about 5.9 ms and 4.2 ms (BLAS +
TLAS 0.26 / 0.12 ms included). The per-feature budgets are not met: GI trace + probes is above 2.70 ms in the jungle and
temple, reflections cost 1.1 ms (cliff) and 1.9 ms (temple) against 0.90 ms. Balanced and High refresh on the same build: jungle scene pass
5.80 / 5.32 ms (screen pass 2.55 / 2.07 ms), i.e. about 3.7 / 3.3 ms of RT against budgets of 2.8 / 1.0 ms; bedroom
scene pass 2.04 / 1.90 ms (screen pass 1.28 / 1.14 ms). Neither profile reaches its budget: the filter (0.36 ms) and
the shadow rays do not scale with the profile yet. RT memory in the jungle: BLAS 669 MiB, TLAS 2.2 MiB, screen-pass targets 78 MiB, probes 0.25 MiB.

Checks: 150 selected ctest cases pass in a hidden compositor (translator, original shading, Vulkan renderer incl. RT,
config, progress, smoke). Validation-layer run was clean for the GI passes before the shadow map and reflections were
added; not repeated since. No device loss in any run.

Added later the same day: reflection hits lit with the light table and the probe volume (temple +0.05 ms, cliff
+0.3 ms scene pass); emissive colour per material baked on the CPU and added at ray hits for constant and albedo-proportional
emitters (46 opaque materials). The first bake marked surfaces with a masked glow as full emitters (ship hall:
traced-light mean 4.5 -> 23.5 of 255); those are now classed Masked and skipped (ship hall 4.65), and emission that
depends on time or the camera bakes to 0. Bedroom mean luminance 45.0 -> 47.3 with emissive on.

Full ctest on this state, before the last emissive gate: 1398 of 1399 passed in the hidden compositor; the one failure
(`game_cine_scan_lines`) was the 1280x720 virtual output clipping its 720-row window and passes at 1920x1200.

Motion: with `--input-script` (camera turning 0.5 rad/s, Lara moving) and the upscaler off, frame 150 in the jungle
differs between two runs in 44 pixels, and between the shadow map and per-fragment rays in 1942 pixels at 3 % fuzz
(0.1 % of the frame); no trailing or lag visible at shadow edges. Bedroom while running: traced light smooth. This is
one frame of two scenes, not a video review.

Validation layer on this build (bedroom gameplay; yacht cutscene frame 700 with MSAA 4): the same single FSR SDK
format message as the baseline build, nothing from the new passes.

Open: masked / animated emitters, roughness-dependent reflections, reflections for lobe-without-cube materials,
light maps at reflection hits, water / underwater review beyond one seafloor capture, full-level and cinematic sweep,
Balanced / High refresh budgets.
