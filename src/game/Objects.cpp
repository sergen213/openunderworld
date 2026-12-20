// World <-> src/physics: collision of scripted objects (doors, push blocks) and rigid-body hinge doors.
// Evidence and inferences: docs/formats/PHYSICS.md.
#include "game/Chart.hpp"
#include "game/Game.hpp"
#include "script/Vm.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cstring>
#include <bit>
#include <chrono>

namespace ou::game {
namespace {
// 0x4A5220 health.8 uses the two integer properties (0x1D, 0x1E) and
// converts their ratio with ftol. A relic can change the maximum at runtime.
uint32_t healthPercent(uint32_t current, uint32_t maximum) {
    return maximum ? uint32_t(uint64_t(current) * 100 / maximum) : 0;
}

// 0x4D7ED0 UberObject_CreateLinkJoint: a prismatic driver turns a hinge by degrees per world unit.
float linkRatio(const formats::UberJoint& link, const physics::Joint1& a, const physics::Joint1& b) {
    return !a.hinge && b.hinge ? glm::radians(link.ratio) : link.ratio;
}

// Use the authored endpoints even after the link parts or the motor is disabled.
bool sliderPair(const formats::UberObjectData& data, int32_t index, bool powered) {
    const auto slider = [&](int32_t k) {
        return size_t(k) < data.joints.size() && data.joints[k].type == 2;
    };
    return slider(index) && std::ranges::any_of(data.joints, [&](const auto& link) {
        return link.type == 11 && (link.link1 == index || link.link2 == index) && slider(link.link1) && slider(link.link2) &&
               bool((data.joints[link.link1].flags | data.joints[link.link2].flags) & 2) == powered;
    });
}

// A free world slider carries the object's hinged grapple ring. The other
// handles on authored gear trains and counterweights use their own links.
int32_t ringRail(const formats::UberObjectData& data) {
    for (const auto& hinge : data.joints) {
        if (hinge.type != 0 || (hinge.flags & 2) || hinge.bodyA < 0 ||
            size_t(hinge.bodyB) >= data.sections.size() || data.sections[hinge.bodyB].model != 0) continue;
        for (size_t i = 0; i < data.joints.size(); ++i) {
            const auto& rail = data.joints[i];
            if (rail.type == 2 && rail.bodyA < 0 && rail.bodyB == hinge.bodyA && !(rail.flags & 2) &&
                !sliderPair(data, int32_t(i), false) && !sliderPair(data, int32_t(i), true)) return int32_t(i);
        }
    }
    return -1;
}

// Detached hinge children keep the same gravity as the sliding section.
// A separate loose-body gravity lets a 25 kg ring outrun its 400 kg parent.
bool leavesRail(const formats::UberObjectData& data, int32_t section) {
    const int32_t carrier = ringRail(data);
    for (size_t i = 0; i < data.joints.size(); ++i) {
        const auto& rail = data.joints[i];
        if (rail.bodyB < 0 || (int32_t(i) != carrier && !sliderPair(data, int32_t(i), false))) continue;
        if (rail.bodyB == section || std::ranges::any_of(data.joints, [&](const auto& child) {
                return child.type == 0 && child.bodyA == rail.bodyB && child.bodyB == section;
            })) return true;
    }
    return false;
}

// A freely driven rigid hinge. tru.exe 0x6B6440 builds the joint from marker 0 and
// enables the authored motor. The script can still lock it with multibody 75.
bool drivenHinge(const script::Object& o, const physics::ObjectPhysics& p) {
    return o.kind == script::Kind::Scripted && p.physClass == physics::kClassRigidBody && p.markers.size() == 1 &&
           p.markers[0].kind == 0 && !p.jointLimitOn && p.jointMotor.on;
}


// A rigid body (class 34) whose first model marker is a cylindrical joint (kind 2: l4_ballcourt's ca_rb_wall_hpole_door):
// it slides along the marker's Z within its `multibody` 77 limit 1 (units) instead of swinging [O decomp 0x4A5C40 Joint_ConvertLimitValue /
// 0x4A5D90 Joint_GetLimitValueByType: limit 1 of joint type 2 is linear; I: marker kind = joint type].
bool cylinderDoor(const physics::ObjectPhysics& p) {
    return p.physClass == physics::kClassRigidBody && !p.markers.empty() && p.markers[0].kind == 2;
}

// [I] Opening angle of a rigid-body hinge door. tru.exe couples it to the lever's joint every tick (l4_ballcourt lever
// 6502 fn 2/3: door limit = lever angle + 2 degrees); we do not run that loop and swing the door fully open instead.
constexpr float kDoorOpen = 80.0f * 3.14159265f / 180.0f;

glm::mat4 introModel(const script::Object& o) { // T * Rx * Ry * Rz, as the intros (formats::introMatrix)
    return glm::translate(glm::mat4(1), o.pos) * glm::rotate(glm::mat4(1), o.rot.x, {1, 0, 0}) *
           glm::rotate(glm::mat4(1), o.rot.y, {0, 1, 0}) * glm::rotate(glm::mat4(1), o.rot.z, {0, 0, 1});
}

// 0x6B6440 builds an atom per model and a joint per marker. A fixed base (kind 8)
// with world-linked siblings is not an articulated door: each joint releases separately.
bool fixedAssembly(const physics::ObjectPhysics* p) {
    return p && p->physClass == physics::kClassRigidBody && p->markers.size() > 1 && p->markers.size() <= 16 &&
           p->markers.front().kind == 8 && std::ranges::all_of(p->markers, [](const auto& m) {
               return m.link == -1 && (m.kind == 8 || m.kind == 0);
           });
}

// Scene keys beside the intro uids: Lara's ragdoll; chunk piece k of enemy `uid` as a loose body.
constexpr int32_t kLaraRagdoll = -1;
int32_t pieceId(int32_t uid, size_t k) { return -(uid * 64 + int32_t(k) + 1); }
// ... and section k of uber object `uid` as a loose body (uberFreeSection); uber objects have no chunk pieces.
int32_t sectionId(int32_t uid, size_t k) { return pieceId(uid, k); }

} // namespace

const physics::ObjectPhysics* World::objectPhysics(const std::string& name) {
    auto it = objectPhysics_.find(name);
    if (it == objectPhysics_.end()) {
        std::shared_ptr<const physics::ObjectPhysics> p;
        try {
            if (const auto* drm = objectDrm(name)) p = std::make_shared<physics::ObjectPhysics>(physics::loadObjectPhysics(*drm));
        } catch (const cdc::FormatError& e) {
            warnings.push_back(name + ": " + e.what());
        }
        it = objectPhysics_.emplace(name, std::move(p)).first;
    }
    return it->second.get();
}

// HInfo marker `id` of an object in the world: intro transform * its segment's bind frame * the marker frame (0x46DF20 HInfo_GetMarkerMatrix).
// A loose body's marker rides its pose (the floating yacht's stern marker 13, where 030_med_yacht's end puts Lara).
std::optional<glm::mat4> World::markerFrame(const script::Object& o, int id) {
    const physics::ObjectPhysics* p = objectPhysics(o.name);
    if (!p) return std::nullopt;
    for (const auto& m : p->hmarkers)
        if (m.id == id) {
            const glm::mat4 segment = size_t(m.segment) < p->segments.size() ? p->segments[size_t(m.segment)] : glm::mat4(1);
            return glm::translate(glm::mat4(1), o.offset) * introModel(o) * (o.loose ? o.body : glm::mat4(1)) * segment * glm::translate(glm::mat4(1), m.pos) *
                   glm::rotate(glm::mat4(1), m.rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), m.rot.y, {0, 1, 0}) *
                   glm::rotate(glm::mat4(1), m.rot.z, {0, 0, 1});
        }
    return std::nullopt;
}

// A script object's world frame. Anchored by instance 23 (script::Runtime::anchor): its host's frame at the host's HInfo
// marker (on the marker's bone as the host's anim-graph clip poses it, else its bind frame; a host without that marker,
// e.g. a model-less dispatcher, gives its own frame), hosts followed up their chain. Else the intro under its unit offset with its body.
glm::mat4 World::objectFrame(const script::Object& o, int depth) {
    if (const auto a = depth < 8 ? script_.anchor(o.uid) : std::nullopt)
        if (const script::Object* host = script_.find(a->first); host && host != &o) {
            glm::mat4 f = objectFrame(*host, depth + 1);
            if (const physics::ObjectPhysics* p = objectPhysics(host->name))
                for (const auto& m : p->hmarkers)
                    if (m.id == a->second) {
                        glm::mat4 segment = size_t(m.segment) < p->segments.size() ? p->segments[size_t(m.segment)] : glm::mat4(1);
                        // an uber host's bone as its section's clip poses it now (poseShotOnly's rule: the section drawn as
                        // model 0), an anim-graph host's as its graph clip does
                        if (const auto data = uberData_.find(host->uid); data != uberData_.end() && data->second)
                            for (size_t k = 0; k < data->second->sections.size(); ++k)
                                if (data->second->sections[k].model == 0) {
                                    if (const auto posed = uberSectionMatrices(host->uid, int32_t(k)).second; size_t(m.segment) < posed.size())
                                        segment = posed[size_t(m.segment)];
                                    break;
                                }
                        if (const auto& g = host->graph; g && g->clip >= 0 && g->set && g->set->skeleton &&
                                                         size_t(g->clip) < g->set->clips.size() &&
                                                         size_t(m.segment) < g->set->skeleton->bones.size()) {
                            const auto bones = anim::worldMatrices(*g->set->skeleton,
                                                                   anim::sample(g->set->clips[size_t(g->clip)], *g->set->skeleton, g->t, g->loop));
                            segment = bones[size_t(m.segment)];
                        }
                        f = f * segment * glm::translate(glm::mat4(1), m.pos) * glm::rotate(glm::mat4(1), m.rot.x, {1, 0, 0}) *
                            glm::rotate(glm::mat4(1), m.rot.y, {0, 1, 0}) * glm::rotate(glm::mat4(1), m.rot.z, {0, 0, 1});
                        break;
                    }
            return f;
        }
    return glm::translate(glm::mat4(1), o.offset) * introModel(o) * o.body;
}

// Objects hung on another script object's marker ride it (their body follows: drawn, collided with and found there).
void World::poseAnchored() {
    for (const auto& [uid, a] : script_.anchors()) {
        const script::Object* o = script_.find(uid);
        // shot-only shapes (the kraken room's chain links) are posed by poseShotOnly
        if (!o || !script_.find(a.first) || std::ranges::any_of(shotOnly_, [&](const auto& d) { return d.id == uid; })) continue;
        script_.setBody(uid, glm::inverse(glm::translate(glm::mat4(1), o->offset) * introModel(*o)) * objectFrame(*o));
    }
}

namespace {

// Carryable objects: native base `portablebase` (l1_kraken_entrance weights ms_pt_weight_c, base 3937 vt 20).
bool portable(const script::Object& o) {
    if (!o.script) return false;
    for (const auto* t = o.script->program->type(o.script->typeId); t; t = o.script->program->type(t->superId))
        if (!t->nativeName.empty()) return t->nativeName == "portablebase";
    return false;
}

// Scripted objects that gain collision after their constructor / a pull: pressure plates and loose rigid bodies.
bool lateCollider(const script::Object& o) { return (o.joint && o.joint->prismatic) || o.loose; }
bool hitGatedGraph(const script::Object& o) {
    return o.graph && o.graph->set->graph &&
           std::ranges::any_of(o.graph->set->graph->transitions, [](const auto& t) { return !t.events.empty(); });
}
// Two bodies of one rigid-body object closing on each other: a class-34 object whose model carries two prismatic
// joint markers (kind 2) and a link marker (kind 11, +0x24 linkedJoint = the joint it copies) — ca_rb_crusher_slim, the Xibalba
// crush room's six jaw pairs [O data: model 0 = the jaw on marker 0's side with the 12345 kill plate on its face, model
// 1 = its mirror image on marker 1's side; bind pose = closed, 68 units apart; joint limit 0..900]. Each body slides
// along its marker's Z axis (as the single-marker bodies, tickJoints) by the joint position. [I] that the instance
// builds one body per model and that the link keeps both at the same travel (0x6B6440 RigidObject_CreatePhysics not traced for kind 11).
std::optional<std::array<vec3, 2>> linkedJaws(const physics::ObjectPhysics* p) {
    if (!p || p->physClass != physics::kClassRigidBody || std::ranges::count(p->markers, 2u, &physics::Marker::kind) != 2 ||
        std::ranges::count(p->markers, 11u, &physics::Marker::kind) != 1)
        return std::nullopt;
    std::array<vec3, 2> axes{};
    size_t k = 0;
    for (const auto& m : p->markers)
        if (m.kind == 2)
            axes[k++] = vec3((glm::rotate(glm::mat4(1), m.rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), m.rot.y, {0, 1, 0}) *
                              glm::rotate(glm::mat4(1), m.rot.z, {0, 0, 1}))[2]);
    return axes;
}

// tru.exe drives the prismatic joints by velocity (0x6B66B4, 0x6B6A96)
// and links the two (0x6A89B7). Our jaws are kinematic, so Jolt cannot
// stall their motors on a trapped sliding block. Limit their combined
// stroke to the available clearance; leave pushing the block to Jolt.
float closingTravel(const World& world, const auto& colliders, const script::Object& o, const std::array<vec3, 2>& axes, float target) {
    if (glm::dot(axes[0], axes[1]) >= 0) return target; // only opposing sliders
    const float current = o.joint->position;
    const float rate = glm::length(axes[0] - axes[1]);
    const vec3 x = (axes[0] - axes[1]) / rate;
    const vec3 y = glm::normalize(glm::cross(std::abs(x.z) < 0.9f ? vec3(0, 0, 1) : vec3(0, 1, 0), x));
    const glm::mat3 local = glm::transpose(glm::mat3(x, y, glm::cross(x, y)));
    struct Span { vec3 lo{1e30f}, hi{-1e30f}; };
    const auto project = [](Span& span, const collision::CollisionMesh& shape, const glm::mat3& basis,
                            const glm::mat4& transform, vec3 offset = {}) {
        const vec3 origin = basis * (vec3(transform[3]) - offset);
        const glm::mat3 rotation = basis * glm::mat3(transform);
        for (const vec3& v : shape.vertices) {
            const vec3 p = origin + rotation * v;
            span.lo = glm::min(span.lo, p);
            span.hi = glm::max(span.hi, p);
        }
    };
    // Measure the gap at bind, so repeated contacts cannot accumulate
    // rounding error and a save needs no extra state.
    Span left, right;
    const auto& solids = world.collision().dynamics;
    for (size_t i = 0; i < colliders.size(); ++i) {
        const auto& c = colliders[i];
        if (c.uid == o.uid && solids[i].shape)
            project(c.jaw ? left : right, *solids[i].shape, local, c.frame);
    }
    const float gap = right.lo.x - left.hi.x;
    const glm::mat3 basis = local * glm::transpose(glm::mat3(introModel(o)));
    for (const auto& d : solids) {
        if (!d.shape || !world.slide(d.id)) continue;
        Span block;
        project(block, *d.shape, basis, d.transform, o.pos);
        const float travel = 0.5f * current * rate;
        if (block.lo.x >= right.lo.x + travel || block.hi.x <= left.hi.x - travel ||
            block.lo.y >= std::min(left.hi.y, right.hi.y) || block.hi.y <= std::max(left.lo.y, right.lo.y) ||
            block.lo.z >= std::min(left.hi.z, right.hi.z) || block.hi.z <= std::max(left.lo.z, right.lo.z)) continue;
        const float stop = (block.hi.x - block.lo.x - gap) / rate;
        if (stop >= current) return current;
        target = std::max(target, stop);
    }
    return target;
}

size_t lateColliders(const script::Runtime& rt) {
    return size_t(std::count_if(rt.objects().begin(), rt.objects().end(), lateCollider));
}

} // namespace

const cdc::Drm* World::objectDrm(const std::string& name) {
    auto drm = objectDrms_.find(name);
    if (drm == objectDrms_.end()) {
        std::shared_ptr<const cdc::Drm> parsed;
        if (const auto* bf = script_.bigfile()) parsed = bf->objectDrm(name);
        drm = objectDrms_.emplace(name, std::move(parsed)).first;
    }
    return drm->second.get();
}

// A resumed stroke applies its first impulse before stepPhysics runs.
// Rebuild the carried mass with the saved joints and whenever the hook changes.
void World::syncGrappleLoads(const script::Object& object, UberRuntime& rt, const formats::UberObjectData& data) {
    const auto& s = player_.state();
    const bool attached = s.grappleContact() == object.uid || releasingHook_ == object.uid;
    for (auto& [index, j] : rt.joints) {
        if (j.rail) {
            j.grappleLoaded = attached;
            if (j.hinge) {
                j.hookArm = vec3(0);
                j.payload = 0;
                if (attached)
                    if (const auto target = grappleTargetNow(object.uid, true)) {
                        j.hookArm = target->sight + s.grappleHitOffset - j.pivot;
                        j.payload = 5.0f;
                    }
                if (!j.payload) j.awakeFrames = j.sleepDelay;
            }
            continue;
        }
        if (!j.pairedSlider()) continue;
        j.grappleLoaded = attached;
        // 0x699450 GrappleRope_CreateBodies makes a 5 kg Anchor Body.
        // The hinged ring travels on this slider even with the rope off.
        j.payload = attached && index == uberModelJoint(object.uid) ? 5.0f : 0.0f;
        const auto body = data.joints[index].bodyB;
        for (const auto k : rt.fixed) {
            const auto& child = data.joints[k];
            if (child.bodyA == body && child.bodyB >= 0)
                if (const auto* p = uberSectionPhysics(object, size_t(child.bodyB))) j.payload += physics::massProps(*p).mass;
        }
        for (auto& [child, hinge] : rt.joints)
            if (hinge.hinge && data.joints[child].bodyA == body) {
                hinge.grappleLoaded = attached;
                j.payload += hinge.mass;
            }
    }
}

const formats::UberObjectData* World::prepareUber(const script::Object& o) {
    if (!script_.bigfile()) return nullptr;
    if (const auto it = uberData_.find(o.uid); it != uberData_.end()) return it->second ? &*it->second : nullptr;
    std::optional<formats::UberObjectData> data;
    if (const auto* drm = objectDrm(o.name)) {
        try { data = formats::loadUberObject(*drm); } catch (const cdc::FormatError&) { return nullptr; }
        if (data) {
             auto& rt = uberRuntime_[o.uid];
             rt.origin = o.pos;
             rt.sections.assign(data->sections.size(), {});
            for (size_t i = 0; i < rt.sections.size(); ++i)
                rt.sections[i].health = data->sections[i].health, rt.sections[i].engagement = data->sections[i].engagement;
            // The anim references' data (transition +0x28 animKind/+0x2A, actions 2 / 3): clips, patterns, model skeletons.
            auto& anims = uberAnims_[o.name];
            if (!anims) {
                auto set = std::make_shared<UberAnims>();
                for (const auto& e : anim::animList(*drm)) {
                    auto& clip = set->clips.emplace_back();
                    set->names.push_back(e.name);
                    for (const auto& sec : drm->sections)
                        if (sec.type == cdc::SectionType::Animation && sec.id == e.animId) {
                            try { clip = anim::decodeClip(sec.data); } catch (const cdc::FormatError&) {}
                            break;
                        }
                }
                set->patterns = anim::animPatterns(*drm);
                const auto models = formats::objectRenderModels(*drm);
                std::vector<std::string> warnings;
                for (auto& sk : anim::decodeSkeletons(*drm, warnings)) {
                    const auto shared = std::make_shared<const scene::Skeleton>(std::move(sk));
                    for (uint32_t m = 0; m < models.size(); ++m)
                        if (models[m] && models[m] == shared->renderModelId) set->skeletons[m] = shared;
                }
                // Looping steps (l7_yggdrasil_end's ar_ani_runestone_orbit_a: A_rotate1 turns its root 44.55 degrees
                // in 99 frames, B_rotate 75 in 100, C_rotate a whole turn): the root's last key against its first.
                set->rootStep.resize(set->clips.size());
                if (const auto sk = set->skeletons.find(0); sk != set->skeletons.end() && !sk->second->bones.empty())
                    for (size_t c = 0; c < set->clips.size(); ++c) {
                        const anim::Clip& clip = set->clips[c];
                        if (clip.keyCount < 2) continue;
                        const double last = clip.durationSeconds() * (clip.keyCount - 1) / clip.keyCount;
                        const glm::mat4 a = anim::worldMatrices(*sk->second, anim::sample(clip, *sk->second, 0, false))[0];
                        const glm::mat4 b = anim::worldMatrices(*sk->second, anim::sample(clip, *sk->second, last, false))[0];
                        float most = 0;
                        for (int k = 0; k < 4; ++k) most = std::max(most, glm::length(vec3(a[k]) - vec3(b[k])) * (k < 3 ? 1000.0f : 1.0f));
                        if (most > 1.0f) set->rootStep[c] = b * glm::inverse(a); // 0.06 degrees or 1 unit
                    }
                anims = std::move(set);
            }
            rt.anims = anims;
        }
    }
    const auto [it, inserted] = uberData_.emplace(o.uid, std::move(data));
    (void)inserted;
    if (!it->second) return nullptr;
    uberStates_[o.uid].assign(it->second->sections.size(), 0xFFFFFFFFu);
    if (const auto saved = uberSaved_.find(o.uid); saved != uberSaved_.end()) { // a load: as saved, no events
        auto& rt = uberRuntime_[o.uid];
        const auto& j = saved->second;
        const auto& s = j.at("sections");
        if (s.size() == rt.sections.size()) {
             if (const auto p = j.find("origin"); p != j.end()) rt.origin = vec3(p->at(0), p->at(1), p->at(2));
            for (size_t i = 0; i < s.size(); ++i) {
                auto& sec = rt.sections[i];
                sec.state = s[i].at(0), sec.transition = s[i].at(1), sec.time = s[i].at(2), sec.length = s[i].at(3);
                if (const auto masks = j.find("hiddenGroups"); masks != j.end()) sec.hiddenGroups = masks->at(i);
                else {
                    // Before 0.78.1 no section mask was saved. Recover assignments without replaying events.
                    const auto& def = it->second->sections[i];
                    auto restoreMask = [&](uint32_t state) {
                        if (state < def.stateActions.size())
                            for (const auto& a : def.stateActions[state])
                                if (a.type == 8) sec.hiddenGroups = a.value;
                    };
                    restoreMask(def.defaultState);
                    // Shiva's hands return to the same idle state with or without their gems.
                    if (std::ranges::any_of(inserted_, [&](const auto& in) {
                            return in.second.receptacle == o.uid && in.second.section == int32_t(i);
                        }))
                        for (const auto& t : def.transitions)
                            if ((t.trigger == 20 && t.param == 5) || t.trigger == 22) restoreMask(t.to);
                    if (size_t(sec.transition) < def.transitions.size()) restoreMask(def.transitions[size_t(sec.transition)].from);
                    else restoreMask(uint32_t(sec.state));
                }
                if (s[i].size() >= 6) sec.health = s[i].at(4), sec.removed = s[i].at(5);
                if (s[i].size() >= 7) sec.engagement = s[i].at(6); // older saves: the section's starting set
                if (s[i].size() >= 11) {
                    sec.clip = s[i].at(7), sec.clipTime = s[i].at(8), sec.rate = s[i].at(9), sec.loop = s[i].at(10);
                    if (!rt.anims || sec.clip >= int32_t(rt.anims->clips.size())) sec.clip = -1;
                    if (s[i].size() >= 12) sec.model = s[i].at(11);
                    if (s[i].size() >= 15) { // 0.43: freed sections
                        sec.held = s[i].at(12), sec.freed = s[i].at(13);
                        const auto at = s[i].at(14).get<std::array<float, 16>>();
                        std::memcpy(&sec.freedAt[0][0], at.data(), sizeof(at));
                        if (s[i].size() >= 16) { // a stepping loop's root motion (absent: none)
                            const auto carry = s[i].at(15).get<std::array<float, 16>>();
                            std::memcpy(&sec.carry[0][0], carry.data(), sizeof(carry));
                        }
                        if (s[i].size() >= 17) { // the hinge a freed section hangs by (absent: none)
                            const auto h = s[i].at(16).get<std::array<float, 10>>();
                            sec.hangsOn = int32_t(h[0]), sec.hang.pivot = vec3(h[1], h[2], h[3]), sec.hang.axis = vec3(h[4], h[5], h[6]);
                            sec.hang.lo = h[7], sec.hang.hi = h[8], sec.hang.limited = h[9] != 0;
                        }
                    }
                    else if (sec.state >= 0 && size_t(sec.state) < it->second->sections[i].stateActions.size())
                        for (const auto& a : it->second->sections[i].stateActions[size_t(sec.state)]) // 0.37 saves: the
                            if (a.type == 1) uberAction(o.uid, i, a);                                     // state's model
                } else if (sec.state >= 0 && size_t(sec.state) < it->second->sections[i].stateActions.size()) {
                    for (const auto& a : it->second->sections[i].stateActions[size_t(sec.state)]) // older saves: the state's
                        if (a.type == 1 || a.type == 2 || a.type == 3) uberAction(o.uid, i, a);  // own clip and model
                }
                if (sec.state >= 0) uberStates_[o.uid][i] = uint32_t(sec.state);
            }
            rt.fired = j.at("fired"), rt.commanded = j.at("commanded"), rt.intangible = j.value("intangible", false);
            rt.grappleOff = j.value("grappleOff", false);
            for (const auto& e : j.value("joints", nlohmann::json::array())) // state: x, v, limit, motor
                if (auto joint = makeUberJoint(o.uid, e.at(0).get<int32_t>())) {
                    joint->x = e.at(1), joint->v = e.at(2), joint->lo = e.at(3), joint->hi = e.at(4), joint->limited = e.at(5);
                    joint->speed = e.at(6), joint->force = e.at(7), joint->motor = e.at(8);
                    if (joint->onRail() && e.size() > 9) joint->awakeFrames = std::clamp(e.at(9).get<float>(), 0.0f, joint->sleepDelay);
                    rt.joints[e.at(0).get<int32_t>()] = *joint;
                }
            // Three-axis joints {index, x, v, lo, hi, limited, speed, force, motor (3 each), friction}. Saves before them
            // (up to 0.44) never simulated one: each stands where its record creates it, at rest.
            if (const auto j3 = j.find("joints3"); j3 != j.end()) {
                for (const auto& e : *j3)
                    if (auto joint = makeUberJoint3(o.uid, e.at(0).get<int32_t>())) {
                        for (size_t k = 0; k < 3; ++k) {
                            joint->x[int(k)] = e.at(1).at(k), joint->v[int(k)] = e.at(2).at(k), joint->lo[k] = e.at(3).at(k), joint->hi[k] = e.at(4).at(k);
                            joint->limited[k] = e.at(5).at(k), joint->speed[k] = e.at(6).at(k), joint->force[k] = e.at(7).at(k), joint->motor[k] = e.at(8).at(k);
                        }
                        joint->friction = e.at(9);
                        rt.joints3[e.at(0).get<int32_t>()] = *joint;
                    }
            } else {
                for (size_t k = 0; k < it->second->joints.size(); ++k)
                    if (const auto& jt = it->second->joints[k]; jt.type == 7 && jt.bodyB >= 0 && size_t(jt.bodyB) < rt.sections.size() &&
                                                                 !rt.sections[size_t(jt.bodyB)].removed)
                        if (auto joint = makeUberJoint3(o.uid, int32_t(k))) rt.joints3[int32_t(k)] = *joint;
                // ... except the push blocks, which those saves moved as a script offset: the joint stands there.
                if (auto* slide = !o.loose && o.offset != vec3(0) ? uberSlide(o.uid) : nullptr) {
                    slide->x = o.offset;
                    if (auto* moved = const_cast<script::Object*>(script_.find(o.uid))) moved->offset = vec3(0);
                }
            }
            for (const auto& e : j.value("links", nlohmann::json::array()))
                if (const auto k = e.get<int32_t>(); k >= 0 && size_t(k) < it->second->joints.size() && it->second->joints[size_t(k)].type == 11)
                    rt.links.emplace(k, 0.0f);
            for (const auto& e : j.value("linkOffsets", nlohmann::json::array()))
                if (const auto link = rt.links.find(e.at(0).get<int32_t>()); link != rt.links.end()) {
                    if (e.at(1).is_null()) link->second.reset();
                    else link->second = e.at(1).get<float>();
                }
            if (const auto pans = j.find("swings"); pans != j.end()) {
                for (const auto& e : *pans) {
                    const int32_t k = e.at(0);
                    if (auto pan = makeUberSwing(o.uid, k)) {
                        const auto pose = e.at(1).get<std::array<float, 16>>();
                        std::memcpy(&pan->pose[0][0], pose.data(), sizeof(pose));
                        for (int axis = 0; axis < 2; ++axis) {
                            pan->lo[axis] = e.at(2).at(axis), pan->hi[axis] = e.at(3).at(axis), pan->limited[axis] = e.at(4).at(axis);
                        }
                        rt.swings.emplace(k, *pan);
                    }
                }
            } else if (std::ranges::any_of(it->second->joints, [](const auto& jt) { return jt.type == 5; })) {
                // Older saves omitted the pans and any link whose second endpoint was created by a later section.
                // Only recreate those constraints. Re-entering the default states would replay unrelated events.
                for (size_t k = 0; k < it->second->sections.size(); ++k) {
                    const auto& sec = it->second->sections[k];
                    if (sec.defaultState >= sec.stateActions.size()) continue;
                    for (const auto& a : sec.stateActions[sec.defaultState]) {
                        if ((a.type != 9 && a.type != 12) || a.joint < 0) continue;
                        const auto& jt = it->second->joints[size_t(a.joint)];
                        if (jt.type == 5 || jt.type == 11) uberAction(o.uid, k, a);
                    }
                }
            }
            for (const auto& e : j.value("watches", nlohmann::json::array()))
                rt.watches.push_back({e.at(0).get<int32_t>(), e.at(1).get<int32_t>(), e.at(2).get<int32_t>(),
                                      e.at(3).get<uint32_t>(), e.at(4).get<bool>()});
            // Fixed joints. Saves before them followed every type-8 record by its data: each one whose body B is not
            // freed or removed counts as live.
            if (const auto f = j.find("fixed"); f != j.end()) {
                for (const auto& e : *f)
                    if (const int32_t k = e.get<int32_t>(); k >= 0 && size_t(k) < it->second->joints.size() && it->second->joints[size_t(k)].type == 8)
                        rt.fixed.insert(k);
            } else {
                for (size_t k = 0; k < it->second->joints.size(); ++k)
                    if (const auto& jt = it->second->joints[k]; jt.type == 8 && jt.bodyB >= 0 && size_t(jt.bodyB) < rt.sections.size() &&
                                                                 !rt.sections[size_t(jt.bodyB)].freed && !rt.sections[size_t(jt.bodyB)].removed)
                        rt.fixed.insert(int32_t(k)), rt.sections[size_t(jt.bodyB)].held = true;
            }
            syncGrappleLoads(o, rt, *it->second);
            uberSaved_.erase(saved);
            return &*it->second;
        }
        uberSaved_.erase(saved); // the object's data changed shape: start it afresh
    }
    for (size_t i = 0; i < it->second->sections.size(); ++i) // sections start in their default state (0x4D7550 UberSection_Update flag 1 -> 0x4D7440 UberSection_EnterState)
        if (!it->second->sections[i].stateOut.empty()) uberEnter(o.uid, i, it->second->sections[i].defaultState);
    return &*it->second;
}

nlohmann::json World::serializeUbers() const {
    nlohmann::json uber = nlohmann::json::object();
    for (const auto& [uid, j] : uberSaved_) uber[std::to_string(uid)] = j;
    for (const auto& [uid, rt] : uberRuntime_) {
        if (const auto d = uberData_.find(uid); d == uberData_.end() || !d->second) continue;
        nlohmann::json sections = nlohmann::json::array();
        for (const auto& s : rt.sections)
        {
            std::array<float, 16> at{};
            std::memcpy(at.data(), &s.freedAt[0][0], sizeof(at));
            sections.push_back({s.state, s.transition, s.time, s.length, s.health, s.removed, s.engagement, s.clip, s.clipTime, s.rate, s.loop, s.model,
                                s.held, s.freed, at});
            if (s.carry != glm::mat4(1) || s.hangsOn >= 0) {
                std::array<float, 16> carry{};
                std::memcpy(carry.data(), &s.carry[0][0], sizeof(carry));
                sections.back().push_back(carry);
            }
            if (s.hangsOn >= 0)
                sections.back().push_back(std::array<float, 10>{float(s.hangsOn), s.hang.pivot.x, s.hang.pivot.y, s.hang.pivot.z, s.hang.axis.x,
                                                                s.hang.axis.y, s.hang.axis.z, s.hang.lo, s.hang.hi, s.hang.limited ? 1.0f : 0.0f});
        }
        nlohmann::json& e = uber[std::to_string(uid)] = {{"sections", std::move(sections)}, {"fired", rt.fired}, {"commanded", rt.commanded},
                                                         {"intangible", rt.intangible}, {"grappleOff", rt.grappleOff}};
        for (const auto& s : rt.sections) e["hiddenGroups"].push_back(s.hiddenGroups); // a cleared mask also persists
         // While the room is absent, its frame isn't in the saved stream. Only detached poses need it;
         // normal joint coordinates are relative to their authored markers.
         if ((!rt.swings.empty() || std::ranges::any_of(rt.sections, [](const auto& s) { return s.freed || s.hangsOn >= 0; })) &&
             !script_.find(uid))
             e["origin"] = {rt.origin.x, rt.origin.y, rt.origin.z};
        nlohmann::json joints = nlohmann::json::array(), watches = nlohmann::json::array();
        for (const auto& [index, jt] : rt.joints) {
            joints.push_back({index, jt.x, jt.v, jt.lo, jt.hi, jt.limited, jt.speed, jt.force, jt.motor});
            if (jt.awakeFrames != jt.sleepDelay) joints.back().push_back(jt.awakeFrames);
        }
        for (const auto& w : rt.watches) watches.push_back({w.section, w.joint, w.range, w.mode, w.inside});
        e["joints"] = std::move(joints), e["links"] = nlohmann::json::array(), e["watches"] = std::move(watches);
        for (const auto& [index, offset] : rt.links) {
            e["links"].push_back(index); // older saves contained just the indices, all engaged at zero offset
            if (!offset) e["linkOffsets"].push_back({index, nullptr});
            else if (*offset != 0) e["linkOffsets"].push_back({index, *offset});
        }
        if (!rt.swings.empty()) {
            nlohmann::json swings = nlohmann::json::array();
            for (const auto& [index, jt] : rt.swings) {
                std::array<float, 16> pose{};
                std::memcpy(pose.data(), &jt.pose[0][0], sizeof(pose));
                swings.push_back({index, pose, std::to_array(jt.lo), std::to_array(jt.hi), std::to_array(jt.limited)});
            }
            e["swings"] = std::move(swings);
        }
        // only objects with a type-8 joint record carry the key
        if (std::ranges::any_of(uberData_.at(uid)->joints, [](const formats::UberJoint& j) { return j.type == 8; })) e["fixed"] = rt.fixed;
        // only objects with a type-7 joint record, or a gripped free section's joint (index joints.size() + section),
        // carry the key (other objects' saves are unchanged)
        if (!rt.joints3.empty() || std::ranges::any_of(uberData_.at(uid)->joints, [](const formats::UberJoint& j) { return j.type == 7; })) {
            nlohmann::json joints3 = nlohmann::json::array();
            for (const auto& [index, jt] : rt.joints3)
                joints3.push_back({index, std::array{jt.x.x, jt.x.y, jt.x.z}, std::array{jt.v.x, jt.v.y, jt.v.z}, std::to_array(jt.lo), std::to_array(jt.hi),
                                   std::to_array(jt.limited), std::to_array(jt.speed), std::to_array(jt.force), std::to_array(jt.motor), jt.friction});
            e["joints3"] = std::move(joints3);
        }
    }
    return uber;
}

nlohmann::json World::serializeObjects() const {
    auto uber = serializeUbers();
    // The physics scene (src/physics Scene::save, hex): a load continues the simulation bit for bit. Older saves lack it.
    std::string physics;
    // Between a chapter handoff and the first tick the scene still belongs to
    // the departing level. Keep the saved object state, not that contact cache.
    if (!playerUnit_.empty() || physics_.restorePending())
        for (const unsigned char c : physics_.save()) physics += "0123456789abcdef"[c >> 4], physics += "0123456789abcdef"[c & 15];
    nlohmann::json inserted = nlohmann::json::array(), slides = nlohmann::json::array();
    nlohmann::json insertedSections = nlohmann::json::array(); // uber receptacles' sections (0.36)
    for (const auto& [uid, in] : inserted_) {
        inserted.push_back({uid, in.receptacle});
        if (in.section >= 0) {
            auto& entry = insertedSections.emplace_back(nlohmann::json::array({uid, in.section}));
            if (in.relative)
                for (int c = 0; c < 4; ++c)
                    for (int r = 0; r < 3; ++r) entry.push_back((*in.relative)[c][r]);
        }
    }
    for (const auto& [uid, slide] : slides_) slides.push_back({uid, slide.x, slide.v});
    nlohmann::json out = {{"uber", std::move(uber)}, {"held", held_}, {"melee", serializeMelee()}, {"inserted", std::move(inserted)}, {"slides", std::move(slides)},
                          {"insertedSections", std::move(insertedSections)}, {"placed", placed_}, {"breakables", serializeBreakables()},
                          {"physics", {{"version", 1}, {"state", std::move(physics)}}}};
    if (auto hazards = serializeHazards(); !hazards.empty()) out["hazards"] = std::move(hazards); // only where there are any
    if (!stowed_.empty()) out["stowed"] = stowed_; // only when she has any
    if (releasingHook_) out["releasingHook"] = releasingHook_;
    if (const auto* o = held_ ? script_.find(held_) : nullptr; o && o->body != glm::mat4(1))
        for (int c = 0; c < 3; ++c)
            for (int r = 0; r < 3; ++r) out["heldRotation"].push_back(o->body[c][r]);
    return out;
}

void World::restoreObjects(const nlohmann::json& j) {
    glm::mat4 heldRotation(1);
    std::map<int32_t, nlohmann::json> saved;
    int32_t held = 0, releasingHook = 0;
    std::map<int32_t, Inserted> inserted;
    decltype(slides_) slides;
    std::set<int32_t> placed;
    std::string physicsState;
    if (j.is_object()) {
        try {
            const nlohmann::json uber = j.value("uber", nlohmann::json::object());
            for (const auto& [key, e] : uber.items()) {
                const auto& s = e.at("sections");
                 if (const auto p = e.find("origin"); p != e.end()) {
                     const auto origin = p->get<std::array<float, 3>>();
                     for (float x : origin)
                         if (!std::isfinite(x)) throw std::runtime_error("bad uber origin of " + key);
                 }
                if (const auto masks = e.find("hiddenGroups"); masks != e.end()) {
                    if (!masks->is_array() || masks->size() != s.size()) throw std::runtime_error("bad group count of " + key);
                    for (const auto& mask : *masks)
                        if (!mask.is_number_unsigned() || mask.get<uint64_t>() > UINT32_MAX) throw std::runtime_error("bad group mask of " + key);
                }
                for (const auto& sec : s) // validate the shape now: prepareUber reads it later (older saves: 4 / 5 entries)
                    if (!sec.is_array() || sec.size() < 4 || !sec[0].is_number_integer() || !sec[1].is_number_integer() ||
                        !sec[2].is_number() || !sec[3].is_number() || (sec.size() >= 6 && (!sec[4].is_number() || !sec[5].is_boolean())) ||
                        (sec.size() >= 7 && !sec[6].is_number_integer()) ||
                        (sec.size() >= 11 && (!sec[7].is_number_integer() || !sec[8].is_number() || !sec[9].is_number() || !sec[10].is_boolean())) ||
                        (sec.size() >= 12 && !sec[11].is_number_integer()))
                        throw std::runtime_error("bad uber section of " + key);
                (void)e.at("fired").get<uint64_t>(), (void)e.at("commanded").get<bool>(), (void)e.value("intangible", false);
                (void)e.value("grappleOff", false);
                if (e.contains("motion")) (void)e["motion"].at(0).get<float>(), (void)e["motion"].at(1).get<bool>();
                for (const auto& jt : e.value("joints", nlohmann::json::array())) {
                    (void)jt.at(0).get<int32_t>();
                    for (int k : {1, 2, 3, 4, 6, 7}) (void)jt.at(k).get<float>();
                    (void)jt.at(5).get<bool>(), (void)jt.at(8).get<bool>();
                }
                (void)e.value("links", nlohmann::json::array()).get<std::vector<int32_t>>();
                for (const auto& link : e.value("linkOffsets", nlohmann::json::array())) {
                    (void)link.at(0).get<int32_t>();
                    if (!link.at(1).is_null() && !std::isfinite(link.at(1).get<float>())) throw std::runtime_error("nonfinite joint link offset");
                }
                (void)e.value("fixed", nlohmann::json::array()).get<std::vector<int32_t>>();
                for (const auto& jt : e.value("joints3", nlohmann::json::array())) {
                    (void)jt.at(0).get<int32_t>(), (void)jt.at(9).get<float>();
                    for (int k : {1, 2, 3, 4, 6, 7}) (void)jt.at(size_t(k)).get<std::array<float, 3>>();
                    (void)jt.at(5).get<std::array<bool, 3>>(), (void)jt.at(8).get<std::array<bool, 3>>();
                }
                for (const auto& w : e.value("watches", nlohmann::json::array())) {
                    for (int k : {0, 1, 2}) (void)w.at(k).get<int32_t>();
                    (void)w.at(3).get<uint32_t>(), (void)w.at(4).get<bool>();
                }
                saved[std::stoi(key)] = e;
            }
            held = j.value("held", 0);
            releasingHook = j.value("releasingHook", 0);
            if (releasingHook < 0 || (releasingHook && !saved.contains(releasingHook))) throw std::runtime_error("bad releasing hook");
            if (held && j.contains("heldRotation")) {
                const auto a = j.at("heldRotation").get<std::array<float, 9>>();
                for (size_t k = 0; k < a.size(); ++k) {
                    if (!std::isfinite(a[k])) throw std::runtime_error("bad carried rotation");
                    heldRotation[int(k / 3)][int(k % 3)] = a[k];
                }
            }
            for (const auto& e : j.value("inserted", nlohmann::json::array())) { // older saves: none
                inserted[e.at(0).get<int32_t>()].receptacle = e.at(1).get<int32_t>();
                if (e.size() >= 5) slides[e.at(1).get<int32_t>()].x = e.at(4).get<float>(); // 0.34.0: the slide rode along
            }
            for (const auto& e : j.value("insertedSections", nlohmann::json::array()))
                if (const auto it = inserted.find(e.at(0).get<int32_t>()); it != inserted.end()) {
                    it->second.section = e.at(1).get<int>();
                    if (e.size() == 2) continue; // snap to the marker, or a save preceding the relative frame
                    if (e.size() != 14) throw std::runtime_error("bad portable attachment");
                    auto& m = it->second.relative.emplace(1);
                    for (int c = 0; c < 4; ++c)
                        for (int r = 0; r < 3; ++r) {
                            m[c][r] = e.at(size_t(2 + 3 * c + r)).get<float>();
                            if (!std::isfinite(m[c][r])) throw std::runtime_error("bad portable attachment");
                        }
                }
            for (const auto& e : j.value("slides", nlohmann::json::array())) {
                auto& slide = slides[e.at(0).get<int32_t>()];
                slide.x = e.at(1).get<float>();
                if (e.size() > 2) slide.v = e.at(2).get<float>();
                if (!std::isfinite(slide.x) || !std::isfinite(slide.v)) throw std::runtime_error("bad portable slide");
            }
            placed = j.value("placed", std::set<int32_t>{});
            restoreBreakables(j.value("breakables", nlohmann::json::array())); // older saves: every breakable whole
            restoreHazards(j.value("hazards", nlohmann::json::array()));       // older saves: their first tick counts as at rest
            if (const auto p = j.find("physics"); p != j.end() && p->value("version", 0) == 1) {
                const std::string hex = p->at("state").get<std::string>();
                if (hex.size() % 2) throw std::runtime_error("odd physics state");
                const auto nibble = [](char c) {
                    if (c >= '0' && c <= '9') return c - '0';
                    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                    throw std::runtime_error("bad physics state");
                };
                for (size_t i = 0; i < hex.size(); i += 2) physicsState.push_back(char(nibble(hex[i]) << 4 | nibble(hex[i + 1])));
            }
        } catch (const nlohmann::json::exception& e) {
            throw std::runtime_error(std::string("objects: ") + e.what());
        } catch (const std::logic_error& e) {
            throw std::runtime_error(std::string("objects: ") + e.what());
        }
    } else {
        restoreBreakables({});
    }
    uberData_.clear(), uberRuntime_.clear(), uberStates_.clear(), uberEvents_.clear(), plates_.clear();
    ++sectionVisibilityVersion_;
    uberSaved_ = std::move(saved);
    releasingHook_ = releasingHook;
    held_ = held;
    if (held_) script_.setBody(held_, heldRotation);
    stowed_.clear();
    if (const auto st = j.is_object() ? j.find("stowed") : j.end(); j.is_object() && st != j.end() && st->is_array())
        for (const auto& e : *st)
            if (e.is_number_integer() && stowed_.size() < 8) stowed_.push_back(e.get<int32_t>());
    restoreMelee(j.is_object() ? j.value("melee", nlohmann::json(nullptr)) : nlohmann::json(nullptr));
    // enterUnit may have built grips before the slot replaces the mounted objects.
    // Retire those grips before poseInserted rebuilds them, or Lara catches the old pole on the way down.
    for (const auto& [uid, in] : inserted_)
        if (in.markup >= 0) col_.markup[size_t(in.markup)].type = 0;
    inserted_ = std::move(inserted);
    slides_ = std::move(slides);
    // Saves from before placements: what is inserted now was placed (or Lara put it there).
    placed_ = j.is_object() && j.contains("placed") ? std::move(placed) : std::set<int32_t>{};
    if (!(j.is_object() && j.contains("placed")))
        for (const auto& [uid, in] : inserted_) placed_.insert(uid);
    // The saved scene's IDs and recorded state (applied once its bodies exist again); older saves: loose bodies start
    // again from their saved offset and rotation.
    if (!physics_.restore(physicsState)) physics_.setLoose({});
    else if (const Bike* b = ridden(); b && b->phase == BikePhase::Ride && anims_.bike.vehicle.physics) {
        // The rider can dismount on the very first tick. Recreate the recorded bike now, before the checkpoint
        // script runs. Its motion comes from Jolt, so leave the next input, kick and stream shift untouched.
        const auto model = player_.modelMatrix(b->pos + bikeOffset(*b), b->yaw, b->pitch, b->roll);
        const physics::Scene::Vehicle bike{b->uid, &anims_.bike.vehicle, model, {}};
        physics_.setVehicles({&bike, 1});
    }
    // The colliders of the world before the restore name hinges of the scene it replaced (Scene::restore drops them):
    // syncObjects must not read their swing as it does for doors that stay loaded across a stream.
    colliders_.clear(), col_.dynamics.clear();
    physics_.clearHinges();
    syncedObjects_ = ~size_t(0); // prepare the loaded uber objects on the next tick
    restoredColliders_ = true;   // ... and pose their colliders as the saved world had them
}

bool World::uberHolds(int32_t uid, std::span<const formats::UberCondition> conditions) const {
    const auto rt = uberRuntime_.find(uid);
    if (rt == uberRuntime_.end() || conditions.empty()) return false;
    for (const auto& c : conditions) { // 0x4D1360 UberObject_ConditionListHolds
        const bool present = c.section >= 0 && size_t(c.section) < rt->second.sections.size();
        if (c.kind == 1 ? !present || rt->second.sections[size_t(c.section)].state != int32_t(c.value) : c.kind != 2 || present)
            return false;
    }
    return true;
}

// Events of section `section` doing `kind` with `value` (0x4D3F60 UberObject_QueueEventsKind1 / 0x4D3FF0 UberObject_QueueEventsKind2 / 0x4D4080 UberObject_QueueEventsKind3 / 0x4D4110 UberObject_QueueEventsKind4 -> 0x4D3EC0 UberObject_FireEvent):
// queued for the script's vt 54 (uberobjectevent members compare the event index).
void World::uberFire(int32_t uid, size_t section, uint32_t kind, uint32_t value) {
    const auto data = uberData_.find(uid);
    if (data == uberData_.end() || !data->second) return;
    auto& rt = uberRuntime_[uid];
    const auto& events = data->second->events;
    for (size_t i = 0; i < events.size(); ++i) {
        const auto& e = events[i];
        if (e.section != int32_t(section) || e.kind != kind || e.value != value) continue;
        if (e.once && i < 64 && (rt.fired >> i & 1)) continue;
        if (!std::all_of(e.conditions.begin(), e.conditions.end(), [&](const auto& c) { return uberHolds(uid, c); })) continue;
        if (e.once && i < 64) rt.fired |= uint64_t(1) << i;
        uberEvents_.push_back({uid, uint32_t(i)});
    }
}

// Enter state `state` (0x4D7440 UberSection_EnterState): runs its entry actions (0x4D5C60 UberSection_RunStateActions), finishes the running transition (event 4), then
// the state's events (1).
void World::uberEnter(int32_t uid, size_t section, uint32_t state) {
    auto& rt = uberRuntime_[uid];
    auto& s = rt.sections[section];
    if (s.state == int32_t(state)) return;
    const int32_t finished = s.transition;
    s.state = int32_t(state);
    for (const auto& a : uberData_.at(uid)->sections[section].stateActions[state]) uberAction(uid, section, a);
    s.transition = -1, s.time = 0, s.length = 0;
    uberStates_[uid][section] = state;
    if (finished >= 0) uberFire(uid, section, 4, uint32_t(finished));
    uberFire(uid, section, 1, state);
}

// An anim reference on the section instance's anim component (instance +0x280 animComponent_280 -> +0x14; 0x444BA0 AnimComponent_PlayAnimRequest): kind 0 builds a
// one-animation pattern (0x4321D0 AnimPattern_InitSingleAnim: the animation-list index, rate 1), kind 1 indexes the object's patterns and plays
// its first animation at its rate (0x438C40 AnimComponent_SetLayerRate, pattern +0x14 / 4096). Then the caller sets the loop bit: transitions and
// action 2 clear it (0x438BC0 AnimComponent_ClearLoop: once, the last frame holds), action 3 sets it and restarts at 0 (0x438B50 AnimComponent_SetLoopRestart). Index 0xFFFF
// plays nothing. [I] Patterns of several animations blend them by weight; every pattern in the data has one.
float World::uberPlay(int32_t uid, size_t section, uint32_t kind, uint32_t index, bool loop) {
    auto& rt = uberRuntime_[uid];
    if (!rt.anims || section >= rt.sections.size() || index == 0xFFFF) return 0;
    int32_t clip = -1;
    float rate = 1;
    if (kind == 0 && index < rt.anims->clips.size()) clip = int32_t(index);
    else if (kind == 1 && index < rt.anims->patterns.size() && !rt.anims->patterns[index].anims.empty() &&
             rt.anims->patterns[index].anims[0] < rt.anims->clips.size())
        clip = rt.anims->patterns[index].anims[0], rate = rt.anims->patterns[index].rate;
    if (clip < 0 || rate <= 0 || !rt.anims->clips[size_t(clip)].keyCount) return 0;
    auto& s = rt.sections[section];
    // A section that a stepping loop has moved goes on from where it is: the new clip starts at the pose reached.
    if (s.clip >= 0 && size_t(s.clip) < rt.anims->rootStep.size() && (s.carry != glm::mat4(1) || (s.loop && rt.anims->rootStep[size_t(s.clip)])))
        s.carry = s.carry * uberRootAt(uid, int32_t(section), s.clip, s.clipTime) * glm::inverse(uberRootAt(uid, int32_t(section), clip, 0));
    s.clip = clip, s.clipTime = 0, s.rate = rate, s.loop = loop;
    return float(rt.anims->clips[size_t(clip)].durationSeconds()) / rate;
}

// A state's entry actions (0x4D86A0 UberSection_ExecuteStateAction).
void World::uberAction(int32_t uid, size_t section, const formats::UberAction& a) {
    auto& rt = uberRuntime_[uid];
    const auto& data = *uberData_.at(uid);
    const auto joint = rt.joints.find(a.joint);
    const formats::UberParam* p = a.param >= 0 ? &data.params[size_t(a.param)] : nullptr;
    const float unit = joint != rt.joints.end() && joint->second.hinge ? glm::radians(1.0f) : 1.0f; // records: degrees
    switch (a.type) {
    case 1: // set the instance's model (+0x234 = the value's low byte)
        rt.sections[section].model = int32_t(a.value & 0xFF);
        break;
    case 2: // play once (value: u16 kind, u16 index; uberPlay)
    case 3: // play looping
        uberPlay(uid, section, a.value & 0xFFFF, a.value >> 16, a.type == 3);
        break;
    case 8: // 0x4D87EF assigns the entire mask on the section instance, including zero to reveal it again.
        if (std::exchange(rt.sections[section].hiddenGroups, a.value) != a.value) ++sectionVisibilityVersion_;
        break;
    case 9: // create (0x4D8000 Uber_CreateJoint; an existing joint stays as it is); links need both joints (0x4D7ED0 UberObject_CreateLinkJoint)
        if (a.joint < 0 || rt.joints.contains(a.joint) || rt.links.contains(a.joint) || rt.joints3.contains(a.joint) ||
            rt.fixed.contains(a.joint) || rt.swings.contains(a.joint)) break;
        if (const auto& j = data.joints[size_t(a.joint)]; j.type == 11) {
            // Resolve both live endpoints at the physics step. sa_uo_shiva_left_scale requests its link in
            // section 0, before section 2 creates the other hinge in this same initialization pass.
            rt.links.emplace(a.joint, 0.0f);
        } else if (j.type == 5) {
            if (auto swing = makeUberSwing(uid, a.joint)) {
                rt.swings.emplace(a.joint, *swing);
                rt.sections[size_t(j.bodyB)].held = true, rt.sections[size_t(j.bodyB)].freed = false;
            }
        } else if (j.type == 8) { // fixed (engine fixed constraint, 0x4D1040 UberJoint_TypeToEngineType): body B stays posed where its body A has it
            if (const int32_t body = j.bodyB; body >= 0 && size_t(body) < rt.sections.size()) {
                rt.fixed.insert(a.joint);
                rt.sections[size_t(body)].held = true, rt.sections[size_t(body)].freed = false;
            }
        } else if (j.type == 7) { // three axes (engine joint 10, 0x4E0F40 PhysJoint3Axis_Construct)
            if (auto made = makeUberJoint3(uid, a.joint)) {
                rt.joints3[a.joint] = *made;
                if (const int32_t body = j.bodyB; body >= 0 && size_t(body) < rt.sections.size())
                    rt.sections[size_t(body)].held = true, rt.sections[size_t(body)].freed = false;
            }
        } else if (auto made = makeUberJoint(uid, a.joint)) {
            rt.joints[a.joint] = *made;
            if (const int32_t body = j.bodyB; body >= 0 && size_t(body) < rt.sections.size())
                rt.sections[size_t(body)].held = true, rt.sections[size_t(body)].freed = false;
        }
        break;
    case 10: { // remove (0x4D6220 Physics_RemoveJointById): its watches go quiet (0x4937A0 PhysMultibody_CheckRangeWatches skips missing joints)
        // The section body the joint held: without another joint it is free and falls (uberFreeSection).
        if (rt.fixed.erase(a.joint)) { // a fixed joint: body B was posed as its body A (the world: at rest)
            const auto& j = data.joints[size_t(a.joint)];
            const std::optional<glm::mat4> pose = j.bodyA >= 0 ? uberSectionBody(uid, j.bodyA) : std::optional<glm::mat4>(glm::mat4(1));
            uberFreeSection(uid, j.bodyB, pose.value_or(glm::mat4(1)), vec3(0));
            break;
        }
        const int32_t body = joint != rt.joints.end() || rt.swings.contains(a.joint) ? data.joints[size_t(a.joint)].bodyB : -1;
        const std::optional<glm::mat4> pose = body >= 0 ? uberSectionBody(uid, body) : std::nullopt;
        vec3 vel = joint != rt.joints.end() && !joint->second.hinge ? joint->second.axis * (joint->second.v * 30.0f) : vec3(0);
        if (joint != rt.joints.end() && joint->second.hinge) {
            const auto parent = rt.joints.find(uberSectionJoint(uid, data.joints[size_t(a.joint)].bodyA));
            if (parent != rt.joints.end() && parent->second.counterweighted)
                vel = parent->second.axis * (parent->second.v * 30.0f);
        }
        // The main model has no separate section body. On removal it must
        // leave the rail at its actual pose and velocity, even on a coast.
        if (pose && joint != rt.joints.end() && joint->second.counterweighted && a.joint == uberModelJoint(uid)) {
            auto* own = const_cast<script::Object*>(script_.find(uid));
            own->body = *pose, own->loose = true, syncedObjects_ = ~size_t(0);
            melee_.launch[uid] = vel;
        }
        rt.joints.erase(a.joint), rt.links.erase(a.joint), rt.joints3.erase(a.joint), rt.swings.erase(a.joint);
        if (pose) uberFreeSection(uid, body, *pose, vel);
        break;
    }
    case 12: // limit (0x4D6310 UberObject_SetJointLimit -> 0x4D4510 UberJoint_ApplyLimit)
        if (const auto s = rt.swings.find(a.joint); s != rt.swings.end() && p && p->kind == 5) {
            for (size_t k = 0; k < 2; ++k) {
                s->second.lo[k] = glm::radians(p->v[2 * k]), s->second.hi[k] = glm::radians(p->v[2 * k + 1]);
                s->second.limited[k] = (p->bits >> k) & 1;
            }
            break;
        }
        if (const auto j3 = rt.joints3.find(a.joint); j3 != rt.joints3.end() && p && p->kind == 7) { // 0x4D2960 UberJoint3_ApplyLimit
            for (size_t k = 0; k < 3; ++k)
                j3->second.lo[k] = p->v[2 * k], j3->second.hi[k] = p->v[2 * k + 1], j3->second.limited[k] = p->bits >> k & 1;
            break;
        }
        if (joint != rt.joints.end() && p) joint->second.lo = p->a * unit, joint->second.hi = p->b * unit, joint->second.limited = p->flag;
        break;
    case 13: // motor (0x4D6350 UberObject_SetJointMotor -> 0x4D2B00 UberJoint_ApplyPrismaticMotor / 0x4D29F0 UberJoint_ApplyHingeMotor): speed per second -> per frame
        if (const auto j3 = rt.joints3.find(a.joint); j3 != rt.joints3.end() && p && p->kind == 7) { // 0x4D2E60 UberJoint3_ApplyMotor
            for (size_t k = 0; k < 3; ++k)
                j3->second.speed[k] = p->v[2 * k] / 30.0f, j3->second.force[k] = p->v[2 * k + 1], j3->second.motor[k] = p->bits >> k & 1;
            break;
        }
        if (joint != rt.joints.end() && p) joint->second.speed = p->a * unit / 30.0f, joint->second.force = p->b, joint->second.motor = p->flag;
        break;
    case 0x16: // 0x4D6270 -> 0x4E1FF0: re-engage a link at the current phase. Repeating the action changes nothing.
    case 0x17: // 0x4D62A0 -> 0x4D9F30: clear bit 0x8000, leaving the two bodies free to move independently.
        if (const auto link = rt.links.find(a.joint); link != rt.links.end()) {
            if (a.type == 0x17) link->second.reset();
            else if (!link->second) {
                const auto& lk = data.joints[size_t(a.joint)];
                const auto first = rt.joints.find(lk.link1), second = rt.joints.find(lk.link2);
                if (first != rt.joints.end() && second != rt.joints.end())
                    link->second = second->second.x - linkRatio(lk, first->second, second->second) * first->second.x;
            }
        }
        break;
    case 0x14: // watch (0x4D7380 UberObject_SetRangeWatch -> 0x49A5C0 PhysJoint_AddRangeWatch); ponytail: a repeated registration is kept once
    case 0x15: { // unwatch (0x493A80 RangeWatch_Remove)
        const auto same = [&](const UberWatch& w) {
            return w.section == int32_t(section) && w.joint == a.joint && w.range == a.param && w.mode == a.value;
        };
        if (a.type == 0x15) std::erase_if(rt.watches, same);
        else if (a.joint >= 0 && a.param >= 0 && std::ranges::none_of(rt.watches, same))
            rt.watches.push_back({int32_t(section), a.joint, a.param, a.value, true});
        break;
    }
    case 11: // 0x4D86A0 UberSection_ExecuteStateAction case 0xB: the composite's vt 1 with the action's word [I: its command dispatch 0x4D77A0 UberObjectComposite::SendCommand, the word a
             // command index]: ar_ei_thor_valgrind_door's section 2 (the lock, opened by the script's command 1), once its
             // clip ended in state 1, sends command 0, which gives the two leaves their push / pull records (state 1).
        sendUberCommand(uid, a.value);
        break;
    case 5: // instance +0x18 flags_18 |= 0x20000000: collision callbacks skip it (0x48D590 Collision_ShouldProcessInstancePair, 0x697970 Collision_OnContactRecordHit) [O]; ours drops its collider
        rt.intangible = true, syncedObjects_ = ~size_t(0);
        break;
    case 0x19: // instance +0x1C &= ~2 (0x4D86A0 UberSection_ExecuteStateAction): a grapple target again
    case 0x1A: // instance +0x1C flags_1C |= 2: 0x6ECCA0 Grapple_IsValidTarget (the grapple target filter of 0x7131A0 Grapple_SelectTarget) refuses it [O]. The grapple handles'
               // volumes switch them: l2_towerconnector 2038 entered -> 2042 command 1 -> state 1 (0x1A), left -> state 2
        rt.grappleOff = a.type == 0x1A;
        break;
    case 28: // 0x6D5D90 UberSection_RunRemovalRecord -> 0x6D54F0 UberSection_StartRemovalRecord: the section's removal record (all in the data: one fade-out over 0 s) runs, then the
             // instance goes (0x6D5E20 UberSection_UpdateRemoval -> 0x4D6480 UberObject_RemoveSectionInstance). ponytail: removed at once; record entries of type 1 (a clip first) and
             // fade times > 0 do not occur.
        rt.sections[section].removed = true, syncedObjects_ = ~size_t(0);
        break;
    case 0x13: // 0x4D3B50 UberAction_BirthObject: gives birth to the record's object at the section's marker (formats::UberBirth). Ours: the
               // treasure of a reward urn (UnitData::births; a pickup from now on), whatever broke the urn.
        if (a.birth >= 0) {
            born.insert(formats::bornUid(uid, size_t(a.birth)));
            // An effect object with an explosion record (sh_ei_exploading_barrel -> squib_exploding_barrel,
            // ma_uo_bedroom_door -> squib_explode_door) goes off where it is born: the section instance's HInfo marker
            // (0x4705B0 Model_FindHInfoMarkerById_4705B0), else the instance's origin.
            if (const auto* o = script_.find(uid); o && size_t(a.birth) < data.births.size()) {
                const auto& b = data.births[size_t(a.birth)];
                glm::mat4 frame = introModel(*o) * uberSectionBody(uid, int32_t(section)).value_or(glm::mat4(1));
                frame[3] += glm::vec4(o->offset, 0);
                vec3 at = vec3(frame[3]);
                if (const auto* sp = b.marker >= 0 ? uberSectionPhysics(*o, section) : nullptr)
                    for (const auto& m : sp->hmarkers)
                        if (m.birthId == b.marker) {
                            const glm::mat4 seg = size_t(m.segment) < sp->segments.size() ? sp->segments[size_t(m.segment)] : glm::mat4(1);
                            at = vec3(frame * seg * glm::vec4(m.pos, 1));
                            break;
                        }
                if (const auto* name = script_.objectName(b.object); name && *name == "revisit_motorcycle")
                    birthVehicle(formats::bornUid(uid, size_t(a.birth)), o->unit, at, frame);
                else birthBlast(b.object, at, sectionId(uid, section));
            }
        }
        break;
    case 0x1D: // 0x6D5EC0 UberSection_ExecuteTR8Action: section +0xD4 engageSet = the action's set, where Lara engages the section (query 0x53, 0x6D59C0 UberObjectSection_Query)
        // The record she grips is gone with the old set: she lets go ([I] tru.exe's PushPull needs her engaged record in
        // the section's current set, 0x6D5AC0 UberObjectSection_TR8_HandleMessage; the pushed-out towers swap theirs as they lock), her script callback
        // (vt 50) before the new state's events (the towers' reveal camera).
        // [I] A record of her kind on her segment in the new set is the same handle: she keeps her grip (l2_maproom's
        // hub 2667 swaps sets 408 <-> 396 as it turns through 20 degrees; both hold the panel's record on marker 11).
        {
            const bool gripped = uberHandle_.uid == uid && uberHandle_.section == int32_t(section) &&
                                 rt.sections[section].engagement != a.engagement;
            rt.sections[section].engagement = a.engagement;
            const auto* set = gripped ? uberEngagement(uid, section) : nullptr;
            const bool kept = set && std::ranges::any_of(set->records, [&](const physics::Engagement& r) {
                return r.kind == uberHandle_.kind && r.segment == uberHandle_.segment;
            });
            if (gripped && !kept) {
                const int kind = uberHandle_.kind;
                uberHandle_ = {};
                script_.engage(uid, -1, kind, false);
            }
        }
        break;
    default: break;
    }
}

// Joint frame (object model `model`'s marker, its Z the axis) and body (section bodyB's model: mass, centre of mass,
// inertia) in the world, at rest at coordinate 0. Types 0 (hinge) and 2 (prismatic); others are not simulated.
std::optional<physics::Joint1> World::makeUberJoint(int32_t uid, int32_t index) {
    const auto* o = script_.find(uid);
    const auto data = uberData_.find(uid);
    const auto drm = o ? objectDrms_.find(o->name) : objectDrms_.end();
    if (!o || data == uberData_.end() || !data->second || index < 0 || size_t(index) >= data->second->joints.size() ||
        drm == objectDrms_.end() || !drm->second)
        return std::nullopt;
    const auto& u = *data->second;
    const auto& j = u.joints[size_t(index)];
    if ((j.type != 0 && j.type != 2) || j.bodyB < 0) return std::nullopt;
    const auto model = [&](uint32_t m) -> const physics::ObjectPhysics* {
        auto it = modelPhysics_.find({o->name, m});
        if (it == modelPhysics_.end()) {
            std::shared_ptr<const physics::ObjectPhysics> p;
            try { p = std::make_shared<physics::ObjectPhysics>(physics::loadObjectPhysics(*drm->second, m)); } catch (const cdc::FormatError&) {}
            it = modelPhysics_.emplace(std::pair{o->name, m}, std::move(p)).first;
        }
        return it->second.get();
    };
    const auto* frame = model(j.model);
    const auto* body = model(u.sections[size_t(j.bodyB)].model);
    if (!frame || !body || j.marker >= frame->markers.size()) return std::nullopt;
    const auto& mk = frame->markers[j.marker];
    const vec3 axis = glm::mat3(glm::rotate(glm::mat4(1), mk.rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), mk.rot.y, {0, 1, 0}) *
                                glm::rotate(glm::mat4(1), mk.rot.z, {0, 0, 1})) * vec3(0, 0, 1);
    const auto mp = physics::massProps(*body);
    const glm::mat3 intro(introModel(*o));
    const vec3 d = mp.com - mk.pos; // model space
    physics::Joint1 out;
    out.hinge = j.type == 0;
    out.mass = mp.mass;
    out.counterweighted = sliderPair(u, index, false);
    out.linkedMotor = sliderPair(u, index, true);
    if (const int32_t rail = ringRail(u); rail >= 0 &&
        (rail == index || (out.hinge && j.bodyA == u.joints[rail].bodyB && u.sections[j.bodyB].model == 0)) &&
        grappleTargetNow(uid, true))
        out.rail = (uint64_t(uint32_t(uid)) << 32) | uint32_t(rail);
    out.axis = glm::normalize(intro * axis);
    out.arm = intro * d;
    out.pivot = vec3(introModel(*o) * glm::vec4(mk.pos, 1));
    out.inertia = glm::dot(axis, mp.inertia * axis) + mp.mass * (glm::dot(d, d) - glm::dot(d, axis) * glm::dot(d, axis));
    const float unit = out.hinge ? glm::radians(1.0f) : 1.0f;
    out.limited = j.flags & 1, out.lo = j.lo * unit, out.hi = j.hi * unit;
    out.motor = j.flags & 2, out.speed = j.speed * unit / 30.0f, out.force = j.force;
    // [I] A disengageable gear train must rest between operations. In the tilted
    // calendar, keeping every body awake lets gravity disengage it while still
    // approaching the first handle. Preserve the authored axes and stops.
    out.allowSleep = std::ranges::any_of(u.sections, [](const auto& section) {
        return std::ranges::any_of(section.stateActions, [](const auto& actions) {
            return std::ranges::any_of(actions, [](const auto& a) { return a.type == 0x17 && a.joint >= 0; });
        });
    });
    return out;
}

// [O] 0x4D439F passes the joint marker's position, Z, Y to the two-axis constructor at 0x4E08A0.
std::optional<physics::Swing> World::makeUberSwing(int32_t uid, int32_t index) {
    const auto* o = script_.find(uid);
    const auto data = uberData_.find(uid);
    if (!o || data == uberData_.end() || !data->second || size_t(index) >= data->second->joints.size()) return std::nullopt;
    const auto& j = data->second->joints[size_t(index)];
    if (j.type != 5 || j.bodyA < 0 || j.bodyB < 0) return std::nullopt;
    const auto* frame = modelPhysics(*o, j.model);
    const auto* body = uberSectionPhysics(*o, size_t(j.bodyB));
    if (!frame || j.marker >= frame->markers.size() || !body || physics::massProps(*body).mass <= 0) return std::nullopt;
    const auto& mk = frame->markers[j.marker];
    const glm::mat4 rot = glm::rotate(glm::mat4(1), mk.rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), mk.rot.y, {0, 1, 0}) *
                          glm::rotate(glm::mat4(1), mk.rot.z, {0, 0, 1});
    physics::Swing out;
    out.physics = body, out.model = out.pose = introModel(*o);
    out.pivot = mk.pos, out.axis[0] = vec3(rot[2]), out.axis[1] = vec3(rot[1]);
    return out;
}

// A type-7 joint record's body (tru.exe engine joint 10, 0x4E0F40 PhysJoint3Axis_Construct: body B keeps its rotation and translates along the
// world's axes, each with its limit and motor): the collision and mass of section bodyB's model, with those of the
// sections hinged or fixed to it ([I] as one body: ma_pu_thor_pillar's joint holds section 1, a 60 kg sphere without a
// solid primitive, and the pillar proper, section 0 with the collision, turns on a hinge on it; the hinge's turn does
// not turn the collision in ours). At rest where the object stands.
// An index past the records (joints.size() + section, World::pushUberHandle) is a gripped section without any joint
// record (ca_pu_thor_debris): a world three-axis joint like the records' own (all seven type-7 records in the data
// have no limit, no motor and friction 1e-6 / 1e-7: a free body that slides on its floor).
std::optional<physics::Joint3> World::makeUberJoint3(int32_t uid, int32_t index) {
    const auto* o = script_.find(uid);
    const auto data = uberData_.find(uid);
    if (!o || data == uberData_.end() || !data->second || index < 0) return std::nullopt;
    const auto& u = *data->second;
    formats::UberJoint j;
    if (size_t(index) >= u.joints.size()) { // a section without a joint record (World::pushUberHandle)
        if (size_t(index) - u.joints.size() >= u.sections.size()) return std::nullopt;
        j.type = 7, j.bodyB = index - int32_t(u.joints.size()), j.friction = 1e-6f;
    } else {
        j = u.joints[size_t(index)];
    }
    if (j.type != 7 || j.bodyB < 0 || j.bodyA >= 0) return std::nullopt; // [U] on a moving body A: none in the data
    physics::Joint3 out;
    const auto solid = [](const physics::ObjectPhysics* p) { return p && std::ranges::any_of(p->prims, &physics::Prim::solid); };
    std::vector<int32_t> sections{j.bodyB};
    for (const auto& r : u.joints)
        if ((r.type == 0 || r.type == 8) && r.bodyA == j.bodyB && r.bodyB >= 0) sections.push_back(r.bodyB);
    for (const int32_t k : sections) {
        const auto* p = uberSectionPhysics(*o, size_t(k));
        if (!p) continue;
        out.mass += physics::massProps(*p).mass;
        if (!solid(out.physics) && (solid(p) || !out.physics)) out.physics = p;
    }
    if (!out.physics) return std::nullopt;
    out.model = introModel(*o);
    for (size_t k = 0; k < 3; ++k) {
        out.lo[k] = j.lo3[k], out.hi[k] = j.hi3[k], out.limited[k] = j.flags3 >> k & 1;
        out.speed[k] = j.speed3[k] / 30.0f, out.force[k] = j.force3[k], out.motor[k] = j.flags3 >> (3 + k) & 1;
    }
    out.friction = j.friction;
    return out;
}

// The three-axis joint uber section `section` rides: the one whose body B it is, else (following hinges and fixed
// joints from their body B to body A) the one holding the section it hangs on; -1 none.
int32_t World::uberSectionJoint3(int32_t uid, int32_t section) const {
    const auto rt = uberRuntime_.find(uid);
    const auto data = uberData_.find(uid);
    if (rt == uberRuntime_.end() || data == uberData_.end() || !data->second || rt->second.joints3.empty()) return -1;
    const auto& joints = data->second->joints;
    const auto bodyB = [&](int32_t index) { return size_t(index) < joints.size() ? joints[size_t(index)].bodyB : index - int32_t(joints.size()); };
    for (int depth = 0; depth < 8 && section >= 0; ++depth) {
        for (const auto& [index, j] : rt->second.joints3)
            if (bodyB(index) == section) return index;
        int32_t next = -1;
        for (const auto& j : joints)
            if ((j.type == 0 || j.type == 8) && j.bodyB == section) next = j.bodyA;
        section = next;
    }
    return -1;
}

std::optional<vec3> World::objectOrigin(int32_t uid) const {
    const auto* o = script_.find(uid);
    if (!o) {
        // Static marker intros need no script object. MarkerAnchor::GetPosition (0x5BE060)
        // looks up the loaded intro by UID and reads its position at +0x10.
        for (const auto& unit : units_)
            for (const auto& m : unit.data.markers)
                if (m.uid == uid) return m.pos + unit.offset;
        return std::nullopt;
    }
    // Socket inserts and marker-mounted rewards move the drawn body, not the intro or script offset.
    if (inserted_.contains(uid) || (script_.anchor(uid) && pickupKind(o->name)))
        return vec3(introModel(*o) * o->body[3]) + o->offset;
    const auto* joint = slide(uid);
    return o->pos + o->offset + (joint ? joint->x : vec3(0));
}

physics::Joint3* World::uberSlide(int32_t uid) {
    const auto rt = uberRuntime_.find(uid);
    const auto data = uberData_.find(uid);
    if (rt == uberRuntime_.end() || data == uberData_.end() || !data->second || rt->second.joints3.empty()) return nullptr;
    for (size_t k = 0; k < data->second->sections.size(); ++k)
        if (data->second->sections[k].model == 0) {
            const auto j = rt->second.joints3.find(uberSectionJoint3(uid, int32_t(k)));
            return j == rt->second.joints3.end() ? nullptr : &j->second;
        }
    return nullptr;
}

// The simulated joint whose body is the section using model 0 (the object's collision), -1 none. Not while the object
// moves as a carried / free loose body (its script offset then poses it), or is a pressure plate:
// the l4_traprooms empty thrones' prismatic uber joint 0 is the `multibody` joint their scripts watch (one Havok
// constraint [I]); the plate's Jolt body (plates_, tickJoints) carries the weight on it and poses it.
int32_t World::uberModelJoint(int32_t uid) const {
    const auto rt = uberRuntime_.find(uid);
    const auto data = uberData_.find(uid);
    const auto* o = script_.find(uid);
    if (!o || o->offset != vec3(0) || rt == uberRuntime_.end() || data == uberData_.end() || !data->second ||
        plates_.contains(uid))
        return -1;
    for (const auto& [index, j] : rt->second.joints)
        if (const int32_t body = data->second->joints[size_t(index)].bodyB; body >= 0 && data->second->sections[size_t(body)].model == 0)
            return index;
    return -1;
}

namespace {
// World motion of a body riding simulated joint `j`: the translation along / rotation about its axis.
glm::mat4 jointMotion(const physics::Joint1& j) {
    if (!j.hinge) return glm::translate(glm::mat4(1), j.axis * j.x);
    return glm::translate(glm::mat4(1), j.pivot) * glm::mat4_cast(glm::angleAxis(j.x, j.axis)) * glm::translate(glm::mat4(1), -j.pivot);
}
} // namespace

// World motion of model 0 riding its joint (tomb doors, levers, pushed towers). A joint whose body A is a section moves
// with that section (World::uberSectionBody): the bedroom door's ring (hinge 0 on the leaf) rides the leaf's slide.
std::optional<glm::mat4> World::uberJointPose(int32_t uid) const {
    const int32_t index = uberModelJoint(uid);
    int32_t slide = -1; // ... and / or the three-axis joint under it (the Thor pillars)
    if (const auto data = uberData_.find(uid); data != uberData_.end() && data->second)
        for (size_t k = 0; k < data->second->sections.size(); ++k)
            if (data->second->sections[k].model == 0) { slide = uberSectionJoint3(uid, int32_t(k)); break; }
    if (index < 0 && slide < 0) return std::nullopt;
    if (index >= 0)
        if (const int32_t a = uberData_.at(uid)->joints[size_t(index)].bodyA; a >= 0)
            if (const auto onA = uberSectionBody(uid, a)) {
                const glm::mat4 intro = introModel(*script_.find(uid));
                return intro * *onA * glm::inverse(intro) * jointMotion(uberRuntime_.at(uid).joints.at(index));
            }
    glm::mat4 m = index >= 0 ? jointMotion(uberRuntime_.at(uid).joints.at(index)) : glm::mat4(1);
    if (slide >= 0) m = glm::translate(glm::mat4(1), uberRuntime_.at(uid).joints3.at(slide).x) * m;
    return m;
}

// The last joint of section `section` was removed with the section at model-space motion `pose`: a section other than
// the object's own (its first on model 0, which Object::loose covers) that has collision becomes a loose body there.
void World::uberFreeSection(int32_t uid, int32_t section, const glm::mat4& pose, vec3 vel) {
    auto& rt = uberRuntime_.at(uid);
    const auto& data = *uberData_.at(uid);
    const auto* o = script_.find(uid);
    if (!o || section < 0 || size_t(section) >= rt.sections.size() || !rt.sections[size_t(section)].held) return;
    for (const auto& [index, j] : rt.joints)
        if (data.joints[size_t(index)].bodyB == section) return; // still held
    for (const int32_t index : rt.fixed)
        if (data.joints[size_t(index)].bodyB == section) return; // still fixed
    size_t main = data.sections.size();
    for (size_t k = 0; k < data.sections.size(); ++k)
        if (data.sections[k].model == 0) { main = k; break; }
    if (size_t(section) == main || !uberSectionPhysics(*o, size_t(section))) return;
    rt.sections[size_t(section)].freed = true, rt.sections[size_t(section)].freedAt = introModel(*o) * pose;
    rt.sections[size_t(section)].freedVel = vel;
    // What hangs on it goes with it: action 10 removes the one joint it names (0x4D6220 Physics_RemoveJointById), so a joint whose body A is
    // this section stays, now between two free bodies [O decomp]. The bedroom door's ring (section 0, hinge 0 on the
    // door, the object's main section) falls with the door when it leaves its slide, hinged to it: loose bodies joined by that hinge
    // (Scene::Loose::hang; its motor is not kept [I]). Before, it fell as a body of its own, which caught on the
    // l3_bedroom_hall doorway's sill and lay there or in the pit by the slightest change elsewhere in the scene.
    // The joint's pivot and axis are fixed in body A: they move with this section's motion now (World::uberSectionBody),
    // and the riders leave with its velocity.
    const glm::mat4 motion = rt.sections[size_t(section)].freedAt * glm::inverse(introModel(*o));
    std::vector<std::pair<int32_t, int32_t>> riders; // joint, its body
    for (const auto& [index, j] : rt.joints)
        if (data.joints[size_t(index)].bodyA == section) riders.push_back({index, data.joints[size_t(index)].bodyB});
    for (const auto& [index, body] : riders) {
        const std::optional<glm::mat4> at = uberSectionBody(uid, body);
        const physics::Joint1 joint = rt.joints.at(index);
        rt.joints.erase(index);
        bool freed = false;
        if (size_t(body) == main) { // the object's own loose body (the bedroom door's ring is its model 0)
            if (auto* own = const_cast<script::Object*>(o); !own->loose) { // World owns object motion
                own->body = at.value_or(glm::mat4(1)), own->loose = true, syncedObjects_ = ~size_t(0), freed = true;
                if (vel != vec3(0)) melee_.launch[uid] = vel; // read when its loose body is made
            }
        } else if (at) {
            uberFreeSection(uid, body, *at, vel);
            freed = rt.sections[size_t(body)].freed;
        }
        if (auto& rider = rt.sections[size_t(body)]; freed && joint.hinge) { // [U] a prismatic rider: none in the data
            // The main body's live transform changes as it falls. Rebuilding
            // the hinge after a save needs both bodies' poses at release.
            if (size_t(body) == main) rider.freedAt = glm::translate(glm::mat4(1), o->offset) * introModel(*o) * o->body;
            rider.hangsOn = section;
            // limits about the angle it has now, the hinge's 0 then
            rider.hang = {0, vec3(motion * glm::vec4(joint.pivot, 1)), glm::normalize(glm::mat3(motion) * joint.axis), joint.lo - joint.x,
                          joint.hi - joint.x, joint.limited};
        }
    }
}

// How far grapple target `uid`'s feature on object model `model` has moved from its intro, in its unit's frame: the
// object's own loose body for the feature on its main model (the naga statue once its hinge is removed), else the
// section showing that model as it rides its joints (World::uberSectionBody); identity while it stands.
glm::mat4 World::grappleTargetMotion(int32_t uid, int32_t model) const {
    const auto* o = script_.find(uid);
    if (!o) return glm::mat4(1);
    const glm::mat4 intro = introModel(*o);
    if (model == 0 && o->loose) return intro * o->body * glm::inverse(intro);
    const auto rt = uberRuntime_.find(uid);
    if (rt == uberRuntime_.end()) return glm::mat4(1);
    for (size_t k = 0; k < rt->second.sections.size(); ++k)
        if (!rt->second.sections[k].removed && uberSectionModel(uid, int32_t(k)) == model) {
            if (const auto body = uberSectionBody(uid, int32_t(k))) return intro * *body * glm::inverse(intro);
            break;
        }
    return glm::mat4(1);
}

// Model-space pose of uber section `section`. A joint's body B moves with its body A (tru.exe's joints are Havok
// constraints between the two section bodies, 0x4D1040 UberJoint_TypeToEngineType; the pivot and axis are fixed in body A): its pose is body A's
// times the joint's motion, so the bedroom door's ring (hinge 0, body A the leaf on slide 1) rides the slide, as do
// ms_rb_grapple_snake_head's joint 2, sa_uo_chain_debris' joint 1 and the calendars' ring (hinge 2 on the prismatic
// section 6). A live fixed joint (type 8) poses its body B where its body A is, also once body A is a freed loose body
// (ms_ani_tentacle_gearr: each section's state 1 removes its own world fixed joint while the fixed joints between the
// sections stay) [I: the rider follows; its mass does not join body A's loose body].
std::optional<glm::mat4> World::uberSectionBody(int32_t uid, int32_t section, bool* removed) const {
    const auto rt = uberRuntime_.find(uid);
    const auto data = uberData_.find(uid);
    const auto* o = script_.find(uid);
    if (removed) *removed = rt != uberRuntime_.end() && section >= 0 && size_t(section) < rt->second.sections.size() &&
                            rt->second.sections[size_t(section)].removed;
    // A rigid assembly has one model per joint marker. The moving sceptre is hinged on atom 0,
    // but the clamps are hinged on the floor and remain there when the throne slides away.
    if (o && rt == uberRuntime_.end() && section > 0) {
        if (o->atomReleased(uint32_t(section)))
            if (const auto pose = physics_.loose(sectionId(uid, size_t(section)))) return glm::inverse(introModel(*o)) * *pose;
        const auto* j = rigidJoint(uid, section, 1);
        const auto it = objectPhysics_.find(o->name);
        if (j && it != objectPhysics_.end() && it->second && size_t(section) < it->second->markers.size()) {
            const auto& m = it->second->markers[size_t(section)];
            const glm::mat4 base = m.link == 0 ? o->body : glm::mat4(1);
            const vec3 axis = glm::transpose(glm::mat3(introModel(*o))) * j->axis;
            return glm::translate(glm::rotate(glm::translate(base, m.pos), j->x, axis), -m.pos);
        }
    }
    if (!o || rt == uberRuntime_.end() || data == uberData_.end() || !data->second) return std::nullopt;
    const glm::mat4 intro = introModel(*o), toModel = glm::inverse(intro);
    const auto& r = rt->second;
    const auto& joints = data->second->joints;
    // GCC 14 cannot name members through the implicit `this` inside an explicit-object lambda: capture it by name
    const auto pose = [&, w = this](this const auto& self, int32_t s, int depth) -> std::optional<glm::mat4> {
        if (s < 0 || depth > 8) return std::nullopt;
        if (size_t(s) < r.sections.size() && r.sections[size_t(s)].freed) // a freed section: where its loose body is
            return toModel * w->physics_.loose(sectionId(uid, size_t(s))).value_or(r.sections[size_t(s)].freedAt);
        for (const auto& [index, pan] : r.swings)
            if (joints[size_t(index)].bodyB == s) return toModel * pan.pose;
        for (const auto& [index, j] : r.joints)
            if (joints[size_t(index)].bodyB == s) {
                if (const auto onA = self(joints[size_t(index)].bodyA, depth + 1)) return *onA * toModel * jointMotion(j) * intro;
                const int32_t slide = w->uberSectionJoint3(uid, s); // body A stands: the three-axis joint under it, if any
                const glm::mat4 slid = slide >= 0 ? glm::translate(glm::mat4(1), r.joints3.at(slide).x) : glm::mat4(1);
                return toModel * slid * jointMotion(j) * intro;
            }
        for (const int32_t index : r.fixed)
            if (joints[size_t(index)].bodyB == s)
                if (const auto onA = self(joints[size_t(index)].bodyA, depth + 1)) return onA;
        if (const int32_t slide = w->uberSectionJoint3(uid, s); slide >= 0) // the three-axis joint it rides, itself or through its hinge
            return toModel * glm::translate(glm::mat4(1), r.joints3.at(slide).x) * intro;
        return std::nullopt;
    };
    return pose(section, 0);
}

// The section instance's skeleton (its current model's, state action 1) at its anim component's clip, world matrices in
// model space; null skeleton while it stands in the bind pose.
std::pair<const scene::Skeleton*, std::vector<glm::mat4>> World::uberSectionMatrices(int32_t uid, int32_t section) const {
    const auto rt = uberRuntime_.find(uid);
    if (rt == uberRuntime_.end() || !rt->second.anims || section < 0 || size_t(section) >= rt->second.sections.size()) return {};
    const auto& s = rt->second.sections[size_t(section)];
    const auto sk = rt->second.anims->skeletons.find(uint32_t(uberSectionModel(uid, section)));
    if (s.clip < 0 || sk == rt->second.anims->skeletons.end()) return {};
    const auto& skeleton = *sk->second;
    const bool stepping = s.loop && rt->second.anims->rootStep[size_t(s.clip)].has_value(); // wraps at its last key (tickUber)
    auto world = anim::worldMatrices(skeleton, anim::sample(rt->second.anims->clips[size_t(s.clip)], skeleton, s.clipTime, s.loop && !stepping));
    if (s.carry != glm::mat4(1))
        for (glm::mat4& m : world) m = s.carry * m;
    return {&skeleton, std::move(world)};
}

glm::mat4 World::uberRootAt(int32_t uid, int32_t section, int32_t clip, float t) const {
    const auto rt = uberRuntime_.find(uid);
    if (rt == uberRuntime_.end() || !rt->second.anims || clip < 0 || size_t(clip) >= rt->second.anims->clips.size()) return glm::mat4(1);
    const auto sk = rt->second.anims->skeletons.find(uint32_t(uberSectionModel(uid, section)));
    if (sk == rt->second.anims->skeletons.end() || sk->second->bones.empty()) return glm::mat4(1);
    return anim::worldMatrices(*sk->second, anim::sample(rt->second.anims->clips[size_t(clip)], *sk->second, t, false))[0];
}

std::optional<std::vector<glm::mat4>> World::uberSectionPose(int32_t uid, int32_t section) const {
    const auto [skeleton, world] = uberSectionMatrices(uid, section);
    if (!skeleton) return std::nullopt;
    return anim::skinPalette(*skeleton, world);
}

int32_t World::uberSectionModel(int32_t uid, int32_t section, int32_t* record) const {
    const auto rt = uberRuntime_.find(uid);
    const auto data = uberData_.find(uid);
    if (record) *record = -1;
    if (rt == uberRuntime_.end() || data == uberData_.end() || !data->second || section < 0 ||
        size_t(section) >= rt->second.sections.size() || size_t(section) >= data->second->sections.size())
        return -1;
    const int32_t own = int32_t(data->second->sections[size_t(section)].model);
    if (record) *record = own;
    const int32_t now = rt->second.sections[size_t(section)].model;
    return now >= 0 ? now : own;
}

uint32_t World::uberHiddenGroups(int32_t uid, int32_t section) const {
    if (section < 0) {
        const auto* data = uberDefinition(uid);
        if (!data) return 0;
        const auto first = std::ranges::find(data->sections, 0u, &formats::UberSection::model);
        if (first == data->sections.end()) return 0;
        section = int32_t(first - data->sections.begin());
    }
    const auto* live = uberSectionState(uid, size_t(section));
    return live ? live->hiddenGroups : 0;
}

// The object's own mesh is its first section on model 0 (formats::loadLevelScene).
std::set<int32_t> World::switchedObjects() const {
    std::set<int32_t> out;
    for (const auto& [uid, rt] : uberRuntime_)
        if (const auto d = uberData_.find(uid); d != uberData_.end() && d->second)
            for (size_t i = 0; i < rt.sections.size() && i < d->second->sections.size(); ++i)
                if (d->second->sections[i].model == 0) {
                    if (rt.sections[i].model > 0) out.insert(uid);
                    break;
                }
    return out;
}

// Lara's side of a switch (docs/GAMEPLAY.md "Interactions"). [O] The switch's DRM carries her clip (Object::laraClip,
// AnimLibrary "use:<id>"), without root motion; the use handler still runs when the switch's own clip ends (src/script).
// Where she stands: after her walk-up (World::usePose, Player::approach) the record's stand pose, the switch's HInfo
// marker [O 0x703B50 Engagement_ComputeSwitchUsePose_guess, Wine 4525]. Without one [I]: useDistance (engagement record +0x44) out of the point of the
// switch's solid collision boxes nearest her (0x6F4740 Engagement_ComputeStandPoint's query) along that face's horizontal normal, facing it, the box queried at
// its own centre height; without a solid box, useDistance out of its origin along the local horizontal axis she is
// most along. Switches without a clip of their own (l4_ballcourt pole lever 6502) play the
// button press as she stands.
namespace {
// The nearest point of an object's solid collision boxes (instance frame `frame`) to `from`, at `from`'s height, and that
// face's horizontal outward normal (inside a box: the face it is least deep behind). false: no solid box.
bool nearestSolidFace(const physics::ObjectPhysics& p, const glm::mat4& frame, vec3 from, vec3& at, vec3& out) {
    float best = 1e30f;
    for (const physics::Prim& prim : p.prims) {
        if (prim.kind != physics::PrimKind::Box || !prim.solid() || prim.segment < 0 || size_t(prim.segment) >= p.segments.size()) continue;
        const glm::mat4 box = frame * p.segments[size_t(prim.segment)] * glm::translate(glm::mat4(1), prim.pos) * glm::mat4_cast(prim.rot);
        const vec3 q(glm::inverse(box) * glm::vec4(from.x, from.y, box[3].z, 1));
        const vec3 half = prim.size * 0.5f, c = glm::clamp(q, -half, half);
        vec3 n = q - c;
        if (glm::dot(n, n) < 1e-6f) { // inside: the face she is least deep behind
            const vec3 depth = half - glm::abs(q);
            const int k = depth.x < depth.y ? (depth.x < depth.z ? 0 : 2) : (depth.y < depth.z ? 1 : 2);
            n = vec3(0), n[k] = q[k] < 0 ? -1.0f : 1.0f;
        }
        vec3 nw(box * glm::vec4(n, 0));
        nw.z = 0;
        const float d = glm::length(q - c);
        if (glm::length(nw) < 1e-3f || d >= best) continue;
        best = d, at = vec3(box * glm::vec4(c, 1)), out = glm::normalize(nw);
    }
    return best < 1e30f;
}
} // namespace

void World::useSwitchClip(const script::Object& o) {
    const auto& s = player_.state();
    const std::string own = "use:" + std::to_string(o.laraClip);
    if (o.graph) {
        // The graph may already have changed its enabled records. Use the pose
        // captured at the press, while its marker was still engaged (S1409).
        if (s.water >= 0 && pendingUse_.uid == o.uid && pendingUse_.what == PendingUse::Use) {
            const auto p = std::exchange(pendingUse_, {});
            // Use the same transition the graph actually accepted. Both a locked
            // and a free wheel animate, with different player clips.
            const auto& uses = o.graph->set->swimUses;
            if (const auto use = uses.find(o.graph->usedSwimPattern); use != uses.end())
                player_.swimUse("use:" + std::to_string(use->second.id), {p.pos, p.yaw}, p.settle, use->second.startFrame);
            else if (o.laraClip)
                player_.swimUse(own, {p.pos, p.yaw}, p.settle, 0);
        }
        return;
    }
    if (pendingUse_.uid && pendingUse_.what == PendingUse::Use) { // after her walk-up: at the record's stand point, the last stretch a slide while the clip plays
        const PendingUse p = std::exchange(pendingUse_, {});
        if (p.uid == o.uid) {
            player_.use(o.laraClip && anims_.find(own) ? own : std::string("use:2441"), vec3(vec2(p.pos), s.pos.z), p.yaw, p.settle);
            return;
        }
    }
    if (!o.laraClip || !anims_.find(own)) {
        player_.use("use:2441", s.pos, s.yaw);
        return;
    }
    const float distance = o.useDistance > 20 && o.useDistance < 500 ? o.useDistance : 135.0f; // [I] the wall switch's
    const glm::mat4 frame = glm::rotate(glm::translate(glm::mat4(1), o.pos), o.rot.z, vec3(0, 0, 1));
    vec3 at(0), out(0);
    const physics::ObjectPhysics* p = objectPhysics(o.name);
    const bool found = p && nearestSolidFace(*p, frame, s.pos, at, out);
    if (!found) {
        const vec3 lx(std::cos(o.rot.z), std::sin(o.rot.z), 0), ly(-lx.y, lx.x, 0), d = s.pos - o.pos;
        out = std::abs(glm::dot(d, lx)) > std::abs(glm::dot(d, ly)) ? lx : ly;
        if (glm::dot(d, out) < 0) out = -out;
        at = o.pos;
    }
    player_.use(own, vec3(vec2(at + out * distance), s.pos.z), std::atan2(-out.y, -out.x));
}

// Lara pushes / pulls uber objects by their push / pull engagement records only (pushUberHandle: tru.exe's PushPull
// state starts from the record she engages; the l7 Thor towers 8398-8400, "pu", carry one on their model 0 section).
// Before, interact within reach of any uber object riding a level prismatic joint gripped it and the stick moved it at
// the push-block speed, whatever its records, brakes or the gear it asks for.
void World::pushUberJoints(const Actions& a) {
    constexpr float kSpeed = 120; // a hinge's grip point, units per second [I]
    uberGrip_ = vec3(0), uberPush_ = {}, uberPush3_ = {};
    pushUberHandle(a, kSpeed);
}

// Uber section `section`'s first transition out of its state with trigger `trigger` and parameter `param` starts
// (0x6D4790 UberObjectSection_TriggerEngage / 0x6D4810 UberSection_TriggerRelease: an idle section, not removed). [I] The transition's condition check (0x4D0E10 UberTransition_CheckCondition) is not run.
bool World::uberTrigger(int32_t uid, size_t section, uint32_t trigger, uint32_t param) {
    const auto rt = uberRuntime_.find(uid);
    const auto data = uberData_.find(uid);
    if (rt == uberRuntime_.end() || data == uberData_.end() || !data->second || section >= rt->second.sections.size()) return false;
    const auto& s = rt->second.sections[section];
    const auto& sec = data->second->sections[section];
    if (s.removed || s.transition >= 0 || s.state < 0 || size_t(s.state) >= sec.stateOut.size()) return false;
    for (const uint32_t ti : sec.stateOut[size_t(s.state)])
        if (sec.transitions[ti].trigger == trigger && sec.transitions[ti].param == param) {
            uberBegin(uid, section, ti);
            return true;
        }
    return false;
}

// The simulated hinge / prismatic joint moving uber section `section`: the one whose body B it is, else (following
// live fixed joints, type 8, from their body B to body A) the one moving the section it is fixed to; -1 none.
// ca_uo_calendar: the handles (section 1) are fixed (joint 6) to the ring (section 5), which turns on hinge joint 2.
// A removed fixed joint holds nothing (action 10 freed its body B).
int32_t World::uberSectionJoint(int32_t uid, int32_t section) const {
    const auto rt = uberRuntime_.find(uid);
    const auto data = uberData_.find(uid);
    if (rt == uberRuntime_.end() || data == uberData_.end() || !data->second) return -1;
    const auto& joints = data->second->joints;
    for (int depth = 0; depth < 8 && section >= 0; ++depth) {
        for (const auto& [index, j] : rt->second.joints)
            if (joints[size_t(index)].bodyB == section) return index;
        int32_t next = -1;
        for (const int32_t index : rt->second.fixed)
            if (joints[size_t(index)].bodyB == section) next = joints[size_t(index)].bodyA;
        section = next;
    }
    return -1;
}

// Joint coordinates live in body A's frame (0x4D8000). The slide of each Bhogavati mirror turns with its hub.
vec3 World::uberJointAxis(int32_t uid, int32_t joint) const {
    const auto& j = uberRuntime_.at(uid).joints.at(joint);
    const int32_t a = uberData_.at(uid)->joints[size_t(joint)].bodyA;
    if (a >= 0)
        if (const auto* parent = uberJoint(uid, uberSectionJoint(uid, a)); parent && parent->hinge)
            return glm::angleAxis(parent->x, parent->axis) * j.axis;
    return j.axis;
}

vec3 World::uberJointPivot(int32_t uid, int32_t joint) const {
    const auto& j = uberRuntime_.at(uid).joints.at(joint);
    const int32_t base = uberData_.at(uid)->joints[size_t(joint)].bodyA;
    if (base >= 0)
        if (const auto* parent = uberJoint(uid, uberSectionJoint(uid, base)); parent && !parent->hinge)
            return j.pivot + parent->axis * parent->x;
    return j.pivot;
}

int pushWay(vec2 stick) {
    if (glm::length(stick) <= 0.5f) return 0;
    const float angle = std::abs(glm::degrees(std::atan2(stick.x, stick.y))); // off forward
    return angle < 0.5f * kPushForwardArc ? 1 : angle > 180.0f - 0.5f * kPushBackArc ? -1 : stick.x < 0 ? 2 : -2;
}

vec2 pushDirection(vec2 stick) {
    const float length = glm::length(stick);
    if (length <= 0.5f) return vec2(0);
    const float angle = glm::degrees(std::atan2(stick.x, stick.y)), off = std::abs(angle); // off forward, + to her right
    const float fwd = 0.5f * kPushForwardArc, back = 180.0f - 0.5f * kPushBackArc;
    const float turn = glm::radians(off < fwd ? 0.0f : off > back ? 180.0f : 180.0f * (off - fwd) / (back - fwd));
    return vec2(std::copysign(std::sin(turn), angle), std::cos(turn)) * std::min(length, 1.0f);
}

PushDrive pushDrive(float mass, float strength, float brake) {
    // [I] whether she moves it at all: the bound on the object's own mass against the brake (the towers' 474 between
    // 3.5 x 132.7 and 5.5 x 132.7), as before the trace.
    const float full = std::min(mass * kPushImpulsePerMass, kPushImpulse) * strength;
    if (mass <= 0 || full <= brake) return {};
    // 0x73F390 PushPull_ApplyProxyImpulse puts the impulse on the PROXY body with the proxy's mass in the bound; the proxy is bound to the object,
    // so the two move together: the object's share is m / (m + M) of it (1 / 9 of m x 0.7585 x strength a step).
    const float proxy = kPushProxyMass * mass;
    const float impulse = std::min(proxy * kPushImpulsePerMass, kPushImpulse) * strength * mass / (mass + proxy);
    return {std::min(kPushSpeed * strength, kPushMomentum * strength / proxy), impulse * (full - brake) / full};
}

bool carriesNeeded(std::span<const std::string> needs, const std::string* held, const std::set<std::string>& carried) {
    return needs.empty() || std::ranges::any_of(needs, [&](const std::string& n) { return held ? n == *held : carried.contains(n); });
}

// Lara's push / pull records (kind 1: ca_uo_calendar(_b)'s push handles, section 1 set 528 records at segments 10 / 20,
// section 0's set 540 once the headdress is in; the Thor mechanisms: slide doors, the rubble block, the towers).
// tru.exe: interact inside one puts her into her PushPull state, whose entry (0x73F4D0 PushPull_StateEnter) posts INSTANCE message 0x158 to
// the engaged instance and runs its script's vt 49 (0x701310 Instance_PushPullGrab with value 1; another state posts it with 3); the uber
// section (0x6D5AC0 UberObjectSection_TR8_HandleMessage case 0x158: Lara's engaged record must be in its current set, section idle) starts the transition
// with trigger 20 and parameter = the record's kind (0x6D4790 UberObjectSection_TriggerEngage; calendar section 1: 3 -> 1); letting go posts 0x14F and
// runs vt 50 (0x701350 Instance_PushPullRelease): trigger 21 (0x6D4810 UberSection_TriggerRelease; section 1: 1 -> 5, which locks the ring's hinge, then back to 3 after
// 1.5 s). The Thor scripts' vt 49 sets her pull strength (script::Runtime::pullStrength) and frees the mechanism
// (the slide doors' command 0: braked state 2 -> free state 1), vt 50 resets it to 1 and brakes it again.
// While she grips, the stick pushes / pulls the joint moving the section and she moves with it. The stick picks one of
// four ways by its angle off her facing [O 0x6F1450 PushPull_PickStickDirection with lara.drm player data +0xC8C pushForwardAngle / +0xC90 pullBackAngle = 60 / 30 degrees]:
// within 30 degrees forward, within 15 of straight back, else left / right. [I] Ours measures the angle on the stick
// itself (tru.exe: the camera-relative stick against her facing) and moves a joint only the way it can go: a joint
// lying across her facing (the slide doors; a hinge whose tangent at her grip point does: the l2_maproom hub's panel)
// by left / right, one along it by forward / back.
// Prismatic joints [O 0x74AC00 PushPull_StateUpdate / 0x73F390 PushPull_ApplyProxyImpulse, player data +0xC7C pushVelocity / +0xC80 pushForce / +0xC84 pushImpulseMassScale / +0xC88 pushImpulseMax]: her target speed is
// min(23.704 x strength, 2054.36 x strength / M) units a 30 Hz frame and each 1/60 s step's impulse, put on the proxy,
// is at most min(M x 0.7585, 142.225) x strength, M = the PushPull proxy body's mass, 0.125 (+0xC98 gripParam) of the object's m
// [I fitted to the Wine trace of block 6504, docs/GAMEPLAY.md "Push and pull objects": a constant 212 units/s^2];
// [I] a joint motor holding still with at least m x 0.7585 x strength (the braked doors, 3.16e6) keeps the joint where
// it is, a weaker one (the retracted towers' 474 against 5.5 x 132.7) leaves her that share of her impulse. Hinges: [I] her grip point moves at `speed` (the push-block speed), unbounded.
// She faces the object's side she grips (Player::grip, the thor_* clips): [I] a record with a facing cone (shape 2: the
// slide doors' handles) turns her against the cone's heading, toward the handle; others keep her own facing, squared
// to the joint. [I] The PushPull proxy body (0x7358E0 LaraIK_PushPullTarget_guess+0x170 "PushPull Proxy") is not simulated, nor the record kind 3
// (0x6D5AC0 UberObjectSection_TR8_HandleMessage also posts game-tracker message 0x1D for it). True: Lara grips one.
namespace {
glm::mat4 recordFrame(const physics::ObjectPhysics& p, const glm::mat4& frame, const physics::Engagement& e, const std::vector<glm::mat4>* skin = nullptr);
}
// Class 34 push / pull records live on the instance, not an uber section. The same grip can turn
// a planar root and later move it along the rail when its script releases that limit. The marker
// frame stays in the base, so turning does not turn the rail. The script remains the sole owner of
// stops, release timing and the consequences of entering a range.
bool World::pushRigidHandle(const Actions& a, float speed) {
    const auto uid = uberHandle_.uid;
    const auto* o = script_.find(uid);
    auto it = rigidJoints_.find(uid);
    if (!o || o->hidden || o->dead || o->interactionDisabled || it == rigidJoints_.end()) {
        if (o) script_.engage(uid, -1, uberHandle_.kind, false);
        uberHandle_ = {};
        return false;
    }
    auto& axes = it->second;
    const vec3 pos = player_.state().pos;
    const vec3 centre = vec3(introModel(*o) * o->body[3]) + o->offset;
    const vec3 inward(vec2(centre - pos), 0);
    if (glm::length(inward) < 1.0f) return false;
    uberGrip_ = glm::normalize(inward);
    const int way = pushWay(a.move);
    const vec3 left(-uberGrip_.y, uberGrip_.x, 0);
    const vec3 want = way == 1 ? uberGrip_ : way == -1 ? -uberGrip_ : way == 2 ? left : way == -2 ? -left : vec3(0);
    for (auto& [k, j] : axes) {
        if (k >= 3) break;
        if (j.limited && j.lo >= j.hi) continue;
        const vec3 arm = j.hinge ? glm::cross(j.axis, pos - j.pivot) : j.axis;
        const float rate = glm::length(vec2(arm));
        if (rate < 1e-3f) continue;
        const float projection = glm::dot(want, arm) / rate;
        const float brake = j.motor && j.force > 0 ? j.force / rate : 0.0f;
        const auto d = pushDrive(std::max(j.mass, 1.0f), script_.pullStrength(), brake);
        if (d.speed <= 0) continue;
        j.grip = true;
        j.pushBound = d.impulse * rate;
        if (std::abs(projection) <= 0.7071f) continue;
        j.push = std::copysign(j.hinge ? speed / (30.0f * rate) : d.speed, projection);
        uberPush_ = {uid, k + 1, j.x, true};
        uberMoving_ = way;
        break;
    }
    return true;
}

bool World::pushUberHandle(const Actions& a, float speed) {
    const auto& s = player_.state();
    uberMoving_ = 0;
    // MustDetach's stand-in (kPushDetachLevel; tru.exe 0x73F900 PlayerSC_PushPull_MustDetach tests the proxy's speed, spin and tilt) [I]: the body
    // she grips left her grip (it fell off an edge, or was held back while she went on).
    bool slipped = false;
    if (const auto* j = uberHandle_.hold ? uberSlide(uberHandle_.uid) : nullptr) {
        const vec3 d = s.pos - j->x - *uberHandle_.hold;
        slipped = glm::length(vec2(d)) > kPushDetachLevel || -d.z > kPushDetachHeight; // upward only [O 0x73F9C3 PlayerSC_PushPull_MustDetach+0xC3]: a body settling down under her grip (d.z > 0) does not shake her off
    }
    if (uberHandle_.uid && (!a.interact || held_ || slipped || (s.state != State::Block && !player_.canInteract()))) {
        if (uberHandle_.section >= 0) uberTrigger(uberHandle_.uid, size_t(uberHandle_.section), 21, uint32_t(uberHandle_.kind));
        script_.engage(uberHandle_.uid, -1, uberHandle_.kind, false);
        uberHandle_ = {};
    }
    // (a press a switch took this tick, src/script, grips nothing: one press acts on one object)
    if (!uberHandle_.uid && a.interact && !interactHeld_ && !held_ && !script_.used() && player_.canInteract()) {
        const Engaged e = engaged();
        const auto* o = e.uid ? script_.find(e.uid) : nullptr;
        if (e.record && e.section < 0 && e.record->kind == 1 && o && rigidJoints_.contains(e.uid)) {
            uberHandle_ = {e.uid, -1, e.record->kind};
            uberHandle_.gear = !e.record->needs.empty();
            uberHandle_.segment = e.record->segment;
            script_.engage(e.uid, e.record->segment, e.record->kind, true);
        } else if (e.record && e.section >= 0 && e.record->kind == 1 && o) {
            uberHandle_ = {e.uid, e.section, e.record->kind};
            uberHandle_.gear = !e.record->needs.empty();
            uberHandle_.segment = e.record->segment;
            const auto* p = e.record->shape == 2 ? uberSectionPhysics(*o, size_t(e.section)) : nullptr;
            if (const auto frame = p ? uberSectionFrame(*o, size_t(e.section)) : std::nullopt) {
                const auto skin = uberSectionPose(o->uid, e.section);
                vec3 out = glm::mat3(recordFrame(*p, *frame, *e.record, skin ? &*skin : nullptr)) *
                           vec3(std::cos(e.record->heading), std::sin(e.record->heading), 0);
                out.z = 0;
                if (glm::length(out) > 1e-3f) uberHandle_.face = -glm::normalize(out);
            }
            uberTrigger(e.uid, size_t(e.section), 20, uint32_t(e.record->kind));
            script_.engage(e.uid, e.record->segment, e.record->kind, true);
        } else if (e.record && e.section >= 0 && e.record->kind == 8 && o) {
            // An uber section's "use" record (the rune symbols ar_uo_rune_wall_switch_*: one section, kind 8, a cylinder
            // of r 553.1 and 632.1 high centred 158 under the symbol, cone 95 degrees about its facing; offered in state 1
            // only, action 0x1D). Her use posts 0x158 to the section she engages [O 0x701310 Instance_PushPullGrab -> 0x6D5AC0 UberObjectSection_TR8_HandleMessage]: trigger 20
            // with the record's kind starts the transition (1 -> 0, its clip), whose state event reaches the script's
            // vt 54 -> vt 55 ("activated"). [I] her clip: the object's own Lara clip as the class-6 switches'.
            // She walks up to the record's stand point first (0x719520 Lara_FindEngagementRecord -> 0x704730 Engagement_StartSwitchUse -> 0x703B50 Engagement_ComputeSwitchUsePose_guess: pose type 3, the
            // section's marker 10), as at the wall switches; the trigger waits for her (below).
            if (const auto pose = usePose(*o, *e.record, e.section); pose && player_.approach(*pose))
                pendingUse_ = {e.uid, pose->pos, pose->yaw, settleSeconds(*e.record), e.section};
            else if (uberTrigger(e.uid, size_t(e.section), 20, 8))
                useSwitchClip(*o);
        }
    }
    if (pendingUse_.uid && pendingUse_.what == PendingUse::Use && pendingUse_.section >= 0 && player_.approachDone()) { // her walk-up to an uber section's use record ends
        const int32_t uid = pendingUse_.uid;
        const auto section = size_t(pendingUse_.section);
        if (const auto* o = script_.find(uid); o && uberTrigger(uid, section, 20, 8)) useSwitchClip(*o);
        else pendingUse_ = {};
    }
    if (!uberHandle_.uid) return false;
    if (uberHandle_.section < 0) return pushRigidHandle(a, speed);
    int32_t index = uberSectionJoint(uberHandle_.uid, uberHandle_.section);
    auto rt = uberRuntime_.find(uberHandle_.uid);
    // A gripped section that no joint record names as its body (ca_pu_thor_debris: one section, no joint record) is a
    // free body: tru.exe's PushPull drives the object's body directly [O 0x74AC00 PushPull_StateUpdate / 0x73F390 PushPull_ApplyProxyImpulse], no joint consulted. On
    // the first grip it gets a world three-axis joint (makeUberJoint3, index joints.size() + section, as a type-7
    // record: no limit, no motor) and moves as the push blocks do below. A section whose records are not created yet
    // (or were removed) is not free: it stays where its state has it.
    if (rt != uberRuntime_.end() && index < 0 && size_t(uberHandle_.section) < rt->second.sections.size() &&
        uberSectionJoint3(uberHandle_.uid, uberHandle_.section) < 0) {
        const auto& data = *uberData_.at(uberHandle_.uid);
        auto& sec = rt->second.sections[size_t(uberHandle_.section)];
        const auto* o = script_.find(uberHandle_.uid);
        const bool recorded = std::ranges::any_of(data.joints, [&](const formats::UberJoint& j) { return j.bodyB == uberHandle_.section; });
        const int32_t own = int32_t(data.joints.size()) + uberHandle_.section;
        if (o && !o->loose && !sec.removed && !sec.freed && !recorded)
            if (auto made = makeUberJoint3(uberHandle_.uid, own)) rt->second.joints3[own] = *made, sec.held = true;
    }
    const vec3 fwd0 = uberHandle_.face != vec3(0) ? uberHandle_.face : vec3(std::cos(s.yaw), std::sin(s.yaw), 0);
    // A section on a three-axis joint (the push blocks, the Thor pillars: ca_pu_thor_pillar itself, the others through
    // their hinge) goes where she pushes or pulls it [O 0x74AC00 PushPull_StateUpdate: an impulse-bounded velocity on the object's body,
    // turned off her facing by the stick (pushDirection); nothing in the PushPull state knows the joint], with
    // pushDrive's speed and impulse for the mass on the joint. A motor braking X / Y (the blocks' and pillars' state 1
    // while their hinge turns, the blocks' locked state 3) takes its bound off the impulse, as the doors' brake does.
    if (const int32_t slide = rt != uberRuntime_.end() ? uberSectionJoint3(uberHandle_.uid, uberHandle_.section) : -1; slide >= 0) {
        auto& j = rt->second.joints3.at(slide);
        uberGrip_ = glm::normalize(vec3(fwd0.x, fwd0.y, 0));
        if (!uberHandle_.hold) uberHandle_.hold = s.pos - j.x;
        const vec2 dir = pushDirection(a.move);
        const vec3 right(uberGrip_.y, -uberGrip_.x, 0);
        float brake = 0;
        for (size_t k = 0; k < 2; ++k)
            if (j.motor[k] && j.speed[k] == 0 && j.force[k] > 0) brake = std::max(brake, j.force[k]);
        const PushDrive d = pushDrive(std::max(j.mass, 1.0f), script_.pullStrength(), brake); // (no joint friction while she grips [I])
        if (d.speed <= 0) return true; // held: her strength does not move it
        // 0x74AC00 PushPull_StateUpdate runs every frame of the state: without the stick the velocity asked is zero, with the same bound.
        j.grip = true, j.push = (uberGrip_ * dir.y + right * dir.x) * d.speed, j.pushBound = d.impulse;
        j.pushGain = 0.25f * kPushProxyMass / (1 + kPushProxyMass); // a quarter of the error on the proxy, shared with the object
        uberPush3_ = {uberHandle_.uid, slide, j.x};
        if (dir != vec2(0)) uberMoving_ = std::abs(dir.y) >= std::abs(dir.x) ? (dir.y > 0 ? 1 : -1) : dir.x < 0 ? 2 : -2;
        return true;
    }
    if (index < 0 || rt == uberRuntime_.end()) {
        uberGrip_ = fwd0; // gripped, nothing moves
        return true;
    }
    // A push acts on the body, not just its last joint (0x73F390). On a radial slide the same handle travels
    // along the diameter and around its hub. The section's own range watches unlock the other path at a junction.
    const int way = pushWay(a.move);
    auto& rail = rt->second.joints.at(index);
    const int32_t base = uberData_.at(uberHandle_.uid)->joints[size_t(index)].bodyA;
    const int32_t pivot = !rail.hinge && base >= 0 ? uberSectionJoint(uberHandle_.uid, base) : -1;
    const auto* hub = pivot >= 0 ? uberJoint(uberHandle_.uid, pivot) : nullptr;
    // A vertical slide on a vertical hinge has no horizontal stroke. A push on its
    // handle turns the parent (the calendar's outer lever). A radial slide on a
    // hinge, such as a mirror base, can move along both axes independently.
    const bool axial = hub && hub->hinge && std::abs(glm::dot(rail.axis, hub->axis)) > 0.999f;
    if (axial) index = pivot;
    const bool radial = hub && hub->hinge && !axial;
    if (radial) {
        if (!uberHandle_.faceSet) uberHandle_.face = fwd0, uberHandle_.faceAt = hub->x, uberHandle_.faceSet = true;
        uberGrip_ = glm::angleAxis(hub->x - uberHandle_.faceAt, hub->axis) * uberHandle_.face;
        const vec3 axis = uberJointAxis(uberHandle_.uid, index);
        const vec3 push = std::abs(way) == 2 ? vec3(uberGrip_.y, -uberGrip_.x, 0) : uberGrip_;
        if (std::abs(glm::dot(push, axis)) < std::abs(glm::dot(push, glm::cross(hub->axis, axis)))) index = pivot;
        // The other degree of freedom is held while she grips, including when she stops at an alignment.
        rt->second.joints.at(pivot).grip = true;
        rail.grip = true;
    }
    auto& j = rt->second.joints.at(index);
    // The handle's facing turns with its hinge: she is carried round and keeps facing it (the facing was the record
    // cone's at the grip only: a quarter turn on, the cog wheel's "right" fell on the tangent's other side every
    // other tick and the wheel stood, l5_valgrind 7312 at 11 degrees off its solved position).
    vec3 fwd = fwd0;
    if (j.hinge && uberHandle_.face != vec3(0)) {
        if (!uberHandle_.faceSet) uberHandle_.faceAt = j.x, uberHandle_.faceSet = true;
        fwd = vec3(glm::rotate(glm::mat4(1), j.x - uberHandle_.faceAt, j.axis) * glm::vec4(uberHandle_.face, 0));
    }
    const vec3 centre = uberJointPivot(uberHandle_.uid, index);
    vec3 grip = s.pos;
    if (j.hinge && uberData_.at(uberHandle_.uid)->joints[size_t(index)].bodyB != uberHandle_.section) {
        // The handle can be on a child of the rotating body. Use the marker as
        // the grip point even when she approaches off-centre. On the
        // calendars the whole inner assembly also slides when the gears separate.
        if (const auto at = uberSectionMarker(uberHandle_.uid, uberHandle_.section, uberHandle_.segment)) grip = *at;
    }
    vec3 along = j.hinge ? glm::cross(j.axis, grip - centre) : uberJointAxis(uberHandle_.uid, index);
    along.z = 0;
    const float rate = glm::length(along);
    if (rate < 1e-3f) {
        uberGrip_ = fwd;
        return true;
    }
    const vec3 dir = along / rate;
    // The joint lies across her facing: a slide door, and a hinge whose record's facing cone turns her to the axis's side
    // of its handle (l2_maproom's hub panel: she faces the hub's axis, the panel moves sideways). Before, a hinge always took her facing for the
    // tangent, so the panel's forward / back flipped with the sign of a dot product near 0 and a sidestep did nothing.
    // [I] Other hinges keep her squared to the tangent (the calendars' push handles, pushed forward): only a cone that
    // faces her within 15 degrees of square to the tangent makes the hinge a sideways one.
    if (!radial) {
        const float facing = std::abs(glm::dot(fwd, dir));
        if (uberHandle_.across < 0) // decided where she grips: carried round a hinge, her facing follows the handle
            uberHandle_.across = (j.hinge ? uberHandle_.face != vec3(0) && facing < 0.2588f : facing < 0.7071f) ? 1 : 0;
        if (uberHandle_.across) {
            const vec3 face = fwd - dir * glm::dot(fwd, dir);
            uberGrip_ = glm::normalize(face);
        } else {
            uberGrip_ = glm::dot(fwd, dir) < 0 ? -dir : dir;
        }
    }
    const vec3 left(-uberGrip_.y, uberGrip_.x, 0);
    const vec3 want = way == 1 ? uberGrip_ : way == -1 ? -uberGrip_ : way == 2 ? left : way == -2 ? -left : vec3(0);
    const float drive = glm::dot(want, dir); // +-1 along the joint, 0 where it cannot go
    const bool driven = std::abs(drive) > 0.7071f;
    const float sign = drive > 0 ? 1.0f : -1.0f;
    if (j.hinge) {
        if (!driven) return true;
        // [I] As the prismatic joints: a motor holding the hinge still with more than her push's moment (the
        // push impulse bound at her lever arm) keeps it. ar_pu_cog_wheel_level_1a [O data]: gripped (state 1)
        // 54 940, which she turns (208 000 at the panel's 1465); in the solved position (state 3, range -2..2
        // degrees entered) 1.33e7 for its second: the wheel stops there.
        if (j.motor && j.speed == 0 && j.force > 0 && kPushImpulse * script_.pullStrength() * rate <= j.force) return true;
        j.push = sign * speed / rate / 30.0f;
    } else {
        const PushDrive d = pushDrive(std::max(j.mass, 1.0f), script_.pullStrength(), j.motor && j.force > 0 ? j.force : 0.0f);
        if (d.speed <= 0) return true; // held: her strength does not move it
        // Without the stick she asks for no velocity with the same bound (0x74AC00 PushPull_StateUpdate every frame); [I] not against a
        // script motor that is running (the towers' retraction): that has the joint while she does not push.
        if (!driven && j.motor) return true;
        j.grip = true, j.push = driven ? sign * d.speed : 0.0f, j.pushBound = d.impulse;
    }
    uberPush_ = {uberHandle_.uid, index, j.x};
    if (driven) uberMoving_ = way;
    return true;
}

// Range watches (0x4937A0 PhysMultibody_CheckRangeWatches) on the joint positions of the last physics step (World::stepPhysics): a value entering
// [lo, hi) sends trigger 14, leaving it 15, to the watching section's current state (0x4D5B10 UberSection_OnJointRangeWatch_Thunk -> 0x4D5A50 UberSection_OnJointRangeWatch; ignored
// during a transition). Mode 0 watches the position (units / degrees), 1 the velocity per second.
void World::uberWatches(int32_t uid) {
    auto& rt = uberRuntime_[uid];
    const auto& data = *uberData_.at(uid);
    for (auto& w : rt.watches) {
        const auto j = rt.joints.find(w.joint);
        const auto j3 = rt.joints3.find(w.joint);
        if ((j == rt.joints.end() && j3 == rt.joints3.end()) || w.mode > 1) continue;
        const auto& range = data.params[size_t(w.range)];
        bool in = false;
        if (j3 != rt.joints3.end()) { // a kind-7 range {axis, lo, hi}: that axis of the joint (0x48F1D0 PhysJoint_GetDofPosition / 0x48F3B0 PhysJoint_GetAxisVelocity case 10)
            if (range.kind != 7 || range.axis < 0 || range.axis > 2) continue;
            const float value = w.mode == 0 ? j3->second.x[range.axis] : j3->second.v[range.axis] * 30.0f;
            in = range.v[1] <= value && value < range.v[2];
        } else {
            const float unit = j->second.hinge ? glm::degrees(1.0f) : 1.0f;
            float value = (w.mode == 0 ? j->second.x : j->second.v * 30.0f) * unit;
            // 0x48F1D0 -> 0x4E1EF0 -> 0x4DA930 reads atan2 (0x8133CA). Jolt's accumulated angle is
            // continuous for links and carrying, but a section sees the same sector on every lap.
            if (w.mode == 0 && j->second.hinge) value = std::remainder(value, 360.0f);
            in = range.a <= value && value < range.b;
        }
        if (in == w.inside) continue;
        w.inside = in;
        const auto& s = rt.sections[size_t(w.section)];
        const auto& sec = data.sections[size_t(w.section)];
        if (s.transition >= 0 || s.state < 0 || size_t(s.state) >= sec.stateOut.size()) continue;
        for (const uint32_t ti : sec.stateOut[size_t(s.state)]) {
            const auto& t = sec.transitions[ti];
            if (t.trigger == (in ? 14u : 15u) && t.param == w.mode && t.joint == w.joint && t.range == w.range) {
                uberBegin(uid, size_t(w.section), ti);
                break;
            }
        }
    }
}

// Start transition `transition` (0x4D4A00 UberSection_StartTransition): leaves the state (event 2), starts the transition (3). With flags 1 its
// animation plays once on the section instance; with flags 2 too it lasts the clip, else it ends on the next update.
// [U] instance +0x18 bit 0 suppresses the animation; never seen set on a section.
void World::uberBegin(int32_t uid, size_t section, uint32_t transition) {
    const auto& data = *uberData_.at(uid);
    const auto& t = data.sections[section].transitions[transition];
    auto& rt = uberRuntime_[uid];
    auto& s = rt.sections[section];
    const int32_t left = s.state;
    // 0x4D4A00 leaves the state clock (+0x88) intact. Only state entry resets it.
    s.state = -1, s.transition = int32_t(transition), s.length = 0;
    if ((t.flags & 1) && t.anim >= 0) {
        const float length = uberPlay(uid, section, t.animKind, uint32_t(t.anim), false);
        if (t.flags & 2) s.length = length;
    }
    uberStates_[uid][section] = 0xFFFFFFFFu;
    if (left >= 0) uberFire(uid, section, 2, uint32_t(left));
    uberFire(uid, section, 3, transition);
}

// Section updates (0x4D7550 UberSection_Update): a running transition ends into its target state; otherwise the state's automatic
// transitions (0x4D31E0 UberObjectSection::CheckAutoTransition: 1 after `param` seconds, 3 always, 9 when its condition list holds) start. Then the queued
// events run the uber scripts' vt 54.
void World::tickUber(float dt) {
    for (auto& [uid, rt] : uberRuntime_) {
        if (!script_.find(uid)) continue; // saved for a streamed-out unit, no instance to receive its events
        const auto data = uberData_.find(uid);
        if (data == uberData_.end() || !data->second) continue;
        // 0x5B2EF0 prepends each child. 0x5B3090 walks that list by +8.
        // A rider sees the state its earlier-created carrier had last tick.
        for (size_t i = rt.sections.size(); i-- > 0;) {
            auto& s = rt.sections[i];
            const auto& sec = data->second->sections[i];
            bool clipEnded = false;
            if (s.clip >= 0 && rt.anims) { // its anim component: a looping clip wraps, one played once holds its last frame
                const anim::Clip& clip = rt.anims->clips[size_t(s.clip)];
                const float d = float(clip.durationSeconds());
                s.clipTime += dt * s.rate;
                // A loop whose root ends away from its start is a step that repeats: it wraps at its last key (which is
                // the next round's first) and the step stays with the section (`carry`). [O data: the orbit rigs'
                // rotate clips are 44.55 / 75 / 35.5 / 52.9 / 86.9 degree turns of the root, C_rotate alone a whole
                // turn; I: tru.exe's root motion for object instances was not decoded.]
                if (const auto& step = rt.anims->rootStep[size_t(s.clip)]; s.loop && step && d > 0) {
                    const float period = d * float(clip.keyCount - 1) / float(clip.keyCount);
                    while (s.clipTime >= period) s.clipTime -= period, s.carry = s.carry * *step;
                } else
                s.clipTime = s.loop && d > 0 ? std::fmod(s.clipTime, d) : std::min(s.clipTime, d);
                clipEnded = !s.loop && s.clipTime >= d;
            }
            if (s.transition >= 0) {
                // 0x4D7611 waits for animation completion, not state age. Only old saves
                // without a clip have to finish a timed transition on their saved elapsed time.
                if (s.length == 0 || clipEnded || (s.clip < 0 && (s.time += dt) >= s.length))
                    uberEnter(uid, i, sec.transitions[size_t(s.transition)].to);
                continue;
            }
            if (s.state < 0 || size_t(s.state) >= sec.stateOut.size()) continue;
            for (const uint32_t ti : sec.stateOut[size_t(s.state)]) {
                const auto& t = sec.transitions[ti];
                // ponytail: probability (flags 0x10, tru.exe's LCG 0x8A9788 g_UberTransitionRandSeed) ignored; no state machine uses it on the route.
                // 0x4D7550 tests the timer before advancing it.
                const bool go = t.trigger == 3 || (t.trigger == 1 && s.time > std::bit_cast<float>(t.param) - 0.001f) ||
                                (t.trigger == 9 && uberHolds(uid, t.conditions)) ||
                                (t.trigger == 18 && sec.takesDamage && s.health <= std::bit_cast<float>(t.param) + 0.001f); // 0x6D49D0 UberObjectSection_TR8::CheckTransitionTrigger
                if (go) { uberBegin(uid, i, ti); break; }
            }
            // 0x4D764C charges this tick to the old state even when the auto check fired.
            s.time += dt;
        }
        // 0x4D66A0 samples the previous solve. A crossing starts a transition
        // here, and its state entry runs on the following section update.
        uberWatches(uid);
    }
    const auto physicsStart = std::chrono::steady_clock::now();
    stepPhysics(dt);
    tickTimes.physicsMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - physicsStart).count();
    for (size_t i = 0; i < uberEvents_.size(); ++i) { // handlers may send commands that queue more events
        const auto [uid, event] = uberEvents_[i];
        script_.uberEvent(uid, event);
    }
    uberEvents_.clear();
}

// One command table entry (0x4D77A0 UberObjectComposite::SendCommand -> 0x4D7680 UberSection_ExecuteCommandTarget per target): 1 sets the section's state, 2 starts the state's
// transition whose trigger is the payload, 3 / 4 the one with trigger 0xD / 0x10 and that parameter.
bool World::sendUberCommand(int32_t uid, uint32_t commandIndex) {
    const auto* object = script_.find(uid);
    if (!object) return false;
    const auto* data = prepareUber(*object);
    if (!data || commandIndex >= data->commands.size()) return false;
    auto& rt = uberRuntime_[uid];
    for (const auto& target : data->commands[commandIndex].targets) {
        if (target.type == 0 || target.section < 0 || size_t(target.section) >= rt.sections.size()) continue;
        const size_t i = size_t(target.section);
        const auto& sec = data->sections[i];
        if (target.type == 1) {
            if (target.payload < sec.stateOut.size()) uberEnter(uid, i, target.payload), rt.commanded = true;
            continue;
        }
        const auto& s = rt.sections[i];
        if (s.transition >= 0 || s.state < 0 || size_t(s.state) >= sec.stateOut.size()) continue; // busy (0x4D4BE0 UberSection_StartTransitionByTrigger)
        for (const uint32_t ti : sec.stateOut[size_t(s.state)]) {
            const auto& t = sec.transitions[ti];
            const bool match = target.type == 2 ? t.trigger == target.payload
                                                : t.trigger == (target.type == 3 ? 0xDu : 0x10u) && t.param == target.payload;
            if (match) {
                uberBegin(uid, i, ti), rt.commanded = true;
                break;
            }
        }
    }
    return true;
}

// A bullet's impulse on the object's watched joints, at their centre of mass (tru.exe: Havok applies it to the struck
// body; 0x4D5B10 UberSection_OnJointRangeWatch_Thunk then sees the joint leave its range): l1_kraken_room gear 32's column (section 12, braked by a 79
// motor) slides out and takes trigger 15 before switch 57 turns the gear. ponytail: the struck section is not resolved
// (every watched joint takes the impulse) and kShotImpulse [I] is not tru.exe's bullet value.
void World::uberShot(int32_t uid, vec3 dir) {
    constexpr float kShotImpulse = 3000.0f; // mass * units per frame
    const auto rt = uberRuntime_.find(uid);
    if (rt == uberRuntime_.end()) return;
    for (auto& [index, j] : rt->second.joints) {
        if (std::ranges::none_of(rt->second.watches, [&](const UberWatch& w) { return w.joint == index; })) continue;
        const vec3 d = glm::length(dir) > 0 ? glm::normalize(dir) : j.axis;
        const float m = j.hinge ? j.inertia : j.mass; // the joint's one degree of freedom: impulse at the centre of mass
        if (m <= 0) continue;
        j.v += (j.hinge ? glm::dot(glm::cross(j.arm, d), j.axis) : glm::dot(d, j.axis)) * kShotImpulse / m; // Scene picks it up
    }
}

// 0x6D4690 UberObjectSection_TR8_OnHitMessage, per section with +0x52 sectionFlags bit 0: health -= damage (floored at 0); an idle section in a state then starts its
// first transition of trigger 17 whose parameter the damage exceeds, or 19 whose parameter is the damage class. The
// hit message reaches every instance the area hits (0x69F1E0 Combat_AreaHit) or the bullet (World::fire) strike. [I] every section of
// the object takes it (the urns and barrels have one).
void World::damageObject(int32_t uid, float damage, int damageClass) {
    if (hitBreakable(uid, damageClass, true)) return; // class 30: its hit count (0x6D3160 Breakable_MessageHandler_6D3160)
    const auto rt = uberRuntime_.find(uid);
    const auto data = uberData_.find(uid);
    if (rt == uberRuntime_.end() || data == uberData_.end() || !data->second) return;
    for (size_t i = 0; i < rt->second.sections.size(); ++i) {
        const auto& sec = data->second->sections[i];
        auto& s = rt->second.sections[i];
        if (!sec.takesDamage || s.removed) continue;
        s.health = std::max(0.0f, s.health - damage);
        if (s.transition >= 0 || s.state < 0 || size_t(s.state) >= sec.stateOut.size()) continue;
        for (const uint32_t ti : sec.stateOut[size_t(s.state)]) {
            const auto& t = sec.transitions[ti];
            if ((t.trigger == 17 && damage > std::bit_cast<float>(t.param)) || (t.trigger == 19 && uint32_t(damageClass) == t.param)) {
                uberBegin(uid, i, ti);
                break;
            }
        }
    }
}

std::set<int32_t> World::removedObjects() const {
    std::set<int32_t> out;
    for (const auto& [uid, rt] : uberRuntime_)
        if (const auto d = uberData_.find(uid); d != uberData_.end() && d->second)
            for (size_t i = 0; i < rt.sections.size(); ++i)
                if (rt.sections[i].removed && d->second->sections[i].model == 0) out.insert(uid);
    return out;
}

std::vector<World::ObjectClip> World::objectClips() const {
    std::vector<ObjectClip> out;
    for (const auto& o : script_.objects()) {
        if (o.clips && o.clipNames && o.clipNames->size() == 2 && o.state != 0)
            out.push_back({o.uid, o.name, (*o.clipNames)[o.state == 1 ? 0 : 1], o.t, (*o.clips)[o.state == 1 ? 0 : 1].durationSeconds(),
                           o.state == 2, introModel(o)});
        else if (const auto rt = uberRuntime_.find(o.uid); rt != uberRuntime_.end()) {
            // every section instance's anim component running a clip (transitions, state actions 2 / 3; tru.exe runs
            // each instance's animation events, 0x5BA0D0 AnimEvents_RunKeyFrameRange): its events (fx_smash: the urn's shards and sound), in the
            // section's frame (its joint's motion).
            for (size_t i = 0; i < rt->second.sections.size(); ++i) {
                const auto& s = rt->second.sections[i];
                if (s.clip < 0 || !rt->second.anims) continue;
                const double d = rt->second.anims->clips[size_t(s.clip)].durationSeconds();
                if (!s.loop && s.clipTime >= d) continue;
                out.push_back({o.uid, o.name, rt->second.anims->names[size_t(s.clip)], s.clipTime, d, s.loop,
                               introModel(o) * uberSectionBody(o.uid, int32_t(i)).value_or(glm::mat4(1)), int(i)});
            }
        } else if (const auto& g = o.graph; g && g->clip >= 0 && size_t(g->clip) < g->set->names.size()) {
            const double d = g->set->clips[size_t(g->clip)].durationSeconds();
            // The graph clock keeps running on a held pose. The PC layer stops (0x43D2CE, 0x43CC4F);
            // restoring it must not play the elapsed part of the clip or records past its end.
            // A rider's body is its host marker in intro space (poseAnchored). Apply it once,
            // outside its own animation, just as Runtime::pose does for the rendered mesh.
            glm::mat4 model = introModel(o);
            if (o.body != glm::mat4(1)) model *= o.body;
            model[3] += glm::vec4(o.offset, 0);
            auto& clip = out.emplace_back(o.uid, o.name, g->set->names[size_t(g->clip)], g->t, d, g->loop, model);
            if (!g->loop) {
                clip.advanceFrom = std::clamp(g->t - script_.tickSeconds(), 0.0, d);
                clip.t = std::min(g->t, d);
            }
        }
    }
    return out;
}

std::vector<glm::mat4> World::objectBones(int32_t uid, int section) const {
    if (section >= 0) return uberSectionMatrices(uid, section).second;
    const auto* o = script_.find(uid);
    if (!o) return {};
    if (const auto& g = o->graph; g && g->clip >= 0 && size_t(g->clip) < g->set->clips.size()) {
        const auto& clip = g->set->clips[size_t(g->clip)];
        // A non-rider's rigid simulation replaces its clip (Runtime::pose).
        if (!clip.keyCount || ((o->body != glm::mat4(1) || o->offset != vec3(0)) && !script_.anchor(uid))) return {};
        const auto& sk = *g->set->skeleton;
        return anim::worldMatrices(sk, anim::sample(clip, sk, g->t, g->loop));
    }
    if (!o->skeleton) return {};
    const anim::Clip* clip = o->state == 0 ? o->rest.get() : o->clips ? &(*o->clips)[o->state == 1 ? 0 : 1] : nullptr;
    if (!clip) return {};
    return anim::worldMatrices(*o->skeleton, anim::sample(*clip, *o->skeleton, o->state == 0 ? 0.0 : o->t, o->state == 2));
}

void World::bindUber() {
    script_.setUberNative([this](int32_t uid, uint32_t function, uint32_t command, uint32_t,
                                 std::span<const script::vm::Value>, uint32_t& result) {
        const auto* object = script_.find(uid);
        if (!object) return false;
        const auto* data = prepareUber(*object);
        if (!data) return false;
        if (function == 5) return true; // initialize the command-driven section state machine
        if (function == 0) { // query (0x4AB6A0 UberObject_Query): its condition list on the current section states
            result = command < data->queries.size() && uberHolds(uid, data->queries[command]);
            return true;
        }
        if (function != 1) return false;
        // The command member is {uber object id, command word}; the word indexes the command table (0x4D77A0 UberObjectComposite::SendCommand).
        if (command >= data->commands.size() || !sendUberCommand(uid, command)) return false;
        result = 1;
        return true;
    });
}

void World::bindTerrain() {
    script_.setTerrainNative([this](int32_t, uint16_t streamUnit, uint32_t model, uint32_t function,
                                    std::span<const script::vm::Value> args, uint32_t& result) {
        LoadedUnit* addressed = nullptr;
        for (auto& candidate : units_) {
            for (const auto& source : units_) {
                const auto portal = std::find_if(source.data.portals.begin(), source.data.portals.end(), [&](const auto& p) {
                    return p.toStreamId == int16_t(streamUnit) && p.toUnit == candidate.data.name;
                });
                if (portal != source.data.portals.end()) { addressed = &candidate; break; }
            }
            if (addressed) break;
        }
        if (!addressed && units_.size() == 1) addressed = &units_[0];
        if (!addressed) return false;
        if (function == 3) {
            const auto enabled = addressed->data.col.terrainGroupEnabled(model);
            if (!enabled) return false;
            result = *enabled;
            return true;
        }
        if (function != 2 || args.size() != 1 || !addressed->data.col.terrainGroupEnabled(model)) return false;
        terrainStates_[{addressed->data.name, model}] = args[0].bits != 0;
        ++terrainVersion_;
        // The rebuild renumbers the objects' markup (units first, then objects in list order): her markup by its owner.
        const auto ledgeOwner = markupOwner(player_.state().ledge), waterOwner = markupOwner(player_.state().water),
                   holdOwner = markupOwner(player_.state().climbHold);
        rebuildCollision();
        PlayerState s = player_.state();
        s.ledge = ledgeOwner ? markupIndex(ledgeOwner->first, ledgeOwner->second) : -1;
        s.water = waterOwner ? markupIndex(waterOwner->first, waterOwner->second) : -1;
        s.climbHold = holdOwner ? markupIndex(holdOwner->first, holdOwner->second) : -1;
        player_.reindex(s); // the markup renumbered: not a placement
        return true;
    });
}

bool World::terrainDrawn(const LoadedUnit& unit, uint32_t terrainId) const {
    if (script_.overlayUnits().contains(unit.data.name)) return false;
    for (const auto& [id, group] : unit.data.terrainGroupOf)
        if (id == terrainId) return unit.data.col.groupEnabledAt(group);
    return true;
}

bool World::lightEnabled(std::string_view unit, uint32_t lightId) const {
    const auto it = lightStates_.find({std::string(unit), lightId});
    return it == lightStates_.end() || it->second;
}

void World::bindLightHealth() {
    script_.setLightNative([this](int32_t uid, uint32_t lightId, uint32_t function,
                                  std::span<const script::vm::Value> args, uint32_t& result) {
        const auto* object = script_.find(uid);
        if (!object) return false;
        const auto key = std::make_pair(object->unit, lightId);
        if (function == 2) {
            result = lightEnabled(key.first, key.second);
            return true;
        }
        if (function != 1 || args.size() != 1) return false;
        const bool enabled = args[0].bits != 0;
        auto [it, inserted] = lightStates_.try_emplace(key, true);
        if (it->second != enabled) {
            it->second = enabled;
            ++lightsVersion_;
        }
        return true;
    });
    script_.onPlayerAction = [this](script::Runtime::PlayerAction action) {
        switch (action) {
        case script::Runtime::PlayerAction::FillAdrenaline: combat_.fillAdrenaline(); break;
        case script::Runtime::PlayerAction::ResetFallOrigin: player_.resetFallOrigin(); break;
        }
    };
    script_.setHealthNative([this](uint32_t function, std::span<const script::vm::Value> args, uint32_t& result) {
        if ((function == 8 || function == 9) && args.empty()) {
            // 0x70A32A / 0x70A34E Lara_QueryInstance: ftol, clamp current to zero.
            const auto current = uint32_t(std::max(0.0f, health_.value()));
            result = function == 9 ? current : healthPercent(current, uint32_t(health_.max()));
            return true;
        }
        if (function == 5 && args.empty()) {
            // 0x4A5110 posts message 9. 0x71F336 requests state 8, subtype 2.
            health_.requestScriptDeath();
            return true;
        }
        // fn 1 (0x4A50F0 ScriptNative_HealthPostDamage): INSTANCE_Post(0xD, value), scripts pass 12345 to kill [I: absolute damage];
        // fn 2 (0x4A50D0 ScriptNative_HealthPostHit -> 0x5D3C90 INSTANCE_PostTypedDamageHit): hit message 0x11C with float(amount) and the type argument [I: same type ids].
        if (function == 1 && args.size() == 1) return health_.damage(float(int32_t(args[0].bits)), kDamageAbsolute), true;
        if (function == 3 && args.size() == 1) return health_.heal(float(int32_t(args[0].bits))), true; // message 5 (0x6F4EF0 Player_Heal)
        if (function == 2 && (args.size() == 1 || args.size() == 2))
            return health_.damage(float(int32_t(args[0].bits)), args.size() == 2 ? int(args[1].bits) : kDamageLight), true;
        return false;
    });
}

// markup SetEnabled (fn 0) / IsEnabled (fn 1): tru.exe 0x4A56B0 Markup_SetEnabled sets/clears bit 31 of the markup box flags, which the
// traversal queries skip; 0x4A5720 Markup_IsEnabled reports it (the owner-instance checks of 0x5BE2F0 MarkupBox_IsEnabled are not modelled).
void World::bindMarkup() {
    script_.setMarkupNative([this](const std::string& unit, uint32_t id, uint32_t function,
                                   std::span<const script::vm::Value> args, uint32_t& result) {
        const auto key = std::make_pair(unit, uint16_t(id));
        if (function == 1) {
            result = markupEnabled(unit, key.second);
            return true;
        }
        const bool enabled = (args[0].bits & 0xFF) != 0;
        if (enabled ? !disabledMarkup_.erase(key) : !disabledMarkup_.insert(key).second) return true; // unchanged
        for (const auto& u : units_)
            if (u.data.name == unit)
                for (size_t i = 0; i < u.data.col.markup.size(); ++i)
                    if (u.data.col.markup[i].id == key.second)
                        col_.markup[u.markupBase + i].type = enabled ? u.data.col.markup[i].type : kMarkupDisabled;
        return true;
    });
}

// ---- scripted water (tru.exe watervolumebase natives -> messages 0x1B3 / 0x1B4, handler 0x6AC340 WaterVolume_HandleMessage) ----------------
std::pair<collision::Markup*, const LoadedUnit*> World::waterVolume(int32_t uid) {
    for (const auto& u : units_)
        for (size_t i = 0; i < u.data.col.markup.size(); ++i)
            if (const auto& m = u.data.col.markup[i]; m.type == 10 && m.id == uint16_t(uid) && m.points.size() > kWaterIds)
                return {&col_.markup[u.markupBase + i], &u};
    return {nullptr, nullptr};
}

void World::applyWaterState(collision::Markup& m, vec3 offset) const {
    const auto it = waterStates_.find(int32_t(m.id));
    if (it == waterStates_.end()) return;
    const WaterState& s = it->second;
    m.points[1].z = s.surface + offset.z;
    m.points[kWaterSource] = s.sourceAt + offset, m.points[kWaterSink] = s.sinkAt + offset;
    m.points[kWaterFlow].x = s.strength;
    m.points[kWaterIds].x = s.source;
    m.points[kWaterIds].y = s.sink;
}

// Script lengths are 3.1605 units (0x7782D0 WaterVolumeNative_SetLevel / 0x778370 WaterVolumeNative_SetLevelToMarker: int(v x 3.1605 + 0.5)); GetDepth divides by it (x 0.31640562).
void World::bindWater() {
    script_.setWaterNative([this](int32_t uid, std::string_view type, uint32_t function, std::span<const int32_t> a,
                                  uint32_t& result) { return waterNative(uid, type, function, a, result); });
    // Player-sensor anchors (script::Runtime::tickSensors): an object's origin or one of its HInfo markers.
    script_.setAnchorAt([this](int32_t uid, int32_t marker) -> std::optional<vec3> {
        const script::Object* o = script_.find(uid);
        if (!o) return marker < 0 ? objectOrigin(uid) : std::nullopt;
        if (marker >= 0) {
            if (const auto m = markerFrame(*o, marker)) return vec3((*m)[3]);
            // 0x46DACC..0x46DB9A: after the active model, look for the HInfo ID on the other models.
            // The steam sensors on l5_valgrind's cog use markers on its moving sections, not its hub.
            if (const auto* u = uberDefinition(uid))
                for (size_t i = 0; i < u->sections.size(); ++i)
                    if (auto at = uberSectionMarker(uid, int32_t(i), marker)) return at;
        }
        return vec3((glm::translate(glm::mat4(1), o->offset) * introModel(*o))[3]);
    });
}

bool World::waterNative(int32_t uid, std::string_view type, uint32_t function, std::span<const int32_t> a, uint32_t& result) {
    // 0x777A70 LaraBase_GetContactForceWith -> query 0xF8 (0x70A77E): take the maximum
    // of -(contact +0x30) over the instance's bodies, then ceil (0x70A80D -> 0x457A70 -> 0x815520).
    if (type == "larabase" && function == 6) {
        result = uint32_t(std::ceil(player_.contactDepthWith(uid)));
        return true;
    }
    // 0x731530 clears the rider synchronously. The script can now park the
    // motorcycle independently of the stream's player tail (6389, 7403, 7464).
    if (type == "larabase" && function == 53) {
        if (const auto it = bikes_.find(riding_); riding_ && it != bikes_.end()) {
            Bike& b = it->second;
            b.phase = BikePhase::Parked;
            b.speed = b.steer = 0;
            b.vel = b.kick = vec3(0);
            b.air = false;
            b.simWorld.reset();
            riding_ = 0;
            if (const auto& s = player_.state(); s.state == State::Vehicle) player_.spawn(s.pos, s.yaw);
        }
        return true;
    }
    // 54 (0x777E40 LaraBase_IsHerVehicle): the instance is the vehicle Lara is on (her +0xF00, set by the mount 0x741570 Player_MountVehicle, cleared by the
    // dismount 0x731530 Player_DismountVehicle). l4_trailstart's temple reveal 6677 asks it of bike 5482 before it sets her down beside it.
    if (type == "larabase" && function == 54) {
        const Bike* b = ridden();
        result = b && b->uid == uid;
        return true;
    }
    // 0x777C30 tests the parent of query 0x17C's target, after contact.
    if (type == "larabase" && function == 26) {
        // The script polls before the hook clears its handle, even when Lara is already falling.
        result = uid != 0 && (player_.state().grappleContact() == uid || releasingHook_ == uid ||
                              (prev_.state == State::GrappleRappel && prev_.grappleContact() == uid));
        return true;
    }
    // modifiable 1 on a water volume: message 0x30 (amount, time), below (tickWaterStates).
    if (type == "modifiable") {
        if (a.size() == 2 && a[0] > 0 && a[1] > 0) waterDamage_[uid] = {float(a[0]), float(a[1])};
        else waterDamage_.erase(uid);
        return true;
    }
    if (type == "larabase") { // 3 (0x777780 LaraBaseNative_IsInWaterVolume): Lara is in volume `uid` (her probe box's volume) with its surface over her feet [O Wine: the goo bed kills, the walkways in the same box do not]
        const auto [m, u] = waterVolume(uid);
        const int w = player_.waterAt(player_.state().pos);
        result = m && w >= 0 && &col_.markup[size_t(w)] == m &&
                 waterSurface(*m, vec2(player_.state().pos), double(ticks_) * kTickSeconds) > player_.state().pos.z;
        return true;
    }
    {
        const auto [m, u] = waterVolume(uid);
        if (!m) return false;
        const collision::Markup* data = nullptr;
        for (const auto& d : u->data.col.markup)
            if (d.type == 10 && d.id == m->id) data = &d;
        const float bottom = data->points[0].z, top = data->points[1].z;
        auto [it, fresh] = waterStates_.try_emplace(uid);
        WaterState& s = it->second;
        if (fresh) {
            s.surface = s.target = top;
            s.source = int16_t(data->points[kWaterIds].x), s.sink = int16_t(data->points[kWaterIds].y);
            s.strength = data->points[kWaterFlow].x;
            s.sourceAt = data->points[kWaterSource], s.sinkAt = data->points[kWaterSink];
        }
        const auto markerOf = [&](int32_t intro) -> std::optional<uint16_t> { // the intro's +0x52 markerId (0x7781D0 WaterVolumeNative_SetFlow)
            for (const auto& i : u->data.markers)
                if (i.uid == intro) return i.marker;
            return std::nullopt;
        };
        const auto markerAt = [&](int32_t marker) -> std::optional<vec3> { // the last intro naming it (0x69D690 WaterVolume_ResolveFlowMarkers)
            std::optional<vec3> at;
            for (const auto& i : u->data.markers)
                if (i.marker == marker) at = i.pos;
            return at;
        };
        const auto length = [](int32_t v) { return int32_t(float(v) * 3.1605f + 0.5f); };
        const auto level = [&](float target, float speed) { // 0x1B4: the new rate keeps or turns the motion (0x6AC340 WaterVolume_HandleMessage)
            const float old = s.rate, diff = target - s.surface;
            s.target = target;
            if (speed == 0) s.rate = diff * 100;
            else if ((speed + old) * diff > 0) s.rate = speed + old;
            else if (diff * speed > 0) s.rate = speed;
            else if (!(old * diff > 0)) s.rate = -speed;
        };
        switch (function) {
        case 0: { // SetFlow(source, sink, strength) -> 0x1B3 when both instances are intros of the unit
            const auto from = markerOf(a[0]), to = markerOf(a[1]);
            if (!from || !to || a.size() < 3) break;
            s.source = int16_t(*from), s.sink = int16_t(*to);
            if (a[2] >= 0) s.strength = float(a[2]);
            if (const auto p = markerAt(s.source)) s.sourceAt = *p;
            if (const auto p = markerAt(s.sink)) s.sinkAt = *p;
            break;
        }
        case 1: { // SetLevel(depth, speed) -> 0x1B4 mode 2: bottom + depth, at most the box top
            if (a.size() < 2) return false;
            int32_t depth = std::max(0, length(a[0]));
            if (bottom + float(depth) > top) depth = int32_t(top - bottom);
            level(bottom + float(depth), float(length(a[1])));
            break;
        }
        case 2: { // SetLevelToMarker(instance, speed) -> 0x1B4 mode 3: the z of the last intro with its marker id
            if (a.size() < 2) return false;
            if (const auto id = markerOf(a[0]))
                if (const auto p = markerAt(*id)) level(p->z, float(length(a[1])));
            break;
        }
        case 3: // SetFlowStrength -> 0x1B3 (-1, -1, strength)
            if (!a.empty() && a[0] >= 0) s.strength = float(a[0]);
            break;
        case 4: result = std::bit_cast<uint32_t>((s.surface - bottom) * 0.31640562f); break;
        default: return false;
        }
        applyWaterState(*m, u->offset);
        return true;
    }
}

// 0x6C10D0 WaterVolume_Process: the surface moves rate per 30 Hz frame toward the target, landing on it.
// Damaging water (the eitr of the Norse underworld) [O 0x6AC340 WaterVolume_HandleMessage / 0x6C10D0 WaterVolume_Process / 0x6AD070 WaterVolume_UpdateContents]: message 0x30 stores an amount
// (water record +0xBA damageAmount) and a time (+0xBC damageTimeLeft), which runs down every frame and clears the amount at 0 [I: in 30 Hz frames;
// the scripts renew (6000, 30) once a second]; while it stands, every instance the volume holds at or under its
// surface is sent the hit message 0x11C with that amount each frame (0x6AD070 WaterVolume_UpdateContents, beside the "in water" stimulus 0x33).
// Ours: Lara by the test of larabase 3 (her probe box's volume, its surface over her feet) and the enemies inside the
// volume's box under its surface. 6000 kills at once whatever the difficulty [I: taken unscaled, the message's type 9
// is not modelled].
void World::tickWaterStates(float dt) {
    for (auto it = waterDamage_.begin(); it != waterDamage_.end();) {
        const int32_t uid = it->first;
        const float amount = it->second.amount;
        if ((it->second.frames -= dt * 30.0f) <= 0) it = waterDamage_.erase(it);
        else ++it;
        const auto [m, u] = waterVolume(uid);
        if (!m) continue;
        const vec3 at = player_.state().pos;
        const double seconds = double(ticks_) * kTickSeconds;
        const int w = player_.waterAt(at);
        if (w >= 0 && &col_.markup[size_t(w)] == m && waterSurface(*m, vec2(at), seconds) > at.z && !health_.dead())
            damageLara(amount, at, kDamageAbsolute);
        std::vector<int32_t> hit;
        for (const auto& e : enemies_.all()) {
            const vec3 p = e->state().pos;
            if (p.x >= m->points[0].x && p.x <= m->points[1].x && p.y >= m->points[0].y && p.y <= m->points[1].y && p.z >= m->points[0].z &&
                p.z < waterSurface(*m, vec2(p), seconds))
                hit.push_back(e->uid());
        }
        for (const int32_t e : hit) enemies_.damage(e, amount);
    }
    for (auto& [uid, s] : waterStates_) {
        if (s.surface == s.target) continue;
        const float diff = s.target - s.surface, step = s.rate * dt * 30.0f;
        if ((diff > 0 && diff > step) || (diff < 0 && diff < step)) s.surface += step;
        else s.surface = s.target, s.rate = 0;
        const auto [m, u] = waterVolume(uid);
        if (!m) continue;
        applyWaterState(*m, u->offset);
        // 0x6C1202..0x6C1276: copy the new surface (+0x58) to the instance resolved
        // at +0xB4. This tick's normal collider pass has already run.
        if (m->points.size() > kWaterSurfaceIntro)
            if (const auto* o = script_.setSurfaceZ(int32_t(m->points[kWaterSurfaceIntro].x), m->points[1].z))
                for (size_t i = 0; i < colliders_.size(); ++i)
                    if (colliders_[i].instance && colliders_[i].uid == o->uid) poseInstanceCollider(i, *o);
    }
}

// enemybase (tru.exe bind 0x7B4060 NsEnemyBase_ScriptType::BindNatives): 16/17 Set/Get the AI behaviour index (0x776F10 EnemyBase_SetBehaviour -> 0x62DE00 EnemyAI_SetBehaviourIndex selects the
// behaviour list of the enemy data; 0x776F40 EnemyBase_GetBehaviourIndex reads it back), 22 selects patrol path n of the intro data (0x777010 EnemyBase_SelectPatrolPath ->
// 0x63AC40 EnemyAI_SelectPatrolPath; ai::Enemies::selectPatrol), 26 picks the MoveNav animation variant (0x7771E0 EnemyBase_SetMoveNavVariant, field 0x37C0 read by
// 0x61B0C0 EnemyBehavior_PatrolMove::SelectMoveNav). Ours keep the values for Get; our AI has no behaviour lists or variants [U: the effect of 16 / 26].
// 27 GuardNode(unitref, noderef, r1, r2) (0x777210 EnemyBase_GuardNode -> 0x61F7A0 EnemyAI_AddGuardZone): a guard zone at planner node {record, node} of the
// unit (0x5C8EA0 Unit_GetPlannerNodePoint), inner r1, outer max(r1, r2) (Script passes the noderef as record << 16 | node).
// 18 sets an AI byte (+0xC34 aiByte, 0x776F70 EnemyBase_SetAiByteC34, then 0x63F7F0 EnemySenses_SetMode) [U]; kept like 16.
// generatorbase (0x7B4B60 NsGeneratorBase_ScriptType::BindNatives) and health 1/2 on an enemy's own script go to ai::Enemies.
void World::bindEnemies() {
    // Dormant enemies (formats::dormant) spawn when a script births them (instanceref Birth), before their constructor.
    enemies_.born = [this](int32_t uid) { return script_.born(uid); };
    script_.onBirth = [this](int32_t uid) { enemies_.birth(uid); };
    script_.onReset = [this](const script::Object& o) {
        // Rebuild only the named intro. In particular the ring door's detached
        // leaf and the save's old slide must not survive its second birth.
        const int32_t uid = o.uid;
        if (pickupKind(o.name) == PickupKind::HealthPack) collected.erase(uid);
        uberSaved_.erase(uid);
        if (uberRuntime_.erase(uid)) {
            uberData_.erase(uid);
            uberStates_.erase(uid);
            std::erase_if(uberEvents_, [uid](const auto& e) { return e.first == uid; });
            ++sectionVisibilityVersion_;
        }
        plates_.erase(uid);
        slides_.erase(uid);
        rigidJoints_.erase(uid);
        if (releasingHook_ == uid) releasingHook_ = 0;
        for (auto& c : colliders_)
            if (c.uid == uid) c.hinge = -1;
        syncedObjects_ = ~size_t(0);
    };
    script_.setEnemyNative([this](int32_t uid, std::string_view type, uint32_t function,
                                  std::span<const script::vm::Value> args, uint32_t& result) {
        if (type == "generatorbase") {
            if (function == 7 && args.size() != 1) return false;
            if (!enemies_.generatorNative(uid, function, result, player_.state().pos, args.empty() ? 0 : args[0].bits)) return false;
            if (function == 7 && result) result |= script::Runtime::kGeneratedEnemy;
            return true;
        }
        if (script::Runtime::generatedEnemy(uid)) uid &= ~script::Runtime::kGeneratedEnemy;
        if (type == "instance" && function == 63 && args.size() == 1 && args[0].text) {
            enemies_.disableCover({*args[0].text, args[0].bits});
            return true;
        }
        if (type == "plannerobstacle" && function <= 1 && args.size() == 1 && args[0].text) {
            enemies_.setObstacleEnabled({*args[0].text, args[0].bits}, function == 0);
            return true;
        }
        if (type == "jumphelper" && function == 1 && args.size() == 2) {
            const uint32_t unit = args[0].bits & 0xFFFF, record = args[0].bits >> 16;
            for (const auto& u : units_)
                if (unit && streamUnitId(u.data.name) == unit) {
                    enemies_.setLinkEnabled({u.data.name, record}, (args[1].bits & 0xFF) != 0);
                    break;
                }
            return true; // 0x48C3B0 also ignores a record with no live link
        }
        if (type == "health") {
            // 0x4A5200 queries property 0x1D on the member's instance. Enemy_HandleQuery
            // 0x63232C returns zero, one for a positive fraction, or the integer HP.
            if ((function == 8 || function == 9) && args.empty()) {
                const auto* e = enemies_.find(uid);
                const auto current = !e || e->health() <= 0 ? 0u : uint32_t(std::max(1.0f, e->health()));
                if (function == 9) result = e ? current : ~0u;
                else result = e ? healthPercent(current, uint32_t(e->start().health)) : 0u;
                return true;
            }
            if ((function != 1 || args.size() != 1) && (function != 2 || args.empty() || args.size() > 2)) return false;
            enemies_.damage(uid, float(int32_t(args[0].bits))); // [I] absolute, like Lara's; absent enemy: no-op
            return true;
        }
        // 0x797590 -> 0x777420 ignores the receiver and broadcasts a type-1
        // disturbance (0x6FFFC0, message 0xBF) from g_PlayerInstance.
        if (function == 6 && args.empty()) {
            enemies_.disturb(player_.state().pos);
            return true;
        }
        if ((function == 16 || function == 18 || function == 22 || function == 26) && args.size() == 1) {
            enemyValues_[{uid, function}] = args[0].bits;
            if (function == 22) enemies_.selectPatrol(uid, int32_t(args[0].bits)); // 0x63AC40 EnemyAI_SelectPatrolPath: patrol path n
            return true;
        }
        if (function == 20 && args.size() == 2) {
            auto* e = enemies_.find(uid);
            auto* target = enemies_.find(int32_t(args[0].bits));
            if (e && e->alive()) e->prefer(target && target->alive() ? target->uid() : 0, std::bit_cast<float>(args[1].bits));
            return true;
        }
        // 0x777110 and 0x777140 feed 0x777080 with the current / explicit stream unit.
        // An unloaded unit or missing actor has no target, and does not abort the caller.
        if ((function == 24 && args.size() == 2) || (function == 25 && args.size() == 3)) {
            const uint32_t point = args[function == 25 ? 1 : 0].bits;
            if (function == 24) enemies_.moveToNode(uid, {}, point >> 16, point & 0xFFFF);
            else {
                const uint32_t unit = args[0].bits & 0xFFFF;
                for (const auto& u : units_)
                    if (unit && streamUnitId(u.data.name) == unit) {
                        enemies_.moveToNode(uid, u.data.name, point >> 16, point & 0xFFFF);
                        break;
                    }
            }
            return true;
        }
        if (function == 27 && args.size() == 4) {
            enemies_.guard(uid, args[1].bits >> 16, args[1].bits & 0xFFFF, float(int32_t(args[2].bits)), float(int32_t(args[3].bits)));
            return true;
        }
        if (function == 28 && args.empty()) {
            enemies_.clearGuards(uid);
            return true;
        }
        if (function == 17 && args.empty()) {
            const auto it = enemyValues_.find({uid, 16});
            result = it == enemyValues_.end() ? 0 : it->second;
            return true;
        }
        return false;
    });
}

void World::bindMultibody() {
    script_.setMessageNative([](uint32_t, uint32_t, std::string_view) {
        // Send (0x4A2E70 MessageChannel_Send) posts to the channel's native subscribers; a post nobody consumes is a no-op in the exe too.
        // Ours: the app owns one cinematic at a time ("stopOthers") and Enemies drives birth/generator state
        // ("enemyBirthed"); UI/HUD channel subscribers are not modelled [U].
        return true;
    });
    script_.setMultibodyNative([this](int32_t uid, uint32_t function, std::span<const script::vm::Value> args,
                                      uint32_t& result) {
        int index = -1;
        for (const auto& c : colliders_)
            if (c.uid == uid && c.hinge >= 0) { index = c.hinge; break; }
        // 2 Enable (0x4A6F70 Multibody_EnablePhysics -> 0x4D8FD0 PhysBody_ClearFixed) clears and 3 Disable (0x79ACD0 ScriptNative_multibody_fn3 -> 0x4A6FF0 Multibody_Disable -> 0x4D8FF0 PhysBody_Sleep) sets the "fixed" bit 0 of
        // physics component +0x15C flags (3 also zeroes its timer +0x160 fixedTimer) on every body the instance lists (queries 0x13F count /
        // 0x140 array, those with a physics component +0x274). Ours keeps the set (multibodyFixed_, saved) for 4; hinged
        // bodies already simulate once their hinge exists. [I] Neither moves anything of ours: our uber joints run by their
        // motors and pushes, not by this flag (l2_maproom volumes 2637 / 2638 fix bridge 2667 before cinematics 100 / 105).
        if (function == 2 || (function == 3 && args.empty())) {
            if (function == 3) multibodyFixed_.insert(uid);
            else multibodyFixed_.erase(uid);
            return true;
        }
        // 4 (0x4A7070 Multibody_IsAnyAtomFixed): 1 while an atom's body is still fixed (body +0x15C flags bit 0, cleared by Enable 0x4A6F70 Multibody_EnablePhysics -> 0x4D8FD0 PhysBody_ClearFixed).
        // Ours: fixed by multibody 3, else fixed unless simulated, on a hinge or loose [I] (l4_temple floor 5234 polls
        // statue head 5236).
        auto* o = const_cast<script::Object*>(script_.find(uid)); // World owns object motion
        if (function == 4 && args.empty()) {
            result = multibodyFixed_.contains(uid) || (index < 0 && !(o && o->loose));
            return true;
        }
        // 59 (0x4A93E0 Multibody_BreakJoint): INSTANCE_Post(0x35, joint) breaks a joint (l5_valaskjalf falling bridge 6974 breaks 0, then 1).
        if (function == 59 && args.size() == 1) {
            if (!o) return true;
            const auto* p = objectPhysics(o->name);
            const uint32_t joint = args[0].bits;
            if (fixedAssembly(p)) {
                if (joint >= p->markers.size()) return true;
                if (joint != 0) {
                    o->releasedAtoms |= uint16_t(1u << joint);
                    return true;
                }
            }
            o->loose = true;
            return true;
        }
        // 0x4A9FC0 / 0x4AA140 -> 0x4DA0C0 / 0x4DA190 set a single motor's enable bit and impulse bound.
        // Resolve an uber section's *existing* joint before the class-34 path. In particular, mirrored
        // statues stop their hinge brake when their script starts, without changing their slide.
        if (o && args.size() >= 2 && args[0].bits <= 0xffff && args[1].bits - 1u < 3u &&
            (function == 75 || function == 77 || function == 78 || function == 79 || function == 81 || function == 84 ||
             function == 87 || function == 89)) {
            const int32_t joint = int32_t(args[0].bits), axis = int32_t(args[1].bits);
            physics::Joint1* drive = nullptr;
            if (axis == 1 && (function == 84 || function == 87 || function == 81) && prepareUber(*o)) {
                auto& joints = uberRuntime_.at(uid).joints;
                if (auto it = joints.find(joint); it != joints.end()) drive = &it->second;
            }
            if (!drive) {
                if (auto* axes = prepareRigidJoints(*o, function == 84 || function == 87)) {
                    const auto it = axes->find(3 * joint + axis - 1);
                    if (it == axes->end()) return false;
                    drive = &it->second;
                }
            }
            if (drive) {
                auto& j = *drive;
                const float scale = j.hinge ? glm::radians(1.0f) : 1.0f;
                if (function == 79 && args.size() == 5) return true; // the VM already registered this axis
                if (function == 78 && args.size() == 2) result = std::bit_cast<uint32_t>(j.x / scale);
                // 0x4A5F60: linear units/s or degrees/s (the planar joint's last axis turns).
                else if (function == 81 && args.size() == 2) result = std::bit_cast<uint32_t>(j.v * 30.0f / scale);
                else if (function == 77 && args.size() == 4) {
                    j.lo = std::bit_cast<float>(args[2].bits) * scale;
                    j.hi = std::bit_cast<float>(args[3].bits) * scale;
                } else if (args.size() == 3) {
                    if (function == 75) j.limited = (args[2].bits & 0xff) != 0;
                    else if (function == 84) j.motor = (args[2].bits & 0xff) != 0;
                    else if (function == 87) j.force = std::bit_cast<float>(args[2].bits);
                    else if (function == 89) j.speed = std::bit_cast<float>(args[2].bits);
                    else return false;
                } else return false;
                if ((function == 77 || function == 75) && j.limited && j.lo <= j.hi) {
                    // A new stop can place or lock a body. Releasing the stop keeps the current pose.
                    if (j.x < j.lo || j.x > j.hi || j.lo == j.hi) j.x = std::clamp(j.x, j.lo, j.hi), j.v = 0;
                    poseRigidJoints();
                }
                return true;
            }
        }
        // 89 (0x4AA250 Multibody_SetJointMotorSpeed): motor `args[1]` (1..3) of joint `args[0]` takes target speed args[2] (joint +0x108 motorSpeed + 8 * motor;
        // 0x4DA160 RigidBodyJoint_SetMotorSpeed). l1_baldrs_tomb locks 69 / 70 engage at +10 and disengage at -10; tickJoints moves the joint.
        if (function == 89 && args.size() == 3 && args[0].bits == 0 && args[1].bits >= 1 && args[1].bits <= 3) {
            if (!o) return false;
            (o->joint ? *o->joint : o->joint.emplace(script::Object::Joint{})).speed = std::bit_cast<float>(args[2].bits);
            return true;
        }
        // 92 (0x79B8F0 ScriptNative_multibody_fn92 -> 0x4A7300 Multibody_PostBreakAction) posts message 0x2C (value) and 93 (0x79B910 ScriptNative_multibody_fn93 -> 0x4A7320 Multibody_IsBroken) asks query 0xCA. The breakable
        // component (handlers 0x6D3160 Breakable_MessageHandler_6D3160 / 0x6D3A20 Breakable_HandleQuery) takes 0x2C while not broken (+0x240 flags bit 4): the break record whose id
        // (record +0x18 id -> s16) is the value starts (0x6D2BF0 Breakable_BeginAction); 0xCA answers +0x240 bit 4, broken. l4_temple floor 5234's
        // vt 54: 92 (1) on itself, its state 1 waits on 93 [O decomp]. Other receivers' 0x2C / 0xCA [U]: no effect, false.
        if (function == 92 && args.size() == 1) {
            breakBreakable(uid, int(int32_t(args[0].bits)));
            return true;
        }
        if (function == 93 && args.empty()) {
            result = breakablePhase(uid) == BreakPhase::Broken;
            return true;
        }
        // 75 (0x4A9AB0 Multibody_SetJointLimitEnabled -> 0x4D9F50 Joint_SetLimitFlag): limit `args[1]` (1..3) of joint `args[0]` on / off (joint +0x174 flags bit 2 << (limit - 1);
        // 0x4E7550 Joint_SolveLimits+0xF0 tests only within the joint's [lo, hi] while it is set). Ours have one degree of freedom: limit 1 off
        // frees the hinge (+-pi) and lets a motor run past the joint limit. l5_valaskjalf hpoles 6984 take it off when the
        // jammed gear 6985 turns (vt 54). Limits 2 / 3 index degrees of freedom ours lack [I: no effect].
        if (function == 75 && args.size() == 3) {
            if (args[1].bits - 1u >= 3u) return true; // "Limit index out of range"
            if (args[0].bits != 0 || args[1].bits != 1) return true;
            const bool on = (args[2].bits & 0xFF) != 0;
            if (on) multibodyLimitOff_.erase(uid);
            else multibodyLimitOff_.insert(uid);
            if (index >= 0) {
                const auto lo = multibodyLo_.find(uid), hi = multibodyHi_.find(uid);
                physics_.hinges[index].lo = on ? (lo != multibodyLo_.end() ? lo->second : 0.0f) : -glm::pi<float>();
                physics_.hinges[index].hi = on ? (hi != multibodyHi_.end() ? hi->second : kDoorOpen + 0.02f) : glm::pi<float>();
            }
            return true;
        }
        if (function != 77 && function != 78 && function != 79) return false;
        if (args.empty() || args[0].bits != 0) return false; // one hinge per current rigid-body object
        if (function == 77) {
            if (args.size() != 4 || args[1].bits < 1 || args[1].bits > 3) return false;
            const float lo = glm::radians(std::bit_cast<float>(args[2].bits));
            const float hi = glm::radians(std::bit_cast<float>(args[3].bits));
            // Kept per object too: a rebuilt hinge (syncObjects) and a load (serializeRuntime) take them again.
            if (args[1].bits != 3) {
                if (index >= 0) physics_.hinges[index].lo = lo;
                multibodyLo_[uid] = lo;
            }
            if (args[1].bits != 2) {
                if (index >= 0) physics_.hinges[index].hi = hi;
                multibodyHi_[uid] = hi;
            }
            return true;
        }
        if (function == 78) {
            // GetJointValue (0x79B710 ScriptNative_multibody_fn78 -> 0x4A9BB0 Multibody_GetJointValue -> 0x4A5D90 Joint_GetLimitValueByType) by the joint's type (+0x178 jointType): a hinge (1) answers limit 1
            // in degrees; a cylindrical joint (2) limit 1 as its linear position in units (0x4DA460 Joint_GetLinearPosition, no conversion) and
            // limit 2 its angle in degrees [O decomp]. The pole-hole levers' joints are cylindrical (marker kind 2): l4_ballcourt
            // 6502 reads its slide (args 0, 1) and passes twice it to door 6505's limit 1 (vt 54), a linear limit on the
            // door's own cylindrical joint (0x4A5C40 Joint_ConvertLimitValue: limit 1 of type 2 taken as is) — the door rises twice the lever's drop.
            float value = index >= 0 ? glm::degrees(physics_.angle(index)) : 0.0f;
            if (const auto sl = slides_.find(uid); index < 0 && sl != slides_.end()) value = sl->second.x;
            result = std::bit_cast<uint32_t>(value);
            return true;
        }
        if (args.size() != 5) return false; // joint, limit, drive parameters
        if (index >= 0) physics_.hinges[index].maxTorque = 1e11f;
        return true;
    });
}

const physics::Joint1* World::rigidJoint(int32_t uid, int32_t joint, int32_t axis) const {
    const auto obj = rigidJoints_.find(uid);
    if (obj == rigidJoints_.end() || joint < 0 || joint > 0xffff || axis < 1 || axis > 3) return nullptr;
    const auto j = obj->second.find(3 * joint + axis - 1);
    return j == obj->second.end() ? nullptr : &j->second;
}

// 0x6B6440 RigidObject_CreatePhysics. The first model carries the joint markers. With a planar
// root the two translations follow marker X/Y and the rotation follows Z. The child hinges have
// their own markers, limits and drives. Their axes need no coupling while the root is pinned.
World::RigidAxes* World::prepareRigidJoints(const script::Object& o, bool motor) {
    if (auto it = rigidJoints_.find(o.uid); it != rigidJoints_.end()) return &it->second;
    const auto* p = objectPhysics(o.name);
    if (!p || p->physClass != physics::kClassRigidBody || p->markers.empty()) return nullptr;
    const bool planar = p->markers[0].kind == 3;
    if (!planar && !drivenHinge(o, *p) && !(motor && o.kind == script::Kind::Door && cylinderDoor(*p) && p->markers.size() == 1))
        return nullptr;
    prepareUber(o); // caches the parsed object DRM, including non-uber objects
    const auto d = objectDrms_.find(o.name);
    if (d == objectDrms_.end() || !d->second) return nullptr;
    RigidAxes axes;
    const glm::mat4 intro = introModel(o);
    try {
        const auto records = physics::loadRigidJoints(*d->second);
        for (size_t i = 0; i < records.size(); ++i) {
            const auto& r = records[i];
            if (r.marker >= p->markers.size()) continue;
            const auto& m = p->markers[r.marker];
            if (m.kind != 3 && m.kind != 2 && m.kind != 0) continue;
            const auto mp = physics::massProps(i ? physics::loadObjectPhysics(*d->second, uint32_t(i)) : *p);
            const glm::mat3 rotation(glm::rotate(glm::mat4(1), m.rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), m.rot.y, {0, 1, 0}) *
                                     glm::rotate(glm::mat4(1), m.rot.z, {0, 0, 1}));
            for (int a = 0; a < (m.kind == 3 ? 3 : 1); ++a) {
                auto& j = axes[3 * int32_t(i) + a];
                const auto& source = r.axes[a];
                j.hinge = m.kind == 0 || (m.kind == 3 && a == 2);
                const vec3 axis = rotation[m.kind == 3 ? a : 2], arm = mp.com - m.pos;
                j.mass = mp.mass;
                j.axis = glm::normalize(glm::mat3(intro) * axis);
                j.arm = glm::mat3(intro) * arm;
                j.pivot = vec3(intro * glm::vec4(m.pos, 1));
                j.inertia = glm::dot(axis, mp.inertia * axis) + mp.mass * (glm::dot(arm, arm) - glm::dot(arm, axis) * glm::dot(arm, axis));
                const float scale = j.hinge ? glm::radians(1.0f) : 1.0f;
                j.limited = source.limited, j.lo = source.lo * scale, j.hi = source.hi * scale;
                j.motor = source.motor.on, j.speed = source.motor.speed * scale / 30.0f, j.force = source.motor.bound;
            }
        }
    } catch (const cdc::FormatError& e) {
        warnings.push_back(o.name + ": " + e.what());
        return nullptr;
    }
    if (axes.empty()) return nullptr;
    if (const auto saved = rigidSaved_.find(o.uid); saved != rigidSaved_.end()) {
        for (const auto& a : saved->second) {
            const auto axis = axes.find(a.at(0).get<int32_t>());
            if (axis == axes.end()) continue;
            auto& j = axis->second;
            j.x = a.at(1), j.v = a.at(2), j.lo = a.at(3), j.hi = a.at(4), j.limited = a.at(5);
            if (a.size() > 6) j.speed = a.at(6), j.force = a.at(7), j.motor = a.at(8);
        }
        rigidSaved_.erase(saved);
    }
    syncedObjects_ = ~size_t(0); // the first watch can arrive after the initial collider build
    return &rigidJoints_.emplace(o.uid, std::move(axes)).first->second;
}

void World::saveRigidJoints(nlohmann::json& runtime) const {
    if (rigidSaved_.empty() && rigidJoints_.empty()) return;
    auto entries = rigidSaved_;
    for (const auto& [uid, axes] : rigidJoints_)
        for (const auto& [k, j] : axes)
            entries[uid].push_back({k, j.x, j.v, j.lo, j.hi, j.limited, j.speed, j.force, j.motor});
    runtime["rigidJoints"] = std::move(entries);
}

void World::restoreRigidJoints(const nlohmann::json& runtime) {
    rigidJoints_.clear();
    rigidSaved_ = runtime.value("rigidJoints", std::map<int32_t, nlohmann::json>{});
    // Older saves stored only the angular stop, in radians.
    for (const auto& [uid, limits] : runtime.value("planarTurns", std::map<int32_t, std::pair<float, float>>{})) {
        if (rigidSaved_.contains(uid)) continue;
        const auto [lo, hi] = limits;
        rigidSaved_[uid].push_back({2, std::clamp(0.0f, lo, std::max(lo, hi)), 0.0f, lo, hi, true});
    }
    poseRigidJoints();
}

void World::poseRigidJoints() {
    if (!rigidSaved_.empty())
        for (const auto& o : script_.objects())
            if (rigidSaved_.contains(o.uid)) prepareRigidJoints(o, true);
    for (const auto& [uid, axes] : rigidJoints_) {
        const auto* o = script_.find(uid);
        if (!o) continue;
        const auto* p = objectPhysics(o->name);
        if (!p || p->markers.empty()) continue;
        const glm::mat3 local = glm::transpose(glm::mat3(introModel(*o)));
        const vec3 pivot = p->markers[0].pos;
        glm::mat4 body(1);
        for (const auto& [k, j] : axes) {
            if (k >= 3) break; // model 0 only
            if (j.hinge) body = glm::translate(glm::rotate(glm::translate(body, pivot), j.x, local * j.axis), -pivot);
            else body = glm::translate(body, (local * j.axis) * j.x);
        }
        script_.setBody(uid, body);
    }
}

void World::syncObjects() {
    std::map<int32_t, float> angles; // doors that stay loaded keep their swing
    for (const auto& c : colliders_)
        if (c.hinge >= 0) angles[c.uid] = physics_.angle(c.hinge);
    colliders_.clear();
    col_.dynamics.clear();
    jaws_.clear();
    shotOnly_.clear(), shotOnlyLocal_.clear(), ropeSolids_.clear();
    physics_.clearHinges(); // uber joints and loose bodies keep simulating
    // The child colliders of a rigid assembly need its restored axes. The
    // script may only just have loaded their instances (the four thrones).
    poseRigidJoints();
    // A surface can be introduced after its volume moved (streaming or restore).
    // Recompute from the unit-local level, never add a delta to the saved offset.
    if (!waterStates_.empty())
        for (const auto& u : units_)
            for (const auto& m : u.data.col.markup)
                if (m.type == 10 && m.points.size() > kWaterSurfaceIntro)
                    if (auto it = waterStates_.find(m.id); it != waterStates_.end() && it->second.surface != m.points[1].z)
                        script_.setSurfaceZ(int32_t(m.points[kWaterSurfaceIntro].x), it->second.surface + u.offset.z);
    for (const auto& o : script_.objects()) {
        const bool ordinary = o.kind == script::Kind::Door || o.kind == script::Kind::Switch;
        // Every uber object runs its section components from spawn (0x4D3DA0 UberObject_CreateSectionInstances), as the l7 Thor towers' joints extend.
         const formats::UberObjectData* uber = prepareUber(o);
         // A room returning through another portal can have a different origin (0x5D120C).
         // Its script instances are new, but its joints and released sections survived streaming.
         if (uber) {
             auto& rt = uberRuntime_.at(o.uid);
             if (rt.origin != o.pos) {
                 const auto intro = introModel(o);
                 const glm::vec4 shift(o.pos - rt.origin, 0);
                 for (auto& [index, joint] : rt.joints) {
                     // Re-evaluate exactly as makeUberJoint does on load. Adding a delta to a rounded
                     // world pivot can leave a different constraint even after a round trip.
                     const auto& def = uber->joints[index];
                     const auto& marker = modelPhysics_.at({o.name, def.model})->markers[def.marker];
                     joint.pivot = vec3(intro * glm::vec4(marker.pos, 1));
                 }
                 for (auto& [index, joint] : rt.joints3) joint.model = intro;
                 for (auto& [index, pan] : rt.swings) {
                     pan.model = intro;
                     pan.pose[3] += shift;
                 }
                 for (auto& s : rt.sections) {
                     if (s.freed || s.hangsOn >= 0) s.freedAt[3] += shift;
                     if (s.hangsOn >= 0) s.hang.pivot += vec3(shift);
                 }
                 rt.origin = o.pos;
             }
         }
         // Anim graphs with hit-gated transitions (sh_ei_combat_crate_*) collide so Lara's shots reach them (World::fire).
        const bool shootable = hitGatedGraph(o);
        // What is anchored (script::Runtime::anchor) to a spline mover or an animated rig and carries markup collides,
        // posed by its body: l7_yggdrasil_end's runestones on their orbit rigs (docs/GAMEPLAY.md "Moving markup").
        const auto anchored = script_.anchor(o.uid);
        const script::Object* host = anchored ? script_.find(anchored->first) : nullptr;
        const physics::ObjectPhysics* own = host ? objectPhysics(o.name) : nullptr;
        // (an uber host poses the marker by its section's clip: the orbit rigs are uber objects)
        const bool rides = host && (host->spline || host->graph || host->clips || prepareUber(*host)) && own && !own->markup.empty(); // [I] traversal geometry only
        const auto* rigid = uber ? nullptr : objectPhysics(o.name);
        if (rigid && drivenHinge(o, *rigid)) prepareRigidJoints(o, true);
        const auto jaws = linkedJaws(rigid);
        const bool assembly = fixedAssembly(rigid);
        if (!ordinary && !uber && !o.spline && !lateCollider(o) && !shootable && !rides && !jaws && !assembly && !rigidJoints_.contains(o.uid)) { // spline movers' collision follows Object::body (pose below)
            // Anim graphs that leave a state on the damage they took (stimulus 0x800 without event ids, posted by
            // Runtime::tickGraph) and do not collide otherwise: their shapes are met by shots only (World::shotRay), at
            // their intro frame [I: l1_kraken_room's chain links hang on platform 27's markers 21 / 20 (uberobjectbase 2
            // + instance 23), which do not move while the links exist].
            const bool hitGraph = o.graph && o.graph->set->graph &&
                std::ranges::any_of(o.graph->set->graph->transitions, [](const auto& t) { return (t.mask & formats::kStimulusEvent) != 0; });
            // ObjectBase oflags bit 0x40 [I: set on the links and on the hit-reacting combat crates, clear on the
            // squib_explosion_detector spheres (38 in l1_kraken_room, 927 units wide), which shots must pass].
            // An instance whose script answers weapon hits (instance prototype 35, vt 22: Runtime::weaponHit) is met by
            // shots where it is now (poseShotOnly: its own frame, anchors followed): l7_yggdrasil_end's Natla 8403 on
            // her warp points. [I] tru.exe's shot meets the instance's own collision; which flag admits it is not decoded.
            const bool hitScript = script_.takesHits(o.uid);
            if (hitGraph || hitScript)
                if (const physics::ObjectPhysics* sp = objectPhysics(o.name); sp && (hitScript || (sp->oflags & 0x40)))
                    for (int seg = 0; seg < int(sp->segments.size()); ++seg)
                        if (auto shape = physics::solidShape(*sp, seg))
                            shotOnly_.push_back({o.uid, std::move(shape), introModel(o) * sp->segments[seg]}), shotOnlyLocal_.push_back(sp->segments[seg]);
            // A fixed rigid body (World::ropeSolids_): the rope's bends meet it.
            if (const physics::ObjectPhysics* rp = objectPhysics(o.name); rp && rp->physClass == physics::kClassRigidBody && !o.joint && !o.hidden && !o.dead &&
                                                                         o.name.find("_grapple") == std::string::npos)
                for (int seg = 0; seg < int(rp->segments.size()); ++seg)
                    if (auto shape = physics::solidShape(*rp, seg)) ropeSolids_.push_back({o.uid, std::move(shape), introModel(o) * rp->segments[seg]});
            // An instance's own model collision (0x496CB0 Instance_BuildModelCollision, called for each introduced instance by
            // 0x5BB160 INSTANCE_IntroduceSavedInstance / 0x5BA650 INSTANCE_InitAfterModelChange: shape class 3), posed by its
            // clip; Lara meets it with oflags bit 0x08 (0x48D700 Collision_PairFilter_Instance_Lara), enemies with 0x10 (0x48D780 Collision_PairFilter_Instance_Enemy) [O]. l1_seafloor's eye pieces
            // 231-233 (0x9000145E) close the doorway until the centre opens; the plugs 236-238 in front (0xD0000010) stop
            // enemies, not her (OU-PLY-021); Wine: Lara stands on health pack 4364's box top (OU-PLY-022). Hidden, dead or
            // held: poseColliders puts it out of reach. Not the shot-only graphs above (shots meet those) nor portables.
            // Its own representation stands for it where ours has one: a character (enemy family, oflags2 0x400000:
            // 0x5BF0E0 OBTABLE_SelectObjectFamily) by its enemy capsule, which 0x48D780 Collision_PairFilter_Instance_Enemy (3,9) keeps off its own instance; a vehicle by its body (the
            // unit's vehicle records or a bike that outlived its source unit). Otherwise a streamed bike gets a second
            // solid over its own mount spot and wheels. A rigid body is represented by its body
            // (class 1, 0x48E710 Physics_CreatePrimShape; ropeSolids_ / Jolt): l4_temple's statue head 5236 does not hide
            // post 4951 from the east ledge [I]; a breakable by its pieces (breakableColliders; tru.exe 0x6D4030 Breakable_SpawnPieces
            // Breakable_SpawnPieces sets the instance's +0x18 0x20000000 when its pieces take over).
            const physics::ObjectPhysics* ip = !hitGraph && !hitScript && !portable(o) && !portableClass(o) && !breakables_.contains(o.uid) ? objectPhysics(o.name) : nullptr;
            if (ip && (ip->physClass == physics::kClassRigidBody || (!(ip->oflags & 0x80000000u) && (ip->oflags2 & 0x400000u)) ||
                       bikes_.contains(o.uid) ||
                       std::ranges::any_of(units_, [&](const auto& u) { return std::ranges::any_of(u.data.vehicles, [&](const auto& v) { return v.uid == o.uid; }); })))
                ip = nullptr;
            if (ip)
                for (int seg = 0; seg < int(ip->segments.size()); ++seg)
                    if (auto shape = physics::solidShape(*ip, seg, true)) {
                        col_.dynamics.push_back({o.uid, std::move(shape), introModel(o) * ip->segments[seg]});
                        colliders_.push_back({o.uid, seg, -1, introModel(o), ip->segments[seg], -1, 0, true});
                    }
            continue;
        }
        if (o.kind == script::Kind::Switch && !uber &&
            (!o.script || !o.script->program->mainFunction(o.script->typeId))) continue;
        if (const auto rt = uberRuntime_.find(o.uid); rt != uberRuntime_.end() && rt->second.intangible) continue;
        const glm::mat4 intro = introModel(o);
        // Uber sections (0x4D0E50 UberObject_BirthSectionInstance): every section instance is born with its record's model (0x5BA810 INSTANCE_InitFromObject with the model
        // index, then 0x496CB0 Instance_BuildModelCollision builds that model's collision), so the sections other than the one drawn as the
        // object's own mesh (its first on model 0, below) collide with their model's solid segments, posed by their
        // joint and clip each tick (tickObjects): lowering ramps, the shadow door's halves, the pole bars.
        if (uber) {
            size_t main = uber->sections.size();
            for (size_t k = 0; k < uber->sections.size(); ++k)
                if (uber->sections[k].model == 0) { main = k; break; }
            for (size_t k = 0; k < uber->sections.size(); ++k) {
                if (k == main) continue;
                const physics::ObjectPhysics* sp = uberSectionPhysics(o, k);
                if (!sp) continue;
                for (int seg = 0; seg < int(sp->segments.size()); ++seg)
                    if (auto shape = physics::solidShape(*sp, seg)) {
                        col_.dynamics.push_back({o.uid, std::move(shape), intro * sp->segments[seg]});
                        colliders_.push_back({o.uid, seg, -1, intro, sp->segments[seg], int(k)});
                    }
            }
        }
        // A removed main section (action 28 on the section drawn as the object's own mesh: its instance is gone,
        // 0x6D5E20 UberSection_UpdateRemoval -> 0x4D6480 UberObject_RemoveSectionInstance) takes the object's own collision with it: l1_seafloor's eye-door plugs 236-238
        // (ms_uo_ping_map_eye_puzzle, command 0 -> state 1) leave the doorway when the puzzle is solved.
        if (const auto rt = uberRuntime_.find(o.uid); uber && rt != uberRuntime_.end()) {
            size_t main = uber->sections.size();
            for (size_t k = 0; k < uber->sections.size(); ++k)
                if (uber->sections[k].model == 0) { main = k; break; }
            if (main < rt->second.sections.size() && rt->second.sections[main].removed) continue;
        }
        const physics::ObjectPhysics* physics = objectPhysics(o.name);
        if (!physics) continue;
        const physics::ObjectPhysics& p = *physics;
        int hinge = -1;
        // [I] Rigid doors (class 34) and joint levers (class 6) swing about the X axis of their first model marker.
        // An inserted portable moves on the receptacle's joint instead (stepPhysics).
        const bool holding = slides_.contains(o.uid) || script_.receptacleGraph(o.name) ||
                             std::ranges::any_of(inserted_, [&](const auto& e) { return e.second.receptacle == o.uid; });
        if ((o.kind == script::Kind::Door || o.kind == script::Kind::Switch) && !o.clips && !holding && !cylinderDoor(p) &&
            (o.kind == script::Kind::Switch || p.physClass == physics::kClassRigidBody) && !p.markers.empty()) {
            if (const auto mp = physics::massProps(p); mp.mass > 0) {
                const auto& m = p.markers[0];
                const glm::mat3 r(glm::rotate(glm::mat4(1), m.rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), m.rot.y, {0, 1, 0}) *
                                  glm::rotate(glm::mat4(1), m.rot.z, {0, 0, 1}));
                // [O] tru.exe 0x6B6440 RigidObject_CreatePhysics (marker kind 0 -> 0x4DF5D0 HingeJoint_Init) hands the hinge the marker frame's row 2: its Z axis,
                // as the uber joints. Used for the rope-pulled gate (ms_rb_tomb_gate: marker (46.4, 6.6, 6.7) rot (-90, 0,
                // -90) degrees: Z = the model's Y, a level axis along the gate's foot, 46 in front of its plane: it tips
                // over forwards, 0..90). [I] The motor-driven doors and levers keep the X axis they were tuned with
                // (their markers are not re-checked against this).
                const glm::vec3 axis = pulledHinge(o) ? r * glm::vec3(0, 0, 1) : r * glm::vec3(1, 0, 0);
                hinge = physics_.addHinge(physics_.addBody(mp, intro), m.pos, axis, 0, kDoorOpen + 0.02f);
                if (const auto lo = multibodyLo_.find(o.uid); lo != multibodyLo_.end()) physics_.hinges[hinge].lo = lo->second;
                if (const auto hi = multibodyHi_.find(o.uid); hi != multibodyHi_.end()) physics_.hinges[hinge].hi = hi->second;
                if (multibodyLimitOff_.contains(o.uid)) physics_.hinges[hinge].lo = -glm::pi<float>(), physics_.hinges[hinge].hi = glm::pi<float>();
                physics_.hinges[hinge].maxTorque = 1e11f; // [I] a motor that always wins against gravity
                if (const auto a = angles.find(o.uid); a != angles.end()) physics_.setAngle(hinge, a->second);
            }
        }
        // Jaws stand where their joint is from the start (a loaded game's are open: nothing may meet them at the bind
        // pose before tickObjects poses them).
        const float travel = jaws && o.joint ? o.joint->position : 0.0f;
        const glm::mat4 slid0 = jaws ? glm::translate(glm::mat4(1), (*jaws)[0] * travel) : glm::mat4(1);
        for (int seg = 0; seg < int(p.segments.size()); ++seg)
            if (auto shape = physics::solidShape(p, seg)) {
                col_.dynamics.push_back({o.uid, std::move(shape), intro * slid0 * p.segments[seg]});
                colliders_.push_back({o.uid, seg, hinge, intro, p.segments[seg]});
            }
        if (assembly || rigidJoints_.contains(o.uid)) {
            for (size_t k = 1; k < p.markers.size(); ++k) {
                if (!assembly && !rigidJoint(o.uid, int32_t(k), 1)) continue;
                const auto* child = modelPhysics(o, uint32_t(k));
                if (!child) continue;
                for (int seg = 0; seg < int(child->segments.size()); ++seg)
                    if (auto shape = physics::solidShape(*child, seg)) {
                        // Use the same per-atom key for query geometry and simulation. Only a released atom's
                        // static counterpart is excluded from Jolt; its neighbours still carry weight.
                        const int32_t id = assembly ? sectionId(o.uid, k) : o.uid;
                        col_.dynamics.push_back({id, std::move(shape), intro * child->segments[seg]});
                        colliders_.push_back({o.uid, seg, -1, intro, child->segments[seg], int(k)});
                    }
            }
        }
        if (jaws) { // the second body: model 1 on the other joint
            jaws_[o.uid] = *jaws;
            const glm::mat4 slid1 = glm::translate(glm::mat4(1), (*jaws)[1] * travel);
            if (const physics::ObjectPhysics* second = modelPhysics(o.name, 1))
                for (int seg = 0; seg < int(second->segments.size()); ++seg)
                    if (auto shape = physics::solidShape(*second, seg)) {
                        col_.dynamics.push_back({o.uid, std::move(shape), intro * slid1 * second->segments[seg]});
                        colliders_.push_back({o.uid, seg, -1, intro, second->segments[seg], -1, 1});
                    }
        }
    }
    breakableColliders(); // class-30 breakables: their pieces' collision while whole (Breakables.cpp)
    syncedObjects_ = script_.objects().size();
    syncedPlates_ = lateColliders(script_);
    syncedAnchors_ = script_.anchors().size();
    poseShotOnly();
    syncHazards();
    // A restored world: where the saved one had them (until its first tickObjects). After syncHazards: the crusher
    // jaws are posed by what it makes, and after the uber models' clip poses (Object::animPose is not saved:
    // l4_traprooms' blades 5897 / 5898 stood at their intro frames for the first step).
    // So does a rebuild in a running world (an object spawned, one turned loose, a unit streamed): its colliders are
    // born at their intro frames, and the player's step comes before tickObjects poses them. On the l2_cliffclimb yacht
    // a script object spawned 6.5 s in put the heaving deck's collider back at its intro height for that step; her
    // ground probe met nothing and she fell and landed (OU-PLY-015) where tru.exe stays in one chart state (rq 46) for
    // 15 s (Wine deck-idle.txt): an instance's collision follows its own segment matrices, there is no global rebuild.
    if (restoredColliders_ || ticks_ > 0) poseUberModels(), poseColliders();
}

void World::poseInstanceCollider(size_t i, const script::Object& o) {
    const auto& c = colliders_[i];
    auto& transform = col_.dynamics[i].transform;
    if (o.hidden || o.uid == held_) transform = glm::translate(glm::mat4(1), vec3(0, 0, -1e7f));
    else if (const auto palette = script_.pose(o); palette && !palette->empty()) {
        // Runtime::pose already includes the instance's displacement and rigid body in model space.
        // Multiplying by objectFrame here would move a rising or falling surface twice.
        transform = c.intro * (*palette)[std::min<size_t>(c.segment, palette->size() - 1)] * c.frame;
    } else transform = objectFrame(o) * c.frame;
}

// An anchored object (script::Runtime::anchor) sits in the frame of its host's HInfo marker: the marker's segment as
// the host's section on that model is posed now (its clip; the bind pose without one), under the host's intro. [I] the
// marker is looked up on the host's model 0 (uberobjectbase 2's section argument is an unset section id in the data).
void World::poseShotOnly() {
    for (size_t i = 0; i < shotOnly_.size(); ++i) {
        const script::Object* o = script_.find(shotOnly_[i].id);
        if (!o) continue;
        glm::mat4 base = introModel(*o);
        if (script_.takesHits(o->uid)) base = objectFrame(*o); // where it is drawn: its body, or the anchor chain it rides
        else if (const auto a = script_.anchor(o->uid))
            if (const script::Object* host = script_.find(a->first))
                if (const physics::ObjectPhysics* hp = objectPhysics(host->name))
                    for (const auto& m : hp->hmarkers) {
                        if (m.id != a->second) continue;
                        glm::mat4 segment = size_t(m.segment) < hp->segments.size() ? hp->segments[size_t(m.segment)] : glm::mat4(1);
                        if (const auto data = uberData_.find(host->uid); data != uberData_.end() && data->second)
                            for (size_t k = 0; k < data->second->sections.size(); ++k)
                                if (data->second->sections[k].model == 0) {
                                    if (const auto posed = uberSectionMatrices(host->uid, int32_t(k)).second; size_t(m.segment) < posed.size())
                                        segment = posed[size_t(m.segment)];
                                    break;
                                }
                        base = glm::translate(glm::mat4(1), host->offset) * introModel(*host) * segment * glm::translate(glm::mat4(1), m.pos) *
                               glm::rotate(glm::mat4(1), m.rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), m.rot.y, {0, 1, 0}) *
                               glm::rotate(glm::mat4(1), m.rot.z, {0, 0, 1});
                        break;
                    }
        shotOnly_[i].transform = base * shotOnlyLocal_[i];
    }
}

// The section drawn as model 0 (the object's own mesh, its collision segments and markup) under its clip.
void World::poseUberModels() {
    for (const auto& [uid, rt] : uberRuntime_) {
        const auto data = uberData_.find(uid);
        if (data == uberData_.end() || !data->second) continue;
        std::vector<glm::mat4> palette;
        for (size_t i = 0; i < data->second->sections.size(); ++i)
            if (data->second->sections[i].model == 0) {
                if (auto p = uberSectionModel(uid, int32_t(i)) == 0 ? uberSectionPose(uid, int32_t(i)) : std::nullopt) palette = std::move(*p);
                break;
            }
        if (const auto* o = script_.find(uid); o && o->animPose != palette) script_.setAnimPose(uid, std::move(palette));
    }
}

void World::syncScriptUnits() {
    if (units_.empty() || scriptUnits_ == unitsVersion_) return;
    carryAlong();
    const auto refs = unitRefs();
    script_.setUnits(refs);
    enemies_.setUnits(refs);
    scriptUnits_ = unitsVersion_;
}

// The first collision query after a load can precede the next player tick. Rebuild without advancing any timers.
void World::rebuildRestoredObjects(const std::string& owner, int item) {
    syncScriptUnits();
    if (breakableUnits_ != unitsVersion_) bindBreakables(); // intact pieces also own saved Jolt proxies
    syncObjects();
    tickObjectMarkup();
    poseInserted(true);
    // The first section update can remove a saved joint or create a loose
    // body. Restore the recorded topology before any such change.
    if (physics_.restorePending()) stepPhysics(0);
    if (owner.empty()) return;
    // Object handholds are saved as "@uid" + item. Missing attachment points drop Lara into free fall.
    PlayerState s = player_.state();
    s.ledge = markupIndex(owner, item);
    if (s.ledge < 0 && (s.state == State::Hang || s.state == State::Shimmy || s.state == State::ClimbUp || s.state == State::PoleHang ||
                       s.state == State::Perch || s.state == State::HangJump || s.state == State::Beam))
        s.state = State::Fall;
    player_.restore(s);
}

void World::tickObjects(float dt) {
    tickBreakables(dt); // contacts, waits and breaks first: a break drops its colliders before anything queries them
    // Objects came or went, or the merged collision was rebuilt (streaming drops its dynamics).
    if (script_.objects().size() != syncedObjects_ || col_.dynamics.size() != colliders_.size() ||
        lateColliders(script_) != syncedPlates_ || script_.anchors().size() != syncedAnchors_)
        syncObjects();
    tickUber(dt);
    if (!shotOnly_.empty()) poseShotOnly();
    // The section drawn as model 0 (the object's own mesh, its collision segments) under its clip: doors, gates,
    // elevators and drawbridges open / travel by their transition's anim reference (ms_ani_tombdoor doors_opening,
    // sa_uo_elevator_adrenaline falling), the bones carrying their collision segments.
    poseUberModels();
    // A grip owns her frame even when stationary. A roller passing under a pole must not
    // carry her through the release. Blocks and the yacht already position her directly.
    const int ride = player_.attachedMarkup();
    const vec3 feet = player_.state().pos;
    int under = -1;
    if (ride < 0 && player_.state().state != State::Block && !helm())
        if (const auto ground = col_.groundProbe(feet + vec3(0, 0, 20), 60)) under = ground->dynamic;
    const glm::mat4 before = under >= 0 ? col_.dynamics[under].transform : glm::mat4(1);
    const std::optional<glm::mat4> rideBefore = ride >= 0 ? objectMarkupFrame(ride) : std::nullopt;
    tickJoints(dt);
    poseInserted(); // a loaded plate gets its saved pose in tickJoints, before the weight is placed
    collectJointSounds(dt);
    poseColliders();
    tickObjectMarkup(dt);
    carrierMove_ = vec3(0);
    if (const auto rideNow = rideBefore ? objectMarkupFrame(ride) : std::nullopt; rideNow && *rideNow != *rideBefore) {
        const vec3 was = player_.state().pos;
        player_.rideFrame(*rideNow * glm::inverse(*rideBefore));
        carrierMove_ = player_.state().pos - was;
    } else if (under >= 0 && col_.dynamics[under].shape) {
        const vec3 moved = vec3(col_.dynamics[under].transform * glm::inverse(before) * glm::vec4(feet, 1)) - feet;
        if (glm::dot(moved, moved) > 1e-6f) player_.carry(moved), carrierMove_ = moved;
    }
    // Test both sides of a contact in the same frame. On the return swing
    // a hammer's kill plate can reach the rider's previous position.
    tickHazards();
    // The camera consumes carrierMove_ before the next pull update.
    if (player_.state().state == State::GrapplePull && dt > 0)
        player_.setGrappleCarrierSpeed(glm::length(carrierMove_) / (30.0f * dt));
    restoredColliders_ = false;
}

// Every collider where its object is now: uber sections by their joints and clips, jaws, hinge bodies, sliding doors,
// uber joint poses, clip palettes; then the riders. Also run when a restored world makes its colliders (syncObjects):
// they are born at their intro frame, and the player's tick and the physics step (the kinematic object solids,
// Scene::setColliders) come before tickObjects poses them (the first tick syncs twice: the prepared uber objects
// bring late colliders and anchors). A loaded world's first step otherwise moved every posed solid from its saved
// place back to its intro frame, unlike the game it was saved from (seen once a three-axis joint body made the
// solids exist in l4_pool: StreamReal.SaveContinuesBitIdentically, ThreeAxisJointAtRestSaveLoad).
void World::poseColliders() {
    for (size_t i = 0; i < colliders_.size(); ++i) {
        const auto& c = colliders_[i];
        const auto* o = script_.find(c.uid);
        if (!o) continue;
        auto& shape = col_.dynamics[i].shape;
        // Kill (0x5B5740 -> 0x5BCC10 -> 0x5BC4E0) frees instance physics (0x48EA80),
        // including the section instances (0x4D72AC). A visibility change alone need not.
        // Keep the index for riders and a deterministic transform across save/load.
        if (o->dead) {
            shape.reset();
            col_.dynamics[i].transform = c.intro;
            continue;
        }
        // sh_ei_combat_crate_* vt19 waits 0.1 s after transition 11, then instance.12 hides
        // the crate and disables collision (0x4A4000). Both world queries and Jolt skip a
        // null shape. A reload can show it again.
        if (c.section < 0 && (!shape || o->hidden) && hitGatedGraph(*o)) {
            if (o->hidden) {
                shape.reset();
                continue;
            }
            if (const auto* p = objectPhysics(o->name)) shape = physics::solidShape(*p, c.segment);
        }
        if (c.section >= 0) { // an uber section's model: its joint's motion, its clip's bone for the segment
            bool removed = false;
            glm::mat4 model = uberSectionBody(c.uid, c.section, &removed).value_or(glm::mat4(1));
            if (const auto palette = uberSectionPose(c.uid, c.section); palette && !palette->empty())
                model = model * (*palette)[std::min<size_t>(size_t(c.segment), palette->size() - 1)];
            col_.dynamics[i].transform = removed ? glm::translate(glm::mat4(1), vec3(0, 0, -1e7f)) // action 28: gone
                                                 : c.intro * model * c.frame;
            continue;
        }
        if (c.instance) {
            poseInstanceCollider(i, *o);
            continue;
        }
        glm::mat4 model(1); // model-space rigid motion of the segment
        if (const auto jw = jaws_.find(c.uid); jw != jaws_.end()) {
            model = glm::translate(glm::mat4(1), jw->second[size_t(c.jaw)] * (o->joint ? o->joint->position : 0.0f));
            if (c.jaw == 0) script_.setBody(c.uid, model);
        } else if (c.hinge >= 0) {
            model = glm::inverse(c.intro) * physics_.bodies[physics_.hinges[c.hinge].body].model();
            script_.setBody(c.uid, model);
        } else if (rigidJoints_.contains(c.uid)) {
            model = o->body;
        } else if (const auto* op = objectPhysics(o->name);
                   op && o->kind == script::Kind::Door && !o->clips && !plates_.contains(c.uid) && cylinderDoor(*op)) {
            // Pinned within its limit: Havok holds the body there (record limit 0..0 on until the script moves it) [I: at once]
            float& at = doorSlides_[c.uid];
            const auto lo = multibodyLo_.find(c.uid), hi = multibodyHi_.find(c.uid);
            if (!multibodyLimitOff_.contains(c.uid))
                at = std::clamp(at, lo != multibodyLo_.end() ? glm::degrees(lo->second) : 0.0f,
                                hi != multibodyHi_.end() ? glm::degrees(hi->second) : 0.0f);
            const auto& m = op->markers[0];
            const glm::mat4 r = glm::rotate(glm::mat4(1), m.rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), m.rot.y, {0, 1, 0}) *
                                glm::rotate(glm::mat4(1), m.rot.z, {0, 0, 1});
            model = glm::translate(glm::mat4(1), vec3(r[2]) * at);
            script_.setBody(c.uid, model);
        } else if (const auto joint = uberJointPose(c.uid)) {
            model = glm::inverse(c.intro) * *joint * c.intro;
            script_.setBody(c.uid, model);
        } else if (const auto palette = script_.pose(*o); palette && !palette->empty()) {
            model = (*palette)[std::min<size_t>(c.segment, palette->size() - 1)];
        }
        col_.dynamics[i].transform = c.intro * model * c.frame;
    }
    // Riders (objects hung on a marker) after their hosts' bodies were set above, then the riders' own collision.
    // Object::body is not saved: every tick derives it from this tick's state alone, so a load continues bit-identically
    // (StreamReal.SaveContinuesBitIdentically: l2_puzzleroom volumes 2875-2878 ride a marker of an uber object whose
    // body its joint sets in the loop above; l1_ship_sinking_hall 1167 is a rider with collision).
    if (!script_.anchors().empty()) {
        poseAnchored();
        for (size_t i = 0; i < colliders_.size(); ++i) {
            const auto& c = colliders_[i];
            if (c.section >= 0 || c.hinge >= 0 || c.instance || !col_.dynamics[i].shape || !script_.anchor(c.uid)) continue;
            const auto* o = script_.find(c.uid);
            if (const auto palette = o ? script_.pose(*o) : std::nullopt; palette && !palette->empty())
                col_.dynamics[i].transform = c.intro * (*palette)[std::min<size_t>(c.segment, palette->size() - 1)] * c.frame;
        }
    }
}

// Portable objects (heavy weights, poles, keys, gems): interact next to one picks it up (World::pickUp: its
// hosted_pickup clip), she carries it (heldPoint; a weight with the portable_encumbered_* walk), interact again inserts
// it into a receptacle she engages (insertHeld). Crouch puts it down, Grenade throws it, Interact elsewhere swings it,
// a jump or drawing a gun lets go of it (World::meleeInput / tickMelee, Melee.cpp): it becomes a loose body from her
// hands (it weighs on pressure plates). Empty-handed, interact takes an inserted portable she engages back out
// (removeInserted). Standing, or swimming: l7_arctic_sea's statue arms, gem holes and thor gears lie under water
// (engagement spheres of radius 632-948 there [O data]; tru.exe's swim states' carry clips are not traced [I]).
// The portable's class-50 graph emits vt 20 when its pickup transition reaches the target state.
bool World::carryReady() const {
    const State s = player_.state().state;
    return s == State::Idle || s == State::SwimTread || s == State::SwimSurface || s == State::SwimUnder;
}

// A portable by its class. tru.exe makes an object a portable by its physical class (50: its object data's sets at
// +0xA8 physicalSets, 0x6B5890 Portable_MessageHandler); ours told them by the script's native base (portablebase) alone. The four keys of the Xibalba trap
// houses (ca_pt_blade / crush / dark / fire_room_key, l4_traprooms 5878-5881) have the class and a pick-up record
// (kind 4), but their script's native base is `instance`, not portablebase [O data]: they were engaged and never
// picked up.
bool World::portableClass(const script::Object& o) {
    if (o.kind != script::Kind::Scripted) return false;
    const auto* p = objectPhysics(o.name);
    return p && p->physClass == 50;
}

// Key items are stowed, not carried [O]. Lara's clips with the keys (ca_pt_key_xibalba_exit, ca_pt_key_mask,
// ca_pt_key_headdress, the four trap-room keys: the same clips in each DRM) carry two events: hosted_pickup 0x4E at
// frame 26 (message 0x17B: into her hands) and 0x52 at frame 50; hosted_insert 0x51 at frame 20 and 0x4D at frame 42
// (the swim clips 0x4E 20 / 0x52 30 and 0x51 10 / 0x4D 20). Lara's event handler (tru.exe 0x7175xx, cases 0x51 / 0x52 /
// 0x4D) posts the portable 0x1A9 on 0x52, 0x188 on 0x51, and on 0x4D, empty-handed, 0x188 + 0x165 to the stowed
// portable her engaged record names. The portable (0x6B5890 Portable_MessageHandler): 0x1A9 = out of her hands (0x69AD30 Portable_ReleaseFromHands), collision mode 3,
// state bit 2, instance flag 2 (not drawn), attached to the player instance (0x5B4DE0 INSTANCE_AttachToParent(player, 0, 0, 0, 0)); 0x188 the
// reverse, onto her hand marker (data +0xE). Lara keeps the stowed instances in 8 slots (player +0x854 playerData_854 +0xF4 stowedSlots, 0x6E7DC0 Lara_StowPortable
// / 0x6E7E90 Lara_UnstowPortable), and her engagement test finds a record's named object there when her hands are empty (0x6F3BB0 Player_FindCarriedObject ->
// 0x6E7E10 Player_FindStowedInstance, before her 15 object slots). Attached to her, it changes unit with her (script::Runtime::travel). The
// weights and poles have no 0x52 and stay in her hands. The two Shiva gems do have it.
// Ours: the stowed object is hidden and kept at her root; [I] a key that reaches her hands outside the pick-up clip
// (taken at once while swimming or without the clip data, a restored hand-held key) is stowed at once; the insert:
// World::startInsert.
bool World::stow(int32_t uid) {
    auto* o = const_cast<script::Object*>(script_.find(uid));
    if (!o || stowed_.size() >= 8 || std::ranges::find(stowed_, uid) != stowed_.end()) return false;
    if (held_ == uid) held_ = 0;
    o->loose = false, o->body = glm::mat4(1);
    o->offset = player_.state().pos - o->pos;
    stowed_.push_back(uid);
    script_.setHidden(uid, true);
    script_.portableEvent(uid, formats::kStimulusStow);
    return true;
}

namespace {
constexpr float kInsertHighAbove = 553.0875f; // 0x738E80 PlayerSC_CondStowTargetAboveHeight_guess: the double at 0x85E630 kInsertHighAboveHeight_553_0875

// Use the same slot to choose the clip, take the key into her hands and insert on an early exit.
const script::Object* stowedFor(const script::Runtime& script, const std::vector<int32_t>& slots, const World::Engaged& at) {
    if (!at.record || at.record->kind != 5 || at.record->needs.empty()) return nullptr;
    for (const int32_t uid : slots)
        if (const auto* o = script.find(uid))
            for (const uint16_t id : at.record->needs)
                if (const auto* n = script.objectName(id); n && *n == o->name) return o;
    return nullptr;
}
}

// The insert itself [O lara.drm chart + tru.exe]: after the walk-up S1390 picks the insert state by its transitions T2305 /
// T2303 (S1399 T2326 swimming): condition 0x5AB (0x738E80 PlayerSC_CondStowTargetAboveHeight_guess) "high": the record's marker (record +4, 0x46DF20 HInfo_GetMarkerMatrix; else the
// instance's position) above her z + 553.09 (0x85E630 kInsertHighAboveHeight_553_0875). Not high: S1305 (key 6); high with the portable in her hands:
// S1306 (key 7); high with it stowed: neither, so no insert; swimming: S1304 (key 6, property 2200: the swim table). The
// key is the state's property 213; S1300's action 220 (0x75C790 PSCAF_ResolveIKTargetBone_PreEnter) looks it up in the portable's table and the state plays
// that pattern (PortableDef::table): `hosted_insert` (the sceptre weight `hosted_insert_sceptor`), `hosted_insert_high`
// (the poles), `hosted_swim_insert`. S1305 / S1304 slide her onto the stand point with action 1408 (0x72C8A0 Player_UpdateStowAlignTarget_guess, over record
// +0x4C frames, -1: the whole clip); S1306 has no 1408 (she stays where the walk-up left her). The portable goes in at the
// clip's event 0x4D (0x716F30 Player_HandleAnimEvent -> message 0x165; frame 29 for the Valgrind power gems, 42 the mask) or, at the latest,
// when she leaves the state (action 1403 Exit, 0x72C5C0 PSCAF_PortableInsert_Exit: 0x188 if stowed, then 0x165). No pattern for the key (S1306
// with a portable without one): the state plays nothing and leaves at once: inserted at once (false). A stowed portable
// at a high record: true, nothing happens.
bool World::startInsert(script::Object* held, const Engaged& at, const std::optional<PendingUse>& slide) {
    if (!at.record || at.record->kind != 5) return false;
    const script::Object* portable = held ? held : stowedFor(script_, stowed_, at);
    if (!portable) return false;
    const auto* r = script_.find(at.uid);
    if (!r || (at.section < 0 && !script_.graphAccepts(r->uid, formats::kStimulusInsert))) return false;
    const auto& st = player_.state();
    const bool swim = st.state == State::SwimTread || st.state == State::SwimSurface || st.state == State::SwimUnder;
    bool high = false; // 0x738E80 PlayerSC_CondStowTargetAboveHeight_guess
    if (!swim) {
        const glm::mat4 base = glm::translate(glm::mat4(1), r->offset) * introModel(*r);
        const physics::ObjectPhysics* ph = at.section >= 0 ? uberSectionPhysics(*r, size_t(at.section)) : objectPhysics(r->name);
        const glm::mat4 frame = at.section >= 0 ? base * uberSectionBody(r->uid, at.section).value_or(glm::mat4(1)) : base * (r->loose ? r->body : glm::mat4(1));
        const auto skin = at.section >= 0 ? uberSectionPose(r->uid, at.section) : std::nullopt;
        const float z = ph ? recordFrame(*ph, frame, *at.record, skin ? &*skin : nullptr)[3].z : frame[3].z;
        high = z > st.pos.z + kInsertHighAbove;
        if (high && !held) return true;
    }
    const PortableDef* def = portableDef(portable->name);
    const auto* sc = def ? def->stateClip(swim, high ? 7 : 6) : nullptr;
    const std::string* name = sc ? &sc->clip : nullptr;
    const std::string* clip = name ? def->clip(*name) : nullptr;
    const auto frame = name ? def->frame(*name, 0x4D) : std::nullopt;
    if (!clip) return false;
    const bool played = swim ? player_.swimUse(*clip, slide ? Player::UsePose{slide->pos, slide->yaw} : Player::UsePose{st.pos, st.yaw},
                                               slide ? slide->settle : 0, sc->startFrame)
                             : slide && !high ? player_.use(*clip, vec3(vec2(slide->pos), st.pos.z), slide->yaw, slide->settle)
                                              : player_.use(*clip, st.pos, st.yaw);
    if (!played) return false;
    inserting_ = {at, *clip, frame.value_or(-1)};
    return true;
}

bool World::insertableStowed(const Engaged& at) {
    return stowedFor(script_, stowed_, at) != nullptr;
}

bool World::insertStowed(const Engaged& at, bool fromClip) {
    if (held_ || (!fromClip && !carryReady())) return false;
    auto* o = const_cast<script::Object*>(stowedFor(script_, stowed_, at));
    if (!o) return false;
    const int32_t uid = o->uid;
    const std::vector<int32_t> before = stowed_;
    std::erase(stowed_, uid);
    script_.setHidden(uid, false);
    held_ = uid; // 0x188: in her hands
    o->offset = heldPoint() - o->pos;
    if (insertHeld(*o, at, fromClip)) return true;
    held_ = 0, stowed_ = before; // the receptacle does not take it now
    script_.setHidden(uid, true);
    return false;
}

void World::carryAlong() {
    if (units_.empty()) return;
    std::vector<int32_t> with = stowed_;
    if (held_) with.push_back(held_);
    script_.setCarried(std::move(with), currentUnit().data.name);
}

void World::carryPortables(bool pressed) {
    const auto& s = player_.state();
    placePortables();
    carryAlong();
    std::erase_if(stowed_, [&](int32_t uid) { return !script_.find(uid); });
    for (const int32_t uid : stowed_) { // with her (0x5B4DE0 INSTANCE_AttachToParent: attached to the player instance), not drawn
        auto* o = const_cast<script::Object*>(script_.find(uid));
        o->offset = s.pos - o->pos, o->body = glm::mat4(1);
    }
    auto* held = held_ ? const_cast<script::Object*>(script_.find(held_)) : nullptr; // World owns object motion
    if (held_ && !held) held_ = 0;
    if (held && !inserting_.at.uid && melee_.move != MeleeState::Move::PickUp)
        if (const PortableDef* def = portableDef(held->name); def && def->stows() && stow(held->uid)) held = nullptr;
    // The insert clip's event 0x4D (0x716F30 Player_HandleAnimEvent: message 0x165 to the portable) puts it in, else her leaving the
    // insert state (its clip ended or cut short: action 1403's Exit, 0x72C5C0 PSCAF_PortableInsert_Exit, posts 0x165 too).
    if (inserting_.at.uid) {
        const auto& st = player_.state();
        const bool left = st.state != State::Use || st.clip != inserting_.clip;
        // 0x51 sends 0x188 before the insertion. Between these two events the key follows her
        // hand and accepts the portable graph's insert stimulus. A saved held_ prevents a replay.
        if (!left && !held)
            if (auto* o = const_cast<script::Object*>(stowedFor(script_, stowed_, inserting_.at)))
                if (const auto* def = portableDef(o->name))
                    for (const auto& [name, clip] : def->hosted) {
                        if (clip != st.clip) continue;
                        const auto frame = def->frame(name, 0x51);
                        if (!frame || st.clipTime * 30.0f < float(*frame)) continue;
                        held = o;
                        held_ = o->uid;
                        std::erase(stowed_, held_);
                        script_.setHidden(held_, false);
                        script_.portableEvent(held_, formats::kStimulusUnstow);
                        break;
                    }
        if (left || (inserting_.frame >= 0 && st.clipTime * 30.0f >= float(inserting_.frame))) {
            const Engaged at = std::exchange(inserting_, {}).at;
            if (held ? insertHeld(*held, at, true) : insertStowed(at, true)) return;
        }
    }
    // The remove clip's event 0x50 (0x716F30 Player_HandleAnimEvent: message 0x186 to the engaged portable) takes it out, else her leaving S1309
    // (action 1404's Exit, 0x72C690 PSCAF_PortableRemove_Exit, posts 0x186 when it is still in).
    if (removing_.at.uid) {
        const auto& st = player_.state();
        const bool left = st.state != State::Use || st.clip != removing_.clip;
        const bool high = removing_.at.record->kind == 5;
        if (high && left) {
            // S629 has no action 1404. Only 0x50 takes the pole; T1149 then exits into the air (S1008).
            removing_ = {};
            if (st.state == State::Idle) player_.letGo();
        } else if (left || (removing_.frame >= 0 && st.clipTime * 30.0f >= float(removing_.frame))) {
            const Engaged at = removing_.at;
            if (high) removing_.frame = -1; // keep the clip through its airborne exit
            else removing_ = {};
            if (removeInserted(at)) return;
        }
    }
    if (pressed && !held && s.state == State::PoleHang) {
        startRemove(engaged());
        return;
    }
    Engaged engagedNow = pressed && carryReady() ? engaged() : Engaged{};
    std::optional<PendingUse> slide; // where the insert clip slides her (the walk-up's stand point)
    if (pendingUse_.uid && pendingUse_.what == PendingUse::Portable && player_.approachDone()) {
        const PendingUse target = std::exchange(pendingUse_, {});
        player_.endApproach();
        if (auto* o = const_cast<script::Object*>(script_.find(target.uid)); o && !held && !o->dead &&
            (!inserted_.contains(o->uid) || (o->placedIn && insertedIn(o->uid) == o->placedIn)))
            pickUp(*o, &target);
        return;
    }
    // Her walk-up to a receptacle's insert record ended (Player::approach): she inserts now.
    if (pendingUse_.uid && pendingUse_.what == PendingUse::Insert && player_.approachDone()) {
        const PendingUse w = std::exchange(pendingUse_, {});
        player_.endApproach();
        if (const auto* r = script_.find(w.uid); r && w.record) engagedNow = {w.uid, w.section, w.record}, pressed = true, slide = w;
    } else if (pressed && engagedNow.record && engagedNow.record->kind == 5 && (held || insertableStowed(engagedNow))) {
        // An insert record is engaged as a use record: 0x719520 Lara_FindEngagementRecord -> 0x704730 Engagement_StartSwitchUse -> 0x703B50 Engagement_ComputeSwitchUsePose_guess, and S1390 walks her to its stand point
        // before S1305 / S1306 / S1309 (lara.drm chart: S1390's walk-up transitions T2309 / T2307 come before its
        // engaged-kind ones, kind 5 included) [O decomp]. The gem holes, the statue arms, the calendars.
        const auto* r = script_.find(engagedNow.uid);
        if (r && (engagedNow.section >= 0 || script_.graphAccepts(r->uid, formats::kStimulusInsert))) {
            if (const auto pose = usePose(*r, *engagedNow.record, engagedNow.section);
                pose && (player_.approach(*pose) || (!engagedNow.record->noAlign && player_.swimApproach(*pose)))) {
                pendingUse_ = {engagedNow.uid, pose->pos, pose->yaw, settleSeconds(*engagedNow.record), engagedNow.section, PendingUse::Insert, engagedNow.record};
                if (!player_.approachDone()) return;
                slide = std::exchange(pendingUse_, {});
                player_.endApproach();
            } else if (pose && s.water >= 0 && engagedNow.record->noAlign) {
                slide = PendingUse{engagedNow.uid, pose->pos, pose->yaw, settleSeconds(*engagedNow.record), engagedNow.section, PendingUse::Insert, engagedNow.record};
            }
        }
    }
    if (pressed && startInsert(held, engagedNow, slide)) return;
    if (held && pressed && insertHeld(*held, engagedNow)) return;
    if (!held && pressed && insertStowed(engagedNow)) return;
    // Putting it down (Crouch), throwing it (Grenade) and swinging it (Interact with nothing to insert it into) are
    // World::meleeInput / tickMelee (Melee.cpp, releaseHeld): it leaves her hands as a loose body.
    if (held) {
        carryCollide(float(kTickSeconds));
        if (s.water < 0) poseHeld(*held); // underwater, after the animated hand pose is current
        return;
    }
    if (!pressed || !carryReady()) return;
    auto beginPickup = [&](script::Object& o) {
        if (s.water >= 0 && engagedNow.record) {
            const auto& e = *engagedNow.record;
            const auto* def = portableDef(o.name);
            const auto pose = usePose(o, e);
            if (pose && def && def->stateClip(true, 3)) {
                const PendingUse target{o.uid, pose->pos, pose->yaw, settleSeconds(e), -1, PendingUse::Portable};
                if (!e.noAlign && player_.swimApproach(*pose)) {
                    if (!player_.approachDone()) { pendingUse_ = target; return; }
                    player_.endApproach();
                }
                pickUp(o, &target);
                return;
            }
        }
        pickUp(o);
    };
    // The preinsert holders place a key or gem, but its enabled state offers pickup (0x04),
    // not the 0x40 removal of a pole. The pickup clip must finish its reach before it detaches.
    if (engagedNow.record && engagedNow.record->kind == 4 && engagedNow.section < 0) {
        if (auto* o = const_cast<script::Object*>(script_.find(engagedNow.uid)); o && o->placedIn && insertedIn(o->uid) == o->placedIn &&
            script_.graphAccepts(o->uid, formats::kStimulusPickup)) {
            beginPickup(*o);
            return;
        }
        if (startRemove(engagedNow) || removeInserted(engagedNow)) return;
    }
    // Her engaged record is a loose portable's pick-up record (kind 4: the poles' sphere r 869 around marker 20, the
    // keys' and gems' around their origin). Portables without records: [I] within 150 / 100 of her root.
    if (engagedNow.record && engagedNow.record->kind == 4 && engagedNow.section < 0)
        if (auto* o = const_cast<script::Object*>(script_.find(engagedNow.uid)); o && (portable(*o) || portableClass(*o)) && !inserted_.contains(o->uid)) {
            beginPickup(*o);
            return;
        }
    for (const auto& o : script_.objects()) {
        if (!portable(o) || inserted_.contains(o.uid)) continue;
        const auto* p = objectPhysics(o.name);
        if (p && std::ranges::any_of(p->engagements, [](const auto& set) { return std::ranges::any_of(set.records, [](const auto& e) { return e.kind == 4; }); }))
            continue;
        const vec3 at = o.pos + o.offset;
        if (glm::length(vec2(at - s.pos)) < 150.0f && std::abs(at.z - s.pos.z) < 100.0f) {
            pickUp(const_cast<script::Object&>(o));
            return;
        }
    }
}

namespace {
glm::mat4 markerMatrix(vec3 pos, vec3 rot) {
    return glm::translate(glm::mat4(1), pos) * glm::rotate(glm::mat4(1), rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), rot.y, {0, 1, 0}) *
           glm::rotate(glm::mat4(1), rot.z, {0, 0, 1});
}
// An engagement record's frame: its HInfo marker's (0x46DF20 HInfo_GetMarkerMatrix -> 0x46DA20 Instance_GetHInfoMarkerMatrix) in `p`'s model, posed by `frame`; else
// `frame`. [O] 0x46DA20 Instance_GetHInfoMarkerMatrix takes the marker's segment from the instance's current matrices (instance +0x90 segmentMatrices), so on an
// anim-graph object the marker rides its clip: `skin` = the clip's skin palette (bind -> now, per segment), null = bind.
glm::mat4 recordFrame(const physics::ObjectPhysics& p, const glm::mat4& frame, const physics::Engagement& e, const std::vector<glm::mat4>* skin) {
    if (e.segment >= 0)
        for (const auto& m : p.hmarkers)
            if (m.id == e.segment) {
                const size_t seg = size_t(m.segment);
                return frame * (skin && seg < skin->size() ? (*skin)[seg] : glm::mat4(1)) * (seg < p.segments.size() ? p.segments[seg] : glm::mat4(1)) *
                       markerMatrix(m.pos, m.rot);
            }
    return frame;
}
// The skin palette of an anim-graph object's running clip (Runtime::pose), nullopt in bind pose or under a rigid motion
// (then `frame` carries it).
std::optional<std::vector<glm::mat4>> graphSkin(const script::Runtime& rt, const script::Object& o) {
    if (!o.graph || !o.animPose.empty() || o.body != glm::mat4(1) || o.offset != vec3(0)) return std::nullopt;
    return rt.pose(o);
}
} // namespace

// Portable_PickUp (0x6A6C25) passes the hand marker and, when present, the portable's own grip to INSTANCE_AttachToParent.
void World::poseHeld(script::Object& o) {
    const auto& s = player_.state();
    if (const auto* def = s.water >= 0 ? portableDef(o.name) : nullptr; def && def->carryMarker >= 0)
        if (const auto* lar = objectPhysics("lara")) {
            const auto m = std::ranges::find(lar->hmarkers, def->carryMarker, &physics::HMarker::id);
            if (m != lar->hmarkers.end() && (m->segment == 0 || size_t(m->segment) < bones_.size())) {
                // HInfo 5 rides the hand (segment 71). Marker 80 lives on the root and
                // carries the gears with the swimmer's heading, pitch and roll.
                glm::mat4 frame = player_.modelMatrix(s.pos, s.yaw, s.pitch, s.roll);
                if (m->segment) frame *= bones_[size_t(m->segment)];
                frame *= markerMatrix(m->pos, m->rot);
                if (const auto* item = def->pickupMarker >= 0 ? objectPhysics(o.name) : nullptr) {
                    const auto grip = std::ranges::find(item->hmarkers, def->pickupMarker, &physics::HMarker::id);
                    if (grip != item->hmarkers.end() && size_t(grip->segment) < item->segments.size())
                        frame *= glm::inverse(item->segments[size_t(grip->segment)] * markerMatrix(grip->pos, grip->rot));
                }
                o.offset = vec3(frame[3]) - o.pos;
                o.body = glm::mat4(glm::transpose(glm::mat3(introModel(o))) * glm::mat3(frame));
                return;
            }
        }
    o.offset = heldPoint() - o.pos;
    o.body = glm::mat4(1);
}

// Receptacle marker +0x3C (query 0x173, 0x6B55D0) or the animated section's model 0 marker (0x6D59C0).
std::optional<glm::mat4> World::attachFrame(const script::Object& o, int section, const std::optional<glm::mat4>& relative) {
    const auto* p = objectPhysics(o.name);
    if (section >= 0) {
        const auto data = uberData_.find(o.uid);
        if (!p || data == uberData_.end() || !data->second || size_t(section) >= data->second->sections.size()) return std::nullopt;
        const int marker = data->second->sections[size_t(section)].attachMarker;
        auto frame = uberSectionFrame(o, size_t(section));
        if (frame && relative) return *frame * *relative;
        if (!frame || marker < 0 || size_t(marker) >= p->markers.size()) return frame;
        // [I] A single animated socket carries its attach marker on the segment named by its insert record.
        // That record is disabled once filled, so recover it from the section's original set, including on load.
        // On the Shiva hands the bind attachment is 20 units from HInfo 5, 3,574 units below it once raised.
        if (const auto* set = uberEngagement(o.uid, size_t(section), true); set && set->records.size() == 1 && set->records[0].kind == 5) {
            const auto* body = uberSectionPhysics(o, size_t(section));
            if (body) {
                const auto hm = std::ranges::find(body->hmarkers, set->records[0].segment, &physics::HMarker::id);
                const auto skin = uberSectionPose(o.uid, section);
                if (hm != body->hmarkers.end() && skin && size_t(hm->segment) < skin->size()) *frame *= (*skin)[size_t(hm->segment)];
            }
        }
        return *frame * markerMatrix(p->markers[size_t(marker)].pos, p->markers[size_t(marker)].rot);
    }
    if (!p || p->attachMarker < 0 || size_t(p->attachMarker) >= p->markers.size()) return std::nullopt;
    const auto& m = p->markers[size_t(p->attachMarker)];
    const auto base = glm::translate(glm::mat4(1), o.offset) * introModel(o);
    if (const auto it = slides_.find(o.uid); it != slides_.end())
        return glm::translate(base * markerMatrix(m.pos, m.rot), vec3(0, 0, it->second.x));
    return base * o.body * markerMatrix(m.pos, m.rot);
}

// Lara's engagement test (tru.exe 0x719520 Lara_FindEngagementRecord -> 0x6F3C60 Engagement_TestRecord): points up her body, each in the record's frame (its HInfo
// marker's, 0x46DF20 HInfo_GetMarkerMatrix, else the instance's), inside its sphere / cylinder (+ the facing cone, 0x6F3A50 Engagement_TestFacingCone). [O] The points
// (0x715DD0 Lara_GetEngageQueryPoints on Lara's sensor list, player +0x854: +0x6C hurdleClass entries of 0x60, the last active one of category 3): her
// position + z0, then two more `step` apart, z0 = the shape's +0x10 x 3.1605 and step = its +0x20 height x 3.1605 / 2 (a type
// 1 shape; others: one point). Wine (prologue and l4_traprooms, standing): the active category-3 shape is {+0x10 -25,
// +0x14 unk14 100, +0x20 225}: -79.01, 276.54, 632.10 above her feet (kEngageZ0 / kEngageStep). The other category-3 shapes ({-125, 160, 250} in the
// swimming and S101 / S107 / S159 states, {150, 60, 90} in S617 / S629) are made active by chart property 0x579 (0x6FEDE0 PlayerSense_ActivateShape) [O data].
// The swimming samples straddle her root. At the start of S1398 (Wine 970) it is the
// lowest sample that reaches the key. On a pole S617 samples the region around her hands.
std::pair<const physics::ObjectPhysics*, glm::mat4> World::recordModel(const script::Object& o, const physics::ObjectPhysics& p,
                                                                     const physics::Engagement& e) {
    const auto frame = glm::translate(glm::mat4(1), o.offset) * introModel(o);
    if (e.segment >= 0 && rigidJoints_.contains(o.uid) && std::ranges::find(p.hmarkers, e.segment, &physics::HMarker::id) == p.hmarkers.end())
        for (size_t i = 1; i < p.markers.size(); ++i) {
            const auto* child = modelPhysics(o, uint32_t(i));
            if (!child || std::ranges::find(child->hmarkers, e.segment, &physics::HMarker::id) == child->hmarkers.end()) continue;
            if (const auto body = uberSectionBody(o.uid, int32_t(i))) return {child, frame * *body};
        }
    return {&p, frame * o.body};
}

bool World::engages(const script::Object& o, const physics::Engagement& e) {
    const auto* p = objectPhysics(o.name);
    if (!p || (o.interactionDisabled && p->physClass == physics::kClassRigidBody)) return false;
    const auto skin = graphSkin(script_, o);
    const auto [model, frame] = recordModel(o, *p, e);
    return engagesAt(*model, frame, e, skin ? &*skin : nullptr);
}

bool World::engagesAt(const physics::ObjectPhysics& p, const glm::mat4& frame, const physics::Engagement& e, const std::vector<glm::mat4>* skin,
                      const char** rejection) {
    if (rejection) *rejection = "outside radius";
    const glm::mat4 inv = glm::inverse(recordFrame(p, frame, e, skin));
    const auto& s = player_.state();
    const bool pole = s.state == State::PoleHang;
    const float base = pole ? 150 * 3.1605f : s.water >= 0 ? -125 * 3.1605f : kEngageZ0;
    const float step = pole ? 90 * 3.1605f * 0.5f : s.water >= 0 ? 250 * 3.1605f * 0.5f : kEngageStep;
    for (int k = 0; k < 3; ++k) {
        const vec3 q = vec3(inv * glm::vec4(s.pos + vec3(0, 0, base + float(k) * step), 1)) - e.centre;
        if (e.shape == 0) {
            if (glm::dot(q, q) < e.radius * e.radius) return true;
            continue;
        }
        const float b = q.z + e.height * 0.5f;
        if (glm::dot(vec2(q), vec2(q)) >= e.radius * e.radius) continue;
        if (b < 0 || b >= e.height) {
            if (rejection) *rejection = "outside height";
            continue;
        }
        if (e.shape == 2 && std::abs(std::remainder(std::atan2(q.y, q.x) - e.heading, glm::two_pi<float>())) >= e.half) {
            if (rejection) *rejection = "outside cone";
            continue;
        }
        return true;
    }
    return false;
}

// Uber section `section`'s model physics (each section an instance of its object's model `model`), null none.
const physics::ObjectPhysics* World::modelPhysics(const std::string& name, uint32_t model) {
    auto mp = modelPhysics_.find({name, model});
    if (mp == modelPhysics_.end()) {
        std::shared_ptr<const physics::ObjectPhysics> p;
        try {
            if (const auto* drm = objectDrm(name)) p = std::make_shared<physics::ObjectPhysics>(physics::loadObjectPhysics(*drm, model));
        } catch (const cdc::FormatError&) {}
        mp = modelPhysics_.emplace(std::pair{name, model}, std::move(p)).first;
    }
    return mp->second.get();
}

const physics::ObjectPhysics* World::uberSectionPhysics(const script::Object& o, size_t section) {
    const auto* data = prepareUber(o);
    return data && section < data->sections.size() ? modelPhysics(o, data->sections[section].model) : nullptr;
}

const physics::ObjectPhysics* World::modelPhysics(const script::Object& o, uint32_t model) {
    prepareUber(o); // also caches the DRM for class-34 child models, which have no uber state machine
    const auto drm = objectDrms_.find(o.name);
    if (drm == objectDrms_.end() || !drm->second) return nullptr;
    auto mp = modelPhysics_.find({o.name, model});
    if (mp == modelPhysics_.end()) {
        std::shared_ptr<const physics::ObjectPhysics> p;
        try { p = std::make_shared<physics::ObjectPhysics>(physics::loadObjectPhysics(*drm->second, model)); } catch (const cdc::FormatError&) {}
        mp = modelPhysics_.emplace(std::pair{o.name, model}, std::move(p)).first;
    }
    return mp->second.get();
}

namespace {
// A mounted pole or sceptre has a removal transition. A key/gem put into its final socket has
// none. Old saves can have a pole attached with its graph still in the default state, so also
// accept its authored 0x40 path in that case.
bool removablePortable(const script::Runtime& script, int32_t uid) {
    const auto* o = script.find(uid);
    if (!o || !o->graph || !o->graph->set->graph || !o->graph->set->graph->portable) return true;
    if (script.graphAccepts(uid, formats::kStimulusRemove)) return true;
    const auto& g = *o->graph;
    return g.transition < 0 && g.state == g.initial && std::ranges::any_of(g.set->graph->transitions,
        [](const auto& t) { return (t.mask & formats::kStimulusRemove) != 0; });
}
}

// The record Lara engages (tru.exe 0x719520 Lara_FindEngagementRecord, every frame; player +0x854 +0xA0 engagedRecord / +0xAC wadeDepth). Per instance (query 0x53: an
// anim-graph object's set — the one its script picked, else all [I] —, a portable's +0xA8 sets, an uber section's
// current set) the first record of a nonzero kind that admits her (0x6F3C60 Engagement_TestRecord: carrying a portable only kinds 3, 5 and
// 7 [I: the portable's flag that narrows it to 5 is not read]; a record naming objects (+0x6C neededObjects) only while she holds
// one of them or, empty-handed, carries one in her object slots: 0x6F3BB0 Player_FindCarriedObject — the Thor mechanisms name g_gauntletleft,
// g_gauntletright or g_belt) and one of her points is inside. Between
// instances (0x704480 Engage_CompareCandidates) the record frame's position with the lower |angle off her facing| / pi + (its horizontal
// distance^2 / the larger of the two) wins; ties keep the first. A pick 0x704730 Engagement_StartSwitchUse refuses is dropped (World::refusesUse). [I] Not modelled: the instances come
// from her sensor's category-3 records (0x711D00 PlayerSense_ScanInstances: range cone, line of sight, a moving body's speed; docs/formats/UI.md §11.6: ported,
// it lost interactions the progression tests reach, the l4_ragnarok_room jaguar key's centre lies under the floor her ray meets) and the line-of-sight check
// (0x6E7300 Engage_CheckLineOfSight) for kinds other than 5 and 8.
World::Engaged World::engaged() {
    const auto& s = player_.state();
    const auto* held = held_ ? script_.find(held_) : nullptr;
    // S623/S652 T1150 tests Interact and kind 5 (0x72C990), not the loose pickup sphere
    // which covers the whole shaft. Only the pole supporting her can be pulled from this hang.
    int32_t pole = 0;
    if (s.state == State::PoleHang) {
        if (s.clip != "hpole_IdleHangPara" && s.clip != "HPole_idleHangPerp" && s.clip != "HPole_ParaForward") return {};
        for (const auto& [uid, in] : inserted_)
            if (in.markup == s.ledge && in.markup >= 0) { pole = uid; break; }
        if (!pole || !removablePortable(script_, pole)) return {};
    }
    Engaged best;
    vec2 bestAt(0);
    const auto score = [&](vec2 d, float most) {
        const float angle = std::abs(std::remainder(std::atan2(d.y, d.x) - s.yaw, glm::two_pi<float>()));
        return std::clamp(angle / glm::pi<float>(), 0.0f, 1.0f) + (most > 0 ? std::clamp(glm::dot(d, d) / most, 0.0f, 1.0f) : 0.0f);
    };
    const auto admits = [&](const physics::Engagement& e) {
        if (!e.kind || (held && e.kind != 3 && e.kind != 5 && e.kind != 7)) return false;
        // 0x6F3BB0 Player_FindCarriedObject: one of the named objects in her hands, else among the objects she carries (her weapon slots
        // 0x6E7E10 Player_FindStowedInstance and the 15 object slots of larabase 38: Thor's gauntlets and belt, script::Runtime::playerObjects)
        if (e.needs.empty()) return true;
        std::vector<std::string> names; // unknown ids name nothing she could carry
        for (const uint16_t id : e.needs)
            if (const auto* n = script_.objectName(id)) names.push_back(*n);
        if (names.empty()) return false;
        if (held) return carriesNeeded(names, &held->name, script_.playerObjects());
        for (const int32_t uid : stowed_) // 0x6E7E10 Player_FindStowedInstance: a stowed instance of that object
            if (const auto* o = script_.find(uid); o && std::ranges::find(names, o->name) != names.end()) return true;
        return carriesNeeded(names, nullptr, script_.playerObjects());
    };
    const physics::ObjectPhysics* bestPhys = nullptr;
    vec3 bestCentre(0);
    const auto consider = [&](int32_t uid, int section, const physics::ObjectPhysics& p, const glm::mat4& frame, const physics::Engagement& e,
                              const std::vector<glm::mat4>* skin = nullptr) {
        const auto* mounted = e.kind == 4 && section < 0 && inserted_.contains(uid) ? script_.find(uid) : nullptr;
        const bool fixed = mounted && !removablePortable(script_, uid) &&
            (insertedIn(uid) != mounted->placedIn || !script_.graphAccepts(uid, formats::kStimulusPickup));
        const bool admitted = !fixed && admits(e);
        const char* rejection = nullptr;
        const bool inside = admitted && engagesAt(p, frame, e, skin, onEngagement ? &rejection : nullptr);
        if (onEngagement) {
            const char* reason = !e.kind ? "disabled" : fixed ? "no pickup or removal transition" : !admitted ? (held && e.kind != 3 && e.kind != 5 && e.kind != 7
                                 ? "hands occupied" : "missing item") : !inside ? rejection : "candidate";
            onEngagement(uid, section, e, vec3(recordFrame(p, frame, e, skin) * glm::vec4(e.centre, 1)), reason);
        }
        if (!inside) return false;
        const glm::mat4 rf = recordFrame(p, frame, e, skin);
        const vec3 origin(rf[3]);
        const vec2 at = vec2(origin) - vec2(s.pos);
        const float most = std::max(glm::dot(at, at), glm::dot(bestAt, bestAt));
        if (!best.uid || score(at, most) < score(bestAt, most)) {
            best = {uid, section, &e, origin, glm::mat3(frame) * glm::mat3(p.frame(0).value_or(glm::mat4(1)))}, bestAt = at;
            bestPhys = &p, bestCentre = vec3(rf * glm::vec4(e.centre, 1));
        }
        return true; // the instance's first engaging record, whether it won or not
    };
    // After an instance's records 0x704730 Engagement_StartSwitchUse runs on the pick so far and may refuse it (World::refusesUse; the scan goes on from none).
    const auto settle = [&](const script::Object& o, const physics::Engagement* before) {
        if (best.record != before && best.uid == o.uid && refusesUse(o, *bestPhys, *best.record, bestCentre)) {
            if (onEngagement) onEngagement(o.uid, best.section, *best.record, bestCentre, "blocked stand point or missing collision");
            best = {}, bestAt = vec2(0);
        }
    };
    for (const auto& o : script_.objects()) {
        if (pole && o.uid != pole) continue;
        if (o.dead || o.hidden || o.uid == held_ || std::ranges::find(stowed_, o.uid) != stowed_.end()) continue;
        // Collected pickups can still have an intro for save/restore and fade-out.
        // They must stop competing with nearby handles in the interaction scan.
        if ((collected.contains(o.uid) && pickupKind(o.name)) ||
            (found[size_t(PickupKind::HealthPack)] >= kHealthPackMax && pickupKind(o.name) == PickupKind::HealthPack))
            continue;
        if (const auto* data = prepareUber(o)) {
            for (size_t i = 0; i < data->sections.size(); ++i) {
                const auto* set = uberEngagement(o.uid, i);
                const auto* p = set ? uberSectionPhysics(o, i) : nullptr;
                const auto frame = p ? uberSectionFrame(o, i) : std::nullopt;
                if (!frame) continue;
                const auto* before = best.record;
                // 0x46DA20 reads the current segment matrix. A raised Shiva hand is 3,574 units above its
                // bind pose, where she would otherwise engage a socket in empty air.
                const auto skin = uberSectionPose(o.uid, int32_t(i));
                for (const auto& e : set->records)
                    if (consider(o.uid, int(i), *p, *frame, e, skin ? &*skin : nullptr)) break;
                settle(o, before);
            }
            continue;
        }
        const auto* p = objectPhysics(o.name);
        if (!p || p->engagements.empty()) continue;
        if (p->physClass == physics::kClassRigidBody && (o.interactionDisabled || !rigidJoints_.contains(o.uid))) continue;
        const auto skin = graphSkin(script_, o);
        const auto* before = best.record;
        bool done = false;
        for (const auto& set : p->engagements) {
            if (o.engagement > 0 && set.id != o.engagement) continue;
            for (const auto& e : set.records) {
                if (pole && e.kind != 5) continue;
                const auto [model, frame] = recordModel(o, *p, e);
                if ((done = consider(o.uid, -1, *model, frame, e, skin ? &*skin : nullptr))) break;
            }
            if (done) break;
        }
        settle(o, before);
    }
    if (onEngagement && best.record) onEngagement(best.uid, best.section, *best.record, bestCentre, "selected");
    return best;
}

// tru.exe 0x70E3B0 Player_UpdateHelperObject on the scan's pick (0x719520 Lara_FindEngagementRecord, every frame from 0x7228E0 Lara_Update): the icon object of the
// engaged record (+0x54) at the record frame's origin + its +0x58 offset (turned by the instance's segment 0 when +0x64), none while the
// engaged instance is the one in use (tracker +0x12C, World::updateSense) or "Meta Icons" is off (0x70CC50 PlayerHelperObject_Spawn on game state
// +0x3EFB0). The born icon takes the instance's rotation [O Wine]; its glow sits (0, 0, 90) up in that frame (fx_saving_grab_prompt glows 0 / 1).
// 0x719520 runs the scan only while +0x12C is 0, over the category-3 records of her sensor: none while the chart state's 0x57A turned category 3
// off (World::updateSense).
void World::updatePrompt() {
    prompt_ = {};
    updateSense();
    const Engaged e = inUse_ || !senseScan_ ? Engaged{} : engaged();
    engagedUid_ = inUse_ ? inUse_ : e.uid;
    if (!script_.experience().metaIcons) return;
    if (e.record && e.record->iconObject)
        prompt_ = {e.uid, e.record->iconObject, e.origin + (e.record->iconLocal ? e.turn * e.record->iconOffset : e.record->iconOffset), e.turn};
    else if (const auto wheel = boatPrompt()) prompt_ = *wheel; // a yacht's wheel she can take (Boat.cpp)
}

// Lara's sensor shapes and each chart state's sensor properties in force, from her chart (lara.drm player data) [O data].
const World::SenseTable* World::senseTable() {
    if (senseLoaded_) return senseTable_.get();
    senseLoaded_ = true;
    const auto* bf = script_.bigfile();
    const auto c = bf ? chart::loadCharts(*bf) : std::nullopt;
    if (!c) return nullptr;
    auto t = std::make_shared<SenseTable>();
    const auto& d = c->player;
    // 0x785CC0 ChartAgent_ApplyStateChainProperties: the most derived state's value, the root's chain last
    const auto inForce = [&](int st, uint16_t id) -> const chart::Property* {
        for (int s = st;;) {
            int top = s;
            for (const chart::State* x = d.state(s); x; x = d.state(x->parent)) {
                top = int(x - d.states.data());
                for (const auto& p : x->props)
                    if (p.id == id) return &p;
            }
            if (!d.state(d.root) || d.root == top) return nullptr;
            s = d.root;
        }
    };
    for (size_t i = 0; i < d.states.size(); ++i) {
        SenseRule r;
        if (const auto* p = inForce(int(i), 0x57A)) r.disable = int(int32_t(p->raw));
        if (const auto* p = inForce(int(i), 0x5AA)) r.lock = c->propBool(*p);
        t->rules.push_back(r);
        const auto& st = d.states[i];
        if (st.request >= 0 && size_t(st.request) < c->requests.size()) {
            std::string clip = c->requests[size_t(st.request)].clip;
            std::ranges::transform(clip, clip.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
            t->clips.emplace(std::move(clip), int(i));
        }
    }
    senseTable_ = std::move(t);
    return senseTable_.get();
}

std::optional<World::SenseRule> World::senseRule(int st) {
    const SenseTable* t = senseTable();
    if (!t || st < 0 || size_t(st) >= t->rules.size()) return std::nullopt;
    return t->rules[size_t(st)];
}

// The chart state the legacy controller's state stands for [I: a mapping, ours plays no chart]: the walk-up to a use S1390 (its chain's
// S1389 sets 0x5AA; tru.exe's walk-up states, 0x72CB70 PSCCF_EngagementInRange / 0x738F50 PSCCF_EngagementFacing), a use S1411 (Wine l3_main_bedroom switch 4525: S1411 with +0x12C set),
// ground locomotion with a weapon drawn the combat stance S718 combat_idle, else the first state whose anim request plays her clip; -1 when
// none does (the last state's properties stay in force, as tru.exe's do between changes).
int World::legacyChartState() {
    const auto& s = player_.state();
    return chartStateFor(s.state, s.clip, pendingUse_.uid != 0, combat_.drawn);
}

int World::chartStateFor(State st, std::string_view clip, bool walkUp, bool drawn) {
    if (walkUp) return 1390;
    if (st == State::Use) return 1411;
    const State ground[] = {State::Idle, State::Walk, State::Run, State::Stop, State::Turn};
    if (drawn && std::ranges::find(ground, st) != std::end(ground)) return 718;
    const SenseTable* t = senseTable();
    if (!t) return -1;
    std::string c(clip);
    std::ranges::transform(c, c.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
    const auto it = t->clips.find(c);
    return it == t->clips.end() ? -1 : it->second;
}

// On entering a chart state its sensor properties' handlers run (0x785E70 ChartAgent_ApplyProperties): 0x57A -> 0x6ECAF0 PlayerSense_SetTypeEnables (value 0 turns
// categories 1-4 on, value t (1-3) turns category t off, 4 all off, so category 3 stays as it was under value 1), 0x579 -> 0x6FEDE0 PlayerSense_ActivateShape
// (the category-3 shape whose range / cone / height and query points count), 0x5AA -> 0x7682F0 PSCPF_SetEngagedInstanceInUse (true: the engaged instance becomes the one in use, tracker
// +0x12C = +0xA0; false: none) [O disassembly]. The driving chart's state when it drives her, else legacyChartState. [I] A state re-entered without a
// change (transition flag 4) does not run them again.
void World::updateSense() {
    const SenseTable* t = senseTable();
    if (!t) return;
    // interactions stay the controller's in either traversal (PlayerDriver): their states map as legacy ones
    int st = driver_ && !pendingUse_.uid && player_.state().state != State::Use ? driver_->chartState() : -1;
    if (st < 0) st = legacyChartState();
    if (st < 0 || st == senseState_ || size_t(st) >= t->rules.size()) return;
    senseState_ = st;
    const SenseRule& r = t->rules[size_t(st)];
    if (r.disable == 0) senseScan_ = true;
    else if (r.disable == 3 || r.disable == 4) senseScan_ = false;
    inUse_ = r.lock ? (inUse_ ? inUse_ : engagedUid_) : 0;
}

namespace {
// A player ray (0x493330 COLLIDE_RayQuery, flags 0x2C19E7: one-sided) from a to b, through instance `skip`'s own shapes; the hit owner (0 terrain), nullopt clear.
std::optional<int32_t> rayOwner(const collision::CollisionMesh& col, vec3 a, vec3 b, int32_t skip) {
    for (int guard = 0; guard < 8; ++guard) {
        const vec3 d = b - a;
        const float len = glm::length(d);
        if (len < 1e-3f) return std::nullopt;
        const auto h = col.playerRayOneSided(a, d / len, len);
        if (!h) return std::nullopt;
        const int32_t owner = h->dynamic >= 0 && size_t(h->dynamic) < col.dynamics.size() ? col.dynamics[size_t(h->dynamic)].id : 0;
        if (!skip || owner != skip) return owner;
        a += d / len * (h->t + 0.1f);
    }
    return std::nullopt;
}
} // namespace

// 0x704730 Engagement_StartSwitchUse refuses the pick (tracker cleared): kinds 1 and 2 when 0x6F4740 Engagement_ComputeStandPoint finds no usable physics body of the
// instance [I: ours counts its primitives; 0x6E73C0 Engagement_IsPhysicsBodyUsable_guess's per-body flags +0x1E / +0x40 / +0x34 are not read]; and a record with +0x68 and pose type 3 or 2 when her stand point
// (0x703B50 Engagement_ComputeSwitchUsePose_guess's, World::usePose) has no room (0x6F3D40 Engagement_CheckSwitchUseClearance_guess): at the record centre's height, a ray from the instance's position past the stand
// point by her proxy's radius + 15.8 (79.01 + 15.8025), then two rays from the stand point that long to either side, meeting anything but the instance [O decomp].
bool World::refusesUse(const script::Object& o, const physics::ObjectPhysics& p, const physics::Engagement& e, vec3 centre) {
    if ((e.kind == 1 || e.kind == 2) && p.prims.empty()) return true;
    if (!e.clearance || (e.poseType != 3 && e.poseType != 2)) return false;
    const auto pose = usePose(o, e);
    if (!pose) return false;
    const float z = centre.z, reach = 79.01f + 15.8025f; // havok proxy +0x65C radius (Wine)
    const vec3 from(vec2(objectFrame(o)[3]), z), stand(vec2(pose->pos), z);
    const vec2 h = vec2(stand - from);
    if (glm::dot(h, h) < 1e-8f) return false;
    const vec3 dir(glm::normalize(h), 0);
    if (rayOwner(col_, from, stand + dir * reach, o.uid)) return true;
    const vec3 side = glm::normalize(glm::cross(dir, vec3(0, 0, 1)));
    return rayOwner(col_, stand, stand + side * reach, o.uid) || rayOwner(col_, stand, stand - side * reach, o.uid);
}

std::vector<vec3> World::engagementCentres(int32_t uid, int kind) {
    std::vector<vec3> out;
    const auto* o = script_.find(uid);
    if (!o) return out;
    const auto add = [&](const physics::ObjectPhysics& p, const glm::mat4& frame, const physics::Engagement& e, const std::vector<glm::mat4>* skin = nullptr) {
        if (e.kind && (!kind || e.kind == kind)) out.push_back(vec3(recordFrame(p, frame, e, skin) * glm::vec4(e.centre, 1)));
    };
    if (const auto* data = prepareUber(*o)) {
        for (size_t i = 0; i < data->sections.size(); ++i) {
            const auto* set = uberEngagement(uid, i);
            const auto* p = set ? uberSectionPhysics(*o, i) : nullptr;
            const auto frame = p ? uberSectionFrame(*o, i) : std::nullopt;
            if (frame) {
                const auto skin = uberSectionPose(uid, int32_t(i));
                for (const auto& e : set->records) add(*p, *frame, e, skin ? &*skin : nullptr);
            }
        }
    } else if (const auto* p = objectPhysics(o->name)) {
        const auto skin = graphSkin(script_, *o);
        for (const auto& set : p->engagements)
            if (o->engagement <= 0 || set.id == o->engagement)
                for (const auto& e : set.records) {
                    const auto [model, frame] = recordModel(*o, *p, e);
                    add(*model, frame, e, skin ? &*skin : nullptr);
                }
    }
    return out;
}

// Uber section `section` of `o` in the world: the object's frame, moved with the joint carrying the section.
std::optional<glm::mat4> World::uberSectionFrame(const script::Object& o, size_t section) {
    const auto* data = prepareUber(o);
    if (!data) return std::nullopt;
    // A section moved by a joint has its whole motion in its own body; Object::body (the motion of the object's model 0:
    // tickObjects) moves the sections that have none. Both at once applied model 0's joint twice, and a block pushed
    // 1900 units left its record 1900 behind it.
    const glm::mat4 intro = glm::translate(glm::mat4(1), o.offset) * introModel(o);
    // A pressure plate's model 0 section (the l4_traprooms empty thrones) is posed by the plate's body, not by its
    // unweighted uber joint (uberModelJoint): Object::body is its motion, and the scepter set into it rides it down.
    if (plates_.contains(o.uid) && section < data->sections.size() && data->sections[section].model == 0) return intro * o.body;
    const auto body = uberSectionBody(o.uid, int32_t(section));
    return body ? intro * *body : intro * o.body;
}

// HInfo points follow the model currently playing on the section, including the section's joint and clip.
std::optional<vec3> World::uberSectionMarker(int32_t uid, int32_t section, int marker) {
    const auto* o = script_.find(uid);
    if (!o || !uberDefinition(uid)) return std::nullopt;
    const int model = uberSectionModel(uid, section);
    if (model < 0) return std::nullopt;
    const auto* ph = modelPhysics(*o, uint32_t(model));
    if (!ph) return std::nullopt;
    for (const auto& m : ph->hmarkers) {
        if (m.id != marker) continue;
        const auto frame = uberSectionFrame(*o, size_t(section));
        if (!frame) return std::nullopt;
        const auto posed = uberSectionMatrices(uid, section).second;
        const auto i = size_t(m.segment);
        const auto segment = i < posed.size() ? posed[i] : i < ph->segments.size() ? ph->segments[i] : glm::mat4(1);
        return vec3(*frame * segment * glm::vec4(m.pos, 1));
    }
    return std::nullopt;
}

const physics::EngagementSet* World::uberEngagement(int32_t uid, size_t section, bool initial) {
    const auto* o = script_.find(uid);
    const auto rt = uberRuntime_.find(uid);
    if (!o || rt == uberRuntime_.end() || section >= rt->second.sections.size()) return nullptr;
    const auto& s = rt->second.sections[section];
    const auto drm = objectDrms_.find(o->name);
    const int32_t offset = initial ? uberData_.at(uid)->sections.at(section).engagement : s.engagement;
    if (s.removed || offset < 0 || drm == objectDrms_.end() || !drm->second) return nullptr;
    auto it = uberEngagements_.find({o->name, offset});
    if (it == uberEngagements_.end())
        it = uberEngagements_.emplace(std::pair{o->name, offset}, physics::loadEngagementSet(*drm->second, uint32_t(offset))).first;
    return it->second ? &*it->second : nullptr;
}

// 0x6D4890 UberObjectSection_TriggerInsertRemove (UberObjectSection_TR8 messages 0x165 / 0x186, 0x6D5AC0 UberObjectSection_TR8_HandleMessage): an idle section in a state starts its first
// transition out of it with trigger 20 (insert) / 21 (removal) and parameter 5, or 22 / 23 (any portable). [I] The
// transition's condition check (0x4D0E10 UberTransition_CheckCondition) is not run.
bool World::uberInsert(int32_t uid, size_t section, bool inserted) {
    const auto rt = uberRuntime_.find(uid);
    const auto data = uberData_.find(uid);
    if (rt == uberRuntime_.end() || data == uberData_.end() || !data->second || section >= rt->second.sections.size()) return false;
    const auto& s = rt->second.sections[section];
    const auto& sec = data->second->sections[section];
    if (s.removed || s.transition >= 0 || s.state < 0 || size_t(s.state) >= sec.stateOut.size()) return false;
    for (const uint32_t ti : sec.stateOut[size_t(s.state)]) {
        const auto& t = sec.transitions[ti];
        if ((t.trigger == (inserted ? 20u : 21u) && t.param == 5) || t.trigger == (inserted ? 22u : 23u)) {
            uberBegin(uid, section, ti);
            return true;
        }
    }
    return false;
}

// Carrying a portable, interact inserts it (tru.exe: her chart's action 0x4D, 0x716F30 Player_HandleAnimEvent, posts INSTANCE message 0x165
// with her engaged object to the portable she holds) into the receptacle she engages (World::engaged): a kind-5 record
// naming the portable's object among its `needs` (0x6F3C60 Engagement_TestRecord / 0x6F3BB0 Player_FindCarriedObject; l5 lever 7189 needs ar_pt_pole_a, l4 keyhole
// 6501 ca_pt_key_xibalba_exit, the l4 seal one key per segment 11-14), of an object whose anim graph takes the insert
// stimulus from its state, or of an uber receptacle's section (no anim graph: the shiva arms, calendars, empty throne,
// valgrind cog wheels, statue arms, gem holes; its current set: query 0x53 -> section +0xD4, the record's +0x40, then
// the states' actions 0x1D; its records in the section model's frame). Standing still [I: no insert clip in lara.drm].
bool World::insertHeld(script::Object& held, const Engaged& at, bool fromClip) {
    if ((!fromClip && !carryReady()) || !at.record || at.record->kind != 5) return false;
    const auto* o = script_.find(at.uid);
    if (!o || (at.section < 0 && !script_.graphAccepts(o->uid, formats::kStimulusInsert))) return false;
    // The section may have moved or started a transition during her approach or insert clip. If the
    // 0x165 handler cannot take it, leave the item where it came from rather than consuming it.
    if (at.section >= 0 && !uberInsert(at.uid, size_t(at.section), true)) return false;
    held_ = 0;
    if (script_.graphAccepts(held.uid, formats::kStimulusUnstow))
        script_.portableEvent(held.uid, formats::kStimulusUnstow); // early exit before the clip's 0x51
    attachPortable(held, *o, at.record->segment, at.section);
    return true;
}

// 0x6B5890 Portable_MessageHandler message 0x165: the portable attaches at the receptacle's attach marker (0x6B55D0 Portable_AttachToReceptacleMarker) and posts 0x165 to it:
// an anim-graph receptacle runs its vt 49 and graph stimulus 0x20 (Runtime::insertPortable), an uber section its insert
// transition (uberInsert; 0x6D5AC0 UberObjectSection_TR8_HandleMessage calls no script slot: the uber events reach the script's vt 54).
void World::attachPortable(script::Object& portable, const script::Object& receptacle, int segment, int section) {
    const int32_t uid = portable.uid, rec = receptacle.uid;
    // 0x6B5F84 skips the marker query (0x173) if portable data +0x1A is clear.
    // At 0x4D the two submerged gears retain the preceding tick's hand frame.
    // Their sockets share the root's attach marker, several thousand units away.
    std::optional<glm::mat4> relative;
    if (section >= 0 && player_.state().water >= 0)
        if (const auto* def = portableDef(portable.name); def && !def->snapToReceptacle && def->stateClip(true, 6))
            if (const auto frame = uberSectionFrame(receptacle, size_t(section))) relative = glm::inverse(*frame) * objectFrame(portable);
    portable.loose = false, portable.offset = vec3(0);
    inserted_[uid] = Inserted{rec, -1, section, relative};
    placed_.insert(uid);
    syncedObjects_ = ~size_t(0); // the receptacle leaves its hinge (syncObjects)
    if (section < 0) script_.insertPortable(uid, rec, segment);
    else script_.portableEvent(uid, formats::kStimulusInsert);
}

// Portables placed in a receptacle (Object::placedIn, from the intro: tru.exe 0x6B5890 Portable_MessageHandler message 0x23 -> 0x6A6DC0 Portable_PlaceInReceptacle ->
// message 0x165) insert themselves once both exist: l2_puzzleroom pole 2967 in hole 2969, l2_maproom pole 2665 in
// track 2664, l3_chapel pole 4823 in hole 4824, l4_temple pole 5240 in hole 5233, the gems and keys in their
// portable_key_preinsert holders (l2_norsehub, l2_puzzleroom, l4_ragnarok_room, l4_temple, l7_arctic_sea).
void World::placePortables() {
    for (const auto& o : script_.objects()) {
        if (!o.placedIn || placed_.contains(o.uid) || inserted_.contains(o.uid) || o.uid == held_) continue;
        const auto* rec = script_.find(o.placedIn);
        if (!rec || !script_.graphAccepts(rec->uid, formats::kStimulusInsert)) continue;
        attachPortable(const_cast<script::Object&>(o), *rec, -1);
    }
}

// The remove [O lara.drm chart + tru.exe]: S1390's T2304 enters S1309 when her hands are empty and the engaged object is a
// portable (condition 0x5B4, 0x72C9E0 PSCCF_EngagedObjectPhysicsClass_guess: its physics class 0x32); S1309's property 213 key 8 plays the portable's pattern
// from its table (PortableDef::table: the poles' `hosted_remove`), and the clip's event 0x50 takes it out (below);
// leaving S1309 early takes it out too (action 1404's Exit). No pattern (a portable without a remove clip, or swimming:
// the swim tables have no key 8): at once. [I] She plays it where she stands: ours walks her up to no kind-4 record.
bool World::startRemove(const Engaged& at) {
    if (!at.record || at.section >= 0 || !inserted_.contains(at.uid)) return false;
    const auto* o = script_.find(at.uid);
    const PortableDef* def = o ? portableDef(o->name) : nullptr;
    const auto& st = player_.state();
    const bool swim = st.state == State::SwimTread || st.state == State::SwimSurface || st.state == State::SwimUnder;
    // S629 property 213 key 9: hosted_remove_high, no walk-up. The hands stay
    // at the grip until the clip's 0x50 (0x717A72 posts 0x186), then she carries it.
    const bool high = st.state == State::PoleHang;
    const auto* sc = def ? def->stateClip(swim, high ? 9 : 8) : nullptr;
    const std::string* clip = sc ? def->clip(sc->clip) : nullptr;
    if (!clip) return false;
    if (high) player_.act(*clip, State::Use);
    else if (!player_.use(*clip, st.pos, st.yaw)) return false;
    removing_ = {at, *clip, def->frame(sc->clip, 0x50).value_or(-1)};
    return true;
}

// Empty-handed (Idle), interact while she engages an inserted portable's pick-up record (kind 4) takes it out (tru.exe:
// her remove clip's event 0x50 posts INSTANCE message 0x186 to her engaged portable; 0x6B5890 Portable_MessageHandler posts 0x186 to its receptacle
// and is carried, as a pick-up): Runtime::removePortable runs the receptacle's vt 49 and graph stimulus 0x40; an uber
// section its removal transition (uberInsert; none of the six uber receptacles has one [O data]).
// l2_puzzleroom hole 2969's removal (state 0) starts the elevator: vt 20(0) -> 2960 vt 54, 2961 vt 62.
bool World::removeInserted(const Engaged& at) {
    if (!at.record || (at.record->kind != 4 && at.record->kind != 5) || at.section >= 0) return false;
    const auto it = inserted_.find(at.uid);
    auto* o = it == inserted_.end() ? nullptr : const_cast<script::Object*>(script_.find(at.uid));
    if (!o || !removablePortable(script_, o->uid)) return false;
    const int32_t uid = o->uid, rec = it->second.receptacle, section = it->second.section;
    if (section >= 0 && !uberInsert(rec, size_t(section), false)) return false;
    if (it->second.markup >= 0 && size_t(it->second.markup) < col_.markup.size()) col_.markup[size_t(it->second.markup)].type = 0; // "none"
    inserted_.erase(it);
    slides_.erase(rec);
    o->body = glm::mat4(1);
    held_ = uid;
    if (section >= 0) script_.portableEvent(uid, formats::kStimulusRemove);
    else script_.removePortable(uid, rec, at.record->segment);
    return true;
}

// An inserted portable takes its receptacle's attach marker frame (0x6B55D0 Portable_AttachToReceptacleMarker: receptacle instance frame x marker, the
// portable's origin on the marker; Wine l5_valaskjalf_entryb: pole 7190 at lever 7189 + (0, 30.86, 1169.3..1170.0), the
// lever's rotation; [O] the level data's placed pairs: l2
// pole 2967 lies at hole 2969's marker, 713.8 up, within 7 units, the gems and keys at their holders' markers within
// 80). The poles' models run along their own X (sa_*) or Z (ma_*, ca_*, the markers turned 90 degrees about Y): they
// stick out of the hole, horizontal poles (markup type 6) Lara hangs and swings on.
void World::poseInserted(bool markupOnly) {
    for (auto& [uid, in] : inserted_) {
        auto* pole = const_cast<script::Object*>(script_.find(uid)); // World owns object motion
        const auto* rec = script_.find(in.receptacle);
        const auto* pp = pole ? objectPhysics(pole->name) : nullptr;
        if (!pp || !rec) continue; // streamed out: kept
        const auto frame = attachFrame(*rec, in.section, in.relative);
        if (!frame) continue;
        if (!markupOnly) {
            pole->offset = vec3(0), pole->loose = false;
            script_.setBody(pole->uid, glm::inverse(introModel(*pole)) * *frame);
        }
        const vec3 ext = pp->boxMax - pp->boxMin;
        const int axis = ext.x >= ext.y && ext.x >= ext.z ? 0 : ext.y >= ext.z ? 1 : 2;
        if (ext[axis] < 3 * ext[(axis + 1) % 3] || ext[axis] < 3 * ext[(axis + 2) % 3]) continue; // not a pole
        vec3 a = (pp->boxMin + pp->boxMax) * 0.5f, b = a;
        a[axis] = pp->boxMin[axis], b[axis] = pp->boxMax[axis];
        collision::Markup m;
        m.type = 6; // horizpole (MUD 0x2000000): Lara hangs and swings on it (Player::pole)
        m.points = {vec3(*frame * glm::vec4(a, 1)), vec3(*frame * glm::vec4(b, 1))};
        if (in.markup < 0 || size_t(in.markup) >= col_.markup.size()) in.markup = int(col_.markup.size()), col_.markup.push_back(m);
        else col_.markup[size_t(in.markup)].type = m.type, col_.markup[size_t(in.markup)].points = m.points, col_.markup[size_t(in.markup)].mud = m.mud;
    }
}

// tru.exe adds the markup items of an instance's current model as markup boxes it owns (0x5D0610 Instance_AddModelMarkupItems -> 0x5CE4F0 MarkupManager_AddMarkupBoxes: box +0x0C owner =
// the instance, +0x20 = the item, flags from the type; instance +0x2D8 markupBoxes lists them) for every instance whose model has
// any (callers: instance creation 0x5D07E0 INSTANCE_CreateInstance, model changes 0x5BA480 INSTANCE_InitModelBirthEffects / 0x5BA650 INSTANCE_InitAfterModelChange, uber sections 0x4D78D0 UberObjectSection::UberObjectSection), and a box sits
// in the frame of its owner's segment item +0x30 (0x5C41A0 MarkupBox_UpdatePlacement: instance +0x90 segmentMatrices + 0x40 x segment, the segment's world matrix;
// item points are in that segment's space), so it follows whatever moves the segment: a joint, a clip, a spline, a
// push. No unit markup is tied to an instance (unit item +0x4A, the box's "introID", is 0 in every unit) [O data].
// ca_pu_block_a (l4_ballcourt 6504): one ledgegrab loop round its top (+-189.6, 410.8 up, counter-clockwise from above,
// so the hang side is outside): Lara hurdles onto the block and hangs from its edges like any ledge.
// Ours: per scripted object the items of its model 0 [I: the model it is born with; `instance` model switches are not
// followed] and, for an uber object, of every section's current model (state action 1), each placed by its segment
// under the pose that draws and collides it (script pose: body, push offset, clip palette; a section: its joint and
// clip). Items are keyed (uid, model x 100 + item) -- model 0's by their index, as saves made before name them.
// Portables add none (an inserted pole: poseInserted), class-30 breakables add their pieces' (tickBreakableMarkup).
void World::tickObjectMarkup(float dt) {
    std::set<std::pair<int32_t, int>> seen;
    const auto place = [&](const script::Object& o, const physics::ObjectPhysics& p, int model, const glm::mat4& base,
                           const std::vector<glm::mat4>* palette) {
        for (int k = 0; k < int(p.markup.size()) && k < 100; ++k) {
            const int item = size_t(k) < p.markupSegment.size() ? p.markupSegment[size_t(k)] : 0;
            const size_t seg = size_t(std::clamp<int>(item, 0, std::max<int>(0, int(p.segments.size()) - 1)));
            glm::mat4 frame = base;
            if (palette && !palette->empty()) frame = frame * (*palette)[std::min(seg, palette->size() - 1)];
            if (seg < p.segments.size()) frame = frame * p.segments[seg];
            collision::Markup m = p.markup[size_t(k)];
            for (vec3& q : m.points) q = vec3(frame * glm::vec4(q, 1));
            m.centre = vec3(frame * glm::vec4(m.centre, 1)); // its extents stay in the segment's axes [I]
            if (o.hidden || o.dead) m.type = 0; // "none"
            const std::pair<int32_t, int> key{o.uid, model * 100 + k};
            seen.insert(key);
            objectMarkupFrame_[key] = frame;
            auto [it, added] = objectMarkup_.try_emplace(key, int(col_.markup.size()));
            if (added) col_.markup.push_back(std::move(m));
            else {
                auto& old = col_.markup[size_t(it->second)];
                // Each point's velocity over this tick (tru.exe 0x6EC930 Markup_GetOwnerPointVelocity -> 0x5D75B0 Instance_GetSegmentPointVelocity: the point under the segment's
                // last and current world matrix, per frame); a placement without a tick (load, rebuild) has none.
                old.velocity.clear();
                if (dt > 0 && old.points.size() == m.points.size())
                    for (size_t i = 0; i < m.points.size(); ++i) old.velocity.push_back((m.points[i] - old.points[i]) / dt);
                old.points = std::move(m.points), old.type = m.type, old.centre = m.centre;
            }
        }
    };
    for (const auto& o : script_.objects()) {
        if (o.kind == script::Kind::Volume || o.kind == script::Kind::Plane) continue; // triggers: no model
        const auto* p = objectPhysics(o.name);
        if (!p || p->physClass == 50 || p->physClass == kClassBreakable) continue;
        const auto rt = uberRuntime_.find(o.uid);
        const auto data = uberData_.find(o.uid);
        const bool uber = rt != uberRuntime_.end() && data != uberData_.end() && data->second;
        if (uber && rt->second.intangible) continue;
        const glm::mat4 intro = introModel(o);
        size_t main = 0;
        bool mainGone = false;
        if (uber) {
            main = data->second->sections.size();
            for (size_t k = 0; k < data->second->sections.size(); ++k)
                if (data->second->sections[k].model == 0) { main = k; break; }
            mainGone = main < rt->second.sections.size() && rt->second.sections[main].removed;
            for (size_t k = 0; k < data->second->sections.size() && k < rt->second.sections.size(); ++k) {
                const int32_t model = uberSectionModel(o.uid, int32_t(k));
                if (k == main || model <= 0) continue; // the object's own mesh: below
                const auto* sp = modelPhysics(o, uint32_t(model));
                if (!sp || sp->markup.empty()) continue;
                bool removed = false;
                const glm::mat4 body = uberSectionBody(o.uid, int32_t(k), &removed).value_or(glm::mat4(1));
                if (removed) continue;
                const auto palette = uberSectionPose(o.uid, int32_t(k));
                place(o, *sp, model, intro * body, palette ? &*palette : nullptr);
            }
        }
        if (p->markup.empty() || mainGone) continue;
        // A model with no solid primitives has no entry in poseColliders to publish its joint motion.
        // Its markup still rides the owner segment (0x5C41A0), e.g. l5_valgrind's counter-rotating pole rings.
        if (uber && !rt->second.joints.empty() && std::ranges::none_of(p->prims, [](const auto& prim) { return prim.solid(); }))
            if (const auto joint = uberJointPose(o.uid)) script_.setBody(o.uid, glm::inverse(intro) * *joint * intro);
        const auto palette = script_.pose(o);
        place(o, *p, 0, intro, palette ? &*palette : nullptr);
    }
    const int held = player_.attachedMarkup();
    for (const auto& [key, index] : objectMarkup_) { // gone (streamed out, intangible, another model); breakable pieces' items: below
        if (key.second >= 1000 || size_t(index) >= col_.markup.size()) continue;
        if (!seen.contains(key)) col_.markup[size_t(index)].type = 0;
        if (index == held && col_.markup[size_t(index)].type == 0) player_.letGo(); // what she held is gone: she falls (as off a broken breakable)
    }
    tickBreakableMarkup();
}

std::optional<glm::mat4> World::objectMarkupFrame(int index) const {
    for (const auto& [key, i] : objectMarkup_)
        if (i == index) {
            const auto f = objectMarkupFrame_.find(key);
            return f == objectMarkupFrame_.end() ? std::nullopt : std::optional<glm::mat4>(f->second);
        }
    return std::nullopt;
}

// One physics step on the fixed tick (Jolt, src/physics): rigid-body doors and levers on their hinges, the uber
// objects' joints and links, and loose rigid bodies (Object::loose: grapple-pulled weights, set-down portables) falling,
// tumbling and stacking on the resident units' terrain and the object collision (plates, blocks, doors). Then the
// range watches read the new joint positions. tru.exe: Havok steps every physical object together.
void World::stepPhysics(float dt) {
    for (const auto& c : colliders_) // lever use drives its hinge; a raised door limit drives the door to it [I]
        if (c.hinge >= 0) {
            const auto* o = script_.find(c.uid);
            auto& hinge = physics_.hinges[c.hinge];
            const auto rt = uberRuntime_.find(c.uid);
            const bool uberOpen = rt != uberRuntime_.end() && rt->second.commanded;
            if (uberOpen)
                hinge.target = kDoorOpen;
            else if (const auto pull = hingePull_.find(c.uid); pull != hingePull_.end())
                hinge.target = pull->second.first, hinge.maxSpeed = pull->second.second;
            else if (o && pulledHinge(*o))
                hinge.target.reset(); // no motor in its record: gravity and its limits only
            else if (o && o->kind == script::Kind::Door && o->state != 2 && hinge.hi > glm::radians(2.01f))
                hinge.target = hinge.hi;
            else
                hinge.target = o && o->state == 2 ? (o->kind == script::Kind::Switch ? kDoorOpen * 0.5f : kDoorOpen) : 0.0f;
        }
    std::vector<std::pair<uint64_t, physics::Joint1*>> joints;
    std::vector<physics::Scene::Loose> loose;
    std::set<int32_t> looseIds;
    std::vector<physics::Scene::JointLink> links;
    std::vector<physics::Scene::Suspension> swings;
    std::set<std::pair<int32_t, int>> panSections;
    const auto key = [](int32_t uid, int32_t index) { return uint64_t(uint32_t(uid)) << 32 | uint32_t(index); };
    for (auto& [uid, rt] : uberRuntime_) {
        // Keep the authored state for re-entry, but the bodies of a unit no longer loaded do not belong in
        // this scene. Otherwise SaveState records joints a fresh load of the same units cannot reconstruct.
        const auto* object = script_.find(uid);
        if (!object) continue;
        const auto data = uberData_.find(uid);
        if (data == uberData_.end() || !data->second) continue;
        syncGrappleLoads(*object, rt, *data->second);
        for (auto& [index, j] : rt.joints) {
            joints.push_back({key(uid, index), &j});
            // Replacing the object's kinematic proxies removes both leaves of a linked sliding door.
            // Give each slider its own section's collision, not just the one using model 0.
            if (j.counterweighted && !object->loose) {
                const auto main = uberModelJoint(uid);
                if (main < 0) continue;
                const auto section = data->second->joints[index].bodyB;
                const auto* body = index == main ? objectPhysics(object->name) : uberSectionPhysics(*object, section);
                if (!body || std::ranges::none_of(body->prims, &physics::Prim::solid)) continue;
                loose.push_back({index == main ? uid : sectionId(uid, section), body, introModel(*object), key(uid, index)});
                looseIds.insert(uid);
            }
        }
        for (auto& [index, pan] : rt.swings) {
            const auto& j = data->second->joints[size_t(index)];
            if (const int32_t on = uberSectionJoint(uid, j.bodyA); on >= 0) {
                swings.push_back({key(uid, index), key(uid, on), &pan});
                panSections.emplace(uid, j.bodyB);
            }
        }
        for (const auto& [l, offset] : rt.links) {
            if (!offset) continue;
            const auto& lk = data->second->joints[size_t(l)];
            const auto a = rt.joints.find(lk.link1), b = rt.joints.find(lk.link2);
            if (a == rt.joints.end() || b == rt.joints.end()) continue;
            links.push_back({key(uid, lk.link1), key(uid, lk.link2), linkRatio(lk, a->second, b->second), *offset});
        }
    }
    // Pressure plates (Runtime::Object::Joint, docs/formats/PHYSICS.md "Pressure plates"): a Jolt body with the plate's
    // collision on a prismatic joint along its model Z, limited to [lowest range, 0], its motor lifting it at 120 units/s
    // with the force to hold its own weight plus kHold [I]. Weight on it presses it down: loose bodies by their contacts,
    // Lara (her ragdoll record's 55 kg [O], lara ObjectBase +0x7C +4), push blocks and inserted portables (their
    // primitives' mass; tru.exe ties an inserted portable to its receptacle, 0x6B6440 RigidObject_CreatePhysics, so its weight bears on it: the
    // l4_traprooms empty thrones, plates under their scepter weight) where a ray under them meets it. A new plate starts
    // at its saved position; afterwards x and v are Jolt's (plates_).
    constexpr float kHold = 20.0f, kPlateMass = 50.0f, kLaraMass = 55.0f; // kg; a plate without primitive mass [I]
    std::map<int32_t, physics::Joint1> plates;
    std::map<int32_t, std::vector<collision::Dynamic>> jointMeshes;
    std::vector<physics::Scene::Plate> jointBodies;
    for (const auto& o : script_.objects()) {
        if (!o.joint) continue;
        // A watched motor hinge needs the same contacts as a plate: the rough block
        // arrests the teeth until it clears the gear. The angular watch, not the pull,
        // starts the machinery. Keep the teeth solid after the watch removes itself.
        const bool hinge = !o.joint->prismatic;
        if (hinge ? !rigidJoints_.contains(o.uid) : o.joint->ranges.empty()) continue;
        const auto* p = objectPhysics(o.name);
        if (hinge && (!p || !drivenHinge(o, *p))) continue;
        std::vector<collision::Dynamic> meshes;
        for (size_t i = 0; i < colliders_.size(); ++i)
            if (colliders_[i].uid == o.uid) meshes.push_back({o.uid, col_.dynamics[i].shape, colliders_[i].intro * colliders_[i].frame});
        if (meshes.empty()) continue;
        if (hinge) {
            jointMeshes[o.uid] = std::move(meshes);
            continue;
        }
        auto mp = p ? physics::massProps(*p) : physics::MassProps{};
        if (mp.mass <= 0) mp.mass = kPlateMass, mp.com = vec3(0);
        const glm::mat4 intro = introModel(o);
        physics::Joint1 j;
        j.mass = mp.mass, j.axis = glm::normalize(vec3(intro[2])), j.pivot = vec3(intro[3]), j.arm = glm::mat3(intro) * mp.com;
        j.limited = true, j.hi = 0;
        for (const auto& r : o.joint->ranges) j.lo = std::min(j.lo, r.lo);
        j.motor = true, j.speed = 120.0f / 30.0f, j.force = (mp.mass + kHold) * physics::kJointGravity * 0.5f; // per 1/60 s step
        // [O] The rigid body's own joint record (physical data +0x2C jointRecord: limit +4 / +8, motor speed +0x1C per second and
        // bound +0x20, on = +0x34 bit 3; tru.exe 0x6B6440 RigidObject_CreatePhysics), in the uber joints' units (PHYSICS.md "Havok -> Jolt").
        // ms_rb_press_plate / ms_rb_grooved_press_plate: limit -50..0, motor +40 / s bound 400, body 100 kg: the motor
        // carries 400 / (5.72443 / 2) = 139.7 kg, the plate and 39.7 kg more. One ms_pt_weight_c (30 kg) does not press
        // it, two (60) do, Lara (55) does, the snake head (400) does.
        if (p && p->jointMotor.on && p->jointLimit && p->jointLimitOn && p->jointLimit->lo < p->jointLimit->hi) {
            j.lo = p->jointLimit->lo, j.hi = p->jointLimit->hi;
            j.speed = p->jointMotor.speed / 30.0f, j.force = p->jointMotor.bound;
        }
        if (const auto old = plates_.find(o.uid); old != plates_.end()) j.x = old->second.x, j.v = old->second.v;
        else j.x = o.joint->position;
        plates[o.uid] = j;
        jointMeshes[o.uid] = std::move(meshes);
    }
    plates_ = std::move(plates);
    for (const auto& [uid, meshes] : jointMeshes) jointBodies.push_back({key(uid, plates_.contains(uid) ? -2 : -3), meshes});
    // Lara's weight on a plate: her object's collision primitives' mass (lara: five primitives, 500 kg [O data; I that
    // her character body bears on plates with it]); without the object data her ragdoll's 55 kg.
    float laraWeight = kLaraMass;
    if (const auto* lp = objectPhysics("lara"))
        if (const float m = physics::massProps(*lp).mass; m > 0) laraWeight = m;
    // [I] A hanging pan carries her character mass, like the opposing pole below. The 500 kg plate
    // load overpowers both authored motors while the arm is still turning, losing the return event.
    std::vector<physics::Scene::Weight> weights{{player_.state().pos, laraWeight, 0, kLaraMass}};
    // Attached markup sends a downward load at the contact point to its owner (0x6EC510 -> 0x5D37C0,
    // message 0x2B -> 0x4D5560). A pole can drive a hinge without a swinging pan: the serpent's joint
    // crossing -5 degrees closes its valve (0x4D5A50, trigger 14). Use the same proxy mass as on a scale [I].
    // A targeted leap names its destination before the catch; it cannot load the pole yet.
    if (const auto& s = player_.state(); (s.state == State::PoleHang || s.state == State::Perch || s.state == State::Hang) && size_t(s.ledge) < col_.markup.size()) {
        const auto& m = col_.markup[size_t(s.ledge)];
        const bool hanging = s.state == State::Hang;
        if ((hanging ? m.type == 1 : m.type == 4 || m.type == 6) && s.ledgeSeg >= 0 && size_t(s.ledgeSeg + 1) < m.points.size()) {
            for (const auto& [item, index] : objectMarkup_) {
                if (index != s.ledge) continue;
                const auto rt = uberRuntime_.find(item.first);
                if (rt == uberRuntime_.end() || rt->second.joints.empty()) break;
                const vec3 a = m.points[size_t(s.ledgeSeg)], d = m.points[size_t(s.ledgeSeg + 1)] - a;
                const float l = glm::length(d);
                if (l < 1e-3f) break;
                for (int k = 0; k < int(rt->second.sections.size()); ++k) {
                    if (uberSectionModel(item.first, k) != item.second / 100) continue;
                    const int32_t j = uberSectionJoint(item.first, k);
                    if (j < 0) break;
                    const auto& joint = rt->second.joints.at(j);
                    if (hanging || (rt->second.swings.empty() && !joint.hinge)) {
                        // 0x6EC510 loads the attachment owner. On a fixed pole
                        // the frame can watch the slider carrying the grip.
                        if (joint.hinge || !joint.limited || !joint.motor || joint.force <= 0 || joint.speed * joint.axis.z <= 0 ||
                            std::ranges::none_of(rt->second.watches, [&](const UberWatch& w) { return w.joint == j && (!hanging || w.section == k); }))
                            break;
                    }
                    weights.front() = {a + d * std::clamp(s.ledgeT / l, 0.0f, 1.0f), kLaraMass, key(item.first, j)};
                    break;
                }
                break;
            }
        }
    }
    // 0x69964B pins the anchor to the hit body; 0x72EA56 -> 0x6A48B0 adds the
    // 55 kg rope body on entering free swing. Our ring hinge rides its carrier
    // kinematically, so pass that suspended load on to the carrier's hinge [I].
    // The serpent's chin ring rides the lower jaw, geared to the valve hinge.
    if (const auto& s = player_.state(); s.state == State::GrappleSwing && s.grappleKind == GrappleKind::Mounted &&
        !s.ropeBends && !s.clip.starts_with("combat_jumpf") && s.clip != "grapple_rappel_free_jumpon") {
        const int32_t uid = s.grappleUid;
        const auto* data = uberDefinition(uid);
        if (const auto target = grappleTargetNow(uid, true); data && target) {
            const auto& rt = uberRuntime_.at(uid);
            for (const auto& [index, joint] : rt.joints) {
                const auto& ring = data->joints[size_t(index)];
                if (!joint.hinge || ring.bodyA < 0 || rt.sections[size_t(ring.bodyB)].removed ||
                    uberSectionModel(uid, ring.bodyB) != target->model) continue;
                const int32_t carrier = uberSectionJoint(uid, ring.bodyA);
                if (const auto* hinge = uberJoint(uid, carrier); hinge && hinge->hinge)
                    weights.front() = {s.grappleAnchor, kLaraMass, key(uid, carrier)};
                break;
            }
        }
    }
    // ... and at the receptacle's attach marker, riding its plate (an inserted portable has no collider; an uber plate's
    // body is not posed by its plate joint, so the plate's travel replaces whatever the body holds).
    for (const auto& [uid, in] : inserted_) {
        const auto* b = script_.find(uid);
        const auto* rec = script_.find(in.receptacle);
        const auto* p = b ? objectPhysics(b->name) : nullptr;
        // 0x6C22A0 -> 0x6B6440: the portable is the moving body; the receptacle supplies the fixed
        // marker. Its motor carries the unloaded pole. Only a catch on this grip adds Lara's weight.
        const auto* rp = rec && in.section < 0 ? objectPhysics(rec->name) : nullptr;
        if (p && rp && rp->physClass == 6 && size_t(rp->attachMarker) < rp->markers.size() &&
            rp->jointLimitOn && rp->jointLimit && rp->jointLimit->lo < rp->jointLimit->hi) {
            auto [it, fresh] = slides_.try_emplace(rec->uid);
            auto& j = it->second;
            const auto& marker = rp->markers[size_t(rp->attachMarker)];
            const auto frame = glm::translate(glm::mat4(1), rec->offset) * introModel(*rec) * markerMatrix(marker.pos, marker.rot);
            j.pivot = vec3(frame[3]);
            if (!j.insertedSlider) {
                const auto mp = physics::massProps(*p);
                j.insertedSlider = true;
                j.mass = mp.mass, j.arm = glm::mat3(frame) * mp.com, j.axis = glm::normalize(vec3(frame[2]));
                j.limited = true, j.lo = rp->jointLimit->lo, j.hi = rp->jointLimit->hi;
                j.motor = rp->jointMotor.on, j.speed = rp->jointMotor.speed / 30.0f, j.force = rp->jointMotor.bound;
                // Start at unloaded rest [I], before sampling any initially-inside range watches.
                // A pre-slider save can put the pole entirely outside its authored travel.
                if (fresh || j.x < j.lo || j.x > j.hi) {
                    j.x = j.motor && j.speed > 0 ? j.hi : j.lo;
                    j.v = 0;
                }
                script_.setBody(rec->uid, glm::mat4(1)); // older saves moved the track itself
            }
            const auto id = key(rec->uid, -1);
            joints.push_back({id, &j});
            if (const auto& s = player_.state(); s.state == State::PoleHang && in.markup >= 0 && s.ledge == in.markup)
                weights.front() = {s.pos, kLaraMass, id};
            continue;
        }
        const auto frame = rec ? attachFrame(*rec, in.section, in.relative) : std::nullopt;
        const float mass = p ? physics::massProps(*p).mass : 0.0f;
        if (!frame || mass <= 0) continue;
        vec3 at((*frame)[3]);
        if (const auto plate = plates_.find(in.receptacle); plate != plates_.end())
            at += plate->second.axis * std::clamp(plate->second.x, plate->second.lo, 0.0f) - glm::mat3(introModel(*rec)) * vec3(rec->body[3]);
        weights.push_back({at, mass});
    }
    // The parked bike has left the vehicle solver, but still bears on the floor.
    // Split the chassis mass across its two tyre contacts [I], as in settleBike.
    if (!plates_.empty() && anims_.bike.body) {
        for (const auto& [uid, bike] : bikes_) {
            if (bike.phase != BikePhase::Parked) continue;
            const auto model = bikeMatrix(uid, 1);
            if (!model) continue;
            float mass = 0;
            for (const auto& prim : anims_.bike.body->prims) mass += prim.mass;
            for (float y : {anims_.bike.frontAxle.y, anims_.bike.rearAxle.y})
                weights.push_back({vec3(*model * glm::vec4(0, y, 0, 1)), 0.5f * mass});
        }
    }
    physics_.setPlates(jointBodies, weights);
    for (auto& [uid, j] : plates_) joints.push_back({key(uid, -2), &j}); // by uid: a fixed constraint order
    for (auto& [uid, axes] : rigidJoints_)
        if (script_.find(uid) && !multibodyFixed_.contains(uid))
            for (auto& [k, j] : axes) joints.push_back({key(uid, -3 - k), &j});
    // Lara on the rope of a grapple handle (an anchor, not a pull target): the rope pulls its swivelling section toward
    // her by her weight, so the handle hanging at its limit under gravity (tru.exe under Wine: l2 handles 49-52 degrees
    // down at rest) turns to the rope within its limits. [I] the force (her 55 kg along the rope's first segment, at
    // the section's centre of mass) and the damping; tru.exe's Havok rope constraint is not decoded.
    if (const auto& s = player_.state(); s.grappleContact() && s.grappleKind != GrappleKind::Mounted)
        if (const auto rt = uberRuntime_.find(s.grappleUid); rt != uberRuntime_.end()) {
            const vec3 toward = s.ropeBends ? s.ropeBend[0] : s.pos + vec3(0, 0, 400.0f); // the hand, as Grapple.cpp kHandZ
            const vec3 rope = toward - s.grappleAnchor;
            const float frames = dt * 30.0f;
            if (glm::length(rope) > 1.0f)
                for (auto& [index, j] : rt->second.joints) {
                    const vec3 f = glm::normalize(rope) * (kLaraMass * physics::kJointGravity); // mass * units / frame^2
                    float velocity = j.v;
                    if (j.hinge && j.inertia > 0) {
                        const vec3 arm = glm::angleAxis(j.x, j.axis) * j.arm;
                        velocity += glm::dot(glm::cross(arm, f), j.axis) / j.inertia * frames;
                    } else if (!j.hinge && j.mass > 0) {
                        velocity += glm::dot(f, j.axis) / j.mass * frames;
                    }
                    j.velocityDelta += velocity * std::exp(-6.0f * dt) - j.v;
                }
        }
    physics_.setJoints(std::move(joints), std::move(links), std::move(swings));
    std::vector<std::pair<uint64_t, physics::Joint3*>> joints3; // the Thor pillars: bodies with their collision
    std::set<int32_t> heavyIds;
    for (auto& [uid, rt] : uberRuntime_) {
        if (!script_.find(uid)) continue;
        for (auto& [index, j] : rt.joints3) joints3.push_back({key(uid, index), &j}), heavyIds.insert(uid);
    }
    physics_.setJoints3(std::move(joints3));
    // Floating objects (tru.exe 0x6AD070 WaterVolume_UpdateContents): a primitive with a buoyancy percent (Prim::buoyancy) inside a volume with
    // waves enables its body (0x4D8FD0 PhysBody_ClearFixed clears the body's fixed bit), which floats from then on: ms_uo_yacht's section
    // instance leaves the intro frame (l1_seatop, l2_cliffclimb; Wine: it heaves 250..330 units, rolls and pitches 2..4
    // degrees, Lara riding its deck). Ours: an object whose body nothing else moves (no joint, hinge, clip, spline or
    // anchor; an uber object's model-0 section without a joint or clip) turns loose. So does such an object standing on
    // a loose body [I]: l1_seatop's air tank 999 on the yacht's stern rides the deck in tru.exe (Wine: its section stays
    // at (1877, 314) in the yacht's frame for minutes); a static tank there held the hull and turned it 35 degrees.
    const auto wavy = [](const collision::Markup& m) {
        return m.type == 10 && m.points.size() >= 13 && std::ranges::any_of(m.points.begin() + 9, m.points.begin() + 13, [](const vec3& h) { return h.x != 0; });
    };
    for (const auto& o : dt > 0 && std::ranges::any_of(col_.markup, wavy) ? script_.objects() : std::span<const script::Object>{}) {
        if (o.loose || o.hidden || o.dead || o.joint || o.spline || o.clips || script_.anchor(o.uid) || o.uid == held_) continue;
        const physics::ObjectPhysics* phys = objectPhysics(o.name);
        if (!phys || phys->prims.empty() || !uberData_.contains(o.uid) || !uberData_.at(o.uid)) continue; // [I] uber sections' Havok bodies only
        if (std::ranges::any_of(colliders_, [&](const ObjectCollider& c) { return c.uid == o.uid && c.hinge >= 0; })) continue;
        if (const auto data = uberData_.find(o.uid); data != uberData_.end() && data->second) {
            const auto rt = uberRuntime_.find(o.uid);
            if (rt == uberRuntime_.end() || !rt->second.joints3.empty()) continue;
            const auto& secs = data->second->sections;
            const auto main = std::ranges::find(secs, 0u, &formats::UberSection::model);
            if (main == secs.end()) continue;
            const auto k = size_t(main - secs.begin());
            if (k >= rt->second.sections.size() || rt->second.sections[k].clip >= 0) continue;
            if (std::ranges::any_of(rt->second.joints, [&](const auto& j) { return data->second->joints[size_t(j.first)].bodyB == int32_t(k); })) continue;
        }
        const glm::mat4 model = glm::translate(glm::mat4(1), o.offset) * introModel(o) * o.body;
        const bool afloat = std::ranges::any_of(phys->prims, [&](const physics::Prim& p) {
            if (p.buoyancy <= 0) return false;
            const glm::mat4 seg = size_t(p.segment) < phys->segments.size() ? phys->segments[size_t(p.segment)] : glm::mat4(1);
            const vec3 at = vec3(model * seg * glm::vec4(p.pos, 1));
            return std::ranges::any_of(col_.markup, [&](const collision::Markup& m) { return wavy(m) && insideWater(m, at); });
        });
        const auto under = afloat ? std::nullopt : col_.groundProbe(vec3(model[3]) + vec3(0, 0, 20), 60);
        const auto* base = under && under->dynamic >= 0 ? script_.find(col_.dynamics[size_t(under->dynamic)].id) : nullptr;
        if (afloat || (base && base->loose && base->uid != o.uid))
            const_cast<script::Object&>(o).loose = true, syncedObjects_ = ~size_t(0); // World owns object motion
    }
    // A fixed rigid body the rope bends on (World::ropeSolids_, PlayerState::ropeBendOn) is enabled: tru.exe 0x6B3570 RopeBend_UpdateAndRepin
    // pins the bend body to the touched instance's body (0x4E1260 Joint_BindBodies with its +0x274) anew every frame, and removing the
    // previous joint (0x4E9B00 PhysicsWorld_RemoveJoint) clears the fixed bit 0 of +0x15C flags on both its bodies, as multibody 2 does (0x4D8FD0 PhysBody_ClearFixed)
    // [O decomp]. Under Wine the statue head 5236 stirs (0.2 units, 0.003 rad) as the rope comes onto it. Ours: loose.
    if (const auto& s = player_.state(); s.grappleContact())
        for (size_t k = 0; k < s.ropeBends; ++k)
            if (s.ropeBendOn[k] && std::ranges::any_of(ropeSolids_, [&](const collision::Dynamic& d) { return d.id == s.ropeBendOn[k]; }))
                if (auto* o = const_cast<script::Object*>(script_.find(s.ropeBendOn[k])); o && !o->loose)
                    o->loose = true, syncedObjects_ = ~size_t(0); // World owns object motion
    // A body still riding its rail keeps that joint until action 10 frees it.
    const auto hang = [&](int32_t uid, size_t k) { // the hinge uber section k keeps to a freed section (uberFreeSection)
        physics::Scene::Hang out;
        const auto rt = uberRuntime_.find(uid);
        if (rt == uberRuntime_.end() || k >= rt->second.sections.size()) return out;
        const auto& secs = rt->second.sections;
        if (const int32_t on = secs[k].hangsOn; on >= 0 && size_t(on) < secs.size() && secs[size_t(on)].freed && !secs[size_t(on)].removed)
            out = secs[k].hang, out.on = sectionId(uid, size_t(on));
        return out;
    };
    for (const auto& o : script_.objects()) {
        for (unsigned mask = o.releasedAtoms; mask; mask &= mask - 1) {
            const unsigned k = std::countr_zero(mask);
            const auto* child = modelPhysics(o, k);
            if (!child || !k || k >= child->markers.size()) continue;
            const int32_t id = sectionId(o.uid, k);
            loose.push_back({id, child, introModel(o)});
            looseIds.insert(id);
        }
        if (!o.loose) continue;
        const int32_t rail = uberModelJoint(o.uid);
        if (rail >= 0) {
            loose.push_back({o.uid, objectPhysics(o.name), introModel(o), key(o.uid, rail)});
            looseIds.insert(o.uid);
            continue;
        }
        loose.push_back({o.uid, objectPhysics(o.name), glm::translate(glm::mat4(1), o.offset) * introModel(o) * o.body});
        if (const auto d = uberData_.find(o.uid); d != uberData_.end() && d->second)
            for (size_t k = 0; k < d->second->sections.size(); ++k)
                if (d->second->sections[k].model == 0) {
                    loose.back().hang = hang(o.uid, k);
                    if (loose.back().hang.on) {
                        const auto& bind = uberRuntime_.at(o.uid).sections[k].freedAt;
                        if (bind != glm::mat4(1)) loose.back().model = bind;
                    }
                    loose.back().offRail = leavesRail(*d->second, int32_t(k));
                }
        if (const auto v = melee_.launch.find(o.uid); v != melee_.launch.end()) loose.back().vel = v->second; // thrown / let go
        looseIds.insert(o.uid);
    }
    if (dt > 0) melee_.launch.clear();
    chunkPieces(loose);
    breakableLoose(loose); // broken class-30 objects' pieces (Breakables.cpp)
    for (const auto& [uid, rt] : uberRuntime_) // uber sections their last joint let go of (uberFreeSection)
        for (size_t k = 0; k < rt.sections.size(); ++k)
            if (const auto* o = rt.sections[k].freed && !rt.sections[k].removed ? script_.find(uid) : nullptr)
                if (const auto* sp = uberSectionPhysics(*o, k)) {
                    loose.push_back({sectionId(uid, k), sp, rt.sections[k].freedAt});
                    loose.back().vel = rt.sections[k].freedVel; // read when the body is made
                    loose.back().hang = hang(uid, k);
                    if (const auto d = uberData_.find(uid); d != uberData_.end() && d->second)
                        loose.back().offRail = leavesRail(*d->second, int32_t(k));
                    looseIds.insert(uid);
                }
    physics_.setLoose(loose);
    // The rope's tension while she tugs it, as the weight of kRopeTug kg [I: tru.exe's rope joints (type 6, 0x4E03F0 Joint_InitRope)
    // and her pull's force law are not decoded; fitted to the Wine trial, eight tugs 0.5 s apart from y -12940 after
    // which the statue head tips off its pillar. The head rocks on its pillar edge, so the tug that topples it is
    // chaotic in the tension: 85 .. 90 topple it on the fifth .. seventh tug, 80 after the eighth, 83 not at all, 92 ..
    // 120 by the third / fourth (docs/GAMEPLAY.md "Rope bends on bodies")].
    constexpr float kRopeTug = 87.0f;
    // The rope's pull on its bends that lie on loose bodies (Scene::setRopeBends: tru.exe's bend bodies). While she tugs
    // the rope (Player::ropeTugging: tru.exe's pull state, 0.215 s per Interact press) the rope's tension pulls each
    // such bend along both of its segments, toward the straight rope.
    std::vector<physics::Scene::RopeBend> ropeBends;
    if (const auto& s = player_.state(); s.grappleContact()) {
        const bool tug = player_.ropeTugging();
        for (size_t k = 0; k < s.ropeBends; ++k) {
            if (!s.ropeBendOn[k] || !looseIds.contains(s.ropeBendOn[k])) continue;
            // the bend in the body's model frame: ropeBendLocal is in its first collider's frame (Player::ropeBody); a body
            // turned loose this tick has its colliders from the next one
            const auto c = std::ranges::find(colliders_, s.ropeBendOn[k], &ObjectCollider::uid);
            if (c == colliders_.end()) continue;
            const vec3 at = s.ropeBend[k], prev = k ? s.ropeBend[k - 1] : s.grappleAnchor;
            const vec3 next = k + 1 < s.ropeBends ? s.ropeBend[k + 1] : s.pos + vec3(0, 0, 400.0f); // the hand, as Grapple.cpp kHandZ
            vec3 f(0);
            if (tug)
                for (const vec3 to : {prev, next})
                    if (glm::distance(to, at) > 1.0f) f += glm::normalize(to - at) * (kRopeTug * physics::kJointGravity * 900.0f);
            ropeBends.push_back({s.ropeBendOn[k], at, vec3(c->frame * glm::vec4(s.ropeBendLocal[k], 1)), f});
        }
    }
    physics_.setRopeBends(ropeBends);
    physics_.setLooseDrives(boatDrives()); // the driven yacht's push (Boat.cpp); none unless a wheel was taken
    const auto bikes = dt > 0 ? bikeVehicles() : std::vector<physics::Scene::Vehicle>{};
    // Lara's proxy shoves loose bodies and ragdolls she walks into (by her mass); not while she rides or lies dead, nor
    // while she stands on a loose body: she rides it (tickObjects), and the proxy chasing her across the moving deck
    // pushed the floating yacht (l2_cliffclimb: 690 units and 57 degrees off in 50 s with it, 77 and 11 without it;
    // tru.exe under Wine: 3 units and 2 degrees) [I: tru.exe's proxy does not push what she stands on].
    // The proxy stays there as a sensor then, so a save taken off the deck restores onto it alike.
    const auto ground = col_.groundProbe(player_.state().pos + vec3(0, 0, 20), 60);
    const bool onLoose = ground && ground->dynamic >= 0 && looseIds.contains(col_.dynamics[size_t(ground->dynamic)].id);
    // ... nor at a yacht's wheel, where she is part of the hull.
    const physics::Scene::Character lara{player_.state().pos, player_.tuning().radius, player_.tuning().height, kLaraMass, !onLoose && !helm()};
    const auto syncTerrain = [&] {
        std::vector<physics::Scene::Terrain> terrain;
        terrain.reserve(units_.size());
        for (const auto& u : units_) terrain.push_back({u.data.name, &u.data.col, u.offset, u.data.terrain});
        physics_.setTerrain(terrain);
    };
    syncTerrain();
    // what loose bodies land on: every collider but their own, the plates' and the instance shapes (shortcut: tru.exe's
    // class 3 meets bodies through 0x48D540 Collision_PairFilter_Instance_Body / 0x48D4C0 Collision_ShouldProcessPair_3_3, not ported: l4_pool's artifact 5488 under the debris it is
    // pulled off held the debris back; port with OU-PLY-022).
    std::set<int32_t> instanceIds;
    for (const auto& c : colliders_)
        if (c.instance) instanceIds.insert(c.uid);
    std::vector<collision::Dynamic> solids;
    for (size_t i = 0; i < col_.dynamics.size(); ++i) {
        const auto& d = col_.dynamics[i];
        if (i < colliders_.size() && panSections.contains({d.id, colliders_[i].section})) continue; // already a Jolt body
        if (!looseIds.contains(d.id) && !jointMeshes.contains(d.id) && !heavyIds.contains(d.id) && !instanceIds.contains(d.id)) solids.push_back(d);
    }
    physics_.setColliders(solids);
    const auto syncWater = [&] {
        physicsWater_.clear(); // buoyancy and currents for loose bodies (Scene::setWater, tru.exe 0x6AD070 WaterVolume_UpdateContents)
        for (const auto& m : col_.markup)
            if (m.type == 10 && m.points.size() > kWaterIds)
                physicsWater_.push_back({m.points[2], m.points[3], vec2(m.points[4]), m.points[1].z,
                                         [](const void* u, vec3 p) { return waterFlow(*static_cast<const collision::Markup*>(u), p); }, &m,
                                         [](const void* u, vec2 xy, double t) { return surfaceHeight(*static_cast<const collision::Markup*>(u), xy, t); },
                                         double(ticks_) * kTickSeconds});
        physics_.setWater(physicsWater_);
    };
    syncWater();
    syncRagdolls(false); // a loaded scene's ragdolls exist before its recorded state applies
    // Checkpoints 5486 and 5485 change the rider on their first tick. Applying that change before restoring
    // the saved bodies would also discard unrelated hinges, contacts and constraints.
    physics_.finishRestore(lara);
    if (dt == 0) return;
    physics_.setVehicles(bikes);
    physics_.setCharacter(bikes.empty() && player_.state().state != State::Dead ? &lara : nullptr);
    physics_.step(dt);
    syncRagdolls(true);
    for (const auto& o : script_.objects()) // World owns object motion, as for pulled blocks
        if (const auto m = o.loose ? physics_.loose(o.uid) : std::nullopt) {
            auto& w = const_cast<script::Object&>(o);
            w.offset = vec3((*m)[3]) - o.pos; // the pose's displacement, its rotation in model space (Runtime::pose)
            w.body = glm::mat4(glm::transpose(glm::mat3(introModel(o))) * glm::mat3(*m));
        }
    const auto beforeRide = unitsVersion_;
    readBikes(dt);
    // A portal crossed during the solve can replace both the unit meshes and the water markup.
    // Refresh their borrowed pointers before any more queries (including this tick's rain splashes).
    if (unitsVersion_ != beforeRide) {
        syncTerrain();
        syncWater();
    }
    readBoats();
}

// Dead enemies' ragdolls (physics::Scene::setRagdolls, ai::EnemyState::ragdollPhase): a starting one (1) gets bodies at
// its death pose, moving as the clip last did, with the killing hit's impulse at the hit point: death record +0x4C hitImpulse x 2.5
// along the shot as 0x696A60 ChunkDoll_ApplyHitImpulse applies it to a dying body, [I] 2000 when the record has none (soldiers, cats). Simulating
// ones (2) keep theirs; settled (3), alive or streamed-out enemies have none. `step`: after a physics step each body's
// pose goes back to its enemy, which settles once they sleep (World owns the motion, as for loose bodies).
void World::syncRagdolls(bool step) {
    const PlayerState& lara = player_.state();
    const glm::mat4 laraModel = player_.modelMatrix(lara.pos, lara.yaw, lara.pitch);
    if (step) {
        for (const auto& e : enemies_.all())
            if (e->state().ragdollPhase == 2) {
                if (const auto p = physics_.ragdoll(e->uid())) e->setRagdoll(p->frames, p->asleep);
            } else if (e->state().ragdollPhase == 4 && !e->state().pieces.empty()) {
                std::vector<glm::mat4> pieces;
                for (size_t k = 0; k < e->state().pieces.size(); ++k)
                    if (const auto m = physics_.loose(pieceId(e->uid(), k))) pieces.push_back(*m);
                if (pieces.size() == e->state().pieces.size()) e->setPieces(pieces);
            }
        if (combat_.ragdollPhase == 2)
            if (const auto p = physics_.ragdoll(kLaraRagdoll)) {
                const glm::mat4 toModel = glm::inverse(laraModel);
                for (size_t i = 0; i < p->frames.size() && i < combat_.ragdoll.size(); ++i) combat_.ragdoll[i] = toModel * p->frames[i];
                if (p->asleep) combat_.ragdollPhase = 3;
            }
        return;
    }
    for (const auto& e : enemies_.all())
        if (e->state().ragdollPhase == 4 && e->state().pieces.empty() && e->type().chunks) startChunks(*e);
    const auto& all = enemies_.all();
    std::vector<physics::Scene::Ragdoll> list;
    std::vector<std::vector<glm::mat4>> frames(all.size());
    std::vector<std::vector<vec3>> velocity(all.size());
    for (size_t k = 0; k < all.size(); ++k) {
        const auto& e = *all[k];
        const auto& s = e.state();
        const auto& t = e.type();
        if (!t.ragdoll || (s.ragdollPhase != 1 && s.ragdollPhase != 2)) continue;
        const glm::mat4 model = ai::Enemy::modelMatrix(s.pos, s.yaw, 0, s.tilt);
        for (const glm::mat4& m : s.ragdoll) frames[k].push_back(model * m);
        physics::Scene::Ragdoll r{e.uid(), &*t.ragdoll, t.bind, frames[k], {}, {}, {}};
        if (s.ragdollPhase == 1) {
            const auto now = e.pose(1.0), before = e.pose(0.0);
            for (const auto& b : t.ragdoll->bones)
                velocity[k].push_back(glm::mat3(model) * vec3(now[size_t(b.segment)][3] - before[size_t(b.segment)][3]) / float(kTickSeconds) +
                                      s.knock);
            r.velocity = velocity[k];
            r.hitPoint = s.pos + s.killAt;
            r.impulse = s.killDir * (2.5f * (t.tuning.deathImpulse > 0 ? t.tuning.deathImpulse : 2000.0f));
        }
        list.push_back(r);
    }
    // Lara's (AnimLibrary::ragdoll, CombatState::ragdollPhase): no hit impulse, at rest (the death clip is done).
    std::vector<glm::mat4> laraFrames;
    if (anims_.ragdoll && (combat_.ragdollPhase == 1 || combat_.ragdollPhase == 2) && combat_.ragdoll.size() == anims_.ragdoll->bones.size()) {
        for (const glm::mat4& m : combat_.ragdoll) laraFrames.push_back(laraModel * m);
        list.push_back({kLaraRagdoll, &*anims_.ragdoll, anims_.bind, laraFrames, {}, {}, {}});
        combat_.ragdollPhase = 2;
    }
    physics_.setRagdolls(list);
    for (size_t k = 0; k < all.size(); ++k)
        if (all[k]->state().ragdollPhase == 1 && !frames[k].empty()) all[k]->setRagdoll(frames[k], false);
}

// Thralls broken into chunks (EnemyType::chunks, tru.exe 0x696F90 ChunkDoll_TryStart / 0x696B90 ChunkDoll_CreatePiece / 0x696A60 ChunkDoll_ApplyHitImpulse): when one starts (phase 4,
// no pieces yet; syncRagdolls right after the enemy tick, so a save between ticks holds them) each piece of its chunk
// object appears at mix(segment B, segment A, t) of the body's pose, rotated as slerp(B, A, t) [I: the pairing], its
// model's box centre there (0x696B00 ChunkDoll_GetModelBoxCentre), moving as those segments did over the last tick (0x78DED0 Instance_GetSegmentsMeanVelocity mean velocity;
// 0x78DF80 Instance_GetSegmentAngularVelocity [I] segment B's spin), plus death record +0x4C x 2.5 along the hit (0x696A60 ChunkDoll_ApplyHitImpulse, one impulse per piece; as the
// ragdolls', mass x units/s). Then they are loose bodies like any other (chunkPieces -> Scene::setLoose; World owns
// their pose, syncRagdolls reads it back). [U] piece flags bit 0, the +0x71 mark of the first unflagged piece, how the
// set counter 0xECFC70 g_ChunkDollSetCount drops (ours: live sets among the loaded enemies).
void World::chunkPieces(std::vector<physics::Scene::Loose>& out) {
    for (const auto& e : enemies_.all()) {
        const auto& s = e->state();
        const auto& c = e->type().chunks;
        if (s.ragdollPhase != 4 || !c || s.pieces.size() != c->pieces.size()) continue;
        const glm::mat4 model = ai::Enemy::modelMatrix(s.pos, s.yaw, 0, s.tilt);
        const bool moving = s.pieceVel.size() == 2 * s.pieces.size();
        for (size_t k = 0; k < s.pieces.size(); ++k)
            out.push_back({pieceId(e->uid(), k), &c->models[size_t(c->pieces[k].model)], model * s.pieces[k], 0,
                           moving ? s.pieceVel[2 * k] : vec3(0), moving ? s.pieceVel[2 * k + 1] : vec3(0)});
    }
}

void World::startChunks(ai::Enemy& e) {
    const auto& s = e.state();
    const ai::ChunkDoll& c = *e.type().chunks;
    const glm::mat4 model = ai::Enemy::modelMatrix(s.pos, s.yaw, 0, s.tilt);
    const auto now = e.pose(1.0), before = e.pose(0.0);
    const auto seg = [&](int i) { return size_t(std::clamp(i, 0, int(now.size()) - 1)); };
    std::vector<glm::mat4> world;
    std::vector<vec3> vel;
    for (const ai::ChunkPiece& p : c.pieces) {
        const physics::ObjectPhysics& shape = c.models[size_t(p.model)];
        const glm::mat4 &a = now[seg(p.segA)], &b = now[seg(p.segB)];
        const glm::quat rot = glm::slerp(glm::normalize(glm::quat_cast(glm::mat3(b))), glm::normalize(glm::quat_cast(glm::mat3(a))), p.t);
        glm::mat4 m = glm::mat4_cast(rot);
        m[3] = glm::vec4(glm::mix(vec3(b[3]), vec3(a[3]), p.t), 1);
        world.push_back(model * m * glm::translate(glm::mat4(1), -0.5f * (shape.boxMin + shape.boxMax)));
        const vec3 va = vec3(a[3] - before[seg(p.segA)][3]), vb = vec3(b[3] - before[seg(p.segB)][3]);
        vec3 v = glm::mat3(model) * (0.5f * (va + vb)) / float(kTickSeconds);
        glm::quat spin = glm::normalize(glm::quat_cast(glm::mat3(b)) * glm::inverse(glm::quat_cast(glm::mat3(before[seg(p.segB)]))));
        if (spin.w < 0) spin = -spin;
        if (const float imp = e.type().tuning.deathImpulse; imp > 0) {
            const float mass = physics::massProps(shape).mass;
            v += s.killDir * (2.5f * imp / (mass > 0 ? mass : 666.0f)); // Scene::setLoose's fallback mass
        }
        vel.push_back(v);
        vel.push_back(glm::mat3(model) * (glm::axis(spin) * glm::angle(spin)) / float(kTickSeconds));
    }
    e.setPieces(world, vel);
}

// Script multibody joints (Runtime::Object::Joint) take their position every update and run their range watches
// (Runtime::setJointPosition, 0x4937A0 PhysMultibody_CheckRangeWatches): pressure plates the one the Jolt step left (stepPhysics) within their limits,
// hinge doors their hinge angle in degrees, other joints (l1_baldrs_tomb locks 69 / 70) move at their `multibody` 89
// motor speed.
void World::tickJoints(float dt) {
    poseRigidJoints();
    // Snapshot first. Entering a watch can unlock another body or move the current stop.
    std::vector<std::tuple<int32_t, int32_t, float>> rigid;
    for (const auto& [uid, axes] : rigidJoints_)
        if (const auto* o = script_.find(uid); o && o->joint)
            for (const auto& [k, j] : axes) rigid.emplace_back(uid, k, j.hinge ? glm::degrees(j.x) : j.x);
    for (const auto& [uid, k, x] : rigid) script_.setJointPosition(uid, x, k % 3 + 1, k / 3);
    std::map<int32_t, int> hinges;
    for (const auto& c : colliders_)
        if (c.hinge >= 0) hinges.emplace(c.uid, c.hinge);
    std::vector<std::tuple<int32_t, float, std::optional<glm::mat4>>> update; // setJointPosition may run scripts
    for (const auto& o : script_.objects()) {
        if (!o.joint || rigidJoints_.contains(o.uid)) continue;
        const auto& j = *o.joint;
        float x = j.position;
        std::optional<glm::mat4> body;
        if (const auto slide = slides_.find(o.uid); slide != slides_.end()) {
            auto& joint = slide->second;
            if (!joint.insertedSlider) continue;
            x = std::clamp(joint.x, joint.lo, joint.hi);
            if (x != joint.x) joint.x = x, joint.v = 0;
        } else if (const auto p = plates_.find(o.uid); p != plates_.end()) {
            x = std::clamp(p->second.x, p->second.lo, 0.0f);
            body = glm::translate(glm::mat4(1), vec3(0, 0, x));
        } else if (const auto h = hinges.find(o.uid); h != hinges.end()) {
            x = glm::degrees(physics_.angle(h->second));
        } else if (j.speed != 0) {
            // Within the body's joint limit (ObjectPhysics::jointLimit; a `multibody` 77 limit, kept in radians, wins).
            // [I] a motor reaching its target speed at once (the Havok joint is not simulated).
            const auto* p = objectPhysics(o.name);
            const auto [lo, hi] = scriptJointLimit(o);
            x = std::clamp(x + j.speed * 30.0f * dt, lo, std::max(lo, hi));
            if (const auto jw = jaws_.find(o.uid); jw != jaws_.end() && x < j.position)
                x = closingTravel(*this, colliders_, o, jw->second, x);
            // One prismatic joint marker (kind 2, as the uber joint records' type byte [I]): the body slides along its
            // Z axis (ms_rb_tomb_lock sinks).
            if (p && std::ranges::count(p->markers, 2u, &physics::Marker::kind) == 1) {
                const auto& m = *std::ranges::find(p->markers, 2u, &physics::Marker::kind);
                const glm::mat4 r = glm::rotate(glm::mat4(1), m.rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), m.rot.y, {0, 1, 0}) *
                                    glm::rotate(glm::mat4(1), m.rot.z, {0, 0, 1});
                body = glm::translate(glm::mat4(1), vec3(r[2]) * x);
            }
        }
        if (body || x != j.position || std::ranges::any_of(j.ranges, [&](const auto& r) { return r.inside != (r.lo <= x && x <= r.hi); }))
            update.push_back({o.uid, x, body}); // a body is set every update: a loaded joint shows where it stands
    }
    for (const auto& [uid, x, body] : update) {
        if (body) script_.setBody(uid, *body);
        script_.setJointPosition(uid, x);
    }
}

std::pair<float, float> World::scriptJointLimit(const script::Object& o) {
    const auto* p = objectPhysics(o.name);
    float lo = p && p->jointLimit ? p->jointLimit->lo : -1e30f, hi = p && p->jointLimit ? p->jointLimit->hi : 1e30f;
    if (const auto l = multibodyLo_.find(o.uid); l != multibodyLo_.end()) lo = glm::degrees(l->second);
    if (const auto u = multibodyHi_.find(o.uid); u != multibodyHi_.end()) hi = glm::degrees(u->second);
    if (multibodyLimitOff_.contains(o.uid)) lo = -1e30f, hi = 1e30f; // `multibody` 75: limit off
    return {lo, hi};
}

// tru.exe's joint-sound manager (docs/formats/AUDIO.md §9.16): every frame 0x4F3120 JointSoundManager_CollectContacts makes a contact for each registered
// joint (a record with a sound: uber joints 0x4D8000 Uber_CreateJoint, rigid bodies 0x6B6440 RigidObject_CreatePhysics) whose bodies are both awake (0x4D9000 PhysBody_IsAsleep),
// filled by 0x4F22C0 JointSound_FillContact with the joint's speed (hinge: degrees/s, prismatic: units/s); reaching a limit adds an impact
// (0x4E76A0 PhysicsJoint_UpdateLimits -> 0x4F2E40 JointSound_OnJointImpact). Havok deactivates a body that rests (no contact, no voice); ours: a joint is awake while it
// moves and 0.5 s after (WakeTimer; our joint bodies never sleep in Jolt) [I: Havok's thresholds and timer].
void World::collectJointSounds(float dt) {
    jointSounds_.clear();
    std::set<std::pair<int32_t, int32_t>> live;
    const auto track = [&](int32_t uid, int32_t joint, float x, float v, bool moving, bool limited, float lo, float hi,
                           float tolerance, const std::string& object, cdc::Pointer sound, vec3 at, bool hinge) {
        auto& m = jointMotion_[{uid, joint}];
        live.insert({uid, joint});
        std::optional<float> impact;
        if (limited) {
            if (!m.seen) m.limit.update(x, lo, hi, tolerance, 0.0f); // a joint found resting at a limit is no impact
            else impact = m.limit.update(x, lo, hi, tolerance, m.v);
        }
        const bool awake = m.wake.update(moving, dt);
        m.x = x, m.v = v, m.seen = true;
        if (!awake) return;
        JointSound s{uid, joint, object, sound, at};
        (hinge ? s.angular : s.linear) = v;
        s.impact = impact;
        jointSounds_.push_back(std::move(s));
    };
    for (const auto& [uid, rt] : uberRuntime_) {
        const auto d = uberData_.find(uid);
        const auto* o = script_.find(uid);
        if (d == uberData_.end() || !d->second || !o) continue;
        for (const auto& [index, j] : rt.joints) {
            if (index < 0 || size_t(index) >= d->second->joints.size()) continue;
            const auto& rec = d->second->joints[size_t(index)];
            if (!rec.sound) continue;
            // 0x4F1E10 JointSound_GetPosition: 0 the pivot on body A (the world: fixed), 1 on body B (riding a prismatic joint), 2 between.
            const float along = j.hinge ? 0.0f : j.x * (rec.soundAt == 1 ? 1.0f : rec.soundAt == 2 ? 0.5f : 0.0f);
            const float v = j.hinge ? jointAngularSpeed(j.v) : jointLinearSpeed(j.v);
            // Limits in the coordinate: hinge radians (0.25 degrees), prismatic units (0.5) [I: tolerances].
            // Moving: above 1 unit/s or 1 degree/s [I] (a resting joint's solver jitter is far below).
            track(uid, index, j.x, v, std::abs(v) > 1.0f, j.limited, j.lo, j.hi, j.hinge ? 0.0044f : 0.5f, o->name, *rec.sound,
                  j.pivot + j.axis * along, j.hinge);
        }
    }
    // Class 34 keeps one SoundPlex contact per joint. Monitor each planar axis separately so
    // unlocking a rail cannot count as an impact on the turn stop. Submit just one moving voice
    // with both speed parameters, including when the previous axis has not fallen asleep yet.
    for (const auto& [uid, axes] : rigidJoints_) {
        const auto* o = script_.find(uid);
        const auto* base = o ? objectPhysics(o->name) : nullptr;
        if (!o || !base || o->hidden || o->dead) continue;
        const auto intro = glm::translate(glm::mat4(1), o->offset) * introModel(*o);
        for (const auto& [k, j] : axes) {
            const auto i = size_t(k / 3);
            const auto* p = i == 0 ? base : modelPhysics(*o, uint32_t(i));
            if (!p || !p->jointSound || i >= base->markers.size()) continue;
            const auto& marker = base->markers[i];
            const auto pivot = glm::vec4(marker.pos, 1);
            const vec3 a(intro * (i && marker.link == 0 ? o->body * pivot : pivot));
            const vec3 b(intro * (i ? uberSectionBody(uid, int32_t(i)).value_or(glm::mat4(1)) : o->body) * pivot);
            const vec3 at = p->jointSoundAt == 1 ? b : p->jointSoundAt == 2 ? (a + b) * 0.5f : a;
            const float v = j.hinge ? jointAngularSpeed(j.v) : jointLinearSpeed(j.v);
            const auto before = jointSounds_.size();
            track(uid, -1 - k, j.x, v, std::abs(v) > 1.0f, j.limited, j.lo, j.hi, j.hinge ? 0.0044f : 0.5f, o->name,
                  *p->jointSound, at, j.hinge);
            if (jointSounds_.size() == before) continue;
            auto& s = jointSounds_.back();
            s.joint = -1 - int32_t(i);
            if (before && jointSounds_[before - 1].uid == uid && jointSounds_[before - 1].joint == s.joint) {
                auto& prev = jointSounds_[before - 1];
                if (std::abs(s.linear) > std::abs(prev.linear)) prev.linear = s.linear;
                if (std::abs(s.angular) > std::abs(prev.angular)) prev.angular = s.angular;
                if (s.impact && std::abs(*s.impact) > std::abs(prev.impact.value_or(0))) prev.impact = s.impact;
                jointSounds_.pop_back();
            }
        }
    }
    std::map<int32_t, int> hinges;
    for (const auto& c : colliders_)
        if (c.hinge >= 0) hinges.emplace(c.uid, c.hinge);
    for (const auto& o : script_.objects()) {
        if (!o.joint || rigidJoints_.contains(o.uid)) continue;
        const auto* p = objectPhysics(o.name);
        if (!p || !p->jointSound) continue;
        const float x = o.joint->position; // degrees for hinges, units otherwise (tickJoints)
        const auto& m = jointMotion_[{o.uid, -1}];
        const float v = m.seen ? (x - m.x) / dt : 0.0f;
        const bool moving = m.seen && x != m.x;
        const bool hinge = hinges.contains(o.uid) ||
                           (!plates_.contains(o.uid) && std::ranges::count(p->markers, 2u, &physics::Marker::kind) != 1);
        const auto [lo, hi] = plates_.contains(o.uid) ? std::pair(plates_.at(o.uid).lo, 0.0f) : scriptJointLimit(o);
        const glm::mat4 intro = glm::translate(glm::mat4(1), o.offset) * introModel(o);
        const vec3 pivot = vec3(intro[3]), body = vec3(intro * o.body[3]);
        const vec3 at = p->jointSoundAt == 1 ? body : p->jointSoundAt == 2 ? (pivot + body) * 0.5f : pivot;
        track(o.uid, -1, x, v, moving, p->jointLimitOn || plates_.contains(o.uid), lo, hi, hinge ? 0.25f : 0.5f, o.name,
              *p->jointSound, at, hinge);
    }
    // Lara's death ragdoll: tru.exe hears its joints through the same manager (Wine death fall, l3_main_bedroom: ~70
    // starts of lara.drm DTP 961 from 0x4F2840 JointSound_UpdateContact while she tumbles, channel 0 = 0x4F2A26 JointSound_UpdateContact+0x1E6 and channel 1 = 0x4F28D5 JointSound_UpdateContact+0x95) [O-runtime].
    // 961 maps only parameter 0 (impact 30..100 degrees/s -> volume 0.3..0.5, pitch -1..+3 semitones, nothing below 30)
    // [O data], so the rolling voice is silent and each limit hit is a knock. Ours: a joint whose limit acted in this step
    // after not acting in the last is an impact at last step's relative angular speed (LimitHit's rule); awake while the
    // ragdoll simulates [I: Havok's axis speed vs ours the whole relative spin].
    if (combat_.ragdollPhase == 2)
        for (const auto& j : physics_.ragdollJoints(kLaraRagdoll)) {
            auto& m = jointMotion_[{kLaraRagdoll, j.bone}];
            live.insert({kLaraRagdoll, j.bone});
            std::optional<float> impact;
            if (j.atLimit && !m.limit.state && m.seen) impact = m.v;
            m.limit.state = j.atLimit ? 1 : 0;
            m.v = j.angular, m.seen = true;
            JointSound s{kLaraRagdoll, j.bone, "lara", {}, j.at};
            s.angular = j.angular, s.impact = impact, s.dtp = 961;
            jointSounds_.push_back(std::move(s));
        }
    std::erase_if(jointMotion_, [&](const auto& e) { return !live.contains(e.first); });
}

// Lara's use of anim-graph objects goes through their "use" engagement records (kind 8: tru.exe 0x719520 Lara_FindEngagementRecord picks the
// record she engages; her use posts 0x166 / 0x168 to that instance, 0x6B4090 AnimGraph_PickUseTransition), and so does her use of switches (class 6:
// one kind-8 record in the physical record's default set +0x70 defaultSet; ms_ei_switch_oneway_wall a cylinder of r 553.1 and 632.1
// high from its origin up, cone 95 degrees about its front): objects carrying such records are marked
// (script::Object::useRecords) and the one she engages on this press is returned (0 none). Empty-handed only: a held
// portable admits kinds 3 / 5 / 7 (World::engaged). l1_seafloor eye pieces 231-233 [O data: one kind-8 record each].
// An uber section's record: the section model's markers on the section's frame as it rides its joints
// (0x703B50 Engagement_ComputeSwitchUsePose_guess's marker is the engaged instance's: the section instance, 0x4D6480 UberObject_RemoveSectionInstance's kind).
std::optional<Player::UsePose> World::usePose(const script::Object& o, const physics::Engagement& e, int section) {
    const glm::mat4 base = glm::translate(glm::mat4(1), o.offset) * introModel(o);
    const auto* ph = section >= 0 ? uberSectionPhysics(o, size_t(section)) : objectPhysics(o.name);
    auto frame = base;
    if (section >= 0) frame *= uberSectionBody(o.uid, section).value_or(glm::mat4(1));
    else if (o.loose || (player_.state().water >= 0 && inserted_.contains(o.uid))) frame *= o.body;
    // 0x703BE4 -> 0x46DF20 uses the current marker segment. A repeat turn starts at the previous stop.
    const bool turn = o.graph && o.graph->turnClip >= 0 && e.kind == 8;
    if (ph && (section >= 0 || turn) && e.poseMarker >= 0 && (e.poseType == 1 || e.poseType == 3)) {
        const auto hm = std::ranges::find(ph->hmarkers, e.poseMarker, &physics::HMarker::id);
        if (hm != ph->hmarkers.end()) {
            const auto skin = section >= 0 ? uberSectionPose(o.uid, section) : graphSkin(script_, o);
            if (skin && size_t(hm->segment) < skin->size()) frame *= (*skin)[size_t(hm->segment)];
        }
    }
    return usePose(ph, frame, e);
}

// `ph`: the instance's model (its HInfo markers), `frame`: its world frame
std::optional<Player::UsePose> World::usePose(const physics::ObjectPhysics* ph, const glm::mat4& frame, const physics::Engagement& e) {
    // 0x703B50 Engagement_ComputeSwitchUsePose_guess by the record's +0x30 pose type [O decomp]. A record with +0x50 set takes no alignment
    // target (0x772C00 Player_SetEngagementAlignTarget skips it) and passes S1390's range and facing tests at once (0x72CB70 PSCCF_EngagementInRange / 0x738F50 PSCCF_EngagementFacing both test +0x50 first): she
    // skips the preliminary approach. Underwater the clip still settles onto the marker
    // (Wine l1_seafloor 970 into 232, S1303 converges on HInfo 11 over 20 frames).
    if (e.noAlign && player_.state().water < 0) return std::nullopt;
    const vec3 lara = player_.state().pos;
    Player::UsePose p;
    if (e.useDistance > 0) p.range = e.useDistance;
    if (e.facing > 0) p.facing = e.facing;
    std::optional<glm::mat4> m;
    if (ph && e.poseMarker >= 0)
        for (const auto& hm : ph->hmarkers)
            if (hm.id == e.poseMarker) {
                const glm::mat4 segment = size_t(hm.segment) < ph->segments.size() ? ph->segments[size_t(hm.segment)] : glm::mat4(1);
                m = frame * segment * glm::translate(glm::mat4(1), hm.pos) * glm::rotate(glm::mat4(1), hm.rot.x, {1, 0, 0}) *
                    glm::rotate(glm::mat4(1), hm.rot.y, {0, 1, 0}) * glm::rotate(glm::mat4(1), hm.rot.z, {0, 0, 1});
                break;
            }
    if (e.poseType == 1) {
        // the marker's point (the instance origin without one); she stands +0x38 short of it on the line from where she
        // pressed, facing along that line (the target's height while not swimming: horizontal) (cheat buttons 158.0,
        // the reward pickups 158.0, sh_ei_shiphall_door 200)
        const vec3 at = m ? vec3((*m)[3]) : vec3(frame[3]);
        vec2 d = vec2(at - lara);
        if (glm::length(d) < 1e-3f) d = vec2(std::cos(player_.state().yaw), std::sin(player_.state().yaw));
        d = glm::normalize(d);
        const vec3 to = at - lara;
        p.pos = player_.state().water >= 0 && glm::length(to) > 1e-3f ? at - glm::normalize(to) * e.poseDistance
                                                                     : vec3(vec2(at) - d * e.poseDistance, lara.z);
        p.yaw = std::atan2(d.y, d.x);
        return p;
    }
    if (e.poseType == 2) {
        // 0x703B50 Engagement_ComputeSwitchUsePose_guess type 2 [O decomp]: the contact P and normal n of 0x6F4740 Engagement_ComputeStandPoint (0x4DF090 CollisionShape_NearestPoint: the
        // nearest point of the instance's collision); t = n x up; the instance origin projected onto the line P + s t, then
        // +0x34 (a float here: sa_pt_kalis_crown 126.4) out along n; facing -n (also with +0x50 set). Ours [I]: the nearest
        // solid box face at her height, its horizontal normal.
        vec3 at, n;
        if (!ph || !nearestSolidFace(*ph, frame, lara, at, n)) return std::nullopt;
        const vec3 t = glm::normalize(glm::cross(n, vec3(0, 0, 1)));
        const vec3 o(frame[3]);
        const vec3 q = at + glm::dot(o - at, t) * t;
        p.pos = vec3(vec2(q + n * std::bit_cast<float>(e.poseMarker)), lara.z);
        p.yaw = std::atan2(-n.y, -n.x);
        return p;
    }
    if (e.poseType != 3) return std::nullopt;
    if (!m) { // without the marker: the instance origin, facing it [O decomp 0x703B50 Engagement_ComputeSwitchUsePose_guess's fallback; I: its facing (-the contact normal) as towards it]
        const vec3 at = vec3(frame[3]);
        p.pos = vec3(vec2(at), lara.z);
        const vec2 d = vec2(at - lara);
        p.yaw = glm::length(d) > 1e-3f ? std::atan2(d.y, d.x) : player_.state().yaw;
        return p;
    }
    // the marker's point + the record's offset in the marker's frame (zero in every switch seen), facing against the
    // marker's Y axis. l3_main_bedroom switch 4525: marker 10 (174.47, 0, 336.53) turned -90 about Z: Wine ends her at
    // (-8507.17, -8314.97) facing 169.84, this point to 2-3 units [O-runtime].
    const vec3 at = vec3(*m * glm::vec4(e.poseOffset, 1)), y = vec3((*m)[1]);
    p.pos = at;
    p.yaw = std::atan2(-y.y, -y.x);
    return p;
}

int32_t World::engagedUse(bool pressed) {
    // a walk-up done (Player::approach): its switch's use starts now (S1411)
    if (pendingUse_.uid && player_.state().state != State::Use) pendingUse_ = {}; // cut short (a hit, a fall)
    if (pendingUse_.uid && pendingUse_.what == PendingUse::Use && pendingUse_.section < 0 && player_.approachDone()) {
        const int32_t uid = pendingUse_.uid;
        const auto* o = script_.find(uid);
        if (!o || o->kind != script::Kind::Switch) pendingUse_ = {}; // an anim-graph object: the script's use takes her (its graph)
        return uid;
    }
    if (!pressed) return 0;
    for (const auto& o : script_.objects()) {
        const bool sw = o.kind == script::Kind::Switch;
        if ((!sw && (o.kind != script::Kind::Scripted || !o.graph)) || o.useRecords) continue;
        // switches: the class-6 ones by their record (the default set, physics::loadObjectPhysics); an uber object named
        // as one through its sections' records (pushUberHandle) when any section has engagement records at all (a start
        // set or a state's set, action 0x1D: the rune symbols). One without any (l5 wall lever 7188 `ar_uo_wall_lever`,
        // a prismatic handle the original works by her hanging weight [O data: no engagement set in its two sections])
        // keeps the reach rule of Runtime::tick [I stand-in].
        if (const auto* data = sw ? prepareUber(o) : nullptr) {
            const bool records = std::ranges::any_of(data->sections, [](const formats::UberSection& s) {
                return s.engagement >= 0 || std::ranges::any_of(s.stateActions, [](const auto& acts) {
                           return std::ranges::any_of(acts, [](const formats::UberAction& a) { return a.engagement >= 0; });
                       });
            });
            if (records) const_cast<script::Object&>(o).useRecords = true;
            continue;
        }
        const auto* p = objectPhysics(o.name);
        if (p && std::ranges::any_of(p->engagements, [](const auto& set) { return std::ranges::any_of(set.records, [](const auto& e) { return e.kind == 8; }); }))
            const_cast<script::Object&>(o).useRecords = true;
    }
    if (held_) return 0;
    const Engaged e = engaged();
    if (!e.record || e.record->kind != 8 || e.section >= 0) return 0;
    // switches as before the records: in whatever state her press comes (walking up, landing, swimming at the Arctic
    // sea's wheels); the anim-graph objects standing or swimming [I: both]
    const auto* o = script_.find(e.uid);
    const bool usable = (o && o->kind == script::Kind::Switch) || carryReady();
    // every use record goes through 0x704730 Engagement_StartSwitchUse -> 0x703B50 Engagement_ComputeSwitchUsePose_guess (0x719520 Lara_FindEngagementRecord, whatever the object): she walks up first.
    // The rewards' records are World::collectPickups' (it walks her up and takes them).
    if (o && pickupKind(o->name)) return 0;
    if (o && usable) {
        if (const auto pose = usePose(*o, *e.record); pose && player_.approach(*pose)) {
            pendingUse_ = {e.uid, pose->pos, pose->yaw, settleSeconds(*e.record)};
            return player_.approachDone() ? e.uid : 0;
        } else if (pose && o->graph && (o->laraClip || !o->graph->set->swimUses.empty()) && player_.state().water >= 0 &&
                   script_.graphAccepts(e.uid, formats::kStimulusUse)) {
            pendingUse_ = {e.uid, pose->pos, pose->yaw, settleSeconds(*e.record)};
        }
    }
    return usable ? e.uid : 0;
}

// 0x73CB40 applies the previous tick's force, including on key-up. Resolve
// the impulse along a free rail or about the hinge carrying the grapple
// feature. Jolt enforces the limits and feeds the joint watches.
bool World::applyGrappleStroke(const GrappleTarget& target, float dt) {
    const auto rt = uberRuntime_.find(target.uid);
    const auto data = uberData_.find(target.uid);
    if (rt == uberRuntime_.end() || data == uberData_.end() || !data->second) return false;
    auto& joints = rt->second.joints;
    const auto& records = data->second->joints;
    auto joint = joints.find(uberModelJoint(target.uid));
    const bool slider = joint != joints.end() && joint->second.counterweighted;
    const bool ring = joint != joints.end() && joint->second.onRail();
    if (!slider && !ring) {
        // A bracket has one free hinge attached to the world. A ring
        // hinged on a larger machine may only swivel about its carrier.
        if (joints.size() != 1) return false;
        joint = joints.begin();
        const auto& record = records[size_t(joint->first)];
        if (!joint->second.hinge || joint->second.motor || record.bodyA >= 0 || record.bodyB < 0 ||
            uberSectionModel(target.uid, record.bodyB) != target.model) return false;
    }
    const auto& s = player_.state();
    auto& drive = joint->second;
    if (prev_.grappleContact() != target.uid || !prev_.stroke.ticks || drive.mass <= 0) return true;
    const vec3 rope = (s.ropeBends ? s.ropeBend[0] : player_.mountedOrigin()) - s.grappleAnchor;
    if (glm::length(rope) <= 1.0f) return true;
    const vec3 impulse = glm::normalize(rope) * (anims_.grapple.pullForce(prev_.stroke.ticks - 1) * target.forceScale * dt * 30.0f);
    if (ring) {
        // The hinge constraint transmits the reaction to the sliding panel.
        drive.hookImpulse += impulse;
        return true;
    }
    const auto turn = [&](physics::Joint1& hinge, vec3 offset) {
        const vec3 arm = s.grappleAnchor - (hinge.pivot + offset);
        if (hinge.inertia > 0) hinge.velocityDelta += glm::dot(glm::cross(arm, impulse), hinge.axis) / hinge.inertia;
    };
    if (slider) {
        drive.velocityDelta += glm::dot(impulse, drive.axis) / (drive.mass + drive.payload);
        const auto body = records[size_t(joint->first)].bodyB;
        for (auto& [child, hinge] : joints)
            if (hinge.hinge && records[size_t(child)].bodyA == body) turn(hinge, drive.axis * drive.x);
    } else {
        turn(drive, vec3(0));
    }
    return true;
}

// A class-34 rigid body that is a grapple target (a model feature with kFeatureGrapple) and whose joint record has no
// motor (l1_baldrs_tomb gate 45, ms_rb_tomb_gate: flags 1 = limit only [O data]): nothing but gravity and the rope turns
// its hinge. The gate's hinge marker lies at its foot (46.4 in front of its plane, 6.7 up): upright it rests against
// its lower limit; unlocked (multibody 77: 0..90) it still stands until the rope tips it over.
bool World::pulledHinge(const script::Object& o) {
    const auto* p = objectPhysics(o.name);
    return p && p->physClass == physics::kClassRigidBody && !p->jointMotor.on &&
           std::ranges::any_of(p->features, [](const auto& f) { return f.mask & physics::kFeatureGrapple; });
}

// The grapple's pull on a Mounted target (State::GrapplePull, interact held). tru.exe: the rope is a Havok constraint
// between Lara and the target's body, and her braced pull shortens it; what moves is whatever the body's own joints
// allow. Ours [I: speed and angle rule]: the simulated joints that move the section carrying the grapple feature (the
// section showing the feature's model; sections tied to it through joints, e.g. the ring hinged on the kraken room's
// column -> the column's prismatic joint; when none of those is watched by the state machine, the object's watched
// joints as well) are driven toward her at the braced pull speed (240 units/s at the rope's end, as pulled blocks and
// the snake head), each only when the rope has a component along its freedom (more than cos 60 degrees of a prismatic
// axis; a hinge by the rope's moment about its axis). Limits hold (Joint1::push is a velocity motor inside them); the
// states' range watches see the motion (trigger 14 / 15) and action 0x1A drops the target, which lets go (World::tick).
// A class-34 rigid body's hinge (pulledHinge) is drawn toward the limit on her side the same way.
// l1_kraken_room gear 36 (section 1 slides 0..515, watch 512..537 -> "isAtLimit"), gear 32 (column leaves -15.8..237),
// l1_baldrs_tomb gate 45. False when nothing can be driven (the target's script pull handler heaves instead).
bool World::pullGrappled(const Actions& a) {
    constexpr float kPull = 240.0f, kAlong = 0.5f, kMaxTurn = 2.0f; // units/s; cos 60; rad/s
    const auto& s = player_.state();
    if (!a.interact || s.state != State::GrapplePull || !s.grappleUid) return false;
    const int32_t uid = s.grappleUid;
    const vec3 hand = s.pos + vec3(0, 0, 400.0f); // Grapple.cpp kHandZ
    vec3 rope = hand - s.grappleAnchor;
    if (glm::length(rope) < 1.0f) return false;
    rope = glm::normalize(rope);
    const auto* o = script_.find(uid);
    if (!o) return false;
    // The `*_grapple*` pull targets (lever posts, shiva arms, snake heads, the grapple block) keep the one-second heave
    // that runs their script's pull handler (World::tick) [I]: their joints are moved by that path's own rules.
    if (o->name.find("_grapple") != std::string::npos) return false;
    // A rigid-body hinge.
    if (pulledHinge(*o)) {
        for (const auto& c : colliders_)
            if (c.uid == uid && c.hinge >= 0) {
                const auto& h = physics_.hinges[size_t(c.hinge)];
                const vec3 arm = s.grappleAnchor - h.worldAnchor;
                const float moment = glm::dot(glm::cross(arm, rope), h.worldAxis), reach = glm::length(arm - h.worldAxis * glm::dot(arm, h.worldAxis));
                if (h.hi - h.lo < glm::radians(1.0f) || reach < 1.0f || std::abs(moment) < kAlong * reach) return true; // held by its locks / no moment: braced
                hingePull_[uid] = {moment > 0 ? h.hi : h.lo, std::min(kMaxTurn, kPull / reach)};
                return true;
            }
        return false;
    }
    const auto rt = uberRuntime_.find(uid);
    const auto data = uberData_.find(uid);
    if (rt == uberRuntime_.end() || data == uberData_.end() || !data->second) return false;
    int model = 0;
    for (const auto& u : units_)
        for (const auto& g : u.data.grapples)
            if (g.uid == uid) model = g.model;
    const auto& joints = data->second->joints;
    // Sections tied to the feature's section through joint records (body A / body B), any type.
    std::set<int32_t> sections;
    for (size_t i = 0; i < rt->second.sections.size(); ++i)
        if (!rt->second.sections[i].removed && uberSectionModel(uid, int32_t(i)) == model) { sections.insert(int32_t(i)); break; }
    if (sections.empty()) return false;
    for (bool grew = true; grew;) {
        grew = false;
        for (const auto& [index, j1] : rt->second.joints) {
            const auto& j = joints[size_t(index)];
            if (j.bodyA < 0 || j.bodyB < 0 || sections.contains(j.bodyA) == sections.contains(j.bodyB)) continue;
            sections.insert(j.bodyA), sections.insert(j.bodyB), grew = true;
        }
    }
    std::set<int32_t> driven;
    for (const auto& [index, j1] : rt->second.joints)
        if (joints[size_t(index)].bodyB >= 0 && sections.contains(joints[size_t(index)].bodyB)) driven.insert(index);
    const auto watched = [&](int32_t index) { return std::ranges::any_of(rt->second.watches, [&](const auto& w) { return w.joint == index; }); };
    if (std::ranges::none_of(driven, watched))
        for (const auto& w : rt->second.watches)
            if (rt->second.joints.contains(w.joint)) driven.insert(w.joint);
    bool any = false;
    for (const int32_t index : driven) {
        auto& j = rt->second.joints.at(index);
        if (j.hinge) {
            const vec3 arm = s.grappleAnchor - j.pivot;
            const float moment = glm::dot(glm::cross(arm, rope), j.axis), reach = glm::length(arm - j.axis * glm::dot(arm, j.axis));
            if (reach < 1.0f || std::abs(moment) < kAlong * reach) continue;
            j.push = (moment > 0 ? 1.0f : -1.0f) * std::min(kMaxTurn, kPull / reach) / 30.0f;
        } else {
            const float along = glm::dot(rope, j.axis);
            if (std::abs(along) < kAlong) continue;
            j.push = (along > 0 ? kPull : -kPull) / 30.0f;
        }
        any = true;
    }
    return any || !driven.empty(); // braced against it even when the rope has no component along its freedom
}

} // namespace ou::game
