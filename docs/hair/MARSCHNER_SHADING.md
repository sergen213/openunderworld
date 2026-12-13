# Strand hair: Marschner-class shading

Status (wave 2): the fiber BSDF, multiple-scattering approximation, ambient term, material mapping and Lara's colour
calibration are done and tested on the CPU; `hair_strands.frag` (Phase D) includes the file and feeds it.
Tags: **[O]** observed (measured by the tests), **[I]** inferred / tuned. Code: `src/render/vk/shaders/hair_shading.glsl`
(GLSL and C++ in one text), tests `tests/test_hair_shading.cpp` (`ou_hair_tests`, `HairShading.*`).

Independent implementation from public papers: Marschner et al. 2003 (lobes, alpha/beta relations), d'Eon et al. 2011
(energy-conserving longitudinal normalisation), Chiang et al. 2016 (melanin absorption constants, per-offset
attenuations, residual lobe), Zinke et al. 2008 (forward / backward split of multiple scattering). No AMD or Unreal
Engine code.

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
vec3 ouHairSrgbToLinear(vec3), ouHairLinearToSrgb(vec3); vec3 ouHairLab(vec3 lin); float ouHairDeltaE(vec3, vec3);
```

`ouHairParamsFromMaterial` takes `hair::Material` fields (`src/hair/Groom.hpp`) in declaration order, plus `v` (0 root
.. 1 tip), wetness (0 dry .. 1 soaked: `World::wetness()` / `hair::Frame`) and the strand's random number in [0, 1).
It is cheap enough per fragment; per strand (vertex shader / compute) is cheaper.

C++: `namespace x { using namespace glm; #include "render/vk/shaders/hair_shading.glsl" }` (the test does this).
Rules for editing: `f` suffix on every float literal (glm has no double overloads), no `out`/`inout` parameters, no
swizzles beyond `.x/.y/.z/.w`.

## 2. Conventions (how it plugs into the engine's lighting)

- **Linear light in, linear light out.** The scene shaders (`scene.frag`, translated TRU programs) work on
  display-encoded colours: `texture × (0.45·ao ambient + 0.55·sun n.l·visibility)`, GI added as `max(ambient, gi)`.
  The hair pass linearises light colours with `ouHairSrgbToLinear`, sums `ouHairShade` + `ouHairAmbient`, then encodes
  with `ouHairLinearToSrgb` (or hands linear to a linear target).
- `lightRadiance` = the light's **irradiance on a surface facing it**: a white Lambert surface shows
  `lightRadiance / π`. The engine's sun term `0.55·sunColour` is `lightRadiance = π · ouHairSrgbToLinear(0.55·sunColour)`;
  a local light from the `ouFrame.lights` table the same with its attenuated colour.
- Shadowing by the world (`ouSunVisibility`, `ouRtLight`, cascades) **multiplies** the result of `ouHairShade`.
- `transmittance` = the hair's own self-shadowing toward that light: fraction of the light that passes the hair in front
  of this strand **unscattered** (deep shadow map / hair transmittance rays, mask 16). 1 = outermost strand. The hair
  shadow pass must count strand layers with `kOuHairStrandOpacity` (0.6): `transmittance = (1 − 0.6)^layers`.
- `irradianceSH_or_env` = the ambient light colour as **radiance** (linear; the engine's ambient constant, or an SH /
  probe evaluated by the caller toward the strand's normal plane). Hair takes ambient and RT GI like the scene: pass
  `max(0.45·ambient, gi)` linearised, with `ao` = `ouAo()` / RT AO.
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

## 6. Validation

[O] `ou_hair_tests --gtest_filter='HairShading.*'` (13 s Debug, all pass):

- **Furnace**: σa = 0, roughness 0.1/0.25/0.5, dry/wet, τ 1/0.3/0, θo 0/1/1.55, light integrated over the sphere
  (600 × 180): max 0.9995 (bound 1.002); min 0.927 for τ = 1, θo ≤ 1, roughness ≤ 0.25 (wide lobes lose more).
  Ambient on lossless hair returns exactly 1.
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
