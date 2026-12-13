// The original hair cards on Lara's meshes, hidden while strand hair replaces them and restored by a scene rebuild
// (docs/hair/ENGINE_ARCHITECTURE.md §2.6, docs/hair/LARA_GROOM.md "Hair submeshes per outfit").
#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "scene/Assets.hpp"

namespace ou::hair {

enum class LegacyMode : uint8_t {
    Visible,    // the original look: nothing changes
    ShadowOnly, // SubMesh::shadowOnly: out of every colour pass, kept where the cards cast shadows (they do not: mode 4)
    Hidden,     // removed from the mesh
};

// Bones of Lara's hair rig (docs/formats/ANIMATION.md): attach points 113..115 and the chain bones 116..152.
inline constexpr uint16_t kHairBoneFirst = 113, kHairBoneLast = 152;

// Material ids of the hair cards in Lara's meshes: those of alpha-blended submeshes with a vertex weighted to a hair
// bone. Every outfit carries one card material (2406) over 3-5 submeshes; some of them (side cards) are skinned to the
// head alone, so the material, not the bones, identifies them all. The cap (2404, opaque) and the tie (2405, opaque)
// stay: the cap is the scalp the strands grow from.
std::vector<uint32_t> legacyHairMaterials(std::span<const scene::MeshData> meshes);
// Applies `mode` to the submeshes of `m` that are hair cards: alpha-blended with a material in `materials` or a vertex
// weighted to a hair bone. Returns false when the mesh has no submesh left (as scene::hideDrawGroups).
bool stripLegacyHair(scene::MeshData& m, LegacyMode mode, std::span<const uint32_t> materials = {});

} // namespace ou::hair
