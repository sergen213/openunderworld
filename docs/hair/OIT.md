# Strand hair: blended transparency and debug views

What `hair_transparency = blended` draws, why it was chosen, what it costs, and the `OU_HAIR_DEBUG` views.
Tags: **[O]** observed (captures and logs under `hair-research/HairOit/`), **[I]** inferred.
Code: `src/render/vk/VkHair.cpp` (`drawBlended`, `drawDebug`), shaders `hair_oit_depth.frag`, `hair_oit.glsl`
(`hair_oit_composite.frag`, `hair_oit_composite_ms.frag`), `hair_strands.frag` compiled a second time with
`-DOU_HAIR_OIT` (`hair_oit_accum`), `hair_debug.vert` / `.frag`. OpenUnderworld code; the weighted blended sums follow
McGuire & Bavoil 2013 (paper only, no code taken).

## 1. What you see

| `hair_transparency` | Strands | Edges and tips |
|---|---|---|
| `opaque` | Opaque. A strand thinner than a pixel is drawn whole or not at all, chosen once per strand so that the fraction drawn is its coverage (no per-pixel or per-frame noise). | A blended pass 0.5 px wider each side adds the edge pixels and the fading tip (`MARSCHNER_SHADING.md` §5). |
| `blended` | Every strand is drawn, each fragment with its real coverage as alpha: the strand's width over the drawn width, the tip fade and the box-filtered edge. Overlapping semi-transparent strands blend without sorting. | Part of the same pass: no dither, no second soft pass. |
| `auto` | `blended` on ultra and cinematic; `opaque` on low, medium, high and adaptive (`src/config/Config.cpp` `kHairPresets`; cost: §5.1). | |

Blended hair looks softer and fuller: the thin strands and the ends of the locks fade out instead of breaking into
1-pixel lines, and the hair against the sky has no stair steps. It keeps less of the single-strand definition close up.
`hair = original` is not affected (byte-identical captures, §6).

## 2. Passes (main view only)

The opaque core and a three-pass fringe, inside the scene's main pass at the same point as the opaque hair (after the
opaque scenery, before the blended scenery: `ENGINE_ARCHITECTURE.md` §2.5 step 5):

1. **Core** (`hair_strands.frag` mode 5, scene colour + depth): the fragments of alpha 1, opaque, written to depth. The
   depth pre-pass (when AO / RT needs one) draws the same core (`hair_prepass.frag` mode 5), so AO / GI see it and the
   main pass keeps its early depth test.
2. The scene's render pass ends (`View::resume`; VkRenderer stores its colour and depth when `splitsMain()`).
3. **Nearest** (`hair_oit_depth.frag`, mode 6, one sample per pixel, no depth target): the distance (clip w) of the
   nearest fringe fragment per pixel, MIN-blended. No depth test is needed: at any pixel the hidden fringe fragments lie
   behind their occluder and the visible ones in front of it, so the nearest one is visible whenever any is.
4. **Accumulation** (`hair_oit_accum` = `hair_strands.frag -DOU_HAIR_OIT`, mode 6, the scene's samples, the scene's depth
   tested and not written): every fringe fragment (alpha below 1), fully shaded, adds colour × alpha × weight and
   alpha × weight to `accum` (RGBA16F) and multiplies `reveal` (R16F) by 1 − alpha.
5. The scene's render pass resumes (load ops LOAD).
6. **Composite** (`hair_oit_composite.frag`, fullscreen triangle scissored to the hair): the pixel's samples averaged,
   colour = accum.rgb / accum.a × (1 − reveal) over the scene × reveal (blend ONE, SRC_ALPHA; the target's alpha
   kept). Then a depth-only draw writes the nearest fringe depth where the fringe covers half the pixel or more.

Passes 3–6 run over the hair's screen rectangle (its bounding spheres projected; the whole target when a corner is
behind the eye). The planar reflection and every other view keep the opaque path. Debug views draw after the hair.

## 3. Why this method

| Method | Ordering | Memory | Overflow | Extra cost over opaque | Verdict |
|---|---|---|---|---|---|
| Opaque + per-strand dither (the `opaque` setting) | exact (depth test) | none | none | — | Stochastic: equals sorted blending on average, but sub-pixel strands show as 1-px lines; the frame-to-frame change is the highest of the measured paths (§5) |
| Per-pixel linked lists (TressFX PPLL) | exact after a per-pixel sort | unbounded fragments; a fixed node pool drops the rest | fragments lost or must be capped | one strand pass + list sort | Not built: a close-up at 4K stores millions of fragments (~1.75 M triangles per pass [O `PERFORMANCE.md` §4]) |
| ShortCut (TressFX, K nearest depths) | K nearest averaged, the rest only in transmittance | K × 4 B + RT per pixel | none (fixed K) | a depth/alpha strand pass with image atomics, a depth resolve, a colour strand pass, a resolve | The structure kept here, with K = 1 and a depth weight instead of a K-depth buffer: no atomics, no separate depth image |
| Weighted blended OIT (plain, McGuire & Bavoil) | weight function only | 10 B per sample | none | one strand pass + a composite | Built first: the ponytail centre turned dark (crown box Y 58 against 67 opaque [O `flick/blended_off`]), because without the per-pixel nearest the deep, self-shadowed layers weighed as much as the front ones |
| **Built: opaque core + nearest-relative weighted blended fringe** | front layers dominate (weight e^(−d / 0.75 units) behind the nearest; below 1/256 unshaded) | 10 B per sample + 4 B per pixel | none | the core draws in place of the opaque pass; + the nearest and accumulation strand passes − the soft pass; + two fullscreen draws over the hair | Chosen: closest to the sorted reference (§5) and the steadiest without an upscaler |

All strands of a hair share one material, so the averaging error that weighted methods make between layers of different
colour is small here; what remained was the depth order of light and self-shadowed layers, which the nearest-relative
weight fixes. [I] A ShortCut colour pass would cost the same as the accumulation pass here (both shade every fringe
fragment the depth test keeps); its depth pass replaces the nearest pass but needs image atomics and a K-layer
image.

### Weights

`w = exp(−max(d, 0) / kHairOitDepthScale)`, fragments with w < 1/256 add only their transmittance; d = the fragment's distance (clip w) minus the pixel's nearest
fringe distance, `kHairOitDepthScale` = 0.75 units (`hair_strands.glsl`). Calibrated against the opaque path, whose
per-strand dither equals sorted blending on average (yacht deck, crown box at distance, luminance Y) [O]:

| weight | crown box Y (yacht) | crown box Y (cutscene 030 f259, 720p) |
|---|---|---|
| opaque (reference) | 67.1 | 61.2 |
| none (plain weighted blended) | 58.1 | 63.0 |
| nearest-relative, 2 units | 62.6 | 63.2 |
| **nearest-relative, 0.75 units** | **65.5** | **63.4** |

## 4. Interactions

| With | Behaviour |
|---|---|
| Depth | The core writes depth (pre-pass or main pass); the fringe writes its nearest depth where it covers ≥ 50 % of the pixel (composite depth draw, depth test LESS_EQUAL). Thinner fringe leaves the depth behind it. |
| Water, blended scenery, particles | Drawn after the hair, depth tested against the above: water behind the hair does not cover it where the hair covers half a pixel or more; a yacht pane in front draws over it. |
| Fog / atmosphere | Applied by the scene's later passes from the depth, as for the opaque hair: core and ≥ 50 % fringe get the hair's distance, thinner fringe the background's. |
| FSR | Motion vectors (mode 7, `hair_motion.frag`): every fragment a quarter covered or more carries the strand's own motion, no dither. Reactive mask: unchanged (0 for hair, as with `opaque`). Under FSR the fringe is a little less steady than the dithered opaque strands (§5). |
| MSAA | Core and fringe run at the scene's samples; the composite averages a pixel's samples and colours them all alike (a fringe pixel partly covered by geometry in front gets the average). The nearest target is single-sample. |
| Render scale / FSR | The targets follow the scene's render size (recreated on a size change, after the device is idle). |
| Shadows, deep shadows, RT | Unchanged: they draw the strands opaque with the dither (`DEEP_SHADOWS.md`, `RAY_TRACING.md`). |

## 5. Measurements

Stability: yacht deck, idle, 1280×720, last 30 of 150 frames, crown / ponytail box (`flickm.py` from HairLook) [O]:

| path | upscaler off: mean \|ΔY\| (% of Y) / pixels jumping > 25 % | FSR balanced |
|---|---|---|
| opaque | 4.1 % / 2.24 % | 1.9 % / 0.81 % |
| plain weighted blended | 3.4 % / 1.91 % | 2.3 % / 0.70 % |
| **blended (built)** | **3.3 % / 1.84 %** | 2.4 % / 1.20 % |

Validation: Khronos validation (Debug build default) and synchronization validation (`VK_LAYER_VALIDATE_SYNC=1`):
no errors in any mode (opaque, blended, every debug view); the only warnings are the pre-existing vertex-output and
FidelityFX storage-format ones, identical with `opaque` [O `shots/*.log`].

Captures, opaque left / blended right (`hair-research/HairOit/shots/final/`, 4K, high, MSAA 4×): `close4k.png`
(the head close up: the opaque path's dark blocky patches inside the ponytail are gone, edges soft), `yacht4k.png`
(gameplay camera, 2× zoom: same overall tone, smoother outline), `cine4k.png` (cutscene 030 frame 251: no dark or bright
halos, a little less strand definition on the crown), `close4k_fsr.png` (FSR quality). Debug views: `debug_views.png`.

4K timings: §5.1.

### 5.1 4K (3840×2160, Release, RT off, high)

Hair drawing per frame in ms (VkHair's own GPU timestamps: pre-pass + main / core + soft or nearest + accumulation +
resolve + FSR motion; simulation and shadows are the same in both and left out), 3840×2160, Release, RT off, frame
generation off, averaged over 300 frames (cutscene 030: 500). `msaa` = upscaler off, the default 4× MSAA; `fsr` = FSR
quality (2560×1440 internal). close = the head from 160 units on the yacht deck, yacht =
gameplay camera at the spawn, cine = cutscene 030 [O `hair-research/HairOit/t4k*/`]:

| preset | AA | view | opaque | blended | difference | of which accumulation |
|---|---|---|---|---|---|---|
| high | msaa | close | 2.90 | 4.62 | +1.73 | 1.40 |
| high | msaa | yacht | 0.43 | 1.06 | +0.63 | 0.55 |
| high | msaa | cine | 1.08 | 2.75 | +1.66 | 1.58 |
| high | fsr | close | 2.76 | 3.97 | +1.21 | 1.42 |
| high | fsr | yacht | 0.35 | 0.73 | +0.38 | 0.33 |
| high | fsr | cine | 0.88 | 1.75 | +0.87 | 0.89 |
| ultra | fsr | close | 3.88 | 6.12 | +2.24 | 2.13 |
| ultra | fsr | yacht | 0.62 | 1.18 | +0.56 | 0.53 |
| ultra | fsr | cine | 1.35 | 3.19 | +1.84 | 1.66 |

The accumulation pass shades every fringe fragment within ~4 units of the pixel's nearest one (fragments further behind
add only their transmittance, unshaded: −20 to −30 % of that pass, no visible change, RMSE 0.0003 on cutscene 030).
Blended costs 0.4–0.6 ms more at the gameplay camera and 0.9–2.2 ms more close up and in cutscenes. That is outside the
high preset's 0.5–0.8 ms band (spec §28) but inside cinematic's, hence `auto` = blended only on ultra and cinematic.

## 6. Memory and limits

- Bounded and fixed per resolution: accum 8 B + reveal 2 B per sample, nearest 4 B per pixel (R32F where it blends,
  else R16F), allocated on the first blended frame, freed when the scene targets change. 1280×720 MSAA 4×: 52.8 MB
  [O status `97.9 MB` against `45.1 MB` opaque]; 3840×2160: 116 MB without MSAA, 365 MB with 4×; FSR quality at 4K
  renders 2560×1440: 52 MB [I from the formula].
- Nothing can overflow: there are no fragment lists or counters; weights are at most 1 and every sum fits the
  half-float range for thousands of layers.
- Off-screen hair: the fringe passes are skipped; the core still draws (it is culled per instance like the opaque pass).
- A device that cannot sample the scene's sample count (`sampledImageColorSampleCounts`) keeps the opaque path.

## 7. Debug views

`OU_HAIR_DEBUG=<view>` (or `hair::Frame::debug`, which the editor's Hair & Groom panel will set) draws over the main
view after the hair, from this frame's GPU buffers (`hair_debug.vert`, line lists, no CPU readback):

| value | `Frame::debug` | shows |
|---|---|---|
| `guides` | 1 | the guide strands (render layout strands below `guides`), root yellow → tip red, through the hair |
| `roots` | 2 | a 6-px cross at every drawn strand's root: guides cyan, follow strands white |
| `colliders` | 3 | the collision capsules / spheres skinned to this frame (end rings, half arcs, four sides), green; with `hair_collision = sdf` also the skinned SDF proxy mesh's edges, orange |
| `lod` | 4 | the strands the main view draws, depth tested against the hair: green → blue in LOD order, the fading tenth orange → red (`CONTINUOUS_LOD.md`) |
| `tangents` | 5 | a short line per guide point along its render tangent, coloured by \|t\| |
| `sdf` | 6 | the SDF's middle z slice, a 4-px cross per cell: inside red, within one cell of the surface yellow, outside green, no triangle in the narrow band grey (`hair_collision = sdf` only) |

Captures: `hair-research/HairOit/shots/d2_<view>.png` and `shots/final/debug_views.png` (yacht deck, high) [O]. The
`sdf` slice is mostly below the head at this camera (green / grey crosses at the bottom edge).
