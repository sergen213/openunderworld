// ou-game cutscene playback. Docs: docs/formats/CINEMATICS.md "Playback in ou-game".
#include "app/game/Cinematic.hpp"
#include "app/game/CineInspect.hpp"
#include "app/game/Sound.hpp"
#include "engine/FrameClock.hpp"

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
#include "cine/Dump.hpp"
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

// Near clip plane of every cutscene view (the stream camera and the camera monitor): tru.exe builds 16 for every scene it draws
// [O Wine, CineWineRef23: 001_pro_corridor and 080_tha_yacht projections, menu and play too]; ours used 2.
constexpr float kCinematicNearPlane = 16.0f;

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
    c.nearZ = kCinematicNearPlane;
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
    int32_t fxOwner = 0;             // their fx::System owner: its intro, Lara's stream effects 1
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

// Where a segment from `a` to `b` crosses triangle (p0, p1, p2): the fraction along it, nullopt when it misses (Moller-Trumbore, both sides).
std::optional<float> segmentTriangle(glm::vec3 a, glm::vec3 b, glm::vec3 p0, glm::vec3 p1, glm::vec3 p2) {
    const glm::vec3 d = b - a, e1 = p1 - p0, e2 = p2 - p0, h = glm::cross(d, e2);
    const float det = glm::dot(e1, h);
    if (std::abs(det) < 1e-9f) return std::nullopt;
    const glm::vec3 s = a - p0, q = glm::cross(s, e1);
    const float u = glm::dot(s, h) / det, w = glm::dot(d, q) / det, t = glm::dot(e2, q) / det;
    if (u < 0 || w < 0 || u + w > 1 || t < 0 || t > 1) return std::nullopt;
    return t;
}

// The loaded unit tru.exe takes as the cutscene camera's (index into world.units()). While a cinematic handler is current (0xE7F1C0),
// 0x5D4480 Camera_GetCurrentUnit returns the handler's +0xE0 unit, which 0x455910 CinematicHandlerImpl::UpdateCamera sets (0x455D71) from
// 0x4540E0 CineCamera_ProbeLightRegion when the active camera's flags (channel 10) have bit 3: a segment 65536 units straight down from the
// camera; its collision hit gives a unit (hit object +0x34 level, +0x4C unit id), and a stream portal face (0x5C0630, each loaded unit's portal
// mesh) above that hit and below the camera, with a bound portal (+0x10 != -1), gives the unit holding that portal mesh instead; no collision
// hit: no unit (the handler keeps the last one) [O static]. Ours: the merged collision's faces are the units' in World::units() order
// (World::rebuildCollision), mask 0xFF [I: tru.exe's query mask not decoded]; the portal faces are the units' portal quads [I].
std::optional<size_t> cameraProbeUnit(const game::World& world, glm::vec3 eye) {
    constexpr float kDrop = 65536.0f;
    const auto hit = world.collision().raycast(eye, glm::vec3(0, 0, -1), kDrop, 0xFF);
    if (!hit || hit->dynamic >= 0) return std::nullopt;
    const auto& units = world.units();
    std::optional<size_t> unit;
    for (size_t k = 0, first = 0; k < units.size() && !unit; first += units[k].data.col.faces.size(), ++k)
        if (hit->face < first + units[k].data.col.faces.size()) unit = k;
    if (!unit) return std::nullopt;
    float best = hit->point.z;
    const glm::vec3 below = eye - glm::vec3(0, 0, kDrop);
    for (size_t k = 0; k < units.size(); ++k)
        for (const auto& p : units[k].data.portals) {
            if (std::none_of(units.begin(), units.end(), [&](const auto& u) { return u.data.name == p.toUnit; })) continue; // not bound
            glm::vec3 q[4];
            for (int c = 0; c < 4; ++c) q[c] = glm::vec3(p.quad[c][0], p.quad[c][1], p.quad[c][2]) + units[k].offset;
            auto t = segmentTriangle(eye, below, q[0], q[1], q[2]);
            if (!t) t = segmentTriangle(eye, below, q[0], q[2], q[3]);
            if (t && eye.z - *t * kDrop > best) best = eye.z - *t * kDrop, unit = k;
        }
    return unit;
}

// OU_CINE_SCENE_LOG (any value): which stage leaves an environment object out of a cutscene (docs/formats/CINEMATICS.md "Missing environment"):
// the loaded units and their portal clips per shot (with tru.exe's camera unit, cameraProbeUnit), the level objects the cutscene's scene has
// collapsed or never had, and every level object whose world state (introduced, script-hidden) changes under the stream while the cutscene's
// scene keeps the start's. Logging only: nothing drawn changes.
struct SceneLog {
    struct Object { int32_t uid; std::string object; size_t unit; bool inScene, dormant; };
    std::vector<Object> objects;          // drawable intros of the loaded units (their unit's level scene has an " @intro" mesh)
    std::set<int32_t> collapsed;          // level copies the cutscene collapsed at the start
    std::set<int32_t> posed;              // level objects CineView::poseWorld posed (logged once each)
    std::map<int32_t, bool> worldDrawn;   // last logged world state per uid
    std::string cameraUnit;               // last logged camera unit (clip start)
    std::vector<std::string> clipStates;  // last logged per-unit clip state
    std::pair<int32_t, int32_t> weather{0, 0}; // last logged script snow / rain % (tru.exe runs its weather under streams: 0x5DFBE0 -> 0x547220 -> 0x546FC0)
    std::optional<render::Fog> lookFog;   // last logged fog set of the look at Lara's streamed position (CineView::playerLook); none: the start's
};

int32_t introOfMesh(const std::string& origin) {
    const auto at = origin.rfind(" @intro ");
    return at == std::string::npos ? INT32_MIN : std::atoi(origin.c_str() + at + 8);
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

    // Scene origin from the area marker in the player's unit: 0x457100 CinematicHandlerImpl::DecodeFrames compares each marker's unit with
    // g_PlayerInstance's (+0xE0, cmp at 0x457671) and leaves the origin at identity when none matches (the stream plays at raw coordinates).
    // 230_val_intro is the one stream with two markers (l5_valgrind_tunnel 7379, then l5_startsnow 7531): tru.exe, started from l5_startsnow,
    // anchors to 7531 [O Wine]; the first marker found would put the cutscene in the tunnel's ice cliffs.
    const cine::Marker* marker = nullptr;
    glm::mat4 markerIntro(1.0f);
    const auto& playerUnit = v.world.currentUnit();
    for (const auto& m : h.markers)
        if (const auto it = std::find_if(units.begin(), units.end(), [&](const auto& u) { return u.unit == &playerUnit; }); it != units.end())
            if (const auto in = std::find_if(it->intros.begin(), it->intros.end(), [&](const auto& x) { return x.uniqueId == m.intro; }); in != it->intros.end()) {
                marker = &m, markerIntro = introWorld(*in, playerUnit.offset);
                break;
            }
    if (!marker) std::fprintf(stderr, "ou-game: cinematic %s: no area marker in the player's unit %s; origin at 0\n", name.c_str(), playerUnit.data.name.c_str());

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
    // Lara's hidden draw groups as the cinematic's start handler left them: l1_seatop's 997 (030_med_yacht) hides group 3, the dive harness and
    // tank, through instance 61 on the player (0x798F10 -> 0x5B3DD0 INSTANCE_HideUnhideDrawGroup) [O Wine: player +0x23C = 0xE07 under 030, 0xE03
    // after it]. The game scene was built before that handler ran (World::checkLevelEnd runs event 0, then the cutscene; --cine the same), so its
    // Lara meshes still hold the group: drop it here. A mesh left without primgroups collapses after the upload.
    // shortcut: a group hidden or shown while the stream plays is not followed (no traced stream does); the play scene rebuilds afterwards.
    const uint32_t laraHidden = v.world.laraHiddenGroups();
    std::vector<size_t> laraEmptied;
    size_t laraDropped = 0;
    for (const size_t i : v.laraMeshes) {
        if (i >= sc.meshes.size()) continue;
        const size_t before = sc.meshes[i].submeshes.size();
        if (!scene::hideDrawGroups(sc.meshes[i], laraHidden)) laraEmptied.push_back(i);
        laraDropped += before - sc.meshes[i].submeshes.size();
    }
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
    bool monitorMirrored = false; // its camera record is left-handed (cine::recordMirrorsPicture)
    std::string loggedCarried = "-"; // the weapons Lara carries the scene log last named
    // The stream's effect records (run below as the frames play), read before the actors: an actor they target keeps its skeleton.
    std::optional<cdc::Drm> streamDrm;
    fx::StreamEvents streamFx;
    std::set<int32_t> streamEffectTargets;
    if (auto bytes = v.bigfile.read("pc-w\\cinstream\\" + name + ".drm")) {
        streamDrm = cdc::parseDrm(std::move(*bytes)), streamFx = fx::parseStreamEvents(*streamDrm);
        for (size_t k = 0; k < streamFx.events.size(); ++k)
            if (streamFx.events[k].effect()) streamEffectTargets.insert(streamFx.targets[k]);
    }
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
            s = cine::actorScene(v.bigfile, obj->second, inst.bones, v.frame.water == render::WaterQuality::Enhanced);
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
                    monitorMirrored = cine::recordMirrorsPicture(u.cameraRecords[size_t(in->monitor->cameraRecord)]), monitorOwner = actors.size();
        // An effect proxy (co_hell_thrall in 330_hel_thralls) whose effects only start from the stream's records still has its bones posed:
        // they carry those effects (0x454BD0 CinematicHandlerImpl::PoseInstance poses every stream instance). Up to 0.72 it was dropped
        // here and its smoke burned at the intro, in front of 330's camera.
        if (s.meshes.empty() && !rig && (s.skeletons.empty() || (inst.lights.empty() && !fx && !streamEffectTargets.contains(inst.intro)))) {
            std::fprintf(stderr, "ou-game: cinematic %s: intro %d (%s) has no model\n", name.c_str(), inst.intro, obj->second.c_str());
            continue;
        }
        Actor a{&inst};
        a.object = obj->second;
        if (fx) a.fxHome = a.fxAt = glm::vec3(introWorld(*in, off)[3]), a.fx = true, a.fxOwner = inst.intro;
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
    // The mirror surface's / camera monitor's instance samplers (source 2) read the monitor view. A camera monitor's picture is mirrored as
    // tru.exe films it (cine::recordMirrorsPicture): its screen submeshes take u -> 1 - u.
    if (mirror || monitorCamera)
        for (const auto& a : actors)
            if (mirror ? a.inst->intro == mirror->mirrorSurfaceIntro : size_t(&a - actors.data()) == monitorOwner)
                for (const size_t i : a.meshes) {
                    std::vector<size_t> picture;
                    for (auto& sm : sc.meshes[i].submeshes)
                        for (const auto& m : sc.materials)
                            if (m.id == sm.materialId)
                                for (const auto& sp : m.samplers)
                                    if (sp.source == 2 && sp.cls >= 1 && sp.cls <= std::size(sm.instanceTextures)) {
                                        sm.instanceTextures[sp.cls - 1] = render::kMonitorViewTexture;
                                        if (picture.empty() || picture.back() != size_t(&sm - sc.meshes[i].submeshes.data()))
                                            picture.push_back(size_t(&sm - sc.meshes[i].submeshes.data()));
                                    }
                    if (!mirror && monitorMirrored && !picture.empty()) cine::mirrorPictureU(sc.meshes[i], picture);
                }
    // The stream poses Lara itself only when it has a track for the player instance (intro -1); otherwise the world does (below).
    const bool laraTrack = std::ranges::any_of(actors, [](const auto& a) { return a.inst->intro == -1; });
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
    if (sc.environment.valid) {
        sc.environment.lights.insert(sc.environment.lights.begin(), lights.begin(), lights.end());
        // The unit lights reach the actors through their record mask (scene::Light::recordMask, 0x8300000F in most units): tru.exe tests it against
        // the entity's receiver mask, instance ch2 for actors (0x55FB60, `test [esi+0xE4], ecx` at 0x55FD6A), so no unit light without bit 0x10
        // lights an actor with receiver 16 (Wine 080_tha_yacht frame 450: the actors get the 5 rig lights only). Play's light masks stay all bits:
        // the bits the actors receive on (bit 0 excepted, the level meshes' receiver) are tested, every other bit passes.
        uint32_t actorBits = 0;
        for (const auto& a : actors)
            for (const size_t i : a.meshes) actorBits |= sc.meshes[i].lightMask;
        actorBits &= ~1u;
        for (size_t k = lights.size(); k < sc.environment.lights.size(); ++k) {
            auto& l = sc.environment.lights[k];
            l.mask = l.recordMask | ~actorBits;
            // 0x5CF190 GAMELOOP_FlushLightAndStreamUpdate passes "a cinematic plays" (0xE7F1C0 handler, CinematicHandler_IsPlaying) to 0x5CC190
            // SceneLight_UpdateDistanceSwitch, which then reads record +0x8B instead of +0x8A: the unit's cutscene lights (110_tha_yachtexit:
            // the lab light over Zip, l2_cliffclimb light 17, off in play).
            l.lit = l.litInCinematic;
        }
        sc.environment.sunMask = sc.environment.sunRecordMask | ~actorBits; // the sun likewise (original::lightSet: b6 off where it misses)
    } else {
        lights.clear();
    }

    // Chain cloth per actor from its object, simulated on the stream's pose as tru.exe does (cine::actorCloth: Lara's hair from her outfit, amanda's,
    // Natla's and the doppelganger's hair, Amelia's dress, ...; play keeps Lara's game::laraHair).
    std::vector<cine::ActorCloth> cloth(actors.size());
    for (size_t i = 0; i < actors.size(); ++i) {
        const auto& a = actors[i];
        const std::string& object = a.inst->intro == -1 ? v.world.outfit : a.object;
        if (!a.skeleton || object.empty()) continue;
        if (auto bytes = v.bigfile.read("pc-w\\" + object + ".drm")) cloth[i].chain = cine::actorCloth(cdc::parseDrm(std::move(*bytes)), *a.skeleton);
    }

    // The stream's effect events (CINEMATICS.md "Stream effect events"): section 0 of pc-w\cinstream\<name>.drm, loaded with the .mul (tru.exe 0x58AA40)
    // and run each update on the instance with the record's intro uid (0x5BBFD0 AnimEvent_RunEffectRecords -> 0x5B3950 INSTANCE_Find; uid 1, globalaniminfo's
    // player id, Lara). A target in the stream runs them on its posed bones, a level instance at its intro. Their textures (the targets' objects, the
    // DRM's own effect lists of command 0x32) join the scene before the upload.
    struct StreamFxTarget {
        std::shared_ptr<const fx::ObjectFx> fx; // null: script calls only (cinematic_objects)
        glm::mat4 world{1.0f};
        int32_t owner = 0;
        int actor = -1; // into `actors`: posed by the stream
    };
    std::map<int32_t, StreamFxTarget> streamTargets;
    std::vector<const fx::PointSet*> streamLists; // per event: command 0x32's list (0x535EB0 Fx_StartEventSequence)
    std::vector<std::vector<glm::mat4>> actorBones(actors.size()); // this frame's, for the actors records target
    std::vector<char> streamFxActor(actors.size()); // records target it
    std::set<int32_t> loggedFxTargets;               // scene log: where each target's effect events first ran
    if (streamDrm) {
        const cdc::Drm& drm = *streamDrm;
        streamLists.resize(streamFx.events.size());
        for (size_t k = 0; k < streamFx.events.size(); ++k) {
            const auto& e = streamFx.events[k];
            if (!e.effect()) continue; // disabled records; kind 2 (0x5B69C0 AnimEvent_RunCameraPadCommand) is not run
            const int32_t uid = streamFx.targets[k];
            if (e.cmd.type == 0x32 && v.fxLibrary) streamLists[k] = v.fxLibrary->effectList(drm, "cinstream\\" + name, uint32_t(e.cmd.a2) | uint32_t(e.cmd.a3) << 16);
            if (streamTargets.contains(uid)) continue;
            StreamFxTarget tg;
            // Lara's (uid 1, globalaniminfo's player id) get owner 1, not play's transient owners < 0 (an endless filter of those lasts 1 s): her
            // start-record filter (080's 23, the cutscene grade) runs until the release record's `0x18 0xFFFF` removes it.
            tg.owner = uid;
            const int32_t intro = uid == 1 ? -1 : uid;
            // a stream actor: its effects start on its posed segments (tru.exe's instance segments; 290_hel_gate's hammer glow and arcs in Lara's
            // hand). Up to 0.72 this flag was never set and they started at the intro, under the floor or at the world origin.
            if (const auto a = std::ranges::find(actors, intro, [](const Actor& x) { return x.inst->intro; }); a != actors.end())
                tg.actor = int(a - actors.begin()), streamFxActor[size_t(tg.actor)] = 1;
            std::string object = uid == 1 ? "lara" : "";
            if (uid == 1) tg.world = glm::translate(glm::mat4(1.0f), v.world.player().state().pos);
            else if (const auto [in, off] = find(uid); in) {
                tg.world = introWorld(*in, off);
                if (const auto o = objectNames.find(in->objectId); o != objectNames.end()) object = o->second;
            } else {
                std::fprintf(stderr, "ou-game: cinematic %s: effect event target %d not loaded\n", name.c_str(), uid);
                continue;
            }
            if (!object.empty() && v.fxLibrary) tg.fx = v.fxLibrary->get(object);
            streamTargets.emplace(uid, std::move(tg));
        }
        if (v.fxLibrary)
            for (const auto& t : v.fxLibrary->textures())
                if (textureIds.insert(t.id).second) sc.textures.push_back(t);
        std::fprintf(stderr, "ou-game: cinematic %s: %zu effect events on %zu instances\n", name.c_str(), streamFx.events.size(), streamTargets.size());
    }
    // Lightning that ends on another instance (fx::System::boltEndInstance; 290_hel_gate's fx_cine_lightning bolts 1 / 4 end on the hammer 7148): a
    // stream effect target, on its posed bones (the frame's, actorBones) or at its intro. Mode 1 (the player) and instances no record names fall
    // back to the bolt's owner [I: no retail bolt uses mode 1; 340's endgame gun names 8740, which no l7 unit introduces].
    struct BoltEndsReset {
        fx::System* fx;
        ~BoltEndsReset() { if (fx) fx->boltEndInstance = nullptr; }
    } boltEndsReset{v.fx};
    if (v.fx)
        v.fx->boltEndInstance = [&](int8_t mode, uint16_t uid) -> std::optional<fx::System::BoltEndInstance> {
            const auto it = mode == 0 ? streamTargets.find(int32_t(uid)) : streamTargets.end();
            if (it == streamTargets.end()) return std::nullopt;
            const StreamFxTarget& tg = it->second;
            fx::System::BoltEndInstance end;
            end.owner = tg.owner, end.fx = tg.fx;
            if (tg.actor >= 0 && !actorBones[size_t(tg.actor)].empty()) end.bones = actorBones[size_t(tg.actor)]; // world-space bones
            else end.world = tg.world;
            return end;
        };

    for (auto& w : v.renderer.upload(sc)) std::fprintf(stderr, "ou-game: cinematic upload: %s\n", w.c_str());
    std::vector<scene::Vertex> scratch;
    std::vector<glm::mat4> hairPalette; // Lara's skin palette this frame (v.hair), empty without her
    glm::mat4 hairToWorld{1};
    glm::vec3 hairHead{0};
    auto collapse = [&](size_t i) {
        scratch = sc.meshes[i].vertices;
        if (scratch.empty()) return;
        for (auto& vx : scratch) std::copy_n(scratch[0].position, 3, vx.position);
        v.renderer.updateVertices(i, scratch);
    };
    for (const size_t i : v.hide) collapse(i);
    for (const size_t i : laraEmptied) collapse(i);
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
    // The actors' static copies in the level scene, and the objects a script hides (the cinematic_object's start handler hides l1_seatop's
    // ms_uo_yacht 998, whose place the cutscene's co_yacht takes): the scene was uploaded before that tick's hide. Scripts keep running under the
    // stream (tickWorld): an object hidden later (245_val_yeti's ar_uo_lying_yeti 7036, 320-340's natla_end 8403 at the first tick) goes, one
    // shown again comes back (syncHiddenObjects, every frame).
    std::optional<SceneLog> sceneLog;
    if (std::getenv("OU_CINE_SCENE_LOG")) sceneLog.emplace();
    if (sceneLog)
        std::fprintf(stderr, "ou-game: cinematic %s scene: Lara draw groups hidden 0x%x (%zu primgroups dropped at the start)\n", name.c_str(),
                     laraHidden, laraDropped);
    if (sceneLog && marker)
        std::fprintf(stderr, "ou-game: cinematic %s scene: anchored to marker intro %d (stream unit %u) in the player's unit %s\n", name.c_str(),
                     marker->intro, marker->unit, playerUnit.data.name.c_str());
    std::vector<std::pair<size_t, int32_t>> levelCopies; // (mesh, uid) of every level object's mesh in the scene
    for (size_t i = 0; i < v.scene.meshes.size(); ++i)
        if (const auto at = sc.meshes[i].origin.rfind(" @intro "); at != std::string::npos)
            levelCopies.emplace_back(i, std::atoi(sc.meshes[i].origin.c_str() + at + 8));
    std::set<size_t> hiddenCopies; // collapsed by syncHiddenObjects
    auto syncHiddenObjects = [&] {
        for (const auto& [i, uid] : levelCopies) {
            const auto* o = v.world.script().find(uid);
            const bool hidden = actorIntros.contains(uid) || (o && o->hidden);
            if (hidden && hiddenCopies.insert(i).second) {
                collapse(i);
                if (sceneLog && sceneLog->collapsed.insert(uid).second)
                    std::fprintf(stderr, "ou-game: cinematic %s scene: level object %d collapsed (%s)\n", name.c_str(), uid,
                                 actorIntros.contains(uid) ? "a stream actor's level copy" : "hidden by a script");
            } else if (!hidden && hiddenCopies.erase(i)) {
                v.renderer.updateVertices(i, sc.meshes[i].vertices);
                if (sceneLog) sceneLog->collapsed.erase(uid);
            }
        }
    };
    syncHiddenObjects();
    if (sceneLog) {
        const auto& wu = v.world.units();
        for (size_t k = 0; k < wu.size(); ++k) {
            const auto range = k < v.unitMeshes.size() ? v.unitMeshes[k] : std::pair<uint32_t, uint32_t>{0, 0};
            size_t terrainOff = 0;
            for (const size_t i : hiddenTerrain) terrainOff += i >= range.first && i - range.first < range.second;
            std::fprintf(stderr, "ou-game: cinematic %s scene: unit %s offset %.0f %.0f %.0f meshes %u..%u, %zu terrain meshes off (terrain group)%s\n",
                         name.c_str(), wu[k].data.name.c_str(), wu[k].offset.x, wu[k].offset.y, wu[k].offset.z, range.first, range.first + range.second,
                         terrainOff, wu[k].data.name == lower(h.unitName) ? " - the stream's unit: portal clips start here" : "");
        }
        // Every drawable level object of the loaded units (its unit's level scene has an " @intro" mesh): in the cutscene's scene or not, and why not.
        std::set<int32_t> inScene, enemies;
        for (const auto& m : v.scene.meshes) inScene.insert(introOfMesh(m.origin));
        for (const auto& e : v.world.enemies().all()) enemies.insert(e->uid());
        for (size_t k = 0; k < wu.size(); ++k) {
            std::shared_ptr<const scene::SceneData> unitScene = wu[k].data.scene;
            if (!unitScene) unitScene = std::make_shared<const scene::SceneData>(formats::loadLevelScene(v.bigfile, "pc-w\\" + wu[k].data.name + ".drm"));
            std::map<int32_t, bool> drawable; // uid -> dormant (" @dormant": born by a script, formats::loadLevelScene)
            for (const auto& m : unitScene->meshes)
                if (const int32_t uid = introOfMesh(m.origin); uid != INT32_MIN) drawable[uid] = m.origin.find(" @dormant ") != std::string::npos;
            for (const auto& [uid, dormant] : drawable) {
                std::string object;
                for (const auto& u : units)
                    if (u.unit == &wu[k])
                        for (const auto& in : u.intros)
                            if (in.uniqueId == uid)
                                if (const auto o = objectNames.find(in.objectId); o != objectNames.end()) object = o->second;
                sceneLog->objects.push_back({uid, object, k, inScene.contains(uid), dormant});
                if (inScene.contains(uid) || actorIntros.contains(uid)) continue;
                const auto* o = v.world.script().find(uid);
                const char* why = enemies.contains(uid) ? "an enemy: play poses it, the cutscene does not"
                                  : dormant && !v.world.introduced(uid) ? "dormant: not introduced when the scene was built"
                                  : o && o->hidden            ? "hidden by a script when the scene was built"
                                                              : "left out of the game scene [U]";
                std::fprintf(stderr, "ou-game: cinematic %s scene: level object %d %s (unit %s) not in the cutscene's scene: %s\n", name.c_str(), uid,
                             object.c_str(), wu[k].data.name.c_str(), why);
            }
        }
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
    double t = 0;
    uint64_t last = SDL_GetTicksNS();
    std::vector<std::string> overlay;
    std::vector<scene::Light> posedLights = lights;
    render::ScreenFilter filter;
    const int totalFrames = v.shots > 0 ? cine::scan(cine::demux(*mul)).frames : 0;
    int shot = 0;
    size_t nextShotFrame = 0; // into v.shotFrames
    // OU_CINE_PERF=file: per-frame phase times (ms) for measuring stutter.
    FILE* perf = std::getenv("OU_CINE_PERF") ? std::fopen(std::getenv("OU_CINE_PERF"), "w") : nullptr;
    const uint64_t perfStart = SDL_GetTicksNS();
    uint64_t pm = perfStart;
    double pt[8] = {};
    auto lap = [&](int k) { const uint64_t n = SDL_GetTicksNS(); pt[k] = double(n - pm) * 1e-6, pm = n; };
    if (perf) std::fprintf(stderr, "ou-game: cinematic setup %.1f ms (stream, actor scenes, upload)\n", double(perfStart - entered) * 1e-6);
    if (perf) std::fprintf(perf, "frame wall_ms events clock bones skin draw present step t cineframe audio\n");
    // The stream's effect events (setup above) as 0x5BBFD0 AnimEvent_RunEffectRecords runs them: variant 0 records whose frame lies in [from, to), the stream
    // frames an update passed (0x5901A0 MultiplexStream_Update), variant 1 at the start (0x585CE0), 2 at the release (0x57FFE0; natural end or skip).
    // Script calls (command 0x33) run without effects too: 001_pro_corridor's frame-85 event 8 to its cinematic_object puts the rubble pile back
    // [O: CineLoop22 breakpoint on the event handler, natural playback].
    std::vector<uint32_t> sentEventIds; // this frame's, for the frame dump
    auto runStreamEvents = [&](int variant, float from, float to, bool scriptCallsOnly = false) {
        for (size_t k = 0; k < streamFx.events.size(); ++k) {
            const auto& e = streamFx.events[k];
            if (!e.effect() || e.variant() != variant || (variant == 0 && (float(e.frame) < from || float(e.frame) >= to))) continue;
            if (scriptCallsOnly && e.cmd.type != 0x33) continue;
            const auto it = streamTargets.find(streamFx.targets[k]);
            if (it == streamTargets.end()) continue;
            const StreamFxTarget& tg = it->second;
            if (e.cmd.type == 0x33) { // 0x799800: the target's script event a1 (vt 45); the cinematic_object's start 0 / release 1 are World's own
                if ((variant == 1 && e.cmd.a1 == 0) || (variant == 2 && e.cmd.a1 == 1)) continue;
                sentEventIds.push_back(e.cmd.a1);
                if (sceneLog) // test game_cine_stream_events (080's macaws, 22 at frame 245)
                    std::fprintf(stderr, "ou-game: cinematic %s scene: frame %d stream event %u sent (to %d)\n", name.c_str(), int(e.frame), e.cmd.a1,
                                 streamFx.targets[k]);
                if (v.streamEvent) v.streamEvent(streamFx.targets[k], e.cmd.a1);
                syncTerrain();
                continue;
            }
            if (!v.fx || (!tg.fx && e.cmd.type != 0x32)) continue;
            // shortcut: the record's uber index (340_hel_endgame's 4 bolts on 8401 section 1) is not followed; they run on the instance itself.
            const auto bones = tg.actor >= 0 ? std::span<const glm::mat4>(actorBones[size_t(tg.actor)]) : std::span<const glm::mat4>{};
            const glm::mat4 world = bones.empty() ? tg.world : glm::mat4(1.0f); // a stream actor: its posed world-space bones
            if (e.cmd.type == 0x32) { // 0x535EB0 Fx_StartEventSequence: the stream DRM's list, with its own effects object
                if (const fx::PointSet* l = streamLists[k]) v.fx->play(l->fx, l->events, bones.empty() ? world : bones[0], tg.owner, 0);
            } else {
                v.fx->runCommand(tg.fx, e.cmd, world, tg.owner, bones);
            }
            if (sceneLog && loggedFxTargets.insert(tg.owner).second) { // test game_cine_effects_on_posed_actors
                const glm::vec3 at(bones.empty() ? world[3] : bones[0][3]);
                std::fprintf(stderr, "ou-game: cinematic %s scene: frame %d effect events on %d run %s (%.0f,%.0f,%.0f)\n", name.c_str(), int(e.frame), tg.owner,
                             bones.empty() ? "at its intro" : "on its posed bones", at.x, at.y, at.z);
            }
            if (!bones.empty() && !actors[size_t(tg.actor)].fx && v.fx->hasOwner(tg.owner)) { // its effects ride on bone 0 from now
                Actor& a = actors[size_t(tg.actor)];
                a.fx = true, a.fxOwner = tg.owner, a.fxHome = a.fxAt = glm::vec3(bones[0][3]);
                if (const auto [in, off] = find(a.inst->intro); in) a.fxHome = glm::vec3(introWorld(*in, off)[3]);
            }
        }
    };
    bool loadingUp = bool(v.loadingScreen); // the chapter's loading screen still fading out over the stream
    double loadingSeconds = 0;
    float streamFxFrame = 0; // the stream frame the effect events ran to
    bool streamFxStarted = false;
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
    // A stream is finite and audio can catch up in chunks. Keep every tick through its last decoded frame.
    engine::FrameClock simulation(game::kTickSeconds, INT_MAX);
    // The camera's unit (tru.exe's cinematic handler +0xE0, CINEMATICS.md "Missing environment"): empty from the start (the handler's constructor
    // zeroes it, 0x454347); the probe updates it, a frame without a hit keeps it. Held by name: the world may load / drop units under the stream.
    std::string heldCameraUnit;
    const std::string streamUnit = lower(h.unitName);
    // OU_CINE_SKIP_AT=FRAME (captures): at that stream frame Crouch/Roll, 15 frames (0.5 s) later Jump, through the keys' skip input.
    const int skipAt = std::getenv("OU_CINE_SKIP_AT") ? std::atoi(std::getenv("OU_CINE_SKIP_AT")) : -1;
    int scriptedSkip = 0;
    bool replaced = false; // World::cinematicReplaced: a script started another stream; tru.exe's open stops this one within the update (0x58A7E8)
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
            if (inspectTiming->restart) clock = {}, ticker = {}, std::ranges::for_each(cloth, [](auto& c) { c.fresh = true; }); // the track plays again after this frame
            t = inspectTiming->seconds, step = inspectTiming->step;
        }
        const bool more = player.seek(t * cine::kFps);
        if (!more && !inspect.drivesStreamTime()) {
            const double end = double(player.frame()) / cine::kFps;
            step = std::max(0.0, end - (t - step));
            t = end;
        }
        const int ticks = simulation.advance(step);
        if (v.tickWorld && step > 0) {
            for (int i = 0; i < ticks && !v.world.cinematicReplaced(); ++i) v.tickWorld();
            syncHiddenObjects();
            if (v.world.cinematicReplaced()) { replaced = true; break; } // nothing of this frame runs (its stream events, the draw)
        }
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
        // Lara's weapons at their play mounts (holsters, back) on her world-space `bones`, in the slots the cinematic shows.
        auto poseLaraWeapons = [&](std::span<const glm::mat4> bones) {
            // tru.exe's slot table (g_PlayerData 0xFADB58 +0x500, 0x6E7B90): 0 the handguns, 1 the secondary (080's two uzis), 2 Mjolnir [O Wine 030 / 080 / 260]
            // 3 the grapple (v.hide's mesh past the guns: World::grappleMount, stowed at her right hip)
            const auto slot = [](game::Weapon w) { return w == game::Weapon::Pistols ? 0 : w == game::Weapon::ThorHammer ? 2 : 1; };
            constexpr int kGrappleSlot = 3;
            const uint32_t hiddenSlots = v.world.script().playerHiddenSlots();
            std::string carried; // OU_CINE_SCENE_LOG: "weapon@segment ..."
            for (size_t h = 0; h < v.hide.size() && h <= v.gunSlots.size(); ++h) {
                const bool grapple = h == v.gunSlots.size();
                const auto [weapon, hand] = grapple ? std::pair{game::Weapon::Pistols, 0} : v.gunSlots[h];
                const auto mount = hiddenSlots >> (grapple ? kGrappleSlot : slot(weapon)) & 1 ? std::nullopt
                                   : grapple                                                  ? v.world.grappleMount()
                                                                                              : v.world.gunMount(weapon, hand);
                if (!mount || size_t(mount->first) >= bones.size()) {
                    collapse(v.hide[h]);
                    continue;
                }
                anim::skinVertices(sc.meshes[v.hide[h]], {}, scratch, bones[size_t(mount->first)] * mount->second);
                v.renderer.updateVertices(v.hide[h], scratch);
                if (!grapple) carried += std::string(carried.empty() ? "" : " ") + std::string(game::weaponName(weapon)) + "@" + std::to_string(mount->first);
            }
            if (sceneLog && carried != loggedCarried)
                std::fprintf(stderr, "ou-game: cinematic %s scene: Lara carries %s (weapon slots hidden 0x%x)\n", name.c_str(),
                             carried.empty() ? "no weapon" : carried.c_str(), hiddenSlots), loggedCarried = carried;
        };
        hairPalette.clear();
        for (auto& a : actors) {
            const scene::Skeleton one{{scene::Bone{}}, 0, {}};
            auto bones = player.bones(*a.inst, a.skeleton ? *a.skeleton : one);
            if (streamFxActor[size_t(&a - actors.data())]) actorBones[size_t(&a - actors.data())] = bones; // the stream's effect events run on them
            if (size_t(&a - actors.data()) == mirrorRig && bones.size() >= 4) mirrorPlane = cine::mirrorPlane(bones);
            if (a.inst->intro == -1 && bones.size() > 1) laraBone1 = glm::vec3(bones[1][3]);
            if (a.inst->intro == -1) poseLaraWeapons(bones); // on the stream pose
            cloth[size_t(&a - actors.data())].pose(bones, step, player); // world-space bones: the cloth's model frame is the world
            if (!lights.empty() && !a.inst->lights.empty()) {
                const auto lp = player.lights(*a.inst, bones);
                for (size_t k = 0; k < lp.size(); ++k) cine::poseLight(posedLights[a.firstLight + k], lights[a.firstLight + k].shadow, lp[k]);
            }
            if (a.fx) { // its emitters (started at the intro) ride on bone 0; ribbons / bolts on its segments
                const glm::vec3 at(bones[0][3]);
                v.fx->moveOwner(a.fxOwner, at - a.fxAt), a.fxAt = at;
                v.fx->track(a.fxOwner, glm::mat4(1.0f), bones);
            }
            const auto palette = a.skeleton ? anim::skinPalette(*a.skeleton, bones) : std::vector<glm::mat4>{};
            if (a.inst->intro == -1 && v.hair && bones.size() > hair::Controller::kHeadBone) // world-space bones: identity world matrix
                hairPalette = palette, hairToWorld = glm::mat4(1), hairHead = glm::vec3(bones[hair::Controller::kHeadBone][3]);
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
        // A stream without a Lara track (245 has one; 320 / 330 / 340 not): tru.exe leaves the player instance to the game loop, which keeps
        // posing (0x5B3090 INSTANCE_ProcessAll) and drawing her where play left her [O Wine 330 frames 159 / 1115: Lara in front of the thrall].
        // Her meshes take the world's pose as play's LaraMeshes::pose does (the blend into the next 60 Hz world tick tickWorld runs).
        if (!laraTrack) {
            const double alpha = simulation.alpha();
            const auto model = v.world.pose(alpha);
            const auto state = v.world.interpolated(alpha);
            const glm::mat4 toWorld = v.world.player().modelMatrix(state.pos, state.yaw, state.pitch, state.roll);
            const auto palette = anim::skinPalette(v.world.anims().skeleton, model);
            if (v.hair && model.size() > hair::Controller::kHeadBone)
                hairPalette = palette, hairToWorld = toWorld, hairHead = glm::vec3((toWorld * model[hair::Controller::kHeadBone])[3]);
            const auto& wet = v.world.wetness().bone;
            for (const size_t i : v.laraMeshes) {
                if (i >= sc.meshes.size()) continue;
                const auto& m = sc.meshes[i];
                anim::skinVertices(m, palette, scratch, toWorld);
                for (size_t vx = 0; vx < m.skin.size() && vx < scratch.size(); ++vx) { // COLOR0: per-bone wetness, as in play
                    float x = 0;
                    for (int j = 0; j < 4; ++j)
                        if (m.skin[vx].bone[j] < wet.size()) x += float(m.skin[vx].weight[j]) * wet[m.skin[vx].bone[j]];
                    scratch[vx].color0 = uint32_t(std::lround(std::min(x, 255.0f)));
                }
                v.renderer.updateVertices(i, scratch);
            }
            std::vector<glm::mat4> worldBones(model.size());
            for (size_t b = 0; b < model.size(); ++b) worldBones[b] = toWorld * model[b];
            poseLaraWeapons(worldBones);
        }
        // The stream's effect events this update (0x5901A0 -> 0x5BBFD0), the start's first (0x585CE0). Sought back / restarted (the
        // inspector): the frames passed again run again.
        const float streamFrame = float(t * cine::kFps);
        if (!std::exchange(streamFxStarted, true)) runStreamEvents(1, 0, 0);
        runStreamEvents(0, std::min(streamFxFrame, streamFrame), streamFrame);
        streamFxFrame = streamFrame;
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
        cam.nearZ = kCinematicNearPlane;
        // The unit look at Lara's streamed position (0x5C7CA0 at the player instance, whose position 0x455104 takes from Lara's bone 0).
        // Without a Lara track the player instance stays where play left it.
        render::Fog fogSet = v.fogSet;
        float farZ = v.farZ;
        glm::vec3 playerPosition = v.world.player().state().pos;
        if (const auto lara = std::find_if(actors.begin(), actors.end(), [](const auto& a) { return a.inst->intro == -1; }); lara != actors.end()) {
            const scene::Skeleton rootOnly{{scene::Bone{}}, 0, {}};
            playerPosition = glm::vec3(player.bones(*lara->inst, rootOnly)[0][3]);
        }
        if (v.playerLook && std::any_of(actors.begin(), actors.end(), [](const auto& a) { return a.inst->intro == -1; })) {
            v.playerLook(playerPosition, fogSet, farZ);
            const render::Fog& logged = sceneLog && sceneLog->lookFog ? *sceneLog->lookFog : v.fogSet;
            if (sceneLog && (fogSet.nearZ != logged.nearZ || fogSet.farZ != logged.farZ || !std::equal(fogSet.color, fogSet.color + 3, logged.color))) {
                sceneLog->lookFog = fogSet;
                std::fprintf(stderr, "ou-game: cinematic %s scene: frame %d look at Lara %.0f %.0f %.0f: fog %.0f..%.0f colour %.3f %.3f %.3f, far %.0f%s\n",
                             name.c_str(), player.frame(), playerPosition.x, playerPosition.y, playerPosition.z, fogSet.nearZ, fogSet.farZ,
                             fogSet.color[0], fogSet.color[1], fogSet.color[2], farZ,
                             fogSet.nearZ == v.fogSet.nearZ && fogSet.farZ == v.fogSet.farZ && std::equal(fogSet.color, fogSet.color + 3, v.fogSet.color)
                                 ? " (the start's)" : " (differs from the start's)");
            }
        }
        cam.farZ = farZ;
        // The world's animated objects (tru.exe's game loop keeps animating every instance under a stream, 0x5DFBE0 GAMELOOP_Process): the
        // actors' level copies and hidden objects stay as syncHiddenObjects left them.
        if (v.poseWorld) {
            const auto posedObjects = v.poseWorld(cam, [&](int32_t uid) {
                const auto* o = v.world.script().find(uid);
                return actorIntros.contains(uid) || (o && o->hidden);
            });
            if (sceneLog)
                for (const int32_t uid : posedObjects)
                    if (sceneLog->posed.insert(uid).second) {
                        const auto it = std::ranges::find(sceneLog->objects, uid, &SceneLog::Object::uid);
                        std::fprintf(stderr, "ou-game: cinematic %s scene: frame %d level object %d %s posed from the world\n", name.c_str(),
                                     player.frame(), uid, it != sceneLog->objects.end() ? it->object.c_str() : "");
                    }
        }
        if (v.mixer) v.mixer->setListener({pose.position, pose.forward, pose.up});
        if (v.fx) {
            for (int i = 0; i < ticks; ++i) v.fx->tick(pose.position);
            // OU_CINE_FX_STATS=F1,F2,...: the live effects at those stream frames (fx::System::inventory, as play's OU_FX_STATS), logging only.
            if (static const char* fxStats = std::getenv("OU_CINE_FX_STATS"); fxStats)
                for (const char* p = fxStats; *p;) {
                    char* end = nullptr;
                    const long f = std::strtol(p, &end, 10);
                    if (end == p) break;
                    if (f == player.frame()) {
                        std::fprintf(stderr, "ou-game: cinematic %s fx stats frame %ld camera %.0f,%.0f,%.0f\n%s", name.c_str(), f, pose.position.x,
                                     pose.position.y, pose.position.z, v.fx->inventory().c_str());
                        // OU_CINE_FX_SPRITES=DIR: also this frame's drawn particles to DIR/sprites-F.txt (fx::System::spriteDumpPath)
                        if (const char* dir = std::getenv("OU_CINE_FX_SPRITES")) v.fx->spriteDumpPath = std::string(dir) + "/sprites-" + std::to_string(f) + ".txt";
                    }
                    p = *end == ',' ? end + 1 : end;
                }
        }
        // The frame's screen filters, as 0x5D9F90 GAMELOOP_FillMainScene builds them under a stream as in play: the unit's own (0x5C7CA0
        // Unit_BlendNeighbourLooks -> 0x5C78A0 Unit_ApplyOwnScreenFilter every drawn frame, at the unit weight below: its Finish bloom / matrix as play draws it
        // [O static, the same call adds the fog block Wine read in 080]; up to 0.71 only its fog reached cutscenes: 080 frame 100 drew 3.6 luma
        // darker than play at the same camera), then the running effects' (0x548CF0 FX_DrawEffects -> 0x5469A0 FX_DrawScreenFilter: the fires'
        // filters in 160_man_shot), all through the five-entry queue (fx::System::screenFilter), the effects' fog blocks into the frame's fog;
        // then the DOF filter straight to the device after the queue's flush (camera flag bit 6, 0x4547D0 Cinematic_ApplyDofFilter, vfunc 0x5C):
        // globalaniminfo's filter with the camera's depthOfField. That filter has its ColorDOF block off (+0x130E colorDofEnabled 0), so the
        // original draws nothing; Enhanced turns it on (without its scene matrix) to show the cameras' focus. With effects off (no v.fx) the
        // effects add nothing.
        // The unit's own at 0xAE3C94 g_ScreenFilterUnitWeight (0x5C78A0 multiplies it in): the stream's start records set it 0 (command 0x34,
        // CINEMATICS.md "Stream effect events"), so under a stream with effects the player's filter its start records begin stands in for it.
        const float ownWeight = v.fx ? v.fx->unitFilterWeight() : 1.0f;
        fx::FogSum fogSum;
        if (v.fog && v.unitFilter) fogSum.add(*v.unitFilter, ownWeight);
        std::optional<fx::FilterResource> dofRes;
        if (v.depthOfField && pose.dof && settings.dofFilter) {
            auto& res = dofRes.emplace(*settings.dofFilter);
            const auto d = cine::depthOfField(pose.focus, pose.fStop, pose.focalLength);
            res.blur = d.blur, res.dofNear = d.near, res.dofFar = d.far, res.dofCurve = d.curve;
            res.colorDof = true, res.matrix1 = false;
        }
        const std::pair<const fx::FilterResource*, float> ownFilter{v.unitFilter, ownWeight}, dofFilter{dofRes ? &*dofRes : nullptr, 1.0f};
        const auto ownSpan = std::span(&ownFilter, v.unitFilter ? 1 : 0), dofSpan = std::span(&dofFilter, dofRes ? 1 : 0);
        if (v.fx) {
            const glm::mat4 filterViewProj = cam.projection(hgt > 0 ? float(w) / float(hgt) : 1.0f) * cam.view();
            v.fx->screenFilter(cam.position, playerPosition, filter, &filterViewProj, [&](const glm::vec3& p) { // as play (main.cpp EffectsView::frame)
                const glm::vec3 d = p - cam.position;
                const float len = glm::length(d);
                return len < 1 || !v.world.collision().raycast(cam.position, d / len, len - 1.0f).has_value();
            }, ownSpan, v.fog ? &fogSum : nullptr, dofSpan);
        } else
            fx::System().screenFilter(pose.position, pose.position, filter, nullptr, {}, ownSpan, nullptr, dofSpan);
        render::ScreenFilter* screenFilter = filter.active() || !filter.overlays.empty() ? &filter : nullptr;

        ui::Canvas canvas(w, hgt, v.art);
        loadingSeconds += dt;
        render::RgbaImage loadingImage;
        if (loadingUp && !(loadingUp = v.loadingScreen(canvas, loadingSeconds, loadingImage))) // test game_cine_chapter_loading_screen
            std::fprintf(stderr, "ou-game: cinematic %s: chapter loading screen faded out at frame %d (%.2f s)\n", name.c_str(), player.frame(), loadingSeconds);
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
            for (size_t k = 0; k < streamFx.events.size(); ++k) // the script calls still ahead
                if (const auto& e = streamFx.events[k]; e.effect() && !e.variant() && e.cmd.type == 0x33 && e.frame >= player.frame())
                    pendingEventFrames.emplace_back(e.frame, e.cmd.a1);
            inspect.draw(player, posedLights, ticker, pendingEventFrames, overlay, inspectLines);
        }
        render::FrameOptions fo = v.frame;
        if (v.worldFrame) v.worldFrame(cam, simulation.alpha(), fo); // the water, its waves and the clocks, as in play
        if (v.hair && !hairPalette.empty()) { // Lara's strand hair on the stream's pose; play's resets plus the stream's cuts
            hair::Inputs in{.palette = hairPalette, .toWorld = hairToWorld, .cineFrame = player.decodedFrame(),
                            .cineCut = laraTrack ? player.clothResetFrame() : -1, .head = hairHead};
            fo.hair = v.hair(in, fo);
        }
        fo.overlay = overlay;
        fo.debugLines = inspectLines;
        fo.ui = canvas.vertices;
        if (v.art) fo.uiImages[0] = {v.art->rgba, v.art->width, v.art->height, v.art->version};
        if (loadingUp) fo.uiImages[1] = loadingImage;
        // The scene starts from the camera's unit (0x5D9F90 GAMELOOP_FillMainScene -> 0x5CC6A0 from 0x5D4480 Camera_GetCurrentUnit): the handler's
        // +0xE0, written (0x455D71) only while the active camera's channel 10 has bit 3; with none, the stream's unit stands in for the player's.
        if (!h.cameras.empty() && (int(std::lround(player.raw(h.cameras[player.activeCameraIndex()] + 10))) & 8) != 0)
            if (const auto p = cameraProbeUnit(v.world, pose.position)) heldCameraUnit = v.world.units()[*p].data.name;
        const std::string& clipStart = heldCameraUnit.empty() || std::none_of(v.world.units().begin(), v.world.units().end(),
                                                                                [&](const auto& u) { return u.data.name == heldCameraUnit; })
                                           ? streamUnit
                                           : heldCameraUnit;
        const auto clips = unitClips(v.world, v.unitMeshes, sc.meshes, clipStart, cam, hgt > 0 ? float(w) / float(hgt) : 1.0f);
        if (sceneLog) { // OU_CINE_SCENE_LOG: the shot's camera unit and portal clips, and the world's changes to level objects
            const auto& wu = v.world.units();
            std::vector<std::string> states;
            for (const auto& c : clips)
                states.push_back(render::clipHidden(c) ? "hidden"
                                 : c.rect[0] <= -1 && c.rect[1] <= -1 && c.rect[2] >= 1 && c.rect[3] >= 1 ? "whole" : "through a portal");
            if (clipStart != sceneLog->cameraUnit || states != sceneLog->clipStates) {
                std::string line;
                for (size_t k = 0; k < states.size() && k < wu.size(); ++k) line += " " + wu[k].data.name + ":" + states[k];
                std::fprintf(stderr, "ou-game: cinematic %s scene: frame %d camera %.0f %.0f %.0f, clips from %s (%s):%s\n", name.c_str(),
                             player.frame(), pose.position.x, pose.position.y, pose.position.z, clipStart.c_str(),
                             &clipStart == &heldCameraUnit ? "tru.exe's camera unit" : "the stream's unit: no camera unit yet", line.c_str());
                sceneLog->cameraUnit = clipStart, sceneLog->clipStates = std::move(states);
            }
            for (const auto& o : sceneLog->objects) { // logged when the world's state differs from what the cutscene draws, from the first frame on
                const auto* so = v.world.script().find(o.uid);
                const bool world = (!o.dormant || v.world.introduced(o.uid)) && !(so && so->hidden); // as StreamedScene::build leaves them out
                const bool drawn = o.inScene && !sceneLog->collapsed.contains(o.uid) && !actorIntros.contains(o.uid);
                bool& last = sceneLog->worldDrawn.try_emplace(o.uid, drawn).first->second;
                if (last == world) continue;
                last = world;
                if (drawn != world && !actorIntros.contains(o.uid))
                    std::fprintf(stderr, "ou-game: cinematic %s scene: frame %d level object %d %s (unit %s) %s by the world; the cutscene %s it\n",
                                 name.c_str(), player.frame(), o.uid, o.object.c_str(), o.unit < wu.size() ? wu[o.unit].data.name.c_str() : "?",
                                 world ? "shown / introduced" : "hidden", drawn ? "still draws" : "does not draw");
            }
            if (const auto& s = v.world.script().weather(); std::pair{s.snow, s.rain} != sceneLog->weather) {
                sceneLog->weather = {s.snow, s.rain};
                std::fprintf(stderr, "ou-game: cinematic %s scene: frame %d script weather snow %d%% rain %d%%\n",
                             name.c_str(), player.frame(), s.snow, s.rain);
            }
        }
        fo.unitClips = clips;
        fo.dynamicLights = posedLights;
        // The light probes x the rig's var colour (cine::Player::probeColour; 0.27 in 080_tha_yacht), on top of the time of day's scale.
        render::Sky probeSky = fo.sky ? *fo.sky : render::Sky{};
        if (const glm::vec3 probe = player.probeColour(); probe != glm::vec3(1.0f)) {
            for (int c = 0; c < 3; ++c) probeSky.probes[c] *= probe[c];
            fo.sky = &probeSky;
        }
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
                fo.monitorView.camera.farZ = farZ;
            }
        }
        if (mirrorPlane && pointsInView(mirrorPlane->corners, viewProj)) {
            fo.monitorView.mode = render::MonitorView::Mode::Mirror;
            fo.monitorView.mirrorPlane = mirrorPlane->plane;
            fo.monitorView.mirrorPoint = mirrorPlane->point;
            fo.monitorView.mirrorOpacity = cine::mirrorOpacity(*mirrorPlane, laraBone1, mirror->maxOpacity, mirror->fadeNearDistance, mirror->fadeFarDistance);
        }
        if (v.fade) fo.screenFade = v.fade(v.tickWorld ? 0.0 : step); // the world's ticks step the wipe
        if (v.drawFx) v.drawFx(cam, hgt > 0 ? float(w) / float(hgt) : 1.0f, fo);
        render::Fog fog;
        if (v.fog) {
            fx::FogSum& sum = fogSum; // the unit's own and the queued effect filters' fog blocks (above), then the DOF filter's
            if (pose.dof && settings.dofFilter) sum.add(*settings.dofFilter, 1.0f);
            fog = sum.resolve(fogSet);
            for (int k = 0; k < 3; ++k) fog.color[k] *= v.fogTint[k];
            fo.fog = &fog;
        }
        if (frameDump) { // the frame's clocks, water, upscaler, near plane, screen filter bloom and material quads (tests game_cine_water_clock,
                         // game_cine_frame_settings, game_cine_screen_overlays)
            nlohmann::json overlays = nlohmann::json::array();
            if (fo.screenFilter)
                for (const auto& o : fo.screenFilter->overlays)
                    overlays.push_back({{"kind", int(o.kind)}, {"texture", o.texture}, {"alpha", o.colour[3]}});
            frameDump->record(player, dumpActors, hgt > 0 ? float(w) / float(hgt) : 1.0f, sentEventIds,
                              {{"render_clock", fo.time}, {"water_clock", fo.oceanTime}, {"water_volumes", fo.waterVolumes.size()},
                               {"water_quality", fo.water == render::WaterQuality::Enhanced ? "enhanced" : "original"},
                               {"upscaler", fo.upscaler == render::Upscaler::Fsr ? "fsr" : "off"}, {"camera_near", cam.nearZ},
                               {"screen_filter_bloom", fo.screenFilter ? fo.screenFilter->amountC : 0.0f},
                               {"screen_overlays", std::move(overlays)}});
        }
        sentEventIds.clear();
        lap(4);
        v.renderer.drawFrame(cam, {w, hgt}, fo);
        lap(5);
        ++r.frames;
        const bool spreadShot = v.shots > 0 && shot < v.shots && (!more || player.frame() >= shot * (totalFrames - 1) / std::max(1, v.shots - 1));
        bool listedShot = false; // --cine-frames: the first drawn frame at or past each listed one
        for (; nextShotFrame < v.shotFrames.size() && player.frame() >= v.shotFrames[nextShotFrame]; ++nextShotFrame) listedShot = true;
        if (v.shot && (spreadShot || listedShot)) {
            v.shot(player.frame(), v.renderer.readBackbuffer({w, hgt}));
            if (spreadShot) ++shot;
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
    // A skipped stream still ends in the state its script calls leave [I: 0x57FFE0 releases it without them]; then the release's records. A stopped one
    // gets none of its later script calls [O Wine: 340_hel_endgame stopped at frame 1350 never sends its frame-1355 event 23].
    if (!replaced) runStreamEvents(0, streamFxFrame, FLT_MAX, true);
    runStreamEvents(2, 0, 0);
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
        if (a.fx) v.fx->moveOwner(a.fxOwner, a.fxHome - a.fxAt);
    if (v.mixer) {
        if (voice) v.mixer->stop(voice, 0.3f);
        if (paused) v.mixer->setWorldPaused(false); // closed while paused
    }
    std::fprintf(stderr, "ou-game: cinematic %s: %d frames to frame %d%s\n", name.c_str(), r.frames, player.frame(),
                 r.skipped ? " (skipped)" : r.quit ? " (closed)" : replaced ? " (stopped for another stream)" : "");
    return r;
}

std::vector<render::UnitClip> unitClips(const game::World& world, std::span<const std::pair<uint32_t, uint32_t>> unitMeshes,
                                        std::span<const scene::MeshData> meshes, const std::string& cameraUnit,
                                        const render::Camera& camera, float aspect) {
    const auto& units = world.units();
    if (unitMeshes.size() != units.size()) return {};
    std::vector<render::PortalUnit> pu(units.size());
    size_t cam = units.size(), current = units.size();
    for (size_t i = 0; i < units.size(); ++i) {
        pu[i].firstMesh = unitMeshes[i].first, pu[i].meshCount = unitMeshes[i].second;
        if (units[i].data.name == cameraUnit) cam = i;
        if (&units[i] == &world.currentUnit()) current = i;
        for (uint32_t m = pu[i].firstMesh; m < pu[i].firstMesh + pu[i].meshCount && m < meshes.size(); ++m)
            if (!meshes[m].submeshes.empty() && meshes[m].submeshes[0].exterior) pu[i].exteriorMeshes.push_back(m);
        for (const auto& p : units[i].data.portals)
            for (size_t j = 0; j < units.size(); ++j) {
                if (units[j].data.name != p.toUnit) continue;
                render::PortalUnit::Link l{j, {}, glm::vec3(p.normal[0], p.normal[1], p.normal[2])};
                for (int k = 0; k < 4; ++k) l.quad[k] = glm::vec3(p.quad[k][0], p.quad[k][1], p.quad[k][2]) + units[i].offset;
                pu[i].links.push_back(l);
            }
    }
    return render::portalClips(pu, cam, current, camera, aspect);
}

} // namespace ou::app
