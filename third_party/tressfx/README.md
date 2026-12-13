# AMD TressFX 4.1 subset

Two parts, both MIT, both from https://github.com/GPUOpen-Effects/TressFX commit `ba0bdacdfb964e38522fda812bf23169bc5fa603` (tag v4.1.0).

## File format header
- Source: https://github.com/GPUOpenSoftware/TressFX, commit `ba0bdacd` (`src/TressFX/TressFXFileFormat.h`), unmodified.
- Licence: MIT (`LICENSE.txt`, copied from the repository's `license.txt`; the header carries its own MIT notice).
- Used by: `src/hair/Groom.cpp` (`.tfx` / `.tfxbone` import and export). The `.tfxbone` layout follows what
  `TressFXAsset::LoadBoneData` actually reads (src/TressFX/TressFXAsset.cpp:401-470), not the unused
  `TressFXTFXBoneFileHeader` struct. No other TressFX code is vendored here (docs/hair/SOURCE_PROVENANCE.md).

## Simulation reference HLSL
- Source: https://github.com/GPUOpen-Effects/TressFX tag `v4.1.0`, commit `ba0bdacdfb964e38522fda812bf23169bc5fa603`
  (2020-01-24): `src/Shaders/TressFXSimulation.hlsl`, `src/Shaders/TressFXSDFCollision.hlsl`,
  `src/Shaders/TressFXBoneSkinning.hlsl`, unmodified.
- Licence: MIT (`LICENSE.txt`, the upstream `license.txt`; every file keeps AMD's MIT header). Redistribution allowed with
  the notice. Not derived from Unreal Engine code (docs/hair/SOURCE_PROVENANCE.md §1).
- These files are **not compiled**. They are the reference the hand-written GLSL ports were made from:
  `src/render/vk/shaders/hair_common.glsl`, `hair_skin.comp`, `hair_sim.comp`, `hair_follow.comp`, `hair_sdf.comp`
  (each keeps AMD's MIT header plus a provenance line naming the HLSL kernels it ports and what changed), and the CPU
  mirror `src/hair/RefSolver.cpp`. docs/hair/GPU_SIMULATION.md lists the kernel-by-kernel mapping and the changes
  (descriptor set 0, bones in an SSBO, 16 influences, fixed-step substepping, two-threshold VSP, velocity-clamp fix, ...).
