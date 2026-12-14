#include "hair/Legacy.hpp"

#include "anim/Anim.hpp"
#include "formats/Formats.hpp"
#include "hair/Controller.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <set>

namespace ou::hair {

namespace {
bool hairBone(uint16_t bone) { return bone >= kHairBoneFirst && bone <= kHairBoneLast; }

constexpr uint32_t kCapMaterial = 2404, kTieMaterial = 2405;

// The face ends at the hairline. Keep only the recessed inner skull to close it, without the hair shader or texture.
// In all ten outfit dumps the inner shell is a contiguous 292 faces in UV tile (0,0). The outer locks (2204 faces)
// wrap V, with at most 220 consecutive faces in that tile; the fringe wraps U. Some outfits batch these together,
// in either order. Leave the original section id on groups with no inner shell so stripLegacyHair drops them.
void isolateScalp(scene::MeshData& m, scene::SubMesh& s) {
    constexpr uint32_t skullIndices = 292 * 3;
    if (s.indexCount < skullIndices) return;
    const auto inTile = [&](uint32_t i) {
        const auto& uv = m.vertices[m.indices[i]].uv;
        return uv[0] >= 0 && uv[0] <= 1 && uv[1] >= 0 && uv[1] <= 1;
    };
    const uint32_t end = std::min<uint32_t>(s.firstIndex + s.indexCount, uint32_t(m.indices.size()));
    uint32_t run = 0;
    for (uint32_t i = s.firstIndex; i + 2 < end; i += 3) {
        run = inTile(i) && inTile(i + 1) && inTile(i + 2) ? run + 3 : 0;
        if (run != skullIndices) continue;
        s.firstIndex = i + 3 - run;
        s.indexCount = run;
        s.materialId = s.textureId = 0;
        // Generic opaque shading, mean root colour (37,24,17); skinning writes wetness to color0, not color.
        for (uint32_t j = s.firstIndex; j < i + 3; ++j) m.vertices[m.indices[j]].color = 0xff111825u;
        return;
    }
}

bool touchesHairBone(const scene::MeshData& m, const scene::SubMesh& s) {
    if (m.skin.empty()) return false;
    const uint32_t end = std::min<uint32_t>(s.firstIndex + s.indexCount, uint32_t(m.indices.size()));
    for (uint32_t i = s.firstIndex; i < end; ++i) {
        const uint32_t v = m.indices[i];
        if (v >= m.skin.size()) continue;
        const auto& k = m.skin[v];
        for (int j = 0; j < 4; ++j)
            if (k.weight[j] && hairBone(k.bone[j])) return true;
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
    auto isCard = [&](const scene::SubMesh& s) {
        return s.blend == scene::Blend::Alpha &&
               ((s.materialId && std::find(materials.begin(), materials.end(), s.materialId) != materials.end()) || touchesHairBone(m, s));
    };
    for (auto& s : m.submeshes) {
        if (mode == LegacyMode::ShadowOnly && isCard(s)) {
            s.shadowOnly = true;
            m.key = 0;
        }
        if (s.blend != scene::Blend::Opaque) continue;
        if (s.materialId == kCapMaterial) {
            isolateScalp(m, s);
            m.key = 0;
            continue;
        }
        if (s.materialId != kTieMaterial || m.skin.empty()) continue;
        m.key = 0;
        const uint32_t end = std::min<uint32_t>(s.firstIndex + s.indexCount, uint32_t(m.indices.size()));
        for (uint32_t i = s.firstIndex; i < end; ++i) {
            const uint32_t v = m.indices[i];
            if (v >= m.skin.size()) continue;
            auto& k = m.skin[v];
            for (int j = 0; j < 4; ++j)
                if (k.weight[j] && hairBone(k.bone[j])) k.bone[j] = Controller::kHeadBone;
        }
    }
    const auto removed = std::erase_if(m.submeshes, [&](const scene::SubMesh& s) {
        return (s.blend == scene::Blend::Opaque && s.materialId == kCapMaterial) || (mode == LegacyMode::Hidden && isCard(s));
    });
    if (removed) m.key = 0;
    return !m.submeshes.empty();
}

// ---- HairBraid hook: the Doppelgaenger's braid on Lara (original hair) ----------------------------------------------
namespace {
int rigOf(const scene::SceneData& s, size_t minBones) {
    for (size_t i = 0; i < s.skeletons.size(); ++i)
        if (s.skeletons[i].bones.size() >= minBones) return int(i);
    return -1;
}
// Weight (0..255) a vertex puts on bones lo..hi.
int chainWeight(const scene::SkinInfluence& k, uint16_t lo, uint16_t hi) {
    int w = 0;
    for (int j = 0; j < 4; ++j) w += k.bone[j] >= lo && k.bone[j] <= hi ? k.weight[j] : 0;
    return w;
}
// Mean colour (0..255) of the texels with alpha >= 50 % of a texture's top mip.
std::array<float, 3> meanColour(const scene::TextureData& t) {
    const auto px = formats::toRgba8(t.format, t.mips[0].width, t.mips[0].height, t.mips[0].data);
    double s[3] = {}, n = 0;
    for (size_t i = 0; i + 3 < px.size(); i += 4)
        if (px[i + 3] >= 128) s[0] += px[i], s[1] += px[i + 1], s[2] += px[i + 2], ++n;
    return n ? std::array{float(s[0] / n), float(s[1] / n), float(s[2] / n)} : std::array{0.0f, 0.0f, 0.0f};
}
} // namespace

bool addLegacyBraid(scene::SceneData& lara, const scene::SceneData& doppel) {
    const int li = rigOf(lara, 153), di = rigOf(doppel, 154); // Lara: chain 116..122; the Doppelgaenger: 116..123
    if (li < 0 || di < 0) return false;
    const auto lBind = anim::bindPositions(lara.skeletons[size_t(li)]), dBind = anim::bindPositions(doppel.skeletons[size_t(di)]);
    // Doppelgaenger bone -> Lara bone: one extra chain bone (123, ridden by 122), the front-lock chains after it shift by one.
    auto toLara = [](uint16_t b) { return b <= 122 ? b : b == 123 ? uint16_t(122) : uint16_t(b - 1); };

    // Lara's hair colour: her hair cards' texture (the cards: alpha-blended hair material).
    const auto cardMats = legacyHairMaterials(lara.meshes);
    std::array<float, 3> hairColour{49, 34, 23}; // LARA_GROOM.md: texture 306 mean, the fallback
    for (const auto& m : lara.meshes)
        for (const auto& s : m.submeshes)
            if (s.blend == scene::Blend::Alpha && std::find(cardMats.begin(), cardMats.end(), s.materialId) != cardMats.end())
                for (const auto& t : lara.textures)
                    if (t.id == s.textureId && !t.mips.empty() && !t.cube) hairColour = meanColour(t);

    // The braid: doppel triangles whose vertices each carry >= 50 % on 116..123, per source submesh.
    scene::MeshData braid;
    braid.skeleton = li;
    braid.origin = "pc-w\\co_doppelganger.drm braid on Lara (hair_style braid)";
    braid.skin.clear();
    std::set<uint32_t> recolour;   // doppel diffuse textures of hair submeshes
    std::set<uint32_t> materials;  // doppel materials used
    for (const auto& m : doppel.meshes) {
        if (m.skin.empty() || m.skeleton != di) continue;
        for (const auto& s : m.submeshes) {
            const uint32_t end = std::min<uint32_t>(s.firstIndex + s.indexCount, uint32_t(m.indices.size()));
            std::map<uint32_t, uint32_t> remap;
            scene::SubMesh out = s;
            out.firstIndex = uint32_t(braid.indices.size());
            // A submesh mostly on the chain is the plait itself: all of it (its top rides the head). Elsewhere (the body's
            // tie band, the tuft cards among the scalp cards) only the triangles on the chain.
            size_t hairVerts = 0, allVerts = 0;
            for (uint32_t i = s.firstIndex; i < end; ++i) hairVerts += chainWeight(m.skin[m.indices[i]], 116, 123) >= 128, ++allVerts;
            const bool whole = hairVerts * 2 >= allVerts;
            for (uint32_t i = s.firstIndex; i + 2 < end; i += 3) {
                const uint32_t t[3] = {m.indices[i], m.indices[i + 1], m.indices[i + 2]};
                if (!whole && !std::all_of(t, t + 3, [&](uint32_t v) { return chainWeight(m.skin[v], 116, 123) >= 128; })) continue;
                for (uint32_t v : t) {
                    const auto [it, fresh] = remap.try_emplace(v, uint32_t(braid.vertices.size()));
                    if (fresh) {
                        scene::Vertex x = m.vertices[v];
                        scene::SkinInfluence k = m.skin[v];
                        glm::vec3 d(0);
                        for (int j = 0; j < 4; ++j) {
                            // Each bone's bind offset Lara - Doppelgaenger; 123 rides 122 rigidly (its offset is 122's).
                            const uint16_t lb = toLara(k.bone[j]), db = k.bone[j] == 123 ? uint16_t(122) : k.bone[j];
                            if (k.weight[j] && db < dBind.size() && lb < lBind.size()) d += float(k.weight[j]) / 255.0f * (lBind[lb] - dBind[db]);
                            k.bone[j] = lb;
                        }
                        for (int c = 0; c < 3; ++c) x.position[c] += d[c];
                        braid.vertices.push_back(x);
                        braid.skin.push_back(k);
                    }
                    braid.indices.push_back(it->second);
                }
            }
            out.indexCount = uint32_t(braid.indices.size()) - out.firstIndex;
            if (!out.indexCount) continue;
            if (whole || s.blend != scene::Blend::Opaque) recolour.insert(s.textureId); // hair (plait, tuft cards), not the body's band
            if (s.materialId) materials.insert(s.materialId);
            braid.submeshes.push_back(out);
        }
    }
    if (braid.submeshes.empty()) return false;

    // Take the ponytail sheets out of Lara's cards.
    for (auto& m : lara.meshes) {
        if (m.skin.empty()) continue;
        std::vector<uint32_t> idx;
        idx.reserve(m.indices.size());
        for (auto& s : m.submeshes) {
            const uint32_t end = std::min<uint32_t>(s.firstIndex + s.indexCount, uint32_t(m.indices.size()));
            const bool cards = s.blend == scene::Blend::Alpha && std::find(cardMats.begin(), cardMats.end(), s.materialId) != cardMats.end();
            const auto first = uint32_t(idx.size());
            for (uint32_t i = s.firstIndex; i + 2 < end; i += 3) {
                bool pony = cards;
                for (uint32_t j = 0; j < 3 && pony; ++j) pony = chainWeight(m.skin[m.indices[i + j]], 116, 122) >= 128;
                if (!pony) idx.insert(idx.end(), {m.indices[i], m.indices[i + 1], m.indices[i + 2]});
            }
            s.firstIndex = first, s.indexCount = uint32_t(idx.size()) - first;
        }
        m.indices = std::move(idx);
        std::erase_if(m.submeshes, [](const scene::SubMesh& s) { return s.indexCount == 0; });
    }

    // Textures, materials and programs the braid draws with. Recoloured hair textures and the materials referring to them
    // get new ids (the Doppelgaenger keeps her own where both are loaded); everything else is copied when Lara lacks it.
    auto has = [&](uint32_t id) { return std::any_of(lara.textures.begin(), lara.textures.end(), [&](const auto& t) { return t.id == id; }); };
    auto copyTexture = [&](uint32_t id) {
        if (!id || has(id)) return;
        for (const auto& t : doppel.textures)
            if (t.id == id) { lara.textures.push_back(t), lara.textures.back().key = 0; return; }
    };
    for (uint32_t id : recolour)
        for (const auto& t : doppel.textures) {
            if (t.id != id || t.mips.empty() || t.cube) continue;
            // The braid textures carry their pattern in red (dark red hair, tinted by the material): keep the pattern
            // (red over its mean), take Lara's colour.
            const float mean = std::max(1.0f, meanColour(t)[0]);
            scene::TextureData r;
            r.id = kLegacyBraidIdBase | id, r.format = scene::PixelFormat::RGBA8, r.origin = t.origin + " recoloured to Lara's hair";
            for (const auto& mip : t.mips) {
                auto px = formats::toRgba8(t.format, mip.width, mip.height, mip.data);
                for (size_t i = 0; i + 3 < px.size(); i += 4) {
                    const float p = float(px[i]) / mean;
                    for (int c = 0; c < 3; ++c) px[i + size_t(c)] = uint8_t(std::clamp(p * hairColour[size_t(c)], 0.0f, 255.0f));
                }
                r.mips.push_back({mip.width, mip.height, std::move(px)});
            }
            lara.textures.push_back(std::move(r));
        }
    std::map<uint32_t, uint32_t> matId;
    for (const auto& mat : doppel.materials) {
        if (!materials.count(mat.id)) continue;
        scene::Material c = mat;
        bool tinted = false;
        for (auto& smp : c.samplers) {
            if (recolour.count(smp.textureId)) smp.textureId |= kLegacyBraidIdBase, tinted = true;
            else copyTexture(smp.textureId);
        }
        // Lara's tie class (category-1 diffuse) multiplies the diffuse by psParams[0..2]: neutral, the texture carries her colour.
        if (tinted && c.psParams.size() >= 3 &&
            std::any_of(c.samplers.begin(), c.samplers.end(), [](const auto& s) { return s.category == 1 && (s.textureId & kLegacyBraidIdBase); }))
            c.psParams[0] = c.psParams[1] = c.psParams[2] = 1;
        c.id = kLegacyBraidIdBase | mat.id;
        matId[mat.id] = c.id;
        for (uint64_t h : {c.vertexShader, c.pixelShader})
            if (h && std::none_of(lara.shaders.begin(), lara.shaders.end(), [&](const auto& x) { return x.hash == h; }))
                for (const auto& x : doppel.shaders)
                    if (x.hash == h) { lara.shaders.push_back(x); break; }
        lara.materials.push_back(std::move(c));
    }
    for (auto& s : braid.submeshes) {
        if (recolour.count(s.textureId)) s.textureId |= kLegacyBraidIdBase;
        else copyTexture(s.textureId);
        for (uint32_t t : s.instanceTextures) copyTexture(t);
        if (const auto it = matId.find(s.materialId); it != matId.end()) s.materialId = it->second;
    }
    lara.meshes.push_back(std::move(braid));
    return true;
}

} // namespace ou::hair
