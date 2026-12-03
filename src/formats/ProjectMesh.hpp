// Project meshes (.oumesh): static geometry with RGBA8 textures that the OpenUnderworld Editor imports into a project
// (docs/EDITOR_HOOKS.md "Project meshes"). Placed in a unit by an override set (UnitOverrides::meshes ->
// Unit::projectMeshes): loadLevelScene draws them, game::loadUnitData adds the ones marked `collide` to the unit's
// collision. Not a format of the game: our own little-endian layout,
//   "OUMESH\0\0", u32 version (1)
//   u32 vertex count, scene::Vertex[count] (72 bytes each, field order of the struct)
//   u32 index count, u32 indices[count] (triangle list)
//   u32 submesh count, {u32 firstIndex, u32 indexCount, i32 texture (index, -1 none), u8 blend, u8 alphaRef,
//                       u8 doubleSided, u8 0}[count]
//   u32 texture count, {u32 width, u32 height, u8 rgba[width * height * 4]}[count] (top row first; mip 0 only)
#pragma once

#include "scene/Assets.hpp"

#include <filesystem>
#include <vector>

namespace ou::formats {

inline constexpr uint32_t kProjectMeshVersion = 1;
// Texture ids of project meshes: this bit (cdc section ids stay far below it, kMeanLightMapBit is 0x40000000), 19 bits
// of the file path's hash, 12 bits of texture index.
inline constexpr uint32_t kProjectTextureBit = 0x80000000u;

struct ProjectMesh {
    scene::MeshData mesh;                  // submesh textureId: an id from `textures` or 0
    std::vector<scene::TextureData> textures; // RGBA8, full mip chain on read
};

// Writes `m` (textures RGBA8 with mip 0; submeshes name them by TextureData::id, 0 = none). Throws cdc::FormatError.
void writeProjectMesh(const std::filesystem::path& path, const ProjectMesh& m);
// Reads a file written by writeProjectMesh. Texture ids are kProjectTextureBit | hash(path) | index (stable per path,
// so units sharing a file share its textures); mips are built by box filtering. Throws cdc::FormatError on a malformed,
// truncated or newer file.
ProjectMesh readProjectMesh(const std::filesystem::path& path);

} // namespace ou::formats
