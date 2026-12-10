// ou-game cutscene playback. Docs: docs/formats/CINEMATICS.md "Playback in ou-game".
#include "app/game/Cinematic.hpp"
#include "app/game/CineInspect.hpp"
#include "app/game/Sound.hpp"

#include <array>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <map>
#include <climits>
#include <set>
#include <optional>
#include <stdexcept>

#include <SDL3/SDL.h>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "anim/Anim.hpp"
#include "audio/Audio.hpp"
#include "cine/Cine.hpp"
#include "cine/Dump.hpp"
#include "cine/ScreenVideo.hpp"
#include "formats/Formats.hpp"
#include "fx/Fx.hpp"
#include "locale/Locale.hpp"
#include "render/RenderCommon.hpp"
#include "ui/Art.hpp"
#include "ui/Ui.hpp"

namespace ou::app {

namespace {

std::string lower(std::string s) {
    for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// The cutscene's prompt strip (CINEMATICS.md "Skipping"; Wine captures s1-skip / s1-esc): a dark band low on the screen. Skip prompt: "<jump> YES" left,
// "SKIP CINEMATIC?" centred, "<drop> NO" right (locals.bin 1284 / 1283 / 1285, their placeholders the bound controls); pause: "<jump> RESUME" (103)
// centred [I: placement from the captures, sizes by eye].
void drawCinePrompt(ui::Canvas& c, const locale::Strings& strings, const ui::PromptNames* prompts, bool paused) {
    constexpr float kScale = 0.5f, kY = 430;
    c.prompts = prompts;
    c.rect(0, c.sy(kY - 4), float(c.width), c.sy(22), ui::kShade);
    const auto centred = [&](int id) {
        const std::string_view s = strings.get(id);
        c.fontText(320 - c.fontWidth(s, kScale) / 2, kY, kScale, s, ui::kWhite);
    };
    if (paused) return centred(103);
    centred(1283);
    c.fontText(20, kY, kScale, strings.get(1284), ui::kWhite);
    const std::string_view no = strings.get(1285);
    c.fontText(620 - c.fontWidth(no, kScale), kY, kScale, no, ui::kWhite);
}

glm::mat4 introWorld(const formats::Intro& in, glm::vec3 offset) {
    float m[16];
    formats::introMatrix(in, m);
    glm::mat4 r = glm::make_mat4(m);
    r[3] += glm::vec4(offset, 0.0f);
    return r;
}

struct Actor {
    const cine::Instance* inst;
    const scene::Skeleton* skeleton = nullptr; // null: one bone, rigid meshes follow bone 0
    int32_t skelIndex = -1;          // into the cinematic scene's skeletons until they stop growing
    std::vector<size_t> meshes;      // into the uploaded scene
    bool rows = false;               // meshes take the bones' skin-palette 4th rows in COLOR0 (Material::skinParams)
    size_t firstLight = 0;           // its lights' slots in the scene's environment lights
    bool fx = false;                 // owns running effects (CineView::fx): its emitters follow bone 0
    glm::vec3 fxHome{0}, fxAt{0};    // where its effects were started (the intro) / are now
    std::string object;              // its objectlist name (empty: the player)
};

// globalaniminfo's cinematic settings (ObjectBase +0xC8 data; tru.exe 0x4533A0 cdc::CinematicHandlerImpl::Init keeps the pointer at handler +0x10C):
// +0x14 lightTemplates the 20 light DTP templates (cine::Light::table), +0x68 dofFilter the filter resource of the DOF cameras (0x4547D0 Cinematic_ApplyDofFilter).
struct CineSettings {
    std::array<std::optional<scene::Light>, 20> lights;
    std::shared_ptr<const fx::FilterResource> dofFilter;
};

CineSettings cineSettings(const cdc::BigfileSet& bf) {
    CineSettings s;
    auto bytes = bf.read("pc-w\\globalaniminfo.drm");
    if (!bytes) return s;
    const auto drm = cdc::parseDrm(std::move(*bytes));
    const auto ob = formats::objectBaseSection(drm);
    if (!ob) return s;
    const auto ptrs = cdc::sectionPointers(drm, *ob);
    const auto p = ptrs.find(0xC8);
    if (p == ptrs.end()) return s;
    const auto& d = drm.sections.at(p->second.section).data;
    auto id = [&](uint32_t o) {
        uint32_t v = 0;
        if (p->second.offset + o + 4 <= d.size()) std::memcpy(&v, d.data() + p->second.offset + o, 4);
        return v == ~0u ? 0u : v;
    };
    for (uint32_t k = 0; k < s.lights.size(); ++k)
        for (uint32_t i = 0; i < drm.sections.size() && id(0x14 + 4 * k); ++i)
            if (drm.sections[i].type == cdc::SectionType::DtpData && drm.sections[i].id == id(0x14 + 4 * k))
                s.lights[k] = formats::lightFromDtp(drm, i);
    if (const uint32_t f = id(0x68)) s.dofFilter = fx::loadFilterResource(drm, f);
    return s;
}

// A light without a template (0x4551B0's defaults): radius 5000, intensity 1, falloff 1 - (d / radius)^2.
scene::Light defaultCineLight() {
    scene::Light l;
    l.radius = 5000;
    l.falloff.resize(256);
    for (int k = 0; k < 256; ++k) l.falloff[size_t(k)] = uint8_t(k < 255 ? std::lround((1.0 - (k / 255.0) * (k / 255.0)) * 255.0) : 0);
    return l;
}

// The scene light of a posed cinematic light: the template's radius, falloff, flicker and shadow flag, the channels'
// type, colour x intensity and cone; off = dark and far away (the slot stays reserved).
void poseLight(scene::Light& l, const cine::LightPose& p) {
    l.type = p.type == 1 ? 1 : 0;
    for (int i = 0; i < 3; ++i) {
        l.position[i] = p.on ? p.matrix[3][i] : 1e9f;
        l.color[i] = p.on ? p.colour[i] * p.intensity : 0.0f;
    }
    const glm::vec3 dir = glm::normalize(glm::vec3(p.matrix[2]));
    for (int i = 0; i < 3; ++i) l.direction[i] = dir[i];
    l.coneInner = p.coneInner, l.coneOuter = p.coneOuter;
    l.mask = p.mask; // reaches the receivers (MeshData::lightMask) it shares a bit with
}

} // namespace

CineResult playCinematic(const std::string& name, const CineView& v) {
    const uint64_t entered = SDL_GetTicksNS();
    const uint64_t prepStart = entered;
    auto mul = v.bigfile.read("pc-w\\cinstream\\" + name + ".mul");
    if (!mul) throw std::runtime_error("pc-w\\cinstream\\" + name + ".mul not in bigfile");
    cine::Player player(cine::demux(*mul));
    const auto& h = player.header();

    // Intros of the loaded units, the cinematic's own unit first (ids are looked up per unit, 0x5B38D0 Unit_LookupIntroId).
    struct UnitIntros { const game::LoadedUnit* unit; std::vector<formats::Intro> intros; };
    std::vector<UnitIntros> units;
    for (const auto& u : v.world.units()) units.push_back({&u, formats::parseUnit(*u.data.drm).intros});
    std::stable_partition(units.begin(), units.end(), [&](const auto& x) { return x.unit->data.name == lower(h.unitName); });
    auto find = [&](int32_t id) -> std::pair<const formats::Intro*, glm::vec3> {
        for (const auto& u : units)
            for (const auto& in : u.intros)
                if (in.uniqueId == id) return {&in, u.unit->offset};
        return {nullptr, glm::vec3(0)};
    };

    // Scene origin from the first area marker present (0x457100 CinematicHandlerImpl::DecodeFrames takes the one in the player's unit).
    const cine::Marker* marker = nullptr;
    glm::mat4 markerIntro(1.0f);
    for (const auto& m : h.markers)
        if (const auto [in, off] = find(m.intro); in) {
            marker = &m, markerIntro = introWorld(*in, off);
            break;
        }
    if (!marker) std::fprintf(stderr, "ou-game: cinematic %s: no area marker loaded (unit %s); origin at 0\n", name.c_str(), h.unitName.c_str());

    // Actors: Lara's meshes of the game scene, other instances from their object DRM (render model 0).
    const auto list = v.bigfile.read("\\tr8\\pc-w\\objectlist.txt");
    const auto objectNames = list ? formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()})
                                  : std::map<uint16_t, std::string>{};
    scene::SceneData sc = v.scene;
    std::set<uint32_t> textureIds, materialIds;
    std::set<uint64_t> shaderIds;
    for (const auto& t : sc.textures) textureIds.insert(t.id);
    for (const auto& m : sc.materials) materialIds.insert(m.id);
    for (const auto& c : sc.shaders) shaderIds.insert(c.hash);
    std::vector<Actor> actors;
    std::set<int32_t> actorIntros;
    for (const auto& inst : h.instances) {
        if (inst.intro == -1) {
            actors.push_back({.inst = &inst, .skeleton = &v.world.anims().skeleton, .meshes = v.laraMeshes});
            continue;
        }
        const auto [in, off] = find(inst.intro);
        if (!in) {
            std::fprintf(stderr, "ou-game: cinematic %s: intro %d not loaded\n", name.c_str(), inst.intro);
            continue;
        }
        actorIntros.insert(inst.intro);
        const auto obj = objectNames.find(in->objectId);
        if (obj == objectNames.end()) {
            std::fprintf(stderr, "ou-game: cinematic %s: intro %d: object %u not in objectlist\n", name.c_str(), inst.intro, in->objectId);
            continue;
        }
        scene::SceneData s;
        try {
            s = cine::actorScene(v.bigfile, obj->second, inst.bones);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "ou-game: cinematic %s: %s: %s\n", name.c_str(), obj->second.c_str(), e.what());
            continue;
        }
        // Light rigs (co_light_rig*) have no geometry but bones for their lights; effect proxies (co_fx_*) draw nothing
        // but carry their effects.
        const bool fx = v.fx && v.fx->hasOwner(inst.intro);
        if (s.meshes.empty() && (s.skeletons.empty() || (inst.lights.empty() && !fx))) {
            std::fprintf(stderr, "ou-game: cinematic %s: intro %d (%s) has no model\n", name.c_str(), inst.intro, obj->second.c_str());
            continue;
        }
        Actor a{&inst};
        a.object = obj->second;
        if (fx) a.fxHome = a.fxAt = glm::vec3(introWorld(*in, off)[3]), a.fx = true;
        const size_t skelBase = sc.skeletons.size();
        sc.skeletons.insert(sc.skeletons.end(), s.skeletons.begin(), s.skeletons.end());
        if (s.meshes.empty()) a.skelIndex = int32_t(skelBase);
        for (auto& m : s.meshes) {
            if (m.skeleton >= 0) m.skeleton += int32_t(skelBase), a.skelIndex = m.skeleton;
            a.meshes.push_back(sc.meshes.size());
            sc.meshes.push_back(std::move(m));
        }
        for (auto& t : s.textures)
            if (textureIds.insert(t.id).second) sc.textures.push_back(std::move(t));
        for (auto& m : s.materials) // original shaders (docs/formats/SHADERS.md)
            if (materialIds.insert(m.id).second) sc.materials.push_back(std::move(m));
        for (auto& c : s.shaders)
            if (shaderIds.insert(c.hash).second) sc.shaders.push_back(std::move(c));
        actors.push_back(std::move(a));
    }
    // Pointers into sc.skeletons only now that it no longer grows.
    std::set<uint32_t> rowMaterials;
    for (const auto& m : sc.materials)
        if (m.skinParams) rowMaterials.insert(m.id);
    for (auto& a : actors) {
        if (a.skelIndex >= 0) a.skeleton = &sc.skeletons[size_t(a.skelIndex)];
        for (const size_t i : a.meshes)
            for (const auto& sm : sc.meshes[i].submeshes) a.rows |= a.inst->intro == -1 || rowMaterials.contains(sm.materialId);
        // Instance channel 2 -> render component +0x20 lightReceiverMask: the receiver mask the rig lights test (16 for most actors) [I].
        for (const size_t i : a.meshes) sc.meshes[i].lightMask = uint32_t(std::lround(player.raw(a.inst->channel + 2)));
    }

    // Lights (0x454BD0 CinematicHandlerImpl::PoseInstance): one environment slot each, first in the list (OriginalShading takes the first lights that
    // reach an object), template from globalaniminfo, posed per frame through FrameOptions::dynamicLights.
    const CineSettings settings = cineSettings(v.bigfile);
    std::vector<scene::Light> lights;
    for (auto& a : actors) {
        a.firstLight = lights.size();
        for (const auto& l : a.inst->lights) {
            auto& s = lights.emplace_back(l.table < settings.lights.size() && settings.lights[l.table] ? *settings.lights[l.table] : defaultCineLight());
            s.position[0] = s.position[1] = s.position[2] = 1e9f, s.color[0] = s.color[1] = s.color[2] = 0;
        }
    }
    if (sc.environment.valid) sc.environment.lights.insert(sc.environment.lights.begin(), lights.begin(), lights.end());
    else lights.clear();

    // Lara's hair (render-model cloth chains) simulated on the stream's pose, as in play (World::updatePose).
    anim::HairSim hair;
    if (!v.world.anims().hair.particles.empty()) hair = anim::HairSim(v.world.anims().hair, v.world.anims().skeleton, game::laraHair());

    // Video screens (cine/ScreenVideo.hpp): the screen object's class-1 instance texture slot gets its own small texture, refilled with the call
    // picture rendered from the partner actors; their meshes' textures are decoded once for the rasteriser.
    constexpr uint32_t kVideoTexture = 0xFFFF0001; // above every cdc texture id
    std::set<std::string_view> videoPartners;
    bool videoScreen = false;
    for (const auto& a : actors) {
        const auto src = cine::videoSources(a.object);
        if (src.empty()) continue;
        std::set<uint32_t> screenMaterials;
        for (const auto& m : sc.materials)
            for (const auto& sp : m.samplers)
                if (sp.source == 2 && sp.cls == 1) screenMaterials.insert(m.id);
        for (const size_t i : a.meshes)
            for (auto& sm : sc.meshes[i].submeshes)
                if (screenMaterials.contains(sm.materialId)) sm.instanceTextures[0] = kVideoTexture, videoScreen = true;
        videoPartners.insert(src.begin(), src.end());
    }
    std::map<uint32_t, cine::SoftView::Texture> videoTextures;
    if (videoScreen) {
        scene::TextureData t;
        t.id = kVideoTexture, t.format = scene::PixelFormat::RGBA8, t.origin = "cinematic video screen";
        t.mips.push_back({uint32_t(cine::kVideoWidth), uint32_t(cine::kVideoHeight), std::vector<uint8_t>(size_t(cine::kVideoWidth) * cine::kVideoHeight * 4)});
        for (size_t i = 0; i < t.mips[0].data.size(); i += 4) std::memcpy(&t.mips[0].data[i], &cine::kVideoBackdrop, 4);
        sc.textures.push_back(std::move(t));
        std::map<uint32_t, const scene::TextureData*> byId;
        for (const auto& t : sc.textures) byId.emplace(t.id, &t);
        for (const auto& a : actors)
            if (videoPartners.contains(a.object))
                for (const size_t i : a.meshes)
                    for (const auto& sm : sc.meshes[i].submeshes) {
                        const auto td = byId.find(sm.textureId);
                        if (td == byId.end() || videoTextures.contains(sm.textureId)) continue;
                        size_t level = 0; // the first mip no wider than 256: the picture is small, the smaller mip is smoother
                        while (level + 1 < td->second->mips.size() && td->second->mips[level].width > 256) ++level;
                        const auto& mip = td->second->mips[level];
                        videoTextures[sm.textureId] = {int(mip.width), int(mip.height), formats::toRgba8(td->second->format, mip.width, mip.height, mip.data)};
                    }
    }
    for (auto& w : v.renderer.upload(sc)) std::fprintf(stderr, "ou-game: cinematic upload: %s\n", w.c_str());
    std::vector<scene::Vertex> scratch;
    auto collapse = [&](size_t i) {
        scratch = sc.meshes[i].vertices;
        if (scratch.empty()) return;
        for (auto& vx : scratch) std::copy_n(scratch[0].position, 3, vx.position);
        v.renderer.updateVertices(i, scratch);
    };
    for (const size_t i : v.hide) collapse(i);
    // Terrain a `terraingroup` SetEnabled(false) switched off (the cinematic_object's event 0): l3_main_bedroom's rubble pile is not there yet.
    // Drawn again when an event switches the group back on (syncTerrain).
    std::set<size_t> hiddenTerrain;
    auto syncTerrain = [&] {
        for (size_t k = 0; k < v.world.units().size() && k < v.unitMeshes.size(); ++k)
            for (size_t i = v.unitMeshes[k].first; i < size_t(v.unitMeshes[k].first) + v.unitMeshes[k].second && i < sc.meshes.size(); ++i) {
                const auto id = scene::terrainSection(sc.meshes[i]);
                if (!id) continue;
                const bool drawn = v.world.terrainDrawn(v.world.units()[k], id);
                if (!drawn && hiddenTerrain.insert(i).second) collapse(i);
                else if (drawn && hiddenTerrain.erase(i)) v.renderer.updateVertices(i, sc.meshes[i].vertices);
            }
    };
    syncTerrain();
    // The actors' static copies in the level scene, and the objects a script hid before the stream (the cinematic_object's start handler hides
    // l1_seatop's ms_uo_yacht 998, whose place the cutscene's co_yacht takes): the scene was uploaded before that tick's hide.
    for (size_t i = 0; i < v.scene.meshes.size(); ++i)
        if (const auto at = sc.meshes[i].origin.rfind(" @intro "); at != std::string::npos) {
            const int32_t uid = std::atoi(sc.meshes[i].origin.c_str() + at + 8);
            if (const auto* o = v.world.script().find(uid); actorIntros.contains(uid) || (o && o->hidden)) collapse(i);
        }

    // Audio: the .mul's own sound track (voice, music, effects), started with frame 0; its playback position is the
    // frame clock (cine::Clock), as the exe drives the frame position from the stream's playback clock.
    // The track starts after the first frame is drawn: that frame compiles pipelines / uploads textures (100-400 ms), which would
    // otherwise run the clock ahead and skip the opening 10 frames.
    audio::VoiceId voice = 0;
    std::shared_ptr<const audio::Pcm> track;
    if (v.mixer) {
        try {
            // The game's music and sounds play on under it: the cinematic object's script ducks their categories (soundgroup fades, 0x587770;
            // CINEMATICS.md "Transitions"), the track itself plays in the movie category, which no cutscene fades.
            track = std::make_shared<const audio::Pcm>(audio::decodeMul(*mul).pcm);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "ou-game: cinematic %s audio: %s\n", name.c_str(), e.what());
        }
    }
    std::fprintf(stderr, "ou-game: cinematic %s (unit %s): %zu actors, %zu cameras, %u channels, ready after %.0f ms\n", name.c_str(), h.unitName.c_str(),
                 actors.size(), h.cameras.size(), h.channels, double(SDL_GetTicksNS() - prepStart) * 1e-6);

    CineResult r;
    locale::SubtitleTicker ticker;
    cine::Clock clock;
    double t = 0, hairTime = 0, fxTime = 0;
    bool hairFresh = true;
    glm::vec3 laraRoot(0);
    uint64_t last = SDL_GetTicksNS();
    std::vector<std::string> overlay;
    std::vector<scene::Light> posedLights = lights;
    render::ScreenFilter filter;
    const int totalFrames = v.shots > 0 ? cine::scan(cine::demux(*mul)).frames : 0;
    int shot = 0;
    int lastVideoFrame = -1;
    cine::SoftView videoView(cine::kVideoWidth, cine::kVideoHeight);
    // The call picture from the partners' posed vertices. The camera is fixed for the whole stream: it looks at the middle of the box their bones sweep
    // (sampled every 10 frames), from the +y side they face, far enough to hold it [I: the original's camera is not in the data].
    std::optional<glm::mat4> videoViewProj;
    if (videoScreen) {
        cine::Player sweep(cine::demux(*mul));
        std::vector<glm::vec3> points; // every bone but the roots (a root can sit anywhere: Zip's at the origin, Alister's 5900 units off)
        for (double f = 0; sweep.seek(f); f += 10) {
            if (marker) sweep.origin = sweep.originFromMarker(*marker, markerIntro);
            for (const auto& a : actors)
                if (videoPartners.contains(a.object) && a.skeleton) {
                    const auto bones = sweep.bones(*a.inst, *a.skeleton);
                    for (size_t k = 1; k < bones.size(); ++k) points.emplace_back(bones[k][3]);
                }
        }
        if (!points.empty()) { // the 4th..96th percentile per axis: a stray bone must not shrink the picture
            glm::vec3 lo, hi;
            for (int axis = 0; axis < 3; ++axis) {
                std::vector<float> c;
                for (const auto& p : points) c.push_back(p[axis]);
                std::sort(c.begin(), c.end());
                lo[axis] = c[c.size() / 25], hi[axis] = c[c.size() - 1 - c.size() / 25];
            }
            videoViewProj = cine::videoViewProj(lo, hi);
        }
    }
    auto renderVideo = [&](const std::vector<std::pair<size_t, std::vector<scene::Vertex>>>& draws) {
        if (draws.empty() || !videoViewProj) return;
        videoView.clear(cine::kVideoBackdrop);
        for (const auto& [mesh, verts] : draws) {
            const auto& m = sc.meshes[mesh];
            for (const auto& sm : m.submeshes) {
                if (sm.blend == scene::Blend::Additive || sm.indexCount == 0) continue;
                const auto tex = videoTextures.find(sm.textureId);
                videoView.draw(*videoViewProj, glm::normalize(glm::vec3(0.3f, 1.0f, 0.4f)),
                               {verts, std::span<const uint32_t>(m.indices).subspan(sm.firstIndex, sm.indexCount),
                                tex != videoTextures.end() ? &tex->second : nullptr, sm.alphaRef, sm.doubleSided});
            }
        }
        v.renderer.updateTexture(kVideoTexture, cine::kVideoWidth, cine::kVideoHeight, videoView.pixels());
    };
    // OU_CINE_PERF=file: per-frame phase times (ms) for measuring stutter.
    FILE* perf = std::getenv("OU_CINE_PERF") ? std::fopen(std::getenv("OU_CINE_PERF"), "w") : nullptr;
    const uint64_t perfStart = SDL_GetTicksNS();
    uint64_t pm = perfStart;
    double pt[8] = {};
    auto lap = [&](int k) { const uint64_t n = SDL_GetTicksNS(); pt[k] = double(n - pm) * 1e-6, pm = n; };
    if (perf) std::fprintf(stderr, "ou-game: cinematic setup %.1f ms (stream, actor scenes, upload)\n", double(perfStart - entered) * 1e-6);
    if (perf) std::fprintf(perf, "frame wall_ms events clock bones skin draw present step t cineframe audio\n");
    // Stream events the retail .mul does not carry (its header lists none; 0x457556 is the only caller of StreamTracker_SendEvent) but the scripts wait
    // for [U: the sender]. 001_pro_corridor: event 8 of its cinematic_object (script 12097 vt 45) switches the rubble pile's terrain group on; tru.exe
    // under Wine handles it at stream frame 85 [O: CineLoop22 breakpoint on the event handler, natural playback], inside the explosion shot (frames
    // 70-116) whose camera faces away from the stairs; the pile is up in the shot after.
    struct StreamEvent { const char* stream; int frame; uint32_t id; };
    static constexpr StreamEvent kStreamEvents[] = {{"001_pro_corridor", 85, 8}};
    std::vector<StreamEvent> pendingEvents;
    for (const auto& se : kStreamEvents)
        if (name == se.stream) pendingEvents.push_back(se);
    std::vector<uint32_t> sentEventIds; // this frame's, for the frame dump
    auto sendEvents = [&](int upToFrame) {
        for (; !pendingEvents.empty() && pendingEvents.front().frame <= upToFrame; pendingEvents.erase(pendingEvents.begin())) {
            sentEventIds.push_back(pendingEvents.front().id);
            if (v.streamEvent) v.streamEvent(pendingEvents.front().id);
            syncTerrain();
        }
    };
    // Inspection (F9, --cine-inspect; app/game/CineInspect.hpp): panel, debug lines, hold / step / seek / restart. Off: nothing changes.
    std::vector<InspectActor> inspectActors;
    for (const auto& a : actors) inspectActors.push_back({a.inst, a.skeleton, a.object, a.meshes.size(), a.firstLight});
    CineInspect inspect(name, *mul, std::move(inspectActors), [&](cine::Player& p) { if (marker) p.origin = p.originFromMarker(*marker, markerIntro); },
                        v.language, v.inspect, v.inspectAt);
    std::vector<render::DebugLine> inspectLines;
    // Frame dump (--cine-dump FILE.json; cine/Dump.hpp): one record per stream frame, written when the stream ends.
    std::optional<cine::FrameDump> frameDump;
    std::vector<cine::DumpActor> dumpActors;
    if (!v.dumpPath.empty()) {
        frameDump.emplace(name, v.language);
        for (const auto& a : actors)
            dumpActors.push_back({a.inst, a.object,
                                  a.skeleton && a.skeleton->renderModelId ? std::optional<uint32_t>(a.skeleton->renderModelId) : std::nullopt});
    }
    // Pause (Esc / pad Start; tru.exe game mode 6 via the pause menu's strip, CINEMATICS.md "Skipping"): the stream, its sound track and the world hold, the
    // strip "<jump> RESUME" (locals.bin 103) shows; only jump resumes. The track then plays on from the stream time (voiceStart).
    bool paused = false;
    double voiceStart = 0;
    double worldTime = 0; // stream seconds not yet ticked into the world (tickWorld)
    // OU_CINE_SKIP_AT=FRAME (captures): at that stream frame Crouch/Roll, 15 frames (0.5 s) later Jump, through the keys' skip input.
    const int skipAt = std::getenv("OU_CINE_SKIP_AT") ? std::atoi(std::getenv("OU_CINE_SKIP_AT")) : -1;
    int scriptedSkip = 0;
    const auto bound = [&](game::Controls::Action a, const SDL_Event& e) {
        if (e.type == SDL_EVENT_KEY_DOWN && e.key.repeat) return false;
        const auto ref = platform::pressedBy(e);
        return ref && v.controls->bound(a, *ref);
    };
    for (bool running = true; running;) {
        pm = SDL_GetTicksNS();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (inspect.handleEvent(e)) continue;
            if (e.type == SDL_EVENT_QUIT) r.quit = true, running = false;
            else if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) v.renderer.resize({e.window.data1, e.window.data2});
            else if (!v.controls) continue;
            else if (paused) {
                if (bound(game::Controls::Jump, e)) { // resume
                    paused = false, last = SDL_GetTicksNS();
                    if (v.mixer) v.mixer->setWorldPaused(false);
                    if (track && t < double(track->frames()) / track->sampleRate) {
                        auto rest = std::make_shared<audio::Pcm>();
                        rest->sampleRate = track->sampleRate, rest->channels = track->channels;
                        rest->volLeft = track->volLeft, rest->volRight = track->volRight;
                        rest->samples.assign(track->samples.begin() + ptrdiff_t(size_t(t * track->sampleRate) * track->channels), track->samples.end());
                        voice = v.mixer->playVoice(std::move(rest)), voiceStart = t;
                    }
                }
            } else if (bound(game::Controls::Pause, e) && !v.world.cinematicSkipPromptShown()) { // 0x5D4780 PauseMenu_Open: not over the prompt
                paused = true;
                if (v.mixer) v.mixer->setWorldPaused(true);
                if (voice) v.mixer->stop(voice, 0.05f), voice = 0;
            } else if (v.skipInput && bound(game::Controls::Drop, e)) v.skipInput(game::World::CinematicSkipInput::PromptToggle);
            else if (v.skipInput && bound(game::Controls::Jump, e)) v.skipInput(game::World::CinematicSkipInput::Confirm);
        }
        if (v.skipInput && skipAt >= 0 && scriptedSkip < 2 && player.frame() >= skipAt + 15 * scriptedSkip) { // OU_CINE_SKIP_AT
            using In = game::World::CinematicSkipInput;
            v.skipInput(scriptedSkip ? In::Confirm : In::PromptToggle);
            std::fprintf(stderr, "ou-game: cinematic %s: scripted %s at frame %d: prompt %s, skip %s\n", name.c_str(), scriptedSkip ? "Jump" : "Crouch/Roll",
                         player.frame(), v.world.cinematicSkipPromptShown() ? "shown" : "hidden", v.world.cinematicSkipRequested() ? "confirmed" : "no");
            ++scriptedSkip;
        }
        if (v.world.cinematicSkipRequested()) r.skipped = true, running = false; // the script blacked the screen; the end runs as a natural one's
        if (!running) break;
        lap(0);
        const uint64_t now = SDL_GetTicksNS();
        const double dt = r.frames == 0 || paused ? 0.0 : v.renderHz > 0 ? 1.0 / v.renderHz : double(now - last) * 1e-9;
        last = now;
        // Fixed frame time (replays, screenshots) stays deterministic; else the sound track's position leads.
        const auto heard = voice && v.renderHz <= 0 ? v.mixer->position(voice) : std::nullopt;
        double step = clock.update(dt, heard ? std::optional<double>(*heard + voiceStart) : std::nullopt) - t;
        t = clock.seconds();
        if (const auto inspectTiming = inspect.streamTimeOverride(player, dt)) { // held / stepped / sought (silent, the inspector's time) or restarted
            if (voice) v.mixer->stop(voice, 0.1f), voice = 0;
            if (inspectTiming->restart) clock = {}, ticker = {}, hairFresh = true; // the track plays again after this frame
            t = inspectTiming->seconds, step = inspectTiming->step;
        }
        const bool more = player.seek(t * cine::kFps);
        sendEvents(player.frame());
        if (v.tickWorld && step > 0) // the game loop under the stream: a 60 Hz world tick per 1/60 s of stream time
            for (worldTime += step; worldTime >= 1.0 / 60.0; worldTime -= 1.0 / 60.0) v.tickWorld();
        if (marker) player.origin = player.originFromMarker(*marker, markerIntro);
        ticker.advance(step * cine::kFps);
        for (const auto& s : player.newSubtitles())
            if (s.language == v.language)
                for (const auto& line : locale::cineSubtitleLines(s.text)) ticker.push(line);

        lap(1);
        double skinMs = 0;
        const bool videoDue = videoScreen && cine::videoFrameAt(player.frame()) != lastVideoFrame;
        std::vector<std::pair<size_t, std::vector<scene::Vertex>>> videoDraws; // posed meshes of the call partners
        for (auto& a : actors) {
            const scene::Skeleton one{{scene::Bone{}}, 0, {}};
            auto bones = player.bones(*a.inst, a.skeleton ? *a.skeleton : one);
            if (a.inst->intro == -1 && !hair.empty()) { // world-space bones: the hair's model frame is the world
                const glm::vec3 root(bones[0][3]);
                // [I] reset when she jumps between shots (the exe resets at frame 1 and at record +0x3C's frame)
                if (hairFresh || glm::distance(root, laraRoot) > 200.0f) hair.reset(bones, glm::mat4(1.0f)), hairTime = 0;
                for (hairTime += step; hairTime >= 1.0 / 60; hairTime -= 1.0 / 60) hair.step(bones, glm::mat4(1.0f), 1.0f / 60);
                hair.apply(bones, glm::mat4(1.0f));
                hairFresh = false, laraRoot = root;
            }
            if (!lights.empty() && !a.inst->lights.empty()) {
                const auto lp = player.lights(*a.inst, bones);
                for (size_t k = 0; k < lp.size(); ++k) poseLight(posedLights[a.firstLight + k], lp[k]);
            }
            if (a.fx) { // its emitters (started at the intro) ride on bone 0; ribbons / bolts on its segments
                const glm::vec3 at(bones[0][3]);
                v.fx->moveOwner(a.inst->intro, at - a.fxAt), a.fxAt = at;
                v.fx->track(a.inst->intro, glm::mat4(1.0f), bones);
            }
            const auto palette = a.skeleton ? anim::skinPalette(*a.skeleton, bones) : std::vector<glm::mat4>{};
            const auto rows = a.rows ? player.boneRows(*a.inst) : std::vector<glm::vec4>{};
            for (const size_t i : a.meshes) {
                const auto& m = sc.meshes[i];
                if (a.skeleton && !m.skin.empty()) anim::skinVertices(m, palette, scratch);
                else anim::skinVertices(m, {}, scratch, bones[0]); // rigid: model space = bone 0
                // COLOR0 = the weighted 4th palette rows the skinned VS blends (bones the stream lacks: 0, 0x5B60F0 ModelInstance_SetBoneParamRows
                // after a memset), each component a byte of the sum (weights sum to 255), as LaraMeshes::pose.
                for (size_t vx = 0; vx < m.skin.size() && vx < scratch.size() && !rows.empty(); ++vx) {
                    glm::vec4 s(0);
                    for (int j = 0; j < 4; ++j)
                        if (m.skin[vx].bone[j] < rows.size()) s += float(m.skin[vx].weight[j]) * rows[m.skin[vx].bone[j]];
                    uint32_t c = 0;
                    for (int j = 0; j < 4; ++j) c |= uint32_t(std::clamp(std::lround(s[j]), 0L, 255L)) << (8 * j);
                    scratch[vx].color0 = c;
                }
                const uint64_t u0 = SDL_GetTicksNS();
                v.renderer.updateVertices(i, scratch);
                skinMs += double(SDL_GetTicksNS() - u0) * 1e-6;
                if (videoDue && videoPartners.contains(a.object)) videoDraws.emplace_back(i, scratch);
            }
        }
        if (videoDue) {
            lastVideoFrame = cine::videoFrameAt(player.frame());
            renderVideo(videoDraws);
        }
        lap(2);
        pt[3] = skinMs;

        int w = 0, hgt = 0;
        SDL_GetWindowSizeInPixels(v.window, &w, &hgt);
        const auto pose = player.camera();
        if (frameDump) frameDump->record(player, dumpActors, hgt > 0 ? float(w) / float(hgt) : 1.0f, sentEventIds);
        sentEventIds.clear();
        render::Camera cam;
        cam.position = pose.position;
        cam.lookAt(pose.position + pose.forward);
        cam.up = pose.up;
        cam.verticalFovDeg = glm::degrees(pose.verticalFov(hgt > 0 ? float(w) / float(hgt) : 1.0f));
        cam.nearZ = 2.0f;
        cam.farZ = v.farZ;
        if (v.mixer) v.mixer->setListener({pose.position, pose.forward, pose.up});
        if (v.fx)
            for (fxTime += step; fxTime >= 1.0 / 60; fxTime -= 1.0 / 60) v.fx->tick(pose.position);
        // Depth of field (camera flag bit 6, 0x4547D0 Cinematic_ApplyDofFilter): globalaniminfo's filter with the camera's depthOfField. That
        // filter has its ColorDOF block off (+0x130E colorDofEnabled 0), so the original draws nothing; Enhanced turns it on (without
        // its scene matrix) to show the cameras' focus.
        render::ScreenFilter* screenFilter = nullptr;
        if (v.depthOfField && pose.dof && settings.dofFilter) {
            fx::FilterResource res = *settings.dofFilter;
            const auto d = cine::depthOfField(pose.focus, pose.fStop, pose.focalLength);
            res.blur = d.blur, res.dofNear = d.near, res.dofFar = d.far, res.dofCurve = d.curve;
            res.colorDof = true, res.matrix1 = false;
            const std::pair<const fx::FilterResource*, float> one{&res, 1.0f};
            fx::System().screenFilter(pose.position, pose.position, filter, nullptr, {}, std::span(&one, 1));
            if (filter.active()) screenFilter = &filter;
        }

        ui::Canvas canvas(w, hgt, v.art);
        drawSubtitles(canvas, ticker);
        if (v.art && v.strings && (paused || v.world.cinematicSkipPromptShown())) drawCinePrompt(canvas, *v.strings, v.prompts, paused);
        overlay.clear();
        if (v.overlay) {
            char buf[160];
            std::snprintf(buf, sizeof buf, "cinematic %s | frame %d | %.2f s | Ctrl/Space skip, Esc pause", name.c_str(), player.frame(), t);
            overlay.emplace_back(buf);
        }
        inspectLines.clear();
        if (inspect.shown()) {
            std::vector<std::pair<int, uint32_t>> pendingEventFrames;
            for (const auto& se : pendingEvents) pendingEventFrames.emplace_back(se.frame, se.id);
            inspect.draw(player, posedLights, ticker, pendingEventFrames, overlay, inspectLines);
        }
        render::FrameOptions fo = v.frame;
        fo.overlay = overlay;
        fo.debugLines = inspectLines;
        fo.ui = canvas.vertices;
        if (v.art) fo.uiImages[0] = {v.art->rgba, v.art->width, v.art->height, v.art->version};
        const auto clips = unitClips(v.world, v.unitMeshes, lower(h.unitName), cam, hgt > 0 ? float(w) / float(hgt) : 1.0f);
        fo.unitClips = clips;
        fo.dynamicLights = posedLights;
        fo.screenFilter = screenFilter;
        if (v.fade) fo.screenFade = v.fade(v.tickWorld ? 0.0 : step); // the world's ticks step the wipe
        if (v.drawFx) v.drawFx(cam, hgt > 0 ? float(w) / float(hgt) : 1.0f, fo);
        render::Fog fog;
        if (v.fog) {
            fx::FogSum sum;
            if (v.unitFilter) sum.add(*v.unitFilter, 1.0f);
            if (pose.dof && settings.dofFilter) sum.add(*settings.dofFilter, 1.0f);
            fog = sum.resolve(v.fogSet);
            for (int k = 0; k < 3; ++k) fog.color[k] *= v.fogTint[k];
            fo.fog = &fog;
        }
        lap(4);
        v.renderer.drawFrame(cam, {w, hgt}, fo);
        lap(5);
        ++r.frames;
        if (v.shots > 0 && v.shot && shot < v.shots && (!more || player.frame() >= shot * (totalFrames - 1) / std::max(1, v.shots - 1))) {
            v.shot(player.frame(), v.renderer.readBackbuffer({w, hgt}));
            ++shot;
        }
        if (v.maxFrames && r.frames >= v.maxFrames) {
            r.lastImage = v.renderer.readBackbuffer({w, hgt});
            running = false;
        }
        v.renderer.present();
        if (track && !voice && !paused && !inspect.drivesStreamTime()) voice = v.mixer->playVoice(track), voiceStart = 0, last = SDL_GetTicksNS();
        if (perf) {
            lap(6);
            if (const char* hz = std::getenv("OU_CINE_PACE_HZ")) { // stand-in for vsync in a virtual compositor
                const uint64_t period = uint64_t(1e9 / std::atof(hz)), n = SDL_GetTicksNS();
                SDL_DelayNS(period - (n - perfStart) % period);
            }
            std::fprintf(perf, "%d %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.5f %.5f %d %.5f\n", r.frames, double(SDL_GetTicksNS() - perfStart) * 1e-6, pt[0], pt[1], pt[2], pt[4], pt[5], pt[6], step, t, player.frame(), voice && v.mixer ? v.mixer->position(voice).value_or(-1) : -1.0);
            std::fflush(perf);
        }
        if (!more && !inspect.drivesStreamTime()) running = false; // the inspector holds the last frame
    }
    sendEvents(INT_MAX); // a skipped stream still ends in the state its events leave
    if (frameDump) { // shortcut: one file per run, the last cutscene played wins; add the stream name to the path if several are wanted
        try {
            frameDump->write(v.dumpPath);
            std::fprintf(stderr, "ou-game: cinematic %s: wrote %zu frame records to %s\n", name.c_str(), frameDump->json()["frames"].size(),
                         v.dumpPath.c_str());
        } catch (const std::exception& e) {
            std::fprintf(stderr, "ou-game: cinematic %s dump: %s\n", name.c_str(), e.what());
        }
    }
    for (const auto& a : actors) // back where the game left their effects
        if (a.fx) v.fx->moveOwner(a.inst->intro, a.fxHome - a.fxAt);
    if (v.mixer) {
        if (voice) v.mixer->stop(voice, 0.3f);
        if (paused) v.mixer->setWorldPaused(false); // closed while paused
    }
    std::fprintf(stderr, "ou-game: cinematic %s: %d frames to frame %d%s\n", name.c_str(), r.frames, player.frame(),
                 r.skipped ? " (skipped)" : r.quit ? " (closed)" : "");
    return r;
}

std::vector<render::UnitClip> unitClips(const game::World& world, std::span<const std::pair<uint32_t, uint32_t>> unitMeshes,
                                        const std::string& cameraUnit, const render::Camera& camera, float aspect) {
    const auto& units = world.units();
    if (unitMeshes.size() != units.size()) return {};
    std::vector<render::PortalUnit> pu(units.size());
    size_t cam = units.size();
    for (size_t i = 0; i < units.size(); ++i) {
        pu[i].firstMesh = unitMeshes[i].first, pu[i].meshCount = unitMeshes[i].second;
        if (units[i].data.name == cameraUnit) cam = i;
        for (const auto& p : units[i].data.portals)
            for (size_t j = 0; j < units.size(); ++j) {
                if (units[j].data.name != p.toUnit) continue;
                render::PortalUnit::Link l{j, {}, glm::vec3(p.normal[0], p.normal[1], p.normal[2])};
                for (int k = 0; k < 4; ++k) l.quad[k] = glm::vec3(p.quad[k][0], p.quad[k][1], p.quad[k][2]) + units[i].offset;
                pu[i].links.push_back(l);
            }
    }
    return render::portalClips(pu, cam, camera, aspect);
}

} // namespace ou::app
