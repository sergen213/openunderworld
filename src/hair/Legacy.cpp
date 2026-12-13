#include "hair/Legacy.hpp"

#include <algorithm>

namespace ou::hair {

namespace {
bool touchesHairBone(const scene::MeshData& m, const scene::SubMesh& s) {
    if (m.skin.empty()) return false;
    const uint32_t end = std::min<uint32_t>(s.firstIndex + s.indexCount, uint32_t(m.indices.size()));
    for (uint32_t i = s.firstIndex; i < end; ++i) {
        const uint32_t v = m.indices[i];
        if (v >= m.skin.size()) continue;
        const auto& k = m.skin[v];
        for (int j = 0; j < 4; ++j)
            if (k.weight[j] && k.bone[j] >= kHairBoneFirst && k.bone[j] <= kHairBoneLast) return true;
    }
    return false;
}
} // namespace

std::vector<uint32_t> legacyHairMaterials(std::span<const scene::MeshData> meshes) {
    std::vector<uint32_t> ids;
    for (const auto& m : meshes)
        for (const auto& s : m.submeshes)
            if (s.blend == scene::Blend::Alpha && s.materialId && touchesHairBone(m, s) &&
                std::find(ids.begin(), ids.end(), s.materialId) == ids.end())
                ids.push_back(s.materialId);
    return ids;
}

bool stripLegacyHair(scene::MeshData& m, LegacyMode mode, std::span<const uint32_t> materials) {
    if (mode == LegacyMode::Visible) return !m.submeshes.empty();
    auto isHair = [&](const scene::SubMesh& s) {
        return s.blend == scene::Blend::Alpha &&
               ((s.materialId && std::find(materials.begin(), materials.end(), s.materialId) != materials.end()) || touchesHairBone(m, s));
    };
    if (mode == LegacyMode::Hidden) std::erase_if(m.submeshes, isHair);
    else
        for (auto& s : m.submeshes)
            if (isHair(s)) s.shadowOnly = true;
    return !m.submeshes.empty();
}

} // namespace ou::hair
