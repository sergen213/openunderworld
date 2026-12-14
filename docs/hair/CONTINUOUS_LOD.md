# Strand hair continuous LOD

How the Vulkan strand hair (src/render/vk/VkHair.cpp, hair_strands.vert, hair_follow.comp) chooses how many strands a
view draws, and how the adaptive preset steers it (spec §25, §27 "Adaptive"). Measurements: docs/hair/PERFORMANCE.md.

Status (2026-12-13): **verified**. Built in e0f315d1, measured with the camera dolly in §4, and checked by the self-test
`lod.continuous` (`TEST_RESULTS.md`). Tags: **[O]** observed, **[I]** inferred.

## 1. What is fixed per preset and what is continuous

The preset fixes the simulated guides (`Preset::guideFraction`, a prefix of each group's deterministic LOD shuffle) and
the follow strands per guide; changing those rebuilds the GPU resources and resets the simulation, so they never change
during play. Everything below changes per view and per frame without touching the simulation:

| knob | driven by | where |
|---|---|---|
| rendered strand count (a prefix) | the strand's width in pixels of the view, the adaptive scale | `HairRenderer::draw` → push `viewport.w` |
| strand width compensation | the same fraction (1 / fraction) | hair_strands.vert `lodWidth` |
| shadow strand count | the same rule in sun cascade / spot tile texels | `drawShadow` → `draw` |
| view culling | the hair's bounding sphere against the view's side planes | `draw` |

How the other hair passes relate to the per-view fraction:

- **Soft edge pass** (`soft_`, `MARSCHNER_SHADING.md` §5): it redraws exactly the strands the main pass just drew, so it
  follows the main view's fraction.
- **Deep opacity map** (`VkHairDeep::record`): every frame it draws a fixed prefix of 1 / `shadowStride` strands per
  group, widened by the same compensation. The map has a constant size per groom (`DEEP_SHADOWS.md`), so a fraction
  measured in its texels would not change with the camera.
- **Hair BLAS** (`hair_rt_build.comp`): a fixed traced-strand count per preset, so a change in the draw LOD only refits
  the BLAS (`RAY_TRACING.md`).

Guide count, vertices per strand, solver iterations and the simulation rate stay per preset: changing them mid-play
moves the simulated shape (a visible discontinuity), and the simulation is not the cost (§3 of PERFORMANCE.md).

## 2. Stable prefix order

`hair_follow.comp` writes the render buffer follow-major: strand `j * guides + g` (j 0 = the guide itself, then one
follow layer of every guide at a time). Guides are already a deterministic spatial shuffle (LaraGroom "LOD shuffle"),
so any prefix of the render strands is a uniform subset of the hairstyle: first every guide, then the first follow
strand of every guide, and so on. A view draws the first `ceil(fraction × strands)` strands of each group; the same
strand always has the same index, so a strand that is drawn at one distance is drawn at every nearer distance.

## 3. Fraction from screen coverage

For each instance and view, `draw` takes the hair's bounding sphere (bind-space box centre of the drawn guides around
the head bone; radius = farthest root distance + that strand's length + 8 units, so every pose fits) and the view's
pixels per world unit at its centre, from the view-projection rows (perspective camera, perspective spot tiles and
orthographic sun cascades alike):

    pixels per unit = max over x, y of |row_xy − ndc_xy · row_w| / w × viewport_xy / 2
    group coverage  = min(1, groupRootWidth × thicknessSetting × pixelsPerUnit / kLodPixels)
    fraction        = clamp(group coverage × adaptiveScale, 1/64, 1)

Each group uses its own root width. A thicker braid no longer increases the number of fine scalp strands drawn.

`kLodPixels` = 1: strands are removed only once a strand, widened to keep the coverage, would still be at most one pixel
wide — below that a pixel already covers several strands and the ribbons were drawn one pixel wide with dithered
coverage anyway. This also applies inside the bounding sphere: its radius includes the full swinging tail.
A centre at or behind the camera falls back to full density before adaptive scaling.

[O] Before per-group density (1080p / 4K, high, 44 568 strands): bedroom close-up 44 568 / 44 568 (every strand); yacht deck third person
5 588 / 11 030. All shadow tiles of a frame together: 6 100 (bedroom) / 4 400 (yacht) strands.

## 4. Same coverage, no popping

Each drawn strand is widened by `strands / (drawn − half the fade band)` (one factor on the ribbon half-width in
hair_strands.vert), so the hair keeps its coverage, silhouette and shadow density as the count falls: the ribbons are at
least a pixel wide and their real width becomes dithered coverage (hair_strands.glsl), so a wider strand is a more
opaque one, not a thicker line, until it reaches a pixel.

The last tenth of the drawn prefix (at most the strands not drawn, so nothing fades at full count) narrows linearly to
zero width toward the end of the prefix. A strand's width is a continuous function of the fraction, so a strand fades in
or out over a range of distances instead of appearing in one frame. The fraction itself is a continuous function of
the camera and the adaptive scale (no state, no hysteresis needed): a camera cut changes the density at the cut.

[O] Camera dolly 1.0 → 15.6 × the close-up distance (16 stills, 1080p, high): see PERFORMANCE.md "LOD transition".

## 5. View culling

The bounding sphere is tested against the four side planes of each view (main, pre-pass, motion, planar reflection, each
sun cascade and spot tile); the near and far planes are not tested, so casters in front of a shadow tile still cast.
A culled view records no draw.

## 6. Adaptive

`Quality::Adaptive` uses the High groom and scales the fraction by `Frame::lodScale` (0.1 … 1), which
`hair::Controller::feedback` sets from the hair GPU time of the frames before (VkHair's own timestamps around every hair
command, read back after the frame's fence: available without OU_VK_PRESENT_STATS):

- the time is smoothed exponentially (one tenth per frame);
- above the budget (`hair_budget_ms`) the scale drops by budget / time, at most 2 % per frame;
- below 85 % of the budget it grows toward 92 % of the budget, at most 1 % per frame;
- between 85 % and 100 % it holds (hysteresis: no hunting around the budget).

Because the renderer fades strands by width, each step is a gradual change in density, not a strand popping. The
simulation is not scaled (its cost is fixed per preset and small).

## 7. Tests

- Self-test `lod.continuous`: adaptive at a 0.1 ms budget. `lodScale` and the drawn strand count may only fall, with
  no reset and finite positions. The check skips when the GPU is already under budget.
- Camera dolly (`PERFORMANCE.md` "LOD transition"): 16 stills from 1× to 15.6× the close-up distance. Hair brightness
  stays within 1 % of the full-strand image, and the difference image falls smoothly with no step.

## 8. Not done, and why

- GPU-generated draw arguments / per-strand GPU culling: one character, whose bound the CPU already has from the bone
  palette; a per-strand compaction would break the prefix order (the LOD) and add a pass per view. The draw count is a
  push constant and a vertex count.
- Vertex (segment) LOD: on screen the segments are 4–125 pixels long at the measured views (16 / 32 / 8 points per
  strand), so dropping points would bend the strands visibly.
- Temporal smoothing of the fraction: it is already continuous in the camera; state per view would have to identify
  views across frames.
