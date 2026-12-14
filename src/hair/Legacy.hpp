// The original hair on Lara's meshes, hidden while strand hair replaces it and restored by a scene rebuild
// (docs/hair/ENGINE_ARCHITECTURE.md §2.6, docs/hair/LARA_GROOM.md "Hair submeshes per outfit").
#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "scene/Assets.hpp"

namespace ou::hair {

enum class LegacyMode : uint8_t {
    Visible,    // the original look: nothing changes
    ShadowOnly, // cards shadow-only, outer cap removed
    Hidden,     // cards and outer cap removed
};

// Bones of Lara's hair rig (docs/formats/ANIMATION.md): attach points 113..115 and the chain bones 116..152.
inline constexpr uint16_t kHairBoneFirst = 113, kHairBoneLast = 152;

// Material ids of the hair cards in Lara's meshes: those of alpha-blended submeshes with a vertex weighted to a hair
// bone. Every outfit carries one card material (2406) over 3-5 submeshes; some of them (side cards) are skinned to the
// head alone, so the material, not the bones, identifies them all.
std::vector<uint32_t> legacyHairMaterials(std::span<const scene::MeshData> meshes);
// Applies `mode` to the submeshes of `m` that are hair cards: alpha-blended with a material in `materials` or a vertex
// weighted to a hair bone. Both strand modes replace the opaque hair with matte coverage on the inner skull only,
// and attach the tie to the head instead of the card chains.
// Returns false when the mesh has no submesh left (as scene::hideDrawGroups).
bool stripLegacyHair(scene::MeshData& m, LegacyMode mode, std::span<const uint32_t> materials = {});

// HairBraid hook (docs/hair/BRAID.md "Original hair"): the braid style without strand hair. Takes the ponytail sheets out
// of Lara's hair cards (triangles whose three vertices carry >= 50 % weight on the ponytail chain 116..122) and adds the
// Doppelgaenger's own braid from `doppel` (formats::loadDrmScene of pc-w\co_doppelganger.drm): every triangle of its
// skinned meshes weighted >= 50 % to its braid chain 116..123 (plait, tie band, tuft cards), each vertex moved by its
// bones' bind offsets onto Lara's chain (her 116..122; the extra 123 rides 122), so the original chain cloth swings it.
// Its hair textures are recoloured to Lara's hair colour (new texture / material ids kLegacyBraidIdBase | id). False and
// `lara` unchanged when either rig or the braid is missing.
inline constexpr uint32_t kLegacyBraidIdBase = 0xB0000000u;
bool addLegacyBraid(scene::SceneData& lara, const scene::SceneData& doppel);

} // namespace ou::hair
