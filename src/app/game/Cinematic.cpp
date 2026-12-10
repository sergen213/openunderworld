// ou-game cutscene playback. Docs: docs/formats/CINEMATICS.md "Playback in ou-game".
#include "app/game/Cinematic.hpp"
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
#include <cfloat>
#include <climits>
#include <set>
#include <span>
#include <optional>
#include <stdexcept>

#include <SDL3/SDL.h>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "anim/Anim.hpp"
#include "audio/Audio.hpp"
#include "cine/Cine.hpp"
#include "cine/Mirror.hpp"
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

// Whether a shape is in the view: false when all its corners lie outside one clip plane.
bool pointsInView(std::span<const glm::vec3> corners, const glm::mat4& viewProj) {
    for (int axis = 0; axis < 3; ++axis)
        for (const float sign : {-1.0f, 1.0f})
            if (std::all_of(corners.begin(), corners.end(), [&](const glm::vec3& p) {
                    const glm::vec4 c = viewProj * glm::vec4(p, 1.0f);
                    return sign * c[axis] > c.w;
                }))
                return false;
    return true;
}

// A unit camera record (formats::Unit::cameraRecords) as a camera: rows x (right), y (up), z (the look), position [I: row 2 is the look as
// the game camera's matrix, World.cpp camX], moved by the unit's offset; `fieldOfViewDegrees` vertical (camera +0x20, as the cutscene camera
// stores it after 0x455910's conversion) [I].
render::Camera recordCamera(const std::array<float, 16>& r, glm::vec3 offset, float fieldOfViewDegrees) {
    render::Camera c;
    c.position = glm::vec3(r[12], r[13], r[14]) + offset;
    const glm::vec3 look = glm::normalize(glm::vec3(r[8], r[9], r[10]));
    c.yaw = std::atan2(look.y, look.x), c.pitch = std::asin(std::clamp(look.z, -1.0f, 1.0f));
    c.up = glm::normalize(glm::vec3(r[4], r[5], r[6]));
    c.verticalFovDeg = fieldOfViewDegrees;
    c.nearZ = 2.0f;
    return c;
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
    struct UnitIntros { const game::LoadedUnit* unit; std::vector<formats::Intro> intros; std::vector<std::array<float, 16>> cameraRecords; };
    std::vector<UnitIntros> units;
    for (const auto& u : v.world.units()) {
        auto parsed = formats::parseUnit(*u.data.drm);
        units.push_back({&u, std::move(parsed.intros), std::move(parsed.cameraRecords)});
    }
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
    // A mirror (intro data type 18 in mirror mode, docs/formats/CINEMATICS.md "Mirrors and monitors"): the rig actor's bones give the glass plane,
    // the surface actor shows the reflection (render::MonitorView). The rig itself is never drawn (tru.exe 0x6D1A70).
    std::optional<formats::Intro::Monitor> mirror;
    size_t mirrorRig = SIZE_MAX;
    // A camera-mode monitor (the yacht cutscenes' laptop, co_zip_laptop): its own screen shows the scene from one of its unit's camera records,
    // where the stream poses the call partners (zip, co_alister) far above the yacht.
    std::optional<render::Camera> monitorCamera;
    size_t monitorOwner = SIZE_MAX;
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
        const bool rig = in->monitor && in->monitor->mirrorMode && !s.skeletons.empty();
        if (rig) s.meshes.clear(), mirror = in->monitor, mirrorRig = actors.size();
        if (in->monitor && !in->monitor->mirrorMode) // camera mode: its view from the unit's camera record (tru.exe 0x6D1680 Monitor_ApplyCameraRecord)
            for (const auto& u : units)
                if (std::any_of(u.intros.begin(), u.intros.end(), [&](const auto& x) { return &x == in; }) && in->monitor->cameraRecord >= 0 &&
                    size_t(in->monitor->cameraRecord) < u.cameraRecords.size())
                    monitorCamera = recordCamera(u.cameraRecords[size_t(in->monitor->cameraRecord)], off, in->monitor->fieldOfViewDegrees),
                    monitorOwner = actors.size();
        if (s.meshes.empty() && !rig && (s.skeletons.empty() || (inst.lights.empty() && !fx))) {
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
    // The mirror surface's / camera monitor's instance samplers (source 2) read the monitor view.
    if (mirror || monitorCamera)
        for (const auto& a : actors)
            if (mirror ? a.inst->intro == mirror->mirrorSurfaceIntro : size_t(&a - actors.data()) == monitorOwner)
                for (const size_t i : a.meshes)
                    for (auto& sm : sc.meshes[i].submeshes)
                        for (const auto& m : sc.materials)
                            if (m.id == sm.materialId)
                                for (const auto& sp : m.samplers)
                                    if (sp.source == 2 && sp.cls >= 1 && sp.cls <= std::size(sm.instanceTextures))
                                        sm.instanceTextures[sp.cls - 1] = render::kMonitorViewTexture;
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
            track = std::make_shared<const audio::Pcm>(audio::decodeMul(*mul).pcm);
            v.mixer->setBusVolume(audio::Bus::Music, 0), v.mixer->setBusVolume(audio::Bus::Sfx, 0); // [I] gameplay audio paused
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
    // OU_CINE_PERF=file: per-frame phase times (ms) for measuring stutter.
    FILE* perf = std::getenv("OU_CINE_PERF") ? std::fopen(std::getenv("OU_CINE_PERF"), "w") : nullptr;
    const uint64_t perfStart = SDL_GetTicksNS();
    uint64_t pm = perfStart;
    double pt[8] = {};
    auto lap = [&](int k) { const uint64_t n = SDL_GetTicksNS(); pt[k] = double(n - pm) * 1e-6, pm = n; };
    if (perf) std::fprintf(stderr, "ou-game: cinematic setup %.1f ms (stream, actor scenes, upload)\n", double(perfStart - entered) * 1e-6);
    if (perf) std::fprintf(perf, "frame wall_ms events clock bones skin draw present step t cineframe audio\n");
    // Stream events the retail .mul does not carry (its header lists none; 0x457556 is the only caller of StreamTracker_SendEvent) but the scripts wait
    // for [I: nothing found that sends them, the frame is justified by captures]. 001_pro_corridor: event 8 of its cinematic_object (script 12097 vt 45)
    // switches the rubble pile's terrain group on. tru.exe (Wine frames at 0.27 s) shows the stairs clear for the whole first shot, frames 0-69, up to the
    // cut to the explosion shot at frame 70, where the camera turns to face away from the stairs until the cut at 117; the pile is up in the shot after.
    struct StreamEvent { const char* stream; int frame; uint32_t id; };
    static constexpr StreamEvent kStreamEvents[] = {{"001_pro_corridor", 70, 8}};
    std::vector<StreamEvent> pendingEvents;
    for (const auto& se : kStreamEvents)
        if (name == se.stream) pendingEvents.push_back(se);
    auto sendEvents = [&](int upToFrame) {
        for (; !pendingEvents.empty() && pendingEvents.front().frame <= upToFrame; pendingEvents.erase(pendingEvents.begin())) {
            if (v.streamEvent) v.streamEvent(pendingEvents.front().id);
            syncTerrain();
        }
    };
    for (bool running = true; running;) {
        pm = SDL_GetTicksNS();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) r.quit = true, running = false;
            else if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE && !e.key.repeat) r.skipped = true, running = false;
            else if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && e.gbutton.button == SDL_GAMEPAD_BUTTON_START) r.skipped = true, running = false;
            else if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) v.renderer.resize({e.window.data1, e.window.data2});
        }
        if (!running) break;
        lap(0);
        const uint64_t now = SDL_GetTicksNS();
        const double dt = r.frames == 0 ? 0.0 : v.renderHz > 0 ? 1.0 / v.renderHz : double(now - last) * 1e-9;
        last = now;
        // Fixed frame time (replays, screenshots) stays deterministic; else the sound track's position leads.
        const double step = clock.update(dt, voice && v.renderHz <= 0 ? v.mixer->position(voice) : std::nullopt) - t;
        t = clock.seconds();
        const bool more = player.seek(t * cine::kFps);
        sendEvents(player.frame());
        if (marker) player.origin = player.originFromMarker(*marker, markerIntro);
        ticker.advance(step * cine::kFps);
        for (const auto& s : player.newSubtitles())
            if (s.language == v.language)
                for (const auto& line : locale::cineSubtitleLines(s.text)) ticker.push(line);

        lap(1);
        double skinMs = 0;
        std::optional<cine::MirrorPlane> mirrorPlane;
        std::array<glm::vec3, 2> monitorBox{glm::vec3(FLT_MAX), glm::vec3(-FLT_MAX)}; // the camera monitor's posed bounds
        glm::vec3 laraBone1(0);
        for (auto& a : actors) {
            const scene::Skeleton one{{scene::Bone{}}, 0, {}};
            auto bones = player.bones(*a.inst, a.skeleton ? *a.skeleton : one);
            if (size_t(&a - actors.data()) == mirrorRig && bones.size() >= 4) mirrorPlane = cine::mirrorPlane(bones);
            if (a.inst->intro == -1 && bones.size() > 1) laraBone1 = glm::vec3(bones[1][3]);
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
                if (size_t(&a - actors.data()) == monitorOwner)
                    for (const auto& vx : scratch)
                        monitorBox[0] = glm::min(monitorBox[0], glm::make_vec3(vx.position)), monitorBox[1] = glm::max(monitorBox[1], glm::make_vec3(vx.position));
            }
        }
        lap(2);
        pt[3] = skinMs;

        int w = 0, hgt = 0;
        SDL_GetWindowSizeInPixels(v.window, &w, &hgt);
        const auto pose = player.camera();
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
        overlay.clear();
        if (v.overlay) {
            char buf[160];
            std::snprintf(buf, sizeof buf, "cinematic %s | frame %d | %.2f s | Esc skips", name.c_str(), player.frame(), t);
            overlay.emplace_back(buf);
        }
        render::FrameOptions fo = v.frame;
        fo.overlay = overlay;
        fo.debugLines = {};
        fo.ui = canvas.vertices;
        if (v.art) fo.uiImages[0] = {v.art->rgba, v.art->width, v.art->height, v.art->version};
        const auto clips = unitClips(v.world, v.unitMeshes, lower(h.unitName), cam, hgt > 0 ? float(w) / float(hgt) : 1.0f);
        fo.unitClips = clips;
        fo.dynamicLights = posedLights;
        fo.screenFilter = screenFilter;
        // The mirror / monitor while in view (tru.exe renders one in the frames its owner is drawn, 0x6D1A70; ours does not need
        // corebase 33's off-screen camera monitor: the picture is drawn again whenever the screen is in view).
        const glm::mat4 viewProj = cam.projection(hgt > 0 ? float(w) / float(hgt) : 1.0f) * cam.view();
        if (monitorCamera && monitorBox[0].x <= monitorBox[1].x) {
            const glm::vec3 lo = monitorBox[0], hi = monitorBox[1];
            const std::array<glm::vec3, 8> box{lo, {hi.x, lo.y, lo.z}, {lo.x, hi.y, lo.z}, {hi.x, hi.y, lo.z},
                                               {lo.x, lo.y, hi.z}, {hi.x, lo.y, hi.z}, {lo.x, hi.y, hi.z}, hi};
            if (pointsInView(box, viewProj)) {
                fo.monitorView.mode = render::MonitorView::Mode::Camera;
                fo.monitorView.camera = *monitorCamera;
                fo.monitorView.camera.farZ = v.farZ;
            }
        }
        if (mirrorPlane && pointsInView(mirrorPlane->corners, viewProj)) {
            fo.monitorView.mode = render::MonitorView::Mode::Mirror;
            fo.monitorView.mirrorPlane = mirrorPlane->plane;
            fo.monitorView.mirrorPoint = mirrorPlane->point;
            fo.monitorView.mirrorOpacity = cine::mirrorOpacity(*mirrorPlane, laraBone1, mirror->maxOpacity, mirror->fadeNearDistance, mirror->fadeFarDistance);
        }
        if (v.fade) fo.screenFade = v.fade(step);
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
        if (track && !voice) voice = v.mixer->playVoice(track), last = SDL_GetTicksNS();
        if (perf) {
            lap(6);
            if (const char* hz = std::getenv("OU_CINE_PACE_HZ")) { // stand-in for vsync in a virtual compositor
                const uint64_t period = uint64_t(1e9 / std::atof(hz)), n = SDL_GetTicksNS();
                SDL_DelayNS(period - (n - perfStart) % period);
            }
            std::fprintf(perf, "%d %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.5f %.5f %d %.5f\n", r.frames, double(SDL_GetTicksNS() - perfStart) * 1e-6, pt[0], pt[1], pt[2], pt[4], pt[5], pt[6], step, t, player.frame(), voice && v.mixer ? v.mixer->position(voice).value_or(-1) : -1.0);
            std::fflush(perf);
        }
        if (!more) running = false;
    }
    sendEvents(INT_MAX); // a skipped stream still ends in the state its events leave
    for (const auto& a : actors) // back where the game left their effects
        if (a.fx) v.fx->moveOwner(a.inst->intro, a.fxHome - a.fxAt);
    if (v.mixer) {
        if (voice) v.mixer->stop(voice, 0.3f);
        v.mixer->setBusVolume(audio::Bus::Music, v.musicVolume), v.mixer->setBusVolume(audio::Bus::Sfx, v.sfxVolume);
        std::fprintf(stderr, "ou-game: cinematic %s ends: music / sfx buses back to %.1f / %.1f\n", name.c_str(), v.musicVolume, v.sfxVolume);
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
