# AMD TressFX 4.1 subset (file-format header only)

- Source: https://github.com/GPUOpenSoftware/TressFX, commit `ba0bdacd` (`src/TressFX/TressFXFileFormat.h`), unmodified.
- Licence: MIT (`LICENSE.txt`, copied from the repository's `license.txt`; the header carries its own MIT notice).
- Used by: `src/hair/Groom.cpp` (`.tfx` / `.tfxbone` import and export). The `.tfxbone` layout follows what
  `TressFXAsset::LoadBoneData` actually reads (src/TressFX/TressFXAsset.cpp:401-470), not the unused
  `TressFXTFXBoneFileHeader` struct. No other TressFX code is vendored here (docs/hair/SOURCE_PROVENANCE.md).
