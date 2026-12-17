#include "app/game/PuzzleInspect.hpp"

#include "game/Chart.hpp"
#include "script/Vm.hpp"
#include <algorithm>
#include <bit>
#include <utility>

namespace ou::app {
using nlohmann::json;
using glm::vec3;
namespace {
json xyz(vec3 p) { return {p.x, p.y, p.z}; }
constexpr uint32_t green = 0xff66ff66, red = 0xff5050ff, cyan = 0xffffff20, yellow = 0xff20eaff;

// Snapshot the inventory in the scan, not at frame end: a clip can transfer the item in between.
// 0x6F3C60 tests alternatives. With an item in hand, 0x6F3BB0 never searches the stowed slots.
void inspectInventory(json& record, const game::World& w, const physics::Engagement& e) {
    const auto& rt = w.script();
    const auto* held = w.heldPortable() ? rt.find(w.heldPortable()) : nullptr;
    record["held_uid"] = w.heldPortable();
    if (held) record["held_name"] = held->name;
    for (const uint16_t id : e.needs) {
        const auto* name = rt.objectName(id);
        json option = {{"id", id}, {"source", name ? "unavailable" : "unresolved"}};
        if (name) {
            option["name"] = *name;
            if (held) {
                if (held->name == *name) option.update({{"source", "held"}, {"uid", held->uid}});
            } else {
                if (rt.playerObjects().contains(*name)) option["source"] = "gear";
                for (const int32_t uid : w.stowedPortables()) {
                    const auto* item = rt.find(uid);
                    if (!item || item->name != *name) continue;
                    option.update({{"source", "stowed"}, {"uid", uid}});
                    break;
                }
            }
        }
        record["required_any"].push_back(std::move(option));
    }
}

json inspectTrigger(const script::Object& o, const script::Runtime& rt) {
    const bool active = rt.playerTriggerActive(o);
    json trigger = {{"player_active", active}, {"tracks_lara", o.tracksLara}, {"added", o.added}};
    if (!active) trigger["inactive_reason"] = o.dead ? "dead" : "resident only";
    if (o.shape.kind == script::ShapeKind::Sphere) {
        trigger["shape"] = "sphere";
        trigger["radius"] = o.shape.radius;
    } else {
        const bool plane = o.shape.kind == script::ShapeKind::Plane;
        trigger["shape"] = plane ? "plane" : "box";
        trigger["half_extents"] = xyz(o.shape.half);
        if (plane) trigger["one_sided"] = o.shape.oneSided;
    }
    return trigger;
}
}

bool PuzzleInspect::watches(int32_t uid) const {
    return std::ranges::find(ids_, uid) != ids_.end();
}

void PuzzleInspect::line(vec3 a, vec3 b, uint32_t color) {
    lines.push_back({{a.x, a.y, a.z}, {b.x, b.y, b.z}, color});
}

void PuzzleInspect::cross(vec3 p, float r, uint32_t color) {
    for (int i = 0; i < 3; ++i) {
        vec3 d(0);
        d[i] = r;
        line(p - d, p + d, color);
    }
}

PuzzleInspect::PuzzleInspect(game::World& w, std::vector<int32_t> ids, const std::filesystem::path& path)
    : world_(w), ids_(std::move(ids)), out_(path, std::ios::out | std::ios::noreplace) {
    if (!out_) throw std::runtime_error("cannot create puzzle log (use a new path) " + path.string());
    previousCall_ = [this](int32_t from, int32_t to, int16_t vt) {
        if (previousCall_) previousCall_(from, to, vt);
        if (watches(from) || watches(to)) calls_.push_back({{"from", from}, {"to", to}, {"vt", vt}, {"script_tick", world_.script().ticks()}});
    };
    previousEvent_ = [this](const script::Event& e) {
        if (previousEvent_) previousEvent_(e);
        if (watches(e.source) || watches(e.target))
            events_.push_back({{"kind", script::eventName(e.kind)}, {"from", e.source}, {"to", e.target}, {"script_tick", e.tick}});
    };
    previousEngagement_ = [this](int32_t id, int section, const physics::Engagement& e, vec3 p, const char* result) {
        if (previousEngagement_) previousEngagement_(id, section, e, p, result);
        if (!watches(id)) return;
        const std::string_view reason(result);
        json record = {{"uid", id}, {"section", section}, {"kind", e.kind}, {"segment", e.segment}, {"centre", xyz(p)}, {"shape", e.shape},
                       {"radius", e.radius}, {"height", e.height}, {"heading", e.heading}, {"half_angle", e.half},
                       {"script_tick", world_.script().ticks()}, {"required_object_ids", e.needs}, {"result", result},
                       {"rejected", reason != "candidate" && reason != "selected"}};
        if (!e.needs.empty() || reason == "hands occupied") inspectInventory(record, world_, e);
        engagements_.push_back(std::move(record));
    };
    previousCall_.swap(w.script().onCall);
    previousEvent_.swap(w.script().onEvent);
    previousEngagement_.swap(w.onEngagement);
}

PuzzleInspect::~PuzzleInspect() {
    previousCall_.swap(world_.script().onCall);
    previousEvent_.swap(world_.script().onEvent);
    previousEngagement_.swap(world_.onEngagement);
}

bool PuzzleInspect::tick(const game::Actions& a, const std::vector<std::string>& sounds) {
    auto& w = world_;
    const auto& s = w.player().state();
    const auto& rt = w.script();
    lines.clear();
    overlay.clear();
    json row = {{"tick", w.ticks()}, {"chapter", w.chapter}, {"unit", w.units().empty() ? "" : w.currentUnit().data.name},
                {"checkpoint", w.checkpoint() ? w.checkpoint()->id : 0}, {"checkpoint_saved", !w.checkpointSave().empty()},
                {"overlay_units", rt.overlayUnits()}, {"rain_soak", rt.weather().rainSoak()},
                {"use", a.interact}, {"grapple", a.grapple}, {"prompt", w.prompt().uid}, {"in_use", w.inUse()}, {"scanning", w.senseScans()},
                {"player", xyz(s.pos)}, {"clip", s.clip}, {"camera", xyz(w.camera().position)}, {"look_at", xyz(w.camera().target)},
                {"camera_type", w.activeCameraType()},
                {"gear", rt.playerObjects()}, {"held", w.heldPortable()}, {"stowed", w.stowedPortables()}, {"sounds", sounds},
                {"treasures", w.found[size_t(game::PickupKind::Treasure)]}, {"health_packs", w.found[size_t(game::PickupKind::HealthPack)]},
                {"relics", w.found[size_t(game::PickupKind::Relic)]},
                {"grapple_target", s.grappleUid}, {"attached", s.grappleContact()}, {"rope", s.ropeLength},
                {"pulled", w.lastPulled()}, {"active_bodies", w.physics().activeBodyCount()}};
    row["script_tick"] = rt.ticks();
    row["used"] = rt.used();
    row["treasure_hunt"] = w.treasureHunt;
    row["autosave_requests"] = w.autosaveRequests();
    for (const auto& post : rt.playerAnimPosts())
        row["player_anim_posts"].push_back({{"message", post.message}, {"pattern", post.pattern}});
    row["input_mask"] = game::chart::inputMask(a);
    if (!w.units().empty()) row["unit_origin"] = xyz(w.currentUnit().offset);
    row["move"] = {a.move.x, a.move.y};
    row["yaw"] = s.yaw;
    row["pitch"] = s.pitch;
    row["clip_seconds"] = s.clipTime;
    for (const auto& pk : w.pickedUp())
        row["pickups"].push_back({{"uid", pk.id}, {"kind", game::pickupKindName(pk.kind)}, {"clip_frame", s.clipTime * 30}});
    row["upper_clip"] = w.upperClip();
    row["upper_weight"] = w.flinch().weight;
    if (w.heldPortable() || w.inUse() || s.grappleUid || s.state == game::State::Block) {
        // Match the PC trace's segment IDs, including the seafloor key's HInfo marker parent.
        for (int segment : {6, 11, 55, 71, 80})
            if (const auto point = w.boneWorld(segment)) row["contact_bones"][std::to_string(segment)] = xyz(*point);
    }
    if (s.grappleUid) row["rope_anchor"] = xyz(s.grappleAnchor);
    if (s.state == game::State::Jump) {
        row["jump_query"] = s.jumpQuery;
        if (s.jumpAimed && size_t(s.aimMarkup) < w.collision().markup.size())
            row["jump_target"] = {{"markup", w.collision().markup[size_t(s.aimMarkup)].id}, {"segment", s.aimSeg},
                                  {"distance", s.aimT}, {"class", s.aimClass}, {"flags", s.aimFlags}, {"seconds_left", s.aimLeft}};
    }
    if (s.state == game::State::GrapplePull ||
        (s.state == game::State::GrappleThrow && s.grappleKind == game::GrappleKind::Mounted)) {
        const auto& tuning = w.anims().grapple;
        const auto target = w.grappleTargetNow(s.grappleUid);
        const bool enabled = !target || target->pullable;
        const float scale = target ? target->forceScale : 1.0f;
        row["pull"] = {{"origin", xyz(w.player().mountedOrigin())},
                       {"ticks", s.stroke.ticks}, {"rest_ticks", s.stroke.slow}, {"pitch", s.stroke.pitch},
                       {"carrier_speed", s.stroke.carrierSpeed},
                       {"effort", s.stroke.effort}, {"weights", s.blendWeights}, {"scale", scale},
                       {"next_force", s.stroke.ticks ? tuning.pullForce(s.stroke.ticks - 1) * scale : 0.0f},
                       {"condition", !s.grappleContact() ? "in flight" : !enabled ? "disabled" :
                                     !w.player().mountedPullable() ? "standing on target" :
                                     s.stroke.slow > tuning.pullTicks ? "release interact" :
                                     s.ropeLength <= tuning.pullDistance ? "too close" : s.stroke.ticks ? "pulling" : "ready"}};
    }
    std::vector<game::World::GrappleCheck> checks;
    const auto offered = w.grappleTarget(&checks);
    row["offered"] = offered ? offered->uid : 0;
    for (const auto& c : checks)
        if (watches(c.uid))
            row["target_tests"].push_back({{"uid", c.uid}, {"reason", c.reason}, {"distance", c.distance}, {"range", c.range},
                                           {"throw_distance", c.throwDistance}, {"tier", c.tier},
                                           {"facing_deg", c.facing}, {"camera_deg", c.camera}, {"elevation_deg", c.elevation}});
    for (const auto& r : engagements_) {
        const auto& p = r.at("centre");
        cross({p[0], p[1], p[2]}, 35, r.at("rejected").get<bool>() ? red : r.at("result") == "selected" ? green : yellow);
    }
    row["engagements"] = std::exchange(engagements_, json::array());
    row["calls"] = std::exchange(calls_, json::array());
    if (!events_.empty()) row["events"] = std::exchange(events_, json::array());
    for (const auto& [key, count] : rt.failures())
        if (watches(key.first)) row["failures"].push_back({{"uid", key.first}, {"reason", key.second}, {"total", count}});
    for (const auto& clip : w.objectClips())
        if (watches(clip.uid)) row["animations"].push_back({{"uid", clip.uid}, {"section", clip.section}, {"clip", clip.clip}, {"seconds", clip.t}});
    for (const auto& [key, c] : rt.clocks())
        if (watches(int32_t(key >> 32))) row["timers"].push_back({{"uid", int32_t(key >> 32)}, {"offset", uint32_t(key)}, {"state", c.state},
                                                                  {"elapsed", c.elapsed}, {"alarm", c.alarm}, {"fired", c.fired}});
    for (const auto& [key, c] : rt.sensors())
        if (watches(int32_t(key >> 32))) row["sensors"].push_back({{"uid", int32_t(key >> 32)}, {"offset", uint32_t(key)}, {"anchor", c.anchor},
                                                                   {"marker", c.marker}, {"enabled", c.enabled}, {"inside", c.inside}});
    for (const auto& d : w.collision().dynamics) {
        if (!watches(d.id) || !d.shape) continue;
        row["colliders"].push_back({{"uid", d.id}, {"origin", xyz(vec3(d.transform[3]))}, {"faces", d.shape->faces.size()}});
        const auto at = [&](size_t n) { return vec3(d.transform * glm::vec4(d.shape->vertices[n], 1)); };
        for (const auto& f : d.shape->faces)
            for (int i = 0; i < 3; ++i) line(at(f.v[i]), at(f.v[(i + 1) % 3]), cyan);
    }
    for (int32_t id : ids_) {
        const auto* o = rt.find(id);
        auto& obj = row["objects"][std::to_string(id)];
        obj["loaded"] = o != nullptr;
        obj["collected"] = w.collected.contains(id);
        if (!o) {
            overlay.push_back("Puzzle " + std::to_string(id) + " unloaded");
            last_.erase(id);
            continue;
        }
        const vec3 p = w.objectOrigin(id).value_or(o->pos);
        obj.update({{"unit", o->unit}, {"name", o->name}, {"state", o->state}, {"position", xyz(p)}, {"hidden", o->hidden},
                    {"dead", o->dead}, {"inside", o->inside}, {"first_in", o->firstIn}, {"holds", o->holds}, {"links", o->links},
                    {"inserted_in", w.insertedIn(id)}, {"set", o->engagement}, {"clip_seconds", o->t}, {"reset_seconds", o->resetAfter}});
        obj["hidden_groups"] = o->hiddenGroups;
        obj["loose"] = o->loose;
        if (const auto body = w.physics().looseMotion(id))
            obj["motion"] = {{"com", xyz(body->com)}, {"velocity", xyz(body->vel)}, {"angular_velocity", xyz(body->spin)}};
        if (const auto phase = w.breakablePhase(id)) obj["broken"] = *phase == game::World::BreakPhase::Broken;
        obj["interaction_disabled"] = o->interactionDisabled;
        if (o->kind == script::Kind::Volume || o->kind == script::Kind::Plane) obj["trigger"] = inspectTrigger(*o, rt);
        if (o->kind == script::Kind::Door) obj["door_open"] = o->state == 2;
        if (o->kind == script::Kind::Switch) obj["switch_used"] = o->state == 2;
        if (o->script) obj["script_fields"] = o->script->fields;
        if (o->graph) {
            const auto& g = *o->graph;
            obj["graph"] = {{"state", g.state}, {"transition", g.transition}, {"frames", g.frames}, {"clip_seconds", g.t}};
            if (const auto& graph = g.set->graph) {
                if (size_t(g.state) < graph->states.size()) {
                    const auto& state = graph->states[size_t(g.state)];
                    obj["graph"]["state_id"] = state.index;
                    // Same mask test as Runtime::graphAccepts, in one pass. Don't run the random transition picker.
                    uint32_t mask = 0;
                    if (g.transition < 0)
                        for (const auto ti : state.out) mask |= graph->transitions[ti].mask;
                    obj["graph"]["accepts"] = {{"use", bool(mask & formats::kStimulusUse)}, {"insert", bool(mask & formats::kStimulusInsert)},
                                                {"remove", bool(mask & formats::kStimulusRemove)}, {"pickup", bool(mask & formats::kStimulusPickup)}};
                }
                if (rt.used() == id && g.usedSwimPattern != UINT16_MAX) obj["graph"]["used_swim_pattern"] = g.usedSwimPattern;
                if (size_t(g.transition) < graph->transitions.size()) obj["graph"]["transition_id"] = graph->transitions[size_t(g.transition)].index;
            }
            if (size_t(g.clip) < g.set->names.size()) obj["graph"]["clip"] = g.set->names[size_t(g.clip)];
        }
        if (o->spline) obj["path"] = {{"playing", o->spline->playing}, {"frame", o->spline->t}, {"target", o->spline->target}};
        if (o->joint) {
            obj["joint"] = {{"position", o->joint->position}, {"speed", o->joint->speed}, {"prismatic", o->joint->prismatic}};
            for (const auto& r : o->joint->ranges)
                obj["joint"]["watches"].push_back({{"id", r.id}, {"axis", r.axis}, {"joint", r.joint}, {"min", r.lo}, {"max", r.hi}, {"inside", r.inside}});
        }
        if (const auto* j = w.pressurePlate(id)) {
            obj["plate"] = {{"position", j->x}, {"speed", j->v}, {"min", j->lo}, {"max", j->hi}, {"axis", xyz(j->axis)},
                            {"pivot", xyz(j->pivot)}, {"mass", j->mass}, {"force", j->force}, {"motor_speed", j->speed}};
            line(j->pivot + j->axis * j->lo, j->pivot + j->axis * j->hi, yellow);
        }
        if (auto g = w.grappleTargetNow(id)) {
            obj["anchor"] = xyz(g->pos);
            cross(g->pos, 70, offered && offered->uid == id ? green : yellow);
        }
        if (auto it = last_.find(id); it != last_.end()) line(it->second, p, yellow);
        last_[id] = p;
        const auto* states = w.uberState(id);
        if (states) obj["sections"] = *states;
        overlay.push_back("Puzzle " + std::to_string(id) + " " + o->name + " state " + std::to_string(o->state)
                          + (o->inside ? " inside" : "") + (states ? " sections " + obj["sections"].dump() : "")
                          + (o->joint ? " joint " + std::to_string(o->joint->position) : ""));
        const auto* data = w.uberDefinition(id);
        if (!data) continue;
        for (size_t k = 0; k < data->joints.size(); ++k) {
            if (const auto* j = w.uberJoint(id, int(k))) {
                obj["joints"].push_back({{"index", k}, {"hinge", j->hinge}, {"axis", xyz(j->axis)}, {"pivot", xyz(j->pivot)},
                                        {"x", j->x}, {"v", j->v}, {"limited", j->limited}, {"lo", j->lo}, {"hi", j->hi},
                                        {"mass", j->mass}, {"payload", j->payload}, {"counterweighted", j->counterweighted},
                                        {"linkedMotor", j->linkedMotor},
                                        {"motor", j->motor}, {"speed", j->speed}, {"force", j->force}});
                line(j->pivot - 160.f * j->axis, j->pivot + 160.f * j->axis, green);
                if (j->limited && !j->hinge) line(j->pivot + j->lo * j->axis, j->pivot + j->hi * j->axis, yellow);
            }
            if (const auto* j = w.uberSwing(id, int(k))) {
                const vec3 pivot(j->pose * glm::vec4(j->pivot, 1));
                for (int axis = 0; axis < 2; ++axis) {
                    const auto dir = glm::mat3(j->pose) * j->axis[axis];
                    obj["swings"].push_back({{"index", k}, {"axis", axis}, {"direction", xyz(dir)}, {"pivot", xyz(pivot)},
                                             {"limited", j->limited[axis]}, {"lo", j->lo[axis]}, {"hi", j->hi[axis]}});
                    line(pivot - 160.f * dir, pivot + 160.f * dir, j->limited[axis] ? yellow : green);
                }
            }
            if (const auto* j = w.uberJoint3(id, int(k)))
                obj["joints"].push_back({{"index", k}, {"x", xyz(j->x)}, {"v", xyz(j->v)}, {"mass", j->mass},
                                         {"lo", j->lo}, {"hi", j->hi}, {"limited", j->limited}, {"motor", j->motor}});
        }
        if (!states) continue;
        for (size_t k = 0; k < std::min(states->size(), data->sections.size()); ++k) {
            const auto state = states->at(k);
            const auto* live = w.uberSectionState(id, k);
            if (live) {
                json timing = {{"section", k}, {"state", live->state}, {"transition", live->transition},
                               {"elapsed_seconds", live->time}, {"removed", live->removed}, {"hidden_groups", live->hiddenGroups},
                               {"engagement_offset", live->engagement}, {"held_by_joint", live->held}, {"freed", live->freed}};
                if (live->transition >= 0) timing["duration_seconds"] = live->length;
                if (data->sections[k].takesDamage) timing["health"] = live->health;
                obj["section_details"].push_back(std::move(timing));
            }
            for (const auto& t : data->sections[k].transitions) {
                if (t.from != state) continue;
                json edge = {{"section", k}, {"to", t.to}, {"trigger", t.trigger}, {"param", t.param}, {"joint", t.joint}, {"anim", t.anim}};
                if (t.trigger == 1) edge["delay_seconds"] = std::bit_cast<float>(t.param);
                if (t.trigger == 18) edge["health_threshold"] = std::bit_cast<float>(t.param);
                if (t.trigger == 9) edge["conditions_met"] = w.uberHolds(id, t.conditions);
                if (t.range >= 0 && size_t(t.range) < data->params.size()) {
                    const auto& range = data->params[size_t(t.range)];
                    edge["range"] = {range.a, range.b};
                }
                for (const auto& c : t.conditions) {
                    const auto* other = w.uberSectionState(id, size_t(c.section));
                    edge["requires"].push_back({{"section", c.section}, {"kind", c.kind}, {"value", c.value},
                                                {"actual", other ? json(other->state) : json(nullptr)},
                                                {"met", w.uberHolds(id, {&c, 1})}});
                }
                obj["outgoing"].push_back(std::move(edge));
            }
            if (o->name != "sa_uo_light_beams" || (state != 2 && state != 3)) continue;
            // Bhogavati's lit sections use marker pairs 10/11, 20/21, ... The long variant ends at +2.
            const int start = 10 * (int(k) + 1);
            const auto from = w.uberSectionMarker(id, int(k), start);
            const auto to = w.uberSectionMarker(id, int(k), start + (state == 3 && k != 4 ? 2 : 1));
            if (!from || !to) {
                obj["missing_beam_markers"].push_back(k);
                continue;
            }
            obj["beams"].push_back({{"section", k}, {"from", xyz(*from)}, {"to", xyz(*to)}});
            line(*from, *to, yellow);
        }
    }
    out_ << row.dump() << '\n';
    if (a.interact || a.grapple) out_.flush();
    return bool(out_);
}
} // namespace ou::app
