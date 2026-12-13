# Strand hair: deep opacity shadow (sun)

Status (wave 3): done on Vulkan for `hair_shadows = deep` (high, ultra, cinematic, adaptive), and for `map` (low,
medium) whenever the sun shadows are ray traced. OpenGL keeps the original hair cards. Tags: **[O]** observed,
**[I]** inferred. Code: `src/render/vk/VkHairDeep.{hpp,cpp}` (`vkhair::HairDeep`),
`src/render/vk/shaders/hair_deep_front.frag`, `hair_deep.frag`, the lookup `ouHairDeepT` in `src/render/sun.glsl`.
OpenUnderworld implementation of deep opacity maps (Yuksel & Keyser 2008, the technique UE 5.4's TressFX 5.0 / Groom
deep shadows use); no TressFX or Unreal code.

## What it does

- Hair shadows itself: each strand fragment in `hair_strands.frag` passes the fraction of sunlight that reaches it
  through the strands in front (`ouHairDeepT(vWorld, 0.5)`) to `ouHairShade` as `transmittance`. The outer strands stay
  lit, the inside of the crown and the ponytail darkens with the number of strands in front, not as one solid object.
- Hair shadows Lara and the scene softly and semi-transparently: `ouSunVisibility` (every generic and translated
  shader's sun term: face, neck, shoulders, clothing, the deck) multiplies its sun visibility by the same lookup. Dense
  regions (the ponytail's core) shadow almost fully, thin ones (the fringe, the strand tips) let light through.
- With the deep shadow on, the strands leave the sun's shadow cascades (`recordShadowPass`): no hard, opaque
  hair-shaped cascade shadow, and no strand shadowing itself through the cascade (the cascades still shadow the hair
  from the environment and from Lara's head and body). The original spot-light PSSM tiles still draw the strands.

## Passes (per frame, after the hair simulation and the sun cascades)

1. **Fit** (`HairDeep::beginFrame`, CPU): an orthographic map along the sun around each hair instance: the groom's
   bind-pose bounds (centre, radius over every rest point) carried by the bone most of its roots are skinned to (Lara:
   the head), radius × 1.5 + 4 units for the ponytail's swing and the follow strands. The radius is fixed per groom, so
   the texel size is too, and the map centre is snapped to whole texels in light space: the map does not swim while
   Lara moves or turns [O: no crawling in the walk captures]. Depth range = 2 × radius + 2 units.
2. **Front** (`hair_deep_front.frag`): the shadow-LOD ribbons (`hair_strands.vert` mode 1, the same every-k-th-strand,
   k-times-as-wide LOD the cascades used) depth-only, `LESS`: the light-space depth of the first strand per texel.
3. **Layers** (`hair_deep.frag`, additive RGBA16F): each strand fragment adds its coverage (`hairCoverage`: the real
   width of a ribbon widened to a texel, the tip fade) to the depth slab behind the first strand it falls in. Slab ends
   behind the first strand: 1, 2.5, 6, 14 units (`kLayers`; 3 mm, 8 mm, 19 mm, 44 mm at 316 units/m).
4. **Lookup** (`ouHairDeepT`, sun.glsl): light-space position → first-strand depth (minimum of the 2×2 texels the
   bilinear footprint touches, so a receiver next to the hair's silhouette is not lit through it), strands in front =
   the slabs before the point's depth plus the linear share of its own slab, 4 bilinear taps half a texel apart (a soft
   edge), transmittance `exp2(n · log2(0.4) · kDensity)`.

| Quality | Map | Notes |
|---|---|---|
| high / adaptive | 512² | ~0.6 units (2 mm) per texel for Lara (radius 157) |
| ultra | 768² | |
| cinematic | 1024² | |
| low / medium | 256² / 384² | with `--hair-shadows deep`, or `map` under RT sun shadows |

Memory: map (RGBA16F) + first-strand depth (the shadow atlas's depth format) = 3 MiB at 512², 12 MiB at 1024². With no
strand hair (or the map inactive) a 1-texel placeholder pair stays bound, 2 bytes of hair memory.

## Density

Counted at the shading model's full strand opacity (`kOuHairStrandOpacity` 0.6 per layer), every strand but the very
first came out black [O: debug view of the transmittance on the hair at the yacht deck: R = transmittance, 0 on almost
every visible strand]: the groom's strands are clumps (0.12 units ≈ 0.4 mm, five fibres wide) and the crown packs
about five of them per unit of depth. `kDensity = 0.15` counts a drawn strand layer as 0.15 of an opaque layer: the
outer ~1 unit (3 mm) stays lit, the crown 33 layers deep and the ponytail's core (~75 layers) fall to a few percent
[I: tuned on the debug view at 0.1 / 0.15 / 1.0 and the layer scale]. The traced tubes use the same per-layer
transmittance (`sun.glsl kOuHairRtOpacity = 1 − 0.4^0.15`), so RT local-light shadows and the sun's map agree on how
dark the hair is.

## Where it applies (sun.glsl `OuHairDeep.params`)

| Receiver | Hair shadow from |
|---|---|
| hair strands (self) | deep map, always |
| surfaces on the shadow-map path | deep map |
| surfaces on the RT path (screen visibility map or per-fragment rays) | deep map: sun rays do not trace the hair (`kOuMaskSun`; 0.16 ms map vs +1.25 ms of rays at 4K, RAY_TRACING.md) |
| local lights | RT local-light rays see the hair BLAS; without RT local lights cast no hair shadow (the map is the sun's) |

`params.x = 0` (no hair, no deep shadow this frame) returns exactly 1 before any texture read: `hair = original` renders
byte-identically.

## Timings

The deep passes are the hair "shadow" GPU marker (`OU_VK_PRESENT_STATS`), as the cascade draws were. Release, yacht
deck close-up behind Lara (RAY_TRACING.md "Profile"), `--rt full`: high 0.17 ms (1080p) / 0.16 ms (4K), cinematic
0.22 ms, low 0.20 ms, medium 0.35 ms (its 384² map plus its strands still in the PSSM tiles). With `--rt off`, high
0.32 ms at 1080p (lighter GPU load, see RAY_TRACING.md).

## Evidence

`hair-research/HairRt/shots/`: `f_face_compare.png` (front, sun side: deep map / RT / original cards; the fringe's
soft shadow across the nose and cheek with strands, none with the cards), `f_montage.png` (back, top, side, front and
the 030_med_yacht cutscene, each deep / RT / original), `t7_montage.png` and `t8_montage.png` (debug view of the hair's
own transmittance: before and after `kDensity`).

## Limits

- One map per groom (Phase 1: Lara). A second character with hair needs its own fit (the bounds cache in
  `HairDeep::beginFrame`).
- The sun only; local lights rely on the RT rays (or nothing without RT).
- The map covers the groom's bounds × 1.5; a strand thrown further (a hard landing) leaves it and casts nothing there.
- Light behind the first strand is counted, not scattered: the shading's multiple-scattering terms (`ouHairShade`)
  decide how bright the shadowed inside of the hair looks.
