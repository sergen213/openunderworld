#include "formats/Formats.hpp"

#include "anim/Anim.hpp"
#include "formats/Shader.hpp"
#include "formats/Uber.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <unordered_map>

namespace ou::formats {
namespace {

using Drms = std::deque<std::pair<std::string, std::shared_ptr<const cdc::Drm>>>; // deque: references stay valid on growth

const cdc::Drm* loadInto(Drms& drms, const cdc::BigfileSet& bigfile, const std::string& path) {
    auto bytes = bigfile.read(path);
    if (!bytes) return nullptr;
    return drms.emplace_back(path, std::make_shared<const cdc::Drm>(cdc::parseDrm(std::move(*bytes)))).second.get();
}

void warnUnusedSections(scene::SceneData& sc, const std::string& path, const cdc::Drm& drm) {
    std::map<cdc::SectionType, int> skipped;
    for (const auto& s : drm.sections)
        if (s.type != cdc::SectionType::Texture && s.type != cdc::SectionType::Material && s.type != cdc::SectionType::ShaderLib &&
            s.type != cdc::SectionType::RenderResource)
            ++skipped[s.type];
    for (const auto& [t, n] : skipped)
        sc.warnings.push_back(path + ": " + std::to_string(n) + " " + std::string(cdc::sectionTypeName(t)) +
                              " section(s) not used by the scene loader");
}

const cdc::Section* findSection(const Drms& drms, cdc::SectionType type, uint32_t id, const std::string** from = nullptr) {
    for (const auto& [path, drm] : drms)
        for (const auto& s : drm->sections)
            if (s.type == type && s.id == id) {
                if (from) *from = &path;
                return &s;
            }
    return nullptr;
}

// Materials referenced by submeshes with their composite-pass programs (docs/formats/SHADERS.md): VS slot 0x20
// (composite, unskinned; the renderer feeds float normals with NormalScaleOffset (1, 0)) else 0xA0, PS slot 0
// (no PSSM receive, no fade variant). The first loaded DRM containing a section id wins.
void loadMaterials(scene::SceneData& sc, const Drms& drms) {
    std::set<uint32_t> wanted;
    for (const auto& m : sc.meshes)
        for (const auto& s : m.submeshes)
            if (s.materialId) wanted.insert(s.materialId);
    std::set<uint64_t> have;
    for (const auto& c : sc.shaders) have.insert(c.hash);
    auto program = [&](uint32_t libId, std::initializer_list<uint32_t> slots) -> uint64_t {
        const cdc::Section* lib = libId ? findSection(drms, cdc::SectionType::ShaderLib, libId) : nullptr;
        if (!lib) return 0;
        try {
            const auto parsed = d3d9::parseShaderLib(lib->data);
            for (const uint32_t slot : slots)
                if (const auto* e = parsed.find(slot)) {
                    if (have.insert(e->hash).second)
                        sc.shaders.push_back({e->hash, parsed.pixel, {e->bytecode.begin(), e->bytecode.end()}});
                    return e->hash;
                }
        } catch (const cdc::FormatError& e) {
            sc.warnings.push_back("shader lib " + std::to_string(libId) + ": " + e.what());
        }
        return 0;
    };
    // Weighted-skin VS (slot 0x21, else 0xA1) writing its COLOR0 output from c[a0 + 88] (Material::skinParams).
    auto skinParams = [&](uint32_t libId) {
        const cdc::Section* lib = libId ? findSection(drms, cdc::SectionType::ShaderLib, libId) : nullptr;
        try {
            const auto parsed = lib ? d3d9::parseShaderLib(lib->data) : d3d9::ShaderLib{};
            const auto* e = parsed.find(0x21);
            if (!e) e = parsed.find(0xA1);
            if (!e) return false;
            const auto p = d3d9::parse(e->bytecode);
            int color = -1;
            for (const auto& in : p.instructions)
                if (in.op == d3d9::Dcl && in.dst.type == d3d9::Reg::Output && in.usage == d3d9::Usage::Color && !in.usageIndex)
                    color = in.dst.num;
            for (const auto& in : p.instructions)
                if (in.hasDst && in.dst.type == d3d9::Reg::Output && in.dst.num == color)
                    for (const auto& s : in.src)
                        if (s.relative && s.num == 88) return true;
        } catch (const cdc::FormatError&) {
        }
        return false;
    };
    const size_t first = sc.materials.size();
    for (const uint32_t id : wanted) {
        const cdc::Section* sec = findSection(drms, cdc::SectionType::Material, id);
        if (!sec) continue;
        MaterialShaderLibs libs;
        auto m = decodeMaterial(*sec, &libs);
        m.vertexShader = program(libs.vertex, {0x20, 0xA0});
        m.skinParams = m.vertexShader && skinParams(libs.vertex);
        // Composite PS slot 6 = the PSSM receiving variant tru.exe picks here (device +0x11484 shadowPsVariant under Wine/DXVK;
        // render::original::kPssmVariant); without its atlas it reads lit, as slot 0 (libs without one: slot 0).
        m.pixelShader = program(libs.pixel, {6, 0});
        sc.materials.push_back(std::move(m));
    }
    // Material::emissive: each pixel program parsed once (a level has ~10x fewer programs than materials).
    std::unordered_map<uint64_t, const scene::ShaderCode*> code;
    for (const auto& c : sc.shaders) code.emplace(c.hash, &c);
    std::unordered_map<uint64_t, std::optional<d3d9::Program>> parsed;
    for (size_t i = first; i < sc.materials.size(); ++i) {
        auto& m = sc.materials[i];
        const auto c = code.find(m.pixelShader);
        if (c == code.end()) continue;
        auto [it, fresh] = parsed.try_emplace(m.pixelShader);
        if (fresh) try {
                it->second = d3d9::parse(std::span<const uint8_t>(c->second->bytecode));
            } catch (const cdc::FormatError&) {
            }
        if (it->second) d3d9::materialEmissive(m, *it->second, m.emissive, &m.emissiveSource);
    }
}

// Textures referenced by submeshes, materials and instances; the first loaded DRM containing an id wins.
void loadTextures(scene::SceneData& sc, const Drms& drms) {
    std::set<uint32_t> wanted;
    for (const auto& m : sc.meshes) {
        for (const auto& s : m.submeshes) {
            if (s.textureId) wanted.insert(s.textureId);
            for (const uint32_t t : s.instanceTextures)
                if (t) wanted.insert(t);
        }
    }
    for (const auto& m : sc.materials)
        for (const auto& t : m.samplers)
            if (t.textureId && !scene::readsRenderTarget(t)) wanted.insert(t.textureId);
    if (sc.environment.sunCookie) wanted.insert(sc.environment.sunCookie);
    for (const auto& l : sc.environment.lights)
        if (l.cookie) wanted.insert(l.cookie);
    for (const auto& t : sc.textures) wanted.erase(t.id);
    for (const uint32_t id : wanted) {
        const std::string* from = nullptr;
        const cdc::Section* sec = findSection(drms, cdc::SectionType::Texture, id, &from);
        if (!sec) {
            sc.warnings.push_back("texture " + std::to_string(id) + " not found in loaded DRMs");
            continue;
        }
        std::string why;
        auto t = decodeTexture(*sec, &why);
        if (!t) {
            sc.warnings.push_back(*from + "#texture " + std::to_string(id) + ": " + why);
            continue;
        }
        t->origin = *from + "#texture " + std::to_string(id);
        sc.textures.push_back(std::move(*t));
    }
}

// Model `model`'s skin palette at frame 0 of animation-list entry `index` of `object`; empty when it equals the bind pose (or the
// skeleton / clip is missing).
std::vector<std::array<float, 16>> birthPose(const cdc::Drm& object, uint32_t model, uint32_t index) {
    const auto list = anim::animList(object);
    if (!model || index >= list.size()) return {};
    std::vector<std::string> warnings;
    for (const auto& sk : anim::decodeSkeletons(object, warnings)) {
        if (sk.renderModelId != model) continue;
        for (const auto& s : object.sections)
            if (s.type == cdc::SectionType::Animation && s.id == list[index].animId) {
                const auto clip = anim::decodeClip(s.data);
                if (!clip.keyCount) return {};
                const auto palette = anim::skinPalette(sk, anim::worldMatrices(sk, anim::sample(clip, sk, 0.0, false)));
                std::vector<std::array<float, 16>> out(palette.size());
                bool bind = true;
                for (size_t b = 0; b < palette.size(); ++b) {
                    std::memcpy(out[b].data(), &palette[b][0][0], sizeof out[b]);
                    for (int k = 0; k < 16; ++k) bind = bind && std::abs(out[b][size_t(k)] - (k % 5 == 0 ? 1.0f : 0.0f)) < 1e-4f; // frame 0 = bind pose
                }
                return bind ? std::vector<std::array<float, 16>>{} : out;
            }
        return {};
    }
    return {};
}

// Copy of `meshes` with `matrix` as model transform.
// `textures`: per-placement instance textures (IMF +0x4C..) replacing the primgroup defaults where non-zero.
void place(scene::SceneData& sc, const std::vector<scene::MeshData>& meshes, const float matrix[16], const std::string& tag,
           const uint32_t* textures = nullptr) {
    for (const auto& m : meshes) {
        auto& p = sc.meshes.emplace_back(m);
        std::copy(matrix, matrix + 16, p.transform);
        p.origin += tag;
        if (textures)
            for (auto& s : p.submeshes)
                for (int k = 0; k < 4; ++k)
                    if (textures[k]) s.instanceTextures[k] = textures[k];
    }
}

// Light maps read without coordinates: class-1 instance textures (light maps, SHADERS.md) are sampled at TEXCOORD1, but
// some meshes' vertex declarations have none (l1_seafloor's palm kelp and fan coral, l2_flushtunnel's sea fans and
// seaweed, jungle grass). tru.exe then reads an undeclared vertex input (undefined in D3D9; zero under DXVK): uv (0, 0)
// for the whole mesh, the bilinear blend of the map's four corner texels. Where one of those is the black padding of a
// light-map atlas (palm kelp's 1340: atlas patches of the l1 instances), the plant drew black: a silhouette, plain in
// Enhanced water's clear medium (RENDERING.md "Under water"). Those submeshes read a 1x1 map of the light map's mean
// instead (texels > 0, padding excluded): the average light baked for that asset. Maps whose corners are lit (the
// flushtunnel / grass gradients, fan coral's flat map) keep tru.exe's corner read. Id: the source map's |
// kMeanLightMapBit (deterministic, so units merge by id).
constexpr uint32_t kMeanLightMapBit = 0x40000000u;
void meanLightMaps(scene::SceneData& sc) {
    std::unordered_map<uint32_t, const scene::Material*> materials;
    for (const auto& m : sc.materials) materials.emplace(m.id, &m);
    std::unordered_map<uint32_t, size_t> textures;
    for (size_t i = 0; i < sc.textures.size(); ++i) textures.emplace(sc.textures[i].id, i);
    std::unordered_map<uint32_t, uint32_t> replaced; // source light map -> its mean map, 0 = kept
    auto meanOf = [&](uint32_t src) -> uint32_t {
        if (const auto r = replaced.find(src); r != replaced.end()) return r->second;
        uint32_t& out = replaced[src];
        const auto it = textures.find(src);
        if (it == textures.end() || sc.textures[it->second].cube || sc.textures[it->second].mips.empty()) return out = 0;
        const scene::TextureData& t = sc.textures[it->second];
        const uint32_t w = t.mips[0].width, h = t.mips[0].height;
        const auto rgba = toRgba8(t.format, w, h, t.mips[0].data);
        if (rgba.size() < size_t(w) * h * 4) return out = 0;
        auto black = [&](uint32_t x, uint32_t y) { const uint8_t* p = &rgba[(size_t(y) * w + x) * 4]; return (p[0] | p[1] | p[2]) == 0; };
        if (!black(0, 0) && !black(w - 1, 0) && !black(0, h - 1) && !black(w - 1, h - 1)) return out = 0;
        uint64_t sum[3] = {}, n = 0;
        for (size_t p = 0; p < size_t(w) * h * 4; p += 4)
            if (rgba[p] | rgba[p + 1] | rgba[p + 2]) sum[0] += rgba[p], sum[1] += rgba[p + 1], sum[2] += rgba[p + 2], ++n;
        if (!n) return out = 0; // an all-black map (global 121) reads black either way
        scene::TextureData mean;
        mean.id = src | kMeanLightMapBit;
        mean.mips.push_back({1, 1, {uint8_t(sum[0] / n), uint8_t(sum[1] / n), uint8_t(sum[2] / n), 255}});
        mean.origin = t.origin + " (mean)";
        out = mean.id;
        textures.emplace(mean.id, sc.textures.size());
        sc.textures.push_back(std::move(mean));
        return out;
    };
    for (auto& m : sc.meshes) {
        if (std::any_of(m.vertices.begin(), m.vertices.end(), [](const scene::Vertex& v) { return v.uv1[0] != 0 || v.uv1[1] != 0; }))
            continue;
        for (auto& s : m.submeshes) {
            const auto mat = materials.find(s.materialId);
            if (mat == materials.end()) continue;
            const auto& samplers = mat->second->samplers;
            const auto lm = std::find_if(samplers.begin(), samplers.end(),
                                         [](const scene::MaterialSampler& t) { return t.source == 2 && t.cls == 1; });
            if (lm == samplers.end()) continue;
            const uint32_t src = s.instanceTextures[0] ? s.instanceTextures[0] : lm->textureId;
            if (src && !(src & kMeanLightMapBit))
                if (const uint32_t id = meanOf(src)) s.instanceTextures[0] = id;
        }
    }
}

} // namespace

scene::SceneData loadDrmScene(const cdc::BigfileSet& bigfile, std::string_view drmPath, bool withDependencies) {
    scene::SceneData sc;
    Drms drms;
    if (!loadInto(drms, bigfile, std::string(drmPath))) throw cdc::FormatError("not in bigfile: " + std::string(drmPath));
    if (withDependencies) {
        const auto deps = drms.front().second->dependencies;
        for (const auto& d : deps) {
            const std::string path = "pc-w\\" + d + ".drm";
            try {
                if (!loadInto(drms, bigfile, path)) sc.warnings.push_back("dependency not in bigfile: " + path);
            } catch (const cdc::FormatError& e) {
                sc.warnings.push_back(path + ": " + e.what());
            }
        }
    }
    for (const auto& [path, data] : drms) {
        const auto& drm = *data;
        // Skinned models: link each mesh to the skeleton deforming its render model (docs/formats/ANIMATION.md).
        const size_t base = sc.skeletons.size();
        for (auto& s : anim::decodeSkeletons(drm, sc.warnings)) sc.skeletons.push_back(std::move(s));
        for (auto& [id, meshes] : decodeRenderResources(drm, sc.warnings, path))
            for (auto& m : meshes) {
                for (size_t k = base; k < sc.skeletons.size(); ++k)
                    if (!m.skin.empty() && sc.skeletons[k].renderModelId == id) m.skeleton = int32_t(k);
                sc.meshes.push_back(std::move(m));
            }
        warnUnusedSections(sc, path, drm);
    }
    loadMaterials(sc, drms);
    loadTextures(sc, drms);
    meanLightMaps(sc);
    return sc;
}

scene::SceneData loadLevelScene(const cdc::BigfileSet& bigfile, std::string_view unitPath,
                                std::vector<std::shared_ptr<const cdc::Drm>>* objectResources) {
    scene::SceneData sc;
    Drms drms;
    const std::string unitName(unitPath);
    const cdc::Drm* unit = loadInto(drms, bigfile, unitName);
    if (!unit) throw cdc::FormatError("not in bigfile: " + unitName);
    const Unit u = parseUnit(*unit);
    sc.environment = u.environment;

    // Level geometry: the unit plus its stream-group DRMs. Terrain and cell meshes are in world
    // space; models referenced by IMF DTPs are placed per IMF record instead.
    std::vector<const cdc::Drm*> levelDrms{unit};
    for (const auto& g : u.streamGroups) {
        const std::string path = "pc-w\\streamgroups\\" + g + ".drm";
        try {
            if (const auto* d = loadInto(drms, bigfile, path)) levelDrms.push_back(d);
            else sc.warnings.push_back("stream group not in bigfile: " + path);
        } catch (const cdc::FormatError& e) {
            sc.warnings.push_back(path + ": " + e.what());
        }
    }
    std::map<uint32_t, uint32_t> imfModel; // DTP id -> render model id (DTP +4, observed)
    for (const auto& p : u.imfs) imfModel.emplace(p.dtpId, 0);
    std::map<uint32_t, std::vector<scene::MeshData>> levelModels; // render resource id -> meshes
    for (size_t i = 0; i < levelDrms.size(); ++i) {
        const auto& drm = *levelDrms[i];
        for (const auto& s : drm.sections)
            if (s.type == cdc::SectionType::DtpData && imfModel.contains(s.id) && s.data.size() >= 8)
                std::memcpy(&imfModel[s.id], s.data.data() + 4, 4);
        for (auto& [id, meshes] : decodeRenderResources(drm, sc.warnings, drms[i].first, u.environment.lights))
            levelModels.emplace(id, std::move(meshes));
        warnUnusedSections(sc, drms[i].first, drm);
    }
    std::set<uint32_t> placedModels;
    for (const auto& [dtp, model] : imfModel) placedModels.insert(model);
    for (auto& [id, meshes] : levelModels)
        if (!placedModels.contains(id))
            for (auto m : meshes) {
                if (std::ranges::find(u.exteriorTerrains, id) != u.exteriorTerrains.end())
                    for (auto& s : m.submeshes) s.exterior = true, s.castsShadow = false; // not queued for shadows (0x511E20 PCRenderTerrain_DrawShadowPass)
                sc.meshes.push_back(std::move(m));
            }
    std::map<uint32_t, size_t> unresolvedImf;
    for (const auto& p : u.imfs) {
        const auto it = levelModels.find(imfModel[p.dtpId]);
        if (it == levelModels.end()) { ++unresolvedImf[p.dtpId]; continue; }
        place(sc, it->second, p.matrix, " @imf " + p.name, p.textures);
    }
    for (const auto& [dtp, n] : unresolvedImf)
        sc.warnings.push_back(unitName + ": " + std::to_string(n) + " IMF placement(s) of DTP " + std::to_string(dtp) +
                              " without a decoded render model");

    // Intros: object id -> objectlist.txt name -> pc-w\<name>.drm -> Object model 0 (an instance starts on model 0:
    // 0x5BCC30 INSTANCE_IntroduceInstance -> 0x5BA810 INSTANCE_InitFromObject model argument 0; the distance LOD switch 0x5B5D20 INSTANCE_UpdateDistanceLodModel needs oflags 0x400000, which no placed
    // object has).
    const auto listBytes = bigfile.read("\\tr8\\pc-w\\objectlist.txt");
    if (!listBytes) sc.warnings.push_back("\\tr8\\pc-w\\objectlist.txt not in bigfile: intros not placed");
    const auto objectNames = listBytes ? parseObjectList({reinterpret_cast<const char*>(listBytes->data()), listBytes->size()})
                                       : std::map<uint16_t, std::string>{};
    // sections: uber sections drawn with a model of their own (below), by section index; models: the other models a
    // section's state action 1 switches it to, by (section, model)
    struct ObjectMeshes {
        std::string name; std::vector<scene::MeshData> meshes; size_t intros = 0; std::string problem; bool hidden = false;
        const cdc::Drm* drm = nullptr; uint32_t model = 0; // model 0's render model, for the birth pose
        std::map<uint32_t, std::vector<std::array<float, 16>>> birthPoses; // by animation-list index (empty: the bind pose)
        std::vector<std::pair<uint32_t, std::vector<scene::MeshData>>> sections;
        std::vector<std::pair<std::pair<uint32_t, uint32_t>, std::vector<scene::MeshData>>> models;
    };
    std::map<uint16_t, ObjectMeshes> objects;
    // The treasures the reward urns give birth to when broken (formats::birthIntros): dormant intros of ours, placed
    // like the unit's own (ou-game shows them once born, World::introduced).
    std::vector<Intro> intros = u.intros;
    if (listBytes)
        for (auto& b : birthIntros(bigfile, u, objectNames)) intros.push_back(std::move(b.intro));
    for (const auto& in : intros) {
        if (!listBytes || in.objectId == kMarkerObjectId) continue;
        // Dormant intros (formats::dormant) exist only once a script or cinematic introduces them: placed, tagged
        // " @dormant" (ou-game hides them until then, script::Runtime::born; the viewer drops them).
        auto [it, fresh] = objects.try_emplace(in.objectId);
        auto& o = it->second;
        ++o.intros;
        if (fresh) {
            const auto n = objectNames.find(in.objectId);
            if (n == objectNames.end()) {
                o.problem = "object id not in objectlist.txt";
            } else {
                o.name = n->second;
                const std::string path = "pc-w\\" + o.name + ".drm";
                try {
                    const auto resource = bigfile.objectDrm(o.name);
                    if (resource) {
                        drms.emplace_back(path, resource);
                        if (objectResources) objectResources->push_back(resource);
                    }
                    const auto* d = resource.get();
                    if (!d) {
                        o.problem = path + " not in bigfile";
                    } else if (objectFlags(*d) & (kObjectHiddenAtBirth | kObjectNoInstanceDraw)) {
                        o.hidden = true; // trigger/sound volumes, camera anchors, dispatchers, fx_* effect proxies, ...
                    } else {
                        const auto ids = objectRenderModels(*d);
                        const uint32_t model = ids.empty() ? 0 : ids[0];
                        o.drm = d, o.model = model;
                        auto decoded = decodeRenderResources(*d, sc.warnings, path);
                        std::optional<UberObjectData> uber;
                        try { uber = loadUberObject(*d); } catch (const cdc::FormatError&) {}
                        if (!uber || uber->sections.empty()) {
                            if (model && !decoded[model].empty()) {
                                o.meshes = decoded[model];
                                // The articulated models need independent transforms. The same section upload path
                                // used by uber objects handles their authored hinges (World::uberSectionBody).
                                for (const uint32_t k : rigidBodyModelsOnBody(*d, true))
                                    if (k < ids.size() && ids[k] && !decoded[ids[k]].empty()) o.sections.push_back({k, decoded[ids[k]]});
                            } else {
                                o.problem = model ? "model has no drawable batches" : "object has no render model";
                            }
                        } else {
                            // Uber objects (class 79): UberObjectComposite (0x4D7D50 UberObjectComposite_ctor) hides the intro's own instance
                            // (flags 0x800) and every section is an instance of its record's model (+0x18) at the
                            // object's transform (0x4D3DA0 UberObject_CreateSectionInstances -> 0x4D1110 UberObject_CreateSectionInstance -> 0x4D0E50 UberObject_BirthSectionInstance). The first section on model 0
                            // stays the object's own mesh (posed by its script, its model-0 joint); the others are
                            // tagged " @section <index>" (ou-game poses them by World::uberSectionBody). Without a
                            // section on model 0 (sa_uo_naga_statue) model 0 is not drawn. State action 1 (0x4D86A0 UberSection_ExecuteStateAction)
                            // sets a section instance's model (+0x234) at runtime (ms_uo_break_pipe: the broken pipe,
                            // model 1): every model a section can switch to is placed as well, tagged
                            // " @section <index> @model <model>"; ou-game draws the one the section shows
                            // (World::uberSectionModel) and collapses the others.
                            bool main = false;
                            for (uint32_t k = 0; k < uber->sections.size(); ++k) {
                                const uint32_t m = uber->sections[k].model;
                                std::set<uint32_t> switched;
                                for (const auto& actions : uber->sections[k].stateActions)
                                    for (const auto& a : actions)
                                        if (a.type == 1 && (a.value & 0xFF) != m) switched.insert(a.value & 0xFF);
                                for (const uint32_t to : switched)
                                    if (to < ids.size() && ids[to] && !decoded[ids[to]].empty()) o.models.push_back({{k, to}, decoded[ids[to]]});
                                if (m >= ids.size() || !ids[m] || decoded[ids[m]].empty()) continue;
                                if (m == 0 && !main) main = true, o.meshes = decoded[ids[m]];
                                else o.sections.push_back({k, decoded[ids[m]]});
                            }
                            if (!main && o.sections.empty() && o.models.empty()) o.problem = "no uber section has a drawable model";
                        }
                    }
                } catch (const cdc::FormatError& e) {
                    o.problem = path + ": " + e.what();
                }
            }
        }
        if (o.hidden || introHidden(in)) continue;
        float m[16];
        introMatrix(in, m);
        const std::string tag = std::string(dormant(in) ? " @dormant" : "") + " @intro " + std::to_string(in.uniqueId);
        const size_t first = sc.meshes.size();
        place(sc, o.meshes, m, tag);
        // The birth pose (birthAnimation): model 0's skin palette at frame 0 of the animation the instance starts with [O Wine: l7_yggdrasil's
        // co_amelia_temp 8790 holds its "pose" clip's frame 0, bone 1 at intro + (6.57, -2449, 328.4), not the bind pose].
        if (const auto a = o.drm && !o.meshes.empty() ? birthAnimation(*o.drm, in) : std::nullopt) {
            auto [pose, fresh] = o.birthPoses.try_emplace(*a);
            if (fresh) pose->second = birthPose(*o.drm, o.model, *a);
            if (!pose->second.empty())
                for (size_t i = first; i < sc.meshes.size(); ++i)
                    if (!sc.meshes[i].skin.empty()) sc.meshes[i].birthPalette = pose->second;
        }
        for (const auto& [k, meshes] : o.sections) place(sc, meshes, m, tag + " @section " + std::to_string(k));
        for (const auto& [km, meshes] : o.models)
            place(sc, meshes, m, tag + " @section " + std::to_string(km.first) + " @model " + std::to_string(km.second));
    }
    for (const auto& [id, o] : objects)
        if (!o.problem.empty())
            sc.warnings.push_back(unitName + ": object " + std::to_string(id) + (o.name.empty() ? "" : " (" + o.name + ")") +
                                  ", " + std::to_string(o.intros) + " intro(s) not drawn: " + o.problem);

    loadMaterials(sc, drms);
    loadTextures(sc, drms);
    meanLightMaps(sc);
    return sc;
}

} // namespace ou::formats
