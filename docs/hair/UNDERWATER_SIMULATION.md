# Strand hair: underwater and wet hair (simulation side)

Status (2026-12-13): **verified**. The solver response runs in the game, and `hair::Controller` fills its inputs from
`hair::Instance`: head wetness, the water surface over the head, and the unit wind. Self-test `env.wetness` and
`env.underwater` measure the effect in game (`TEST_RESULTS.md`). Wet-hair shading belongs to the renderer and is not
covered here. Water flow stays 0 until the game has a current source.
Tags: **[O]** observed, **[I]** inferred. Project spec §18–§19; code in `src/render/vk/shaders/hair_common.glsl`
(`hairSubmersion`, `hairIntegrate`, `hairFollowPos`).

## Inputs (per instance, per frame → `HairSimUniforms`)

| Input | Uniform | Source (ENGINE_ARCHITECTURE.md §1.8) |
|---|---|---|
| submersion 0..1 (head under water) | `water.w` | `World::submerged()`, smoothed by the controller |
| water surface z | `env.x` | `World::surfaceZ()` / `FrameOptions::waterVolumes`; ≤ −1e29 = unknown |
| water flow (units/s) | `water.xyz` | local current (0 until a current source exists) |
| wind (units/s) | `wind.xyz` × `windScale` | `Bends::wind` / weather; 0 indoors and in streams |
| wetness 0..1 | `wind.w` × `wetScale` | `World::wetness()` head bones |

## Per point, per substep

- **Submersion of the point**: `sub = submersion · clamp((surfaceZ + 6 − z) / 12, 0, 1)` — each point blends from air
  to water across ±6 units around the surface, so a strand crossing the surface while Lara swims at it is half in, half
  out, and entering or leaving water is continuous. With an unknown surface, `sub = submersion`.
- **Buoyancy**: gravity × (1 − `buoyancy` · sub). `buoyancy` < 1 keeps hair slightly heavier than water (no floating up,
  no zero-g look); Lara's value is tuned in Phase C.
- **Drag toward the medium**: the point's velocity relaxes toward the medium's velocity (water flow under water, wind
  in air) at rate k = mix(air drag (per group: −60·ln(1 − `drag`)), water drag (`RefSolver::Options::waterDrag`,
  default 6/s), sub), exactly integrated
  (Δv = (1 − e^{−k h})·(flow − v)), with the component along the strand at 25 %. Swimming therefore drags the hair
  behind Lara by the water-relative velocity; strong water drag is the "increased damping" of the spec, stable at any
  substep length.
- **Wetness**: extra damping `0.12 · wetness` (per 1/60 s); follow strands pulled toward their guide by up to 35 % (less
  volume) and their tips clumped by up to 45 % more (`hairFollowPos`). Gradual by construction: wetness is continuous
  (the game's drying rate).

## Measured [O]

`HairSolver.UnderwaterSettlesSlowerAndHigher` (16 horizontal strands released, global stiffness 0, fixture defaults
drag 6/s, buoyancy 0.9): mean tip z from rest 175.2 — after 0.3 s air 123.8, water 157.6; after 4 s air 118.4, water
121.5; peak point speed at 0.3 s air 108 units/s, water 68 units/s. `HairSolver.WetFollowStrandsClump`: at wetness 1
follow-strand tips are less than half as far from their guide as dry. The GPU parity run (`hair_gpu_parity`) uses a
water surface through the hair (z 140), submersion 1, wind 200 units/s and wetness 0.3: GPU and CPU agree within
0.0008 units over 151 substeps.

## Not in the solver (other slices)

Wet colour / specular (material `wetDarken`, shading), per-strand water volumes beyond one surface height, rain and
splash wetting (they arrive through `World::wetness()`).
