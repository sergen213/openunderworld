// Cutscene inventory (docs/formats/cinematics/README.md).
#include "cine/Inventory.hpp"

#include "anim/Anim.hpp"
#include "cine/Cine.hpp"
#include "formats/Formats.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <set>

namespace ou::cine {

namespace {

namespace fs = std::filesystem;
using cdc::FormatError;

void appendFormatted(std::string& out, const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    out.append(buf, size_t(std::clamp(n, 0, int(sizeof buf) - 1)));
}

std::string lowercase(std::string s) {
    for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string joinOrNone(const std::vector<std::string>& v, const char* sep, const char* none) {
    std::string s;
    for (const auto& x : v) s += (s.empty() ? "" : sep) + x;
    return s.empty() ? none : s;
}

uint32_t readU32(std::span<const uint8_t> bytes, size_t offset) {
    uint32_t value = 0;
    if (offset + 4 <= bytes.size()) std::memcpy(&value, bytes.data() + offset, 4);
    return value;
}

// Language records of a bigfile path (CONTAINERS.md §1.4: spec mask bits 0-4 = en fr de it es; 0xFFFFFFFF = one record for all).
std::string languages(const std::vector<cdc::Bigfile>& archives, const std::string& path) {
    std::set<uint32_t> masks;
    for (const auto& a : archives)
        for (const auto& r : a.find(cdc::pathHash(path))) masks.insert(r.specMask);
    if (masks.empty()) return "missing";
    if (masks == std::set<uint32_t>{0xFFFFFFFFu}) return "any";
    static constexpr const char* kNames[] = {"en", "fr", "de", "it", "es"};
    std::vector<std::string> out;
    for (uint32_t b = 0; b < 5; ++b)
        if (std::ranges::any_of(masks, [&](uint32_t m) { return m != 0xFFFFFFFFu && (m >> b & 1); })) out.emplace_back(kNames[b]);
    return joinOrNone(out, ",", "none");
}

// Bink 1 header ('BIKi', libavformat bink demuxer): +8 frames, +20 width, +24 height, +28 / +32 fps numerator / denominator,
// +40 audio tracks (VIDEO.md §1 table: same values).
struct Bink { uint32_t frames = 0, width = 0, height = 0, fpsNum = 0, fpsDen = 0, tracks = 0; };
std::optional<Bink> readBink(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::vector<uint8_t> h(44);
    if (!f.read(reinterpret_cast<char*>(h.data()), 44) || std::memcmp(h.data(), "BIK", 3) != 0) return std::nullopt;
    return Bink{readU32(h, 8), readU32(h, 20), readU32(h, 24), readU32(h, 28), readU32(h, 32), readU32(h, 40)};
}

bool isIdentityRotationScale(const glm::mat4& m) {
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r)
            if (std::fabs(m[c][r] - (c == r ? 1.0f : 0.0f)) > 1e-4f) return false;
    return true;
}

// What ou-game draws for an actor (app/game/Cinematic.cpp over cine::actorScene) and its skeleton's bone count.
struct Model { std::string what, bones = "-"; };
Model actorModel(const cdc::BigfileSet& bf, const std::string& object, const Instance& inst) {
    const std::string path = "pc-w\\" + object + ".drm";
    const auto bytes = bf.read(path);
    if (!bytes) return {"missing object DRM"};
    const bool proxy = formats::objectFlags(cdc::parseDrm(*bytes)) & formats::kObjectNoInstanceDraw;
    const auto s = actorScene(bf, object, inst.bones);
    const auto boneCount = [](const scene::Skeleton& skeleton) { return std::to_string(skeleton.bones.size()); };
    if (proxy) return {"effect proxy (draws nothing)", s.skeletons.empty() ? "-" : boneCount(s.skeletons[0])};
    if (!s.meshes.empty() && s.meshes[0].skeleton >= 0) {
        const auto& skinSkeleton = s.skeletons[size_t(s.meshes[0].skeleton)];
        return {"skinned render model " + std::to_string(skinSkeleton.renderModelId) + ", " + std::to_string(s.meshes.size()) + " meshes", boneCount(skinSkeleton)};
    }
    if (!s.meshes.empty()) return {"rigid meshes on bone 0, " + std::to_string(s.meshes.size()) + " meshes"};
    if (s.skeletons.empty()) return {"nothing (skipped)"};
    if (!inst.lights.empty()) return {"light rig (skeleton only)", boneCount(s.skeletons[0])};
    return {"skeleton only (kept only if it owns effects)", boneCount(s.skeletons[0])};
}

} // namespace

Inventory inventory(const fs::path& gameDir) {
    const cdc::BigfileSet bf(gameDir);
    std::vector<cdc::Bigfile> archives; // lookup order as BigfileSet: patch first
    for (const char* a : {"patch.000", "bigfile.000"})
        if (fs::exists(gameDir / a)) archives.emplace_back(gameDir / a);
    const auto text = [&](const char* path) {
        const auto b = bf.read(path);
        if (!b) throw FormatError(std::string("not in bigfile: ") + path);
        return std::string(b->begin(), b->end());
    };
    const auto names = formats::parseObjectList(text("\\tr8\\pc-w\\objectlist.txt"));

    // Every unit: its cinematic table (0x4A4D10 Cinematic_CreateUnitStream) and the cinematic_object intros that name a stream
    // (cinematic member, script type 3521) -> the stream set and its triggers.
    std::map<std::string, std::vector<formats::Intro>> intros;
    std::map<std::string, std::vector<std::string>> listed, triggers;
    const std::string ul = text("\\tr8\\pc-w\\unitlist.txt");
    for (size_t pos = ul.find('\n') + 1; pos && pos < ul.size();) {
        const size_t nl = std::min(ul.find('\n', pos), ul.size());
        std::string u = ul.substr(pos, nl - pos);
        pos = nl + 1;
        while (!u.empty() && (u.back() == '\r' || u.back() == ' ')) u.pop_back();
        if (u.empty()) continue;
        u = lowercase(u.substr(u.rfind('\\') + 1));
        auto bytes = bf.read("pc-w\\" + u + ".drm");
        if (!bytes) continue;
        const auto drm = cdc::parseDrm(std::move(*bytes));
        for (const auto& c : unitCinematics(drm)) listed[c].push_back(u);
        auto& in = intros[u] = formats::parseUnit(drm).intros;
        for (const auto& i : in)
            if (i.scriptId)
                if (auto c = introCinematic(drm, i.scriptId); !c.empty()) triggers[c].push_back(u + ":" + std::to_string(i.uniqueId));
    }

    std::vector<std::string> warnings;
    const auto laraSkeletons = anim::decodeSkeletons(cdc::parseDrm(*bf.read("pc-w\\lara.drm")), warnings);
    const size_t laraBones = laraSkeletons.empty() ? 0 : laraSkeletons[0].bones.size();

    Inventory inventoryTables;
    inventoryTables.streams = "stream\tunit\tunit_id\ttriggered_by\tlisted_in\tframes\tseconds\taudio_seconds\taudio_languages\tchannels\tmarkers\t"
                  "instances\tcameras\tcuts\tlights\tevents\tvars\tsubtitles\tsubtitle_languages\tdof\tend_placement\tcategory\n";
    inventoryTables.actors = "stream\tindex\tintro\tobject\tobject_drm\tmodel_ours\tbones_stream\tbones_model\tfix_non_identity\tlights\t"
                 "light_bones\tvars\tend_position\tend_rotation\tend_unit\n";
    for (const auto& [stream, units] : listed) {
        const std::string path = "pc-w\\cinstream\\" + stream + ".mul";
        const auto mul = bf.read(path);
        if (!mul) throw FormatError("not in bigfile: " + path);
        const auto c = demux(*mul);
        const auto sum = scan(c);
        const auto& h = sum.header;
        const std::string unit = lowercase(h.unitName);
        ++inventoryTables.streamCount, inventoryTables.subtitles += sum.subtitles.size(), inventoryTables.triggered += triggers.contains(stream);

        // Active camera per frame (flags c+10 bit 2, else camera 0): cut frames after frame 0 (bit 0), depth of field anywhere (bit 6).
        int cutFrames = 0;
        bool anyDepthOfField = false;
        Decoder dec(c, h);
        while (dec.next()) {
            const auto values = dec.values();
            const auto cameraFlags = [&](uint32_t cam) { return int(std::lround(values[cam + 10])); };
            uint32_t activeCamera = h.cameras.empty() ? 0 : h.cameras[0];
            for (const uint32_t cam : h.cameras) {
                anyDepthOfField |= (cameraFlags(cam) & 0x40) != 0;
                if (cameraFlags(cam) & 4) { activeCamera = cam; break; }
            }
            if (!h.cameras.empty() && dec.frame() > 0 && (cameraFlags(activeCamera) & 1)) ++cutFrames;
        }

        size_t lights = 0, vars = 0, ends = 0;
        std::set<std::string> objects;
        for (size_t instanceIndex = 0; instanceIndex < h.instances.size(); ++instanceIndex) {
            const auto& in = h.instances[instanceIndex];
            lights += in.lights.size(), vars += in.vars, ends += in.endPos.has_value();
            const size_t nonIdentityFixes = size_t(std::ranges::count_if(in.boneFix, [](const glm::mat4& m) { return !isIdentityRotationScale(m); }));
            ++inventoryTables.instances, inventoryTables.fixInstances += nonIdentityFixes > 0, inventoryTables.lights += in.lights.size();
            std::string object, drm, model, modelBones = "-";
            if (in.intro == -1) {
                ++inventoryTables.players;
                object = "(player)", drm = "pc-w\\lara.drm", model = "player model (the unit's outfit or the EXTRAS costume)";
                modelBones = std::to_string(laraBones);
            } else {
                const auto& ui = intros[unit];
                const auto i = std::ranges::find_if(ui, [&](const auto& x) { return x.uniqueId == in.intro; });
                const auto n = i == ui.end() ? names.end() : names.find(i->objectId);
                if (n == names.end()) {
                    object = i == ui.end() ? "(intro not in unit)" : "(object " + std::to_string(i->objectId) + " not in objectlist)";
                    drm = model = "-";
                } else {
                    object = n->second, drm = "pc-w\\" + n->second + ".drm";
                    objects.insert(n->second);
                    const auto m = actorModel(bf, n->second, in);
                    model = m.what, modelBones = m.bones;
                }
            }
            std::vector<std::string> lightBones;
            for (const auto& l : in.lights) lightBones.push_back(std::to_string(l.bone));
            appendFormatted(inventoryTables.actors, "%s\t%zu\t%d\t%s\t%s\t%s\t%u\t%s\t%zu/%zu\t%zu\t%s\t%u\t", stream.c_str(), instanceIndex, in.intro, object.c_str(), drm.c_str(),
                model.c_str(), in.bones, modelBones.c_str(), nonIdentityFixes, in.boneFix.size(), in.lights.size(), joinOrNone(lightBones, ",", "-").c_str(), in.vars);
            if (in.endPos)
                appendFormatted(inventoryTables.actors, "%.1f %.1f %.1f\t%.4f %.4f %.4f\t%u\n", in.endPos->x, in.endPos->y, in.endPos->z, in.endRot->x, in.endRot->y,
                    in.endRot->z, in.endUnit);
            else
                inventoryTables.actors += "-\t-\t-\n";
        }

        // Monitors among the actors, from their type-18 intro data (0x6D1AC0 MonitorDrawable_CreateFromIntroData; CINEMATICS.md "Mirrors and monitors"):
        // camera mode shows a unit camera record on the actor's screen, mirror mode reflects the scene in the rig's plane onto the surface instance.
        std::string category = "engine-rendered stream";
        for (const auto& in : h.instances) {
            const auto& ui = intros[unit];
            const auto i = std::ranges::find_if(ui, [&](const auto& x) { return x.uniqueId == in.intro; });
            if (i == ui.end() || !i->monitor) continue;
            const auto& m = *i->monitor;
            const auto object = [&](int32_t intro) {
                const auto x = std::ranges::find_if(ui, [&](const auto& y) { return y.uniqueId == intro; });
                const auto n = x == ui.end() ? names.end() : names.find(x->objectId);
                return std::to_string(intro) + (n == names.end() ? "" : " " + n->second);
            };
            if (m.mirrorMode)
                category += "; mirror (rig " + object(m.mirrorRigIntro) + ", surface " + object(m.mirrorSurfaceIntro) + ")";
            else
                category += "; video screen (camera monitor " + object(in.intro) + ", camera record " + std::to_string(m.cameraRecord) + ")";
        }
        std::set<int> subLangs;
        for (const auto& s : sum.subtitles) subLangs.insert(s.language);
        const uint32_t rate = readU32(*mul, 0), samples = readU32(*mul, 8); // MultiplexStream header (AUDIO.md §4.1), English record
        appendFormatted(inventoryTables.streams, "%s\t%s\t%u\t%s\t%s\t%d\t%.2f\t%.2f\t%s\t%u\t%zu\t%zu\t%zu\t%d\t%zu\t%zu\t%zu\t%zu\t%zu\t%s\t%s\t%s\n", stream.c_str(),
            unit.c_str(), h.unitId, joinOrNone(triggers[stream], ",", "none").c_str(), joinOrNone(units, ",", "none").c_str(), sum.frames,
            sum.frames / kFps, rate ? double(samples) / rate : 0.0, languages(archives, path).c_str(), h.channels, h.markers.size(),
            h.instances.size(), h.cameras.size(), cutFrames, lights, h.events.size(), vars, sum.subtitles.size(), subLangs.size(), anyDepthOfField ? "yes" : "no",
            ends == h.instances.size() ? "yes" : ends ? "partial" : "no", category.c_str());
    }

    // Full-screen movies: tru.exe 0x4A12B0 MOVIE_Play / 0x4A0C70 MOVIE_Open (the only Bink caller; VIDEO.md §2). Who plays them: ou-game app/game/main.cpp
    // and GAMEPLAY.md "EXTRAS" (previously -> prevontr, teaser -> intro, credits -> credits).
    static constexpr std::pair<const char*, const char*> kMovies[] = {
        {"credits", "endgame script movie (unlockablemovie 3) after 342_hel_endgame; EXTRAS credits"},
        {"explode", "New Game (0x5DB110 Frontend_PlayNewGameMovie), before 001_pro_corridor"},
        {"intro", "EXTRAS teaser; ou-game --intro"},
        {"medsea_loop", "main menu background loop (0x5DAE20 MAIN_FrontEnd)"},
        {"prevontr", "EXTRAS previously"},
    };
    for (const auto& [name, by] : kMovies) {
        const auto b = readBink(gameDir / "Movies" / (std::string(name) + ".bik"));
        if (!b) continue;
        ++inventoryTables.movieCount;
        const double fps = b->fpsDen ? double(b->fpsNum) / b->fpsDen : 0;
        appendFormatted(inventoryTables.streams, "Movies\\%s.bik\t-\t-\t%s\t-\t%u\t%.2f\t-\t%u track(s)\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\tpre-rendered video (Bink, %ux%u, %.3f fps)\n",
            name, by, b->frames, fps > 0 ? b->frames / fps : 0.0, b->tracks, b->width, b->height, fps);
    }
    return inventoryTables;
}

} // namespace ou::cine
