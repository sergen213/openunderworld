// Unit streaming (portal neighbours relocated into one world frame), portal crossing, checkpoints,
// respawn and the state hooks saves use. Evidence: docs/formats/LEVELS.md "Streaming", docs/SAVES.md.
#include "game/Game.hpp"

#include "cdc/Cdc.hpp"
#include "cine/Cine.hpp"
#include "script/Script.hpp"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <future>
#include <initializer_list>
#include <mutex>
#include <span>
#include <stdexcept>
#include <thread>

namespace ou::game {

namespace {
constexpr float kPi = 3.14159265f;
// [I] The game crosses portals when the instance's collision hits the unit's signal faces (0x5D2CA0 Stream_HandleSignalHit ->
// 0x5D2AA0 Stream_HitPortal); we test Lara's path at mid-body height against the portal quad's plane and bounds.
constexpr float kPortalProbeHeight = 250.0f, kPortalMargin = 50.0f;
// Checkpoints activate by script (checkpointbase 3 -> tru.exe message 0x196 / 1, World::touchCheckpoints). [I] Beside
// that, touching one activates it: feet within this cylinder around the checkpoint intro.
constexpr float kCheckpointRadius = 250.0f, kCheckpointHeight = 400.0f;

vec3 v3(const float* f) { return {f[0], f[1], f[2]}; }

// Does intro script type `id` derive from native "uberobjectbase"? Types live in the unit or the object's DRM
// (`objectDrm`, null when missing).
// [O] the movable grapple targets (levers, shiva arms, the grapple block, the snake head) and the swivelling grapple
// handles (`sa_ei_grapple_wall*`, below) are script type 3565's subclasses under uberobjectbase; the fixed anchors
// derive from type 3941.
bool uberScript(const cdc::Drm& unit, const cdc::Drm* objectDrm, uint32_t id) {
    for (int depth = 0; id && depth < 16; ++depth) {
        bool found = false;
        for (const cdc::Drm* d : std::initializer_list<const cdc::Drm*>{&unit, objectDrm}) {
            if (!d) continue;
            for (uint32_t i = 0; i < d->sections.size() && !found; ++i)
                if (d->sections[i].type == cdc::SectionType::Script && d->sections[i].id == id) {
                    script::ScriptType t;
                    try { t = script::parseScriptType(*d, i); } catch (const cdc::FormatError&) { return false; }
                    if (t.nativeName == "uberobjectbase") return true;
                    id = t.superId, found = true;
                }
            if (found) break;
        }
        if (!found) return false;
    }
    return false;
}

// Does pc-w\music\<name>\<name>.mus exist? Cached: the same names recur in every unit of a chapter.
// ponytail: process-wide caches keyed by name, not per bigfile (one install per process); one lock for both, held
// over the read (the background streamer and the main thread load units).
std::mutex cacheMutex;
bool isMusic(const cdc::BigfileSet& bigfile, const std::string& name) {
    const std::lock_guard lock(cacheMutex);
    static std::map<std::string, bool> cache;
    const auto it = cache.find(name);
    if (it != cache.end()) return it->second;
    return cache[name] = bigfile.read("pc-w\\music\\" + name + "\\" + name + ".mus").has_value();
}

// Bend data of object `name` (nullptr: none). Cached as isMusic.
std::shared_ptr<const BendType> bendType(const cdc::BigfileSet& bigfile, const std::string& name) {
    const std::lock_guard lock(cacheMutex);
    static std::map<std::string, std::shared_ptr<const BendType>> cache;
    if (const auto it = cache.find(name); it != cache.end()) return it->second;
    std::shared_ptr<const BendType> t;
    try {
        if (const auto drm = bigfile.objectDrm(name)) t = loadBendType(*drm);
    } catch (const cdc::FormatError&) {}
    return cache[name] = t;
}

// Grapple point of object `name`: the first model feature with mask bit physics::kFeatureGrapple (tru.exe's grapple
// candidates are these features, 0x7131A0 Grapple_SelectTarget -> 0x6ECCA0 Grapple_IsValidTarget; docs/GAMEPLAY.md "Grapple"), in the object's model space.
// `drm` is kept for objects that have one (their script types). Cached as isMusic.
struct GrappleObject {
    std::shared_ptr<const cdc::Drm> drm;
    vec3 point{0};
    int model = 0;
    bool pullable = false; // an uber object whose state machine watches a joint (trigger 14 / 15), or a class-34 rigid body
    bool anchor = false;   // an uber object that watches none: something to swing on
};
std::map<std::string, int> objectClasses; // physClass by object name, filled by grappleObject (under cacheMutex)
std::shared_ptr<const GrappleObject> grappleObject(const cdc::BigfileSet& bigfile, const std::string& name) {
    const std::lock_guard lock(cacheMutex);
    static std::map<std::string, std::shared_ptr<const GrappleObject>> cache;
    if (const auto it = cache.find(name); it != cache.end()) return it->second;
    std::shared_ptr<GrappleObject> g;
    try {
        if (auto drm = bigfile.objectDrm(name)) {
            const size_t models = formats::objectRenderModels(*drm).size();
            objectClasses[name] = physics::loadObjectPhysics(*drm, 0).physClass;
            for (uint32_t m = 0; m < models && !g; ++m) {
                const physics::ObjectPhysics p = physics::loadObjectPhysics(*drm, m);
                for (const auto& f : p.features) {
                    if (!(f.mask & physics::kFeatureGrapple)) continue;
                    g = std::make_shared<GrappleObject>();
                    const glm::mat4 seg = size_t(f.segment) < p.segments.size() ? p.segments[size_t(f.segment)] : glm::mat4(1);
                    g->point = vec3(seg * glm::vec4(f.pos, 1)), g->model = int(m);
                    g->pullable = p.physClass == physics::kClassRigidBody;
                    break;
                }
            }
            if (g) {
                std::optional<formats::UberObjectData> uber;
                try { uber = formats::loadUberObject(*drm); } catch (const cdc::FormatError&) {}
                if (uber) {
                    g->anchor = std::ranges::none_of(uber->sections, [](const auto& s) {
                        return std::ranges::any_of(s.transitions, [](const auto& t) { return t.trigger == 14 || t.trigger == 15; });
                    });
                    g->pullable = !g->anchor;
                }
                g->drm = std::move(drm);
            }
        }
    } catch (const cdc::FormatError&) { g.reset(); }
    return cache[name] = g;
}
// Is object `name` a class-30 breakable (game/Breakables.hpp)? After grappleObject(name).
bool breakableObject(const std::string& name) {
    const std::lock_guard lock(cacheMutex);
    const auto it = objectClasses.find(name);
    return it != objectClasses.end() && it->second == kClassBreakable;
}
std::optional<vec3> portalOffset(const UnitData& unit, const std::string& from, std::span<const formats::Portal> portals, vec3 offset);
} // namespace

// One worker thread running a UnitLoader for queued unit names, FIFO; at most kMaxQueued wait (more are loaded by take
// on the calling thread). Results are handed out once.
class UnitStreamer {
public:
    static constexpr size_t kMaxQueued = 8;
    explicit UnitStreamer(UnitLoader loader) : loader_(std::move(loader)), worker_([this] { run(); }) {}
    ~UnitStreamer() {
        { const std::lock_guard lock(m_); stop_ = true; }
        cv_.notify_one();
        worker_.join();
    }
    // Keep at most one speculative load. Only the main thread chooses it.
    // A real request for that unit takes over the same future, even mid-decode.
    void anticipate(const std::vector<LoadedUnit>& units, size_t current, vec3 pos) {
        const std::string* next = nullptr;
        const LoadedUnit* source = nullptr;
        std::pair<bool, float> best{};
        for (size_t i = 0; i < units.size(); ++i) {
            if (i == current) continue;
            const vec3 local = pos - units[i].offset;
            for (const auto& p : units[i].data.portals) {
                if (std::ranges::any_of(units, [&](const auto& u) { return u.data.name == p.toUnit; })) continue;
                const auto lo = v3(p.min), hi = v3(p.max);
                float distance = glm::distance(local, glm::clamp(local, glm::min(lo, hi), glm::max(lo, hi)));
                if (p.toUnit == preview_) distance -= kPortalMargin;
                // Just across a threshold the closest exit usually leads back to a room we just unloaded.
                const std::pair rank{units[i].data.name == previous_, distance};
                if (!next || rank < best) next = &p.toUnit, source = &units[i], best = rank;
            }
        }
        if (!next || *next == preview_) return;
        if (!preview_.empty()) {
            if (!ready(preview_)) return;
            cancel(preview_);
        }
        request(*next, source);
        preview_ = *next;
    }
    void discardPreview(std::string previous = {}) {
        previous_ = std::move(previous);
        if (!preview_.empty()) cancel(std::exchange(preview_, {}));
    }
    void request(const std::string& name, const LoadedUnit* from = nullptr) {
        if (name == preview_) preview_.clear();
        const std::lock_guard lock(m_);
        if (results_.contains(name) || queue_.size() >= kMaxQueued) return;
        auto& job = queue_.emplace_back();
        job.name = name;
        if (from) {
            job.from = from->data.name;
            job.portals = from->data.portals;
            job.offset = from->offset;
        }
        results_[name] = job.result.get_future();
        cv_.notify_one();
    }
    void cancel(const std::string& name) { // a load already running finishes unseen
        const std::lock_guard lock(m_);
        results_.erase(name);
        std::erase_if(queue_, [&](const auto& j) { return j.name == name; });
    }
    bool ready(const std::string& name) { // take would not wait (also: never queued, take loads it itself)
        const std::lock_guard lock(m_);
        const auto it = results_.find(name);
        return it == results_.end() || it->second.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }
    UnitData take(const std::string& name) { // waits; rethrows what the loader threw
        std::future<UnitData> f;
        {
            const std::lock_guard lock(m_);
            const auto it = results_.find(name);
            if (it == results_.end()) return loader_(name); // never queued (the queue was full)
            f = std::move(it->second);
            results_.erase(it);
        }
        return f.get();
    }

private:
    struct Job {
        std::string name, from;
        std::vector<formats::Portal> portals;
        vec3 offset{0};
        std::promise<UnitData> result;
    };
    void run() {
        for (;;) {
            Job job;
            {
                std::unique_lock lock(m_);
                cv_.wait(lock, [&] { return stop_ || !queue_.empty(); });
                if (stop_) return;
                job = std::move(queue_.front());
                queue_.pop_front();
            }
            try {
                auto unit = loader_(job.name);
                if (const auto offset = portalOffset(unit, job.from, job.portals, job.offset))
                    unit.terrain = physics::Scene::prepareTerrain(unit.col, *offset);
                job.result.set_value(std::move(unit));
            } catch (...) {
                job.result.set_exception(std::current_exception());
            }
        }
    }
    UnitLoader loader_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<Job> queue_;
    std::map<std::string, std::future<UnitData>> results_;
    std::string preview_, previous_;
    bool stop_ = false;
    std::thread worker_; // last: starts after the members it uses
};

// tru.exe 0x5D13E0 STREAM_HookUnitPortalsBySignal: (1) a portal P of the new unit to `from` and the portal Q of `from` whose signal is P.toSignal,
// else (2) a portal Q of `from` to the new unit and the new unit's portal P whose signal is Q.toSignal; offset =
// Q.min - P.min (the first match; 0x5D10D0 STREAM_RelocateUnit_5D10D0 relocates). Neither step checks the other portal's target [O]: it is what
// pairs l2_cliffhall_b and l2_hubhall, whose portals to each other name signals of portals to l2_junglehub (LEVELS.md
// "Streaming").
namespace {
std::optional<vec3> portalOffset(const UnitData& unit, const std::string& from, std::span<const formats::Portal> portals, vec3 offset) {
    for (const auto& p : unit.portals)
        if (p.toUnit == from)
            for (const auto& q : portals)
                if (q.signal == p.toSignal) return offset + v3(q.min) - v3(p.min);
    for (const auto& q : portals)
        if (q.toUnit == unit.name)
            for (const auto& p : unit.portals)
                if (p.signal == q.toSignal) return offset + v3(q.min) - v3(p.min);
    return std::nullopt;
}
} // namespace

std::optional<vec3> relocation(const UnitData& unit, const LoadedUnit& from) {
    return portalOffset(unit, from.data.name, from.data.portals, from.offset);
}

float portalBlendWeight(const formats::Portal& p, vec3 offset, vec3 pos) {
    const float r = p.radius;
    if (r <= 0) return 0;
    for (int i = 0; i < 3; ++i)
        if (!(p.min[i] + offset[i] - r < pos[i] && pos[i] < p.max[i] + offset[i] + r)) return 0;
    const vec3 n = v3(p.normal);
    vec3 q[4];
    for (int c = 0; c < 4; ++c) q[c] = v3(p.quad[c]) + offset;
    const vec3 on = pos - (glm::dot(n, pos) - glm::dot(n, q[0])) * n; // 0x49F290 Plane_ProjectPoint: the plane point under pos
    float d = glm::distance(pos, on);
    if (d >= r) return 0;
    // 0x5C7690 Portal_PointInQuadDistance (the quad as two triangles, the normal's largest axis dropped); outside: the nearest edge (0x4A03B0 Segment_DistanceToPoint).
    const vec3 a = glm::abs(n);
    const int u = a.x > a.y && a.x > a.z ? 1 : 0, v = a.z >= a.x && a.z >= a.y ? 1 : 2;
    const auto cross = [&](vec3 o, vec3 b, vec3 c) { return (b[u] - o[u]) * (c[v] - o[v]) - (b[v] - o[v]) * (c[u] - o[u]); };
    const auto inTriangle = [&](vec3 x, vec3 y, vec3 z) {
        const float s0 = cross(x, y, on), s1 = cross(y, z, on), s2 = cross(z, x, on);
        return (s0 >= 0 && s1 >= 0 && s2 >= 0) || (s0 <= 0 && s1 <= 0 && s2 <= 0);
    };
    if (!inTriangle(q[0], q[1], q[2]) && !inTriangle(q[0], q[2], q[3])) {
        d = r + 1;
        for (int c = 0; c < 4; ++c) {
            const vec3 e = q[(c + 1) % 4] - q[c];
            const float len2 = glm::dot(e, e), t = len2 > 0 ? std::clamp(glm::dot(pos - q[c], e) / len2, 0.0f, 1.0f) : 0.0f;
            d = std::min(d, glm::distance(pos, q[c] + t * e));
        }
    }
    return d < r ? (r - d) / r : 0.0f;
}

void blendUnitLook(scene::Environment& out, const scene::Environment& own,
                   std::span<const std::pair<const scene::Environment*, float>> others) {
    const auto fields = [](scene::Environment& e, const scene::Environment& s, auto&& f) {
        f(e.fogColor, s.fogColor, 3), f(&e.fogNear, &s.fogNear, 1), f(&e.fogFar, &s.fogFar, 1);
        f(e.waterFogColor, s.waterFogColor, 3), f(&e.waterFogNear, &s.waterFogNear, 1), f(&e.waterFogFar, &s.waterFogFar, 1);
        f(&e.farPlane, &s.farPlane, 1), f(e.ambient, s.ambient, 3), f(e.pssmSplits, s.pssmSplits, 4);
    };
    out.valid = own.valid;
    fields(out, own, [](float* d, const float* s, int n) { std::copy(s, s + n, d); });
    float sum = 1;
    for (const auto& [o, w] : others) {
        if (!o || !o->valid || !(w > 0)) continue;
        sum += w;
        fields(out, *o, [w](float* d, const float* s, int n) { for (int k = 0; k < n; ++k) d[k] += w * s[k]; });
    }
    fields(out, own, [sum](float* d, const float*, int n) { for (int k = 0; k < n; ++k) d[k] /= sum; });
}

void unitLook(const World& w, const std::function<const scene::Environment*(const std::string&)>& environment,
              scene::Environment& out, std::optional<vec3> at) {
    const LoadedUnit& cur = w.currentUnit();
    const scene::Environment* own = environment(cur.data.name);
    if (!own) return void(out.valid = false);
    std::pair<const scene::Environment*, float> others[16];
    size_t n = 0;
    const vec3 blendPoint = at.value_or(w.player().state().pos);
    for (const auto& p : cur.data.portals) {
        if (n == std::size(others)) break;
        const float k = portalBlendWeight(p, cur.offset, blendPoint);
        if (k <= 0) continue;
        const bool loaded = std::any_of(w.units().begin(), w.units().end(), [&](const LoadedUnit& u) { return u.data.name == p.toUnit; });
        if (loaded) others[n++] = {environment(p.toUnit), k};
    }
    blendUnitLook(out, *own, std::span(others, n));
}

UnitData loadUnitData(const cdc::BigfileSet& bigfile, const std::string& name) {
    const std::string path = "pc-w\\" + name + ".drm";
    auto bytes = bigfile.read(path);
    if (!bytes) throw cdc::FormatError(path + " not in bigfile");
    auto drm = std::make_shared<const cdc::Drm>(cdc::parseDrm(std::move(*bytes)));
    UnitData u;
    u.name = name;
    u.col = collision::loadLevelCollision(*drm);
    const auto water = findWater(bigfile, *drm);
    u.col.markup.insert(u.col.markup.end(), water.begin(), water.end());
    auto unit = formats::parseUnit(*drm);
    u.portals = std::move(unit.portals);
    u.flashlightSpot = unit.flashlightSpot;
    u.cameraSplines = std::move(unit.cameraSplines);
    u.wind = std::move(unit.wind);
    u.rainMap = std::move(unit.rainMap);
    u.levelFlags = unit.flags;
    u.terrainGroupOf = std::move(unit.terrainGroupOf);
    // 0x5D40C0 LEVEL_SpawnPlayerAtCheckpoint resolves a saved UID directly, including the directional checkpoints.
    const auto list = bigfile.read("\\tr8\\pc-w\\objectlist.txt");
    const auto names = list ? formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()})
                            : std::map<uint16_t, std::string>{};
    // tru.exe 0x5DE2B0 LEVEL_SelectPlayerOutfit: the level loads Lara as the object named by its settings DTP (GAMEPLAY.md "Outfits").
    if (const auto p = names.find(unit.playerObjectId); unit.playerObjectId && p != names.end()) u.playerObject = p->second;
    if (const auto p = names.find(unit.weatherObjectId); unit.weatherObjectId && p != names.end()) u.weatherObject = p->second;
    if (const auto p = names.find(unit.skyObject); unit.skyObject && p != names.end()) u.skyObject = p->second;
    u.skyOffsetZ = unit.skyOffsetZ, u.skyClears = unit.skyClears;
    // The reward table index of a reward intro (treasure, urn, relic): intro data +0x30 rewardIndex [O: every one of the 185 has
    // its own, 1..205, and the table lists it in a treasure or relic group; health packs carry no data]. The born
    // treasure records it through its parent (0x4D3B50 UberAction_BirthObject hands the urn's intro to the birth, message 0x1E8).
    const auto rewardIndex = [&](const formats::Intro& in) -> uint16_t {
        if (!in.data || in.data->section >= drm->sections.size()) return 0;
        const auto& d = drm->sections[in.data->section].data;
        uint32_t v = 0;
        if (size_t(in.data->offset) + 0x34 <= d.size()) std::memcpy(&v, d.data() + in.data->offset + 0x30, 4);
        return v < 2048 ? uint16_t(v) : uint16_t(0);
    };
    // What the reward urns give birth to when they break (formats::birthIntros): a treasure at the urn's marker.
    std::map<int32_t, const formats::Intro*> byUid;
    for (const auto& in : unit.intros) byUid[in.uniqueId] = &in;
    for (auto& b : formats::birthIntros(bigfile, unit, names)) {
        const auto n = names.find(b.intro.objectId);
        const auto parent = byUid.find(b.parent);
        if (const auto k = n != names.end() ? pickupKind(n->second) : std::nullopt; k && parent != byUid.end())
            u.pickups.push_back({b.intro.uniqueId, *k, v3(b.intro.position), b.parent, rewardIndex(*parent->second), n->second, v3(b.intro.rotation)});
        u.births.push_back(std::move(b));
    }
    for (const auto& in : unit.intros) {
        u.markers.push_back({in.uniqueId, in.marker, v3(in.position), v3(in.rotation)});
        const auto n = names.find(in.objectId);
        if (n == names.end()) continue;
        if (formats::isCheckpointIntro(n->second))
            u.checkpoints.push_back({in.uniqueId, v3(in.position), in.rotation[2] - kPi / 2}); // heading as findSpawn
        if (const auto k = pickupKind(n->second)) u.pickups.push_back({in.uniqueId, *k, v3(in.position), 0, rewardIndex(in), n->second, v3(in.rotation)});
        if (ammoWeapon(n->second)) u.weaponPickups.push_back({in.uniqueId, n->second, v3(in.position)});
        if (n->second == "motorcycle") u.vehicles.push_back({in.uniqueId, v3(in.position), in.rotation[2] - kPi / 2});
        if (n->second.starts_with("bend_"))
            if (auto t = bendType(bigfile, n->second))
                u.bends.push_back({in.uniqueId, v3(in.position), v3(in.rotation), std::move(t)});
        if (const auto g = n->second.starts_with("fx_") ? nullptr : grappleObject(bigfile, n->second)) {
            // Pull targets [O data]: their uber state machines react to the pulled joint (a trigger 14 / 15 range watch
            // transition: levers, shiva arms, the snake heads, the grapple block). The class-79 grapple handles
            // (`*_ei_grapple_wall*`, `sa_ei_grapple_mounted`) only swivel on a free hinge (section 0 = model 1 on
            // section 1, +-50 degrees; the naga statue's 0..120): anchors to swing / wall-run on, whatever their script.
            // Objects that are not `*_grapple*` anchors by name (ma_uo_bedroom_door, ms_rb_tomb_gate, the tentacle
            // gears, ...) are pull targets when they watch a joint or are rigid bodies, else anchors.
            const bool named = n->second.find("_grapple") != std::string::npos;
            const bool anchor = g->anchor;
            const GrappleKind k = !named ? (g->pullable ? GrappleKind::Mounted : GrappleKind::Ceiling)
                                  : !anchor && in.scriptId && uberScript(*drm, g->drm.get(), in.scriptId)
                                      ? GrappleKind::Mounted
                                  : n->second.find("wall") != std::string::npos ? GrappleKind::Wall
                                  : n->second.find("post") != std::string::npos ? GrappleKind::Post
                                  : n->second.find("ceiling") != std::string::npos || anchor ? GrappleKind::Ceiling
                                                                                             : GrappleKind::Mounted;
            // The target point: the feature (0x6FF040 Grapple_GetTargetPoint: the instance's origin + its query-0xDB offset). The named
            // anchors keep their intro origin [I: every rope / swing replay was recorded on it; their features lie
            // 118..261 along the anchor's axis, the handles' 214 out on the hinged handle].
            float im[16];
            formats::introMatrix(in, im);
            const vec3 feature = vec3(glm::make_mat4(im) * glm::vec4(g->point, 1));
            const vec3 at = named ? v3(in.position) : feature;
            GrappleTarget t{in.uniqueId, at, k};
            t.model = g->model;
            t.sight = feature; // 0x713090 Targeting_CastSightRay's ray ends at the feature for every target (l4_temple post 4951: 4 under its floor's top at its origin)
            // its intro data's 0x404 block: flag +4, own throw range +8 and longest rope +12 (0x698A70 Grapple_FindTargetDataBlock) [O]
            if (in.data && in.data->section < drm->sections.size()) {
                const auto& d = drm->sections[in.data->section].data;
                uint32_t tag = 0;
                if (const size_t o = in.data->offset; o + 16 <= d.size() && (std::memcpy(&tag, &d[o], 4), tag == 0x404)) {
                    if (d[o + 4]) std::memcpy(&t.range, &d[o + 8], 4), std::memcpy(&t.rope, &d[o + 12], 4);
                    t.pullable = d[o + 5] != 0; // 0x72D720 checks this independently of the range override
                    if (o + 20 <= d.size()) {
                        float scale;
                        std::memcpy(&scale, &d[o + 16], 4);
                        if (std::isfinite(scale) && scale >= 0) t.forceScale = scale;
                    }
                }
            }
            u.grapples.push_back(t);
        }
        if (!n->second.starts_with("fx_") && !formats::dormant(in) && breakableObject(n->second)) {
            float im[16];
            formats::introMatrix(in, im);
            u.breakables.push_back({in.uniqueId, n->second, glm::make_mat4(im)});
        }
        if (!in.scriptId) continue;
        const auto strings = scriptStrings(*drm, in.scriptId);
        std::vector<std::string> starts;
        for (const auto& s : strings)
            if (chapterIndex(s) >= 0) starts.push_back(s);
        if (!starts.empty() && n->second == "cinematic_object") u.chapterLinks[in.uniqueId] = std::move(starts);
        if (n->second == "cinematic_object")
            if (auto c = cine::introCinematic(*drm, in.scriptId); !c.empty()) u.cinematics[in.uniqueId] = std::move(c);
    }
    if (isMusic(bigfile, name + "_mus_01")) u.music = name + "_mus_01";
    u.spawn = findSpawn(bigfile, *drm);
    u.drm = std::move(drm);
    return u;
}

void World::registerCinematicUnits() {
    for (const char* name : {"l1_cine_ship_sinking", "l3_mansion_exterior_afterburn", "l6_ship_natla_room"}) {
        auto u = loader_(name);
        cinematicRefs_.push_back({u.name, u.drm, vec3(0), true}); // resident: their unit scripts wait for a real load
        for (const auto& [uid, stream] : u.cinematics) cinematicEnds_[uid] = {stream, u.chapterLinks[uid]};
    }
}

World::World(UnitLoader loader, const std::string& unit, AnimLibrary anims, std::optional<Spawn> spawn, Tuning tuning)
    : World(collision::CollisionMesh{}, std::move(anims), Spawn{}, tuning) {
    loader_ = std::move(loader);
    script_.setSaveRequest([this](script::EventKind kind, int32_t uid, uint16_t destination) {
        if (kind == script::EventKind::Autosave) {
            saveTarget_ = destination;
            ++autosaveRequests_; // 0x788A70 requests a disk write of the committed buffer
        } else if (const auto* o = script_.find(uid)) {
            pendingCheckpoint_ = CheckpointRef{o->unit, o->uid}; // 0x196 / 1 also refreshes an already active checkpoint
        } else if (script_.unintroduced(uid)) {
            // Birth → Get → Activate can run before the checkpoint joins the object list.
            // The VM has resolved the receiver, so take the unit from its loaded intro.
            for (const auto& u : units_)
                if (std::ranges::any_of(u.data.checkpoints, [uid](const auto& c) { return c.id == uid; })) {
                    pendingCheckpoint_ = CheckpointRef{u.data.name, uid};
                    break;
                }
        }
    });
    registerCinematicUnits();
    startUnit_ = unit;
    startSpawn_ = spawn;
    enterUnit(unit, spawn);
}

void World::setAsyncStreaming(UnitLoader background) {
    joinStreams(true); // the old streamer's queue
    streamer_ = background ? std::make_shared<UnitStreamer>(std::move(background)) : nullptr;
}

LoadedUnit* World::findUnit(const std::string& name) {
    for (auto& u : units_)
        if (u.data.name == name) return &u;
    return nullptr;
}

// A level load with onLoadWait set (ou-game: its loading screen) loads on the streamer's worker thread and calls
// onLoadWait until each load it needs is done, as tru.exe's level loads loop Sleep(5) + MainG2_LoadingFrame (0x5DDDF0:
// one frame, input and the stream queue) until STREAM_PollLoadQueue is idle (0x5DE040 GAMELOOP_LoadLevelAndWait, 0x5DDED0 GAMELOOP_ResetAndLoadLevel).
UnitData World::loadWaiting(const std::string& name) {
    if (!streamer_ || !onLoadWait) return loader_(name);
    // The old level's queued neighbours would run first (one FIFO worker): drop them. A failed load keeps pending_;
    // joinStreams then loads a cancelled name itself (UnitStreamer::take).
    for (const auto& p : pending_)
        if (p.name != name) streamer_->cancel(p.name);
    streamer_->request(name);
    streamer_->discardPreview();
    while (!streamer_->ready(name)) onLoadWait();
    return streamer_->take(name);
}

void World::enterUnit(const std::string& unit, std::optional<Spawn> spawn, int32_t checkpointId, const nlohmann::json* runtime) {
    // The portal graph still decides which rooms are neighbours. Only restore saved offsets, ordering
    // and asynchronous deadlines for rooms actually requested. A slot cannot add arbitrary units.
    std::map<std::string, std::pair<size_t, vec3>> layout;
    std::map<std::string, PendingUnit> waiting;
    if (runtime && runtime->contains("stream")) {
        const auto& frame = runtime->at("stream");
        for (const auto& row : frame.at("loaded")) {
            const auto& v = row.at(1);
            layout.emplace(row.at(0).get<std::string>(), std::pair{layout.size(), vec3{v.at(0).get<float>(), v.at(1).get<float>(), v.at(2).get<float>()}});
        }
        if (frame.contains("pending"))
            for (const auto& row : frame.at("pending"))
                waiting.emplace(row.at(0).get<std::string>(), PendingUnit{row.at(0), row.at(1), row.at(2)});
    }
    const vec3 origin = layout.contains(unit) ? layout.at(unit).second : vec3(0);
    LoadedUnit base{loadWaiting(unit), origin, 0}; // may throw: keep the current stream until it succeeds
    if (!spawn) {
        for (const auto& c : base.data.checkpoints)
            if (c.id == checkpointId) spawn = Spawn{c.pos, c.yaw, true};
        // 0x5D40C0 resolves a stored UID across all intros; 0x698180 copies its transform before birth.
        // A cinematic's end script can save itself, even when its stream tail leaves Lara elsewhere.
        if (!spawn && checkpointId != 0) {
            const auto& markers = base.data.markers;
            const auto intro = std::ranges::find(markers, checkpointId, &UnitData::IntroMarker::uid);
            if (intro != markers.end()) spawn = Spawn{intro->pos, intro->rotation.z - kPi / 2, true};
        }
        if (!spawn) spawn = base.data.spawn;
        if (spawn) spawn->pos += origin;
    }
    if (!spawn) throw cdc::FormatError(unit + ": no intro to spawn at");
    // Level load (also respawns, saves, chapters): Lara becomes the unit's outfit object, or the chosen costume;
    // streaming keeps hers.
    if (!base.data.playerObject.empty()) levelOutfit = base.data.playerObject;
    if (!costume.empty() || !base.data.playerObject.empty()) wear(costume);
    for (const auto& p : pending_) streamer_->cancel(p.name);
    pending_.clear();
    script_.resetWeather(); // tru.exe 0x539A60 Weather_Reset on every level load; the new units' scripts set theirs (a save restores its own)
    // Retire the outgoing reveal before seeding the spawn camera. Even a zero-time update
    // can notify a spline's final key. A save reinstates its own track after the spawn.
    splineCam_.reset();
    blendOut_ = blendDuration_ = 0;
    cameraCut_ = false;
    units_.clear();
    units_.push_back(std::move(base));
    current_ = 0;
    pendingCheckpoint_.reset();
    saveTarget_ = 0;
    playerUnit_.clear(); // a level load: the unit scripts get vt 13 (World::tick)
    bikeEntryDue_ = true; // ... and the chapter's motorcycle is found there (World::bikeEntry, once the scripts follow)
    PlayerState fresh; // the old ledge index means nothing in the new stream
    fresh.buttons.hold(); // a key still down gives no press edge on the first tick
    player_.restore(fresh);
    // These records refer to the old level. In particular a postponed insertion would otherwise fire on this spawn.
    player_.clearUse();
    pendingUse_ = {}, inserting_ = {}, removing_ = {}, uberHandle_ = {};
    inUse_ = engagedUid_ = lastPulled_ = releasingHook_ = 0, pullT_ = 0;
    interactHeld_ = grappleHeld_ = bikeInteractHeld_ = true;
    respawnDue_ = false;
    pickedUp_.clear();
    streamAround(0, true);
    std::vector<PendingUnit> deferred;
    if (!waiting.empty())
        std::erase_if(pending_, [&](const PendingUnit& p) {
            const auto it = waiting.find(p.name);
            if (it == waiting.end() || it->second.due <= ticks_) return false;
            deferred.push_back(it->second);
            return true;
        });
    if (streamer_ && onLoadWait)
        while (!std::ranges::all_of(pending_, [&](const PendingUnit& p) { return streamer_->ready(p.name); })) onLoadWait();
    joinStreams(true); // a level load waits for the neighbours
    pending_ = std::move(deferred);
    if (!layout.empty()) {
        const auto ordinal = [&](const LoadedUnit& u) {
            const auto it = layout.find(u.data.name);
            return it == layout.end() ? layout.size() : it->second.first;
        };
        bool rebuild = !std::ranges::is_sorted(units_, {}, ordinal);
        if (rebuild) std::ranges::stable_sort(units_, {}, ordinal);
        for (size_t i = 0; i < units_.size(); ++i) {
            auto& u = units_[i];
            if (u.data.name == unit) current_ = i;
            if (const auto it = layout.find(u.data.name); it != layout.end() && u.offset != it->second.second)
                u.offset = it->second.second, rebuild = true;
        }
        if (rebuild) unitsChanged(std::nullopt, std::nullopt);
    }
    player_.spawn(spawn->pos, spawn->yaw);
    script_.playerSpawned(); // 0x5D3E7A resets the level frame count on a load
    exteriorOrigin_ = spawn->pos;
    ++levelLoads_; // every instance of the old level is gone (ou-game: the sky dome with them)
    prev_ = player_.state();
    cam_.yaw = spawn->yaw;
    cam_.pitch = CameraState{}.pitch;
    updateCamera({}, 0);
    prevCam_ = cam_;
    water_.reset(); // no stale ripples across a teleport
    air_ = 1.0f, submerged_ = false;
    updatePose(0, true);
}

// tru.exe [O]: DeathState's wipe done -> 0x6F55A0 Player_RequestCheckpointRestore sets game flag 0x80000 -> the game loop (0x5DAB40 GAMELOOP_ProcessModeChange case 6) calls
// "Restore Game" 0x557130 SAVE_RestoreGame: the committed save buffer is copied back over the working one, the script variable
// tables (0x5558A0 SAVE_LoadScriptTables) and the game state (0x556E90 SAVE_RestoreCheckpoint: clock, inventory, outfit, reverb) come back and the level loads
// again, every instance born from its saved block; 0x5D40C0 LEVEL_SpawnPlayerAtCheckpoint puts Lara on the checkpoint's intro and message 0x2A
// (0x700060 Player_ResetHealthFull) gives her full health.
void World::respawn() {
    loadCheckpoint();
    ++respawns_;
}

void World::loadCheckpoint() {
    // The secondary, clips, reserves and the meter stay; the hands are empty (a born player holds nothing).
    const auto holster = [&] {
        CombatState c;
        c.secondary = combat_.secondary, c.adrenaline = combat_.adrenaline, c.rng = combat_.rng;
        c.healthPacksUsed = combat_.healthPacksUsed;
        std::memcpy(c.clip, combat_.clip, sizeof c.clip);
        std::memcpy(c.reserve, combat_.reserve, sizeof c.reserve);
        c.spread = anims_.weapons[0].spreadDeg;
        combat_ = c;
    };
    if (units_.empty()) { // single-mesh world: back to its spawn, nothing to restore
        player_.spawn(startSpawn_->pos, startSpawn_->yaw);
        prev_ = player_.state();
        updatePose(0, true);
        holster();
        enemies_.reset();
    } else {
        const nlohmann::json save = checkpointSave_; // a copy: the restore below must not read what it replaces
        if (save.is_object()) setTicks(save.at("ticks").get<uint64_t>()); // before enterUnit, as a load (save::apply)
        const auto* runtime = save.contains("runtime") ? &save.at("runtime") : nullptr;
        if (checkpoint_) enterUnit(checkpoint_->unit, std::nullopt, checkpoint_->id, runtime);
        else enterUnit(startUnit_, startSpawn_, 0, runtime);
        if (save.is_object()) {
            restoreCheckpointSave(save);
            boatRespawn(); // a driven yacht's deck checkpoint is where the deck is (Boat.cpp)
        } else { // she died within the first tick: nothing was saved yet
            holster();
            enemies_.reset();
        }
    }
    health_.reset(); // tru.exe 0x700060 Player_ResetHealthFull on the born player
    air_ = 1.0f, submerged_ = false;
    pendingCheckpoint_.reset();
}

void World::setCheckpointSave(nlohmann::json j) {
    if (!checkpoint_ && !units_.empty()) {
        // Death before the first checkpoint must return to this save's start, even when the menu reused another World.
        startUnit_ = j.is_object() ? j.value("startUnit", currentUnit().data.name) : currentUnit().data.name;
        startSpawn_.reset();
        if (j.contains("startSpawn")) {
            const auto& p = j.at("startSpawn");
            startSpawn_ = Spawn{{p.at(0), p.at(1), p.at(2)}, p.at(3), p.at(4)};
        }
    }
    checkpointSave_ = std::move(j), pendingCheckpoint_.reset(), respawnDue_ = false;
}

namespace {
using InteractionJson = nlohmann::json;
InteractionJson savedVec(vec3 v) { return {v.x, v.y, v.z}; }
vec3 savedVec(const InteractionJson& a) { return {a.at(0).get<float>(), a.at(1).get<float>(), a.at(2).get<float>()}; }
} // namespace

// A live save can fall on an alignment turn or the slide at the start of a switch animation. The pose and
// accumulated root motion are in the save's unit frame. fixPos is a displacement and must not be relocated.
nlohmann::json Player::serializeUse() const {
    auto j = InteractionJson::object();
    const auto& w = walkUp_;
    if (w.phase) {
        j["pose"] = {savedVec(w.pose.pos), w.pose.yaw, w.pose.range, w.pose.facing};
        j["walk"] = {w.phase, w.dirYaw, w.aimYaw, w.timer, w.entry, w.clip, w.elapsed, w.total, w.clipBase, w.rawYaw,
                     savedVec(w.start), savedVec(w.rawPos), savedVec(w.fixPos), w.fixYaw, w.translates};
    }
    if (settle_.left > 0) j["slide"] = {savedVec(settle_.to), settle_.yaw, settle_.left};
    return j;
}

void Player::restoreUse(const nlohmann::json& j) {
    clearUse();
    if (const auto it = j.find("walk"); it != j.end()) {
        const auto& a = *it;
        const auto& p = j.at("pose");
        WalkUp w;
        w.phase = a.at(0), w.dirYaw = a.at(1), w.aimYaw = a.at(2), w.timer = a.at(3);
        a.at(4).get_to(w.entry);
        w.clip = a.at(5), w.elapsed = a.at(6), w.total = a.at(7), w.clipBase = a.at(8), w.rawYaw = a.at(9);
        w.start = savedVec(a.at(10)), w.rawPos = savedVec(a.at(11)), w.fixPos = savedVec(a.at(12));
        w.fixYaw = a.at(13), w.translates = a.at(14);
        w.pose = {savedVec(p.at(0)), p.at(1), p.at(2), p.at(3)};
        if ((w.phase != 1 && w.phase != 2 && w.phase != 3) || w.entry.size() > 2 ||
            (w.phase == 1 && (w.clip >= w.entry.size() || w.total <= 0)) ||
            (w.phase == 3 && w.total <= 0) || // swimming alignment has no ground entry clip
            std::ranges::any_of(w.entry, [&](const auto& e) { return !anims_.find(e.first); }))
            throw std::runtime_error("bad walk-up entry");
        walkUp_ = std::move(w);
    }
    if (const auto it = j.find("slide"); it != j.end()) settle_ = {savedVec(it->at(0)), it->at(1), it->at(2)};
}

// Preserve the chosen engagement without re-running the scan. The set can change during an insertion. Store
// its authored DRM offset (uber) or set index (ordinary), then the record index, never a process pointer.
nlohmann::json World::serializeInteraction() const {
    auto j = player_.serializeUse();
    // Vehicles see the raw Interact button before World::tick masks it for the on-foot controller.
    j["tracker"] = {interactHeld_, grappleHeld_, inUse_, engagedUid_, lastPulled_, pullT_, bikeInteractHeld_};
    // The portable's hosted clips are loaded lazily. A new process must load the same animations before
    // restoring the controller and its active crossfade, even after the item left Lara's hand.
    const auto& player = player_.state();
    for (const auto& [name, def] : portableDefs_) {
        if (!def) continue;
        const auto active = [&](const auto& entry) {
            if (entry.second == player.clip || entry.second == player.clipMix) return true;
            const auto* clip = anims_.find(entry.second);
            const auto uses = [&](const auto& l) { return l.clip == clip || l.mixClip == clip; };
            return clip && (std::ranges::any_of(anim_.layerStates(), uses) || std::ranges::any_of(flinchAnim_.layerStates(), uses));
        };
        if (std::ranges::any_of(def->hosted, active)) j["hosted"].push_back(name);
    }
    const auto ref = [&](const physics::Engagement* record) -> InteractionJson {
        if (!record) return nullptr;
        for (const auto& [key, set] : uberEngagements_)
            if (set)
                for (size_t i = 0; i < set->records.size(); ++i)
                    if (&set->records[i] == record) return {key.first, true, key.second, i};
        for (const auto& [name, data] : objectPhysics_)
            if (data)
                for (size_t s = 0; s < data->engagements.size(); ++s) {
                    const auto& records = data->engagements[s].records;
                    for (size_t i = 0; i < records.size(); ++i)
                        if (&records[i] == record) return {name, false, s, i};
                }
        throw std::runtime_error("engagement record unavailable for save");
    };
    const auto& p = pendingUse_;
    if (p.uid) j["pending"] = {p.uid, savedVec(p.pos), p.yaw, p.settle, p.section, int(p.what), ref(p.record)};
    const auto event = [&](const char* key, const Inserting& e) {
        const auto& a = e.at;
        if (a.uid) j[key] = {a.uid, a.section, ref(a.record), savedVec(a.origin), savedVec(a.turn[0]),
                             savedVec(a.turn[1]), savedVec(a.turn[2]), e.clip, e.frame};
    };
    event("insert", inserting_);
    event("remove", removing_);
    const auto& h = uberHandle_;
    if (h.uid) j["handle"] = {h.uid, h.section, h.kind, savedVec(h.face), h.hold ? savedVec(*h.hold) : InteractionJson(nullptr),
                               h.gear, h.segment, h.across, h.faceSet, h.faceAt};
    return j;
}

void World::restoreInteraction(const nlohmann::json& j) {
    // enterUnit cleared the preceding player's pending callbacks. Only an exact live load resumes these.
    if (const auto it = j.find("hosted"); it != j.end())
        for (const auto& n : *it) {
            const auto name = n.get<std::string>();
            if (name.empty() || name.find_first_of("/\\") != std::string::npos || !portableDef(name))
                throw std::runtime_error("missing animation host " + name);
        }
    player_.restoreUse(j);
    const auto& t = j.at("tracker");
    interactHeld_ = t.at(0), grappleHeld_ = t.at(1), inUse_ = t.at(2), engagedUid_ = t.at(3), lastPulled_ = t.at(4), pullT_ = t.at(5);
    bikeInteractHeld_ = t.size() > 6 ? t.at(6).get<bool>() : true;
    const auto ref = [&](const InteractionJson& a, std::initializer_list<int> kinds) -> const physics::Engagement* {
        const auto name = a.at(0).get<std::string>();
        const int32_t set = a.at(2).get<int32_t>();
        const auto index = a.at(3).get<size_t>();
        const physics::EngagementSet* records = nullptr;
        if (set < 0 || name.empty() || name.find_first_of("/\\") != std::string::npos) throw std::runtime_error("bad engagement reference");
        if (a.at(1).get<bool>()) {
            const auto key = std::pair{name, set};
            auto it = uberEngagements_.find(key);
            if (it == uberEngagements_.end())
                if (const auto* drm = objectDrm(name))
                    it = uberEngagements_.emplace(key, physics::loadEngagementSet(*drm, uint32_t(set))).first;
            if (it != uberEngagements_.end() && it->second) records = &*it->second;
        } else if (const auto* data = objectPhysics(name); data && size_t(set) < data->engagements.size())
            records = &data->engagements[size_t(set)];
        if (!records || index >= records->records.size() || std::ranges::find(kinds, records->records[index].kind) == kinds.end())
            throw std::runtime_error("saved receptacle missing in " + name);
        return &records->records[index];
    };
    if (const auto it = j.find("pending"); it != j.end()) {
        const auto& a = *it;
        const int what = a.at(5);
        if (what < PendingUse::Use || what > PendingUse::PickupStowing) throw std::runtime_error("bad pending use");
        pendingUse_ = {a.at(0), savedVec(a.at(1)), a.at(2), a.at(3), a.at(4), PendingUse::What(what),
                       what == PendingUse::Insert ? ref(a.at(6), {5}) : nullptr};
    }
    const auto event = [&](const char* key, std::initializer_list<int> kinds, Inserting& e) {
        if (const auto it = j.find(key); it != j.end()) {
            const auto& a = *it;
            e.at = {a.at(0), a.at(1), ref(a.at(2), kinds), savedVec(a.at(3)), glm::mat3(savedVec(a.at(4)), savedVec(a.at(5)), savedVec(a.at(6)))};
            e.clip = a.at(7).get<std::string>(), e.frame = a.at(8);
        }
    };
    event("insert", {5}, inserting_);
    event("remove", {4, 5}, removing_); // ground pickup or hanging pull
    if (const auto it = j.find("handle"); it != j.end()) {
        const auto& a = *it;
        auto& h = uberHandle_;
        h.uid = a.at(0), h.section = a.at(1), h.kind = a.at(2), h.face = savedVec(a.at(3));
        if (!a.at(4).is_null()) h.hold = savedVec(a.at(4));
        h.gear = a.at(5), h.segment = a.at(6), h.across = a.at(7), h.faceSet = a.at(8), h.faceAt = a.at(9);
    }
}

nlohmann::json World::serializeCheckpoint() const {
    nlohmann::json runtime = serializeRuntime();
    // A reveal's final camera key releases script control. Keep its clocks, not Lara's old view.
    if (splineCameraActive() && (!script_.playerControl() || !script_.monsterControl()))
        runtime["revealSpline"] = std::move(runtime.at("camera").at("spline"));
    for (const char* lara : {"camera", "hair", "air", "submerged", "anim", "aimTime", "bones"}) runtime.erase(lara);
    nlohmann::json save = {{"ticks", ticks_}, {"collected", collected}, {"born", born},
            {"found", found},            {"grenades", grenades},         {"flashlight", flashlight},
            {"script", script_.serialize()}, {"enemies", enemies_.serialize()}, {"vehicles", serializeVehicles()},
            {"combat", serializeCombat()},   {"objects", serializeObjects()},   {"runtime", std::move(runtime)}};
    if (saveTarget_) save["saveTarget"] = saveTarget_;
    if (!checkpoint_) {
        save["startUnit"] = startUnit_;
        if (const auto& s = startSpawn_) save["startSpawn"] = {s->pos.x, s->pos.y, s->pos.z, s->yaw, s->fromIntro};
    }
    return save;
}

void World::restoreCheckpointSave(const nlohmann::json& save) {
    collected = save.at("collected").get<std::set<int32_t>>();
    born = save.at("born").get<std::set<int32_t>>();
    found = save.at("found").get<std::array<int, 3>>();
    grenades = save.at("grenades").get<int>();
    flashlight = save.at("flashlight").get<bool>();
    script_.restore(save.at("script"));
    script_.playerSpawned(); // respawned on an intro, also restarts the level's OnSpawned window
    restoreEnemies(save.at("enemies"));
    restoreVehicles(save.at("vehicles"));
    // Weapons, clips, reserves and the meter as saved; what her hands were doing then (draw, lock, reload, cooldowns)
    // and the health clocks are not: she is born again (restoreCombat without them holsters).
    nlohmann::json combat = save.at("combat");
    const int packsUsed = combat_.healthPacksUsed; // a count for logs: not rolled back
    combat.erase("state"), combat.erase("healthClocks");
    combat["weapon"] = weaponName(Weapon::Pistols);
    restoreCombat(combat);
    combat_.healthPacksUsed = packsUsed;
    restoreObjects(save.at("objects"));
    const nlohmann::json& runtime = save.at("runtime");
    restoreWorldRuntime(runtime);
    rebuildRestoredObjects();
    if (const auto sp = runtime.find("revealSpline"); sp != runtime.end()) restoreSplineCamera(*sp);
    // The scripts were saved knowing her unit: only another unit is news to them (World::tick), not a level load.
    playerUnit_ = runtime.at("playerUnit").get<std::string>();
    syncMaxHealth(); // the relics among `collected`
}

// tru.exe STREAM_LevelLoadAdjacentUnits (0x5D2940) keeps the portal neighbours of the player's unit loaded; a newly
// loaded unit is relocated against it (relocation). With setAsyncStreaming the neighbours are queued: joinStreams.
// A crossing that adds and drops nothing changes only the current unit (no collision rebuild, no new render scene).
void World::streamAround(size_t center, bool fresh) {
    // Markup indices into the merged mesh change below; keep (unit, local index) and map back.
    const auto ledgeOwner = markupOwner(player_.state().ledge), waterOwner = markupOwner(player_.state().water);
    const std::string centerName = units_[center].data.name;
    std::vector<std::string> keep{centerName};
    for (const auto& p : units_[center].data.portals) keep.push_back(p.toUnit); // copy: units_ grows below
    const auto kept = [&](const std::string& name) { return std::find(keep.begin(), keep.end(), name) != keep.end(); };
    std::erase_if(pending_, [&](const PendingUnit& p) {
        if (kept(p.name)) return false;
        streamer_->cancel(p.name);
        return true;
    });
    for (size_t k = 1; k < keep.size(); ++k) {
        const std::string& name = keep[k];
        if (findUnit(name) || std::any_of(pending_.begin(), pending_.end(), [&](const PendingUnit& p) { return p.name == name; }))
            continue;
        if (streamer_) {
            streamer_->request(name, &units_[center]);
            pending_.push_back({name, centerName, ticks_ + kStreamTicks});
            continue;
        }
        try {
            fresh |= attach(loader_(name), centerName);
        } catch (const std::exception& e) {
            warnings.push_back("stream " + name + ": " + e.what());
        }
    }
    if (streamer_) streamer_->discardPreview(center == current_ ? std::string{} : units_[current_].data.name);
    fresh |= std::erase_if(units_, [&](const LoadedUnit& u) { return !kept(u.data.name); }) > 0;
    for (size_t i = 0; i < units_.size(); ++i)
        if (units_[i].data.name == centerName) current_ = i;
    if (fresh) unitsChanged(ledgeOwner, waterOwner);
}

// The safe point for background loads (start of World::tick, crossings, level loads): every neighbour due by this tick
// (all with `now`) joins, waiting for a load still running. Deterministic: which ones join depends on ticks only.
void World::joinStreams(bool now) {
    if (pending_.empty()) {
        // Decode the room beyond the next portal while Lara is still here.
        // Never expose it to collision, scripts or saves before its normal join.
        if (!now && streamer_) streamer_->anticipate(units_, current_, player_.state().pos);
        return;
    }
    const auto ledgeOwner = markupOwner(player_.state().ledge), waterOwner = markupOwner(player_.state().water);
    bool changed = false;
    for (size_t i = 0; i < pending_.size();) {
        if (!now && pending_[i].due > ticks_) {
            ++i;
            continue;
        }
        const PendingUnit p = std::move(pending_[i]);
        pending_.erase(pending_.begin() + std::ptrdiff_t(i));
        try {
            changed |= attach(streamer_->take(p.name), p.from);
        } catch (const std::exception& e) {
            warnings.push_back("stream " + p.name + ": " + e.what());
        }
    }
    if (changed) unitsChanged(ledgeOwner, waterOwner);
}

bool World::attach(UnitData d, const std::string& from) {
    const LoadedUnit* base = findUnit(from);
    if (!base) base = &units_[current_]; // `from` streamed out while the load ran
    const auto offset = relocation(d, *base);
    if (!offset) {
        warnings.push_back("stream " + d.name + ": no portal pair with " + base->data.name);
        return false;
    }
    units_.push_back({std::move(d), *offset, 0});
    return true;
}

void World::unitsChanged(const std::optional<std::pair<std::string, int>>& ledgeOwner,
                         const std::optional<std::pair<std::string, int>>& waterOwner) {
    rebuildCollision();
    for (const auto& u : units_) {
        for (const auto& [uid, chapters] : u.data.chapterLinks) cinematicEnds_[uid].chapters = chapters;
        for (const auto& [uid, stream] : u.data.cinematics) cinematicEnds_[uid].stream = stream;
    }
    PlayerState s = player_.state();
    s.ledge = ledgeOwner ? markupIndex(ledgeOwner->first, ledgeOwner->second) : -1;
    s.water = waterOwner ? markupIndex(waterOwner->first, waterOwner->second) : -1; // its unit is Lara's or a neighbour: kept
    if (s.ledge < 0 && (s.state == State::Hang || s.state == State::Shimmy || s.state == State::ClimbUp)) s.state = State::Fall;
    player_.reindex(s); // the markup renumbered: not a placement (a driving chart keeps going)
    syncVehicles();
    ++unitsVersion_;
}

// Each unit's collision keeps the BVH it was loaded with (built on the streamer's worker thread): the merge only copies
// and moves, then puts a top level over the units (CollisionMesh::appendPart). l4_staircase_mictlan joining
// pool_to_ragnarok: 8.3 ms for a BVH over every loaded face before.
void World::rebuildCollision() {
    col_.clearParts();
    col_.markup.clear();
    for (auto& [uid, in] : inserted_) in.markup = -1; // pole grips are rebuilt after object markup
    objectMarkup_.clear();                            // tickObjectMarkup below: after every unit's
    for (auto& u : units_) {
        // SAVE_BufferUnit / SAVE_RestoreUnit (0x5563D0 / 0x5560E0). Reapply before the renderer and collision share the group.
        for (const auto& [model, enabled] : u.terrainDefaults) u.data.col.setTerrainGroupEnabled(model, enabled);
        for (const auto& [key, enabled] : terrainStates_)
            if (key.first == u.data.name)
                if (const auto original = u.data.col.terrainGroupEnabled(key.second)) {
                    u.terrainDefaults.try_emplace(key.second, *original);
                    u.data.col.setTerrainGroupEnabled(key.second, enabled);
                }
        const auto& c = u.data.col;
        col_.appendPart(c, u.offset);
        u.markupBase = col_.markup.size();
        for (collision::Markup m : c.markup) {
            // Water boxes (findWater) carry {min, max, centre, half extents, rotation, waves, sink, source, flow}: the
            // first three and the two markers are positions.
            const bool box = m.type == 10 && m.points.size() >= 5;
            for (size_t i = 0; i < (box ? 3 : m.points.size()); ++i) m.points[i] += u.offset;
            m.centre += u.offset;
            if (box && m.points.size() > kWaterIds) {
                m.points[kWaterSink] += u.offset, m.points[kWaterSource] += u.offset;
                applyWaterState(m, u.offset);
            }
            if (m.camera)
                for (vec3& p : m.camera->pos) p += u.offset;
            if (disabledMarkup_.contains({u.data.name, m.id})) m.type = kMarkupDisabled;
            col_.markup.push_back(std::move(m));
        }
    }
    col_.finishParts();
    tickObjectMarkup(); // the colliders (col_.dynamics) survive the rebuild
    poseInserted(true); // a grip must already exist when joinStreams remaps Lara's attachment
}

void World::crossPortals(vec3 from, vec3 to) {
    const vec3 a = from + vec3(0, 0, kPortalProbeHeight), b = to + vec3(0, 0, kPortalProbeHeight);
    const LoadedUnit& cur = units_[current_];
    for (const auto& p : cur.data.portals) {
        const vec3 n = v3(p.normal), q = v3(p.quad[0]) + cur.offset;
        const float d0 = glm::dot(a - q, n), d1 = glm::dot(b - q, n);
        if ((d0 > 0) == (d1 > 0) || d0 == d1) continue;
        const vec3 x = a + (b - a) * (d0 / (d0 - d1)) - cur.offset;
        if (glm::any(glm::lessThan(x, v3(p.min) - kPortalMargin)) || glm::any(glm::greaterThan(x, v3(p.max) + kPortalMargin))) continue;
        const std::string target = p.toUnit; // `p` dies with the unit list below
        if (!findUnit(target)) joinStreams(true); // queued: wait for it (tru.exe blocks here too)
        if (!findUnit(target)) streamAround(current_), joinStreams(true); // a neighbour that failed before: retry
        for (size_t i = 0; i < units_.size(); ++i)
            if (units_[i].data.name == target) {
                streamAround(i);
                return;
            }
        return;
    }
}

void World::touchCheckpoints() {
    if (const auto e = script_.takeExperience()) // a script set a PLAYER TAILORING level (uiexperienceadjustmentmenu 6..10)
        if (const Tailoring t{e->levels[0], e->levels[1], e->levels[2], e->levels[3], e->levels[4]}; t != tailoring_) setTailoring(t);
    for (const auto& e : script_.events())
        if (e.kind == script::EventKind::Wetness) e.target ? wetness_.soak() : wetness_.reset();
    if (pendingCheckpoint_) return; // an explicit scripted activation takes precedence over proximity
    const vec3 p = player_.state().pos;
    for (const auto& u : units_)
        for (const auto& c : u.data.checkpoints) {
            // 0x5C2360 skips dormant intros until instanceref.Birth (0x4AC0D0). An unborn checkpoint
            // cannot receive 0x196/1; e.g. pool 5504 would replace the belt's 5548 on the first tick.
            if (script_.unintroduced(c.id)) continue;
            // instance 16 switches checkpoint availability. In l4_pool 5506 stands over the pit until
            // 5620's hammer opens. Its script 13991 disables it on startup and on each closing event.
            if (const auto* o = script_.find(c.id); o && (o->dead || o->interactionDisabled)) continue;
            vec3 w = c.pos + u.offset;
            if (const BoatSpec* boat = boatSpec(u.data.name); boat && boat->deckCheckpoint == c.id) w = boatCarried(*boat, w);
            if (glm::length(vec2(p - w)) < kCheckpointRadius && std::abs(p.z - w.z) < kCheckpointHeight &&
                checkpoint_ != CheckpointRef{u.data.name, c.id}) {
                pendingCheckpoint_ = CheckpointRef{u.data.name, c.id};
            }
        }
}

// A New Game builds every object afresh (the menu reuses this World). What the game before left in the per-uid puzzle state (a door pulled
// off its slide, a freed leaf, a placed pole, the urns) or in the physics scene must not reach the new one: the prologue's bedroom door
// started with its ring dropped as a grapple target and the stale leaf shaking in the doorway. Cleared as a save load does
// (restoreObjects), once the level is in; `born` goes with the urns' state it is saved with.
void World::resetObjects() {
    born.clear();
    mapReveal.clear();
    restoreObjects(nlohmann::json::object());
    restoredColliders_ = false; // a fresh scene has no saved poses
    restoreWorldRuntime(nlohmann::json::object());
    restoreEnemies(ai::Enemies{}.serialize());
    restoreVehicles(nullptr);
}

void World::startChapter(int n, std::optional<Weapon> chosen) {
    auto unit = std::string(kChapters.at(size_t(n)).unit);
    if (treasureHunt) {
        const auto entry = std::ranges::find(kRevisits, n, &Revisit::chapter);
        if (entry == kRevisits.end()) throw std::invalid_argument("no Treasure Hunt destination for chapter " + std::to_string(n));
        unit = entry->unit;
    }
    enterUnit(unit, std::nullopt); // throws before anything changes
    chapter = n;
    startUnit_ = unit, startSpawn_.reset();
    checkpoint_.reset();
    checkpointSave_ = nullptr; // the level start is saved when its first tick ends
    // tru.exe 0x71FFE0 Player_HandleMessage message 0x23 -> 0x7198D0 Player_GiveLevelLoadout [O]: a level start gives Lara the unit's loadout (level settings
    // +0x2B4 loadoutDtp -> DTP: weapons and gadgets); no unit's lists g_healthpack, so she starts every level without packs.
    found[size_t(PickupKind::HealthPack)] = 0;
    health_.raiseMax(maxHealth()); // the relics kept (Treasure Hunt) or given up (New Game)
    health_.reset(); // [I] a chapter starts at full health, as a respawn (tru.exe 0x700060 Player_ResetHealthFull)
    script_.setPlayerObjects(chapterGear(n));
    chapterLoadout(n, chosen);
    if (treasureHunt) {
        // REVISIT LOCATION skips the story announcement and its fade-in. Retire the old
        // unit's wipe (including the credits blackout); the loading screen owns the reveal.
        script_.screenWipe(false, 0);
        script_.playerJumped();
    } else announceChapter();
}

void World::recordReveal() {
    const LoadedUnit& u = currentUnit();
    const vec3 p = player_.state().pos - u.offset;
    auto& points = mapReveal[u.data.name];
    for (const vec3& q : points)
        if (glm::length(p - q) < kSonarRevealStep) return;
    points.push_back(p);
}

void World::collectPickups(bool pressed) {
    pickedUp_.clear();
    // The approach, the hand contact and the award may occur on three separate ticks.
    const auto& s = player_.state();
    // A marker-mounted reward (the statue's eye in l4_pool) rides its host's current pose.
    // The introductory position is just its placement before instance 23 attached it.
    const auto position = [&](const Pickup& k, vec3 offset) {
        return script_.anchor(k.id) ? objectOrigin(k.id).value_or(k.pos + offset) : k.pos + offset;
    };
    const Pickup* walked = nullptr;
    vec3 walkedPos{0};
    PendingUse walkedPose;
    const bool playing = pendingUse_.what == PendingUse::PickupPlaying || pendingUse_.what == PendingUse::PickupStowing;
    if (pendingUse_.uid && (pendingUse_.what == PendingUse::Pickup || playing)) {
        if (!playing && !player_.approachDone()) return;
        walkedPose = pendingUse_;
        for (const auto& u : units_)
            for (const auto& k : u.data.pickups)
                if (k.id == walkedPose.uid && !collected.contains(k.id)) walked = &k, walkedPos = position(k, u.offset);
        if (playing && walked) {
            // 0x716F30: commands 4E / 52 post contact / stow. 0x6B3BD0 awards on the graph's flagged transition.
            const auto* def = portableDef(walked->object);
            if (!def || s.state != State::Use) { pendingUse_ = {}; return; }
            const auto it = std::ranges::find_if(def->rewardClips, [&](const auto& entry) {
                const auto* clip = def->clip(entry.first);
                return clip && *clip == s.clip;
            });
            if (it == def->rewardClips.end()) { pendingUse_ = {}; return; }
            const double frame = s.clipTime * 30 + 1e-5;
            if (frame < def->frame(it->first, 0x4E).value_or(0)) return;
            if (pendingUse_.what == PendingUse::PickupPlaying) {
                script_.portableEvent(walked->id, formats::kStimulusPickup);
                pendingUse_.what = PendingUse::PickupStowing;
            }
            if (def->rewardOnStow) {
                if (frame < def->frame(it->first, 0x52).value_or(0)) return;
                script_.portableEvent(walked->id, formats::kStimulusStow);
            }
        }
        pendingUse_ = {};
        if (!playing) player_.endApproach();
        if (!walked) return;
    } else if (!pressed || pendingUse_.uid) {
        return;
    }
    const vec3 p = player_.state().pos;
    const Pickup* best = walked;
    vec3 bestPos = walkedPos;
    float bestD = kPickupRadius;
    int32_t ammoId = 0; // a weapon intro / armed body is nearest instead
    Weapon ammo = Weapon::Pistols;
    // The selected kind-8 record drives the prompt and S1390. A second 200-unit
    // cutoff used to reject valid presses, e.g. the potion on the pool shelf (680).
    const Engaged selection = !walked && !inUse_ && senseScan_ ? engaged() : Engaged{};
    const auto nearer = [&](vec3 w, int32_t id) {
        const float d = glm::length(vec2(p - w));
        if (!(d < bestD && std::abs(p.z - w.z) < kPickupHeight && !collected.contains(id))) return false;
        if (formats::isBornUid(id) && !born.contains(id)) return false; // still inside its urn
        bestD = d, bestPos = w;
        return true;
    };
    // 0x6F5E70 Player_PickupAmmoOrHealthPack takes rounds only while the gun is below its max reserve
    const auto room = [&](const std::string& object) {
        const auto w = ammoWeapon(object);
        return w && combat_.reserve[size_t(*w)] < maxReserve(*w) ? w : std::nullopt;
    };
    for (const auto& u : walked ? std::span<const LoadedUnit>{} : std::span<const LoadedUnit>(units_)) {
        for (const auto& k : u.data.pickups) {
            // 0x6F5E70 Player_PickupAmmoOrHealthPack: a health pack is taken only while she carries fewer than the most she can
            if (k.kind == PickupKind::HealthPack && found[size_t(PickupKind::HealthPack)] >= kHealthPackMax) continue;
            if (selection.record && selection.record->kind == 8 && selection.uid == k.id && !collected.contains(k.id) &&
                (!k.parent || born.contains(k.id))) {
                best = &k, bestPos = position(k, u.offset), bestD = 0, ammoId = 0;
                break;
            }
            if (nearer(position(k, u.offset), k.id)) best = &k, ammoId = 0;
        }
        for (const auto& k : u.data.weaponPickups)
            if (const auto w = room(k.object); w && nearer(k.pos + u.offset, k.id)) best = nullptr, ammoId = k.id, ammo = *w;
    }
    // [I] an armed enemy's body gives its gun's rounds (the poachers' wp_akrifle). ponytail: keyed by the enemy's uid, so
    // a generator's spawns (sharing its uid) give once.
    if (!walked)
        for (const auto& e : enemies_.all())
            if (const auto w = e->state().mode == ai::Mode::Dead ? room(e->type().weaponObject) : std::nullopt; w && nearer(e->position(), e->uid()))
                best = nullptr, ammoId = e->uid(), ammo = *w;
    if (!ammoId && !best) return;
    // A reward with a use record (the *_rw_* artifacts / shards / treasures, the relic gear: kind 8) is engaged as a
    // switch is: 0x719520 Lara_FindEngagementRecord -> 0x704730 Engagement_StartSwitchUse -> 0x703B50 Engagement_ComputeSwitchUsePose_guess its stand point by pose type, S1390 walks her there (lara.drm chart,
    // docs/GAMEPLAY.md "Walking up to a switch") and S1413 -> S1411 takes it with the slide of record +0x4C (-1: over the
    // whole clip, 0x72C8A0 Player_UpdateStowAlignTarget_guess) [O decomp]. Items without a record are taken where she stands [I].
    const bool swim = s.water >= 0;
    const bool crouching = s.state == State::Crouch;
    if (!playing && !swim && !player_.canInteract()) return;
    if (best && !walked && !crouching)
        if (const auto* ph = objectPhysics(best->object))
            for (const auto& set : ph->engagements)
                for (const auto& e : set.records) {
                    if (e.kind != 8 || (selection.uid == best->id && selection.record != &e)) continue;
                    const auto* rider = script_.anchor(best->id) ? script_.find(best->id) : nullptr;
                    const glm::mat4 frame = rider ? recordModel(*rider, *ph, e).second :
                        glm::translate(glm::mat4(1), bestPos) * glm::rotate(glm::mat4(1), best->rot.x, {1, 0, 0}) *
                        glm::rotate(glm::mat4(1), best->rot.y, {0, 1, 0}) * glm::rotate(glm::mat4(1), best->rot.z, {0, 0, 1});
                    if (const auto pose = usePose(ph, frame, e); pose && !e.noAlign &&
                        (swim ? player_.swimApproach(*pose) : player_.approach(*pose))) {
                        pendingUse_ = {best->id, pose->pos, pose->yaw, settleSeconds(e), -1, PendingUse::Pickup};
                        if (!player_.approachDone()) return;
                        walkedPose = std::exchange(pendingUse_, {}); // already there
                        player_.endApproach();
                        walked = best;
                    }
                    break;
                }
    // [O] lara.drm requests 49 gear_weapon_pickup, 98 gear_weapon_pickup_crouch. [I] Without a use record she plays it where
    // she stands, facing what she takes; crouched, the crouch variant. The item is taken at once.
    if (!playing) {
        const auto pos = walked ? (swim ? walkedPose.pos : vec3(vec2(walkedPose.pos), s.pos.z)) : s.pos;
        const float yaw = walked ? walkedPose.yaw : std::atan2(bestPos.y - s.pos.y, bestPos.x - s.pos.x);
        const float settle = walked ? walkedPose.settle : 0;
        if (const auto* def = best ? portableDef(best->object) : nullptr; def && !def->rewardClips.empty()) {
            // Standing reward pattern 1 can be a high reach (ca_rw_treasure), not the ground animation.
            const auto it = def->rewardClips.find(swim ? "hosted_swim_pickup" : crouching ? "lara_pickup_crouch" :
                                                  def->rewardClips.contains("lara_pickup_high") ? "lara_pickup_high" : "lara_pickup_ground");
            if (it == def->rewardClips.end()) return;
            const auto* clip = def->clip(it->first);
            const int start = it->second.startFrame;
            if (!clip || !(swim ? player_.swimUse(*clip, {pos, yaw}, settle, start) : player_.use(*clip, pos, yaw, settle, start))) return;
            pendingUse_ = {best->id, pos, yaw, settle, -1, PendingUse::PickupPlaying};
            if (const auto* o = script_.find(best->id)) pickupBlend(*o, *def);
            return;
        }
        player_.use(crouching ? "gear_weapon_pickup_crouch" : "gear_weapon_pickup", pos, yaw, settle);
    }
    if (ammoId) {
        collected.insert(ammoId);
        int& r = combat_.reserve[size_t(ammo)];
        r = std::min(maxReserve(ammo), r + anims_.weapons[size_t(ammo)].clip);
        return;
    }
    if (best->kind == PickupKind::HealthPack && found[size_t(best->kind)] >= kHealthPackMax) return;
    collected.insert(best->id);
    ++found[size_t(best->kind)];
    pickedUp_.push_back(*best);
    pickedUp_.back().pos = bestPos;
    // tru.exe 0x5DB6A0 Rewards_Collect [O]: a reward's first collection posts the active checkpoint its activation (0x196 / 1) again,
    // which saves the game as it is now: what she has found stays found after a death.
    if ((checkpoint_ || pendingCheckpoint_) && best->kind != PickupKind::HealthPack) {
        if (!pendingCheckpoint_) pendingCheckpoint_ = checkpoint_;
        ++autosaveRequests_;
    }
    if (best->kind == PickupKind::Relic) {
        // tru.exe 0x5DB6A0 Rewards_Collect [O]: the maximum rises with the count (health as it is), then the relic heals 300, to no more
        // than the new maximum + 50; health over the maximum decays (Health::tick).
        health_.raiseMax(maxHealth());
        health_.heal(std::max(0.0f, std::min(kRelicHeal, health_.max() + kRelicHeadroom - health_.value())), true);
    }
}

void World::cinematicStreamEvent(int32_t uid, uint32_t id) {
    if (playingCinematic_) script_.cinematicEvent(uid, id);
}

void World::beginCinematic(const std::string& stream) {
    syncScriptUnits();
    for (const auto& [uid, end] : cinematicEnds_)
        if (end.stream == stream) {
            script_.cinematicEvent(uid, 0);
            playingCinematic_ = uid;
            return;
        }
}

void World::checkLevelEnd() {
    if (playingCinematic_) { // a tick under a playing stream (tickWhileCinematicPlays): its cinematics play after that stream's end
        // One with a stream stops the playing stream first (cinematicReplaced: tru.exe's open 0x58A7B0 -> 0x58A7E8 Stop; Wine 340_hel_endgame -> 320_hel_boss
        // -> 342_hel_endgame, CINEMATICS.md "Missing environment"); the player ends it and the loop below plays the deferred one.
        for (const auto& e : script_.events())
            if (e.kind == script::EventKind::Activate && cinematicEnds_.contains(e.target)) {
                deferredCinematics_.push_back(e.target);
                if (streamStartedByWorld_ && e.target != playingCinematic_ && !cinematicEnds_.at(e.target).stream.empty()) cinematicReplaced_ = true;
            }
        return;
    }
    // A name in the bytecode only predicts a loading screen. The release handler can decline
    // the transition (4106), or sleep for several seconds before requesting it (4070).
    auto request = script_.takeLevelRequest();
    std::vector<int32_t> targets; // copy: the cinematic events' handlers add events
    for (const auto& e : script_.events())
        if (e.kind == script::EventKind::Activate) targets.push_back(e.target);
    std::set<int32_t> done; // two scripts may activate one cinematic in a tick (l1_seatop's 5789 instances -> 997)
    for (size_t i = 0; !request && i < targets.size(); ++i) {
        const int32_t target = targets[i];
        if (!done.insert(target).second) continue;
        const auto end = cinematicEnds_.find(target);
        if (end == cinematicEnds_.end()) continue;
        const auto next = nextChapter(chapter, end->second.chapters);
        if (treasureHunt && next) continue; // Treasure Hunt changes location through the PDA
        const std::string stream = end->second.stream;
        script_.cinematicEvent(target, 0);
        cinematicSkipRequested_ = cinematicReplaced_ = false;
        if (!stream.empty() && onCinematic) {
            playingCinematic_ = target, streamStartedByWorld_ = true;
            onCinematic(stream, next.has_value());
            playingCinematic_ = 0, streamStartedByWorld_ = cinematicReplaced_ = false;
        }
        // The end, natural, skipped or stopped for another stream (tru.exe: 0x57FFE0 MultiplexStream_ReleaseCinematic -> 0x456FA0 -> 0x455D90 placement, then
        // event 1, one frame; a stop releases through the same 0x57FFE0, called from 0x585A37 in MultiplexStreamImpl::Stop [O Wine hook]).
        if (!stream.empty() && !next) placeAfterCinematic(stream);
        script_.cinematicEvent(target, 1);
        for (const int32_t bike : script_.takeMounts()) mountBike(bike);
        script_.endCinematic(target);
        request = script_.takeLevelRequest();
        if (!script_.bigfile() && !script_.find(target) && next) request = kChapters.at(size_t(*next)).unit; // scriptless UnitData
        targets.insert(targets.end(), deferredCinematics_.begin(), deferredCinematics_.end());
        deferredCinematics_.clear();
    }
    if (!request || treasureHunt) return;
    const int destination = chapterIndex(*request);
    if (destination < 0) {
        warnings.push_back("script requested unknown start unit " + *request);
        return;
    }
    if (onLevelChange) onLevelChange(destination);
    try {
        startChapter(destination);
    } catch (const std::exception& ex) {
        warnings.push_back(std::string("level end -> chapter ") + std::to_string(destination) + ": " + ex.what());
    }
}

namespace {
// The cinematic base's members (cinematic_object.drm script type 3523; a cutscene's own type re-declares the values it changes). tru.exe bytecode,
// CINEMATICS.md "Skipping"; byte flags.
constexpr uint32_t kCinePlayingMember = 0x3D;     // event 0 sets it, event 1 clears it
constexpr uint32_t kPostFadeMember = 0x81;        // event 1 fades out and in again; a skip sets it
constexpr uint32_t kSkipClockMember = 0x90;       // `clock`, started by event 0 (first alarm: its init2, 1 s); the alarm (function 9) sets skipClockDone
constexpr uint32_t kSkipClockDoneMember = 0x94;
constexpr uint32_t kSkipPromptShownMember = 0x95;
constexpr uint32_t kSkipConfirmedMember = 0x96;
constexpr uint32_t kSkipDisabledMember = 0x98;    // 1: the cutscene cannot be skipped (types 12097 001_pro_corridor, 8003 in l1_seatop)
constexpr float kSkipClockRearmSeconds = 0.4f;    // 0x3ECCCCCD: closing the prompt re-arms the clock
} // namespace

bool World::cinematicSkipPromptShown() const {
    return playingCinematic_ && (script_.memberBits(playingCinematic_, kSkipPromptShownMember) & 0xFF);
}

void World::cinematicSkipInput(CinematicSkipInput input) {
    const int32_t uid = playingCinematic_;
    if (!uid || cinematicSkipRequested_) return;
    const auto flag = [&](uint32_t member) { return (script_.memberBits(uid, member) & 0xFF) != 0; };
    if (input == CinematicSkipInput::PromptToggle) {
        // 3523 function 6 (vt 9 OnInputAction(13)); its "game not paused" test (0x77BC30) holds: ou-game's stream pause takes no skip input.
        if (!flag(kCinePlayingMember) || !flag(kSkipClockDoneMember) || flag(kSkipDisabledMember)) return;
        if (!flag(kSkipPromptShownMember)) {
            script_.setMemberBits(uid, kSkipPromptShownMember, 1); // 3581 vt 2: the prompt shows
            return;
        }
        script_.setMemberBits(uid, kSkipPromptShownMember, 0); // closed: the prompt hides, the clock runs 0.4 s again
        script_.setMemberBits(uid, kSkipClockDoneMember, 0);
        script_.restartClock(uid, kSkipClockMember, kSkipClockRearmSeconds);
        return;
    }
    if (!flag(kSkipPromptShownMember)) return; // 3581 function 3 (vt 14 on action 14): the prompt's
    script_.setMemberBits(uid, kSkipConfirmedMember, 1);
    script_.setMemberBits(uid, kPostFadeMember, 1);
    script_.setMemberBits(uid, kSkipClockDoneMember, 0);
    script_.setMemberBits(uid, kSkipPromptShownMember, 0);
    script_.screenWipe(true, 0); // FadeOut(FTOI(1 / 30)) = 0 frames: black at once
    cinematicSkipRequested_ = true; // then `cinematic` 5 (0x4ADBB0 -> 0x5B2550 CineStream_Release) ends the stream
}

// The stream's header tails (tru.exe 0x455D90 CinematicHandler_PlaceInstancesAtTails places every instance that has one): position relative to the area
// marker of its end unit, heading from the tail rotation (intro yaw - 90 degrees, as findSpawn). Lara (intro -1) and
// the bikes. Lara's (0, 0, 0) tails (180_mex_intro, 230_val_intro) are none (0x49AFA0 Vec3_IsZero). A loaded unit whose water box
// holds her end becomes the current one (275_hel_explosion: under the ice, in l7_arctic_sea), else the marker's [I].
// A tail over no loaded floor or water leaves her where she was [I]: 120_man_vault's (-2704.7, -4321, -7.3) is in
// l3_main_hall, five portals from l3_caverns_start, whose player intro on the cavern stairs is where the original
// stands after loading the unit.
void World::placeAfterCinematic(const std::string& stream) {
    const auto* bigfile = script_.bigfile();
    const auto mul = bigfile ? bigfile->read("pc-w\\cinstream\\" + stream + ".mul") : std::nullopt;
    if (!mul) return;
    cine::Header h;
    try {
        h = cine::parseHeader(cine::demux(*mul));
    } catch (const std::exception& e) {
        warnings.push_back("cinematic " + stream + ": " + e.what());
        return;
    }
    struct Marker { vec3 pos; std::string unit; };
    std::map<uint32_t, Marker> markers; // stream unit id -> its loaded marker intro (world frame)
    for (const auto& u : units_)
        for (const auto& in : formats::parseUnit(*u.data.drm).intros)
            for (const auto& m : h.markers)
                if (m.intro == in.uniqueId && !markers.contains(m.unit)) markers[m.unit] = {v3(in.position) + u.offset, u.data.name};
    for (const auto& inst : h.instances) {
        if (!inst.endPos || !inst.endRot) continue;
        const auto m = markers.find(inst.endUnit);
        if (m == markers.end()) continue;
        const vec3 at = *inst.endPos + m->second.pos;
        const float yaw = inst.endRot->z - kPi / 2;
        if (inst.intro == -1) {
            if (*inst.endPos == vec3(0)) continue;
            // tru.exe under Wine (new game): 001_pro_corridor's tail holds Lara at (-4336, 5847) facing +x for the unit
            // script's 5 s corridor camera, then she stands on l3_main_bedroom's player intro 4456 facing down the corridor
            // (rot z 0), the camera behind her, and play starts. [I] a tail within 500 of the start unit's player intro is
            // that hand-over: she keeps the intro pose (enterUnit put her there).
            if (const auto& s = currentUnit().data.spawn; s && s->fromIntro && currentUnit().data.name == startUnit_ &&
                                                         glm::distance(at, s->pos + currentUnit().offset) < 500.0f)
                continue;
            std::string unit = m->second.unit;
            bool water = false;
            for (const auto& u : units_)
                for (const auto& w : u.data.col.markup)
                    if (w.type == 10 && insideWater(w, at - u.offset)) unit = u.data.name, water = true;
            if (!water && !col_.groundProbe(at + vec3(0, 0, 100), 20000)) continue;
            recentre(unit);
            auto s = player_.state();
            // 0x455D90 -> 0x5B58C0 tests the 96 units above and below the end marker.
            const auto floor = col_.groundProbe(at + vec3(0, 0, 96), 192);
            const vec3 feet = floor ? floor->point : at;
            // Preserve the distance actually fallen across a placement (cf. Player_HandleMessage
            // 0x21 translating +0x6DC and +0x9C0). The tail of 160_man_shot is 2500 units below its trigger.
            const vec3 delta = feet - s.pos;
            s.fallStartZ += delta.z;
            s.jumpStart += delta;
            s.pos = feet, s.yaw = yaw, s.vel = vec3(0);
            player_.restore(s);
            snapPlayerPose(yaw, cam_.pitch);
            script_.playerJumped();
        } else if (const auto b = bikes_.find(inst.intro); b != bikes_.end() && bikeMatrix(b->first, 1)) {
            b->second.pos = at - bikeOffset(b->second), b->second.yaw = yaw, b->second.pitch = 0;
            b->second.prevPos = at, b->second.prevYaw = yaw, b->second.prevPitch = 0;
        }
    }
}

void World::recentre(const std::string& unit) {
    for (size_t i = 0; i < units_.size(); ++i)
        if (units_[i].data.name == unit && i != current_) return streamAround(i);
}

std::optional<std::pair<std::string, int>> World::markupOwner(int index) const {
    if (index < 0) return std::nullopt;
    for (const auto& u : units_)
        if (index >= int(u.markupBase) && index < int(u.markupBase + u.data.col.markup.size()))
            return std::pair{u.data.name, index - int(u.markupBase)};
    for (const auto& [key, i] : objectMarkup_)
        if (i == index) return std::pair{"@" + std::to_string(key.first), key.second};
    // Class 50 portables don't use model markup. Their long axis becomes item zero only while inserted.
    for (const auto& [uid, in] : inserted_)
        if (in.markup == index) return std::pair{"@" + std::to_string(uid), 0};
    return std::nullopt;
}

int World::markupIndex(const std::string& unit, int local) const {
    if (unit.starts_with('@')) {
        const int uid = std::atoi(unit.c_str() + 1);
        if (const auto pole = inserted_.find(uid); local == 0 && pole != inserted_.end() && pole->second.markup >= 0)
            return pole->second.markup;
        const auto it = objectMarkup_.find({uid, local});
        return it == objectMarkup_.end() ? -1 : it->second;
    }
    for (const auto& u : units_)
        if (u.data.name == unit && local >= 0 && size_t(local) < u.data.col.markup.size()) return int(u.markupBase) + local;
    return -1;
}

void World::restore(const PlayerState& s, float camYaw, float camPitch) {
    player_.restore(s);
    health_.reset(); // full; save::apply then sets the saved health (setHealth)
    snapPlayerPose(camYaw, camPitch);
}

void World::snapPlayerPose(float camYaw, float camPitch) {
    prev_ = player_.state();
    cam_.yaw = camYaw;
    cam_.pitch = camPitch;
    updateCamera({}, 0);
    prevCam_ = cam_;
    updatePose(0, true);
}

} // namespace ou::game
