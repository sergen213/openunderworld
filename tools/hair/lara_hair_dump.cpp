// Lara hair reference dump (docs/hair/LARA_GROOM.md "Original asset reference").
// For each outfit object DRM: every submesh of the skinned render models (bone influences, material state, textures),
// the head / hair submeshes as OBJ, the skeleton (bind positions) and the render-model cloth chains (anim::decodeHair).
// Game data is written to <outDir> only (keep it out of the repository). tools/hair/lara_hair_report.py turns the
// raw textures into PNGs, renders previews and measures colours.
//
//   ou-lara-hair <gameDir> <outDir> [objectName...]     (default: every lara* outfit object with a DRM)
#include "anim/Anim.hpp"
#include "cdc/Cdc.hpp"
#include "cine/Cine.hpp"
#include "formats/Formats.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>

namespace fs = std::filesystem;
using nlohmann::json;
using namespace ou;

namespace {

// Head, neck and hair bones (docs/formats/ANIMATION.md): neck 16, head 17, face 18..51, hair attach 113..115, chains 116..152.
bool headBone(uint32_t b) { return (b >= 16 && b <= 51) || (b >= 113 && b <= 152); }
bool hairBone(uint32_t b) { return b >= 113 && b <= 152; }

const char* blendName(scene::Blend b) {
    switch (b) {
    case scene::Blend::Opaque: return "opaque";
    case scene::Blend::Alpha: return "alpha";
    case scene::Blend::Additive: return "additive";
    case scene::Blend::Average: return "average";
    }
    return "?";
}

const char* formatName(scene::PixelFormat f) {
    switch (f) {
    case scene::PixelFormat::RGBA8: return "RGBA8";
    case scene::PixelFormat::BGRA8: return "BGRA8";
    case scene::PixelFormat::BC1: return "DXT1";
    case scene::PixelFormat::BC2: return "DXT3";
    case scene::PixelFormat::BC3: return "DXT5";
    }
    return "?";
}

json dumpOutfit(const cdc::BigfileSet& bf, const std::string& name, const fs::path& dir) {
    const std::string drmPath = "pc-w\\" + name + ".drm";
    auto bytes = bf.read(drmPath);
    if (!bytes) return nullptr;
    const cdc::Drm drm = cdc::parseDrm(std::move(*bytes));
    const scene::SceneData sc = formats::loadDrmScene(bf, drmPath);
    fs::create_directories(dir);
    json out{{"object", name}, {"drm", drmPath}};

    std::map<uint32_t, const cdc::Section*> sections;
    for (const auto& s : drm.sections) sections[s.id * 16 + uint32_t(s.type)] = &s;
    auto section = [&](uint32_t id, cdc::SectionType t) -> const cdc::Section* {
        const auto it = sections.find(id * 16 + uint32_t(t));
        return it == sections.end() ? nullptr : it->second;
    };

    // Skeletons and cloth chains.
    for (size_t si = 0; si < sc.skeletons.size(); ++si) {
        const auto& sk = sc.skeletons[si];
        const auto bind = anim::bindPositions(sk);
        json bones = json::array();
        for (size_t b = 0; b < sk.bones.size(); ++b)
            bones.push_back({{"index", b}, {"parent", sk.bones[b].parent},
                             {"pivot", {sk.bones[b].pivot[0], sk.bones[b].pivot[1], sk.bones[b].pivot[2]}},
                             {"bind", {bind[b].x, bind[b].y, bind[b].z}}});
        json js{{"index", si}, {"renderModel", sk.renderModelId}, {"boneCount", sk.bones.size()}, {"bones", bones}};
        const anim::HairRig rig = anim::decodeHair(drm, sk);
        json parts = json::array(), links = json::array();
        for (const auto& p : rig.particles)
            parts.push_back({{"bone", p.bone}, {"pred", p.pred}, {"pinned", p.pinned}, {"group", p.group},
                             {"bind", {bind[p.bone].x, bind[p.bone].y, bind[p.bone].z}}});
        for (const auto& l : rig.links) links.push_back({{"a", l.a}, {"b", l.b}, {"rest", l.rest}});
        js["cloth"] = {{"particles", parts}, {"links", links}};
        if (!rig.particles.empty()) { // particles as vertices (bone order), constraints as lines, for Blender
            std::ofstream c(dir / "chains.obj");
            c << "# " << drmPath << " cloth chains of render model " << sk.renderModelId << ": vertex i = particle i (bone 116 + i)\n";
            for (const auto& p : rig.particles) c << "v " << bind[p.bone].x << ' ' << bind[p.bone].y << ' ' << bind[p.bone].z << '\n';
            for (const auto& l : rig.links) c << "l " << l.a + 1 << ' ' << l.b + 1 << '\n';
        }
        // tru.exe's chain cloth in the object's default mode (cine::actorCloth: per group the parameter set and its collision shapes,
        // radii verbatim). The bind pose has no rotations, so a shape end's model-space bind position = bone bind + offset.
        const cine::ChainCloth cloth = cine::actorCloth(drm, sk);
        for (const auto& g : cloth.groups()) {
            json shapes = json::array();
            auto end = [&](const cine::ChainCloth::ShapeEnd& e) {
                const glm::vec3 p = bind[e.bone] + e.offset;
                return json{{"bone", e.bone}, {"offset", {e.offset.x, e.offset.y, e.offset.z}}, {"bind", {p.x, p.y, p.z}}};
            };
            for (const auto& s : g.shapes) {
                json jsh{{"kind", s.kind == 0 ? "sphere" : s.kind == 1 ? "capsule" : "plane"}, {"perLink", s.impulse == 1},
                         {"radius", s.radius}, {"a", end(s.a)}};
                if (s.kind == 1) jsh["b"] = end(s.b);
                shapes.push_back(jsh);
            }
            js["chainCloth"].push_back({{"attach", g.attach}, {"strandLength", g.strand}, {"active", g.active},
                                        {"particles", g.particles.size()}, {"links", g.links.size()},
                                        {"gravityPerFrame2", g.gravity}, {"damping", g.damping}, {"drive", g.drive},
                                        {"velocityIterations", g.velocityIterations}, {"positionIterations", g.positionIterations},
                                        {"substeps", g.substeps}, {"boneMode", g.boneMode}, {"shapes", shapes}});
        }
        out["skeletons"].push_back(js);
    }

    // Body point cloud for collision proxies: bind position of every skinned vertex, keyed by its dominant bone, per skeleton.
    {
        std::map<int32_t, std::map<uint32_t, std::vector<float>>> points;
        for (const auto& m : sc.meshes) {
            if (m.skin.empty()) continue;
            for (size_t v = 0; v < m.vertices.size(); ++v) {
                const auto& k = m.skin[v];
                const int best = int(std::max_element(k.weight, k.weight + 4) - k.weight);
                auto& p = points[m.skeleton][k.bone[best]];
                p.insert(p.end(), m.vertices[v].position, m.vertices[v].position + 3);
            }
        }
        json jp = json::object();
        for (const auto& [sk, bones] : points)
            for (const auto& [b, p] : bones) jp[std::to_string(sk)][std::to_string(b)] = p;
        std::ofstream(dir / "body_points.json") << jp.dump();
    }

    // Submeshes of every skinned mesh; OBJ of the head / hair ones.
    std::set<uint32_t> textures;
    std::ofstream obj(dir / "head_hair.obj");
    obj << "# " << drmPath << " head/hair submeshes, bind pose, model space (game units, z up, -y facing)\n";
    size_t objBase = 1;
    for (size_t mi = 0; mi < sc.meshes.size(); ++mi) {
        const auto& m = sc.meshes[mi];
        if (m.skin.empty()) continue;
        for (size_t smi = 0; smi < m.submeshes.size(); ++smi) {
            const auto& s = m.submeshes[smi];
            std::set<uint32_t> verts(m.indices.begin() + s.firstIndex, m.indices.begin() + s.firstIndex + s.indexCount);
            std::map<uint32_t, double> weight;       // bone -> summed weight
            std::map<uint32_t, uint32_t> dominant;   // bone -> vertices it dominates
            size_t hairVerts = 0, headVerts = 0, hairTouched = 0;
            float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
            for (const uint32_t v : verts) {
                const auto& k = m.skin[v];
                int best = 0;
                bool touches = false;
                for (int j = 0; j < 4; ++j) {
                    if (!k.weight[j]) continue;
                    weight[k.bone[j]] += k.weight[j] / 255.0;
                    if (k.weight[j] > k.weight[best]) best = j;
                    touches |= hairBone(k.bone[j]);
                }
                ++dominant[k.bone[best]];
                hairVerts += hairBone(k.bone[best]), headVerts += headBone(k.bone[best]), hairTouched += touches;
                for (int c = 0; c < 3; ++c) lo[c] = std::min(lo[c], m.vertices[v].position[c]), hi[c] = std::max(hi[c], m.vertices[v].position[c]);
            }
            json jw = json::object(), jd = json::object();
            for (const auto& [b, w] : weight) jw[std::to_string(b)] = w;
            for (const auto& [b, n] : dominant) jd[std::to_string(b)] = n;
            json js{{"mesh", mi}, {"origin", m.origin}, {"submesh", smi}, {"skeleton", m.skeleton},
                    {"vertices", verts.size()}, {"triangles", s.indexCount / 3}, {"material", s.materialId},
                    {"blend", blendName(s.blend)}, {"alphaRef", s.alphaRef}, {"doubleSided", s.doubleSided},
                    {"depthWrite", s.depthWrite}, {"castsShadow", s.castsShadow}, {"drawGroup", s.drawGroup},
                    {"diffuse", s.textureId}, {"bboxMin", {lo[0], lo[1], lo[2]}}, {"bboxMax", {hi[0], hi[1], hi[2]}},
                    {"boneWeight", jw}, {"dominantBone", jd}, {"hairDominantVerts", hairVerts},
                    {"hairTouchedVerts", hairTouched}, {"headDominantVerts", headVerts}};
            if (const auto* ms = s.materialId ? section(s.materialId, cdc::SectionType::Material) : nullptr) {
                json jt = json::array();
                for (const auto& t : formats::materialTextures(*ms)) jt.push_back({{"id", t.textureId}, {"category", t.category}, {"slot", t.slot}});
                js["materialTextures"] = jt;
                const auto mat = formats::decodeMaterial(*ms);
                js["materialBlendMode"] = mat.blendMode;
                js["psParams"] = mat.psParams;
                js["vsParams"] = mat.vsParams;
            }
            const bool head = headVerts * 2 >= verts.size() || hairTouched > 0;
            js["dumped"] = head;
            out["submeshes"].push_back(js);
            if (!head) continue;
            for (const auto& t : js.value("materialTextures", json::array())) textures.insert(t["id"].get<uint32_t>());
            // OBJ group: positions/uv/normals of this submesh's vertices (renumbered), and its triangles.
            const std::string g = "m" + std::to_string(mi) + "_s" + std::to_string(smi) + "_mat" + std::to_string(s.materialId) +
                                  "_tex" + std::to_string(s.textureId) + "_" + blendName(s.blend);
            obj << "o " << g << "\n";
            std::map<uint32_t, size_t> remap;
            json skin = json::array(), tris = json::array();
            for (const uint32_t v : verts) {
                remap[v] = objBase + remap.size();
                const auto& x = m.vertices[v];
                obj << "v " << x.position[0] << ' ' << x.position[1] << ' ' << x.position[2] << "\nvt " << x.uv[0] << ' ' << 1 - x.uv[1]
                    << "\nvn " << x.normal[0] << ' ' << x.normal[1] << ' ' << x.normal[2] << '\n';
                const auto& k = m.skin[v];
                skin.push_back({{"b", {k.bone[0], k.bone[1], k.bone[2], k.bone[3]}}, {"w", {k.weight[0], k.weight[1], k.weight[2], k.weight[3]}},
                                {"p", {x.position[0], x.position[1], x.position[2]}}, {"uv", {x.uv[0], x.uv[1]}}});
            }
            for (uint32_t i = s.firstIndex; i + 2 < s.firstIndex + s.indexCount; i += 3) {
                const size_t a = remap[m.indices[i]], b = remap[m.indices[i + 1]], c = remap[m.indices[i + 2]];
                obj << "f " << a << '/' << a << '/' << a << ' ' << b << '/' << b << '/' << b << ' ' << c << '/' << c << '/' << c << '\n';
                tris.push_back({a - objBase, b - objBase, c - objBase});
            }
            objBase += remap.size();
            std::ofstream(dir / (g + ".skin.json")) << json{{"group", g}, {"vertices", skin}, {"triangles", tris}}.dump();
            out["submeshes"].back()["objGroup"] = g;
        }
    }

    // Textures of the dumped submeshes' materials: raw RGBA8 mip 0.
    for (const uint32_t id : textures) {
        const auto* s = section(id, cdc::SectionType::Texture);
        const auto t = s ? formats::decodeTexture(*s) : std::nullopt;
        if (!t || t->cube || t->mips.empty()) {
            out["textures"].push_back({{"id", id}, {"decoded", false}});
            continue;
        }
        const auto& mip = t->mips[0];
        const auto rgba = formats::toRgba8(t->format, mip.width, mip.height, mip.data);
        const std::string file = "tex_" + std::to_string(id) + ".rgba";
        std::ofstream(dir / file, std::ios::binary).write(reinterpret_cast<const char*>(rgba.data()), std::streamsize(rgba.size()));
        out["textures"].push_back({{"id", id}, {"decoded", true}, {"width", mip.width}, {"height", mip.height},
                                   {"format", formatName(t->format)}, {"mips", t->mips.size()}, {"raw", file}});
    }
    std::ofstream(dir / "outfit.json") << out.dump(1);
    return out;
}

} // namespace

int main(int argc, char** argv) try {
    if (argc < 3) {
        std::fprintf(stderr, "usage: ou-lara-hair <gameDir> <outDir> [objectName...]\n");
        return 2;
    }
    const cdc::BigfileSet bf(argv[1]);
    const fs::path outDir(argv[2]);
    // Outfit objects (objectlist 8..19, docs/GAMEPLAY.md "Outfits"); cutscenes draw the player outfit, there is no
    // separate cinematic Lara model (docs/formats/cinematics/actors.tsv: every Lara actor is the "(player)" instance).
    std::vector<std::string> names(argv + 3, argv + argc);
    if (names.empty())
        names = {"lara", "lara_bikini", "lara_casual", "lara_doppelganger", "lara_jungle_a", "lara_jungle_b", "lara_jungle_heavy",
                 "lara_mom_thrall", "lara_snow_heavy", "lara_snow_light", "lara_wetsuit_cold", "lara_wetsuit_warm", "co_lara_backpack"};
    json index = json::array();
    for (const auto& n : names) {
        const json o = dumpOutfit(bf, n, outDir / n);
        std::printf("%-20s %s\n", n.c_str(), o.is_null() ? "no DRM" : (std::to_string(o["submeshes"].size()) + " submeshes").c_str());
        if (!o.is_null()) index.push_back(n);
    }
    std::ofstream(outDir / "index.json") << index.dump(1);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
}
