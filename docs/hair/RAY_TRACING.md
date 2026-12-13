# Strand hair: ray tracing

Status (wave 3): Vulkan, `hair_rt = on` (default with strand hair and `--rt shadows|full|auto`). Tags: **[O]** observed,
**[I]** inferred. Code: `src/render/vk/VkHairRt.{hpp,cpp}` (`vkhair::HairRt`), `src/render/vk/shaders/hair_rt_build.comp`,
the candidate / hit code in `src/render/sun.glsl` (`ouHairSegment`, `ouHairCandidate`, `ouRtHit`).

**The hair is not fully ray traced.** Primary visibility is rasterised (`hair_strands.*`); the sun's shadow of the hair
comes from the deep opacity map on both the raster and the RT path (`DEEP_SHADOWS.md`); RT AO / GI leave the hair out.
Ray-traced: local-light shadows through the hair and the hair seen in RT reflections (`ouRtHit`: water surfaces drawn
by `scene.frag` through `ouRtWater`, mirror and glossy materials through `ouEnvRefl`). The Enhanced ocean pass does not
trace reflection rays, so the sea does not show the tubes.

## Representation: procedural tubes over a strand subset

Per frame, after the hair simulation:

1. `hair_rt_build.comp` reads the drawn strands' render positions (`hair_follow.comp` output) and writes, for a fixed,
   evenly spread subset of strands, their points (`vec4 xyz, radius`) and one AABB per segment.
2. One BLAS, one AABB geometry per hair group (`NO_DUPLICATE_ANY_HIT`, `PREFER_FAST_BUILD | ALLOW_UPDATE`), refit in
   place every frame, rebuilt every 8 frames (`OU_HAIR_RT_REBUILD`, 1 = every frame) so the refit boxes do not drift
   loose as the ponytail swings.
3. One TLAS instance, mask **16** (`kOuMaskHair`), identity transform (points are in world space). Geometry records
   (`RtGeometry`, 48 B, 8 reserved slots at `hairRtBase_`) carry the points' device address, points per strand and
   the hair's sRGB albedo.

Traced strands per group: low / medium 512, high / adaptive 1024, ultra 1536, cinematic 2048 (`OU_HAIR_RT_STRANDS`
overrides). Each traced tube is `drawn / traced` strands wide, so the expected number of tubes a ray crosses equals the
number of drawn strands it would cross. A fixed count keeps the BLAS layout stable when the draw LOD changes (refit, no
rebuild).

Why not triangle ribbons: the closest-approach test in the candidate loop is a handful of ALU ops, the AABB refit
costs 0.03 ms at 1080p, and the tube needs no camera-facing orientation (a ribbon faces one viewer; shadow and
reflection rays come from everywhere). The measured cost below did not leave anything to win.

## Rays

| Ray | Mask | Hair |
|---|---|---|
| sun shadow (screen visibility pass, per-fragment `ouRtSun`, GI bounce) | `kOuMaskSun` = 12 | not traced: `ouSunVisibility` multiplies the deep opacity map's transmittance (`ouHairDeepT`) |
| local-light shadow (`ouRtLight`) | `kOuMaskLight` = 12 \| 16 | each tube crossed takes `kOuHairRtOpacity` = 0.128 (one counted strand layer, as the deep map); the ray ends when < 2 % gets through |
| reflection (`ouRtHit`: `scene.frag` water, mirror / glossy materials) | `kOuMaskSolid \| kOuMaskHair` | a hit inside 0.6 × tube radius; colour = the groom's albedo, normal across the strand |
| RT AO / GI (`rt_indirect.comp` `traceSurface`) | 1 / 4 | excluded: the hair's contact darkening comes from CORTAO and the deep self-shadow |

Sun rays stopped tracing the hair after the profile below: at 4K close-up the hair tubes added +1.25 ms to the RT trace
pass and +2.1 ms to the scene, against 0.16 ms for the deep map that already shadowed the hair itself. The deep map
now carries the hair on the RT sun path too (also for low / medium, whose `map` hair shadows switch to the deep map
under RT sun shadows).

## Legacy cards

With strand hair and hair shadows on (`hair_shadows` map or deep), Lara's original hair cards are removed from every
pass (`LegacyMode::Hidden`, `main.cpp hairLegacyMode`), with or without RT: nothing draws or traces them twice. With
`--hair-rt off` and RT on, local lights cast no hair shadow and RT reflections show no hair.

## Profile

Release, RX 7900 XTX / RADV 26.3.2, `l2_cliffclimb` yacht deck, camera behind Lara's head
(`--camera -34757.8,-14864.2,700,-34713.3,-14742,600,0,0,1,40`), `--rt full`, FSR and frame generation off, 600
frames, mean of the last 500 (`OU_VK_PRESENT_STATS=1`). Logs: `hair-research/HairRt/shots/u*.log`, `tm*.log`.

Hair RT cost (hair high), shipped design:

| | 1920×1080 | 3840×2132 |
|---|---|---|
| RT trace pass, hair RT on / off | 0.999 / 0.994 ms | 3.156 / 3.136 ms |
| scene, hair RT on / off | 5.18 / 5.13 ms | 11.31 / 11.10 ms |
| uploads + BLAS (hair BLAS refit + records) | +0.05 ms | +0.03 ms |

The scene's remaining +0.2 ms at 4K is the reflection rays (water) and the blended surfaces' per-fragment local rays
meeting the tubes [I].

Before the change (sun rays traced the tubes), 3840×2132: RT trace 4.40 vs 3.15 ms, scene 13.15 vs 11.08 ms.

Traced strand count (before the change, 1080p, sun rays on the tubes: an upper bound for today's rays): RT trace
512 1.48, 1024 1.47, 2048 1.61, 4096 2.00 ms. Rebuild every frame vs every 8: uploads + BLAS 1.64 vs 1.54 ms, trace
unchanged.

Strand hair GPU passes with `--rt full` (simulation includes the hair BLAS build; shadow = the deep map passes):

| Quality | 1920×1080 sim / shadow / draw / total | 3840×2132 total |
|---|---|---|
| low | 0.09 / 0.20 / 0.30 / 0.59 ms | |
| medium | 0.48 / 0.35 / 0.58 / 1.41 ms | |
| high | 0.52 / 0.17 / 1.07 / 1.76 ms | 2.09 ms |
| ultra | 0.56 / 0.18 / 1.73 / 2.48 ms | |
| cinematic | 0.86 / 0.22 / 2.04 / 3.12 ms | 3.57 ms |

Hair high with `--rt off` at 1080p: 1.05 / 0.32 / 2.08 / 3.45 ms — the same passes run about twice as long without RT
load on the GPU [I: clocks under a lighter load]; the hair cost is not the RT path's.

These pass totals were taken before the HairPerf changes. With them, the 4K gameplay camera is inside the spec's
targets at every preset with RT off. With RT full it is too, except medium, which is 0.03 ms over because of the deep
map. RT itself adds ≤ 0.25 ms. The 4K face close-up is still over the targets from medium up
(`PERFORMANCE.md` "4K on the merged tree", `KNOWN_ISSUES.md` P1).

## Validation

Khronos validation (`OU_VK_VALIDATION=1`, Debug): medium / high / cinematic `--rt full`, high `--rt off`, the water,
and the 030_med_yacht cutscene frame 251: 0 errors; 10 warnings per run, all the pre-existing tessellation
SPIR-V-interface warnings that `--hair original` prints too.

`--hair original` byte-identical to 4b61dddb (Release, `l3_main_bedroom` close camera, `cmp`). The yacht deck is not
deterministic run to run (two runs of the same base binary differ in 2–7 pixels), so it cannot show identity.

## Limits

- Hair in RT reflections is not confirmed on screen: Lara in the sea (`g_water_b_rt`, `k*_rt` vs `k*_nohairrt`:
  ~100 changed pixels) shows the ocean pass's reflections, and `OU_RT_DEBUG=13` did not mirror the yacht deck
  (`m_*`: 0–18 changed pixels). A mirror or glass surface next to Lara is still needed to show it.
- One hair BLAS for all hair instances (Phase 1: Lara).
- Tubes approximate the drawn ribbons: a reflection shows ~1k strands as wider tubes with flat groom albedo (no
  Marschner lobes in reflections).
- Local lights without RT cast no hair shadow (no deep map for local lights).
- RT AO / GI exclude hair (above).
