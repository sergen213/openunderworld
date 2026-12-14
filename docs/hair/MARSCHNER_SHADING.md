# Strand hair: Marschner-class shading

Status (wave 2): the fiber BSDF, multiple-scattering approximation, ambient term, material mapping and Lara's colour
calibration are done and tested on the CPU; `hair_strands.frag` (Phase D) includes the file and feeds it.
Tags: **[O]** observed (measured by the tests), **[I]** inferred / tuned. Code: `src/render/vk/shaders/hair_shading.glsl`
(GLSL and C++ in one text), tests `tests/test_hair_shading.cpp` (`ou_hair_tests`, `HairShading.*`).

Independent implementation from public papers: Marschner et al. 2003 (lobes, alpha/beta relations), d'Eon et al. 2011
(energy-conserving longitudinal normalisation), Chiang et al. 2016 (melanin absorption constants, per-offset
attenuations, residual lobe), Zinke et al. 2008 (forward / backward split of multiple scattering). No AMD or Unreal
Engine code.

In game, each lock has a stable variation in pigment, roughness and highlight direction. Individual fibres
within a lock retain their finer colour variation. The highlight follows each fibre's curl rather than the
direction of the entire lock. The calibration captures below predate these changes.

## 1. API

```glsl
struct HairShadingParams {
    vec3 sigmaA;      // absorption per unit fiber radius (linear RGB)
    vec3 alpha;       // longitudinal shifts R, TT, TRT (radians, toward the root for R)
    vec3 beta;        // longitudinal widths R, TT, TRT (radians)
    float azimuthTT;  // azimuthal width of the TT lobe around phi = pi (radians)
    float eta;
    vec3 aF;          // per-fiber hemispherical attenuations at theta_d = 0: forward (TT),
    vec3 aB;          //   backward (R + TRT + residual),
    vec3 rInf;        // reflectance of a semi-infinite hair volume (layer stack of aF / aB, kOuHairStrandOpacity)
    vec3 rWhite;      //   its white part: paths of R reflections and gaps only (the sheen; no fiber crossed)
};

HairShadingParams ouHairParamsFromMaterial(vec3 baseColorSrgb, float melanin, float redness, float rootDarken,
                                           float tipLighten, float roughnessR, float shift, float wetDarken, float v,
                                           float wetness, float strandRandom);
vec3 ouHairShade(vec3 T, vec3 V, vec3 L, vec3 lightRadiance, HairShadingParams p, float transmittance);
vec3 ouHairAmbient(vec3 T, vec3 V, vec3 irradianceSH_or_env, HairShadingParams p, float ao);

vec3 ouHairAlbedo(HairShadingParams p);                       // the colour the hair shows as a material (linear)
vec3 ouHairSingle(vec3 T, vec3 V, vec3 L, HairShadingParams p); // single scattering only, per unit light
vec2 ouHairFitMelanin(vec3 targetSrgb, float roughnessR, float shift); // offline: (melanin, redness) for a colour
vec3 ouHairDisplayToLinear(vec3), ouHairLinearToDisplay(vec3); vec3 ouHairLab(vec3 lin); float ouHairDeltaE(vec3, vec3);
```

`ouHairParamsFromMaterial` takes `hair::Material` fields (`src/hair/Groom.hpp`) in declaration order, plus `v` (0 root
.. 1 tip), wetness (0 dry .. 1 soaked: `World::wetness()` / `hair::Frame`) and the strand's random number in [0, 1).
It is cheap enough per fragment; per strand (vertex shader / compute) is cheaper.

C++: `namespace x { using namespace glm; #include "render/vk/shaders/hair_shading.glsl" }` (the test does this).
Rules for editing: `f` suffix on every float literal (glm has no double overloads), no `out`/`inout` parameters, no
swizzles beyond `.x/.y/.z/.w`.

## 2. Conventions (how it plugs into the engine's lighting)

- **Linear light in, linear light out.** The scene shaders (`scene.frag`, translated TRU programs) work on
  display-encoded colours and multiply them there (`texture × light sum`). The hair pass converts colours and light with
  `ouHairDisplayToLinear`, sums `ouHairShade` + `ouHairAmbient`, then encodes with `ouHairLinearToDisplay`. Both are a
  pure power 2.2 (`kOuHairGamma`), not the sRGB curve: then `(a·E)^2.2 = a^2.2·E^2.2`, so a matte part of the hair
  lands exactly on the game's display-space product (the sRGB toe made dim scenes 2× too dark: l3_main_bedroom, E ≈ 0.3).
- `lightRadiance` = the light's **irradiance on a surface facing it**: a white Lambert surface shows
  `lightRadiance / π`. A display-space light term `E` (the game's `sunColour · n.l`) is
  `lightRadiance = π · ouHairDisplayToLinear(E)`.
- **Which light** (hair_strands.frag): the light Lara's original hair gets (translated PS lib 56; VkRenderer passes it
  through `vkhair::View::light`, 9 vec4 in `HairDrawBlock::light`): the frame's sun colour c212 when the sun reaches
  Lara's mesh (b6 and her light set's sun byte); the IrradianceState c70-c76 of the character mesh nearest her head
  with `g_Ambient` c15 added to its Base and her light slots 0-5 folded in. Each slot light (colour × falloff curve ×
  cone at the scalp centre, as `sun.glsl` `ouLightAt`, unshadowed) is added to the SH as a clamped-cosine lobe
  (`max(n·l, 0) ≈ 1/4 + n·l/2 + 5/32 (3 (n·l)² − 1)`); `light[1]` = their summed colour, w = the SH clamp
  (1 + c15 + their sum: the game clamps only the probe part to 1). Ambient = `ouHairIrradianceSH(n)` with n the fibre
  normal at that point across the ribbon. The lights' highlight: the state's first SH band gives one key direction;
  its white R lobe (`ouHairSingleR`) in the lights' summed colour, weakened when they cancel in the band, added to the
  display-encoded result ×1.5 (the game adds `pow(R·V, 1) × light × strand mask` per light in display space; probes
  get none). Without `View::light` (no translated
  materials) the generic `scene.frag` light: white sun 0.55, ambient 0.45.
- **No screen-space AO on hair**: the strands' own pre-pass depth dominated it (the volume went black in its gaps), and
  the original cards, drawn after the pre-pass, never got it.
- Shadowing by the world (`ouSunVisibility`, `ouRtLight`, cascades) **multiplies** the result of `ouHairShade`.
- `transmittance` = the hair's own self-shadowing toward that light: fraction of the light that passes the hair in front
  of this strand **unscattered** (deep shadow map / hair transmittance rays, mask 16). 1 = outermost strand. The hair
  shadow pass must count strand layers with `kOuHairStrandOpacity` (0.6): `transmittance = (1 − 0.6)^layers`.
- `irradianceSH_or_env` = the ambient light as **radiance** (linear), evaluated by the caller toward the strand. Its
  white sheen is scaled by `kOuHairAmbientSheen` (0.15): R mirrors the environment about the fibre's normal plane, half
  of which sees the head, the hair below and the body (hair-local specular occlusion; at 1 the yacht sky turned the hair
  grey-blue).
- `T` = unit strand tangent (the strand direction, `renderTangent`); `V`, `L` = unit vectors from the fragment to the
  eye and to the light.

## 3. Model

Fiber frame: θ = angle from the normal plane (sin θ = dot(·, T)), φ = azimuth between the projections of L and V
(0: same side, π: through the fiber). θh = (θi + θo)/2, θd = (θo − θi)/2.

Single scattering (`ouHairSingle`), cosine included:

    ouHairSingle = Σp g(θh − αp; βp) · Ap · Np · cos θi / (2 cos θd · max(cos θi, cos θo))

| lobe | M shift / width | N(φ) | A |
|---|---|---|---|
| R | α_R = `shift`, β_R = 0.5·`roughnessR` (0.25 → 7.2°) | cos(φ/2)/4 (h uniform → φ = 2 asin h) | F(cos θd · cos(φ/2)) |
| TT | −α_R/2, β_R/2 | Gaussian around π, width `azimuthTT` = 0.35 + 0.5·roughness [I] | mean_h (1−F)² T |
| TRT | −3α_R/2, 2β_R | cos(φ/2)/4 | mean_h (1−F)² F T² |
| p ≥ 3 | as TRT | 1/(2π) | mean_h (1−F)² F² T³ / (1 − F T) |

- F: exact unpolarised dielectric Fresnel, η = 1.55, incidence cosine cos θd · cos γ (γ = asin h).
- T = exp(−σa · 2 cos γt / cos θt), sin γt = h/η′ (Bravais index η′ = √(η² − sin²θd)/cos θd), sin θt = sin θd/η.
- mean_h: 3-point Gauss–Legendre in γ (not h) with cos γ weights, normalised (`kOuHairQuadH/W`). In γ the integrands
  are smooth, so the R lobe's exact azimuthal integral and the TT/TRT/residual means agree and a lossless fiber sums
  to 1 (A_R + A_TT + A_TRT + A_res = 1 exactly when σa = 0).
- The denominator makes f symmetric in L and V (reciprocal) and each lobe integrate to at most A_p over the sphere:
  for narrow lobes cos θi ≈ cos θd, so the lobe returns exactly A_p; wide lobes lose the part of the Gaussian past
  the poles (energy loss, never gain).

Multiple scattering (`ouHairShade`, dual-scattering-inspired; Zinke 2008 split, own closed forms):

- Per-fiber hemispherical attenuations at θd = 0: forward `aF` = A_TT, backward `aB` = A_R + A_TRT + A_res.
- Hair as a stack of layers, each intercepting w = `kOuHairStrandOpacity` of the light: reflect r = w·aB, transmit
  t = (1 − w) + w·aF. Volume reflectance `rInf` = Stokes stack 2r / (b + √(b² − 4r²)), b = 1 + r² − t² (1 when lossless).
  Its white part `rWhite` = the same stack with only R and gaps. `ouHairAlbedo` = rInf − rWhite: the hair's colour.
- Light surviving forward through n = ln τ / ln(1 − w) layers: Tf = τ^(ln t / ln(1 − w)) ≥ τ (τ = transmittance).
- Result = lightRadiance · [ τ·single + (Tf − τ)·(aB(1+cos φ) + aF(1−cos φ))·cos θi/π² + loc·(1+cos φ)·cos θi/π² ],
  loc = min(Tf · albedo, 1 − Tf·(aB + aF)). Each kernel integrates to its weight over the sphere, and the weights sum
  to ≤ 1. An outermost strand (τ = 1) still shows the volume's coloured back-scatter (loc = albedo): that is what makes
  dark hair brown, not grey, in sunlight (a fragment stands for the hair volume at that spot). Over all light
  directions loc returns the albedo, so direct and ambient light agree on the hair's colour.

Ambient (`ouHairAmbient`): uniform light of radiance E returns E·(ao²·sheen + ao·body), sheen = rWhite scaled by the
mean Fresnel at θd = θo (uniform light mirrors about the normal plane), occluded like a specular (ao²); body = albedo
scaled so lossless hair returns exactly E.

## 4. Material mapping

- **Melanin mode** (`melanin ≥ 0`): concentration c = 0.407 · m / (1.05 − m) (blonde ≈ 0.45 → 0.17, brown 0.82 → 1.5,
  black 1 → 8.1, Chiang 2016's concentration range); σa = c·((1 − r)·eumelanin + r·pheomelanin), r = `redness`
  (± 0.05 per strand), eumelanin σ = (0.419, 0.697, 1.37), pheomelanin σ = (0.187, 0.4, 1.05) per fiber radius.
- **Colour mode** (`melanin < 0`): σa whose `ouHairAlbedo` is `baseColorSrgb`. Albedo depends on σa alone, per
  channel; its inverse is fitted as √σa = cubic in ln(albedo) (`kOuHairInvAlbedo`, 0.4 % max albedo error over
  albedo 0.0017–0.8). **Refit if `kOuHairEta`, `kOuHairStrandOpacity` or the quadrature change** (the round-trip
  test fails if they drift).
- Then σa ×= (1 + rootDarken·(1 − v)²) · (1 − tipLighten·v²) · (1 ± 0.15 per strand) · (1 + 2·wetDarken·wetness).
- Wetness also narrows the lobes (β × (1 − 0.4·wet)), halves the shifts and narrows TT azimuthally (× (1 − 0.3·wet)):
  a water film smooths the cuticle, so R becomes a sharper, brighter peak at the same energy and the hair darkens.
  Clumping and volume loss belong to the simulation (`hair_common.glsl` wetness response).

## 5. Lara's colour (calibration)

Target: the mean of the original hair texture 306, sRGB (49, 34, 23) = #312217 (`hair::Material::baseColorSrgb`).
[O] `HairShading.LaraBrownMatchesTexture`:

| Material | albedo sRGB | ΔE76 to #312217 |
|---|---|---|
| colour mode (`melanin = −1`, other fields default, v 0.5) | (46.8, 32.0, 21.1) | 0.99 |
| melanin defaults (0.82, redness 0.35) | (44.6, 22.2, 2.8) | 7.16 |
| best melanin fit (`ouHairFitMelanin`: 0.789, redness 0) | (44.6, 24.3, 4.5) | 6.29 |

Melanin's spectrum cannot reach a colour this dark and this desaturated: in a hair volume light crosses many fibers,
so any melanin dark enough saturates toward chestnut. `kOuHairMelaninScale` is fitted so the Material defaults land
on melanin's closest brown. **Recommendation: Lara's groom uses colour mode (`melanin = −1` in
`assets/hair/lara_groom.json` / `Material`)**; the texture colour is then reproduced exactly and melanin stays
available for other characters or user tweaks.

Not grey under white light: the white sheen (rWhite ≈ 4 %) keeps r > g > b (checked in the test).

### Calibration in game (2026-12-13)

The texture colour alone came out far too dark in game: Lara's original hair is `texture × (sun n.l + c15 + SH + lights)`
**plus** a white `pow(R·V, 1) × light × 0.65 × strand mask (≈ 0.15)` per light, all in display space, never AO'd.
What brought the strands onto it (each step measured): the game's light rig instead of the generic 0.45 / 0.55
(§2), the pure-power transfer (bedroom 6 → 14 sRGB), no screen-space AO on hair, ambient sheen occlusion 0.15 (the sky
turned the hair grey-blue), the slot lights' white R highlight, and the colour mode's base colour = texture mean × 1.22
in display, hue kept (`assets/hair/lara_groom.json` `baseColorSrgb` (60, 42, 28)): the cards' broad white sheen averaged
over a lit head, which a Marschner R lobe concentrates into its highlight instead. R roughness 0.34–0.40 (β 10–11.5°).

Measured: mean sRGB of a crop inside the hair in the same frame, `--hair original` vs strands, 1280×720 Vulkan Debug,
`hair-research/HairLook/measure.py` (boxes: bedroom close-up 560–720 × 470–560, yacht deck crown 628–652 × 282–300,
030_med_yacht frame 251 crown 930–1040 × 190–250):

| scene | original | strands high | Y high / orig | ΔE76 | strands low: Y / ΔE76 |
|---|---|---|---|---|---|
| l3_main_bedroom close (lights only) | (21.6, 16.1, 11.0) | (23.1, 17.4, 12.7) | 1.11 | 0.6 | 1.01 / 0.1 |
| l2 yacht deck (sun + sky probe) | (85.1, 74.3, 50.7) | (86.7, 78.7, 60.5) | 1.06 | 4.2 | 1.05 / 3.4 |
| 030_med_yacht f251 (rig lights) | (73.7, 62.0, 49.0) | (67.8, 57.6, 46.9) | 0.90 | 2.6 | 0.96 / 1.1 |

Tolerance: luminance within ±12 %, ΔE76 ≤ 3 where the hair is lit by ambient and local lights, ≤ 5 under direct sun
(the strands' cuticle highlight greys the crop a little, mostly b*). Before (start of this pass): yacht Y 0.70, cine
0.88 and grey-blue, bedroom 0.09 (nearly black). The local lights' key highlight is added in display space like the
game's (added linearly it lifted the dark blue channel most: yacht ΔE 7.5), ×1.5 for the cards' broader
`pow(R·V, 1)` lobe.

After merging the deep shadows, RT and LOD work (agent/Hair up to e310a093) with the soft pass and the new front locks
(captures `z_*`): bedroom Y 1.14 / ΔE 0.8, cutscene 0.95 / ΔE 1.7, yacht deck 1.31 / ΔE 6.0, over the ±12 % / ΔE 5
tolerance. The merge a9d13e2a without this pass's changes gives the yacht 1.29 / 5.6 already (captures `mb_*`), so
the yacht shift came with the merged work, not with the soft pass or the groom; it needs recalibrating there.

Close-up pass (2026-12-13, `hair-research/HairLook3`, captures `base_*` before / `fin3_*` after, `metrics.py`). Each
change measured on its own (lobe ablations by recompiling the strand shader with one term zeroed):

- **Gold blotches on the crown in front sun were the TT lobe.** A single fibre's transmission is a narrow (β_TT = β_R/2,
  ~5°), strongly coloured beam (A_TT ≈ (0.40, 0.25, 0.14)); across a crown of varied fibre directions it lit isolated
  gold streaks wherever a strand lined up with the sun, although light from behind a strand of a dense groom has crossed
  hair and skull first (the deep map only counts hair toward the sun). `ouHairStrandParams` (used by the strand pass;
  the physics tests keep the isolated fibre): TT × `kOuHairStrandBacklit` 0.25, spread over the TRT width. Face crown:
  Y 1.94 → 1.17 of the cards, ΔE 14.2 → 3.6, chroma of the brightest 5 % 44 → 24 (cards 23).
- **Yacht deck +31 % was the slot lights' key highlight**, not the sun: without it the crop is (84, 71, 47), Y 0.070
  against the cards' 0.084; with ×1.5 0.110. `kKeySheen` 0.9 (bedroom and cutscene lose 1–4 %).
- **R roughness 0.45** (β 13°, was 0.34–0.36) for scalp, ponytail and locks: a softer, wider, desaturated band instead
  of narrow blonde streaks (face crown Y 1.28 → 1.13, ΔE 4.1 → 2.5).

| scene | original | strands before | strands after | Y after / orig | ΔE76 after |
|---|---|---|---|---|---|
| l3_main_bedroom close (lights only) | (21.6, 16.1, 11.0) | (23.5, 17.8, 13.0) | (22.9, 17.3, 12.7) | 1.09 | 0.5 |
| l2 yacht deck (sun + sky probe) | (85.1, 74.3, 50.7) | (100.7, 87.7, 64.1) | (93.6, 80.9, 57.0) | 1.08 | 3.1 |
| 030_med_yacht f251 (rig lights) | (73.7, 62.0, 49.0) | (70.2, 59.7, 48.5) | (66.3, 56.2, 45.5) | 0.86 | 3.1 |
| yacht deck face close-up, crown (front sun) | | Y 1.63, ΔE 10.3 | | 1.13 (FSR 1.11) | 2.5 (FSR 2.4) |

The cutscene crown is 2 % under the ±12 % band: the denser groom (LARA_GROOM.md "follow-strand offsets": the bands
now fill the layer under each guide, which removed the black gaps in sun) shows more inner strands there, which the
cutscene's lights reach less (the old groom with the new shading: 0.92; follow radius 1.0 instead of 1.4: 0.88).
Measured there (debug outputs of the strand pass): the cutscene's hair gets no sun (Lara's sun slot is off), only the
light state and the key highlight, and the dark pixels are strands, not the cap between them (a quarter of the opaque
strand pixels under L* 15). Lighting them from all round the fibre instead of the eye-side normal made it worse: the
light state's mean over the fibre circle (half / all of the ambient) gave 0.75 / 0.66 (bedroom 1.05 / 1.01), so the
strands keep the eye-side normal and the cutscene stays at 0.86.

Side of the head (after dropping the ear and temple locks and clearing the ear, LARA_GROOM.md), `hair-research/HairLook3`
captures `a00_*`: bedroom 1.09 / ΔE 0.5, yacht deck 1.06 / 2.9, cutscene 0.86 / 3.1, face crown 1.13 / 2.5. Ultra
(blended transparency, HairOit): bedroom 1.15 / 0.9, yacht 0.94 / 1.7, cutscene 0.78 / 4.5.

Width profile (hair_strands.vert): `mix(thicknessRoot, thicknessTip, s²)` instead of linear in s, with the scalp and
ponytail roots at 0.10 (was 0.12): the same mean width, finer at the hairline and parting, thicker over the crown where
the scalp strands' outer halves lie. The traced tubes (hair_rt_build.comp) use the same s² taper.

Sub-pixel stability (hair_strands.glsl `hairDither`): strands thinner than a pixel are widened to one pixel and drawn
with probability = their real coverage, decided once per strand (formerly per pixel, which sparkled). Yacht deck, Lara
idle, 30 consecutive frames, crop inside crown + ponytail (`hair-research/HairLook/flickm.py`): frame-to-frame change
3.6 % of the hair's luminance without an upscaler (was 5.7 %), pixels jumping by more than 25 % 1.5 % (was 3.1 %);
FSR balanced 1.7 % / 0.4 % (was 1.9 % / 0.4 %).

Soft edges and tips (hair_strands.vert / .frag mode 4, VkHair `soft_`): after the opaque strands (which write depth),
the same strands are drawn again 0.5 px wider each side, alpha-blended without depth writes, adding only what the opaque
pass lacks: the pixels along each ribbon's edge by their box-filter coverage, and past the strand's dither cut the rest
of the tip fading to zero (alpha 1 at the cut). Without TAA / FSR the 1 px ribbons and their tips had shown hard
stair-step pixel blocks over the face (fringe over the eye, `hair-research/HairLook/shots/z_tips_zoom.png`: left
before, right after). The per-pixel across-normal stays: shading thin ribbons with their mean normal, an average over
the ribbon or one normal per strand all darkened the strands (cutscene 030 crown 0.74–0.78 of the cards' luminance,
against 0.91 per pixel).

## 6. Validation

- **Furnace**: σa = 0, roughness 0.1/0.25/0.5, dry/wet, τ 1/0.3/0, θo 0/1/1.55, light integrated over the sphere
  (600 × 180): max 0.9995 (bound 1.002); min 0.927 for τ = 1, θo ≤ 1, roughness ≤ 0.25 (wide lobes lose more).
  Ambient on lossless hair returns 1 less the occluded sheen (`kOuHairAmbientSheen`).
- **R lobe**: `ouHairSingleR` equals `ouHairSingle` of an opaque fibre (TT / TRT absorbed).
- **IrradianceState**: `ouHairIrradianceSH` = tru.exe's formula (register order, saturation to maxE).
- **Reciprocity**: single scattering f(L, V) = f(V, L) (64 random pairs, 1e-4).
- **Degenerate inputs**: T ∥ V, T ∥ L, L = ±V = ±T, zero light (exactly 0), τ 0 / 1e-7, extreme materials: finite.
- **Monotonic**: albedo and shaded value fall with melanin (0 … 1) and with wetness; root darker than tip; wet R peak
  higher than dry.
- **Backlight**: TT straight through the fiber > 3× side light, red > 1.5× blue; blonde transmits > 2× Lara.
- **Calibration**: §5; colour mode round-trips blonde, red, #312217 and near-black within ΔE 1.
- **GLSL**: a fragment shader and a compute shader including the file (calling every function, `ouHairFitMelanin`
  included) compile with `glslc --target-env=vulkan1.3 -O`.
- **Preview**: `OU_HAIR_PREVIEW=<dir> ou_hair_tests --gtest_filter=HairShading.Preview` writes
  `<dir>/hair_shading_preview.ppm`: an arcing tress under sun + sky / backlight / indoor lamp, top row colour mode,
  bottom row melanin defaults. [O] Brown body with a white highlight band across the strands under sun, warm glowing
  rim under backlight, warm brown indoors; no grey wash, no coloured (metallic) highlight.

## 7. Limits

- Wide lobes (roughness ≥ 0.5) lose up to ~20 % energy at grazing views (Gaussian truncation at the poles).
- No TRT caustic glints (TRT uses the R azimuth); no eccentric fibers.
- Hair's volume normal is not an input: local back-scatter is aimed by fiber azimuth (φ = 0), and the transmittance
  input decides how much light reaches the strand.
- The MS approximation assumes the shadow pass counts layers with `kOuHairStrandOpacity`.
- OpenGL keeps the original card hair (ENGINE_ARCHITECTURE.md), so this file is Vulkan-only in the game.
- Slot lights reach the hair as SH lobes plus one key highlight: no per-light shadow, highlight direction from the SH band
  (the probe's gradient mixes in); the sun is the only light with Marschner direct lighting and cascade shadows.
