# Strand hair GPU performance

Cost of the Vulkan strand hair per frame on the primary hardware (RX 7900 XTX, RADV, Mesa 26.3.2, Release build),
what was slow and what changed (spec §26, §28). LOD design: docs/hair/CONTINUOUS_LOD.md.

## 1. How it is measured

`VkHair` writes its own GPU timestamps around every hair command each frame (simulation, every shadow tile, pre-pass,
main / planar reflection, motion) and reads them back after the frame's fence: `hair::Status` simMs / shadowMs / drawMs
(the adaptive preset's input) work without any environment variable. With `OU_VK_PRESENT_STATS=1` or
`OU_HAIR_PROFILE=1` shutdown prints the per-pass means (frames after the first 30) and the strands each pass drew;
`OU_HAIR_PROFILE=1` also marks every compute stage (skin, solve, SDF build, SDF collide, render frames, follow; each mark
waits for the work before it, so use it to split, not to total).

    ou: strand hair GPU ms per frame (VkHair, 1170 frames): sim:... , shadow 0.052, prepass 0.751, main 0.459; total 1.431
    ou: strand hair strands drawn per frame (all views of a pass): shadow 6077, prepass 44568, main 44568

Views (hair-research/HairPerf/timing.sh, timing2.sh): **bedroom close-up** (l3_main_bedroom, `--camera
-4263.5,6090,650,-4263.5,5958.5,590,0,0,1,40`, the head fills a third of the screen) and **yacht deck** (l2_cliffclimb,
`--spawn -34749.2,-14716.0,71.3,134.7`, third-person gameplay camera). `--rt off --frame-generation off --upscaler off
--no-vsync --render-hz 240`: uncapped (the GPU at full clock) with 1/240 s of game time per frame, i.e. the spec's 240 Hz
case with 0.5 simulation substeps per frame at the default 120 Hz. The CORTAO pre-pass is on, so the hair draws in the
pre-pass and the main pass.

Two measurement traps found on the way:

- At `--render-hz 60` with vsync the GPU idles between frames in its low clock states and short dispatches time far
  slower: [O] one SDF build timed 0.57–0.64 ms there and about 0.27 ms uncapped (0.13–0.14 ms per frame, built on
  every other frame at 0.5 substeps). The "simulation 1.06 ms" of the first integration was mostly that, plus two
  substeps per frame. Time uncapped.
- The renderer's own hair marks (`ou: strand hair GPU ms per frame (last 500)`) did not include the hair pre-pass
  (0.5–1.9 ms before this work), so the earlier totals were low.

## 2. Before / after

Per pass, ms per frame, before / after (before = 4b61dddb with the same timestamps, one run; after = this branch, the
lower of two runs), each view's presets back to back in one session. Sim = all compute; [O] logs in
hair-research/HairPerf/cap/<level>/{before,a1,after}_*.log.

| view | width | preset | total before | total after | sim | shadow | pre-pass | main |
|---|---|---|---|---|---|---|---|---|
| close-up | 1920 | low | 0.56 | 0.23 | 0.03 / 0.03 | 0.19 / 0.01 | 0.12 / 0.11 | 0.21 / 0.07 |
| close-up | 1920 | medium | 1.21 | 0.58 | 0.19 / 0.14 | 0.30 / 0.02 | 0.27 / 0.28 | 0.45 / 0.14 |
| close-up | 1920 | high | 1.71 | 0.85 | 0.21 / 0.15 | 0.23 / 0.05 | 0.50 / 0.44 | 0.77 / 0.21 |
| close-up | 1920 | ultra | 2.46 | 1.41 | 0.25 / 0.18 | 0.23 / 0.10 | 0.84 / 0.77 | 1.14 / 0.37 |
| close-up | 1920 | cinematic | 3.23 | 2.11 | 0.48 / 0.35 | 0.26 / 0.13 | 1.10 / 1.08 | 1.39 / 0.55 |
| close-up | 3840 | low | 0.78 | 0.33 | 0.04 / 0.04 | 0.20 / 0.01 | 0.20 / 0.16 | 0.34 / 0.12 |
| close-up | 3840 | medium | 1.78 | 0.81 | 0.20 / 0.15 | 0.33 / 0.03 | 0.48 / 0.41 | 0.77 / 0.23 |
| close-up | 3840 | high | 2.56 | 1.43 | 0.23 / 0.17 | 0.26 / 0.05 | 0.88 / 0.75 | 1.20 / 0.46 |
| close-up | 3840 | ultra | 3.67 | 2.43 | 0.26 / 0.19 | 0.25 / 0.10 | 1.45 / 1.30 | 1.72 / 0.84 |
| close-up | 3840 | cinematic | 4.78 | 3.45 | 0.53 / 0.38 | 0.29 / 0.14 | 1.91 / 1.79 | 2.04 / 1.13 |
| yacht | 1920 | low | 0.57 | 0.07 | 0.03 / 0.03 | 0.15 / 0.01 | 0.11 / 0.01 | 0.28 / 0.02 |
| yacht | 1920 | medium | 1.44 | 0.22 | 0.20 / 0.15 | 0.24 / 0.01 | 0.29 / 0.03 | 0.71 / 0.03 |
| yacht | 1920 | high | 2.54 | 0.31 | 0.21 / 0.16 | 0.19 / 0.03 | 0.62 / 0.07 | 1.52 / 0.06 |
| yacht | 1920 | ultra | 4.37 | 0.45 | 0.25 / 0.19 | 0.18 / 0.05 | 1.16 / 0.12 | 2.78 / 0.09 |
| yacht | 1920 | cinematic | 5.86 | 0.71 | 0.49 / 0.36 | 0.23 / 0.07 | 1.54 / 0.16 | 3.61 / 0.12 |
| yacht | 3840 | low | 0.75 | 0.10 | 0.04 / 0.04 | 0.17 / 0.01 | 0.14 / 0.02 | 0.41 / 0.03 |
| yacht | 3840 | medium | 1.81 | 0.29 | 0.21 / 0.16 | 0.27 / 0.02 | 0.34 / 0.05 | 1.00 / 0.06 |
| yacht | 3840 | high | 3.33 | 0.44 | 0.23 / 0.18 | 0.20 / 0.03 | 0.72 / 0.11 | 2.17 / 0.12 |
| yacht | 3840 | ultra | 5.92 | 0.69 | 0.26 / 0.21 | 0.20 / 0.06 | 1.35 / 0.20 | 4.12 / 0.21 |
| yacht | 3840 | cinematic | 7.89 | 1.04 | 0.50 / 0.39 | 0.25 / 0.08 | 1.76 / 0.27 | 5.37 / 0.30 |

Run-to-run noise with other GPU sessions on the machine is up to ±15 %: a third close-up 4K high run timed 1.81 ms.
The after column is commit e0f315d1; the later SDF fixes (sign rule, per-strand collide) add work only in the SDF
build / collide stages (§3).

### 4K on the merged tree (HairLook, HairRt, HairBraid; e63ab21a)

Same views and flags, 3840 × 2160 Release, one run each, `--rt off` and `--rt full` back to back in one session. The sun
shadow of the hair is now HairDeep's deep opacity map (DEEP_SHADOWS.md, the renderer's `shadow` mark; it replaces the
hair's cascade draw), so the total here is VkHair's sim + pre-pass + main plus that map. Not in the table: the hair BLAS
build of `--rt full` (HairRt; RAY_TRACING.md: +0.02 ms trace, +0.21 ms scene at the 4K close-up). [O] logs in
hair-research/HairPerf/cap/<level>/m2{off,full}_*_3840_*.log.

| view | preset | RT off: total | sim | deep shadow | pre-pass | main | RT full: total | sim | deep shadow | pre-pass | main |
|---|---|---|---|---|---|---|---|---|---|---|---|
| close-up | low | 0.30 | 0.04 | 0.01 | 0.15 | 0.10 | 0.46 | 0.03 | 0.18 | 0.14 | 0.10 |
| close-up | medium | 0.84 | 0.18 | 0.03 | 0.40 | 0.24 | 1.06 | 0.18 | 0.26 | 0.39 | 0.23 |
| close-up | high | 1.62 | 0.20 | 0.17 | 0.78 | 0.48 | 1.56 | 0.18 | 0.16 | 0.74 | 0.47 |
| close-up | ultra | 2.67 | 0.22 | 0.21 | 1.37 | 0.86 | 2.57 | 0.21 | 0.20 | 1.31 | 0.85 |
| close-up | cinematic | 3.72 | 0.43 | 0.22 | 1.89 | 1.17 | 3.68 | 0.43 | 0.23 | 1.85 | 1.17 |
| yacht | low | 0.09 | 0.04 | 0.01 | 0.02 | 0.03 | 0.25 | 0.03 | 0.18 | 0.02 | 0.01 |
| yacht | medium | 0.31 | 0.18 | 0.02 | 0.05 | 0.06 | 0.53 | 0.19 | 0.24 | 0.05 | 0.04 |
| yacht | high | 0.55 | 0.20 | 0.14 | 0.10 | 0.10 | 0.57 | 0.21 | 0.16 | 0.11 | 0.09 |
| yacht | ultra | 0.78 | 0.23 | 0.17 | 0.19 | 0.18 | 0.80 | 0.25 | 0.19 | 0.20 | 0.17 |
| yacht | cinematic | 1.17 | 0.46 | 0.23 | 0.26 | 0.23 | 1.19 | 0.48 | 0.24 | 0.25 | 0.23 |

Close-up look pass (HairLook3: denser scalp follow bands, 768 hanging seeds, 16-point locks with 15 followers; high
draws 49.8 k strands instead of 44.6 k): same views, 3840 × 2160 Release, `--rt off`, the HEAD groom parameters
(`--hair-groom`) and the new ones on one binary, interleaved, two runs each (identical to 0.01 ms). Total = VkHair +
deep map: close-up high 1.26 → 1.21 ms (pre-pass 0.44 → 0.36: the filled crown occludes more of itself early; main +
soft 0.48 → 0.50, deep map 0.155 → 0.164), yacht high 0.48 → 0.48 ms (5.1 k → 5.2 k strands). [O] logs in
hair-research/HairLook3/perf/cap/<level>/{old,new}{1,2}_*_3840_high.log. Second round (the ear and temple locks gone,
the wider ear clearance, merged with HairOit; high 49.4 k strands; logs `fold*` / `fnew*`): close-up high 1.30 / 1.29
→ 1.25 / 1.23 ms, yacht high 0.49 → 0.49 ms.

The deep map runs from high up with RT off and at every preset with RT full (0.18–0.26 ms). Against the spec's 4K
targets, the yacht is inside or below the band at every preset with RT off. With RT full, medium is 0.03 ms over
(0.53 against 0.50) because of the deep map. The close-up is over the band from medium up, for the reason in §4.

[O] Visual check (hair-research/HairPerf/shots): `crop_yacht_wide.png`, `crop_yacht_zoom.png` (yacht low / high /
cinematic, before | after), `crop_close.png` (close-up high / cinematic): the same hair; the close-up draws every strand.

### LOD transition

[O] Camera dolly from the close-up to 15.6 × its distance (16 stills, 1080p, high; `dolly_montage.png`, top before,
bottom after; `dolly_means.txt`): strands drawn 44 568 → 38 203 (1.75 ×) → 13 443 (4.3 ×) → 3 499 (15.6 ×); the mean
brightness of the hair box matches the full-strand image within 1 % at every distance (27.63 / 27.62 at 1 ×, 31.57 /
31.85 at 6.2 ×, 34.55 / 34.26 at 15.6 ×), and the image difference to full strands falls smoothly with distance
(RMSE 0.42 % → 0.06 %, no step).

## 3. What was slow, and the changes

| cost | cause | change |
|---|---|---|
| main 0.8–5.4 ms | after the hair pre-pass the main pass still wrote depth with a discarding shader, so the hardware tested depth late and shaded every overlapping hair fragment with the full Marschner model | after this view's pre-pass, the main pass keeps the depth test but does not write: the early test leaves only the front fragments to shade (`invariant gl_Position` keeps both passes' depth identical) |
| pre-pass / main / shadow vertex work | non-indexed list: 6 vertex shader runs per segment | one triangle strip per strand (2 × points + 2 vertices, degenerate joins): about 2.2 runs per segment |
| everything drawn at full density at every distance | no LOD on the camera views; shadow LOD a fixed every-k-th strand | continuous screen-coverage LOD (CONTINUOUS_LOD.md): yacht high draws 5.6 k (1080p) / 11 k (4K) strands with the same coverage; shadow tiles by texel size, 4–6 k strands over all cascades |
| SDF build 0.13–0.31 ms per frame | TressFX's construct: one thread per collision triangle (~800 threads) looping over its banded cells with atomics, plus clear and finalize passes | one thread per cell walking the triangles whose band holds it (shared-memory tiles): one pass, no atomics, 0.08–0.19 ms (the stage includes the proxy skinning and barriers); the nearest-triangle choice is SDF_COLLISIONS.md §2 |
| adaptive never adapted in play | its input came only from OU_VK_PRESENT_STATS timestamps | VkHair's own timestamps every frame; closed loop with a hold band (CONTINUOUS_LOD.md §6) |

The solver itself is small at these guide counts: `sim:solve` 0.011 (low) – 0.11 (cinematic) ms per frame at 0.5
substeps (×4 at 60 fps with two substeps). Staging the capsules in shared memory did not change it (measured, reverted):
the per-strand serial phases (local shape, strain limit) bound it, and changing them would change the simulation.

## 4. Against the spec targets (4K)

The gameplay camera (yacht) is within the §28 targets at every preset (after column above). The close-up is not: there
every strand is wider than a pixel, so the LOD keeps all of them, and the cost is rasterising ~1.75 M thin triangles
per pass (high) in the pre-pass and the main pass. A pre-pass without its discard timed the same (0.73 / 0.75 ms), so it
is not fragment shading but triangle setup and depth writes. Options not taken: dropping hair from the pre-pass
(AO / GI would lose it and the main pass would write depth again: the old cost), fewer segments per strand (they are
9–125 pixels long there). The adaptive preset (`hair_budget_ms`) holds a budget in close-ups by thinning the strands.
