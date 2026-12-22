# fsr4up-vk subset (AMD FSR 4.1.2 upscaling, Full INT8, Vulkan)

- Source: https://github.com/auz466/fsr4up-vk commit `bef010431d775de1d07e1145d387798ecf84c47b` (`src/`, `data/model.json`,
  `tools/{setup,reflect,carve}.py`). An independent implementation, not AMD's: it records the same compute passes over AMD's
  own shaders and weights as AMD's Windows DLL does.
- Licence: MIT (`LICENSE`). The shaders and weights are AMD's (`THIRD_PARTY_NOTICES.md`): `tools/setup.py` takes them at
  build time from `amd_fidelityfx_upscaler_vk.dll` of FidelityFX SDK 2.4.0, which the SDK's `docs/license.md` lists under
  its MIT section. The build downloads that DLL (SHA-256 checked) and reads it as data; it is neither loaded nor shipped.
  All three files are installed as `share/licenses/openunderworld/fsr4up-vk/`.
- Build switch: `-DOU_FSR4=OFF`. Offline: `-DFETCHCONTENT_SOURCE_DIR_OU_FSR4_DLL=<directory holding the DLL>`.

Local patches (marked `ou patch N`):
1. `src/fsr4up.cpp`: a provider of `third_party/fidelityfx-sdk`'s ffx-api (`ouFsr4Provider()`, chosen by AMD's version id)
   instead of exported `ffx*` functions, on that SDK's headers.
2. Logging: errors only, to stderr.
3. Upstream's device checks, choice among four networks and memory-usage queries removed: only `FSR4-i8` is built, and the
   renderer checks and enables its device features (`vkfsr::probeFsr4`).
4. The depth input may be a depth attachment (depth aspect and format for its view and barriers).
5. Output sizes past the largest bucket, or a scratch buffer past `maxStorageBufferRange`, are refused at creation.
6. Creation builds the pipelines our dispatch uses (the preset of the actual ratio).
7. `tools/setup.py`: packs `FSR4-i8` only.

`FSR4-i8` is not deterministic at an odd output width or height (AMD's DLL neither), so `vkfsr::Context` refuses those.
