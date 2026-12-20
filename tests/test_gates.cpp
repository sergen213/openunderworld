// Progression gates (docs/PROGRESSION.md): per chapter, the critical-path units and the puzzle / switch / uber /
// door / trigger / cinematic gates between them. Survey (OU_PROGRESSION_SURVEY=1) prints the map from the data;
// the gate tests teleport Lara next to each gate, perform the original interaction and assert its effect.
#include "app/game/Autopilot.hpp"
#include "app/game/Sound.hpp"
#include "game/Game.hpp"
#include "game/Progress.hpp"
#include "physics/Physics.hpp"
#include "save/Save.hpp"

#include "cdc/Cdc.hpp"
#include "formats/Formats.hpp"
#include "formats/Uber.hpp"
#include "script/Vm.hpp"

#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/string_cast.hpp>
#include <gtest/gtest.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <deque>
#include <functional>
#include <map>
#include <ranges>
#include <set>

using namespace ou;
using game::vec3;
using vec2 = glm::vec2;

namespace {

const char* gameDir() { return std::getenv("OU_GAME_DIR"); }

std::vector<std::string> unitNames(const cdc::BigfileSet& bf) {
    const auto list = bf.read("\\tr8\\pc-w\\unitlist.txt");
    std::vector<std::string> units;
    if (!list) return units;
    const std::string text(list->begin(), list->end());
    for (size_t pos = text.find('\n') + 1; pos < text.size();) {
        const size_t nl = std::min(text.find('\n', pos), text.size());
        std::string line = text.substr(pos, nl - pos);
        pos = nl + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty()) continue;
        const std::string name = line.substr(line.rfind('\\') + 1);
        if (bf.read("pc-w\\" + name + ".drm")) units.push_back(name);
    }
    return units;
}

const char* kindName(script::Kind k) {
    switch (k) {
    case script::Kind::Volume: return "volume";
    case script::Kind::Plane: return "plane";
    case script::Kind::Switch: return "switch";
    case script::Kind::Door: return "door";
    case script::Kind::Scripted: return "scripted";
    }
    return "?";
}

// ---- gate harness ---------------------------------------------------------------------------------------------
// A gate: the original interaction on `trigger` in `unit` and the objects it must move / open / play.
enum class Action : uint8_t {
    Use,    // switch / lever: interact press next to it (Runtime: 200 units, +-250 z)
    Push,   // push block: grip (interact held) and push (stick forward) from one of its four faces
    Pull,   // mounted grapple target: World's grapple pull runs its pull handler (Runtime::grapplePulled)
    Step,   // pressure plate: Lara stands on it
    Weigh,  // pressure plate: Lara carries the nearest portable weight (*_pt_*weight*) onto it and sets it down
    Enter,  // trigger volume: Lara walks into it; trigger plane: Lara crosses it
    Hang,   // pole lever: Lara inserts the nearest loose pole (`*_pt_pole*`) and hangs on it (World::insertHeld)
};
const char* actionName(Action a) {
    constexpr const char* n[] = {"use", "push", "pull", "step", "weigh", "enter", "hang"};
    return n[size_t(a)];
}
struct Gate {
    std::string unit;
    int32_t trigger = 0;
    Action action = Action::Use;
    std::vector<int32_t> targets; // empty: the trigger itself must move (push blocks)
    int nextChapter = -1;         // >= 0: the gate is a level end (chapter change asserted)
    std::vector<std::pair<int32_t, Action>> first{}; // steps done before the gate (any loaded unit), 4 s apart
    // messagechannel posts delivered before the steps: {listener uid, text} on the listener's (first) channel (a scripted
    // event the gate's fixture skips)
    std::vector<std::pair<int32_t, std::string>> broadcasts{};
    // handlers run before the steps: {uid, vt, scalar arguments} (an engine or item event the fixture does not play)
    std::vector<std::tuple<int32_t, int16_t, std::vector<uint32_t>>> calls{};
};
struct GateResult {
    bool pass = false;
    std::vector<int32_t> changed, unchanged;
    std::string failure; // first script handler stop on the trigger or a target
    int chapter = -1;
    // Why a gate that did not pass is not a route failure (GateSweep): "preload" (it only preloads its cinematics, vt 63;
    // a later trigger plays them), "condition" (its handler ran and called none of its linked targets: they are read as
    // conditions or wait for an earlier step), "state" (it called its targets and only their script fields changed),
    // "encounter" (its targets are all enemies; the sweep runs without AI).
    // Empty: a failure (trigger missed, handler stopped, or its targets were called without a visible change).
    std::string excused;
    std::string calls; // not passed: the targets scripts called, "uid:vt,vt"
};

// An enemy or generator script (native base enemybase, enemythrallbase, generatorbase, ...): no AI runs in the gate harness.
bool isEnemy(const script::Object& o) {
    if (!o.script || !o.script->program) return false;
    for (const auto* t = o.script->program->type(o.script->typeId); t; t = o.script->program->type(t->superId))
        if (!t->nativeName.empty()) return t->nativeName.find("enemy") != std::string::npos || t->nativeName.find("generator") != std::string::npos;
    return false;
}

// Gating targets in a link list: what a player sees open / move / play (not effects, cameras, checkpoints).
bool significant(const script::Object& o) {
    for (const char* skip : {"fx_", "checkpoint", "cameraanchor", "reveal_object", "dispatcher", "trigger", "soundvolume",
                             "adrenaline_tracker", "ping_map", "watervolume", "marker"})
        if (o.name.find(skip) != std::string::npos) return false;
    return true;
}

// Observable state of an object: animation state, anim graph state, visibility, rigid motion, block offset, uber
// sections and joints, a plate's joint, spline, its collision. Two snapshots differ = the object visibly changed.
struct Snapshot {
    int state = 0, graph = -1, transition = -1;
    bool hidden = false;
    glm::mat4 body{1};
    vec3 offset{0};
    std::vector<uint32_t> uber;
    std::vector<float> joints; // the object's prismatic joint, then its uber joints 0..31
    float spline = 0;
    std::vector<glm::mat4> dynamics;
};
Snapshot snapshot(const game::World& w, int32_t uid) {
    Snapshot s;
    if (const auto* o = w.script().find(uid)) {
        s.state = o->state, s.hidden = o->hidden, s.body = o->body, s.offset = o->offset;
        if (o->spline) s.spline = o->spline->t;
        if (o->graph) s.graph = o->graph->state, s.transition = o->graph->transition;
        if (o->joint) s.joints.push_back(o->joint->position);
    }
    if (const auto* u = w.uberState(uid)) s.uber = *u;
    for (int32_t j = 0; j < 32; ++j)
        if (const auto* joint = w.uberJoint(uid, j)) s.joints.push_back(joint->x);
    for (const auto& d : w.collision().dynamics)
        if (d.id == uid) s.dynamics.push_back(d.transform);
    return s;
}
bool moved(const glm::mat4& a, const glm::mat4& b) {
    for (int c = 0; c < 4; ++c)
        if (glm::length(a[c] - b[c]) > 1e-2f) return true;
    return false;
}
// Anim graphs (timer stimuli) and joints (motors, settling bodies) also change on their own: runGate counts these only
// for targets a script called.
bool ownDiffers(const Snapshot& a, const Snapshot& b) {
    if (a.graph != b.graph || a.transition != b.transition || a.joints.size() != b.joints.size()) return true;
    for (size_t i = 0; i < a.joints.size(); ++i)
        if (std::abs(a.joints[i] - b.joints[i]) > 1.0f) return true;
    return false;
}
bool differs(const Snapshot& a, const Snapshot& b) {
    if (a.state != b.state || a.hidden != b.hidden || moved(a.body, b.body) ||
        glm::length(a.offset - b.offset) > 1.0f || a.uber != b.uber || std::abs(a.spline - b.spline) > 1e-3f ||
        a.dynamics.size() != b.dynamics.size())
        return true;
    for (size_t i = 0; i < a.dynamics.size(); ++i)
        if (moved(a.dynamics[i], b.dynamics[i])) return true;
    return false;
}

// Lara put at `pos`: a jump, crossing no trigger plane on the way (Runtime::playerJumped) unless `cross` (a plane
// gate's own step across). l1_kraken_entrance 748: the move to the head pull crossed plane 1842 in a chapter-started World.
// A move with a carried object runs its clip (pick-up, put-down, throw: docs/GAMEPLAY.md "Carried objects"): tick it out.
void finishMove(game::World& w) {
    // a melee move, or a use record's walk-up and its clip (World::usePose)
    for (int i = 0; i < 360 && (w.player().state().state == game::State::Melee || w.player().state().state == game::State::Use); ++i) w.tick({});
}
void place(game::World& w, vec3 pos, float yaw, bool cross = false) {
    game::PlayerState s;
    s.pos = pos, s.yaw = yaw;
    w.restore(s, yaw, -0.25f);
    if (!cross) w.script().playerJumped();
}
// Lara put to use object `uid`. One with "use" records (kind 8: the class-6 switches' facing cone, 0x6F3A50 Engagement_TestFacingCone) is used
// from in front of it, as she walks up to it: its origin, else the first of eight sides 100 out from it, facing it,
// where she still engages it (World::engaged) once settled — a placement inside its wall is pushed out first
// (OU-PLY-012: l3_chapel switches 4819 / 4822 stand 24 units inside theirs). Others from their origin (the reach rule).
void placeToUse(game::World& w, int32_t uid) {
    const auto* t = w.script().find(uid);
    if (!t) return;
    const vec3 at = t->pos;
    place(w, at, 0);
    if (w.engagementCentres(uid, 8).empty()) return;
    w.tick({});
    for (int k = 0; k < 8 && w.engaged().uid != uid; ++k) {
        const float a = t->rot.z + float(k) * glm::quarter_pi<float>();
        vec3 p = at + vec3(std::cos(a), std::sin(a), 0) * 100.0f;
        if (const auto floor = w.collision().groundProbe(p + vec3(0, 0, 200), 600, 0x0F)) p.z = floor->point.z;
        place(w, p, a + glm::pi<float>());
        w.tick({});
    }
}

std::vector<std::pair<vec3, float>> uberEngageSpots(const cdc::BigfileSet& bf, const game::World& w, const script::Object& o, size_t section,
                                                    int kind = 5, size_t most = 40);
// Lara pushes push block `uid` (a body free on the floor: an uber object on a three-axis joint with a push / pull
// record) by ordinary input until its origin is within `tolerance` (level) of `target`: put clear of it on the side
// away from the target (its box's half side `side`), facing the target, she grips it (Interact held; her grab clip) and holds the stick forward,
// lets go on the line's end, and starts again while it is off; `pull`: from the target's side, facing it, the stick
// held back. False when it did not get there.
bool pushBlockTo(game::World& w, int32_t uid, float side, vec2 target, float tolerance = 30.0f, bool pull = false, int legs = 6) {
    const auto origin = [&] { return *w.objectOrigin(uid); };
    for (int leg = 0; leg < legs; ++leg) {
        const vec3 c = origin();
        const vec2 d = target - vec2(c);
        if (glm::length(d) < tolerance) return true;
        const vec3 dir(d / glm::length(d), 0);
        const auto* o = w.script().find(uid); // her capsule clear of the face (or corner) the line leaves by
        const float turn = std::atan2(dir.y, dir.x) - o->rot.z;
        vec3 stand = c - dir * ((std::abs(std::cos(turn)) + std::abs(std::sin(turn))) * side + 85.0f) * (pull ? -1.0f : 1.0f);
        if (const auto floor = w.collision().groundProbe(stand + vec3(0, 0, 200), 600, 0x0F)) stand.z = floor->point.z;
        place(w, stand, std::atan2(dir.y, dir.x) + (pull ? glm::pi<float>() : 0.0f));
        for (int i = 0; i < 10; ++i) w.tick({});
        game::Actions a;
        a.interact = true;
        for (int i = 0; i < 90 && !w.player().gripping(); ++i) w.tick(a);
        if (!w.player().gripping()) {
            const auto& p = w.player().state();
            std::printf("pushBlockTo %d: no grip from %.0f %.0f %.0f of it, state %s clip %s\n", uid, p.pos.x - c.x, p.pos.y - c.y, p.pos.z - c.z,
                        std::string(game::stateName(p.state)).c_str(), p.clip.c_str());
            return false;
        }
        a.move.y = pull ? -1.0f : 1.0f;
        float best = glm::length(d);
        for (int i = 0, stalled = 0; i < 3600 && stalled < 120 && w.player().state().state == game::State::Block; ++i) {
            w.tick(a);
            const float left = glm::dot(target - vec2(origin()), vec2(dir));
            if (left <= 0) break;
            if (left < best - 0.5f) best = left, stalled = 0;
            else ++stalled;
        }
        for (int i = 0; i < 90; ++i) w.tick({});
    }
    return glm::length(target - vec2(origin())) < tolerance;
}
// Lara grips uber object `uid` by the push / pull record (kind 1) of its section `section`, standing on a floor inside
// it (an interact press, held), and moves it on its prismatic joint `joint` with the stick: the first of forward,
// back, left, right that moves it, for up to `ticks` ticks. True when she gripped it.
bool pushUber(const cdc::BigfileSet& bf, game::World& w, int32_t uid, size_t section, int32_t joint, int ticks) {
    const auto* o = w.script().find(uid);
    if (!o || !w.uberJoint(uid, joint)) return false;
    auto spots = uberEngageSpots(bf, w, *o, section, 1, 2000); // the towers' record reaches over floors she cannot stand on
    if (spots.size() > 60) { // every n-th, nearest first
        const size_t n = spots.size() / 60;
        for (size_t i = 0; i * n < spots.size(); ++i) spots[i] = spots[i * n];
        spots.resize(60);
    }
    game::Actions grip;
    grip.interact = true;
    for (const auto& [at, yaw] : spots) {
        place(w, at, yaw);
        for (int i = 0; i < 20; ++i) w.tick({});
        if (w.player().state().state != game::State::Idle) continue;
        w.tick(grip), w.tick(grip);
        if (w.player().state().state != game::State::Block) {
            w.tick({}), w.tick({});
            continue;
        }
        const float x0 = w.uberJoint(uid, joint)->x;
        const glm::vec2 ways[] = {{0, 1}, {0, -1}, {-1, 0}, {1, 0}};
        game::Actions push = grip;
        for (int i = 0, k = 0; i < ticks; ++i) {
            if (i % 150 == 0 && k < 4 && std::abs(w.uberJoint(uid, joint)->x - x0) < 50) push.move = ways[k++]; // 50: more than the slack at a limit
            w.tick(push);
        }
        w.tick({});
        return true;
    }
    return false;
}

// Runs one gate in `w` (its unit loaded or streamed): the earlier steps, the interaction, then 600 ticks.
GateResult runGateIn(game::World& w, const Gate& g, int chapter) {
    GateResult r;
    std::set<int32_t> activated;
    bool armed = false;          // from the gate's own interaction on
    bool fired = false;          // the trigger's own event ran (enter / cross / use)
    std::map<int32_t, std::set<int16_t>> called; // callee uid -> virtual slots called by any script, once armed
    w.script().onCall = [&](int32_t, int32_t target, int16_t vt) {
        if (armed) called[target].insert(vt);
    };
    struct Unhook { game::World& w; ~Unhook() { w.script().onCall = nullptr; } } unhook{w}; // `w` may outlive this run
    if (!w.onCinematic) w.onCinematic = [](const std::string&, bool) {};
    const auto tick = [&](const game::Actions& a) {
        w.tick(a);
        for (const auto& e : w.script().events()) {
            if (e.kind == script::EventKind::Activate) activated.insert(e.target);
            if (armed && e.source == g.trigger && e.kind != script::EventKind::Activate) fired = true;
            if (std::getenv("OU_PROGRESSION_TRACE"))
                if (const auto* s = w.script().find(e.source))
                    std::printf("  tick %llu %s %d (%s %s) -> %d lara %.0f %.0f %.0f unit %s\n", (unsigned long long)w.ticks(),
                                script::eventName(e.kind), e.source, s->unit.c_str(), s->name.c_str(), e.target,
                                w.player().state().pos.x, w.player().state().pos.y, w.player().state().pos.z,
                                w.currentUnit().data.name.c_str());
                else
                    std::printf("  tick %llu %s %d -> %d\n", (unsigned long long)w.ticks(), script::eventName(e.kind), e.source, e.target);
        }
    };
    tick({});
    if (!w.script().find(g.trigger)) {
        r.failure = "trigger not loaded";
        return r;
    }
    // The original interaction with object `uid` (world frame; any loaded unit).
    const auto perform = [&](int32_t uid, Action action) {
        const auto* t = w.script().find(uid);
        if (!t) return;
        const vec3 at = t->pos;
        switch (action) {
        case Action::Use: {
            placeToUse(w, uid);
            game::Actions use;
            use.interact = true;
            for (int i = 0; i < 10; ++i) tick(use);
            break;
        }
        case Action::Push: { // each face in turn until the block moves
            for (const float yaw : {0.0f, glm::half_pi<float>(), glm::pi<float>(), -glm::half_pi<float>()}) {
                const auto* b = w.script().find(uid);
                const vec3 dir(std::cos(yaw), std::sin(yaw), 0);
                const vec3 from = *w.objectOrigin(uid);
                vec3 p = from - dir * (std::abs(glm::dot(b->half, dir)) + 90.0f);
                if (const auto floor = w.collision().groundProbe(p + vec3(0, 0, 200), 600, 0x0F)) p.z = floor->point.z;
                place(w, p, yaw);
                game::Actions a;
                a.interact = true;
                for (int i = 0; i < 12; ++i) tick(a);
                a.move.y = 1;
                for (int i = 0; i < 120; ++i) tick(a);
                tick({});
                if (glm::length(*w.objectOrigin(uid) - from) > 50.0f) break;
            }
            break;
        }
        case Action::Pull: { // standing on the floor below (l1 snake head 751 hangs ~2000 up: she fell to her death and,
                             // in a chapter-started World, respawned at l1_seatop, unloading the gate's unit)
            const auto* rail = w.uberJoint(uid, 0);
            const bool paired = rail && rail->counterweighted;
            if (uid == 2982) { // In front of the bracket, as in GameReal.GrapplePullsUberTargets.
                place(w, {-23353, 42001, 1149}, glm::radians(-67.0f));
            } else {
                vec3 p = paired ? at + vec3(750, 1300, 0) : at - vec3(600, 0, 0);
                if (const auto floor = w.collision().groundProbe(p + vec3(0, 0, 100), 4000, 0x0F)) p.z = floor->point.z;
                place(w, p, std::atan2(at.y - p.y, at.x - p.x));
            }
            tick({});
            const auto target = w.grappleTargetNow(uid);
            if (!target || w.script().grappleOff(uid) || w.uberGrappleOff(uid)) break;
            w.attachGrapple(target->sight, uid, target->kind, target->rope);
            for (int i = 0; i < 45; ++i) tick({});
            if (w.player().state().grappleContact() != uid) break;
            for (int i = 0; i < (paired ? 48 : 120); ++i) {
                game::Actions a;
                a.interact = !paired || i % 12 < 6;
                tick(a);
            }
            break;
        }
        case Action::Step:
            place(w, at + vec3(0, 0, 30), 0);
            break;
        case Action::Hang: {
            const script::Object* pole = nullptr;
            for (const auto& o : w.script().objects())
                if (o.name.find("_pt_pole") != std::string::npos && !w.insertedIn(o.uid) &&
                    (!pole || glm::length(o.pos + o.offset - at) < glm::length(pole->pos + pole->offset - at)))
                    pole = &o;
            if (!pole) return;
            game::Actions press;
            press.interact = true;
            const int32_t id = pole->uid;
            const vec3 sides[] = {{250, 0, 0}, {-250, 0, 0}, {0, 250, 0}, {0, -250, 0}};
            for (int k = 0; k < 4 && w.heldPortable() != id; ++k) {
                place(w, pole->pos + pole->offset + sides[k] * 0.4f, 0);
                for (int i = 0; i < 10; ++i) tick({});
                tick(press), tick({});
                for (int i = 0; i < 240 && w.player().state().state == game::State::Melee; ++i) tick({}); // the pick-up clip
            }
            for (int k = 0; k < 4 && w.insertedIn(id) != uid; ++k) {
                place(w, at + sides[k], std::atan2(-sides[k].y, -sides[k].x));
                for (int i = 0; i < 10; ++i) tick({});
                tick(press), tick({});
                for (int i = 0; i < 240 && w.player().state().state == game::State::Use && w.insertedIn(id) != uid; ++i) tick({}); // the insert clip
            }
            const collision::Markup* m = nullptr;
            for (const auto& x : w.collision().markup)
                if (x.type == 6 && x.points.size() == 2 && glm::distance(x.points[0], at) < 1500 &&
                    (!m || glm::distance(x.points[0], at) < glm::distance(m->points[0], at)))
                    m = &x;
            if (!m) return;
            const vec3 mid = (m->points[0] + m->points[1]) * 0.5f, along = glm::normalize(m->points[1] - m->points[0]);
            place(w, mid + vec3(-along.y, along.x, 0) * 17.0f + vec3(0, 0, -594.0f), std::atan2(along.x, -along.y));
            for (int i = 0; i < 240; ++i) tick({}); // she hangs; her weight slides the lever down
            break;
        }
        case Action::Weigh: {
            const script::Object* weight = nullptr;
            for (const auto& o : w.script().objects())
                if (o.name.find("_pt_") != std::string::npos && o.name.find("weight") != std::string::npos &&
                    o.name.find("break") == std::string::npos &&
                    (!weight || glm::length(o.pos + o.offset - at) < glm::length(weight->pos + weight->offset - at)) &&
                    glm::length(glm::vec2(o.pos + o.offset - at)) > 300.0f)
                    weight = &o;
            if (!weight) return;
            game::Actions press, down;
            press.interact = true, down.drop = true; // Crouch puts it down (chart input 101)
            const auto finish = [&] {
                for (int i = 0; i < 240 && w.player().state().state == game::State::Melee; ++i) tick({});
            };
            place(w, weight->pos + weight->offset, 0);
            tick(press), tick({});
            finish();
            // set down her radius (79) + the weight's reach (~147) ahead: on the plate, beside a weight already there
            float side = 0;
            for (const auto& o : w.script().objects())
                if (&o != weight && o.name == weight->name && glm::length(glm::vec2(o.pos + o.offset - at)) <= 300.0f) side = 110.0f;
            place(w, at - vec3(226, side ? -side : 0.0f, -30), 0);
            tick({});
            tick(down), tick({});
            finish();
            break;
        }
        case Action::Enter: {
            if (t->kind == script::Kind::Plane) {
                const glm::mat4 rot = glm::rotate(glm::mat4(1), t->rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), t->rot.y, {0, 1, 0}) *
                                      glm::rotate(glm::mat4(1), t->rot.z, {0, 0, 1});
                const vec3 n = glm::normalize(vec3(rot * glm::vec4(0, 1, 0, 0)));
                const vec3 base = at - vec3(0, 0, script::kTestPointHeight);
                place(w, base - n * 300.0f, 0); // toward local +Y: the way one-sided planes count (script::crosses)
                tick({});
                place(w, base + n * 300.0f, 0, true);
            } else {
                place(w, at - vec3(0, 0, script::kTestPointHeight), 0);
            }
            break;
        }
        }
    };
    for (const auto& [listener, text] : g.broadcasts) { // what the skipped part of the level posted
        const auto* o = w.script().find(listener);
        std::optional<uint32_t> channel;
        if (o && o->script && o->script->program)
            for (const auto* t = o->script->program->type(o->script->typeId); t && !channel; t = o->script->program->type(t->superId))
                for (const auto& m : t->members)
                    if (!std::strcmp(o->script->program->nativeName(m.typeId), "messagechannel"))
                        if (const auto f = o->script->fields.find(m.offset); f != o->script->fields.end()) { channel = f->second; break; }
        if (!channel) { r.failure = "no channel on " + std::to_string(listener); return r; }
        w.script().sendMessage(*channel, 0, text);
        for (int i = 0; i < 30; ++i) tick({});
    }
    for (const auto& [uid, vt, args] : g.calls) {
        w.script().call(uid, vt, args);
        for (int i = 0; i < 30; ++i) tick({});
    }
    for (const auto& [uid, action] : g.first) { // earlier steps the gate needs (a puzzle's other half, a level flag)
        perform(uid, action);
        for (int i = 0; i < 240; ++i) tick({});
    }
    std::vector<int32_t> targets = g.targets;
    if (targets.empty()) targets.push_back(g.trigger);
    std::map<int32_t, Snapshot> before;
    for (const int32_t id : targets) before[id] = snapshot(w, id);
    std::map<int32_t, decltype(script::vm::Instance::fields)> fieldsBefore; // script state of the targets
    for (const int32_t id : targets)
        if (const auto* o = w.script().find(id); o && o->script) fieldsBefore[id] = o->script->fields;
    armed = true;
    perform(g.trigger, g.action);
    // A change at any tick counts: a hazard's swing (l1_kraken_room tentacles 494-496) returns to its rest state.
    std::set<int32_t> seen;
    const auto look = [&] {
        for (const int32_t id : targets)
            if (before.contains(id)) {
                const auto now = snapshot(w, id);
                if ((differs(before[id], now) || ((id == g.trigger || called.contains(id)) && ownDiffers(before[id], now))) &&
                    seen.insert(id).second && std::getenv("OU_PROGRESSION_TRACE"))
                    std::printf("  tick %llu target %d changed\n", (unsigned long long)w.ticks(), id);
            }
    };
    look();
    for (int i = 0; i < 600 && w.chapter == chapter; ++i) tick({}), look();
    r.chapter = w.chapter;
    for (const int32_t id : targets) {
        const auto* o = w.script().find(id);
        const bool cine = o && o->name == "cinematic_object";
        const bool ok = cine ? activated.contains(id) : seen.contains(id);
        (ok ? r.changed : r.unchanged).push_back(id);
    }
    for (const auto& [key, n] : w.script().failures())
        if (r.failure.empty() && (key.first == g.trigger || std::find(targets.begin(), targets.end(), key.first) != targets.end()))
            r.failure = std::to_string(key.first) + ": " + key.second;
    r.pass = g.nextChapter >= 0 ? r.chapter == g.nextChapter : !r.changed.empty();
    if (r.pass || g.nextChapter >= 0) return r;
    if (std::ranges::all_of(targets, [&](int32_t id) { const auto* o = w.script().find(id); return o && isEnemy(*o); })) {
        r.excused = "encounter"; // their natives (enemybase, generatorbase) are World's AI, not bound here
        return r;
    }
    if (!r.failure.empty()) return r;
    const bool triggered = fired || g.action == Action::Pull || g.action == Action::Step || g.action == Action::Push;
    std::vector<int32_t> acted; // targets some script called
    for (const int32_t id : targets)
        if (id != g.trigger && called.contains(id)) acted.push_back(id);
    const auto cinematic = [&](int32_t id) { const auto* o = w.script().find(id); return o && o->name == "cinematic_object"; };
    for (const int32_t id : acted) {
        r.calls += (r.calls.empty() ? "" : " ") + std::to_string(id) + ":";
        for (const int16_t vt : called[id]) r.calls += std::to_string(vt) + (vt == *called[id].rbegin() ? "" : ",");
    }
    const auto stateSet = [&](int32_t id) { // the call only changed the target's script state (a later handler's condition)
        const auto* o = w.script().find(id);
        return o && o->script && fieldsBefore.contains(id) && o->script->fields != fieldsBefore[id];
    };
    const bool self = targets == std::vector<int32_t>{g.trigger}; // grapple targets, blocks: they must move themselves
    if (!triggered || self)
        ; // the interaction did not reach the trigger, or the trigger did not move
    else if (acted.empty())
        r.excused = "condition";
    else if (std::ranges::all_of(acted, [&](int32_t id) { return cinematic(id) && called[id] == std::set<int16_t>{63}; }))
        r.excused = "preload";
    else if (std::ranges::all_of(acted, [&](int32_t id) { return (cinematic(id) && called[id] == std::set<int16_t>{63}) || stateSet(id); }))
        r.excused = "state";
    return r;
}

// Runs one gate in a fresh World of its unit (neighbours streamed, natives bound, no enemies).
GateResult runGate(const cdc::BigfileSet& bf, const game::UnitLoader& load, const game::AnimLibrary& anims, const Gate& g,
                   int chapter) {
    // Lara starts away from every trigger (l3_main_bedroom's player intro sits in volume 4521); runGateIn places her.
    game::World w(load, g.unit, anims, game::Spawn{{0, 0, -1e6f}, 0});
    w.script().setBigfile(&bf);
    w.chapter = chapter;
    return runGateIn(w, g, chapter);
}

// Critical path per chapter (kChapters index): portal BFS order from the start unit, revisits listed where the route
// comes back (docs/PROGRESSION.md).
const std::vector<std::vector<std::string>>& chapterPaths() {
    static const std::vector<std::vector<std::string>> p = {
        {"l3_main_bedroom", "l3_bedroom_hall", "l3_main_hall"},
        {"l1_seatop", "l1_seafloor", "l1_norse_hallway_a", "l1_kraken_entrance", "l1_krakenstairs_a", "l1_krakenstairs_b",
         "l1_kraken_room", "l1_baldrsstairs_a", "l1_baldrsstairs_b", "l1_baldrs_tomb", "l1_baldrs_sideroom", "l1_baldrs_hall",
         "l1_cineseatop", "l1_ship_exterior", "l1_ship_upper_hallway_a", "l1_ship_upper_hallway_b", "l1_ship_upper_hallway",
         "l1_ship_engine_hall", "l1_ship_natla_room", "l1_ship_lower_hallway", "l1_ship_sinking_hall", "l1_cine_ship_sinking"},
        {"l2_cliffclimb", "l2_cliffhall", "l2_cliffhall_b", "l2_junglehub", "l2_hubhall", "l2_puzzleroom", "l2_upperhallway",
         "l2_towerroom", "l2_towerconnector", "l2_norsehub", "l2_norsehall", "l2_shrineroom", "l2_maproom", "l2_flushtunnel"},
        {"l3_caverns_start", "l3_chapel", "l3_stairhall", "l3_secretchamber", "l3_chamberrockhall", "l3_main_bedroom",
         "l3_bedroom_hall", "l3_main_hall", "l3_mansion_exterior_afterburn"},
        {"l4_trailstart", "l4_trailtube", "l4_ballcourt", "l4_templepath", "l4_temple", "l4_staircase_upper",
         "l4_staircase_xibalba", "l4_traprooms", "l4_staircase_mictlan", "l4_ragnarok_room", "l4_pool"},
        {"l5_startsnow", "l5_valgrind_tunnel", "l5_valgrind", "l5_valaskjalf_entry", "l5_valaskjalf_entryb", "l5_valaskjalf"},
        {"l6_ship_exterior", "l6_ship_upper_hallway_a", "l6_ship_upper_hallway_b", "l6_ship_upper_hallway",
         "l6_ship_engine_hall", "l6_ship_natla_room"},
        {"l7_thin_ice", "l7_arctic_sea", "l7_helheim_hall01", "l7_helheim_hall02", "l7_helheim01", "l7_helheim02",
         "l7_helheim03", "l7_yggdrasil", "l7_yggdrasil_hall01", "l7_yggdrasil_hall02", "l7_yggdrasil_end", "l7_monastery"},
        {"l7_himalaya_end"},
    };
    return p;
}

// The critical-path gates (docs/PROGRESSION.md, status "pass") in route order; chapter ends name the next chapter.
struct Case { int chapter; Gate gate; };
const std::vector<Case>& criticalGates() {
    static const std::vector<Case> cases = {
        {0, {"l3_main_bedroom", 4525, Action::Use, {4520}}},             // wall switch -> house door
        {0, {"l3_bedroom_hall", 4363, Action::Push, {}}},                // training push block
        {0, {"l3_main_hall", 4129, Action::Enter, {4106}, 1}},           // prologue end: cinematic 010 -> chapter 1
        // both locks: the pulled snake head on plate 752, both weights on plate 753 (one 30 kg weight does not press it)
        {1, {"l1_kraken_entrance", 748, Action::Use, {743}, -1, {{751, Action::Pull}, {753, Action::Weigh}, {753, Action::Weigh}}}},
        // Switch 498's constructor locks it (modifiable 7 (2), tru.exe 0x4A5A90 ScriptTarget_PostSetState -> 0x2E); its vt 0 frees it (7 (1)) on the
        // unit script's broadcast after the platform killed the kraken (KrakenChainLinksByManualAim).
        {1, {"l1_kraken_room", 498, Action::Use, {497}, -1, {}, {{498, "Kraken dead, so remove tentacle hazards"}}}}, // switch -> tomb door
        {1, {"l1_baldrs_tomb", 219, Action::Step, {223}}},               // press plate -> door
        // Lara on plate 221 draws lock 70 back (multibody 89; tru.exe under Wine: the plate at -51, the lock 1254 down).
        // Gate 45 needs both weights on 222 as well and the grapple pull: TombGateNeedsBothBlocksAndThePull.
        {1, {"l1_baldrs_tomb", 221, Action::Step, {70}}},
        {1, {"l1_kraken_room", 30, Action::Use, {27}}},                  // switch -> sun-sphere platform
        {1, {"l1_ship_upper_hallway_a", 1531, Action::Enter, {1529}}},   // volume -> ship hall door
        {1, {"l1_ship_sinking_hall", 1074, Action::Enter, {}, 2}},       // teleport into l1_cine_ship_sinking -> 070
        {2, {"l2_puzzleroom", 2961, Action::Use, {2973}}},               // elevator switch -> elevator
        {2, {"l2_puzzleroom", 2982, Action::Pull, {}, -1, {{3023, Action::Enter}}}}, // Offer both brackets first.
        {2, {"l2_flushtunnel", 2543, Action::Use, {2541}}},              // flush gate switch
        {2, {"l2_flushtunnel", 2564, Action::Enter, {}, 3, {{2542, Action::Enter}}}}, // BeatLevel plane, then the boat
        {3, {"l3_chapel", 4832, Action::Step, {4830}}},                  // press plate -> gate
        {3, {"l3_chapel", 4833, Action::Step, {4831, 4836}}},            // press plate -> gate, gold reward
        // shadow pillars (uber 4837): the two blocks on the dais plate 4834 keep fire 4818 lit, and only then are the
        // switches free (the plate's vt 54 -> their vt 60 -> modifiable 7 (1); vt 55 locks them again); 4819 (section 1,
        // c -> d -> a) and 4822 (section 2, b -> c -> d -> a) line them up, and in the fire's light the last pull opens
        // shadow door 4835 (ChapelShadowPillars)
        {3, {"l3_chapel", 4822, Action::Use, {4835}, -1, {{4834, Action::Weigh}, {4834, Action::Weigh}, {4819, Action::Use},
                                                         {4819, Action::Use}, {4822, Action::Use}, {4822, Action::Use}}}},
        {3, {"l3_chamberrockhall", 4617, Action::Use, {4528}}},          // electric switch -> secret door
        {3, {"l3_main_hall", 4128, Action::Enter, {}, 4}},               // 160_man_shot, 170_man_exit -> chapter 4
        {4, {"l4_ballcourt", 6502, Action::Hang, {6505}}},               // pole 6503 in pole lever 6502, hung on -> door joint
        {4, {"l4_traprooms", 5884, Action::Push, {}}},                   // grapple push block
        // the Xibalba exit switch, the plane of 190_mex (6410 -> 6389), then the chapter end 5483. The switch is locked until
        // the key 5695 is in keyhole 6501 (its vt 20 (1) -> 5469 vt 62 -> modifiable 7 (1); the key's way here is
        // known_gaps/ch15_ballcourt_exit_key): the keyhole's handler stands in for it.
        {4, {"l4_ballcourt", 5468, Action::Enter, {}, 5, {{5469, Action::Use}, {6410, Action::Enter}}, {}, {{6501, 20, {1}}}}},
        {5, {"l5_valaskjalf_entry", 7228, Action::Use, {7227}}},         // switch -> reward door
        // silver lever (uber event 709 -> vt 55) -> reward door, only while switch 7192's graph state (modifiable 8) is not "on"
        {5, {"l5_valaskjalf_entryb", 7188, Action::Use, {7187}}},
        {5, {"l5_valaskjalf", 7010, Action::Enter, {6974}}},             // falling bridge breaks its joints (multibody 59)
        {5, {"l5_valaskjalf", 6866, Action::Enter, {}, 6}},              // chapter end 6846
        {6, {"l6_ship_engine_hall", 7565, Action::Enter, {}, 7}},        // chapter end 1387
    };
    return cases;
}

// The ending (chapter 7 -> the epilogue) in `w` (l7_yggdrasil_end loaded): l7_yggdrasil_end's dispatcher 8360 counts the
// buttresses broken in the Natla fight (A from 320_hel_boss's end, B / C / D from the buttress mounts' vt 54), each
// revealed by a camera; C's reveal plays 330_hel_thralls, the last one runs vt 66 -> vt 67
// "AllButtressesBroken_BreakGun" -> 340_hel_endgame; its end warps Lara to l7_monastery (instance 26 on 8138) and plays
// 342_hel_endgame, whose end makes the end game save (uisavemenu 6) and plays the credits movie (unlockablemovie 3):
// ou-game's ending. Played as in the game: no handler is called directly.
void playEnding(const cdc::BigfileSet& bf, game::World& w) {
    std::vector<std::string> played;
    w.onCinematic = [&](const std::string& name, bool levelEnd) {
        played.push_back(name);
        EXPECT_FALSE(levelEnd) << name;
    };
    std::vector<std::string> movies;
    const auto run = [&](int ticks) {
        for (int i = 0; i < ticks; ++i) {
            w.tick({});
            for (auto& m : w.script().takeMovies()) movies.push_back(std::move(m));
        }
    };
    run(60);
    const uint32_t saves = w.autosaveRequests();
    // Buttress A: Lara enters the arena volume 8303, whose vt 72 plays 320_hel_boss (8261); its end breaks A (8360
    // vt 62). The fight's start and the pushed Thor towers lock the buttress mounts B-D (anim graph state 2:
    // modifiable 7 (1), then the towers' state 2 event's modifiable 4 (2)).
    const auto* arena = w.script().find(8303);
    ASSERT_TRUE(arena);
    place(w, arena->pos, 0);
    run(60 * 60);
    // The fight's start retracts the Thor towers 8398-8400 on their joint motors (command 0; trigger 14 at the bottom,
    // state 3). Lara pushes each back out along its prismatic joint until it enters [1074.6, 1137.8): trigger 14, state
    // 2, whose event ("block_pushed") locks its mount (modifiable 4 (2)).
    for (const int32_t tower : {8398, 8399, 8400}) {
        ASSERT_TRUE(w.uberState(tower));
        EXPECT_EQ((*w.uberState(tower))[0], 3u) << "tower " << tower << " retracted";
        EXPECT_TRUE(pushUber(bf, w, tower, 0, 0, 20 * 60)) << "tower " << tower << " gripped";
        EXPECT_EQ((*w.uberState(tower))[0], 2u) << "tower " << tower << " pushed out";
    }
    run(600); // the last tower's reveal camera (about 7 s from its lock) is over
    const auto graphState = [&](int32_t uid) {
        const auto* o = w.script().find(uid);
        return o && o->graph && o->graph->set->graph ? int(o->graph->set->graph->states[size_t(o->graph->state)].index) : -1;
    };
    // B, C, D: Lara uses each locked mount at its node: the mount's one engagement record [O ar_ani_buttress_mount: kind
    // 8, a sphere of r 474.1 at HInfo marker 13], 686 units beyond the end bone (bone 2, 8041 units out from the intro
    // on the trunk) and so ~8727 from the trunk. Her press reaches the mount only inside that record (World::engagedUse):
    // at the end bone it does nothing. Stimulus 1: transition 3 "break" -> state 3; vt 20 sends buttress_mount_broken
    // and the mount's vt 54 tells dispatcher 8360. Each reveal camera runs ~7 s.
    game::Actions use;
    use.interact = true;
    for (const int32_t mount : {8362, 8363, 8364}) {
        const auto* m = w.script().find(mount);
        ASSERT_TRUE(m && m->graph);
        EXPECT_EQ(graphState(mount), 2) << "mount " << mount << " locked";
        const auto points = script::Runtime::usePoints(*m);
        ASSERT_EQ(points.size(), 3u);
        const auto centres = w.engagementCentres(mount, 8);
        ASSERT_EQ(centres.size(), 1u) << "mount " << mount << " has one use record";
        EXPECT_GT(glm::length(glm::vec2(centres[0] - m->pos)), 8500.0f) << "used at its node, not on the trunk";
        EXPECT_GT(glm::length(glm::vec2(centres[0] - points[2])), 600.0f) << "beyond the end bone";
        place(w, points[2], 0);
        EXPECT_NE(w.engaged().uid, mount) << "the end bone is outside the record";
        w.tick(use);
        run(30);
        EXPECT_EQ(graphState(mount), 2) << "mount " << mount << " out of reach";
        vec3 at = centres[0];
        if (const auto floor = w.collision().groundProbe(at + vec3(0, 0, 300), 1000, 0x0F)) at.z = floor->point.z;
        place(w, at, 0);
        EXPECT_EQ(w.engaged().uid, mount) << "inside the record";
        w.tick(use);
        run(1200);
        EXPECT_EQ(graphState(mount), 3) << "mount " << mount << " broken";
    }
    EXPECT_EQ(played, (std::vector<std::string>{"320_hel_boss", "330_hel_thralls", "340_hel_endgame", "342_hel_endgame"}));
    EXPECT_EQ(w.currentUnit().data.name, "l7_monastery");
    EXPECT_GT(w.autosaveRequests(), saves) << "the end game save";
    EXPECT_EQ(movies, std::vector<std::string>{"credits"});
    for (const int32_t uid : {8263, 8138, 8360, 8401}) // their handlers run to the end (8401: uberobjectbase 3)
        for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, uid) << key.second;
    w.onCinematic = nullptr; // `played` ends here
}

} // namespace

// Every candidate gate of every critical-path unit, found from the data, run once: switches / levers, push blocks,
// mounted grapple targets, pressure plates, and trigger volumes / planes linked to a door, uber object, physics
// object or cinematic. Measurement only (OU_PROGRESSION_SURVEY=1): the per-gate table in docs/PROGRESSION.md.
TEST(ProgressionReal, GateSweep) {
    if (!gameDir() || !std::getenv("OU_PROGRESSION_SURVEY")) GTEST_SKIP() << "OU_GAME_DIR and OU_PROGRESSION_SURVEY not set";
    const cdc::BigfileSet bf(gameDir());
    std::map<std::string, game::UnitData> cache;
    const game::UnitLoader load = [&](const std::string& n) {
        auto& d = cache[n];
        if (!d.drm) d = game::loadUnitData(bf, n);
        return d;
    };
    const auto anims = game::loadLaraAnims(bf);
    const char* only = std::getenv("OU_PROGRESSION_UNIT");
    const char* gateOnly = std::getenv("OU_PROGRESSION_GATE"); // one trigger uid
    int pass = 0, total = 0;
    std::map<std::string, int> excused;
    for (size_t c = 0; c < chapterPaths().size(); ++c)
        for (const auto& unit : chapterPaths()[c]) {
            if (only && unit.find(only) == std::string::npos) continue;
            std::vector<Gate> gates;
            std::map<int32_t, std::string> names;
            {
                game::World w(load, unit, anims);
                w.script().setBigfile(&bf);
                w.tick({});
                const auto& rt = w.script();
                std::set<int32_t> mounted;
                for (const auto& u : w.units())
                    if (u.data.name == unit)
                        for (const auto& gr : u.data.grapples)
                            if (gr.kind == game::GrappleKind::Mounted) mounted.insert(gr.uid);
                for (const auto& o : rt.objects()) {
                    if (o.unit != unit || o.name.starts_with("fx_") || o.name.starts_with("puzzle_cheat")) continue;
                    names[o.uid] = o.name;
                    std::vector<int32_t> targets;
                    for (const auto& [vt, ts] : o.links)
                        for (const int32_t id : ts)
                            if (const auto* to = rt.find(id); to && significant(*to) && id != o.uid &&
                                                              std::find(targets.begin(), targets.end(), id) == targets.end())
                                targets.push_back(id);
                    Action a;
                    if (w.slide(o.uid)) { // a body free on the floor: push blocks (and the Thor pillars, which ask for the gear)
                        gates.push_back({unit, o.uid, Action::Push, {}});
                        continue;
                    }
                    if (mounted.contains(o.uid)) a = Action::Pull;
                    else if (o.kind == script::Kind::Switch) a = Action::Use;
                    else if (o.name.find("plate") != std::string::npos) a = Action::Step;
                    else if (o.kind == script::Kind::Volume || o.kind == script::Kind::Plane) a = Action::Enter;
                    else continue;
                    if (targets.empty() && a != Action::Pull) continue;
                    gates.push_back({unit, o.uid, a, targets});
                }
            }
            for (const auto& g : gates) {
                if (gateOnly && g.trigger != std::atoi(gateOnly)) continue;
                const auto r = runGate(bf, load, anims, g, int(c));
                ++total, pass += r.pass, excused[r.excused] += !r.pass;
                std::printf("ch%zu %-26s %-5s %5d %-36s %s ->", c, unit.c_str(), actionName(g.action), g.trigger,
                            names[g.trigger].c_str(), r.pass ? "PASS" : r.excused.empty() ? "FAIL" : r.excused.c_str());
                for (auto id : r.changed) std::printf(" +%d", id);
                for (auto id : r.unchanged) std::printf(" -%d", id);
                if (r.chapter != int(c)) std::printf(" chapter->%d", r.chapter);
                if (!r.failure.empty()) std::printf(" [%s]", r.failure.c_str());
                if (!r.calls.empty()) std::printf(" calls %s", r.calls.c_str());
                std::printf("\n");
                std::fflush(stdout);
            }
        }
    std::printf("== gates passed %d / %d; not passed:", pass, total);
    for (const auto& [why, n] : excused) std::printf(" %s %d", why.empty() ? "FAIL" : why.c_str(), n);
    std::printf("\n");
}

// Map survey: portal graph + script-named units per chapter prefix, and per unit the interactive / gating objects with
// their static links. Measurement only (the table in docs/PROGRESSION.md was written from it).
TEST(ProgressionReal, Survey) {
    if (!gameDir() || !std::getenv("OU_PROGRESSION_SURVEY")) GTEST_SKIP() << "OU_GAME_DIR and OU_PROGRESSION_SURVEY not set";
    const cdc::BigfileSet bf(gameDir());
    const auto all = unitNames(bf);
    std::map<std::string, game::UnitData> cache;
    const auto load = [&](const std::string& n) -> game::UnitData& {
        auto& d = cache[n];
        if (!d.drm) d = game::loadUnitData(bf, n);
        return d;
    };
    const auto anims = game::loadLaraAnims(bf);
    const char* only = std::getenv("OU_PROGRESSION_UNIT");
    for (const auto& name : all) {
        if (only && name.find(only) == std::string::npos) continue;
        const auto& u = load(name);
        std::printf("== %s\n  portals:", name.c_str());
        for (const auto& p : u.portals) std::printf(" %s(%d)", p.toUnit.c_str(), p.toStreamId);
        std::printf("\n");
        const auto strings = [&](uint32_t sid) { return game::scriptStrings(*u.drm, sid); };
        for (const auto& in : formats::parseUnit(*u.drm).intros) {
            if (!in.scriptId) continue;
            std::string units;
            for (const auto& s : strings(in.scriptId))
                if (s != name && std::find(all.begin(), all.end(), s) != all.end()) units += " " + s;
            if (!units.empty()) std::printf("  intro %d names units:%s\n", in.uniqueId, units.c_str());
        }
        for (const auto& [uid, st] : u.chapterLinks) {
            std::printf("  level end %d ->", uid);
            for (const auto& s : st) std::printf(" %s", s.c_str());
            std::printf("\n");
        }
        for (const auto& [uid, stream] : u.cinematics) std::printf("  cinematic %d = %s\n", uid, stream.c_str());
        for (const auto& s : u.drm->sections) {
            if (s.type != cdc::SectionType::Script) continue;
            std::string units;
            for (const auto& n : strings(s.id))
                if (n != name && std::find(all.begin(), all.end(), n) != all.end()) units += " " + n;
            if (!units.empty()) std::printf("  script section %u names units:%s\n", s.id, units.c_str());
        }
        game::World w(game::UnitLoader(load), name, anims, game::Spawn{{0, 0, -1e6f}, 0});
        w.script().setBigfile(&bf);
        w.tick({});
        for (const auto& o : w.script().objects()) {
            if (o.unit != name) continue;
            const bool gate = o.kind == script::Kind::Switch || o.kind == script::Kind::Door || o.name.find("_pu_") != std::string::npos ||
                              o.name.find("_uo_") != std::string::npos || o.name.find("lever") != std::string::npos ||
                              o.name.find("plate") != std::string::npos || o.name.find("cinematic") != std::string::npos ||
                              o.name.find("grapple") != std::string::npos || o.name.find("_rb_") != std::string::npos ||
                              o.name.find("puzzle") != std::string::npos || o.name.find("door") != std::string::npos;
            if (!gate && !std::getenv("OU_PROGRESSION_ALL")) continue; // OU_PROGRESSION_ALL: every scripted object
            std::printf("  %-8s %5d %-40s (%.0f %.0f %.0f)", kindName(o.kind), o.uid, o.name.c_str(), o.pos.x, o.pos.y, o.pos.z);
            for (const auto& [vt, ts] : o.links) {
                std::printf(" vt%d:", vt);
                for (auto t : ts) {
                    const auto* to = w.script().find(t);
                    std::printf(" %d%s%s", t, to ? "=" : "", to ? to->name.c_str() : "");
                }
            }
            std::printf("\n");
        }
    }
}

// Bytecode dump of intro scripts (type chain to the native base): OU_PROGRESSION_DUMP="unit:uid,uid,...". Research aid
// for the gate fixes (opcode names: cdcEngineDXHR ByteCodeEnum.h).
TEST(ProgressionReal, DumpScripts) {
    const char* spec = std::getenv("OU_PROGRESSION_DUMP");
    if (!gameDir() || !spec) GTEST_SKIP() << "OU_GAME_DIR and OU_PROGRESSION_DUMP not set";
    static const char* const ops[] = {
        "NOP", "POP", "PUSH", "PUSHI", "PUSHI8", "PUSHC", "PUSHL8", "PUSHL16", "PUSHL32", "PUSHLA", "PUSHLR", "PUSHS",
        "PUSHS8", "PUSHS16", "PUSHS32", "PUSHSA", "PUSHSR", "PUSHM8", "PUSHM16", "PUSHM32", "PUSHMA", "PUSHMR", "PUSHT8",
        "PUSHT16", "PUSHT32", "PUSHTA", "PUSHTR", "DREF8", "DREF16", "DREF32", "DREFA", "DREFR", "DREFD", "BOUNDS",
        "DBOUNDS", "MAP8", "MAP16", "MAP32", "MAPA", "MAPR", "MAPG", "IMAP8", "IMAP16", "IMAP32", "IMAPA", "IMAPR",
        "MOVE8", "MOVE32", "MOVER", "MOVEC", "MOVEM", "MOVED", "MOVEU", "MOVET", "MOVEN", "MOVEAR", "MOVEAC", "MOVEAM",
        "MOVEAD", "MOVEAU", "MOVEAT", "NEGI", "ADDI", "SUBI", "MULI", "DIVI", "MODI", "LTI", "LTEQI", "EQI", "EQI8",
        "NEGF", "ADDF", "SUBF", "MULF", "DIVF", "LTF", "LTEQF", "EQF", "EQC", "NOTB", "ANDB", "ORB", "XORB", "AND", "OR",
        "XOR", "SHL", "SHR", "INV", "FTOI", "FTOB", "ITOF", "ITOB", "BTOI", "BTOF", "CTOI", "CTOF", "CTOB", "JMP", "JMPF",
        "CALLU", "CALL1", "CALL2", "CALL3", "CALL4", "CALL5", "SSEQU", "SSEQ1", "SSEQ2", "SSEQ3", "SSEQ4", "SSEQ5",
        "PSEQU", "PSEQ1", "PSEQ2", "PSEQ3", "PSEQ4", "PSEQ5", "START", "TSSTART", "TPSTART", "TEND", "RET", "SLEEP",
        "STATE", "ISTYPE", "NEW", "WAIT", "PUSHD8", "PUSHD16", "PUSHD32", "PUSHDA", "MOVEP"};
    const cdc::BigfileSet bf(gameDir());
    const std::string s(spec);
    const std::string unit = s.substr(0, s.find(':'));
    const auto drm = cdc::parseDrm(*bf.read("pc-w\\" + unit + ".drm"));
    std::vector<script::ScriptType> types;
    for (uint32_t i = 0; i < drm.sections.size(); ++i)
        if (drm.sections[i].type == cdc::SectionType::Script) types.push_back(script::parseScriptType(drm, i));
    auto program = std::make_shared<script::vm::Program>(types);
    std::map<int32_t, uint32_t> scriptOf;
    if (drm.sections.at(0).type == cdc::SectionType::General) // generalbank etc. have no unit
        for (const auto& in : formats::parseUnit(drm).intros) scriptOf[in.uniqueId] = in.scriptId;
    std::set<uint32_t> shown;
    std::function<void(uint32_t)> dump = [&](uint32_t id) {
        for (; id && shown.insert(id).second; id = program->type(id) ? program->type(id)->superId : 0) {
            const auto* t = program->type(id);
            if (!t) break;
            std::printf("type %u super %u %s size %u\n", t->id, t->superId, t->nativeName.c_str(), t->size);
            if (!t->prototypes.empty()) {
                std::printf("  prototypes:");
                for (const int16_t vt : t->prototypes) std::printf(" %d", vt);
                std::printf("\n");
            }
            if (!t->nativeName.empty()) break;
            for (size_t i = 0; i < t->states.size(); ++i)
                if (const auto* f = program->method(t->states[i])) std::printf("  state %zu -> fn %u\n", i, program->functionIndex(f));
            for (const auto& m : t->members)
                std::printf("  member +%u type %u ref %u(%s)%s%s%s\n", m.offset, m.type, m.typeId, program->nativeName(m.typeId),
                            m.init ? (" init " + std::to_string(int32_t(*m.init)) + (m.init2 ? " " + std::to_string(int32_t(*m.init2)) : "")).c_str() : "",
                            m.initText.empty() ? "" : " text ", m.initText.c_str());
            for (size_t f = 0; f < t->functions.size(); ++f) {
                const auto& fn = t->functions[f];
                std::printf("  fn %zu vt %d args %u locals %u%s\n", f, fn.vtIndex, fn.argCount, fn.localCount, fn.native ? " native" : "");
                for (const auto& in : fn.code) {
                    std::printf("    %4u %-8s %d", in.word, in.op < std::size(ops) ? ops[in.op] : "?", in.arg);
                    if (in.op == script::kOpPush) std::printf(" imm 0x%X", in.imm);
                    if (!in.text.empty()) std::printf(" \"%s\"", in.text.c_str());
                    if (in.ref) std::printf(" ref %u", in.ref);
                    for (const auto& p : in.ptrs)
                        if (const auto* c = program->method(p))
                            std::printf(" -> type %u fn %u vt %d%s%s", program->owner(c), program->functionIndex(c), c->vtIndex,
                                        c->native ? " native " : "", c->native ? program->nativeName(program->owner(c)) : "");
                    std::printf("\n");
                }
            }
        }
    };
    if (s.substr(s.find(':') + 1) == "*") { // every intro script and every other type of the unit
        for (const auto& [uid, sid] : scriptOf)
            if (sid) std::printf("=== intro %d script %u\n", uid, sid), dump(sid);
        for (const auto& t : types) std::printf("=== type %u\n", t.id), dump(t.id);
        return;
    }
    for (size_t pos = s.find(':') + 1; pos < s.size();) {
        const size_t comma = std::min(s.find(',', pos), s.size());
        const int32_t uid = std::stoi(s.substr(pos, comma - pos));
        pos = comma + 1;
        std::printf("=== intro %d script %u\n", uid, scriptOf[uid]);
        dump(scriptOf[uid]);
    }
}

// Critical-path gates that must open (docs/PROGRESSION.md, status "pass"): per gate a fresh World of its unit, the original
// interaction, then the gated effect. Chapter ends assert the chapter change.
TEST(ProgressionReal, CriticalGates) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    std::map<std::string, game::UnitData> cache;
    const game::UnitLoader load = [&](const std::string& n) {
        auto& d = cache[n];
        if (!d.drm) d = game::loadUnitData(bf, n);
        return d;
    };
    const auto anims = game::loadLaraAnims(bf);
    const char* only = std::getenv("OU_PROGRESSION_GATE"); // research: one gate
    for (const auto& c : criticalGates()) {
        if (only && std::atoi(only) != c.gate.trigger) continue;
        const auto r = runGate(bf, load, anims, c.gate, c.chapter);
        EXPECT_TRUE(r.pass) << c.gate.unit << " gate " << c.gate.trigger << " chapter " << r.chapter << " " << r.failure;
    }
}

// Runs chapter `chapter`'s critical gates in route order in `w`, the scripts' state carried from gate to gate; a level
// load (World::enterUnit) stands in for the walk between gates.
void runRoute(game::World& w, int chapter) {
    for (const auto& c : criticalGates()) {
        if (c.chapter != chapter) continue;
        ASSERT_EQ(w.chapter, c.chapter) << "before " << c.gate.unit << " gate " << c.gate.trigger;
        if (w.currentUnit().data.name != c.gate.unit) w.enterUnit(c.gate.unit, std::nullopt);
        const auto r = runGateIn(w, c.gate, c.chapter);
        EXPECT_TRUE(r.pass) << c.gate.unit << " gate " << c.gate.trigger << " chapter " << r.chapter << " " << r.failure;
        if (const char* last = std::getenv("OU_PROGRESSION_GATE"); last && std::atoi(last) == c.gate.trigger) return;
    }
}

// Each chapter's critical gates in one World started at the chapter (World::startChapter), as CriticalPathInOrder
// but per chapter (OU_PROGRESSION_CHAPTER=n: that one): the carried state of one chapter without the whole game's run
// time (~2.5 min for all seven).
TEST(ProgressionReal, CriticalPathPerChapter) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    std::map<std::string, game::UnitData> cache;
    const game::UnitLoader load = [&](const std::string& n) {
        auto& d = cache[n];
        if (!d.drm) d = game::loadUnitData(bf, n);
        return d;
    };
    const auto anims = game::loadLaraAnims(bf);
    const char* only = std::getenv("OU_PROGRESSION_CHAPTER");
    for (int chapter = 0; chapter <= 6; ++chapter) {
        if (only && std::atoi(only) != chapter) continue;
        SCOPED_TRACE("chapter " + std::to_string(chapter));
        game::World w(load, std::string(game::kChapters[size_t(chapter)].unit), anims);
        w.script().setBigfile(&bf);
        w.startChapter(chapter);
        runRoute(w, chapter);
    }
}

// Chapter 2 with the yacht driven away from its anchorage first (src/game/Boat.cpp): the chapter's gates and its end
// (volume 2564 -> 110_tha_yachtexit -> chapter 3) work as with the yacht at anchor, and the yacht is where she left it
// when the route comes back to the bay.
TEST(ProgressionReal, Chapter2EndsWithTheYachtDrivenAway) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    std::map<std::string, game::UnitData> cache;
    const game::UnitLoader load = [&](const std::string& n) {
        auto& d = cache[n];
        if (!d.drm) d = game::loadUnitData(bf, n);
        return d;
    };
    game::World w(load, std::string(game::kChapters[2].unit), game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    // The yacht in the bay: from the bay's checkpoint 3831 on the north shore's ledge (the route's level loads relocate
    // the bay's unit in the world, tru.exe 0x5D13E0 STREAM_HookUnitPortalsBySignal).
    const auto inTheBay = [&]() -> std::optional<vec3> {
        const auto f = w.boatFrame(2566);
        const auto* ledge = w.script().find(3831);
        return f && ledge ? std::optional(vec3((*f)[3]) - ledge->pos) : std::nullopt;
    };
    std::optional<vec3> atTheEnd; // ... when the chapter's end cinematic starts
    w.onCinematic = [&](const std::string& name, bool) { // as runGateIn: cinematics end at once
        if (name == "110_tha_yachtexit") atTheEnd = inTheBay();
    };
    w.startChapter(2);
    for (int i = 0; i < 60; ++i) w.tick({});
    place(w, {-36562, -16722, 140}, glm::radians(-135.2f)); // the foot of the saloon's helm steps
    auto plan = app::Autopilot::parse("wait 0.5\npress interact\nwait 1\nsail -30000 -22000 1500\nwait 4\npress interact\nwait 1\n");
    for (uint64_t i = 0; i < 60 * 60 && !plan.done(); ++i) w.tick(plan.step(i, w));
    ASSERT_TRUE(plan.done() && !plan.failed()) << plan.failure();
    const auto left = inTheBay();
    ASSERT_TRUE(left);
    EXPECT_GT(glm::distance(*left, vec3(-36434, -16567, -162) - vec3(-23809, -3905, 158)), 5000.0f) << "the yacht left its anchorage";
    w.script().playerJumped(); // the route's first level load is no walk through the trigger planes between here and there
    runRoute(w, 2);
    EXPECT_EQ(w.chapter, 3);
    ASSERT_TRUE(atTheEnd) << "110_tha_yachtexit played with the bay loaded";
    EXPECT_LT(glm::distance(glm::vec2(*atTheEnd), glm::vec2(*left)), 400.0f) << "the yacht stayed where she left it";
}

// The whole game in one World, as a player walks it: every chapter's route (runRoute), each chapter end starting the
// next chapter (World::startChapter); chapter 7 ends with the Natla fight and the credits (playEnding).
TEST(ProgressionReal, CriticalPathInOrder) {
    // ~5 min; opt-in (CriticalPathPerChapter, in the suite, covers each chapter).
    if (!gameDir() || !std::getenv("OU_PROGRESSION_ROUTE")) GTEST_SKIP() << "OU_GAME_DIR and OU_PROGRESSION_ROUTE not set";
    const cdc::BigfileSet bf(gameDir());
    std::map<std::string, game::UnitData> cache;
    const game::UnitLoader load = [&](const std::string& n) {
        auto& d = cache[n];
        if (!d.drm) d = game::loadUnitData(bf, n);
        return d;
    };
    game::World w(load, std::string(game::kChapters[0].unit), game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.chapter = 0;
    for (int chapter = 0; chapter <= 6; ++chapter) runRoute(w, chapter);
    ASSERT_EQ(w.chapter, 7);
    w.enterUnit("l7_yggdrasil_end", std::nullopt);
    playEnding(bf, w);
}

// Chapter 6's ship hall doors (l6_ship_upper_hallway_a/b) have no script, so their volumes' door calls do nothing (the
// ISTYPE on the door fails); they stand open for the walk through the ship.
TEST(ProgressionReal, ChapterSixShipDoorsOpen) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    for (const auto& [unit, doors] : {std::pair{"l6_ship_upper_hallway_a", std::vector{7642, 7643}},
                                      std::pair{"l6_ship_upper_hallway_b", std::vector{7621}}}) {
        game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), unit, anims);
        w.script().setBigfile(&bf);
        w.tick({});
        for (const int32_t uid : doors) {
            const auto* d = w.script().find(uid);
            ASSERT_TRUE(d) << unit << " " << uid;
            EXPECT_EQ(d->state, 2) << unit << " door " << uid;
        }
    }
}

// Research: hex dump of an object DRM's ObjectBase section (`*` = relocated pointer), OU_UBER_DUMP=<object>.
TEST(ProgressionReal, UberDump) {
    const char* name = std::getenv("OU_UBER_DUMP");
    if (!gameDir() || !name) GTEST_SKIP();
    const cdc::BigfileSet bf(gameDir());
    const auto drm = cdc::parseDrm(*bf.read(std::string("pc-w\\") + name + ".drm"));
    const auto& ob = drm.sections[*formats::objectBaseSection(drm)];
    std::printf("size %zu rec %u ptr50 %d\n", ob.data.size(), cdc::internalPointer(ob, 0xC8).value_or(0), int(cdc::internalPointer(ob, 0x50).value_or(-1)));
    for (uint32_t o = 0; o + 4 <= ob.data.size(); o += 4) {
        uint32_t v;
        std::memcpy(&v, ob.data.data() + o, 4);
        const auto p = cdc::internalPointer(ob, o);
        if (o % 32 == 0) std::printf("\n%05X:", o);
        if (p) std::printf(" *%05X", *p);
        else std::printf(" %08X", v);
    }
    std::printf("\n");
    const auto phys = physics::loadObjectPhysics(drm);
    if (phys.jointLimit) std::printf("joint limit %g..%g\n", phys.jointLimit->lo, phys.jointLimit->hi);
    for (const auto& m : phys.markers)
        std::printf("marker %g %g %g rot %g %g %g kind %u link %d\n", m.pos.x, m.pos.y, m.pos.z, m.rot.x, m.rot.y, m.rot.z, m.kind, m.link);
}

// Research: a script object's fields after its first tick, OU_OBJ_FIELDS=<unit>:<uid> (uid 0: list every object).
TEST(ProgressionReal, ObjectFields) {
    const char* spec = std::getenv("OU_OBJ_FIELDS");
    if (!gameDir() || !spec) GTEST_SKIP();
    const cdc::BigfileSet bf(gameDir());
    const std::string s(spec);
    const auto anims = game::loadLaraAnims(bf);
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), s.substr(0, s.find(':')), anims);
    w.script().setBigfile(&bf);
    w.tick({});
    if (std::stoi(s.substr(s.find(':') + 1)) == 0)
        for (const auto& x : w.script().objects())
            std::printf("%d %s kind %d at %.0f %.0f %.0f\n", x.uid, x.name.c_str(), int(x.kind), x.pos.x, x.pos.y, x.pos.z);
    const auto* o = w.script().find(std::stoi(s.substr(s.find(':') + 1)));
    if (!o) return;
    std::printf("%s kind %d joint %d uber %d\n", o->name.c_str(), int(o->kind), o->joint ? int(o->joint->ranges.size()) : -1,
                w.uberState(o->uid) ? 1 : 0);
    for (const auto& [k, v] : o->script->fields) std::printf("+%u %08X\n", k, v);
}

// The `sa_ei_grapple_wall*` / `sa_ei_grapple_mounted` uber objects (docs/PROGRESSION.md, docs/GAMEPLAY.md "Grapple")
// are swing / wall-run anchors, not pull gates: model 1 (section 0) swivels on a free +-50 degree hinge. At rest it
// hangs at its limit under gravity: the section instance's origin moved as tru.exe's (under Wine, l2_towerconnector
// 2043 / 2042 / 2005: (-79.6, 0, 27.5), (34.3, 0, 81.6), (0, -43.2, 77.4)). Volume 2038 switches 2042 off as a grapple
// target while Lara is inside (command 1 -> state 1, action 0x1A); the rope turns a handle toward Lara.
TEST(ProgressionReal, GrappleHandlesSwivel) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    const struct { const char* unit; int32_t uid; game::GrappleKind kind; } kinds[] = {
        {"l2_towerconnector", 2043, game::GrappleKind::Wall}, {"l2_norsehub", 2393, game::GrappleKind::Ceiling},
        {"l2_norsehub", 2382, game::GrappleKind::Wall},        {"l2_norsehall", 2457, game::GrappleKind::Wall},
        {"l2_maproom", 2595, game::GrappleKind::Wall},         {"l2_puzzleroom", 2982, game::GrappleKind::Mounted},
        {"l4_trailstart", 6695, game::GrappleKind::Mounted},
    };
    for (const auto& k : kinds) {
        const auto u = load(k.unit);
        const auto g = std::ranges::find(u.grapples, k.uid, &game::GrappleTarget::uid);
        ASSERT_NE(g, u.grapples.end()) << k.uid;
        EXPECT_EQ(int(g->kind), int(k.kind)) << k.unit << " " << k.uid;
    }
    game::World w(load, "l2_towerconnector", game::loadLaraAnims(bf), game::Spawn{{0, 0, -1e6f}, 0});
    w.script().setBigfile(&bf);
    for (int i = 0; i < 180; ++i) w.tick({});
    const auto sag = [&](int32_t uid) { // world displacement of section 0's origin
        const auto* o = w.script().find(uid);
        const auto body = o ? w.uberSectionBody(uid, 0) : std::nullopt;
        if (!body) return vec3(1e9f);
        const glm::mat3 r(glm::rotate(glm::mat4(1), o->rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), o->rot.y, {0, 1, 0}) *
                          glm::rotate(glm::mat4(1), o->rot.z, {0, 0, 1}));
        return r * vec3((*body)[3]);
    };
    for (const auto& [uid, tru] : {std::pair{2043, vec3(-79.6f, 0, 27.5f)}, {2042, vec3(34.3f, 0, 81.6f)}, {2005, vec3(0, -43.2f, 77.4f)}}) {
        const vec3 d = sag(uid);
        EXPECT_LT(glm::distance(d, tru), 8.0f) << uid << " sagged by " << d.x << " " << d.y << " " << d.z;
    }
    const auto* volume = w.script().find(2038);
    ASSERT_TRUE(volume);
    EXPECT_FALSE(w.uberGrappleOff(2042));
    place(w, volume->pos - vec3(0, 0, script::kTestPointHeight), 0);
    for (int i = 0; i < 10; ++i) w.tick({});
    EXPECT_TRUE(w.uberGrappleOff(2042)) << "in volume 2038";
    place(w, volume->pos + vec3(0, 0, 5000), 0);
    for (int i = 0; i < 10; ++i) w.tick({});
    EXPECT_FALSE(w.uberGrappleOff(2042)) << "out of volume 2038";
    // Roped level with handle 2043, 800 out from its wall (model +Z): the rope pulls it up off its limit.
    const auto* h = w.script().find(2043);
    const auto* joint = w.uberJoint(2043, 0);
    ASSERT_TRUE(h && joint);
    const float rest = joint->x;
    const glm::mat3 r(glm::rotate(glm::mat4(1), h->rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), h->rot.y, {0, 1, 0}) *
                      glm::rotate(glm::mat4(1), h->rot.z, {0, 0, 1}));
    place(w, h->pos + r * vec3(0, 0, 800) - vec3(0, 0, 400), 0);
    const auto unhooked = save::capture(w);
    std::vector<float> inFlight;
    w.attachGrapple(h->pos, 2043, game::GrappleKind::Wall);
    ASSERT_EQ(w.player().state().state, game::State::GrappleThrow);
    for (int i = 0; i < 60 && !w.player().state().grappleContact(); ++i) {
        inFlight.push_back(w.uberJoint(2043, 0)->x);
        w.tick({});
    }
    ASSERT_EQ(w.player().state().grappleContact(), 2043);
    for (int i = 0; i < 15; ++i) w.tick({});
    EXPECT_GT(std::abs(w.uberJoint(2043, 0)->x - rest), glm::radians(10.0f)) << "rest " << glm::degrees(rest);
    // The unloaded handle still oscillates under gravity. Compare the same ticks without a throw.
    save::apply(unhooked, w);
    ASSERT_GT(inFlight.size(), 1u);
    for (size_t i = 0; i < inFlight.size(); ++i) {
        EXPECT_FLOAT_EQ(w.uberJoint(2043, 0)->x, inFlight[i]) << "hook in flight on tick " << i;
        w.tick({});
    }
}

// l3_chapel shadow pillars (uber 4837, docs/PROGRESSION.md): wall switches turn pillar sections 0-3 through positions
// a -> b -> c -> d; the solver section 4 follows them by condition lists; lined up (all at a) it reaches "solved", whose
// event makes the pillars' script open the shadow door 4835.
TEST(ProgressionReal, ChapelShadowPillars) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l3_chapel", anims);
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 300; ++i) w.tick({}); // the pillars rise (command 4): sections at a, c, b, a
    const auto* u = w.uberState(4837);
    ASSERT_TRUE(u);
    ASSERT_EQ(u->size(), 6u);
    EXPECT_EQ(*u, (std::vector<uint32_t>{0, 2, 1, 0, 0, 1}));
    const auto use = [&](int32_t sw) {
        placeToUse(w, sw);
        game::Actions a;
        a.interact = true;
        for (int i = 0; i < 10; ++i) w.tick(a);
        for (int i = 0; i < 300; ++i) w.tick({});
    };
    // The door (ma_rb_shadow_door_b) has no animation in its uber data: its halves (sections 3 / 4, models 4 / 3) slide
    // down on prismatic joints 6 / 7 (axis Z), whose motors and limits its commands (trigger 16) switch (states 1:
    // limit -1896..3, motor -10.5 per frame); model 0 (section 1) is the frame and stays.
    const auto half = [&](int32_t j) { const auto* p = w.uberJoint(4835, j); return p ? p->x : 0.0f; };
    ASSERT_TRUE(w.script().find(4835));
    const float left = half(6), right = half(7);
    // The switches are locked while the dais plate 4834 is up (constructor -> vt 61 -> modifiable 7 (2)): a pull is a
    // failed try. The plate's vt 54 (pressed: the two blocks on it) frees them (vt 60 -> 7 (1)) [O bytecode].
    use(4819);
    EXPECT_EQ((*u)[1], 2u) << "locked: section 1 stays at c";
    w.script().call(4834, 54);
    for (int i = 0; i < 30; ++i) w.tick({});
    for (const int32_t sw : {4819, 4819}) use(sw); // section 1: c -> d -> a
    EXPECT_EQ((*u)[1], 0u);
    EXPECT_EQ((*u)[4], 2u); // sections 1 and 3 lined up: "left solved"
    for (const int32_t sw : {4822, 4822, 4822}) use(sw); // section 2: b -> c -> d -> a
    EXPECT_EQ(*u, (std::vector<uint32_t>{0, 0, 0, 0, 1, 1}));
    // The shadows count in the fire's light: lit by the pressed plate, the lined-up pillars open the door at once.
    for (int i = 0; i < 600; ++i) w.tick({});
    EXPECT_LT(half(6), left - 1000.0f) << "the left half sinks";
    EXPECT_LT(half(7), right - 1000.0f) << "the right half sinks";
}

// Uber sections play their own animations on their instance (0x4D4A00 UberSection_StartTransition transitions, 0x4D86A0 UberSection_ExecuteStateAction actions 2 / 3): the
// l3_chapel shadow pillars 4837, section 1 on model 1 without a joint. It starts lowered (state 4: action 3 loops
// idle_lowered, its bone 1 945 units down), the rise command plays plat_raising into state 2 (idle_c), switch 4819 turns
// it c -> d (rotate_c_to_d, then idle_d). Wine (tru.exe, l3_chapel after 45 s, jointless/ixa.c): section 1's anim
// component loops idle_c (animID 3474, channel +0x58 bit 2); its bone 1 stands at the intro + (-146.7, -304.2, -3.0)
// with its X axis turned to (-1, 0, 0); sections 0 / 2 / 3 loop idle_a / idle_b / idle_a.
TEST(ProgressionReal, ChapelPillarSectionsPlayTheirClips) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l3_chapel", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    w.tick({});
    const auto bone = [&] { const auto p = w.uberSectionPose(4837, 1); return p && p->size() == 2 ? (*p)[1] : glm::mat4(0); };
    EXPECT_NEAR(bone()[3].z, -945.2f, 1.0f); // lowered
    for (int i = 0; i < 300; ++i) w.tick({});
    EXPECT_EQ((*w.uberState(4837))[1], 2u);
    const vec3 pivot(-146.7f, -304.2f, -3.0f); // bone 1's origin in the model frame (Wine: b1 - b0; intro unrotated)
    EXPECT_LT(glm::length(vec3(bone() * glm::vec4(pivot, 1)) - pivot), 2.0f);
    EXPECT_LT(glm::length(vec3(bone()[0]) - vec3(-1, 0, 0)), 0.01f);
    w.script().call(4834, 54); // the dais plate pressed frees the switches (vt 60 -> modifiable 7 (1), OU-PZL-009)
    for (int i = 0; i < 30; ++i) w.tick({});
    placeToUse(w, 4819);
    game::Actions a;
    a.interact = true;
    for (int i = 0; i < 10; ++i) w.tick(a);
    bool between = false; // the turn plays: an X axis between c's (-1, 0, 0) and d's (0, -1, 0)
    for (int i = 0; i < 300; ++i) {
        w.tick({});
        const vec3 x(bone()[0]);
        between |= x.x < -0.2f && x.x > -0.95f && x.y < -0.2f && x.y > -0.95f;
    }
    EXPECT_TRUE(between);
    EXPECT_EQ((*w.uberState(4837))[1], 3u);
    EXPECT_LT(glm::length(vec3(bone()[0]) - vec3(0, -1, 0)), 0.01f);
    EXPECT_LT(glm::length(vec3(bone() * glm::vec4(pivot, 1)) - pivot), 2.0f);
}

// Wine (tru.exe, l1_kraken_room 45 s after arriving, jointless/ixa.c): the gears' model-0 sections loop their pattern
// references (kind 1: ms_ani_tentacle_gearr 32 pattern 2 -> idle_tentacle_visible animID 2549, ms_ani_tentacle_gearl 36
// pattern 2 -> idle_tentacle_visible 2543), the sun-sphere platform 27 loops chain_raised_idle (2526, state 1 action 3);
// all at rate 1 with the loop bit (channel +0x58 0x0202).
TEST(ProgressionReal, KrakenRoomSectionsLoopTheirIdles) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l1_kraken_room", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 600; ++i) w.tick({});
    std::map<int32_t, std::pair<std::string, bool>> clips;
    for (const auto& c : w.objectClips()) clips.try_emplace(c.uid, c.clip, c.loop); // the first section's
    EXPECT_EQ(clips[32], std::pair(std::string("idle_tentacle_visible"), true));
    EXPECT_EQ(clips[36], std::pair(std::string("idle_tentacle_visible"), true));
    EXPECT_EQ(clips[27], std::pair(std::string("chain_raised_idle"), true));
    EXPECT_TRUE(w.uberSectionPose(32, 0));
}

// State action 1 (0x4D86A0 UberSection_ExecuteStateAction: section instance +0x234 = the action's low byte): l1_ship_sinking_hall pipe 1190
// (ms_uo_break_pipe) breaks on its command (transition 0 -> 1, trigger 2): state 1 switches section 0 from model 0 to
// the broken pipe, model 1, and loops steam_on. The level scene carries model 1 as " @section 0 @model 1"; ou-game
// collapses the own (model 0) mesh once World::switchedObjects lists the object.
TEST(ProgressionReal, BreakPipeSwitchesItsModel) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto scene = formats::loadLevelScene(bf, "pc-w\\l1_ship_sinking_hall.drm");
    size_t own = 0, broken = 0;
    for (const auto& m : scene.meshes) {
        own += m.origin.ends_with(" @intro 1190");
        broken += m.origin.ends_with(" @intro 1190 @section 0 @model 1");
    }
    EXPECT_GT(own, 0u);
    EXPECT_GT(broken, 0u);
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l1_ship_sinking_hall", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    w.tick({});
    ASSERT_TRUE(w.uberState(1190));
    EXPECT_EQ((*w.uberState(1190))[0], 0u);
    EXPECT_EQ(w.uberSectionModel(1190, 0), 0);
    EXPECT_FALSE(w.switchedObjects().contains(1190));
    for (uint32_t c = 0; c < 8 && (*w.uberState(1190))[0] == 0; ++c) w.sendUberCommand(1190, c);
    for (int i = 0; i < 30; ++i) w.tick({});
    EXPECT_EQ((*w.uberState(1190))[0], 1u);
    int32_t record = -1;
    EXPECT_EQ(w.uberSectionModel(1190, 0, &record), 1);
    EXPECT_EQ(record, 0);
    EXPECT_TRUE(w.switchedObjects().contains(1190));
    bool steam = false;
    for (const auto& c : w.objectClips()) steam |= c.uid == 1190 && c.section == 0 && c.clip == "steam_on" && c.loop;
    EXPECT_TRUE(steam);
}

// Doors move by their section's clip (0x4D4A00 UberSection_StartTransition): l1_kraken_room tomb door 497 (ms_ani_tombdoor) idles closed (state 0
// action 3 idle_door_closed); switch 498's command starts transition 0 -> 1, which plays doors_opening and waits for
// its end, then state 1 loops idle_door_open. The clip's bones carry the door's collision segments.
TEST(ProgressionReal, TombDoorOpensByItsSectionClip) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l1_kraken_room", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 30; ++i) w.tick({});
    const auto clipOf = [&] {
        for (const auto& c : w.objectClips())
            if (c.uid == 497 && c.section == 0) return c.clip;
        return std::string();
    };
    const auto collision = [&] {
        std::vector<glm::mat4> out;
        for (const auto& d : w.collision().dynamics)
            if (d.id == 497) out.push_back(d.transform);
        return out;
    };
    EXPECT_EQ(clipOf(), "idle_door_closed");
    const auto closed = collision();
    ASSERT_FALSE(closed.empty());
    ASSERT_TRUE(w.sendUberCommand(497, 0));
    w.tick({});
    EXPECT_EQ(clipOf(), "doors_opening");
    for (int i = 0; i < 1200 && (*w.uberState(497))[0] != 1; ++i) w.tick({});
    EXPECT_EQ((*w.uberState(497))[0], 1u);
    w.tick({});
    EXPECT_EQ(clipOf(), "idle_door_open");
    const auto open = collision();
    ASSERT_EQ(open.size(), closed.size());
    float most = 0;
    for (size_t i = 0; i < open.size(); ++i) most = std::max(most, glm::length(vec3(open[i][3]) - vec3(closed[i][3])));
    EXPECT_GT(most, 100.0f) << "the door's collision moved with its bones";
}

// Probe down through the centre of a posed collision part's world bounds.
std::optional<collision::Hit> probePart(game::World& w, size_t index) {
    const auto& d = w.collision().dynamics[index];
    vec3 lo(1e30f), hi(-1e30f);
    for (const vec3& v : d.shape->vertices) lo = glm::min(lo, vec3(d.transform * glm::vec4(v, 1))), hi = glm::max(hi, vec3(d.transform * glm::vec4(v, 1)));
    const vec3 c = (lo + hi) * 0.5f;
    return w.collision().groundProbe(vec3(c.x, c.y, hi.z + 100), hi.z - lo.z + 200);
}

// Every uber section collides with its own model's solid segments (0x4D0E50 UberObject_BirthSectionInstance -> 0x5BA810 INSTANCE_InitFromObject with the section's model,
// 0x496CB0 Instance_BuildModelCollision). Lowering 6045's column (section 0) tilts both leaves (section 1, model 2).
// Their boxes have flags 0x1310: 0x5DD356 tests 0xA00 via 0x5D3AF0, so Lara slides down them onto the hall floor.
TEST(ProgressionReal, LoweredRampSectionCarriesLara) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l4_staircase_upper", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 30; ++i) w.tick({});
    const auto& parts = w.collision().dynamics;
    std::vector<std::pair<size_t, glm::mat4>> before;
    for (size_t i = 0; i < parts.size(); ++i)
        if (parts[i].id == 6045) before.emplace_back(i, parts[i].transform);
    ASSERT_GE(before.size(), 3u) << "the frame and both ramp leaves collide";
    ASSERT_TRUE(w.sendUberCommand(6045, 1));
    for (int i = 0; i < 120; ++i) w.tick({});
    ASSERT_LT(w.uberJoint(6045, 0)->x, -900.0f);
    int leaves = 0;
    for (const auto& [index, initial] : before) {
        ASSERT_LT(index, parts.size());
        ASSERT_EQ(parts[index].id, 6045);
        if (parts[index].transform == initial) continue; // the leaves rotate about fixed pivots
        ++leaves;
        const auto hit = probePart(w, index);
        ASSERT_TRUE(hit);
        ASSERT_EQ(hit->dynamic, int32_t(index));
        place(w, hit->point + vec3(0, 0, 5), 0);
        bool reachedFloor = false;
        float supportedDrop = 0;
        for (int tick = 1; tick <= 90; ++tick) {
            w.tick({});
            const auto& s = w.player().state();
            const auto ground = w.collision().playerRay(s.pos + vec3(0, 0, 20), {0, 0, -1}, 60);
            ASSERT_TRUE(ground) << tick;
            ASSERT_NEAR(s.pos.z, ground->point.z, 1.0f) << tick;
            if (ground->dynamic == -1) reachedFloor = true;
            ASSERT_EQ(ground->dynamic, reachedFloor ? -1 : int32_t(index)) << tick;
            if (!reachedFloor) {
                ASSERT_EQ(s.state, game::State::Slide) << tick;
                supportedDrop = hit->point.z - s.pos.z;
            }
        }
        EXPECT_GT(supportedDrop, 100.0f) << "she descended while supported by the moving leaf";
        EXPECT_TRUE(reachedFloor);
        const auto state = w.player().state().state;
        EXPECT_TRUE(state == game::State::Land || state == game::State::Idle);
    }
    EXPECT_EQ(leaves, 2);
}

// l7_arctic_sea seafloor drawbridge 9116 (one section, model 0): its command plays "opening" (transition 0) and the
// clip's bones carry its collision; the lowered bridge is solid from above (it lies on the sea floor, under water:
// Lara swims there rather than stands).
TEST(ProgressionReal, LoweredDrawbridgeIsSolid) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l7_arctic_sea", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 30; ++i) w.tick({});
    ASSERT_TRUE(w.uberState(9116));
    std::vector<glm::mat4> before;
    for (const auto& d : w.collision().dynamics)
        if (d.id == 9116) before.push_back(d.transform);
    ASSERT_FALSE(before.empty());
    const auto start = *w.uberState(9116);
    for (uint32_t c = 0; c < 8 && *w.uberState(9116) == start; ++c) w.sendUberCommand(9116, c);
    ASSERT_NE(*w.uberState(9116), start);
    for (int i = 0; i < 900 && (*w.uberState(9116))[0] == 0xFFFFFFFFu; ++i) w.tick({});
    for (int i = 0; i < 30; ++i) w.tick({});
    std::vector<size_t> mine;
    for (size_t i = 0; i < w.collision().dynamics.size(); ++i)
        if (w.collision().dynamics[i].id == 9116) mine.push_back(i);
    ASSERT_EQ(mine.size(), before.size());
    size_t best = 0;
    float most = -1;
    for (size_t k = 0; k < mine.size(); ++k)
        if (const float d = glm::length(vec3(w.collision().dynamics[mine[k]].transform[3]) - vec3(before[k][3])); d > most) most = d, best = k;
    const auto hit = probePart(w, mine[best]);
    ASSERT_TRUE(hit);
    ASSERT_EQ(hit->dynamic, int32_t(mine[best])) << "the moved part is solid from above";
}

// Research: an object's animation list, OU_ANIM_NAMES=<object>.
TEST(ProgressionReal, AnimNames) {
    const char* name = std::getenv("OU_ANIM_NAMES");
    if (!gameDir() || !name) GTEST_SKIP();
    const cdc::BigfileSet bf(gameDir());
    for (const auto& e : anim::animList(cdc::parseDrm(*bf.read(std::string("pc-w\\") + name + ".drm")))) std::printf("%s %u\n", e.name.c_str(), e.animId);
}

// Survey (OU_ANIMGRAPH_SURVEY=1, docs/formats/ANIMGRAPH.md): per unit, its scripted objects running an anim state graph
// (Object::Graph): initial state, whether a clip poses them, state changes in 10 s idle.
TEST(ProgressionReal, AnimGraphSurvey) {
    if (!gameDir() || !std::getenv("OU_ANIMGRAPH_SURVEY")) GTEST_SKIP();
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    std::set<int32_t> seen;
    size_t objects = 0, graphs = 0, posed = 0, changed = 0;
    std::map<std::string, std::array<size_t, 4>> byName; // instances, with a graph, posed, changed
    for (const auto& unit : unitNames(bf)) {
        std::unique_ptr<game::World> w;
        try {
            w = std::make_unique<game::World>(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), unit, anims);
        } catch (const std::exception& e) { std::printf("%s: %s\n", unit.c_str(), e.what()); continue; }
        w->script().setBigfile(&bf);
        w->onCinematic = [](const std::string&, bool) {};
        w->tick({});
        std::map<int32_t, std::pair<int, bool>> start; // uid -> state, posed
        for (const auto& o : w->script().objects())
            if (o.graph && o.unit == unit) start[o.uid] = {o.graph->state, bool(w->script().pose(o))};
        for (int i = 0; i < 600; ++i) {
            w->tick({});
            for (const auto& o : w->script().objects())
                if (const auto it = start.find(o.uid); it != start.end() && !it->second.second && w->script().pose(o)) it->second.second = true;
        }
        for (const auto& o : w->script().objects()) {
            if (o.unit != unit || !seen.insert(o.uid).second || o.kind != script::Kind::Scripted) continue;
            ++objects;
            auto& n = byName[o.name];
            ++n[0];
            if (!o.graph || !o.graph->set->graph) continue; // without a graph only `animated` 1 poses it
            const auto& s = start[o.uid];
            const bool ch = o.graph->state != s.first;
            ++graphs, ++n[1], posed += s.second, n[2] += s.second, changed += ch, n[3] += ch;
            std::printf("%s %d %s initial %d state %d posed %d\n", unit.c_str(), o.uid, o.name.c_str(), o.graph->initial,
                        o.graph->state, int(s.second));
        }
    }
    for (const auto& [name, n] : byName)
        if (n[1]) std::printf("object %s instances %zu graph %zu posed %zu changed %zu\n", name.c_str(), n[0], n[1], n[2], n[3]);
    std::printf("scripted objects %zu, with an anim graph %zu, posed by a clip %zu, changed state idle %zu\n", objects, graphs, posed, changed);
}

// Research (OU_ANIMGRAPH_RECORDS=1, or =<object> for that object's whole graph): anim graph records that matter for the
// runtime: event-gated transitions (+0x1C ids), second windows (+0x10), several transitions on one mask, state entry
// messages (+8, 0xBEEBBEEB = none) and the flags posting INSTANCE message 0x138.
TEST(ProgressionReal, AnimGraphRecords) {
    const char* only = std::getenv("OU_ANIMGRAPH_RECORDS");
    if (!gameDir() || !only) GTEST_SKIP();
    const bool all = std::string_view(only) == "1";
    const cdc::BigfileSet bf(gameDir());
    const auto list = bf.read("\\tr8\\pc-w\\objectlist.txt");
    ASSERT_TRUE(list);
    for (const auto& [id, name] : formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()})) {
        if (!all && name != only) continue;
        const auto bytes = bf.read("pc-w\\" + name + ".drm");
        if (!bytes) continue;
        std::optional<formats::AnimGraph> g;
        try { g = formats::loadAnimGraph(cdc::parseDrm(std::vector<uint8_t>(*bytes))); } catch (const std::exception&) { continue; }
        if (!g) continue;
        for (const auto& t : g->transitions)
            if (!all || !t.events.empty() || t.window > 0) {
                std::printf("%s transition %d mask %#x after %g window %g anim %d target %d events", name.c_str(), t.index, t.mask,
                            t.after, t.window, t.anim, t.target);
                for (const uint32_t e : t.events) std::printf(" %u", e);
                std::printf("\n");
            }
        for (const auto& s : g->states) {
            uint32_t seen = 0, shared = 0;
            for (const uint32_t ti : s.out) shared |= seen & g->transitions[ti].mask, seen |= g->transitions[ti].mask;
            if (!all || shared || (s.message && s.message != 0xBEEBBEEB) || (s.flags & 0x1F80)) {
                std::printf("%s state %d flags %#x anim %d message %#x shared masks %#x out", name.c_str(), s.index, s.flags, s.anim,
                            s.message, shared);
                for (const uint32_t ti : s.out) std::printf(" %d", g->transitions[ti].index);
                std::printf("\n");
            }
        }
    }
}

namespace {
std::vector<std::pair<vec3, float>> engageSpots(const cdc::BigfileSet& bf, const game::World& w, const script::Object& o, int kind);
bool interactFrom(game::World& w, const std::vector<std::pair<vec3, float>>& spots, const std::function<bool()>& done);
// She has portable `uid`: in her hands, or stowed (the key items, whose pick-up clip puts them away: World::stow).
bool carries(const game::World& w, int32_t uid) {
    return w.heldPortable() == uid || std::ranges::find(w.stowedPortables(), uid) != w.stowedPortables().end();
}
} // namespace

// The arrival cinematic parks the motorcycle at marker 5704. Ride it onto
// one plate before solving the houses: two loads count, but cannot reveal the stairs yet.
TEST(ProgressionReal, TraproomsParkedBikePlates) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l4_traprooms", anims,
                  game::Spawn{{7400, -34900, 4440}, glm::radians(-135.0f)});
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    w.chapter = 4;
    w.script().setPlayerObjects(game::chapterGear(w.chapter));
    w.chapterLoadout(w.chapter);
    w.announceChapter();
    w.onCinematic = [](const std::string&, bool) {};
    game::StickRateFilter filter(game::moveStickRate(bf).value_or(99));
    const auto play = [&](const char* plan) {
        auto ap = app::Autopilot::parse(plan);
        for (int i = 0; i < 1800 && !ap.done() && !ap.failed(); ++i) {
            auto a = ap.step(i, w);
            a.move = filter.step(a.move, 0.5f);
            w.tick(a);
        }
        EXPECT_FALSE(ap.failed()) << ap.failure();
        return ap.done() && !ap.failed();
    };
    for (int i = 0; i < 240; ++i) w.tick({});
    ASSERT_TRUE(play("engage 5482\npress\nwait 4\n"));
    ASSERT_TRUE(play("ride 10169 -33580 320 .48 750 .45\nhold jump 2\n"));
    const auto check = [&](int north, int south) {
        for (auto uid : {5717, 5718, 5701}) {
            const auto* o = w.script().find(uid);
            ASSERT_TRUE(o && o->script);
            const int expected = uid == 5717 ? north : uid == 5718 ? south : north + south;
            EXPECT_EQ(o->script->fields[uid == 5701 ? 304 : 124], unsigned(expected)) << uid;
        }
    };
    ASSERT_TRUE(w.ridden());
    check(0, 1);
    ASSERT_TRUE(play("wait .9\npress\nwait 4\ngo 10169 -32122 90\nwait 2\n"));
    ASSERT_FALSE(w.ridden());
    check(1, 1);
    const auto saved = save::serialize(save::capture(w));
    save::apply(save::parse(saved), w);
    ASSERT_TRUE(play("wait .5\n"));
    check(1, 1);
    ASSERT_TRUE(play("engage 5482\npress\nwait 2.5\nhold forward 1\nhold jump 2\n"));
    ASSERT_TRUE(w.ridden());
    check(0, 0);
}

// l4_traprooms seal 5701: with the seal raised (sticky +268) and the four trap rooms done (sticky int +240 = 4), plates
// 5717 / 5718 each set their sticky +124 and hear of it in vt 6 (sticky notification), which counts them on the seal
// (+304) and runs its vt 58: both held opens it (seal sticky +20 of the unit's globals, modifiable +64). Lara stands on
// one, the scepter weight 5883 is carried onto the other.
TEST(ProgressionReal, TraproomsSeal) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l4_traprooms", anims);
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 60; ++i) w.tick({});
    const auto* seal = w.script().find(5701);
    ASSERT_TRUE(seal && seal->script);
    seal->script->fields[268] = 1, seal->script->fields[240] = 4; // earlier progress: raised, trap rooms done
    const auto* weight = w.script().find(5883);
    const auto* a = w.script().find(5717);
    const auto* b = w.script().find(5718);
    ASSERT_TRUE(weight && a && b);
    game::Actions press, down;
    press.interact = true, down.drop = true; // Crouch puts it down (chart input 101)
    // from where its pick-up record engages her, on her feet: the pick-up is a clip
    ASSERT_TRUE(interactFrom(w, engageSpots(bf, w, *weight, 4), [&] { return w.heldPortable() == 5883; }));
    place(w, b->pos - vec3(90, 0, -30), 0);
    w.tick({});
    w.tick(down), w.tick({});
    finishMove(w);
    ASSERT_EQ(w.heldPortable(), 0);
    for (int i = 0; i < 120; ++i) w.tick({});
    EXPECT_EQ(b->script->fields[124], 1u) << "the weight holds plate 5718";
    EXPECT_EQ(seal->script->fields[304], 1u);
    EXPECT_NE(seal->script->fields[64], 0xFFFFFFFFu);
    const auto before = seal->script->fields;
    place(w, a->pos + vec3(0, 0, 30), 0);
    for (int i = 0; i < 120; ++i) w.tick({});
    EXPECT_EQ(a->script->fields[124], 1u) << "Lara holds plate 5717";
    EXPECT_EQ(seal->script->fields[304], 2u);
    EXPECT_NE(seal->script->fields, before) << "both held: vt 58 opens the seal";
}

// The Natla fight by ordinary input (app::Autopilot plans and the stick / look / buttons), as far as the route can be
// played today. Leg 1, the entry: from the unit's start she runs east, comes off the first walkway by its ledge (hang,
// drop), runs down the ramp into arena volume 8303: 320_hel_boss plays, buttress A breaks, the Thor towers retract. On
// the entry walkway she is outside every zone: Natla throws nothing. Running on, the walkway ends over the rings (she
// comes to hang on its edge, 3350 over the lower ring). One relocation, the unplayed way down (platform ride + rope).
// Leg 2, the lower ring: Mjolnir by the Weapon key, Manual Aim, the view held on Natla, Fire: her third counted hit
// ends the lower ring's phase and its fireballs.
// Not played (no input route yet; docs/GAMEPLAY.md "Natla", "Open"): the platform ride and the rope down, the towers
// and mounts (input at each, reached by placement, in EndgameCredits), the chimney climbs, the timed dodges, the climb
// to the last mount, the ending.
TEST(ProgressionReal, NatlaFightByInput) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    std::map<std::string, game::UnitData> cache;
    const game::UnitLoader load = [&](const std::string& n) {
        auto& d = cache[n];
        if (!d.drm) d = game::loadUnitData(bf, n);
        return d;
    };
    const auto anims = game::loadLaraAnims(bf);
    struct Seen { int fired = 0, blasts = 0; float lowest = 1e9f; bool knocked = false; std::vector<vec3> at; };
    // Plays `plan` to its end (or `seconds`); false when a plan line failed.
    const auto play = [&](game::World& w, uint64_t& tick, const std::string& plan, float seconds, Seen& seen,
                          const std::function<bool()>& until = {}) {
        auto ap = app::Autopilot::parse(plan);
        size_t flying = w.hostileShots().size();
        for (int i = 0; i < int(seconds * 60) && !ap.done() && !ap.failed() && !(until && until()); ++i, ++tick) {
            w.tick(ap.step(tick, w));
            if (w.hostileShots().size() > flying) ++seen.fired;
            flying = w.hostileShots().size();
            for (const vec3& b : w.hostileBlasts()) ++seen.blasts, seen.at.push_back(b);
            seen.lowest = std::min(seen.lowest, w.health().value());
            seen.knocked |= w.player().state().state == game::State::Knocked;
        }
        EXPECT_FALSE(ap.failed()) << ap.failure();
        return !ap.failed();
    };
    {
        game::World w(load, "l7_yggdrasil_end", anims);
        w.script().setBigfile(&bf);
        w.enemies().setBigfile(&bf);
        std::vector<std::string> played;
        w.onCinematic = [&](const std::string& name, bool) { played.push_back(name); };
        for (int i = 0; i < 60; ++i) w.tick({});
        const auto& s = w.player().state();
        uint64_t tick = 0;
        Seen seen;
        ASSERT_TRUE(play(w, tick, "run 0 3\n", 4, seen));
        EXPECT_EQ(s.state, game::State::Hang) << "the first walkway ends in a ledge";
        ASSERT_TRUE(play(w, tick, "press drop\nwait 1.5\nrun 0 15\n", 18, seen, [&] { return !played.empty(); }));
        EXPECT_EQ(played, std::vector<std::string>{"320_hel_boss"});
        ASSERT_TRUE(play(w, tick, "wait 2\n", 3, seen)); // the cinematic's end: the fight's start
        const vec3 start = s.pos; // where the cinematic leaves her: the middle ring's entry walkway
        ASSERT_TRUE(play(w, tick, "wait 20\n", 21, seen));
        for (const int32_t tower : {8398, 8399, 8400}) { // on their joint motors, some seconds after the fight's start
            ASSERT_TRUE(w.uberState(tower));
            EXPECT_EQ((*w.uberState(tower))[0], 3u) << "tower " << tower << " retracted";
        }
        EXPECT_EQ(seen.fired, 0) << "outside every zone";
        EXPECT_LT(glm::distance(s.pos, start), 50.0f);
        ASSERT_TRUE(play(w, tick, "run 0 3\n", 4, seen));
        EXPECT_EQ(s.state, game::State::Hang) << "the walkway's end over the rings";
        EXPECT_GT(s.pos.x, start.x + 1000.0f);
        EXPECT_EQ(w.health().value(), w.health().max());
        // The way down (the platform ride and the rope, matrix C21-01 / -02) is not playable yet: she is put on the
        // lower ring between the floor targets 8463 and 8464 (883 from either: outside both blasts), with Mjolnir as
        // the chapter gives it. From here input only: the Weapon key to Mjolnir, Manual Aim (no lock: Natla is no
        // enemy), the view held on her as her warp points carry her round, Fire. Her script counts hits of damage
        // class 13 only; the lower ring's manager 8448 ends its phase at the third (docs/GAMEPLAY.md "Natla").
        const auto* ta = w.script().find(8463);
        const auto* tb = w.script().find(8464);
        ASSERT_TRUE(ta && tb);
        vec3 ring = (ta->pos + tb->pos) * 0.5f;
        if (const auto floor = w.collision().groundProbe(ring + vec3(0, 0, 300), 3000, 0x0F)) ring.z = floor->point.z;
        place(w, ring, 0);
        w.giveWeapon(game::Weapon::ThorHammer, 0);
        const auto field = [&](int32_t uid, uint32_t off) -> int {
            const auto* o = w.script().find(uid);
            if (!o || !o->script) return -1;
            const auto f = o->script->fields.find(off);
            return f == o->script->fields.end() ? 0 : int(f->second);
        };
        const auto natla = [&]() -> std::optional<vec3> {
            for (const auto& d : w.shotOnlyShapes())
                if (d.id == 8403) return vec3(d.transform[3]);
            return std::nullopt;
        };
        const auto lookAt = [&](vec3 at) { // the look stick that turns the view's centre onto `at`
            const auto& c = w.camera();
            const vec3 now = glm::normalize(c.target - c.position), want = glm::normalize(at - c.position);
            float dyaw = std::atan2(want.y, want.x) - std::atan2(now.y, now.x);
            dyaw -= 2 * glm::pi<float>() * std::round(dyaw / (2 * glm::pi<float>()));
            return glm::vec2(std::clamp(dyaw * 20.0f, -2.5f, 2.5f), std::clamp((std::asin(want.z) - std::asin(now.z)) * 20.0f, -2.5f, 2.5f));
        };
        for (int i = 0; i < 60 * 4; ++i) w.tick({});
        ASSERT_EQ(field(8448, 108), 1) << "the lower ring's fight runs";
        for (int k = 0; k < 4 && w.combat().want != game::Weapon::ThorHammer; ++k) {
            game::Actions sw;
            sw.weapon = true;
            w.tick(sw);
            w.tick({});
        }
        ASSERT_EQ(w.combat().want, game::Weapon::ThorHammer);
        game::Actions aim;
        aim.manualAim = true;
        w.tick(aim);
        ASSERT_TRUE(w.combat().manualAim);
        Seen ringSeen;
        size_t flying = w.hostileShots().size();
        const auto count = [&] {
            if (w.hostileShots().size() > flying) ++ringSeen.fired;
            flying = w.hostileShots().size();
        };
        for (int i = 0; i < 60 * 150 && field(8448, 110) == 0; ++i) {
            game::Actions in;
            if (const auto at = natla()) in.look = lookAt(*at), in.fire = glm::distance(*at, s.pos) < 7500.0f; // Mjolnir reaches 8000
            w.tick(in);
            count();
            ASSERT_FALSE(w.health().dead()) << "tick " << i;
        }
        EXPECT_GT(ringSeen.fired, 0) << "she threw at the ring's floor targets meanwhile";
        EXPECT_EQ(field(8448, 124), 3) << "three counted hits";
        EXPECT_EQ(field(8448, 110), 1) << "the lower ring's phase is over";
        EXPECT_EQ(field(8450, 44), 1) << "manager 8450 took over";
        for (int i = 0; i < 60 * 4; ++i) w.tick({}); // a pair already ordered still comes
        flying = w.hostileShots().size(), ringSeen.fired = 0;
        for (int i = 0; i < 60 * 15; ++i) w.tick({}), count();
        EXPECT_EQ(ringSeen.fired, 0) << "nothing more is thrown at the lower ring";
        w.onCinematic = nullptr;
    }
}

// l7_arctic_sea's unit script sets its puzzle up in its constructor [O bytecode]: statue wheels 9095 / 9096 free
// (vt 62), 9098 not (vt 63), the drawbridge wheel 9103 locked (vt 63 = modifiable 7 (2): graph state 2). The constructor
// first asks for Lara's unit (instance 27 on the player) and stopped there before. A use of the locked wheel takes
// the graph's use transition 2 back into state 2: vt 19 (2) posts "reaction=interactFail" (the chains rattle, vt 55)
// and the drawbridge 9116 stays up. The unit frees the wheel with vt 62 (modifiable 7 (1)) once it has counted four
// stones and four swords; freed, the same use enters state 0: vt 20 (0) posts "state=on" and the bridge comes down.
// Played by input, swimming from checkpoint 9112; only the unit's own call that frees the wheel is made by the test.
TEST(ProgressionReal, ArcticSeaDrawbridgeWheelLockedUntilFreed) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l7_arctic_sea", game::loadLaraAnims(bf),
                  game::Spawn{{5667.6f, -35588.5f, -23576.4f}, -glm::half_pi<float>()});
    w.script().setBigfile(&bf);
    std::vector<std::pair<int32_t, int16_t>> calls;
    w.script().onCall = [&](int32_t, int32_t to, int16_t vt) { calls.emplace_back(to, vt); };
    const auto called = [&](int32_t to, int16_t vt) { return std::ranges::find(calls, std::pair{to, vt}) != calls.end(); };
    uint64_t tick = 0;
    std::vector<std::string> uses;
    int refusalTicks = 0;
    const auto play = [&](const std::string& plan, float seconds) {
        auto ap = app::Autopilot::parse(plan);
        for (int i = 0; i < int(seconds * 60) && !ap.done() && !ap.failed(); ++i, ++tick) {
            w.tick(ap.step(tick, w));
            const auto& s = w.player().state();
            if (s.clip == "use:3263" && ++refusalTicks == 10) {
                // PC wheel 9103. S1409 seats her on the tenth update, then the clip lowers her.
                EXPECT_NEAR(glm::distance(s.pos, vec3(5671.37f, -35950.56f, -23838.60f)), 0, 0.1f);
                EXPECT_NEAR(glm::degrees(s.yaw), -87.656f, 0.01f);
            }
            if (s.clip.starts_with("use:") && (uses.empty() || uses.back() != s.clip)) {
                EXPECT_EQ(s.state, game::State::Use);
                EXPECT_GE(s.water, 0);
                uses.emplace_back(s.clip);
            }
        }
        EXPECT_TRUE(ap.done() && !ap.failed()) << plan << ": " << ap.failure();
    };
    // (the constructor's calls 9095 / 9096 vt 62, 9098 / 9103 vt 63 ran when the World was made: self-test
    // ch19_thin_ice_dive lists them; here the lock shows in what the wheel does)
    play("wait 1\n", 2);
    ASSERT_TRUE(w.uberState(9116));
    const auto up = *w.uberState(9116);
    calls.clear();
    play("swim 5680 -35950 -24100 150\npress\nwait 8\n", 40);
    EXPECT_EQ(uses, (std::vector<std::string>{"use:3263"}));
    EXPECT_EQ(refusalTicks, 121);
    EXPECT_NEAR(glm::distance(w.player().state().pos, vec3(5671.77f, -35952.04f, -23966.07f)), 0, 0.1f);
    EXPECT_TRUE(called(9114, 55) && called(9115, 55)) << "the failed try rattles both chains";
    EXPECT_FALSE(called(9116, 55));
    EXPECT_EQ(*w.uberState(9116), up) << "the drawbridge stays up";
    w.script().call(9103, 62); // the unit's vt 24 at four stones and four swords
    calls.clear();
    play("wait 1\npress\nwait 8\n", 12);
    EXPECT_EQ(uses, (std::vector<std::string>{"use:3263", "use:2671"}));
    EXPECT_TRUE(called(9116, 55)) << "freed, the wheel lowers the bridge";
    EXPECT_TRUE(called(9114, 56) && called(9115, 56));
    EXPECT_NE(*w.uberState(9116), up);
}

// The ending (chapter 7 -> the epilogue) from l7_yggdrasil_end: playEnding.
TEST(ProgressionReal, EndgameCredits) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l7_yggdrasil_end", anims);
    w.script().setBigfile(&bf);
    w.chapter = 7;
    playEnding(bf, w);
}

// l1_kraken_room: switch 57 only turns tentacle gear 32 once the column (its section 12) is shot down: the bullet's
// trigger 15 (World::uberShot) drops the column; before that 57's use is the "attempt" reaction.
TEST(ProgressionReal, KrakenColumnShot) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l1_kraken_room", anims);
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 60; ++i) w.tick({});
    const auto* sw = w.script().find(57);
    ASSERT_TRUE(sw && w.uberState(32));
    EXPECT_TRUE(std::ranges::any_of(w.collision().dynamics, [](const auto& d) { return d.id == 32; })) << "bullets can hit the gear";
    const auto use = [&] {
        place(w, sw->pos, 0);
        game::Actions a;
        a.interact = true;
        for (int i = 0; i < 10; ++i) w.tick(a);
        for (int i = 0; i < 600; ++i) w.tick({});
    };
    const auto rest = *w.uberState(32);
    use();
    EXPECT_EQ(*w.uberState(32), rest) << "the column still stands: 57 only tries";
    w.uberShot(32);
    for (int i = 0; i < 60; ++i) w.tick({});
    EXPECT_EQ((*w.uberState(32))[12], 1u) << "the shot column fell (section 12: 0 -> 2 -> 1)";
    const auto fallen = *w.uberState(32);
    use();
    EXPECT_NE(*w.uberState(32), fallen) << "57 turns the gear";
}

// l4_staircase_upper hallway ramps 6045 (ca_rb_hallway_ramps_b): volume 6046 switches section 0's motor off and its
// body falls on the prismatic joint to the lower limit (-948), where the range watch [-979.8, -916.6) sends trigger 14
// (3 -> 2, the ramps tilt: section 1 follows by condition list); plane 6078 raises it on the motor (316 units/s) until
// [-31.6, 31.6) is entered again (4 -> 1). Triggers 14 / 15 come from the joint simulation, not timers.
TEST(ProgressionReal, HallwayRampsJoint) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l4_staircase_upper", anims);
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 60; ++i) w.tick({});
    ASSERT_TRUE(w.uberState(6045));
    const auto* ramp = w.uberJoint(6045, 0);
    ASSERT_TRUE(ramp);
    EXPECT_EQ((*w.uberState(6045))[0], 1u);
    EXPECT_EQ(ramp->x, 0.0f) << "the motor holds it at its upper limit";
    const auto enter = [&](int32_t uid) { // a step onto the trigger: plane 6078 needs the crossing (place `cross`)
        const auto* t = w.script().find(uid);
        ASSERT_TRUE(t);
        place(w, t->pos - vec3(0, 0, script::kTestPointHeight), 0, true);
    };
    const vec3 stand = w.player().state().pos;
    enter(6046);
    w.tick({});
    place(w, stand, 0); // back where she stood: the trigger's point is over the hall's drop (the fatal fall's death and
                        // respawn would land mid-way through the joint's fall)
    for (int i = 0; i < 600 && (*w.uberState(6045))[0] != 2; ++i) w.tick({});
    EXPECT_EQ((*w.uberState(6045))[0], 2u);
    EXPECT_NEAR(w.uberJoint(6045, 0)->x, -948.167f, 3.0f) << "fell to its lower limit"; // Jolt's limit settles within units
    for (int i = 0; i < 120; ++i) w.tick({});
    EXPECT_EQ((*w.uberState(6045))[1], 2u) << "the ramps tilted";
    { // plane 6078, toward its local +Y
        const auto* t = w.script().find(6078);
        ASSERT_TRUE(t);
        const glm::mat4 rot = glm::rotate(glm::mat4(1), t->rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), t->rot.y, {0, 1, 0}) *
                              glm::rotate(glm::mat4(1), t->rot.z, {0, 0, 1});
        const vec3 n = glm::normalize(vec3(rot * glm::vec4(0, 1, 0, 0))), base = t->pos - vec3(0, 0, script::kTestPointHeight);
        place(w, base - n * 100.0f, 0);
        w.tick({});
        place(w, base + n * 100.0f, 0, true);
    }
    for (int i = 0; i < 600 && (*w.uberState(6045))[0] != 1; ++i) w.tick({});
    EXPECT_EQ((*w.uberState(6045))[0], 1u);
    EXPECT_GE(w.uberJoint(6045, 0)->x, -31.6056f) << "raised back into its top range";
}

// l1_ship_exterior combat crate 1670 (sh_ei_combat_crate_a, docs/formats/ANIMGRAPH.md): its state 0 leaves only by the
// event-gated transition 11 (mask 0x800, damage classes 13 / 4, 0.1): a pistol hit (class 0) changes nothing, a class 13
// hit (pr_thorbolt) enters state 1, whose 0-frame timer plays transition 0 into state 13.
TEST(ProgressionReal, CombatCrateBreaksOnHit) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l1_ship_exterior", anims);
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 10; ++i) w.tick({});
    const auto* crate = w.script().find(1670);
    ASSERT_TRUE(crate && crate->graph && crate->graph->set->graph);
    const auto& G = *crate->graph->set->graph;
    const auto id = [&] { return G.states[size_t(crate->graph->state)].index; };
    EXPECT_EQ(id(), 0);
    EXPECT_TRUE(w.script().graphHit(1670, 0, 10));
    for (int i = 0; i < 10; ++i) w.tick({});
    EXPECT_EQ(id(), 0) << "pistol bullets (damage class 0) are not listed";
    w.script().graphHit(1670, 13, 10);
    std::vector<int> states{id()};
    for (int i = 0; i < 600 && states.back() != 13; ++i) {
        w.tick({});
        if (id() != states.back()) states.push_back(id());
    }
    EXPECT_EQ(states, (std::vector<int>{1, 13}));
}

// C18, the cover in the centre aisle. The impact first calls vt 55 for the two AI points.
// vt 19 then waits 0.1 s before instance 12 hides the crate. The ray is from a real bow-deck replay.
TEST(ProgressionReal, AndamanCrateReleasesCollisionAfterTheScriptedDelay) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }),
                  "l6_ship_exterior", game::loadLaraAnims(bf), game::Spawn{{318, 17542, 3880}, -glm::half_pi<float>()});
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 12; ++i) w.tick({});
    const auto blocked = [&] {
        const auto& col = w.collision();
        const auto h = col.raycast({357, 17720, 4289}, glm::normalize(vec3(40, -258, 4)), 500);
        return h && h->dynamic >= 0 && col.dynamics[size_t(h->dynamic)].id == 7861;
    };
    ASSERT_TRUE(blocked());
    const auto intact = save::serialize(save::capture(w));
    ASSERT_TRUE(w.script().graphHit(7861, 13, 1000));
    for (int i = 0; i < 5; ++i) w.tick({});
    EXPECT_TRUE(blocked());
    ASSERT_TRUE(w.script().find(7861));
    EXPECT_FALSE(w.script().find(7861)->hidden);
    const auto pending = save::serialize(save::capture(w));
    for (int i = 0; i < 3; ++i) w.tick({});
    EXPECT_TRUE(w.script().find(7861)->hidden);
    EXPECT_FALSE(blocked());

    // vt55 disables both waypoint cones before vt19 waits and hides the mesh.
    const auto state = w.enemies().serialize();
    const std::set<game::ai::NavMesh::LinkId> expected{{"l6_ship_exterior", 179}, {"l6_ship_exterior", 180}};
    EXPECT_EQ(state.at("disabledCover"), nlohmann::json(expected));
    const auto unit = game::loadUnitData(bf, "l6_ship_exterior");
    game::ai::Enemies restored;
    restored.setBigfile(&bf);
    restored.restore(state);
    restored.setUnits({{unit.name, unit.drm, {}}});
    const auto nodes = restored.plannerNodes();
    ASSERT_GT(nodes.size(), 180u);
    const auto data = formats::parseUnit(*unit.drm);
    ASSERT_GT(data.plannerNodes.at(0).size(), 180u);
    for (const auto i : {179u, 180u}) {
        EXPECT_EQ(nodes[i].pos(), data.plannerNodes[0][i].pos());
        EXPECT_EQ(nodes[i].angle, 0);
        EXPECT_EQ(nodes[i].depth, 0);
        EXPECT_EQ(nodes[i].height, 0);
    }
    EXPECT_EQ(nodes[178].angle, data.plannerNodes[0][178].angle);

    const auto broken = save::serialize(save::capture(w));
    save::apply(save::parse(intact), w);
    EXPECT_TRUE(blocked());
    EXPECT_TRUE(w.enemies().serialize().at("disabledCover").empty());
    save::apply(save::parse(broken), w);
    EXPECT_FALSE(blocked());
    EXPECT_EQ(w.enemies().serialize().at("disabledCover"), nlohmann::json(expected));
    save::apply(save::parse(pending), w);
    EXPECT_TRUE(blocked());
    for (int i = 0; i < 3; ++i) w.tick({});
    EXPECT_FALSE(blocked());
    EXPECT_EQ(w.enemies().serialize().at("disabledCover"), nlohmann::json(expected));
}

// 0x54112D looks up the marker on the current pose. These fires travel over 7000 units
// from bind, one on a rider of the rolling corridor, one on the rising temple statue.
TEST(ProgressionReal, FireMarkersRideAnimatedObjects) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    fx::Library library(bf);
    struct Scene { const char* unit; int uid, ticks, marker; const char* clip; vec3 target; };
    for (const Scene& scene : {Scene{"l1_ship_sinking_hall", 1076, 120, -3, "fallingbarrels", {-6335, -4644, 216}},
                               Scene{"l4_ballcourt", 5466, 701, -1, "initialraise", {-5702, 15780, 6443}}}) {
        SCOPED_TRACE(scene.unit);
        game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), scene.unit, anims);
        w.script().setBigfile(&bf);
        w.tick({});
        w.script().call(scene.uid, 54);
        for (int i = 0; i < scene.ticks; ++i) w.tickWhileCinematicPlays();
        const auto check = [&] {
            const auto clips = w.objectClips();
            const auto it = std::ranges::find(clips, scene.uid, &game::World::ObjectClip::uid);
            ASSERT_NE(it, clips.end());
            ASSERT_EQ(it->clip, scene.clip);
            const auto f = library.get(it->object);
            ASSERT_TRUE(f);
            const auto frame = it->model * f->frame(scene.marker, w.objectBones(scene.uid));
            EXPECT_LT(glm::distance(vec3(frame[3]), scene.target), 2.0f);
        };
        check();
        save::apply(save::parse(save::serialize(save::capture(w))), w);
        check();
    }
}

// l4_ballcourt Xibalba exit switch 5469 reopens the temple (docs/formats/ANIMGRAPH.md): its vt 55 calls the temple
// reveal 5464's vt 54 "ReopenFromXibalba": modifiable 7 enters state 3 (BothSidesOpen), the 0x20000 stimulus starts
// transition 4 (TimerA) -> state 5, whose 300-frame timer plays TimerB -> 6 -> TimerB_Done -> 7. The switch is locked
// until the key is in keyhole 6501 (BallcourtExitSwitchLockedUntilTheKey): the keyhole's vt 20 (1) frees it first.
TEST(ProgressionReal, TempleRevealReopens) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l4_ballcourt", anims);
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 60; ++i) w.tick({});
    w.script().call(6501, 20, {1}); // the key goes in
    for (int i = 0; i < 10; ++i) w.tick({});
    const auto* temple = w.script().find(5464);
    const auto* sw = w.script().find(5469);
    ASSERT_TRUE(temple && temple->graph && temple->graph->set->graph && sw);
    EXPECT_EQ(temple->graph->state, 0);
    const auto closed = *w.script().pose(*temple);
    // 100 in front of it (its +X, facing 3.09 rad), facing it: inside its use record's cone (ca_ei_switch_wall_autoreset,
    // 95 degrees about +X, 0x6F3A50 Engagement_TestFacingCone), which its origin is not
    const vec3 front = sw->pos + vec3(std::cos(sw->rot.z), std::sin(sw->rot.z), 0) * 100.0f;
    place(w, front, sw->rot.z + glm::pi<float>());
    game::Actions use;
    use.interact = true;
    w.tick(use);
    std::vector<int> states{temple->graph->state};
    for (int i = 0; i < 60 * 180 && states.back() != 7; ++i) {
        w.tick({});
        if (temple->graph->state != states.back()) states.push_back(temple->graph->state);
    }
    EXPECT_EQ(states, (std::vector<int>{0, 3, 5, 6, 7}));
    // Transition 6 calls 5477 vt 56 even on this key-only route. Query 5 (s9 == 3) must
    // reject the unsolved dial. Query 0 (s7 == 1) would incorrectly release it with command 6.
    const auto dial = w.uberState(5477);
    ASSERT_TRUE(dial && dial->size() > 9);
    EXPECT_EQ((*dial)[7], 1u);
    EXPECT_EQ((*dial)[9], 1u);
    EXPECT_EQ((*dial)[1], 0u) << "the exit switch cannot unlock the headless jaguar";
    const auto open = w.script().pose(*temple);
    ASSERT_TRUE(open);
    EXPECT_TRUE(std::ranges::any_of(std::views::iota(size_t(0), open->size()), [&](size_t i) { return moved((*open)[i], closed[i]); }))
        << "the temple stands open";
}

// OU-PZL-009. Switch 5469 (ca_ei_switch_wall_autoreset, script 13914) without sticky +36: its state-0 constructor logs
// "Disabling xibablba exit switch" and calls vt 61 -> modifiable 7 (2), the graph's locked state id 2, whose use is a
// failed try (id 2 -use-> id 2). Keyhole 6501 vt 20 (1) calls 5469 vt 62: sticky +36, vt 60 -> modifiable 7 (1)
// [O bytecode]. tru.exe 0x79ABA0 ScriptNative_modifiable_fn7 -> 0x4A5A90 ScriptTarget_PostSetState posts 0x2E to every receiver; handler 0x6B4440 AnimGraph_HandleMessage -> 0x6B453B (in AnimGraph_HandleMessage) enters the
// state by id. Ours honoured 7 on `ar_ei_switch_oneway` only, so the switch opened the exit without the key.
TEST(ProgressionReal, BallcourtExitSwitchLockedUntilTheKey) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l4_ballcourt", anims);
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 60; ++i) w.tick({});
    const auto* temple = w.script().find(5464);
    const auto* sw = w.script().find(5469);
    ASSERT_TRUE(temple && temple->graph && sw && sw->script);
    const auto id = [&] { const auto f = sw->script->fields.find(4); return f == sw->script->fields.end() ? -1 : int32_t(f->second); };
    EXPECT_EQ(id(), 2) << "the constructor's modifiable 7 (2): locked";
    const vec3 front = sw->pos + vec3(std::cos(sw->rot.z), std::sin(sw->rot.z), 0) * 100.0f;
    const auto pull = [&] {
        place(w, front, sw->rot.z + glm::pi<float>());
        game::Actions use;
        use.interact = true;
        w.tick(use);
        for (int i = 0; i < 600 && temple->graph->state == 0; ++i) w.tick({});
    };
    pull();
    EXPECT_EQ(temple->graph->state, 0) << "a failed try: the exit stays shut";
    EXPECT_EQ(id(), 2) << "and the switch locked";
    for (int i = 0; i < 120; ++i) w.tick({});
    w.script().call(6501, 20, {1}); // the key goes in
    for (int i = 0; i < 10; ++i) w.tick({});
    EXPECT_EQ(id(), 1) << "freed: modifiable 7 (1)";
    pull();
    EXPECT_EQ(temple->graph->state, 3) << "the switch now reopens the temple";
}

// l5_valaskjalf chains 6943 / 6944 (ar_ani_infinite_chain, uber: state 0 rest, command 0 (trigger 16 param 0) -> 1
// running, command 1 -> 2 detach -> 3 after 1 s -> 1): unlike 6939-6942, whose constructors send command 0 after 3 s,
// they start running only when the jammed gear 6985 (vt 34, its joint range 45..180) sends their command members
// (CALL4 uberobjectbase 1). Detach volumes 7025 / 7026 (vt 55: their command 1 local) change them only after that
// [O bytecode]; before it the command finds no transition, as in tru.exe (0x4D4BE0 UberSection_StartTransitionByTrigger).
TEST(ProgressionReal, ValaskjalfChainsDetach) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l5_valaskjalf", anims,
                  game::Spawn{{0, 0, -1e6f}, 0});
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 300; ++i) w.tick({});
    const auto state = [&](int32_t id) { const auto* s = w.uberState(id); return s && !s->empty() ? (*s)[0] : 99u; };
    const auto enter = [&](int32_t volume) {
        place(w, w.script().find(volume)->pos - vec3(0, 0, script::kTestPointHeight), 0);
        for (int i = 0; i < 20; ++i) w.tick({});
    };
    EXPECT_EQ(state(6939), 1u) << "6939 runs from its constructor";
    for (const int32_t chain : {6943, 6944}) EXPECT_EQ(state(chain), 0u) << chain << " at rest";
    enter(7025);
    EXPECT_EQ(state(6944), 0u) << "no detach before the chain runs";
    place(w, vec3(0, 0, -1e6f), 0);
    for (int i = 0; i < 60; ++i) w.tick({});
    w.script().call(6985, 34); // the freed jammed gear
    for (int i = 0; i < 60; ++i) w.tick({});
    for (const int32_t chain : {6943, 6944}) EXPECT_EQ(state(chain), 1u) << chain << " runs";
    for (const auto& [volume, chain] : {std::pair{7025, 6944}, std::pair{7026, 6943}}) {
        enter(volume);
        EXPECT_EQ(state(chain), 2u) << volume << " detaches " << chain << " (1 -> 2)";
        place(w, vec3(0, 0, -1e6f), 0);
        for (int i = 0; i < 180; ++i) w.tick({});
        EXPECT_EQ(state(chain), 1u) << chain << " runs again (2 -> 3 -> 1)";
    }
    for (const int32_t uid : {6985, 6943, 6944, 7025, 7026})
        for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, uid) << key.second;
}
// ---- receptacles (docs/GAMEPLAY.md "Inserting a portable") ---------------------------------------------------------
namespace {
// The frame of an engagement record of object `o` (its HInfo marker `segment`, else the instance), as World::engages.
glm::mat4 engagementFrame(const physics::ObjectPhysics& p, const script::Object& o, int segment) {
    glm::mat4 f = glm::translate(glm::mat4(1), o.pos + o.offset) * glm::rotate(glm::mat4(1), o.rot.x, {1, 0, 0}) *
                  glm::rotate(glm::mat4(1), o.rot.y, {0, 1, 0}) * glm::rotate(glm::mat4(1), o.rot.z, {0, 0, 1}) * o.body;
    for (const auto& m : p.hmarkers)
        if (segment >= 0 && m.id == segment)
            return f * (size_t(m.segment) < p.segments.size() ? p.segments[size_t(m.segment)] : glm::mat4(1)) * glm::translate(glm::mat4(1), m.pos) *
                   glm::rotate(glm::mat4(1), m.rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), m.rot.y, {0, 1, 0}) * glm::rotate(glm::mat4(1), m.rot.z, {0, 0, 1});
    return f;
}
// Floors where Lara standing has a query point (World::kEngageZ0 + 0 / 1 / 2 x kEngageStep above her feet) inside one of
// `records` of `kind` (in `p`'s model posed by `base`), nearest the record's centre first, facing it.
std::vector<std::pair<vec3, float>> engageSpotsIn(const game::World& w, const physics::ObjectPhysics& p, const glm::mat4& base,
                                                  const std::vector<physics::Engagement>& records, int kind, size_t most = 40) {
    std::vector<std::tuple<float, vec3, float>> found;
    for (const auto& e : records) {
        if (e.kind != kind) continue;
        glm::mat4 f = base;
        for (const auto& m : p.hmarkers)
            if (e.segment >= 0 && m.id == e.segment) {
                f = base * (size_t(m.segment) < p.segments.size() ? p.segments[size_t(m.segment)] : glm::mat4(1)) * glm::translate(glm::mat4(1), m.pos) *
                    glm::rotate(glm::mat4(1), m.rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), m.rot.y, {0, 1, 0}) * glm::rotate(glm::mat4(1), m.rot.z, {0, 0, 1});
                break;
            }
        const glm::mat4 inv = glm::inverse(f);
        const vec3 c(f * glm::vec4(e.centre, 1));
        const auto inside = [&](vec3 feet) {
            for (int k = 0; k < 3; ++k) {
                const float z = game::World::kEngageZ0 + float(k) * game::World::kEngageStep;
                const vec3 q = vec3(inv * glm::vec4(feet + vec3(0, 0, z), 1)) - e.centre;
                if (e.shape == 0) { if (glm::dot(q, q) < e.radius * e.radius) return true; continue; }
                const float b = q.z + e.height * 0.5f;
                if (glm::dot(glm::vec2(q), glm::vec2(q)) >= e.radius * e.radius || b < 0 || b >= e.height) continue;
                if (e.shape == 2 && std::abs(std::remainder(std::atan2(q.y, q.x) - e.heading, glm::two_pi<float>())) >= e.half) continue;
                return true;
            }
            return false;
        };
        const float r = e.radius + 50;
        for (float dx = -r; dx <= r; dx += 25)
            for (float dy = -r; dy <= r; dy += 25)
                for (float top = c.z + r + 400; top > c.z - r - 900;) {
                    const auto g = w.collision().groundProbe(vec3(c.x + dx, c.y + dy, top), top - (c.z - r - 900));
                    if (!g) break;
                    if (inside(g->point))
                        found.emplace_back(glm::length(glm::vec2(g->point - c)), g->point + vec3(0, 0, 5), std::atan2(c.y - g->point.y, c.x - g->point.x));
                    top = g->point.z - 60;
                }
    }
    std::ranges::sort(found, {}, [](const auto& t) { return std::get<0>(t); });
    std::vector<std::pair<vec3, float>> out;
    // Not where her standing capsule would be inside a terrain wall: no one stands there (a placement there is pushed
    // out, OU-PLY-012; l5_valgrind cog 7312's socket spots lie 72 units inside the wall behind it).
    const auto embedded = [&](vec3 feet) {
        const auto& t = game::defaultTuning();
        for (const auto& h : w.collision().overlapCapsule(feet + vec3(0, 0, t.stepUp + t.radius), feet + vec3(0, 0, t.capsuleTop - t.radius), t.radius))
            if (h.dynamic < 0 && t.radius - h.t > 0.5f && std::abs(h.normal.z) < 0.5f) return true;
        return false;
    };
    for (const auto& [d, at, yaw] : found)
        if (out.size() < most && !embedded(at)) out.push_back({at, yaw});
    for (const auto& e : records) // last: swimming there (l7_arctic_sea, under water), her middle at the record's centre
        if (e.kind == kind) {
            glm::mat4 f = base;
            for (const auto& m : p.hmarkers)
                if (e.segment >= 0 && m.id == e.segment)
                    f = base * (size_t(m.segment) < p.segments.size() ? p.segments[size_t(m.segment)] : glm::mat4(1)) * glm::translate(glm::mat4(1), m.pos) *
                        glm::rotate(glm::mat4(1), m.rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), m.rot.y, {0, 1, 0}) * glm::rotate(glm::mat4(1), m.rot.z, {0, 0, 1});
            // In water the middle query point is at Lara's origin. Only the standing profile adds a height.
            out.push_back({vec3(f * glm::vec4(e.centre, 1)), 0.0f});
        }
    return out;
}
// ... of object `o`'s records (every set).
std::vector<std::pair<vec3, float>> engageSpots(const cdc::BigfileSet& bf, const game::World& w, const script::Object& o, int kind) {
    const auto p = physics::loadObjectPhysics(cdc::parseDrm(*bf.read("pc-w\\" + o.name + ".drm")));
    std::vector<physics::Engagement> records;
    for (const auto& set : p.engagements) records.insert(records.end(), set.records.begin(), set.records.end());
    return engageSpotsIn(w, p, engagementFrame(p, o, -1), records, kind);
}
// Lara at each spot in turn (settling there), one interact press, until `done`; true when it held.
bool interactFrom(game::World& w, const std::vector<std::pair<vec3, float>>& spots, const std::function<bool()>& done) {
    game::Actions use;
    use.interact = true;
    for (const auto& [at, yaw] : spots) {
        place(w, at, yaw);
        for (int i = 0; i < 20; ++i) w.tick({});
        const auto st = w.player().state().state; // standing, or swimming (World::carryReady)
        if (st != game::State::Idle && st != game::State::SwimTread && st != game::State::SwimSurface && st != game::State::SwimUnder) continue;
        w.tick(use), w.tick({});
        finishMove(w);
        if (done()) return true;
    }
    return false;
}
int16_t graphStateId(const game::World& w, int32_t uid) {
    const auto* o = w.script().find(uid);
    return o && o->graph && o->graph->set->graph ? o->graph->set->graph->states[size_t(o->graph->state)].index : -1;
}
std::unique_ptr<game::World> receptacleWorld(const cdc::BigfileSet& bf, const std::string& unit, bool withEnemies = false) {
    static const auto anims = game::loadLaraAnims(bf);
    auto w = std::make_unique<game::World>(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), unit, anims,
                                           game::Spawn{{0, 0, -1e6f}, 0});
    w->script().setBigfile(&bf);
    // Generators register on the first tick. Bhogavati dispatcher 2997 enables 2993 when the hand moves.
    if (withEnemies) w->enemies().setBigfile(&bf);
    w->onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 30; ++i) w->tick({});
    return w;
}

// Isolated mechanism fixtures. Place Lara at a fixture boundary, then drive World::tick and wait
// for the actual section, graph and joint changes. These do not cover the routes between platforms.
void runInput(game::World& w, int ticks, game::Actions input = {}) {
    for (int i = 0; i < ticks; ++i) w.tick(input);
}

std::unique_ptr<game::World> bhogavatiWorld(const cdc::BigfileSet& bf, bool withEnemies = true) {
    auto w = receptacleWorld(bf, "l2_puzzleroom", withEnemies);
    runInput(*w, 330); // the crystal's script has an initial three-second wait
    return w;
}

// One continuous grip through each change of direction. The hinge coordinate in Jolt is radians,
// the authored watch thresholds are in degrees and the slide uses linear game units.
bool moveMirror(game::World& w, int uid, vec2 stick, int joint, float goal) {
    if (!w.uberJoint(uid, joint)) return false;
    game::Actions push;
    push.interact = true;
    push.move = stick;
    const auto position = [&] {
        const auto& j = *w.uberJoint(uid, joint);
        return j.hinge ? glm::degrees(j.x) : j.x;
    };
    const float start = position();
    for (int i = 0; i < 2400; ++i) {
        w.tick(push);
        if (!w.uberJoint(uid, joint)) return false;
        if ((goal - start) * (goal - position()) <= 0) return w.player().state().state == game::State::Block;
    }
    return false;
}

void alignBhogavatiMirrors(game::World& w) {
    ASSERT_TRUE(w.uberState(2072) && w.uberState(2073) && w.uberState(2057));
    ASSERT_EQ((*w.uberState(2073))[1], 1u);
    ASSERT_EQ((*w.uberState(2072))[1], 7u);
    std::vector<int16_t> calls;
    w.script().onCall = [&](int32_t from, int32_t to, int16_t vt) {
        if ((from == 2072 || from == 2073) && to == 2057) calls.push_back(vt);
    };
    // Entering slide range 4 starts 1 -> 2. Its unanimated transition finishes on the next
    // section update (0x4D7550), so check the unlocked hinge on the first turn input, not mid-slide.
    const auto startTurn = [&](int uid, float lo, float hi) {
        const float slide = w.uberJoint(uid, 1)->x;
        EXPECT_GE(slide, lo);
        EXPECT_LT(slide, hi);
        EXPECT_NEAR(glm::degrees(w.uberJoint(uid, 0)->x), -90.0f, 0.5f);
        game::Actions turn;
        turn.interact = true;
        turn.move = {1, 0};
        w.tick(turn);
        EXPECT_EQ(w.player().state().state, game::State::Block);
        EXPECT_EQ((*w.uberState(uid))[1], 2u);
    };
    place(w, {-19160, 41087, -2348}, glm::pi<float>());
    runInput(w, 6);
    ASSERT_EQ(w.engaged().uid, 2073);
    ASSERT_TRUE(moveMirror(w, 2073, {0, 1}, 1, 1263));
    startTurn(2073, 1254.74f, 1273.7f);
    EXPECT_LT(w.player().state().pos.x, -21100.0f) << "the turned slide carries her, too";
    EXPECT_TRUE(calls.empty());
    // Clockwise via -240 instead of counterclockwise via +120. The watch sees the same sector.
    ASSERT_TRUE(moveMirror(w, 2073, {1, 0}, 0, -240));
    runInput(w, 70);
    EXPECT_EQ((*w.uberState(2073))[1], 9u);
    EXPECT_NEAR(glm::degrees(w.uberJoint(2073, 0)->x), -240.0f, 0.5f);
    EXPECT_NEAR(w.uberJoint(2073, 1)->x, 1264.22f, 1.0f);
    EXPECT_EQ(calls, std::vector<int16_t>{59});
    place(w, {-21000, 39750, -2348}, glm::radians(60.0f));
    runInput(w, 6);
    ASSERT_EQ(w.engaged().uid, 2072);
    ASSERT_TRUE(moveMirror(w, 2072, {1, 0}, 0, -90));
    EXPECT_EQ((*w.uberState(2072))[1], 8u);
    ASSERT_TRUE(moveMirror(w, 2072, {0, 1}, 1, 2527));
    startTurn(2072, 2518.96f, 2537.93f);
    EXPECT_EQ(calls, std::vector<int16_t>{59}) << "the second fan has not turned into its beam yet";
    ASSERT_TRUE(moveMirror(w, 2072, {1, 0}, 0, -61));
    runInput(w, 70);
    EXPECT_EQ((*w.uberState(2072))[1], 9u);
    EXPECT_NEAR(glm::degrees(w.uberJoint(2072, 0)->x), -61.0f, 0.5f);
    EXPECT_NEAR(w.uberJoint(2072, 1)->x, 2528.45f, 1.0f);
    EXPECT_EQ(calls, (std::vector<int16_t>{59, 61}));
    w.script().onCall = {};
    // Both mirrors and the crystal are ready. Neither hand received a gem, so there is no light.
    EXPECT_EQ(*w.uberState(2057), (std::vector<uint32_t>{0, 0, 1, 1, 1}));
    EXPECT_TRUE(w.script().failures().empty());
}
} // namespace

TEST(ProgressionReal, BhogavatiMirrorTracksAndAlignment) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    // Mechanics only. The full room fixture below includes generators, carried gems and both arms.
    auto wp = bhogavatiWorld(bf, false);
    alignBhogavatiMirrors(*wp);
}

TEST(ProgressionReal, BhogavatiPanTestsTheJumpProxyNotTheFeet) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = bhogavatiWorld(bf, false);
    auto& w = *wp;
    const auto pan = w.collision().groundProbe({-25466, 43977, 2000}, 1000, collision::kPlayerRayObjectMask);
    ASSERT_TRUE(pan && pan->dynamic >= 0);
    ASSERT_EQ(w.collision().dynamics[pan->dynamic].id, 2063);
    game::PlayerState jump;
    jump.state = game::State::Jump;
    jump.clip = "NG_InAir_Feet_Forward_stage1";
    jump.jumpQuery = 1;
    jump.jumpTime = 0.5f;
    jump.runJump = true;
    // At the rim a running jump can put the feet 67 below the pan while the proxy clears it.
    jump.pos = pan->point - vec3(0, 0, 67);
    w.restore(jump, 0, 0);
    uint32_t contact = 0;
    ASSERT_TRUE(w.waterNative(2063, "larabase", 6, {}, contact));
    EXPECT_EQ(contact, 0u);
    // A plate driven into the torso still registers a deep contact.
    jump.pos = pan->point - vec3(0, 0, 315);
    w.restore(jump, 0, 0);
    ASSERT_TRUE(w.waterNative(2063, "larabase", 6, {}, contact));
    EXPECT_GT(contact, 0u);
    // The upright proxy begins 141.6 above the feet. Even a quarter-unit
    // penetration is one to the script, not rounded down to no contact.
    place(w, pan->point - vec3(0, 0, 141.85f), 0);
    ASSERT_TRUE(w.waterNative(2063, "larabase", 6, {}, contact));
    EXPECT_EQ(contact, 1u);
    const auto saved = save::serialize(save::capture(w));
    place(w, pan->point, 0);
    save::apply(save::parse(saved), w);
    ASSERT_TRUE(w.waterNative(2063, "larabase", 6, {}, contact));
    EXPECT_EQ(contact, 1u);
}

TEST(ProgressionReal, BhogavatiOppositePanBeforeArmStops) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = bhogavatiWorld(bf);
    auto& w = *wp;
    ASSERT_TRUE(w.uberJoint(2063, 0) && w.uberJoint(2063, 1) && w.uberState(2060));
    ASSERT_EQ((*w.uberState(2063))[0], 5u);
    EXPECT_NEAR(w.uberJoint(2063, 0)->x, 0, 0.001f);
    place(w, {-25466, 43977, 2000}, glm::pi<float>());
    runInput(w, 100);
    const float moving = glm::degrees(w.uberJoint(2063, 0)->x);
    ASSERT_GT(moving, 1.0f);
    ASSERT_LT(moving, 16.0f);
    EXPECT_NEAR(w.uberJoint(2063, 0)->x, w.uberJoint(2063, 1)->x, 0.001f);
    const auto bytes = save::serialize(save::capture(w));
    auto restored = bhogavatiWorld(bf);
    ASSERT_NO_THROW(save::apply(save::parse(bytes), *restored));
    for (int i = 0; i < 316; ++i) {
        w.tick({});
        restored->tick({});
        ASSERT_NEAR(restored->uberJoint(2063, 0)->x, w.uberJoint(2063, 0)->x, 0.002f) << i;
    }
    EXPECT_NEAR(glm::degrees(w.uberJoint(2063, 0)->x), 30.0f, 0.1f);
    EXPECT_EQ((*w.uberState(2063))[0], 2u);
    EXPECT_LT(w.player().state().pos.z, 1500.0f);
    place(w, {-25800, 45003, 2250}, 0);
    runInput(w, 410);
    // The stronger motor holds until the arm's completion callback. A heavier proxy crossed the
    // return watch too early, trapping the mechanism in state 6 even with the other pan down.
    EXPECT_GT(glm::degrees(w.uberJoint(2063, 0)->x), 15.0f);
    EXPECT_EQ((*w.uberState(2063))[0], 2u);
    runInput(w, 1300);
    EXPECT_NEAR(glm::degrees(w.uberJoint(2063, 0)->x), 0.0f, 0.1f);
    EXPECT_EQ((*w.uberState(2063))[0], 5u);
    EXPECT_EQ((*w.uberState(2060))[0], 2u);
    EXPECT_TRUE(w.script().failures().empty());
}

TEST(ProgressionReal, SerpentChinLoadsValveOnlyWhenSuspended) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l4_pool");
    auto& w = *wp;
    w.chapter = 4;
    const auto depth = [&] {
        uint32_t bits = 0;
        EXPECT_TRUE(w.waterNative(5608, "watervolumebase", 4, {}, bits));
        return std::bit_cast<float>(bits);
    };
    // Isolate the cable from the pillar route. First close the valve with the pole.
    place(w, {-6302, -245, 2844}, 0);
    runInput(w, 90);
    place(w, {-2383, 1650, 3466}, -glm::half_pi<float>());
    runInput(w, 210);
    ASSERT_EQ(w.player().state().state, game::State::PoleHang);
    game::Actions drop;
    drop.drop = true;
    w.tick(drop);
    // Throw from the stone lip. Directly below the ring there is only goo:
    // the rope would already be carrying her and Jump would release it.
    const auto chin = w.grappleTargetNow(5612);
    ASSERT_TRUE(chin && w.uberJoint(5612, 0));
    EXPECT_FALSE(w.grappleTargetNow(5633));
    const vec3 lip(-4300, -300, 2865);
    const vec3 toChin = chin->sight - lip;
    place(w, lip, std::atan2(toChin.y, toChin.x));
    runInput(w, 4);
    game::Actions hook;
    hook.grapple = true;
    w.tick(hook);
    runInput(w, 26);
    ASSERT_EQ(w.player().state().grappleContact(), 5612);
    ASSERT_EQ(w.player().state().state, game::State::GrapplePull);
    const float draining = depth();
    runInput(w, 10);
    EXPECT_LT(depth(), draining);
    // The pole's reveal suppresses directional input until the pool has drained.
    for (int i = 0; i < 900 && !w.script().playerControl(); ++i) w.tick({});
    ASSERT_TRUE(w.script().playerControl());
    ASSERT_EQ(w.player().state().state, game::State::GrapplePull);
    const float drained = depth();
    game::Actions jump;
    jump.move.y = 1;
    jump.jump = true;
    w.tick(jump);
    runInput(w, 10);
    ASSERT_EQ(w.player().state().clip, "combat_jumpf_takeoff");
    EXPECT_NEAR(glm::degrees(w.uberJoint(5612, 0)->x), -20, 0.1f);
    EXPECT_LT(depth(), draining);
    EXPECT_FLOAT_EQ(depth(), drained);
    runInput(w, 80);
    ASSERT_EQ(w.player().state().state, game::State::GrappleSwing);
    ASSERT_EQ(w.player().state().grappleContact(), 5612);
    EXPECT_NEAR(glm::degrees(w.uberJoint(5612, 0)->x), 0, 0.2f);
    const float filling = depth();
    runInput(w, 60);
    EXPECT_GT(depth(), filling + 20);
    EXPECT_FALSE(w.health().dead());
    // The same intro must resolve when a script really does birth it.
    w.script().birth(5633);
    w.tick({});
    EXPECT_TRUE(w.grappleTargetNow(5633));
}

TEST(ProgressionReal, SerpentPoleClosesGooValve) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l4_pool");
    auto& w = *wp;
    w.chapter = 4;
    const auto depth = [&] {
        uint32_t bits = 0;
        EXPECT_TRUE(w.waterNative(5608, "watervolumebase", 4, {}, bits));
        return std::bit_cast<float>(bits);
    };
    // Approach trigger 5626 extends the pole but does not load the hinge.
    place(w, {-6302, -245, 2844}, 0);
    runInput(w, 90);
    ASSERT_TRUE(w.uberJoint(5612, 0));
    EXPECT_NEAR(w.uberJoint(5612, 0)->x, 0, 0.002f);
    ASSERT_NEAR(depth(), 2022.5f, 1);
    // Catch the extended pole beside the first head, outside the hint volume.
    place(w, {-2383, 1650, 3466}, -glm::half_pi<float>());
    runInput(w, 60);
    ASSERT_EQ(w.player().state().state, game::State::PoleHang);
    EXPECT_NEAR(glm::degrees(w.uberJoint(5612, 0)->x), -20, 0.1f);
    EXPECT_NEAR(w.player().state().pos.z, 3202, 5);
    game::Actions release;
    release.drop = true;
    runInput(w, 30, release);
    EXPECT_NE(w.player().state().state, game::State::PoleHang);
    const float releasing = depth();
    EXPECT_LT(releasing, 2022);
    runInput(w, 90);
    EXPECT_LT(depth(), releasing - 100);
    EXPECT_NEAR(glm::degrees(w.uberJoint(5612, 0)->x), -20, 0.1f);
}

TEST(ProgressionReal, BhogavatiPoleLoadsScaleUntilRelease) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = bhogavatiWorld(bf);
    auto& w = *wp;
    ASSERT_TRUE(w.uberJoint(2066, 0) && w.uberJoint(2066, 2) && w.uberState(2059));
    ASSERT_EQ((*w.uberState(2066))[0], 2u);
    EXPECT_NEAR(glm::degrees(w.uberJoint(2066, 2)->x), -23.0f, 0.1f);
    place(w, {-15091, 45450, 3800}, 0);
    runInput(w, 26);
    ASSERT_EQ(w.player().state().state, game::State::Perch);
    const float above = w.player().state().pos.z;
    runInput(w, 130);
    EXPECT_LT(w.player().state().pos.z, above - 400);
    EXPECT_EQ((*w.uberState(2066))[0], 1u);
    EXPECT_NEAR(w.uberJoint(2066, 2)->x, 0, 0.002f);
    EXPECT_NEAR(w.uberJoint(2066, 0)->x, w.uberJoint(2066, 2)->x, 0.002f);
    game::Actions letGo;
    letGo.drop = true;
    runInput(w, 20, letGo);
    runInput(w, 80);
    ASSERT_EQ(w.player().state().state, game::State::PoleHang);
    runInput(w, 30, letGo);
    runInput(w, 870);
    EXPECT_EQ(w.player().state().state, game::State::Idle);
    EXPECT_EQ((*w.uberState(2059))[0], 1u);
    EXPECT_EQ((*w.uberState(2066))[0], 1u);
    runInput(w, 1500); // no cage below the pan, the weight wins after the delay
    EXPECT_NEAR(glm::degrees(w.uberJoint(2066, 0)->x), -23.0f, 0.1f);
    EXPECT_NEAR(w.uberJoint(2066, 0)->x, w.uberJoint(2066, 2)->x, 0.002f);
    EXPECT_EQ((*w.uberState(2059))[0], 2u);
    EXPECT_TRUE(w.script().failures().empty());
}

namespace {
void collectBhogavatiGems(game::World& w) {
    runInput(w, 330);
    game::Actions use;
    use.interact = true;
    for (const int uid : {2388, 2398}) {
        SCOPED_TRACE(uid);
        const bool right = uid == 2388;
        const int holder = right ? 2397 : 2396;
        ASSERT_EQ(w.insertedIn(uid), holder);
        ASSERT_EQ(graphStateId(w, uid), 10) << "the chest explicitly enables pickup";
        place(w, right ? vec3(-27500, 27574, 981) : vec3(-13429, 27535, 981), right ? glm::pi<float>() : 0.0f);
        runInput(w, 6);
        ASSERT_EQ(w.engaged().uid, uid);
        w.tick(use);
        runInput(w, 28);
        EXPECT_EQ(w.insertedIn(uid), holder) << "her pickup clip has not reached 0x4E";
        EXPECT_EQ(w.heldPortable(), 0);
        runInput(w, 32);
        EXPECT_EQ(graphStateId(w, holder), 1);
        EXPECT_EQ(graphStateId(w, uid), 1);
        EXPECT_EQ(w.heldPortable(), uid);
        runInput(w, 240);
        ASSERT_EQ(graphStateId(w, uid), 2);
        EXPECT_TRUE(w.script().find(uid)->hidden);
    }
    ASSERT_EQ(w.stowedPortables(), (std::vector<int32_t>{2388, 2398}));
    // Explicit fixture boundary in place of the return traversal. Both instances are the original
    // pickups, not the parked duplicate gems 2964 and 2965 from the puzzle room.
    w.enterUnit("l2_puzzleroom", std::nullopt, 0);
    runInput(w, 360);
    ASSERT_EQ(graphStateId(w, 2388), 2);
}

void raiseBhogavatiRightHand(game::World& w) {
    game::Actions use;
    use.interact = true;
    ASSERT_TRUE(w.uberState(2060) && w.uberState(2057));
    ASSERT_EQ(w.engagementCentres(2060, 5).size(), 1u);
    EXPECT_GT(w.engagementCentres(2060, 5).front().z, 8500.0f);
    place(w, {-25466, 43977, 2000}, glm::pi<float>());
    runInput(w, 1126);
    ASSERT_EQ((*w.uberState(2060))[0], 1u);
    ASSERT_EQ(w.engagementCentres(2060, 5).size(), 1u);
    EXPECT_NEAR(w.engagementCentres(2060, 5).front().z, 5035, 3);
    place(w, {-24379, 49070, 4620}, glm::half_pi<float>());
    runInput(w, 28);
    ASSERT_EQ(w.engaged().uid, 2060);
    w.tick(use);
    runInput(w, 60);
    EXPECT_EQ(w.insertedIn(2388), 0) << "wait for her 0x4D event";
    EXPECT_EQ(w.heldPortable(), 2388) << "0x51 takes the gem from inventory first";
    EXPECT_EQ(graphStateId(w, 2388), 5);
    EXPECT_FALSE(w.script().find(2388)->hidden);
    EXPECT_EQ(w.uberHiddenGroups(2060, -1), 2u) << "the hand's gem is still hidden";
    runInput(w, 220);
    ASSERT_EQ(w.insertedIn(2388), 2060);
    EXPECT_EQ(graphStateId(w, 2388), 4);
    EXPECT_EQ(w.stowedPortables(), std::vector<int32_t>{2398});
    EXPECT_EQ(w.heldPortable(), 0);
    EXPECT_TRUE(w.script().find(2388)->hidden) << "retire the carried mesh, not the attachment";
    EXPECT_FALSE(w.script().find(2060)->hidden);
    EXPECT_EQ(w.uberHiddenGroups(2060, -1), 0u) << "section 0 reveals the hand's gem";
    ASSERT_EQ(w.engagementCentres(2388, 4).size(), 1u);
    EXPECT_NEAR(w.engagementCentres(2388, 4).front().z, 5055, 4);
    EXPECT_NE(w.engaged().uid, 2388) << "a socketed gem does not have a removal path";
    w.tick(use);
    runInput(w, 90);
    EXPECT_EQ(w.insertedIn(2388), 2060);
    place(w, {-25800, 45003, 2250}, 0);
    runInput(w, 1246);
    EXPECT_EQ((*w.uberState(2060))[0], 2u);
    EXPECT_TRUE(w.script().find(2388)->hidden);
    EXPECT_EQ(w.uberHiddenGroups(2060, -1), 0u) << "the raised hand keeps the gem visible";
    ASSERT_EQ(w.engagementCentres(2388, 4).size(), 1u);
    EXPECT_NEAR(w.engagementCentres(2388, 4).front().z, 8616, 4);
    EXPECT_TRUE(w.script().failures().empty());
}
} // namespace

TEST(ProgressionReal, BhogavatiNorseGemTravelsWithHand) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l2_norsehub", true);
    auto& w = *wp;
    ASSERT_NO_FATAL_FAILURE(collectBhogavatiGems(w));
    ASSERT_NO_FATAL_FAILURE(raiseBhogavatiRightHand(w));
    EXPECT_EQ((*w.uberState(2057))[1], 3u) << "the raised hand shines past the unaligned mirror";
}

// One running room simulation. Change Lara's position between approaches in this fixture, never
// a mechanism, inventory, script variable or contact. The second hand has to stay down while Lara
// is off the pole and out of the room's pan area, well past the twenty-second hold motor.
TEST(ProgressionReal, BhogavatiCageAndBothBeams) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l2_norsehub", true);
    auto& w = *wp;
    ASSERT_NO_FATAL_FAILURE(collectBhogavatiGems(w));
    ASSERT_NO_FATAL_FAILURE(alignBhogavatiMirrors(w));
    ASSERT_NO_FATAL_FAILURE(raiseBhogavatiRightHand(w));
    ASSERT_EQ(*w.uberState(2057), (std::vector<uint32_t>{0, 2, 1, 2, 2}));
    ASSERT_EQ(graphStateId(w, 2056), 0);
    ASSERT_TRUE(w.uberJoint(2066, 0) && w.uberState(2059));
    game::Actions grip;
    grip.interact = true;
    grip.move = {0, 1};
    const auto push = [&](vec3 pos, float degrees, int ticks, int axis = -1, float target = 0) {
        place(w, pos, glm::radians(degrees));
        runInput(w, 6);
        ASSERT_EQ(w.engaged().uid, 2971);
        for (int i = 0; i < ticks; ++i) {
            w.tick(grip);
            if (axis < 0) continue;
            const auto centres = w.engagementCentres(2971);
            ASSERT_FALSE(centres.empty());
            if (centres.front()[axis] <= target) break;
        }
        ASSERT_EQ(w.player().state().state, game::State::Block);
        runInput(w, 90);
    };
    // Take the cage around the stone lip and press it flush against the scale's side.
    ASSERT_NO_FATAL_FAILURE(push({-13942, 47965, 1154}, -90, 135));
    ASSERT_NO_FATAL_FAILURE(push({-13536, 47001, 1154}, 180, 300, 0, -15495));
    ASSERT_NO_FATAL_FAILURE(push({-15570, 47230, 1154}, -90, 350, 1, 44100));
    ASSERT_NO_FATAL_FAILURE(push({-16045, 44000, 1154}, 0, 240));
    const auto cage = w.engagementCentres(2971);
    ASSERT_FALSE(cage.empty());
    EXPECT_NEAR(cage.front().x, -15478, 5);
    EXPECT_NEAR(cage.front().y, 43910, 50);
    EXPECT_NEAR(glm::degrees(w.uberJoint(2066, 0)->x), -23.0f, 0.2f);
    place(w, {-15091, 45450, 3800}, 0);
    runInput(w, 206);
    ASSERT_EQ(w.player().state().state, game::State::Perch);
    game::Actions drop;
    drop.drop = true;
    runInput(w, 20, drop);
    runInput(w, 80);
    ASSERT_EQ(w.player().state().state, game::State::PoleHang);
    runInput(w, 30, drop);
    // 2052 can reach the pan late. A death here restores the original cage position.
    constexpr int settleTicks = 120;
    runInput(w, settleTicks);
    ASSERT_EQ(w.player().state().state, game::State::Idle);
    game::Actions defend;
    defend.aim = true;
    for (int i = settleTicks; i < 2000; ++i) {
        defend.fire = w.combat().target != nullptr;
        w.tick(defend);
    }
    ASSERT_FALSE(w.health().dead());
    ASSERT_EQ(w.respawns(), 0u);
    ASSERT_EQ((*w.uberState(2066))[0], 3u) << "the return motor is on, the cage supports the load";
    const float blocked = glm::degrees(w.uberJoint(2066, 0)->x);
    EXPECT_LT(blocked, -5.0f);
    EXPECT_GT(blocked, -22.0f);
    ASSERT_EQ((*w.uberState(2059))[0], 1u);
    place(w, {-16153, 49450, 4620}, glm::half_pi<float>());
    runInput(w, 32);
    ASSERT_EQ(w.engaged().uid, 2059);
    EXPECT_EQ(w.uberHiddenGroups(2059, -1), 2u);
    game::Actions use;
    use.interact = true;
    w.tick(use);
    runInput(w, 280);
    ASSERT_EQ(w.insertedIn(2398), 2059);
    EXPECT_EQ(graphStateId(w, 2398), 4);
    EXPECT_TRUE(w.script().find(2398)->hidden);
    EXPECT_FALSE(w.script().find(2059)->hidden);
    EXPECT_EQ(w.uberHiddenGroups(2059, -1), 0u);
    EXPECT_EQ(graphStateId(w, 2056), 0) << "the last beam is still off";
    EXPECT_TRUE(w.stowedPortables().empty());
    int reveals = 0;
    w.script().onCall = [&](int32_t, int32_t to, int16_t vt) { if (to == 2071 && vt == 62) ++reveals; };
    grip.move = {0, -1};
    ASSERT_NO_FATAL_FAILURE(push({-15915, 44000, 1154}, 0, 190));
    EXPECT_EQ(reveals, 0) << "the hand is still rising";
    // The completed puzzle plays the unit's own cue in the reveal dispatch, not just the last arm's music.
    audio::Mixer mixer;
    app::GameSound sound(bf, mixer);
    sound.record = true;
    sound.attach(w);
    const auto room = w.script().unitScriptUid("l2_puzzleroom");
    ASSERT_LT(room, 0);
    std::vector<int32_t> checkpoints;
    for (int i = 0; i < 2010; ++i) {
        const int before = reveals;
        w.tick({});
        sound.tick(w);
        if (reveals != before) {
            EXPECT_TRUE(sound.scriptSoundBusy(room, 116));
            EXPECT_EQ(std::ranges::count(sound.started, "voice:music\\2_thailand\\mystical_reveal_03"), 1);
            EXPECT_EQ(std::ranges::count(sound.started, "voice:music\\2_thailand\\shiva_reveal(1)"), 1);
        }
        for (const auto& e : w.script().events())
            if (e.kind == script::EventKind::Checkpoint) checkpoints.push_back(e.target);
    }
    EXPECT_NEAR(glm::degrees(w.uberJoint(2066, 0)->x), -23.0f, 0.2f);
    EXPECT_EQ((*w.uberState(2059))[0], 2u);
    EXPECT_EQ(*w.uberState(2057), (std::vector<uint32_t>{2, 2, 2, 2, 3}));
    EXPECT_EQ(graphStateId(w, 2056), 1);
    EXPECT_EQ(reveals, 1);
    EXPECT_TRUE(w.script().failures().empty());
    // The lower statue requests a checkpoint, then the last arm does so in the same dispatch.
    EXPECT_EQ(checkpoints, (std::vector<int32_t>{2074, 2067}));
    EXPECT_EQ(w.checkpoint(), (game::CheckpointRef{"l2_puzzleroom", 2067}));
    const auto manual = save::parse(save::serialize(save::captureCheckpoint(w)));
    sound.reset();
    save::apply(manual, w);
    runInput(w, 60);
    sound.tick(w);
    EXPECT_EQ(std::ranges::count(sound.started, "voice:music\\2_thailand\\shiva_reveal(1)"), 1);
    EXPECT_EQ(w.checkpoint(), (game::CheckpointRef{"l2_puzzleroom", 2067}));
    ASSERT_TRUE(w.uberState(2057));
    EXPECT_EQ(*w.uberState(2057), (std::vector<uint32_t>{2, 2, 2, 2, 3}));
    EXPECT_EQ(w.insertedIn(2388), 2060);
    EXPECT_EQ(w.insertedIn(2398), 2059);
    EXPECT_EQ(reveals, 1) << "checkpoint load must not play the completion again";
    EXPECT_EQ(w.respawns(), 0u);
}

// C10-06 isolated mechanism: place Lara in catch range, not on the approach from the bridge.
// No joint samples or script calls: the real pole, its load and the two exit watches drive the gate.
TEST(ProgressionReal, MaproomPoleCarriesLaraToFlushGate) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l2_maproom");
    auto& w = *wp;
    ASSERT_EQ(w.insertedIn(2665), 2664);
    ASSERT_TRUE(w.script().find(2664) && w.script().find(2664)->joint);
    ASSERT_TRUE(w.uberSectionState(2666, 0));
    const auto position = [](const game::World& world) { return world.script().find(2664)->joint->position; };
    const auto inside = [&](int id) {
        return std::ranges::any_of(w.script().find(2664)->joint->ranges, [id](const auto& r) { return r.id == id && r.inside; });
    };
    runInput(w, 150);
    ASSERT_NEAR(position(w), 2000, 0.1f);
    ASSERT_TRUE(inside(9) && inside(4));
    ASSERT_EQ(w.uberSectionState(2666, 0)->state, 0u);
    const int grip = w.markupIndex("@2665", 0);
    ASSERT_GE(grip, 0);
    const auto& pole = w.collision().markup.at(size_t(grip));
    ASSERT_EQ(pole.type, 6);
    ASSERT_EQ(pole.points.size(), 2u);
    const vec3 mid = (pole.points[0] + pole.points[1]) * 0.5f;
    const vec3 along = glm::normalize(pole.points[1] - pole.points[0]);
    place(w, mid + vec3(-along.y, along.x, 0) * 17.0f + vec3(0, 0, -594.0f), std::atan2(along.x, -along.y));
    const auto& s = w.player().state();
    for (int i = 0; i < 60 && s.state != game::State::PoleHang; ++i) w.tick({});
    ASSERT_EQ(s.state, game::State::PoleHang);
    ASSERT_EQ(s.ledge, grip);
    const float start = s.pos.z;
    bool opened = false;
    w.script().onCall = [&](int32_t from, int32_t to, int16_t vt) {
        if (from == 2664 && to == 2666 && vt == 55) opened = true;
    };
    for (int i = 0; i < 360 && position(w) > 1400; ++i) w.tick({});
    ASSERT_LT(position(w), 1800);
    ASSERT_GT(position(w), 800);
    ASSERT_FALSE(inside(9));
    ASSERT_TRUE(inside(4));
    ASSERT_FALSE(opened);
    EXPECT_LT(s.pos.z, start - 150);
    const auto bytes = save::serialize(save::capture(w));
    auto restored = receptacleWorld(bf, "l2_maproom");
    ASSERT_NO_THROW(save::apply(save::parse(bytes), *restored));
    ASSERT_EQ(restored->player().state().state, game::State::PoleHang);
    ASSERT_EQ(restored->player().state().ledge, restored->markupIndex("@2665", 0));
    ASSERT_NEAR(position(*restored), position(w), 0.01f);
    for (int i = 0; i < 360 && position(w) > 750.1f; ++i) {
        w.tick({});
        restored->tick({});
        ASSERT_EQ(s.state, game::State::PoleHang);
        ASSERT_NEAR(position(*restored), position(w), 0.01f) << i;
        ASSERT_EQ(opened, position(w) < 800) << i;
    }
    ASSERT_NEAR(position(w), 750, 0.1f);
    EXPECT_FALSE(inside(4));
    EXPECT_NEAR(w.collision().markup.at(size_t(grip)).points[0].z, mid.z - 1250, 1.0f);
    for (auto* world : {&w, restored.get()}) {
        EXPECT_EQ(world->script().find(2665)->engagement, 2);
        game::Actions release;
        release.drop = true;
        world->tick(release);
        ASSERT_NE(world->player().state().state, game::State::PoleHang);
        runInput(*world, 540);
        EXPECT_NEAR(position(*world), 2000, 0.1f);
        ASSERT_TRUE(world->uberSectionState(2666, 0));
        EXPECT_NE(world->uberSectionState(2666, 0)->state, 0u);
        EXPECT_TRUE(world->script().failures().empty());
    }
}

// l5_valaskjalf_entryb pole-hole lever 7189 (ar_uo_phole_lever) and pole 7190 (ar_pt_pole_a): carried to the lever and
// inserted from inside its engagement record (kind 5, cylinder + cone, needs ar_pt_pole_a), the lever's graph takes the
// insert stimulus (transition 1 -> state 0: vt 19 "It's the insert reaction", vt 20(0) watches its slider -600..-474);
// Lara hanging on the pole weighs the slider into the watch: vt 34 -> reward door 7227 vt 57 (l5_valaskjalf_entry).
// Back on the floor, interact takes the pole out again (0x186: graph stimulus 0x40 -> state 1, empty).
TEST(ProgressionReal, PoleHoleLeverOpensRewardDoor) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l5_valaskjalf_entryb");
    auto& w = *wp;
    std::set<int16_t> doorCalls;
    w.script().onCall = [&](int32_t from, int32_t to, int16_t vt) { if (from == 7189 && to == 7227) doorCalls.insert(vt); };
    const auto lever = [&] { return w.script().find(7189); };
    ASSERT_TRUE(lever() && w.script().find(7190) && w.script().find(7227));
    ASSERT_TRUE(lever()->graph);
    EXPECT_TRUE(w.script().graphAccepts(7189, formats::kStimulusInsert)) << "empty: the insert transition leaves its state";
    const auto& s = w.player().state();
    game::Actions use;
    use.interact = true;
    // Use on the lever without the pole: nothing.
    place(w, lever()->pos + vec3(0, 250, 0), -glm::half_pi<float>());
    for (int i = 0; i < 5; ++i) w.tick({});
    w.tick(use), w.tick({});
    EXPECT_TRUE(w.script().graphAccepts(7189, formats::kStimulusInsert));
    // Pick the pole up, carry it to the lever and insert it.
    place(w, w.script().find(7190)->pos + vec3(80, 0, 0), glm::pi<float>());
    w.tick({}), w.tick(use), w.tick({});
    finishMove(w);
    ASSERT_EQ(w.heldPortable(), 7190);
    ASSERT_EQ(graphStateId(w, 7190), 1);
    const auto before = w.ticks();
    w.script().openPda();
    ASSERT_EQ(w.ticks(), before) << "reading the map does not advance the simulation";
    ASSERT_TRUE(w.script().pdaMarkers().contains("pole_a"));
    const auto& marker = w.script().pdaMarkers().at("pole_a");
    EXPECT_LT(glm::distance(marker.color, vec3(0.8f, 0.4f, 0)), 0.001f);
    const auto* carried = w.script().find(7190);
    EXPECT_LT(glm::distance(marker.position, carried->pos + carried->offset), 1.0f);
    ASSERT_TRUE(interactFrom(w, {{lever()->pos + vec3(0, 250, 0), -glm::half_pi<float>()}}, [&] { return w.insertedIn(7190) == 7189; }));
    EXPECT_EQ(graphStateId(w, 7190), 2);
    EXPECT_FALSE(w.script().pdaMarkers().contains("pole_a")) << "the pole script removed it at insertion";
    w.script().openPda();
    EXPECT_FALSE(w.script().pdaMarkers().contains("pole_a")) << "no longer a loose item";
    EXPECT_EQ(graphStateId(w, 7189), 0) << "inserted (transition 1 -> 0)";
    { // Wine (tru.exe, l5_valaskjalf_entryb, 0x6B5890 Portable_MessageHandler message 0x165 -> 0x6B55D0 Portable_AttachToReceptacleMarker): the pole's instance takes the lever's
      // frame x its attach marker: origin lever + (0.00, 30.86, 1169.26 .. 1170.02 settled), rotation the lever's
      // (0, 0, 90 degrees); the pole's model runs along its own +X, out of the wall.
        const auto* pole = w.script().find(7190);
        const glm::mat4 world = glm::translate(glm::mat4(1), pole->offset) * glm::translate(glm::mat4(1), pole->pos) *
                                glm::rotate(glm::mat4(1), pole->rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), pole->rot.y, {0, 1, 0}) *
                                glm::rotate(glm::mat4(1), pole->rot.z, {0, 0, 1}) * pole->body;
        const vec3 rel = vec3(world[3]) - lever()->pos;
        EXPECT_NEAR(rel.x, 0.0f, 1.0f);
        EXPECT_NEAR(rel.y, 30.86f, 1.0f);
        EXPECT_NEAR(rel.z, 1169.6f, 1.0f);
        EXPECT_NEAR(glm::dot(vec3(world[0]), vec3(0, 1, 0)), 1.0f, 1e-3f) << "pole +X = lever +X = world +Y";
        EXPECT_NEAR(glm::dot(vec3(world[2]), vec3(0, 0, 1)), 1.0f, 1e-3f) << "upright";
    }
    ASSERT_TRUE(lever()->joint);
    EXPECT_EQ(lever()->joint->ranges.size(), 1u) << "vt 20(0): multibody 79 watch -600..-474";
    EXPECT_TRUE(doorCalls.empty());
    const collision::Markup* poleMarkup = nullptr;
    for (const auto& m : w.collision().markup)
        if (m.type == 6 && m.points.size() == 2 && glm::distance(m.points[0], lever()->pos + vec3(0, 30.9f, 1169)) < 60) poleMarkup = &m;
    ASSERT_TRUE(poleMarkup) << "the pole sticks out of the hole: a horizontal pole";
    EXPECT_LT(std::abs(poleMarkup->points[0].z - poleMarkup->points[1].z), 5.0f) << "horizontal";
    const vec3 mid = (poleMarkup->points[0] + poleMarkup->points[1]) * 0.5f;
    // Lara drops onto it from above, hanging across it; her weight slides the lever down into its watch.
    const vec3 along = glm::normalize(poleMarkup->points[1] - poleMarkup->points[0]);
    place(w, mid + vec3(-along.y, along.x, 0) * 17.0f + vec3(0, 0, -594.0f), std::atan2(along.x, -along.y));
    for (int i = 0; i < 60 && s.state != game::State::PoleHang; ++i) w.tick({});
    ASSERT_EQ(s.state, game::State::PoleHang);
    for (int i = 0; i < 180 && doorCalls.empty(); ++i) w.tick({});
    EXPECT_LE(lever()->joint->position, -474.0f);
    EXPECT_EQ(doorCalls, std::set<int16_t>{57}) << "vt 34: \"Lever is trying to open the door\"";
    EXPECT_EQ(s.state, game::State::PoleHang) << "she rides the pole down";
    runInput(w, 60);
    EXPECT_NEAR(lever()->joint->position, -553, 0.1f);
    // Removal: from the floor below, interact takes the pole out (its pick-up record, kind 4 r 869 around marker 20).
    ASSERT_TRUE(interactFrom(w, engageSpots(bf, w, *w.script().find(7190), 4), [&] { return w.heldPortable() == 7190; }));
    EXPECT_EQ(w.insertedIn(7190), 0);
    EXPECT_EQ(graphStateId(w, 7189), 1) << "removal: stimulus 0x40, transition 0 -> state 1 (empty)";
    EXPECT_TRUE(w.script().graphAccepts(7189, formats::kStimulusInsert)) << "it takes the pole again";
    for (const auto& m : w.collision().markup) EXPECT_FALSE(&m == poleMarkup && m.type == 6) << "no pole to hang on";
    for (const int32_t uid : {7189, 7190, 7227})
        for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, uid) << key.second;
}

// l4_ballcourt pole lever 6502 (ca_pt_phole_lever, a receptacle: its script polls its modifiable state id 1 =
// inserted): a use does nothing; pole 6503 inserted (needs ca_pt_pole_a) enters state 1, its loop watches the slider
// (-600..-350) and passes the slider's position to door 6505 (vt 54: multibody 77 limit = position x 2); Lara hanging on
// the pole opens the door.
TEST(ProgressionReal, BallcourtPoleLeverOpensDoor) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l4_ballcourt");
    auto& w = *wp;
    std::vector<std::pair<int32_t, int16_t>> calls;
    w.script().onCall = [&](int32_t from, int32_t to, int16_t vt) { if (from == 6502) calls.emplace_back(to, vt); };
    const auto lever = [&] { return w.script().find(6502); };
    ASSERT_TRUE(lever() && w.script().find(6503));
    ASSERT_TRUE(lever()->graph);
    EXPECT_EQ(graphStateId(w, 6502), 0) << "empty";
    game::Actions use;
    use.interact = true;
    place(w, lever()->pos + vec3(150, 0, 0), glm::pi<float>());
    for (int i = 0; i < 10; ++i) w.tick({});
    w.tick(use);
    for (int i = 0; i < 60; ++i) w.tick({});
    EXPECT_EQ(graphStateId(w, 6502), 0) << "a use does nothing";
    EXPECT_TRUE(calls.empty());
    place(w, w.script().find(6503)->pos + vec3(80, 0, 0), glm::pi<float>());
    for (int i = 0; i < 5; ++i) w.tick({});
    w.tick(use), w.tick({});
    finishMove(w);
    ASSERT_EQ(w.heldPortable(), 6503);
    ASSERT_TRUE(interactFrom(w, {{lever()->pos + vec3(0, 250, 0), -glm::half_pi<float>()}, {lever()->pos + vec3(0, -250, 0), glm::half_pi<float>()},
                                 {lever()->pos + vec3(250, 0, 0), glm::pi<float>()}, {lever()->pos + vec3(-250, 0, 0), 0.0f}},
                             [&] { return w.insertedIn(6503) == 6502; }));
    EXPECT_EQ(graphStateId(w, 6502), 1) << "inserted";
    for (int i = 0; i < 10; ++i) w.tick({});
    ASSERT_TRUE(lever()->joint) << "STATE 1: multibody 79 watch on the slider";
    const collision::Markup* poleMarkup = nullptr;
    for (const auto& m : w.collision().markup)
        if (m.type == 6 && m.points.size() == 2 && glm::distance(m.points[0], lever()->pos) < 1500) poleMarkup = &m;
    ASSERT_TRUE(poleMarkup);
    const vec3 mid = (poleMarkup->points[0] + poleMarkup->points[1]) * 0.5f, along = glm::normalize(poleMarkup->points[1] - poleMarkup->points[0]);
    place(w, mid + vec3(-along.y, along.x, 0) * 17.0f + vec3(0, 0, -594.0f), std::atan2(along.x, -along.y));
    const auto& s = w.player().state();
    for (int i = 0; i < 60 && s.state != game::State::PoleHang; ++i) w.tick({});
    ASSERT_EQ(s.state, game::State::PoleHang);
    for (int i = 0; i < 180; ++i) w.tick({});
    EXPECT_NEAR(lever()->joint->position, -400, 0.1f);

    for (const int32_t uid : {6502, 6503, 6505})
        for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, uid) << key.second;
}

// The route up to that pole (1106 over the floor): push block 6504 (ca_pu_block_a) under it, climb onto the block, jump
// to the pole. tru.exe gives the block its model's markup item (model DTP +0x54 / +0x58, 0x5D0610 Instance_AddModelMarkupItems -> 0x5CE4F0 MarkupManager_AddMarkupBoxes: a
// markup box owned by the instance): one ledgegrab loop round its top, 410.8 up, which moves with the block. A running
// jump at the block catches that ledge (ledge class 6, 313..474 over the floor: hurdle_ground_attach_mid) and she climbs
// onto it; standing on it, the inserted pole is in a standing jump's pole leap.
TEST(ProgressionReal, BallcourtBlockUnderPoleReachesIt) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l4_ballcourt");
    auto& w = *wp;
    std::vector<std::pair<int32_t, int16_t>> calls;
    w.script().onCall = [&](int32_t from, int32_t to, int16_t vt) { if (from == 6502) calls.emplace_back(to, vt); };
    const auto lever = [&] { return w.script().find(6502); };
    const auto block = [&] { return w.script().find(6504); };
    ASSERT_TRUE(lever() && block() && w.script().find(6503));
    for (int i = 0; i < 5; ++i) w.tick({});
    const auto blockLedge = [&]() -> const collision::Markup* {
        const vec3 c = *w.objectOrigin(6504);
        for (const auto& m : w.collision().markup)
            if (m.type == 1 && m.points.size() == 5 && glm::distance(m.points[0], m.points[4]) < 0.01f &&
                glm::length(vec2((m.points[0] + m.points[2]) * 0.5f - c)) < 2.0f)
                return &m;
        return nullptr;
    };
    ASSERT_TRUE(blockLedge()) << "the block's top-edge ledge loop";
    EXPECT_NEAR(blockLedge()->points[0].z, block()->pos.z + 410.77f, 1.0f);
    EXPECT_NEAR(glm::distance(blockLedge()->points[0], blockLedge()->points[2]), 379.2f * std::sqrt(2.0f), 1.0f);
    const float floorZ = block()->pos.z;
    // Insert the pole (BallcourtPoleLeverOpensDoor).
    game::Actions use;
    use.interact = true;
    place(w, w.script().find(6503)->pos + vec3(80, 0, 0), glm::pi<float>());
    for (int i = 0; i < 5; ++i) w.tick({});
    w.tick(use), w.tick({});
    finishMove(w);
    ASSERT_EQ(w.heldPortable(), 6503);
    ASSERT_TRUE(interactFrom(w, {{lever()->pos + vec3(0, 250, 0), -glm::half_pi<float>()}, {lever()->pos + vec3(0, -250, 0), glm::half_pi<float>()},
                                 {lever()->pos + vec3(250, 0, 0), glm::pi<float>()}, {lever()->pos + vec3(-250, 0, 0), 0.0f}},
                             [&] { return w.insertedIn(6503) == 6502; }));
    for (int i = 0; i < 10; ++i) w.tick({});
    vec3 mid(0);
    for (const auto& m : w.collision().markup)
        if (m.type == 6 && m.points.size() == 2 && glm::distance(m.points[0], lever()->pos) < 1500) mid = (m.points[0] + m.points[1]) * 0.5f;
    ASSERT_GT(mid.z, floorZ + 1000) << "the inserted pole, out of reach from the floor";
    // Lara pushes the block under the pole (as the replay game_replay_ballcourt_pole_lever_block does): its ledge follows.
    // (along the wall it stands by first, the block's 21 degree axis, as the replay; then she pulls it across)
    const float axis = glm::radians(21.0f), across = glm::radians(-69.0f);
    const vec2 along(std::cos(axis), std::sin(axis)), side(std::cos(across), std::sin(across)), to = vec2(mid) - vec2(block()->pos);
    EXPECT_TRUE(pushBlockTo(w, 6504, 174.0f, vec2(block()->pos) + along * glm::dot(to, along), 40.0f));
    ASSERT_TRUE(pushBlockTo(w, 6504, 174.0f, vec2(mid), 40.0f, true))
        << "block at " << glm::to_string(*w.objectOrigin(6504) - block()->pos) << " of " << glm::to_string(mid - block()->pos);
    EXPECT_GT(glm::dot(to, side), 500.0f) << "pulled across the court";
    EXPECT_NEAR(w.objectOrigin(6504)->z, floorZ, 3.0f) << "on the court's floor";
    ASSERT_TRUE(blockLedge()) << "moved with the block";
    const vec3 c = *w.objectOrigin(6504);
    // Standing at the face she pushed it by (heading -69 degrees, one of its axes), a jump: hurdle_ground_attach_mid
    // onto its top (Wine, block 6504: a standing jump 260 from its centre ends on the top, +409.8).
    const auto& s = w.player().state();
    const float yaw = glm::radians(-69.0f);
    const vec3 dir(std::cos(yaw), std::sin(yaw), 0);
    place(w, vec3(vec2(c) - vec2(dir) * 260.0f, floorZ), yaw);
    for (int i = 0; i < 10; ++i) w.tick({});
    EXPECT_NEAR(glm::dot(s.pos - c, dir), -260.0f, 5.0f);
    game::Actions jump;
    jump.jump = true;
    w.tick(jump);
    EXPECT_EQ(s.state, game::State::ClimbUp) << "the block's ledge, class 6 from a jump";
    // A save mid-climb names the ledge by its block ("@6504", World::markupOwner); loaded below, the climb goes on.
    const auto climbing = save::capture(w);
    EXPECT_EQ(climbing.ledgeUnit, "@6504");
    const auto climbingBytes = save::serialize(climbing);
    const auto climb = [&] {
        for (int i = 0; i < 240; ++i) {
            w.tick({});
            if (s.state == game::State::Idle && std::abs(s.pos.z - (floorZ + 410.8f)) < 15 && glm::length(vec2(s.pos - c)) < 190) return true;
        }
        return false;
    };
    ASSERT_TRUE(climb()) << "on the block: state " << int(s.state) << " at " << s.pos.x - c.x << " " << s.pos.y - c.y << " " << s.pos.z - floorZ;
    // A standing jump up from the block's top: the pole leap catches the pole, her weight slides the lever.
    game::Actions up;
    up.jump = true;
    w.tick(up);
    for (int i = 0; i < 90 && s.state != game::State::PoleHang; ++i) w.tick({});
    ASSERT_EQ(s.state, game::State::PoleHang);
    for (int i = 0; i < 180; ++i) w.tick({});
    EXPECT_LE(lever()->joint->position, -350.0f);
    ASSERT_TRUE(w.script().find(6505));
    const vec3 doorMove(w.script().find(6505)->body[3]);
    EXPECT_GT(doorMove.z, 600.0f) << "door 6505 rises on its cylindrical joint: twice the lever's drop";
    for (const int32_t uid : {6502, 6503, 6504, 6505})
        for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, uid) << key.second;
    ASSERT_NO_THROW(save::apply(save::parse(climbingBytes), w));
    EXPECT_EQ(s.state, game::State::ClimbUp);
    EXPECT_TRUE(climb()) << "the loaded climb ends on the block's top: state " << int(s.state) << " z " << s.pos.z - floorZ;
}

// Every graph receptacle with its portable: a placed one (intro reference, Object::placedIn) starts inserted; Lara takes
// it out where it has to come out, carries the portable and inserts it where its record names it. The receptacle's graph
// state ids before / after and the script slots the insert / removal must reach.
TEST(ProgressionReal, ReceptaclesTakeTheirPortables) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    struct Case {
        const char* unit;
        int32_t portable, from, into; // from: placed in (removed first), 0 = lying loose; into: 0 = removal only
        int16_t fromAfter, intoAfter; // graph state ids after the removal / insertion
        std::vector<std::pair<int32_t, int16_t>> calls{}; // (callee, vt) the scripts must reach
    };
    const std::vector<Case> cases = {
        // Elevator puzzle: pulling pole 2967 out of floor hole 2969 (state 0) runs its vt 20(0): elevator 2960 vt 54,
        // switch 2961 vt 62; the pole goes into hole 2970.
        {"l2_puzzleroom", 2967, 2969, 2970, 0, 1, {{2960, 54}, {2961, 62}}},
        {"l3_chapel", 4823, 4824, 4825, 1, 0},
        {"l4_temple", 5240, 5233, 5229, 1, 0},
        {"l4_temple", 5241, 0, 5230, -1, 0}, // scriptless hole
        // The jaguar head key: out of its holder in the ragnarok room, into the xibalba exit keyhole (vt 20(1): switch
        // 5469 vt 62).
        {"l4_ragnarok_room", 5695, 5696, 0, 1, -1},
        {"l2_norsehub", 2398, 2396, 0, 1, -1},
        {"l7_arctic_sea", 9270, 9276, 0, 1, -1},
        {"l4_temple", 5228, 5249, 0, 1, -1},
    };
    for (const auto& c : cases) {
        SCOPED_TRACE(std::string(c.unit) + " " + std::to_string(c.portable));
        auto wp = receptacleWorld(bf, c.unit);
        auto& w = *wp;
        std::vector<std::pair<int32_t, int16_t>> calls;
        w.script().onCall = [&](int32_t, int32_t to, int16_t vt) { calls.emplace_back(to, vt); };
        const auto* portable = w.script().find(c.portable);
        ASSERT_TRUE(portable);
        if (c.from) {
            ASSERT_EQ(w.insertedIn(c.portable), c.from) << "placed";
            EXPECT_FALSE(w.script().graphAccepts(c.from, formats::kStimulusInsert)) << "full";
            ASSERT_TRUE(interactFrom(w, engageSpots(bf, w, *portable, 4), [&] { return carries(w, c.portable); }));
            EXPECT_EQ(w.insertedIn(c.portable), 0);
            EXPECT_EQ(graphStateId(w, c.from), c.fromAfter) << "removal: stimulus 0x40";
        } else {
            ASSERT_TRUE(interactFrom(w, engageSpots(bf, w, *portable, 4), [&] { return carries(w, c.portable); })) << "picked up";
        }
        if (c.into) {
            const auto* rec = w.script().find(c.into);
            ASSERT_TRUE(rec);
            EXPECT_TRUE(w.script().graphAccepts(c.into, formats::kStimulusInsert));
            ASSERT_TRUE(interactFrom(w, engageSpots(bf, w, *rec, 5), [&] { return w.insertedIn(c.portable) == c.into; }));
            EXPECT_EQ(graphStateId(w, c.into), c.intoAfter) << "insert: stimulus 0x20";
            EXPECT_EQ(w.heldPortable(), 0);
        }
        for (int i = 0; i < 90; ++i) w.tick({});
        for (const auto& call : c.calls) EXPECT_NE(std::ranges::find(calls, call), calls.end()) << call.first << " vt " << call.second;
        for (const int32_t uid : {c.portable, c.from, c.into})
            for (const auto& [key, n] : w.script().failures()) EXPECT_TRUE(!uid || key.first != uid) << key.second;
    }
}

// The loose pickup sphere also reaches the free end. Only the mounted pole's kind-5
// cylinder at the wall permits a hanging removal (S623 / S652 T1150 -> S629).
TEST(ProgressionReal, HangingPoleRemovalSurvivesReload) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l3_chapel");
    auto& w = *wp;
    const int grip = w.markupIndex("@4823", 0);
    ASSERT_GE(grip, 0);
    const auto& points = w.collision().markup.at(size_t(grip)).points;
    ASSERT_EQ(points.size(), 2u);
    const vec3 along = glm::normalize(points[1] - points[0]);
    const vec3 catchAt = glm::mix(points[0], points[1], 0.8f);
    place(w, catchAt + vec3(-along.y, along.x, 0) * 17.0f + vec3(0, 0, -594), std::atan2(along.x, -along.y));
    runInput(w, 120);
    const auto& s = w.player().state();
    ASSERT_EQ(s.state, game::State::PoleHang);
    ASSERT_EQ(s.ledge, grip);
    game::Actions use;
    use.interact = true;
    w.tick(use);
    EXPECT_EQ(s.state, game::State::PoleHang);
    EXPECT_EQ(w.insertedIn(4823), 4824);
    game::Actions shuffle;
    for (int i = 0; i < 180; ++i) {
        shuffle.move = {-std::cos(w.stickYaw()), std::sin(w.stickYaw())};
        w.tick(shuffle);
    }
    runInput(w, 65);
    ASSERT_EQ(s.clip, "hpole_IdleHangPara");
    ASSERT_EQ(w.engaged().uid, 4823);
    w.tick(use);
    const auto* def = w.portableDef("ma_pt_pole_a");
    ASSERT_TRUE(def && def->clip("hosted_remove_high"));
    ASSERT_EQ(s.clip, *def->clip("hosted_remove_high"));
    runInput(w, 25);
    ASSERT_EQ(w.insertedIn(4823), 4824);
    auto restored = receptacleWorld(bf, "l3_chapel");
    save::apply(save::parse(save::serialize(save::capture(w))), *restored);
    for (auto* world : {&w, restored.get()}) {
        SCOPED_TRACE(world == &w ? "uninterrupted" : "reloaded before removal");
        runInput(*world, 13); // frame 19 of the 30 Hz clip, one frame before event 0x50
        ASSERT_EQ(world->heldPortable(), 0);
        ASSERT_EQ(world->insertedIn(4823), 4824);
        runInput(*world, 3);
        ASSERT_EQ(world->heldPortable(), 4823);
        EXPECT_EQ(world->insertedIn(4823), 0);
    }
    auto carrying = receptacleWorld(bf, "l3_chapel");
    save::apply(save::parse(save::serialize(save::capture(w))), *carrying);
    for (auto* world : {&w, restored.get(), carrying.get()}) {
        SCOPED_TRACE(world == &w ? "uninterrupted" : world == restored.get() ? "reloaded before removal" : "reloaded after removal");
        const auto& player = world->player().state();
        for (int i = 0; i < 30 && player.state == game::State::Use; ++i) world->tick({});
        // A stale grip from the world being replaced would catch Lara a second time during this drop.
        EXPECT_EQ(player.state, game::State::Fall);
        runInput(*world, 120);
        EXPECT_EQ(player.state, game::State::Idle);
        EXPECT_NEAR(player.pos.z, -5057, 5);
        EXPECT_EQ(world->heldPortable(), 4823);
    }
}

// Taking an inserted pole out plays its remove clip (lara.drm S1309, property 213 key 8 -> the pole's `hosted_remove`
// pattern) and the pole leaves the hole at the clip's event 0x50 (frame 18: tru.exe 0x716F30 Player_HandleAnimEvent -> message 0x186), not at the
// press. l2_puzzleroom pole 2967 in hole 2969.
TEST(ProgressionReal, RemoveClipTakesThePoleOutAtItsEvent) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l2_puzzleroom");
    auto& w = *wp;
    const auto* pole = w.script().find(2967);
    ASSERT_TRUE(pole);
    ASSERT_EQ(w.insertedIn(2967), 2969);
    const auto* def = w.portableDef(pole->name);
    ASSERT_TRUE(def && def->clip("hosted_remove"));
    const std::string clip = *def->clip("hosted_remove");
    const int event = def->frame("hosted_remove", 0x50).value_or(-1);
    ASSERT_GT(event, 0);
    game::Actions use;
    use.interact = true;
    bool played = false;
    for (const auto& [at, yaw] : engageSpots(bf, w, *pole, 4)) {
        place(w, at, yaw);
        for (int i = 0; i < 20; ++i) w.tick({});
        if (w.player().state().state != game::State::Idle) continue;
        w.tick(use);
        float outAt = -1;
        for (int i = 0; i < 240 && outAt < 0; ++i) {
            const auto& st = w.player().state();
            if (st.state == game::State::Use && st.clip == clip) {
                played = true;
                if (w.insertedIn(2967) == 0) outAt = st.clipTime * 30.0f;
            } else if (played) {
                break;
            }
            w.tick({});
        }
        if (!played) continue;
        EXPECT_GE(outAt, float(event)) << "out at the clip's event 0x50, not at the press";
        EXPECT_LT(outAt, float(event) + 2);
        finishMove(w);
        EXPECT_EQ(w.heldPortable(), 2967);
        break;
    }
    EXPECT_TRUE(played) << "the remove clip";
}

// An insert record (kind 5) walks her up as a use record does (lara.drm chart S1390: its walk-up transitions come
// before the kind-5 ones; 0x704730 Engagement_StartSwitchUse -> 0x703B50 Engagement_ComputeSwitchUsePose_guess the stand point), then she plays the portable's
// insert clip (S1305 / S1309, World::startInsert) and the portable goes in at its event 0x4D, not before. Pressed turned
// off the receptacle: she turns / steps (engagement clips) first.
// l4_ballcourt headdress 6498 into calendar 6506 section 0 (pose type 3 at the section's marker 1, range 252.8, facing
// 50 degrees).
// (The pole holes' records have +0x50 set: no walk-up, as tru.exe; ReceptaclesTakeTheirPortables.)
TEST(ProgressionReal, InsertRecordWalksHerUp) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    struct Case {
        const char* unit;
        int32_t portable, from, into; // from: its holder (taken out first), 0: lying loose
        int section;                  // the receptacle's uber section, -1: an anim-graph receptacle
    };
    for (const Case c : {Case{"l4_ballcourt", 6498, 0, 6506, 0}}) {
        SCOPED_TRACE(std::string(c.unit) + " " + std::to_string(c.portable) + " -> " + std::to_string(c.into));
        auto wp = receptacleWorld(bf, c.unit);
        auto& w = *wp;
        const auto* portable = w.script().find(c.portable);
        const auto* rec = w.script().find(c.into);
        ASSERT_TRUE(portable && rec);
        ASSERT_TRUE(interactFrom(w, engageSpots(bf, w, *portable, 4), [&] { return carries(w, c.portable); }));
        game::Actions use;
        use.interact = true;
        bool walked = false;
        std::vector<std::pair<vec3, float>> tries; // turned off it by more than its record's facing allows
        for (const auto& [at, yaw] : c.section >= 0 ? uberEngageSpots(bf, w, *rec, size_t(c.section)) : engageSpots(bf, w, *rec, 5))
            for (const float off : {glm::pi<float>(), 2.0f, -2.0f, 1.4f, -1.4f, 1.1f, -1.1f}) tries.emplace_back(at, yaw + off);
        for (const auto& [at, turned] : tries) {
            place(w, at, turned);
            for (int i = 0; i < 20; ++i) w.tick({});
            if (w.player().state().state != game::State::Idle) continue;
            w.tick(use);
            if (w.player().state().state != game::State::Use) continue; // not engaged turned this way from here
            EXPECT_TRUE(w.player().state().clip.starts_with("engagement_")) << w.player().state().clip;
            EXPECT_EQ(w.insertedIn(c.portable), 0) << "not before she is there";
            std::string clip;
            float at30 = 0;
            for (int i = 0; i < 400 && w.insertedIn(c.portable) == 0; ++i) {
                w.tick({});
                clip = w.player().state().clip, at30 = w.player().state().clipTime * 30.0f;
            }
            EXPECT_EQ(w.insertedIn(c.portable), c.into);
            EXPECT_TRUE(clip.starts_with("hosted:")) << "in during her insert clip, not " << clip;
            EXPECT_GT(at30, 20.0f) << "at its event 0x4D";
            EXPECT_GT(std::abs(std::remainder(w.player().state().yaw - turned, 2 * glm::pi<float>())), 0.3f) << "turned";
            walked = true;
            break;
        }
        EXPECT_TRUE(walked) << "no spot engaged the receptacle turned off it";
    }
}

// Pose type 2 (0x703B50 Engagement_ComputeSwitchUsePose_guess [O decomp]), the one record that has it: Kali's crown (`sa_pt_kalis_crown`, l2_puzzleroom 2966, its gem
// 2985 sits in it from the start; the crown has no script, so ours never engages it). The stand point is her nearest
// point of the crown's collision with the crown's origin projected along that face, 126.4 (record +0x34 as a float) out
// along the face normal, facing into the face: from four sides, 126.4 out of the crown's boxes, level with the origin
// along the face, facing the crown.
TEST(ProgressionReal, PoseType2StandsOffTheContactFace) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l2_puzzleroom");
    auto& w = *wp;
    const auto crown = physics::loadObjectPhysics(cdc::parseDrm(*bf.read("pc-w\\sa_pt_kalis_crown.drm")));
    const physics::Engagement* rec = nullptr;
    for (const auto& set : crown.engagements)
        for (const auto& e : set.records)
            if (e.kind == 5) rec = &e;
    ASSERT_TRUE(rec);
    ASSERT_EQ(rec->poseType, 2);
    EXPECT_NEAR(std::bit_cast<float>(rec->poseMarker), 126.42f, 0.01f);
    const formats::Intro* in = nullptr;
    const auto unit = formats::parseUnit(*game::loadUnitData(bf, "l2_puzzleroom").drm);
    for (const auto& i : unit.intros)
        if (i.uniqueId == 2966) in = &i;
    ASSERT_TRUE(in);
    const glm::mat4 frame = glm::translate(glm::mat4(1), vec3(in->position[0], in->position[1], in->position[2])) *
                            glm::rotate(glm::mat4(1), in->rotation[0], {1, 0, 0}) * glm::rotate(glm::mat4(1), in->rotation[1], {0, 1, 0}) *
                            glm::rotate(glm::mat4(1), in->rotation[2], {0, 0, 1});
    const vec3 o(frame[3]);
    // the distance of a point to the crown's solid boxes (horizontal, at the box centre's height)
    const auto boxDistance = [&](vec3 at) {
        float best = 1e30f;
        for (const auto& prim : crown.prims) {
            if (prim.kind != physics::PrimKind::Box || !prim.solid() || prim.segment < 0 || size_t(prim.segment) >= crown.segments.size()) continue;
            const glm::mat4 box = frame * crown.segments[size_t(prim.segment)] * glm::translate(glm::mat4(1), prim.pos) * glm::mat4_cast(prim.rot);
            const vec3 q(glm::inverse(box) * glm::vec4(at.x, at.y, box[3].z, 1));
            best = std::min(best, glm::length(q - glm::clamp(q, -prim.size * 0.5f, prim.size * 0.5f)));
        }
        return best;
    };
    for (const float a : {0.0f, 1.5f, 3.1f, -1.6f}) {
        SCOPED_TRACE(a);
        place(w, o + 400.0f * vec3(std::cos(a), std::sin(a), 0), a);
        const auto pose = w.usePose(&crown, frame, *rec);
        ASSERT_TRUE(pose);
        EXPECT_NEAR(boxDistance(pose->pos), 126.42f, 1.0f) << "out of the face";
        const vec2 face(std::cos(pose->yaw), std::sin(pose->yaw)), side(-face.y, face.x);
        EXPECT_NEAR(glm::dot(vec2(pose->pos - o), side), 0.0f, 1.0f) << "the origin projected along the face";
        EXPECT_GT(glm::dot(face, glm::normalize(vec2(o - pose->pos))), 0.99f) << "facing the crown";
    }
}

// l4_traprooms seal 5701 (ca_ani_traproom_seal_b): four kind-5 records, one per key (segments 11-14 need the dark,
// blade, fire and crusher room keys); the insert calls its vt 49 (instance prototype 67) with the record's segment,
// which sets that room's sticky and after a wait calls only the matching throne's vt 57 [O type 14803].
TEST(ProgressionReal, TraproomSealTakesTheRoomKeys) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l4_traprooms");
    auto& w = *wp;
    const auto* seal = w.script().find(5701);
    ASSERT_TRUE(seal && seal->script);
    struct Slot { int key, segment, sticky, throne; };
    const Slot slots[] = {{5880, 11, 156, 5712}, {5878, 12, 128, 5709}, {5881, 13, 184, 5710}, {5879, 14, 212, 5711}};
    std::vector<int32_t> releases;
    w.script().onCall = [&](int32_t, int32_t to, int16_t vt) {
        if (vt == 57 && to >= 5709 && to <= 5712) releases.push_back(to);
    };
    // Only the insertion callback, not fetching the keys or raising the seal (graph state 1).
    for (const auto& slot : slots) {
        SCOPED_TRACE(slot.segment);
        ASSERT_TRUE(w.script().find(slot.key));
        releases.clear();
        w.script().insertPortable(slot.key, 5701, slot.segment);
        for (int i = 0; i < 30; ++i) w.tick({});
        const auto& f = w.script().find(5701)->script->fields;
        for (const auto& other : slots)
            EXPECT_EQ(f.contains(other.sticky) && f.at(other.sticky) != 0, other.segment <= slot.segment) << other.segment;
        EXPECT_TRUE(releases.empty()) << "the throne is still locked during the scripted wait";
        for (int i = 30; i < 4 * 60; ++i) w.tick({});
        EXPECT_EQ(releases, std::vector<int32_t>{slot.throne});
    }
}

// The four keys of the trap houses (ca_pt_blade / crush / dark / fire_room_key, l4_traprooms 5878-5881) are portables
// by their physical class (50): they have a pick-up record (kind 4), but their script's native base is `instance`, not
// portablebase [O data]. Interact inside the record takes each (World::portableClass). They are key items: the pick-up
// clip's event 0x52 (frame 50, after 0x4E at 26) stows what she just took [O clip data, tru.exe 0x6B5890 Portable_MessageHandler message
// 0x1A9], so her hands are free for the next and all four are with her at the end, none drawn. (Before, the
// test put each down again with Crouch: the keys have no put-down clip, and tru.exe never leaves one in her hands.)
TEST(ProgressionReal, TraproomKeysArePickedUp) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l4_traprooms");
    auto& w = *wp;
    std::vector<int32_t> have;
    for (const int32_t uid : {5878, 5879, 5880, 5881}) {
        SCOPED_TRACE(uid);
        const auto* key = w.script().find(uid);
        ASSERT_TRUE(key);
        ASSERT_EQ(w.heldPortable(), 0);
        ASSERT_TRUE(interactFrom(w, engageSpots(bf, w, *key, 4), [&] { return carries(w, uid); }));
        for (int i = 0; i < 30; ++i) w.tick({});
        have.push_back(uid);
        EXPECT_EQ(w.heldPortable(), 0) << "stowed, not in her hands";
        EXPECT_EQ(w.stowedPortables(), have);
        EXPECT_TRUE(w.script().find(uid)->hidden) << "a stowed key is not drawn";
        game::Actions down;
        down.drop = true; // Crouch: nothing to put down
        w.tick(down), w.tick({});
        finishMove(w);
        EXPECT_EQ(w.stowedPortables(), have);
    }
}

// A key item goes with Lara from unit to unit and into its receptacle (docs/GAMEPLAY.md "Key items"): the Xibalba key
// 5695 is taken out of its holder in l4_ragnarok_room (stowed), her way back to the exit is five units long (level
// loads stand for the ride here: the instance must survive its birth unit leaving, as tru.exe's does, attached to
// her: 0x5B4DE0 INSTANCE_AttachToParent / 0x5B3A20 INSTANCE_SetUnitRecursive), a save on the way keeps it, and at keyhole 6501 in l4_ballcourt one Interact takes it
// out and sets it in (message 0x188, then 0x165): the keyhole's vt 20(1) enables switch 5469 (vt 62), whose pull
// reopens the way out (reveal 5464 vt 54).
TEST(ProgressionReal, StowedKeyTravelsToItsKeyhole) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l4_ragnarok_room");
    auto& w = *wp;
    const auto* key = w.script().find(5695);
    ASSERT_TRUE(key);
    ASSERT_TRUE(interactFrom(w, engageSpots(bf, w, *key, 4), [&] { return carries(w, 5695); }));
    for (int i = 0; i < 30; ++i) w.tick({});
    ASSERT_EQ(w.stowedPortables(), std::vector<int32_t>{5695});
    EXPECT_EQ(w.insertedIn(5695), 0);
    EXPECT_TRUE(w.script().away().empty()) << "still in its birth unit";

    w.enterUnit("l4_traprooms", std::nullopt, 5787); // a unit that does not border l4_ragnarok_room
    for (int i = 0; i < 30; ++i) w.tick({});
    ASSERT_FALSE(std::ranges::any_of(w.units(), [](const auto& u) { return u.data.name == "l4_ragnarok_room"; }));
    key = w.script().find(5695);
    ASSERT_TRUE(key) << "the stowed key did not leave with its birth unit";
    EXPECT_EQ(key->unit, "l4_traprooms");
    ASSERT_TRUE(w.script().away().contains(5695));
    EXPECT_EQ(w.script().away().at(5695).birth, "l4_ragnarok_room");
    EXPECT_LT(glm::distance(key->pos + key->offset, w.player().state().pos), 1.0f) << "with her";

    // a save here, loaded into a fresh game: the key comes back stowed, made from its birth unit's intro
    const auto bytes = save::serialize(save::capture(w));
    auto lp = receptacleWorld(bf, "l4_pool");
    auto& l = *lp;
    ASSERT_NO_THROW(save::apply(save::parse(bytes), l));
    for (int i = 0; i < 30; ++i) l.tick({});
    ASSERT_EQ(l.stowedPortables(), std::vector<int32_t>{5695});
    const auto* again = l.script().find(5695);
    ASSERT_TRUE(again);
    EXPECT_EQ(again->unit, "l4_traprooms");
    EXPECT_EQ(again->name, "ca_pt_key_xibalba_exit");
    EXPECT_TRUE(again->hidden);

    l.enterUnit("l4_ballcourt", std::nullopt, 6122);
    for (int i = 0; i < 30; ++i) l.tick({});
    std::vector<std::pair<int32_t, int16_t>> calls;
    l.script().onCall = [&](int32_t, int32_t to, int16_t vt) { calls.emplace_back(to, vt); };
    const auto* hole = l.script().find(6501);
    ASSERT_TRUE(hole);
    ASSERT_TRUE(l.script().find(5695)) << "stowed " << l.stowedPortables().size() << " away " << l.script().away().size()
                                       << (l.script().away().contains(5695) ? " in " + l.script().away().at(5695).unit : std::string());
    EXPECT_EQ(l.script().find(5695)->unit, "l4_ballcourt");
    ASSERT_TRUE(interactFrom(l, engageSpots(bf, l, *hole, 5), [&] { return l.insertedIn(5695) == 6501; })) << "Interact at the keyhole";
    EXPECT_TRUE(l.stowedPortables().empty());
    EXPECT_EQ(l.heldPortable(), 0);
    EXPECT_FALSE(l.script().find(5695)->hidden);
    for (int i = 0; i < 60; ++i) l.tick({});
    EXPECT_NE(std::ranges::find(calls, std::pair<int32_t, int16_t>{5469, 62}), calls.end()) << "6501 vt 20(1): the switch is live";
    // it stays in the keyhole when l4_ballcourt streams out and comes back
    l.enterUnit("l4_pool", std::nullopt, 0);
    for (int i = 0; i < 30; ++i) l.tick({});
    EXPECT_FALSE(l.script().find(5695));
    l.enterUnit("l4_ballcourt", std::nullopt, 6122);
    for (int i = 0; i < 30; ++i) l.tick({});
    ASSERT_TRUE(l.script().find(5695));
    EXPECT_EQ(l.insertedIn(5695), 6501);
    EXPECT_EQ(l.script().find(5695)->unit, "l4_ballcourt");
}

namespace {
// Uber objects (docs/GAMEPLAY.md "Inserting a portable", "Thor's gauntlets"): the spots inside section `section`'s
// records of `kind` (5 receptacles, 1 push / pull; its starting set +0x40 and its states' 0x1D sets; World decides
// which one is current), in the section model's frame as its joint has it now.
std::vector<std::pair<vec3, float>> uberEngageSpots(const cdc::BigfileSet& bf, const game::World& w, const script::Object& o, size_t section,
                                                    int kind, size_t most) {
    const auto drm = cdc::parseDrm(*bf.read("pc-w\\" + o.name + ".drm"));
    const auto u = formats::loadUberObject(drm);
    if (!u || section >= u->sections.size()) return {};
    const auto& sec = u->sections[section];
    std::set<int32_t> sets{sec.engagement};
    for (const auto& actions : sec.stateActions)
        for (const auto& a : actions)
            if (a.type == 0x1D) sets.insert(a.engagement);
    std::vector<physics::Engagement> records;
    for (const int32_t set : sets)
        if (const auto r = set >= 0 ? physics::loadEngagementSet(drm, uint32_t(set)) : std::nullopt)
            records.insert(records.end(), r->records.begin(), r->records.end());
    const auto p = physics::loadObjectPhysics(drm, sec.model);
    const auto body = w.uberSectionBody(o.uid, int32_t(section)); // as the section's joint has it now (the cog wheels turn)
    return engageSpotsIn(w, p, engagementFrame(p, o, -1) * (body ? *body : glm::mat4(1)), records, kind, most);
}
} // namespace

// tru.exe: the portable posts 0x165 to the section Lara engages (query 0x53 -> its engagement set: the section record's
// +0x40, then state actions 0x1D, UberObjectSection_TR8 0x6D5EC0 UberObjectSection_TR8_vf2); the section (0x6D5AC0 UberObjectSection_TR8_HandleMessage -> 0x6D4890 UberObjectSection_TriggerInsertRemove) starts its
// transition with trigger 20 / parameter 5 or 22, and the uber events reach the script's vt 54. Per receptacle: the
// portable (carried from where it lies, out of its holder, or swimming under water in l7_arctic_sea), the section, its
// state once the insert transition and what follows it ran, and the script calls the events make. A portable the
// section's record does not name is refused.
TEST(ProgressionReal, UberReceptaclesTakeTheirPortables) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    struct Case {
        const char* unit;
        int32_t portable, receptacle;
        size_t section;
        uint32_t state; // the section's state after the insert
        std::vector<std::pair<int32_t, int16_t>> calls{};
        bool refused = false; // the record does not name the portable
    };
    const std::vector<Case> cases = {
        // the shiva arms, lowered (state 1): 1 -> 3 -> 1, events -> vt 58 / vt 59 (-> 2063 vt 56)
        {"l2_puzzleroom", 2964, 2059, 0, 1, {{2059, 58}}},
        {"l2_puzzleroom", 2965, 2060, 0, 1, {{2060, 59}, {2063, 56}}},
        // calendar 6506 section 0 takes the headdress (1 -> 3, its joint watch then -> 2), calendar_b 5477 section 5
        // the mask (3 -> 4 -> 5); the mask is refused by 6506's headdress record
        {"l4_ballcourt", 6498, 6506, 0, 2, {{6506, 54}}},
        {"l4_ballcourt", 6499, 6506, 0, 1, {}, true},
        {"l4_ballcourt", 6499, 5477, 5, 5, {{5477, 54}}},
        // the empty throne: 1 -> 2; the weight bears its press plate into "in position" (-150..-90): vt 54 -> seal 5701
        {"l4_traprooms", 5883, 5891, 0, 2, {{5701, 54}}},
        {"l5_valgrind", 7498, 7312, 1, 1},
        // Only the damaged right statue starts with empty sockets. The other three have both gears.
        {"l7_arctic_sea", 9274, 9102, 1, 2, {{9102, 54}, {9102, 57}}},
        {"l7_arctic_sea", 9270, 9120, 0, 1, {{9120, 56}, {9137, 55}, {9112, 57}}},
    };
    for (const auto& c : cases) {
        SCOPED_TRACE(std::string(c.unit) + " " + std::to_string(c.portable) + " -> " + std::to_string(c.receptacle) + "/" + std::to_string(c.section));
        auto wp = receptacleWorld(bf, c.unit);
        auto& w = *wp;
        std::vector<std::pair<int32_t, int16_t>> calls;
        w.script().onCall = [&](int32_t, int32_t to, int16_t vt) { calls.emplace_back(to, vt); };
        const auto* portable = w.script().find(c.portable);
        const auto* rec = w.script().find(c.receptacle);
        ASSERT_TRUE(portable && rec && w.uberState(c.receptacle));
        if (c.receptacle == 2059 || c.receptacle == 2060) { // lowered, as grapple handle 2066's / 2065's events run vt 55
            w.script().call(c.receptacle, 55);
            for (int i = 0; i < 1200 && (*w.uberState(c.receptacle))[c.section] != 1; ++i) w.tick({});
        }
        for (int i = 0; i < 5; ++i) w.tick({});
        if (c.receptacle == 9102) {
            const auto* sockets = w.uberState(9102);
            ASSERT_TRUE(sockets && sockets->size() >= 3);
            EXPECT_EQ((*sockets)[1], 1);
            EXPECT_EQ((*sockets)[2], 1);
            EXPECT_TRUE(std::ranges::none_of(calls, [](const auto& ev) { return ev.first == 9279 && ev.second == 20; }));
        }
        ASSERT_TRUE(interactFrom(w, engageSpots(bf, w, *portable, 4), [&] { return carries(w, c.portable); })) << "picked up";
        ASSERT_FALSE(uberEngageSpots(bf, w, *rec, c.section).empty()) << "a kind-5 record";
        const bool arm = c.receptacle == 2059 || c.receptacle == 2060;
        const bool calendar = c.receptacle == 5477 || c.receptacle == 6506;
        const uint32_t absent = c.receptacle == 6506 ? 1u : 2u;
        if (arm || calendar) { EXPECT_EQ(w.uberHiddenGroups(c.receptacle, int32_t(c.section)), absent); }
        if (arm) { EXPECT_EQ(w.uberHiddenGroups(c.receptacle, -1), absent); } // first model-0 section
        calls.clear();
        // The spots where the record is now (the valgrind cog wheels turn under their motor: about 10 degrees a second)
        bool inserted = false;
        for (int k = 0; k < 8 && !inserted; ++k) {
            // Limit the floor candidates, keeping the swimming point. At the upper 9102 socket the
            // nearest five floors are all below the reach of the swimming sensor.
            const auto spots = uberEngageSpots(bf, w, *rec, c.section, 5, 5);
            inserted = interactFrom(w, spots, [&] { return w.insertedIn(c.portable) == c.receptacle; });
        }
        for (int i = 0; i < 300; ++i) w.tick({});
        if (c.refused) {
            EXPECT_FALSE(inserted) << "its record names another portable"; // (each press there swings it instead)
        } else {
            ASSERT_TRUE(inserted);
            EXPECT_EQ(w.heldPortable(), 0);
        }
        EXPECT_EQ((*w.uberState(c.receptacle))[c.section], c.state);
        if (arm || calendar) { EXPECT_EQ(w.uberHiddenGroups(c.receptacle, int32_t(c.section)), c.refused ? absent : 0u); }
        if (arm) { EXPECT_EQ(w.uberHiddenGroups(c.receptacle, -1), 0u); }
        if (c.receptacle == 9102) {
            EXPECT_EQ((*w.uberState(9102))[2], 1);
            EXPECT_TRUE(std::ranges::none_of(calls, [](const auto& ev) { return ev.first == 9098 && ev.second == 62; }))
                << "One gear must leave the wheel locked";
        }
        if (c.receptacle == 5891) { // the throne's model rides its plate (uber joint 0 = the multibody joint), not the
            const auto* throne = w.script().find(5891); // unweighted uber joint
            const auto pose = w.script().pose(*throne);
            ASSERT_TRUE(pose && throne->joint);
            EXPECT_LT(throne->joint->position, -90.0f);
            EXPECT_NEAR((*pose)[0][3].z, throne->joint->position, 1.0f);
        }
        for (const auto& call : c.calls) EXPECT_NE(std::ranges::find(calls, call), calls.end()) << call.first << " vt " << call.second;
        for (const auto& [key, n] : w.script().failures()) EXPECT_TRUE(key.first != c.receptacle) << key.second;
    }
}

// The stone headdress goes with Lara from the temple to the second calendar (C13-24 -> C13-39): 5228 is taken out of
// its holder 5249 on l4_temple's altar and stowed; after the way back (a level load here) one Interact at calendar
// 6506's square socket takes it out and sets it in: section 0 goes 1 -> 3 -> 2 and the calendar's vt 54 runs, as with
// l4_ballcourt's own developer copy 6498 in UberReceptaclesTakeTheirPortables.
TEST(ProgressionReal, StowedHeaddressReachesTheSecondCalendar) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l4_temple");
    auto& w = *wp;
    const auto* head = w.script().find(5228);
    ASSERT_TRUE(head);
    ASSERT_EQ(w.insertedIn(5228), 5249);
    ASSERT_TRUE(interactFrom(w, engageSpots(bf, w, *head, 4), [&] { return carries(w, 5228); }));
    for (int i = 0; i < 30; ++i) w.tick({});
    ASSERT_EQ(w.stowedPortables(), std::vector<int32_t>{5228});
    w.enterUnit("l4_ballcourt", std::nullopt, 5479);
    for (int i = 0; i < 30; ++i) w.tick({});
    ASSERT_FALSE(std::ranges::any_of(w.units(), [](const auto& u) { return u.data.name == "l4_temple"; }));
    const auto* rec = w.script().find(6506);
    ASSERT_TRUE(rec && w.script().find(5228) && w.uberState(6506));
    EXPECT_EQ(w.script().find(5228)->unit, "l4_ballcourt");
    std::vector<std::pair<int32_t, int16_t>> calls;
    w.script().onCall = [&](int32_t, int32_t to, int16_t vt) { calls.emplace_back(to, vt); };
    bool inserted = false;
    for (int k = 0; k < 4 && !inserted; ++k) {
        auto spots = uberEngageSpots(bf, w, *rec, 0);
        ASSERT_FALSE(spots.empty()) << "a kind-5 record";
        spots.resize(std::min<size_t>(spots.size(), 5));
        inserted = interactFrom(w, spots, [&] { return w.insertedIn(5228) == 6506; });
    }
    ASSERT_TRUE(inserted) << "Interact at the socket";
    for (int i = 0; i < 300; ++i) w.tick({});
    EXPECT_TRUE(w.stowedPortables().empty());
    EXPECT_EQ((*w.uberState(6506))[0], 2u);
    EXPECT_NE(std::ranges::find(calls, std::pair<int32_t, int16_t>{6506, 54}), calls.end());
}
// Calendar push handles (docs/GAMEPLAY.md "Inserting a portable", kind-1 records): ca_uo_calendar 6506's handles
// (section 1, set 528) wait in state 3; interact inside one grips it (message 0x158 -> trigger 20 with the record's
// kind 1: 3 -> 1), the stick turns the ring on its hinge (joint 2) with Lara, letting go (0x14F -> trigger 21: 1 -> 5)
// locks it and the section comes back to 3.
TEST(ProgressionReal, CalendarPushHandlesTurnTheRing) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l4_ballcourt");
    auto& w = *wp;
    const auto* cal = w.script().find(6506);
    ASSERT_TRUE(cal && w.uberState(6506));
    for (int i = 0; i < 10; ++i) w.tick({});
    ASSERT_EQ((*w.uberState(6506))[1], 3u) << "the handles wait";
    const auto drm = cdc::parseDrm(*bf.read("pc-w\\" + cal->name + ".drm"));
    const auto u = formats::loadUberObject(drm);
    ASSERT_TRUE(u);
    const auto set = physics::loadEngagementSet(drm, uint32_t(u->sections[1].engagement));
    ASSERT_TRUE(set);
    const auto p = physics::loadObjectPhysics(drm, u->sections[1].model);
    const auto body = w.uberSectionBody(6506, 1);
    const auto spots = engageSpotsIn(w, p, engagementFrame(p, *cal, -1) * (body ? *body : glm::mat4(1)), set->records, 1);
    ASSERT_FALSE(spots.empty());
    game::Actions grip;
    grip.interact = true;
    bool gripped = false;
    for (const auto& [at, yaw] : spots) {
        place(w, at, yaw);
        for (int i = 0; i < 20; ++i) w.tick({});
        if (w.player().state().state != game::State::Idle) continue;
        w.tick(grip), w.tick(grip);
        if ((*w.uberState(6506))[1] == 1) { gripped = true; break; }
        w.tick({}), w.tick({});
    }
    ASSERT_TRUE(gripped) << "0x158: trigger 20 / kind 1";
    const auto* ring = w.uberJoint(6506, 2);
    ASSERT_TRUE(ring && ring->hinge);
    const float before = ring->x;
    const vec3 from = w.player().state().pos;
    game::Actions push = grip;
    push.move = {0, 1};
    for (int i = 0; i < 120; ++i) w.tick(push);
    EXPECT_GT(std::abs(w.uberJoint(6506, 2)->x - before), glm::radians(10.0f)) << "the ring turns";
    EXPECT_GT(glm::length(glm::vec2(w.player().state().pos - from)), 50.0f) << "she moves with it";
    w.tick({});
    const uint32_t after = (*w.uberState(6506))[1];
    EXPECT_TRUE(after == 5 || after == 4 || after == 0xFFFFFFFFu) << "0x14F: trigger 21 / kind 1 -> " << after;
    for (int i = 0; i < 180; ++i) w.tick({});
    EXPECT_EQ((*w.uberState(6506))[1], 3u) << "back to waiting";
    for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, 6506) << key.second;
}

// ca_uo_calendar_b 5477 (OU-PZL-007, docs/re/PUZZLE_BLOCKERS.md): once Lara has set the jaguar head 6499 on section 5
// (state 4, which lifts hinge j2's limit), the jaguar handle is section 1's push / pull record (set 528 at the jaguar
// head). Gripped (0x158 -> trigger 20 / kind 1: 3 -> 1), the stick turns the ring (j2, which carries the handle bar
// through fixed joint 6) and j4 with it (link j8 = 0.667 j2); letting go (0x14F -> trigger 21) locks it and the section
// waits again. Section 0's lever (record 540, east of the ring) is locked in the data: no transition out of state 2.
TEST(ProgressionReal, CalendarBJaguarHandleTurnsTheRing) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l4_ballcourt");
    auto& w = *wp;
    const auto* mask = w.script().find(6499);
    const auto* cal = w.script().find(5477);
    ASSERT_TRUE(mask && cal && w.uberState(5477));
    for (int i = 0; i < 5; ++i) w.tick({});
    ASSERT_TRUE(interactFrom(w, engageSpots(bf, w, *mask, 4), [&] { return carries(w, 6499); })) << "she takes the jaguar head";
    bool inserted = false;
    for (int k = 0; k < 8 && !inserted; ++k) {
        auto spots = uberEngageSpots(bf, w, *cal, 5, 5, 40);
        spots.resize(std::min<size_t>(spots.size(), 5));
        inserted = interactFrom(w, spots, [&] { return w.insertedIn(6499) == 5477; });
    }
    ASSERT_TRUE(inserted) << "the head sits on the jaguar";
    for (int i = 0; i < 300; ++i) w.tick({});
    ASSERT_EQ((*w.uberState(5477))[5], 5u) << "3 -> 4 (the insert) -> 5";
    ASSERT_EQ((*w.uberState(5477))[1], 3u) << "the handle waits";
    const auto spots = uberEngageSpots(bf, w, *cal, 1, 1, 40);
    ASSERT_FALSE(spots.empty());
    EXPECT_LT(glm::distance(vec2(spots.front().first), vec2(3975, 10908)), 100.0f) << "at the jaguar head";
    game::Actions grip;
    grip.interact = true;
    bool gripped = false;
    for (const auto& [at, yaw] : spots) {
        place(w, at, yaw);
        for (int i = 0; i < 20; ++i) w.tick({});
        if (w.player().state().state != game::State::Idle) continue;
        w.tick(grip), w.tick(grip);
        if ((*w.uberState(5477))[1] == 1) { gripped = true; break; }
        w.tick({}), w.tick({});
    }
    ASSERT_TRUE(gripped) << "0x158: trigger 20 / kind 1";
    const auto* ring = w.uberJoint(5477, 2);
    ASSERT_TRUE(ring && ring->hinge);
    const float before = ring->x;
    game::Actions push = grip;
    push.move = {0, 1};
    for (int i = 0; i < 240; ++i) w.tick(push);
    const float turned = w.uberJoint(5477, 2)->x - before;
    EXPECT_LT(turned, -0.2f) << "the ring turns (negative for the forward push)";
    ASSERT_TRUE(w.uberJoint(5477, 4));
    EXPECT_NEAR(w.uberJoint(5477, 4)->x, 0.667f * w.uberJoint(5477, 2)->x, 0.05f) << "link j8";
    w.tick({});
    const uint32_t after = (*w.uberState(5477))[1];
    EXPECT_TRUE(after == 5 || after == 4 || after == 0xFFFFFFFFu) << "0x14F: trigger 21 / kind 1 -> " << after;
    for (int i = 0; i < 180; ++i) w.tick({});
    EXPECT_EQ((*w.uberState(5477))[1], 3u) << "back to waiting";
    for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, 5477) << key.second;
}

namespace {
struct ThorCase {
    const char* unit;
    int32_t uid;
    size_t section; // the section with the push / pull record
    int32_t joint;  // the prismatic joint moving it
    const char* gear; // the object its record names ("" none)
    float strength;   // her pull strength while she grips it (its script's vt 49)
    float travel;     // it slides at least this far
    int32_t volume;   // entered first (0 none)
    int32_t solved = 0; // a script object whose vt 62 runs before that: the puzzle that frees the mechanism (0 none)
};
struct ThorPush {
    bool gripped = false;
    float strength = 0, travel = 0, seconds = 0, lara = 0;
    std::string clip;
};
// Lara at each spot inside `c`'s kind-1 records presses and holds interact; gripping, she tries the stick each way and
// keeps the way that moves the joint until it stops; then lets go.
ThorPush thorPush(const cdc::BigfileSet& bf, game::World& w, const ThorCase& c) {
    ThorPush out;
    const auto* o = w.script().find(c.uid);
    auto spots = uberEngageSpots(bf, w, *o, c.section, 1);
    spots.resize(std::min<size_t>(spots.size(), 12));
    game::Actions grip;
    grip.interact = true;
    for (const auto& [at, yaw] : spots) {
        place(w, at, yaw);
        for (int i = 0; i < 20; ++i) w.tick({});
        if (w.player().state().state != game::State::Idle) continue;
        w.tick(grip), w.tick(grip);
        if (w.player().state().state != game::State::Block) {
            w.tick({}), w.tick({});
            continue;
        }
        out.gripped = true, out.strength = w.script().pullStrength();
        for (int i = 0; i < 40; ++i) w.tick(grip); // thor_engage
        const vec3 from = w.player().state().pos;
        for (const glm::vec2 way : {glm::vec2(-1, 0), glm::vec2(1, 0), glm::vec2(0, 1), glm::vec2(0, -1)}) {
            game::Actions push = grip;
            push.move = way;
            const float x0 = w.uberJoint(c.uid, c.joint)->x;
            float last = x0;
            int ticks = 0, still = 0;
            for (; ticks < 3600 && still < 45; ++ticks) {
                w.tick(push);
                const float x = w.uberJoint(c.uid, c.joint)->x;
                still = std::abs(x - last) < 0.01f ? still + 1 : 0, last = x;
                if (std::abs(x - x0) > 5 && out.clip.empty()) out.clip = w.player().state().clip;
            }
            if (std::getenv("OU_THOR_DEBUG"))
                std::printf("grip at %.2f %.2f %.2f yaw %.4f (object %.2f %.2f %.2f): stick %g %g moved %.1f in %d ticks, Lara now %.2f %.2f %.2f\n", at.x, at.y,
                            at.z, yaw, o->pos.x, o->pos.y, o->pos.z, way.x, way.y, last - x0, ticks - still, w.player().state().pos.x,
                            w.player().state().pos.y, w.player().state().pos.z);
            if (std::abs(last - x0) > out.travel) out.travel = std::abs(last - x0), out.seconds = float(ticks - still) / 60.0f;
            if (out.travel > 5) break;
        }
        out.lara = glm::length(glm::vec2(w.player().state().pos - from));
        w.tick({}), w.tick({});
        return out;
    }
    return out;
}
} // namespace

// Thor's gauntlets (docs/GAMEPLAY.md "Thor's gauntlets"): the heavy mechanisms' push / pull records (kind 1) name the
// gear object Lara must carry (0x6F3BB0 Player_FindCarriedObject: g_gauntletleft on the slide doors, g_belt on the Mexican blocks); gripping one
// runs its script's vt 49 (her pull strength: 15 doors, 10 the rubble block, 8 the Valgrind gate; the doors' uber
// command 0 frees their braked joint), the stick slides it on its prismatic joint with her, letting go runs vt 50
// (strength 1, braked again). Without the gear interact does not grip.
TEST(ProgressionReal, ThorMechanismsNeedTheGearAndSlide) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const ThorCase cases[] = {
        {"l2_maproom", 2661, 1, 1, "g_gauntletleft", 15, 600, 0},         // C09-05: the carved door into the Thor room
        {"l5_valgrind_tunnel", 7400, 1, 1, "g_gauntletleft", 15, 600, 0}, // C16-04: the tunnel's slide door
        {"l4_ragnarok_room", 5660, 0, 0, "g_belt", 10, 500, 0},           // C15-12: the rubble block
        // C17-04: the Valgrind gate (no gear named). Its records are set by its state 1, which its vt 55 commands, called
        // by dispatcher 7318's vt 62 ("Valgrind column in solved position": the four cog wheels 7312-7315 report to it;
        // their puzzle, C17-01..03, is not played here). Volume 7511 in front of it starts 240_val_gate (7464) once and
        // keeps the gauntlets uncharged (larabase 19) inside its area while the gate is shut.
        {"l5_valgrind", 7334, 0, 0, "", 8, 600, 7511, 7318},
    };
    const char* only = std::getenv("OU_THOR_CASE");
    for (const auto& c : cases) {
        if (only && std::atoi(only) != c.uid) continue;
        SCOPED_TRACE(std::string(c.unit) + " " + std::to_string(c.uid));
        auto wp = receptacleWorld(bf, c.unit);
        auto& w = *wp;
        const auto* o = w.script().find(c.uid);
        ASSERT_TRUE(o && w.uberState(c.uid));
        if (c.solved) {
            if (std::getenv("OU_THOR_DEBUG")) {
                const auto st = *w.uberState(c.uid);
                std::printf("before: states");
                for (const uint32_t x : st) std::printf(" %d", int(x));
                std::printf(", joint 0 %s\n", w.uberJoint(c.uid, 0) ? "exists" : "missing");
            }
            EXPECT_EQ((*w.uberState(c.uid))[c.section], 0u) << "no records before the puzzle is solved";
            EXPECT_FALSE(thorPush(bf, w, c).gripped);
            w.script().call(c.solved, 62);
            int waited = 0; // its reveal cameras play first
            for (; waited < 7200 && (*w.uberState(c.uid))[c.section] != 1; ++waited) w.tick({});
            if (std::getenv("OU_THOR_DEBUG")) {
                std::printf("solved: %d ticks, section state %u\n", waited, (*w.uberState(c.uid))[c.section]);
                for (const auto& [key, n] : w.script().failures()) std::printf("  failure %d: %s x%d\n", key.first, key.second.c_str(), int(n));
            }
            EXPECT_EQ((*w.uberState(c.uid))[c.section], 1u) << "vt 55: command 1";
        }
        if (c.volume) {
            const auto* v = w.script().find(c.volume);
            ASSERT_TRUE(v);
            place(w, v->pos, 0, true);
            for (int i = 0; i < 600; ++i) w.tick({});
            if (std::getenv("OU_THOR_DEBUG")) {
                std::printf("after volume %d: section state %u, charged %d, Lara %.0f %.0f %.0f (volume %.0f %.0f %.0f) state %d\n", c.volume,
                            (*w.uberState(c.uid))[c.section], w.script().gauntletCharged(), w.player().state().pos.x, w.player().state().pos.y,
                            w.player().state().pos.z, v->pos.x, v->pos.y, v->pos.z, int(w.player().state().state));
                for (const auto& [key, n] : w.script().failures()) std::printf("  failure %d: %s x%d\n", key.first, key.second.c_str(), int(n));
            }
            for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, c.volume) << key.second; // its handlers ran through
        }
        for (int i = 0; i < 90; ++i) w.tick({});
        ASSERT_TRUE(w.uberJoint(c.uid, c.joint));
        const float closed = w.uberJoint(c.uid, c.joint)->x;
        if (*c.gear) {
            w.script().setPlayerObjects({});
            const ThorPush bare = thorPush(bf, w, c);
            EXPECT_FALSE(bare.gripped) << "no grip without " << c.gear;
            EXPECT_NEAR(w.uberJoint(c.uid, c.joint)->x, closed, 1.0f);
            w.script().setPlayerObjects({c.gear});
        }
        const ThorPush p = thorPush(bf, w, c);
        ASSERT_TRUE(p.gripped) << "section state " << (*w.uberState(c.uid))[c.section] << ", "
                               << uberEngageSpots(bf, w, *o, c.section, 1).size() << " spots";
        EXPECT_EQ(p.strength, c.strength) << "vt 49: larabase 35";
        EXPECT_GT(p.travel, c.travel) << "it slides";
        EXPECT_GT(p.lara, c.travel * 0.8f) << "she moves with it";
        EXPECT_TRUE(p.clip.starts_with("thor_")) << p.clip;
        EXPECT_EQ(w.script().pullStrength(), 1.0f) << "vt 50";
        std::printf("%s %d: slid %.1f in %.2f s (%s)\n", c.unit, c.uid, p.travel, p.seconds, p.clip.c_str());
        const float open = w.uberJoint(c.uid, c.joint)->x;
        for (int i = 0; i < 180; ++i) w.tick({});
        EXPECT_NEAR(w.uberJoint(c.uid, c.joint)->x, open, 2.0f) << "it stays where she left it";
        for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, c.uid) << key.second;
    }
}

// l4_pool rune block 5609 (ca_pu_thor_debris; C15-12, OU-PZL-010, docs/re/PUZZLE_BLOCKERS.md) [O data]: one section
// (model 0, a 632-unit box of 200 kg) and no joint record; its push / pull record (kind 1, sphere r 948) names g_belt.
// tru.exe's PushPull drives the object's body (0x74AC00 PushPull_StateUpdate / 0x73F390 PushPull_ApplyProxyImpulse), no joint consulted: with the belt she grips it and
// pulls it out of the walkway's corner, freeing the two treasures behind it. Without the belt she does not grip.
TEST(ProgressionReal, ThorDebrisIsDraggedOffItsCorner) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l4_pool");
    auto& w = *wp;
    const auto* o = w.script().find(5609);
    ASSERT_TRUE(o && w.uberState(5609));
    ASSERT_EQ(o->name, "ca_pu_thor_debris");
    for (int i = 0; i < 30; ++i) w.tick({});
    const vec3 rest = *w.objectOrigin(5609);
    // From the walkway north of it (the scenario's way in), facing the block: inside its record's sphere (r 948).
    std::vector<std::pair<vec3, float>> spots;
    for (float dy = 600; dy <= 900; dy += 50)
        if (const auto g = w.collision().groundProbe(vec3(rest.x, rest.y + dy, rest.z + 300), 600); g && std::abs(g->point.z - rest.z) < 50)
            spots.push_back({g->point + vec3(0, 0, 5), glm::radians(-90.0f)});
    ASSERT_FALSE(spots.empty()) << "the walkway north of the block";
    game::Actions grip;
    grip.interact = true;
    const auto gripFrom = [&] {
        for (const auto& [at, yaw] : spots) {
            place(w, at, yaw);
            for (int i = 0; i < 20; ++i) w.tick({});
            if (w.player().state().state != game::State::Idle) continue;
            w.tick(grip), w.tick(grip);
            if (w.player().state().state == game::State::Block) return true;
            w.tick({}), w.tick({});
        }
        return false;
    };
    w.script().setPlayerObjects({});
    EXPECT_FALSE(gripFrom()) << "no grip without g_belt";
    w.tick({}), w.tick({});
    EXPECT_LT(glm::distance(*w.objectOrigin(5609), rest), 1.0f);
    w.script().setPlayerObjects({"g_belt"});
    ASSERT_TRUE(gripFrom()) << "g_belt: thor_engage";
    for (int i = 0; i < 40; ++i) w.tick(grip); // thor_engage
    const vec3 from = w.player().state().pos;
    game::Actions pull = grip;
    pull.move = {0, -1};
    int ticks = 0;
    for (; ticks < 240 && w.objectOrigin(5609)->y < rest.y + 300; ++ticks) w.tick(pull);
    const vec3 moved = *w.objectOrigin(5609);
    EXPECT_GE(moved.y, rest.y + 300) << "dragged 300 out of the corner (rest y " << rest.y << ")";
    EXPECT_NEAR(moved.x, rest.x, 60.0f) << "straight out, the way she pulls";
    EXPECT_NEAR(moved.z, rest.z, 20.0f) << "on its floor";
    EXPECT_GT(glm::distance(vec2(w.player().state().pos), vec2(from)), 200.0f) << "she backs away with it";
    w.tick({}), w.tick({}); // let go: the floor's friction stops it (driveJoint3)
    for (int i = 0; i < 240; ++i) w.tick({});
    const vec3 left = *w.objectOrigin(5609);
    for (int i = 0; i < 30; ++i) w.tick({});
    EXPECT_LT(glm::distance(*w.objectOrigin(5609), left), 2.0f) << "at rest again";
    EXPECT_NEAR(left.z, rest.z, 20.0f) << "on its floor";
    EXPECT_GE(left.y, moved.y) << "out of the corner";
    for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, 5609) << key.second;
}

// l2_maproom (C09-04): Lara crossing volume 2636 activates cinematic 2624 (095_tha_powerup); the volume's handler
// then waits for the cutscene's end (cinematic 10, a latent NtCineSequence: tru.exe 0x4A4CC0 Cinematic_NativeCreateSequence / 0x4ADAA0 NtCineSequence::Update) and only
// then has Lara's equip helper give her g_gauntletleft (larabase 37); the cinematic's own handlers switch the
// gauntlet's glow (larabase 19, the flag 0x698850 Gauntlet_SetCharged sets). Both natives were unbound: the handlers stopped there and
// the gauntlet never came by play.
TEST(ProgressionReal, MaproomCinematicGivesTheLeftGauntlet) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l2_maproom");
    auto& w = *wp;
    EXPECT_FALSE(w.script().playerObjects().contains("g_gauntletleft")) << "not hers before the cutscene";
    const auto* v = w.script().find(2636);
    ASSERT_TRUE(v);
    place(w, v->pos, 0, true);
    bool activated = false;
    int given = -1;
    for (int i = 0; i < 120; ++i) {
        w.tick({});
        for (const auto& e : w.script().events()) activated |= e.kind == script::EventKind::Activate && e.target == 2624;
        if (given < 0 && w.script().playerObjects().contains("g_gauntletleft")) given = i;
        if (!activated) EXPECT_LT(given, 0) << "the gauntlet came before the cutscene, tick " << i;
    }
    EXPECT_TRUE(activated) << "volume 2636 plays cinematic 2624";
    EXPECT_GE(given, 0) << "the left gauntlet after the cutscene";
    for (const auto& [key, n] : w.script().failures()) {
        EXPECT_NE(key.first, 2636) << key.second;
        EXPECT_NE(key.first, 2624) << key.second;
    }
}

// l2_maproom's hub (C09-09): the Thor bridge 2667 (walkway, hub and wall: uber section 1) turns on hinge joint 1 about
// the hub's axis. On the broken ring ledge under the round platform Lara faces the carved panel (handle marker 11,
// record set 408, needs g_gauntletleft): Interact grips it (vt 49: section 0 state 3 takes joint 1's brake motor off,
// section 1 state 1 limits the joint to 1..41 degrees), a sidestep to her right walks the panel round to the limit
// and carries her with it; forward / back do not turn it (the panel moves across her facing).
TEST(ProgressionReal, MaproomHubTurnsByItsPanel) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l2_maproom");
    auto& w = *wp;
    w.script().setPlayerObjects({"g_gauntletleft"});
    place(w, {-20239.4f, 37936.7f, -12006.6f}, glm::radians(90.0f));
    for (int i = 0; i < 30; ++i) w.tick({});
    ASSERT_EQ(w.player().state().state, game::State::Idle);
    ASSERT_TRUE(w.uberJoint(2667, 1));
    const float rest = w.uberJoint(2667, 1)->x;
    game::Actions grip;
    grip.interact = true;
    for (int i = 0; i < 45; ++i) w.tick(grip);
    ASSERT_EQ(w.player().state().state, game::State::Block) << "gripped with the gauntlet";
    game::Actions forward = grip;
    forward.move = {0, 1};
    for (int i = 0; i < 120; ++i) w.tick(forward);
    EXPECT_NEAR(w.uberJoint(2667, 1)->x, rest, glm::radians(1.5f)) << "forward does not turn the hub";
    const vec3 from = w.player().state().pos;
    game::Actions right = grip;
    right.move = {1, 0};
    for (int i = 0; i < 600; ++i) w.tick(right);
    EXPECT_NEAR(glm::degrees(w.uberJoint(2667, 1)->x), 41.0f, 1.5f) << "round to the limit of section 1's state 1";
    EXPECT_GT(glm::length(vec2(w.player().state().pos - from)), 900.0f) << "she walks round with the panel";
    EXPECT_NEAR(glm::length(vec2(w.player().state().pos) - vec2(w.uberJoint(2667, 1)->pivot)),
                glm::length(vec2(from) - vec2(w.uberJoint(2667, 1)->pivot)), 30.0f) << "on a circle about the hub's axis";
    for (int i = 0; i < 90; ++i) w.tick({});
    EXPECT_NEAR(glm::degrees(w.uberJoint(2667, 1)->x), 41.0f, 2.5f) << "let go: braked where she left it";
}

// OU-PZL-015. multibody 3 (thunk 0x79ACD0 ScriptNative_multibody_fn3 -> 0x4A6FF0 Multibody_Disable): every body of the instance with a physics component gets the
// "fixed" bit 0 of +0x15C set and its timer +0x160 zeroed (0x4D8FF0 PhysBody_Sleep), the inverse of 2 (Enable, 0x4D8FD0 PhysBody_ClearFixed); 4 (0x4A7070 Multibody_IsAnyAtomFixed)
// then reads true. l2_maproom walkway planes 2637 / 2638 (scripts 9627 / 9628) call it on the Thor bridge 2667's
// multibody member (+180) in their vt 54, before cinematics 100 / 105 [O bytecode]. Ours left 3 unbound: the handler
// stopped there and the cinematic never started.
TEST(ProgressionReal, MaproomMultibodyDisableFixesTheBodies) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l2_maproom");
    auto& w = *wp;
    std::vector<int32_t> activated;
    w.script().onCall = [&](int32_t source, int32_t target, int16_t vt) { if (source == 2637 && vt == 57) activated.push_back(target); };
    ASSERT_TRUE(w.script().find(2637) && w.script().find(2667));
    EXPECT_FALSE(w.serializeRuntime().contains("multibodyFixed"));
    w.script().call(2637, 54); // Lara crosses the plane
    for (int i = 0; i < 30; ++i) w.tick({});
    for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, 2637) << key.second;
    EXPECT_EQ(w.serializeRuntime().value("multibodyFixed", nlohmann::json::array()), nlohmann::json::array({2667}))
        << "the bridge's bodies are fixed (saved with the world runtime)";
    EXPECT_EQ(activated, (std::vector<int32_t>{2625})) << "and the handler goes on to cinematic 100 (2625 vt 57)";
}

// OU-PZL-008 (c). Temple floor 5234 (class-30 breakable, script 13229): its vt 54 (plane 5247 saw head 5236 cross)
// calls multibody 92 (1) on itself (0x79B8F0 ScriptNative_multibody_fn92 -> 0x4A7300 Multibody_PostBreakAction: INSTANCE_Post 0x2C, the breakable's "break by action id"),
// its state 1 waits on multibody 93 (0x79B910 ScriptNative_multibody_fn93 -> 0x4A7320 Multibody_IsBroken: query 0xCA, broken) and then broadcasts "broken" on
// floor_break [O bytecode]. Ours left both unbound: the handler stopped at 92 and the floor stayed whole.
TEST(ProgressionReal, TempleFloorBreaksByMultibody92) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l4_temple");
    auto& w = *wp;
    ASSERT_EQ(w.breakablePhase(5234), game::World::BreakPhase::Whole);
    w.script().call(5234, 54); // the head fell through plane 5247
    for (int i = 0; i < 60 * 2; ++i) w.tick({});
    EXPECT_EQ(w.breakablePhase(5234), game::World::BreakPhase::Broken) << "92 (1) started the floor's break record 1";
    for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, 5234) << key.second;
}

// OU-PZL-008 (a). l4_temple's east ledge (markup 1167, x -2790): the rope is thrown onto ca_ei_grapple_post 4951, 4.6
// thousand units west. tru.exe's sight ray (0x713090 Targeting_CastSightRay) ends at the target's feature (0x6FF040 Grapple_GetTargetPoint: query 0xDE; the post's
// grapple feature, 118 up its axis); ours ended at the post's origin, 4 under the top of the floor it stands on, and
// that floor's edge blocked it 115 .. 126 short from every ledge point, so nothing was offered. The rope's point stays
// the named anchor's origin (World::grappleTarget, GrappleTarget::sight).
TEST(ProgressionReal, TempleRingOfferedFromTheEastLedge) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l4_temple");
    auto& w = *wp;
    std::optional<game::GrappleTarget> post;
    for (const auto& u : w.units())
        for (const auto& g : u.data.grapples)
            if (g.uid == 4951) post = g, post->pos += u.offset, post->sight += u.offset;
    ASSERT_TRUE(post);
    EXPECT_EQ(post->kind, game::GrappleKind::Post);
    EXPECT_NEAR(post->sight.z - post->pos.z, 117.8f, 1.0f) << "its feature, up the post";
    for (const float y : {-14380.0f, -13500.0f, -12500.0f}) {
        SCOPED_TRACE(y);
        const auto ground = w.collision().groundProbe(vec3(-2790, y, 4200), 1500, 0x0F);
        ASSERT_TRUE(ground);
        place(w, ground->point + vec3(0, 0, 5), std::atan2(post->pos.y - y, post->pos.x + 2790));
        for (int i = 0; i < 30; ++i) w.tick({});
        const auto offered = w.grappleTarget();
        EXPECT_TRUE(offered && offered->uid == 4951) << "offered " << (offered ? offered->uid : 0);
    }
}

// OU-PZL-008 (b). From the east ledge roped to post 4951, she walks north until the rope bends round statue head 5236
// (ca_rb_statue_head_temple, class 34, one 569 x 569 x 538 box, mass 100) and tugs: tru.exe under Wine (2026-11-20,
// docs/GAMEPLAY.md "Rope bends on bodies"): the bend stirs the head (0.2 units, 0.003 rad), each 0.2 s Interact tap
// (the pull state lasts while E is held) moves it a few units north and tips it more; after the eighth tap it tips off
// its pillar to the north, breaks floor 5234 and lands 4100 below. Ours: the bend on the head's rope-only collision
// (World::ropeSolids_) makes it loose, its bend body (Scene::setRopeBends) takes the rope's pull while she tugs.
TEST(ProgressionReal, TempleHeadToppledByTheRopeBend) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l4_temple");
    auto& w = *wp;
    const bool debug = std::getenv("OU_ROPE_DEBUG");
    const auto head = [&] { return w.script().find(5236)->pos + w.script().find(5236)->offset; };
    const vec3 head0 = head();
    const auto ground = w.collision().groundProbe(vec3(-2790, -14380, 4200), 1500, 0x0F);
    ASSERT_TRUE(ground);
    place(w, ground->point + vec3(0, 0, 5), glm::radians(180.0f));
    for (int i = 0; i < 30; ++i) w.tick({});
    ASSERT_TRUE(w.grappleTarget() && w.grappleTarget()->uid == 4951);
    game::Actions press;
    press.grapple = true;
    w.tick(press);
    for (int i = 0; i < 90; ++i) w.tick({});
    ASSERT_EQ(w.player().state().grappleUid, 4951);
    ASSERT_EQ(w.player().state().state, game::State::GrappleSwing);
    const auto onHead = [&] {
        const auto& s = w.player().state();
        for (size_t k = 0; k < s.ropeBends; ++k)
            if (s.ropeBendOn[k] == 5236) return true;
        return false;
    };
    // north along the ledge (the stick in the camera's frame) to where she tugged under Wine (y -12940; the rope first
    // touches the head's south-east corner at y -13365)
    float bentAt = 0;
    for (int i = 0; i < 60 * 8 && w.player().state().pos.y < -12940.0f; ++i) {
        game::Actions walk;
        const float cy = w.camera().yaw;
        walk.move = vec2(-std::cos(cy), std::sin(cy));
        w.tick(walk);
        if (!bentAt && onHead()) bentAt = w.player().state().pos.y;
    }
    EXPECT_NEAR(bentAt, -13365.0f, 60.0f) << "bent where the rope first meets the head";
    if (debug) std::printf("walked to %.0f %.0f %.0f, bends %u\n", w.player().state().pos.x, w.player().state().pos.y, w.player().state().pos.z, w.player().state().ropeBends);
    ASSERT_TRUE(onHead()) << "the rope bends round the head";
    for (int i = 0; i < 10; ++i) w.tick({});
    EXPECT_TRUE(w.script().find(5236)->loose) << "the bend enables the head";
    EXPECT_LT(glm::distance(head(), head0), 10.0f) << "the bend alone leaves it on its pillar";
    EXPECT_TRUE(w.script().unintroduced(4975)) << "the rope alone must not enable the landing checkpoint";
    EXPECT_TRUE(w.script().unintroduced(5250)) << "bats wait for the floor";
    game::Actions tug;
    tug.interact = true;
    const auto tap = [&] { // 0.2 s held, 0.3 s let go
        for (int i = 0; i < 12; ++i) w.tick(tug);
        for (int i = 0; i < 18; ++i) w.tick({});
    };
    for (int i = 0; i < 30; ++i) w.tick(tug); // the first tug with Interact held 0.5 s
    EXPECT_FALSE(w.player().ropeTugging()) << "one tug per press however long Interact is held (Wine: 0.215 s with E held 6 s)";
    for (int i = 0; i < 18; ++i) w.tick({});
    if (debug) std::printf("after one tap: head %.1f %.1f %.1f\n", head().x, head().y, head().z);
    EXPECT_GT(head().z, head0.z - 20.0f) << "one tap does not topple it";
    EXPECT_GT(head().y, head0.y) << "it is pulled north, toward the straight rope";
    for (int n = 1; n < 8; ++n) {
        tap();
        if (debug) std::printf("after %d taps: head %.1f %.1f %.1f\n", n + 1, head().x, head().y, head().z);
    }
    for (int i = 0; i < 60 * 6; ++i) w.tick({});
    if (debug) std::printf("end: head %.1f %.1f %.1f, floor %d\n", head().x, head().y, head().z, int(w.breakablePhase(5234).value_or(game::World::BreakPhase::Whole)));
    EXPECT_LT(head().z, 1700.0f) << "it left its pillar and went down through the floor (1652)";
    EXPECT_GT(head().y, head0.y + 300.0f) << "to the north";
    EXPECT_EQ(w.breakablePhase(5234), game::World::BreakPhase::Broken) << "plane 5247 saw it cross: the floor broke";
    EXPECT_TRUE(w.script().born(4975)) << "the sound cue armed the break monitor without a mixer";
    EXPECT_TRUE(w.script().unintroduced(4976)) << "the unused upper marker stays dormant";
    for (int uid = 5250; uid <= 5254; ++uid) EXPECT_TRUE(w.script().born(uid)) << uid;
}

namespace {
// Lara grips the kind-1 record of `uid`'s section `section` from the spot whose way to the object is nearest to `dir`
// (any spot for a zero `dir`), facing `face`, and holds the stick `stick` until `done` or `ticks` pass. False: no grip.
bool gripAndPush(const cdc::BigfileSet& bf, game::World& w, int32_t uid, size_t section, vec3 dir, float face, glm::vec2 stick, int ticks,
                 const std::function<bool()>& done) {
    const auto* o = w.script().find(uid);
    auto spots = uberEngageSpots(bf, w, *o, section, 1, 6000);
    vec3 centre = o->pos + o->offset;
    if (const auto body = w.uberSectionBody(uid, int32_t(section))) centre += vec3((*body)[3]);
    // not the spots under the object itself (the records reach from its middle; she cannot stand inside its collision)
    std::erase_if(spots, [&](const auto& s) { return glm::length(glm::vec2(s.first - centre)) < 440.0f; });
    if (std::getenv("OU_THOR_DEBUG")) std::printf("%zu spots\n", spots.size());
    const auto along = [&](vec3 at) { return glm::dot(glm::normalize(vec3(glm::vec2(centre - at), 0)), dir); };
    // nearest first (uberEngageSpots' order), those straight behind the object first; spots inside its collision fail below
    if (dir != vec3(0)) std::ranges::stable_sort(spots, [&](const auto& a, const auto& b) { return (along(a.first) > 0.97f) > (along(b.first) > 0.97f); });
    spots.resize(std::min<size_t>(spots.size(), 120));
    game::Actions grip;
    grip.interact = true;
    for (const auto& [at, yaw] : spots) {
        place(w, at, face);
        for (int i = 0; i < 20; ++i) w.tick({});
        if (std::getenv("OU_THOR_DEBUG"))
            std::printf("spot %.0f %.0f %.0f (object %.0f %.0f %.0f): state %d, section state %u\n", at.x, at.y, at.z, centre.x, centre.y, centre.z,
                        int(w.player().state().state), (*w.uberState(uid))[section]);
        if (w.player().state().state != game::State::Idle) continue;
        w.tick(grip), w.tick(grip);
        if (w.player().state().state != game::State::Block) {
            w.tick({}), w.tick({});
            continue;
        }
        for (int i = 0; i < 40; ++i) w.tick(grip); // thor_engage
        game::Actions push = grip;
        push.move = stick;
        for (int i = 0; i < ticks && !done(); ++i) {
            w.tick(push);
            if (std::getenv("OU_THOR_DEBUG") && i % 60 == 0)
                if (const auto body = w.uberSectionBody(uid, int32_t(section)))
                    std::printf("t %d: body %.1f %.1f %.1f, Lara %.1f %.1f %.1f state %d\n", i, (*body)[3].x, (*body)[3].y, (*body)[3].z,
                                w.player().state().pos.x, w.player().state().pos.y, w.player().state().pos.z, int(w.player().state().state));
        }
        w.tick({}), w.tick({});
        return true;
    }
    return false;
}
} // namespace

// The Thor pillars ride a three-axis joint (uber joint type 7 = engine joint 10, 0x4E0F40 PhysJoint3Axis_Construct: free along the world's X / Y /
// Z, rotation kept; docs/GAMEPLAY.md "Thor's gauntlets"): a body with the pillar's collision resting on the floor.
// l4_pool's rune pillar 5610 (C15-03, needs the belt, strength 4): pushed along its groove (+Y: the way its "already
// solved" state 6 motors it, to its limit 1434.89) it drops into the hollow at the end; its range watch on Z
// (-31.6 .. 31605.6, left) takes section 0 through state 4 / 5, whose events run the script's vt 54 (the pool's sticky
// flag), and back.
// l3_secretchamber's serpent pillar 4674 (C11-28 / -29, needs the right gauntlet, strength 3): dragged anywhere over the
// crypt floor, forward / back along her facing and left / right across it. Neither is gripped without its gear.
TEST(ProgressionReal, ThorPillarsSlideOnTheirPlane) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const char* only = std::getenv("OU_THOR_CASE");
    if (!only || std::atoi(only) == 5610) {
        SCOPED_TRACE("l4_pool 5610");
        auto wp = receptacleWorld(bf, "l4_pool");
        auto& w = *wp;
        // the pool as chapter 14 leaves it: drained to its bottom by the serpent heads' scripts (watervolumebase SetLevel;
        // a fresh unit is full, and the goo kills her on the pool floor where the pillar stands)
        const int32_t drain[] = {0, 0};
        uint32_t depth = 0;
        w.waterNative(5608, "watervolumebase", 1, drain, depth);
        for (int i = 0; i < 120; ++i) w.tick({});
        const auto* j = w.uberJoint3(5610, 0);
        ASSERT_TRUE(j && w.uberState(5610));
        EXPECT_LT(glm::length(j->x), 12.0f) << "it stands where it was placed, on its floor: " << j->x.x << " " << j->x.y << " " << j->x.z;
        const vec3 start = j->x;
        const auto never = [] { return false; };
        w.script().setPlayerObjects({});
        EXPECT_FALSE(gripAndPush(bf, w, 5610, 0, {0, 1, 0}, glm::half_pi<float>(), {0, 1}, 120, never)) << "no grip without the belt";
        EXPECT_NEAR(glm::length(j->x - start), 0, 1.0f);
        w.script().setPlayerObjects({"g_belt"});
        float strength = 0;
        int ticks = 0;
        uint32_t seen = 0; // the transient state its watch sends it to (4 from state 2, 5 from 1; both return at once)
        const auto dropped = [&] {
            strength = std::max(strength, w.script().pullStrength()), ++ticks; // (she lets go as it drops: MustDetach)
            const uint32_t s = (*w.uberState(5610))[0];
            if (s == 4 || s == 5) seen = s;
            return seen != 0;
        };
        ASSERT_TRUE(gripAndPush(bf, w, 5610, 0, {0, 1, 0}, glm::half_pi<float>(), {0, 1}, 3600, dropped));
        EXPECT_EQ(strength, 4.0f) << "vt 49";
        for (int i = 0; i < 120; ++i) w.tick({});
        std::printf("l4_pool 5610: at %.1f %.1f %.1f after %.2f s, state %u seen\n", j->x.x, j->x.y, j->x.z, float(ticks) / 60.0f, seen);
        EXPECT_TRUE(seen == 4 || seen == 5) << "its Z watch: dropped into the hollow";
        // Her strength 4: 4 x 0.7585 / 9 units a frame gained a step = 607 units/s^2 (docs/GAMEPLAY.md "Push and pull
        // objects": the law fitted to the trace of block 6504), after the 0.85 s of thor_engage. Re-pinned from the
        // 15.1 s of the constant 4 x 23.704 units a second; the pillar itself was never measured in tru.exe.
        EXPECT_NEAR(float(ticks) / 60.0f, 0.85f + std::sqrt(2 * 1434.89f / (4 * game::kPushImpulsePerMass / 9 * 1800)), 0.4f);
        EXPECT_NEAR(j->x.y, 1434.89f, 250.0f) << "the hollow at the groove's end";
        EXPECT_LT(j->x.z, -31.6f);
        EXPECT_NEAR(j->x.x, start.x, 60.0f) << "along the groove";
        EXPECT_EQ(w.script().pullStrength(), 1.0f) << "vt 50";
        const vec3 rest = j->x;
        for (int i = 0; i < 120; ++i) w.tick({});
        EXPECT_NEAR(glm::length(j->x - rest), 0, 2.0f) << "it stays in the hollow";
        for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, 5610) << key.second;
    }
    if (!only || std::atoi(only) == 4674) {
        SCOPED_TRACE("l3_secretchamber 4674");
        auto wp = receptacleWorld(bf, "l3_secretchamber");
        auto& w = *wp;
        for (int i = 0; i < 120; ++i) w.tick({});
        const auto* j = w.uberJoint3(4674, 1);
        ASSERT_TRUE(j && w.uberState(4674));
        EXPECT_LT(glm::length(vec2(j->x)), 2.0f) << j->x.x << " " << j->x.y;
        EXPECT_LT(std::abs(j->x.z), 25.0f) << "settled on the crypt floor (its collision reaches 17 under it): " << j->x.z;
        const auto never = [] { return false; };
        w.script().setPlayerObjects({});
        EXPECT_FALSE(gripAndPush(bf, w, 4674, 0, vec3(0), 0, {0, 1}, 120, never)) << "no grip without the right gauntlet";
        w.script().setPlayerObjects({"g_gauntletright"});
        // each way of the stick, from wherever she finds a grip: the best travel of forward and of a sidestep
        float forward = 0, side = 0, carried = 0;
        for (const float face : {0.0f, glm::half_pi<float>(), glm::pi<float>(), -glm::half_pi<float>()}) {
            const vec3 dir(std::cos(face), std::sin(face), 0);
            for (const glm::vec2 stick : {glm::vec2(0, 1), glm::vec2(-1, 0)}) {
                const vec3 x0 = j->x;
                vec3 lara(0);
                bool first = true;
                const auto track = [&] {
                    if (std::exchange(first, false)) lara = w.player().state().pos;
                    return false;
                };
                if (!gripAndPush(bf, w, 4674, 0, dir, face, stick, 300, track)) continue;
                const vec3 moved = j->x - x0;
                const vec3 want = stick.y > 0 ? dir : vec3(-dir.y, dir.x, 0);
                (stick.y > 0 ? forward : side) = std::max(stick.y > 0 ? forward : side, glm::dot(moved, want));
                carried = std::max(carried, glm::length(glm::vec2(w.player().state().pos - lara)));
                for (int i = 0; i < 60; ++i) w.tick({});
            }
        }
        std::printf("l3_secretchamber 4674: forward %.1f, sidestep %.1f, Lara %.1f; at %.1f %.1f %.1f\n", forward, side, carried, j->x.x, j->x.y, j->x.z);
        EXPECT_GT(forward, 250.0f) << "pushed along her facing (71 units a second with strength 3)";
        EXPECT_GT(side, 250.0f) << "sidestepped across it";
        EXPECT_GT(carried, 200.0f) << "she moves with it";
        EXPECT_LT(std::abs(j->x.z), 25.0f) << "on the crypt floor";
        EXPECT_EQ(w.script().pullStrength(), 1.0f);
        for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, 4674) << key.second;
    }
}

// Research (OU_BUOYANCY_SURVEY=1; docs/GAMEPLAY.md "Floating objects"): every object of objectlist.txt whose models
// carry a primitive with a buoyancy percent (physics::Prim::buoyancy, tru.exe 0x6AD070 WaterVolume_UpdateContents): kind, count, percent, flow.
TEST(ProgressionReal, BuoyancySurvey) {
    if (!gameDir() || !std::getenv("OU_BUOYANCY_SURVEY")) GTEST_SKIP() << "OU_GAME_DIR and OU_BUOYANCY_SURVEY not set";
    const cdc::BigfileSet bf(gameDir());
    const auto list = bf.read("\\tr8\\pc-w\\objectlist.txt");
    ASSERT_TRUE(list);
    for (const auto& [id, name] : formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()})) {
        const auto bytes = bf.read("pc-w\\" + name + ".drm");
        if (!bytes) continue;
        try {
            const auto drm = cdc::parseDrm(*bytes);
            std::map<std::tuple<uint32_t, int, int, int>, int> kinds; // model, kind, buoyancy, flow -> count
            for (uint32_t m = 0; m < 8; ++m) {
                physics::ObjectPhysics p;
                try { p = physics::loadObjectPhysics(drm, m); } catch (const std::exception&) { break; }
                if (m && p.prims.empty() && p.segments.empty()) break;
                for (const auto& pr : p.prims)
                    if (pr.buoyancy || pr.flow) ++kinds[{m, int(pr.kind), pr.buoyancy, pr.flow}];
            }
            if (kinds.empty()) continue;
            std::printf("%-34s", name.c_str());
            for (const auto& [k, n] : kinds)
                std::printf(" [model %u kind %d x%d buoyancy %d flow %d]", std::get<0>(k), std::get<1>(k), n, std::get<2>(k), std::get<3>(k));
            std::printf("\n");
        } catch (const std::exception&) {
        }
    }
}

// Research (OU_PUSH_SURVEY=1; docs/GAMEPLAY.md "Push and pull objects"): every object of objectlist.txt with a push /
// pull engagement record (kind 1) on an uber section: its physical class, the masses of its models' primitives, its
// joint types, the record's shape and the objects it asks Lara to carry.
TEST(ProgressionReal, PushObjectSurvey) {
    if (!gameDir() || !std::getenv("OU_PUSH_SURVEY")) GTEST_SKIP() << "OU_GAME_DIR and OU_PUSH_SURVEY not set";
    const cdc::BigfileSet bf(gameDir());
    const auto list = bf.read("\\tr8\\pc-w\\objectlist.txt");
    ASSERT_TRUE(list);
    const auto names = formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()});
    for (const auto& [id, name] : names) {
        const auto bytes = bf.read("pc-w\\" + name + ".drm");
        if (!bytes) continue;
        try {
            const auto drm = cdc::parseDrm(*bytes);
            const auto u = formats::loadUberObject(drm);
            if (!u) continue;
            std::set<int32_t> offsets;
            for (const auto& sec : u->sections) {
                if (sec.engagement >= 0) offsets.insert(sec.engagement);
                for (const auto& acts : sec.stateActions)
                    for (const auto& a : acts)
                        if (a.engagement >= 0) offsets.insert(a.engagement);
            }
            std::string records;
            for (const int32_t off : offsets)
                if (const auto set = physics::loadEngagementSet(drm, uint32_t(off)))
                    for (const auto& r : set->records)
                        if (r.kind == 1) {
                            records += " [shape " + std::to_string(r.shape) + " r " + std::to_string(int(r.radius)) + " needs";
                            for (const uint16_t n : r.needs) records += " " + (names.contains(n) ? names.at(n) : std::to_string(n));
                            records += "]";
                        }
            if (records.empty()) continue;
            std::string masses, joints;
            for (uint32_t m = 0; m < 8; ++m) {
                physics::ObjectPhysics p;
                try { p = physics::loadObjectPhysics(drm, m); } catch (const std::exception&) { break; }
                if (m && p.prims.empty() && p.segments.empty()) break;
                masses += " " + std::to_string(int(physics::massProps(p).mass));
                if (!m) masses = "class " + std::to_string(p.physClass) + " masses" + masses;
            }
            for (const auto& j : u->joints) joints += " " + std::to_string(j.type) + (j.bodyA < 0 ? "w" : "");
            std::printf("%-34s %s joints%s records%s\n", name.c_str(), masses.c_str(), joints.c_str(), records.c_str());
        } catch (const std::exception&) {
        }
    }
}

// Research: an uber object's decoded sections (states, transitions, entry actions), joints, range / limit / motor
// records, commands and events: OU_UBER_SECTIONS=<object>.
TEST(ProgressionReal, UberSections) {
    const char* name = std::getenv("OU_UBER_SECTIONS");
    if (!gameDir() || !name) GTEST_SKIP();
    const cdc::BigfileSet bf(gameDir());
    const auto drm = cdc::parseDrm(*bf.read(std::string("pc-w\\") + name + ".drm"));
    const auto phys = physics::loadObjectPhysics(drm);
    std::printf("class %d mass %g prims %zu\n", phys.physClass, physics::massProps(phys).mass, phys.prims.size());
    for (const auto& pr : phys.prims)
        std::printf("prim kind %d segment %d mass %d head %02x %02x %02x %02x pos %g %g %g size %g %g %g radius %g length %g buoyancy %d flow %d\n", int(pr.kind),
                    pr.segment, pr.mass, pr.head[0], pr.head[1], pr.head[2], pr.head[3], pr.pos.x, pr.pos.y, pr.pos.z, pr.size.x, pr.size.y, pr.size.z, pr.radius,
                    pr.length, pr.buoyancy, pr.flow);
    for (uint32_t m = 1; m < 32; ++m) { // the other models' (uber sections are instances of them)
        physics::ObjectPhysics other;
        try { other = physics::loadObjectPhysics(drm, m); } catch (const std::exception&) { break; }
        if (other.prims.empty() && other.segments.empty()) break;
        for (const auto& pr : other.prims)
            std::printf("model %u prim kind %d segment %d mass %d head %02x %02x %02x %02x pos %g %g %g size %g %g %g radius %g length %g\n", m, int(pr.kind),
                        pr.segment, pr.mass, pr.head[0], pr.head[1], pr.head[2], pr.head[3], pr.pos.x, pr.pos.y, pr.pos.z, pr.size.x, pr.size.y, pr.size.z,
                        pr.radius, pr.length);
        for (const auto& hm : other.hmarkers)
            std::printf("model %u hmarker %u segment %d pos %g %g %g\n", m, hm.id, hm.segment, hm.pos.x, hm.pos.y, hm.pos.z);
    }
    for (const auto& hm : phys.hmarkers) std::printf("hmarker %u segment %d pos %g %g %g\n", hm.id, hm.segment, hm.pos.x, hm.pos.y, hm.pos.z);
    if (const auto ub = formats::loadUberObject(drm))
        for (size_t b = 0; b < ub->births.size(); ++b)
            std::printf("birth %zu: object %u model %d marker %d\n", b, ub->births[b].object, ub->births[b].model, ub->births[b].marker);
    std::map<uint16_t, std::string> objectNames;
    if (const auto list = bf.read("\\tr8\\pc-w\\objectlist.txt"))
        objectNames = formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()});
    const auto printSet = [&](const char* what, const physics::EngagementSet& set) {
        for (const auto& r : set.records) {
            std::printf("%s set %d: kind %d shape %d segment %d centre %g %g %g r %g h %g heading %g half %g needs", what, set.id, r.kind, r.shape,
                        r.segment, r.centre.x, r.centre.y, r.centre.z, r.radius, r.height, glm::degrees(r.heading), glm::degrees(r.half));
            for (const uint16_t id : r.needs) std::printf(" %u=%s", id, objectNames.contains(id) ? objectNames[id].c_str() : "?");
            std::printf("\n");
        }
    };
    for (const auto& set : phys.engagements) printSet("engagement", set);
    const auto u = formats::loadUberObject(drm);
    if (!u) return;
    {
        std::set<int32_t> offsets;
        for (const auto& sec : u->sections) {
            if (sec.engagement >= 0) offsets.insert(sec.engagement);
            for (const auto& acts : sec.stateActions)
                for (const auto& a : acts)
                    if (a.engagement >= 0) offsets.insert(a.engagement);
        }
        for (const int32_t off : offsets)
            if (const auto set = physics::loadEngagementSet(drm, uint32_t(off))) printSet(("uber engagement @" + std::to_string(off)).c_str(), *set);
    }
    for (size_t s = 0; s < u->sections.size(); ++s) {
        const auto& sec = u->sections[s];
        std::printf("section %zu model %u default %u health %g dmg %d engagement %d attach %d\n", s, sec.model, sec.defaultState, sec.health,
                    sec.takesDamage, sec.engagement, sec.attachMarker);
        for (size_t st = 0; st < sec.stateActions.size(); ++st) {
            std::printf("  state %zu:", st);
            for (const auto& a : sec.stateActions[st]) std::printf(" [%u v%u j%d p%d e%d]", a.type, a.value, a.joint, a.param, a.engagement);
            std::printf("\n");
        }
        for (size_t t = 0; t < sec.transitions.size(); ++t) {
            const auto& tr = sec.transitions[t];
            std::printf("  tr %zu: %u -> %u trigger %u param %u (%g) joint %d range %d anim %d kind %u flags %x", t, tr.from, tr.to, tr.trigger, tr.param,
                        std::bit_cast<float>(tr.param), tr.joint, tr.range, tr.anim, tr.animKind, tr.flags);
            for (const auto& c : tr.conditions) std::printf(" cond(s%d k%u v%u)", c.section, c.kind, c.value);
            std::printf("\n");
        }
    }
    for (size_t j = 0; j < u->joints.size(); ++j) {
        const auto& jt = u->joints[j];
        std::printf("joint %zu type %u A %d B %d model %u marker %u limit %g..%g motor %g bound %g flags %x link %d %d ratio %g\n", j, jt.type, jt.bodyA,
                    jt.bodyB, jt.model, jt.marker, jt.lo, jt.hi, jt.speed, jt.force, jt.flags, jt.link1, jt.link2, jt.ratio);
        if (jt.type == 7)
            std::printf("  type 7: limits %g..%g %g..%g %g..%g motors %g/%g %g/%g %g/%g bits %x friction %g +1C %g +28 %x\n", jt.lo3[0], jt.hi3[0],
                        jt.lo3[1], jt.hi3[1], jt.lo3[2], jt.hi3[2], jt.speed3[0], jt.force3[0], jt.speed3[1], jt.force3[1], jt.speed3[2],
                        jt.force3[2], jt.flags3, jt.friction, jt.unknown1C, jt.unknown28);
    }
    for (size_t p = 0; p < u->params.size(); ++p) {
        std::printf("param %zu kind %u a %g b %g flag %d\n", p, u->params[p].kind, u->params[p].a, u->params[p].b, u->params[p].flag);
        if (const auto& q = u->params[p]; q.kind == 7)
            std::printf("  kind 7: axis %d v %g %g %g %g %g %g bits %x\n", q.axis, q.v[0], q.v[1], q.v[2], q.v[3], q.v[4], q.v[5], q.bits);
    }
    for (const auto& c : u->commands) {
        std::printf("command %u:", c.id);
        for (const auto& t : c.targets) std::printf(" (s%d type %u payload %u)", t.section, t.type, t.payload);
        std::printf("\n");
    }
    for (size_t e = 0; e < u->events.size(); ++e) {
        const auto& ev = u->events[e];
        std::printf("event %zu: section %d kind %u value %u once %d", e, ev.section, ev.kind, ev.value, ev.once);
        for (const auto& l : ev.conditions) {
            std::printf(" {");
            for (const auto& c : l) std::printf(" s%d k%u v%u", c.section, c.kind, c.value);
            std::printf(" }");
        }
        std::printf("\n");
    }
}

namespace {
// Lara on a floor near grapple target `uid` (its GrappleTarget point), facing it, where a grapple press attaches to it:
// floors on a ring of radius `lo`..`hi` round the point, lowest first when `below`. Returns the spot, nullopt none.
std::optional<vec3> grappleFrom(game::World& w, int32_t uid, float lo = 600, float hi = 2400, const std::function<bool(vec3)>& where = nullptr) {
    std::optional<vec3> target;
    for (const auto& u : w.units())
        for (const auto& g : u.data.grapples)
            if (g.uid == uid) target = g.pos + u.offset;
    if (!target) return std::nullopt;
    game::Actions press;
    press.grapple = true;
    for (float r = lo; r <= hi; r += 200)
        for (int k = 0; k < 24; ++k) {
            const float a = glm::two_pi<float>() * float(k) / 24.0f;
            const vec3 from = *target + vec3(std::cos(a), std::sin(a), 0) * r;
            for (float top = target->z + 400; top > target->z - 2600;) {
                const auto g = w.collision().groundProbe(vec3(from.x, from.y, top), top - (target->z - 2600), 0x0F);
                if (!g) break;
                top = g->point.z - 100;
                if (g->normal.z < 0.9f || (where && !where(g->point))) continue;
                place(w, g->point + vec3(0, 0, 5), std::atan2(target->y - g->point.y, target->x - g->point.x));
                for (int i = 0; i < 20; ++i) w.tick({});
                if (w.player().state().state != game::State::Idle || glm::distance(w.player().state().pos, g->point) > 30) continue;
                w.tick(press), w.tick({});
                if (w.player().state().grappleUid == uid) return g->point;
                if (w.player().state().grappleUid) w.tick(press), w.tick({}); // another target: let go
            }
        }
    return std::nullopt;
}
} // namespace

// l2_shrineroom naga statue 2794 (sa_uo_naga_statue; OU-PZL-006, docs/re/PUZZLE_BLOCKERS.md) [O data]: section 0's
// state 0 creates hinge j0 (world -> the statue) and fixed joints j1 / j3 / j4 (type 8, world -> the floor slabs,
// sections 1 / 3 / 4) over the shaft. Pulled past 45 degrees with the grapple the statue falls (state 1: action 10 on
// j0), 0.48 s later state 4 / 2 removes j1, j3, j4 (action 10, 0x4D881D (in UberSection_ExecuteStateAction) -> 0x4D6220 Physics_RemoveJointById): the slabs are free bodies and
// fall into the shaft (tru.exe: the engine fixed constraint of 0x4D1040 UberJoint_TypeToEngineType gone, nothing else holds them).
TEST(ProgressionReal, NagaStatueSlabsFallAfterThePull) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l2_shrineroom");
    auto& w = *wp;
    for (int i = 0; i < 30; ++i) w.tick({});
    ASSERT_TRUE(w.script().find(2794) && w.uberState(2794));
    ASSERT_GE(w.uberState(2794)->size(), 5u);
    EXPECT_EQ((*w.uberState(2794))[0], 5u) << "standing";
    // The shaft's mouth: the middle of its edge loop (markup 679).
    vec3 mouth(0);
    int points = 0;
    for (const auto& m : w.collision().markup)
        if (m.id == 679)
            for (const auto& p : m.points) mouth += p, ++points;
    ASSERT_GT(points, 2) << "the shaft's edge loop";
    mouth /= float(points);
    const auto slabAt = [&] { // the slabs' top over the shaft, 56 under the edge loop
        const auto h = w.collision().raycast(mouth + vec3(0, 0, 400), {0, 0, -1}, 600);
        return h && h->dynamic >= 0 && w.collision().dynamics[size_t(h->dynamic)].id == 2794;
    };
    EXPECT_TRUE(slabAt()) << "the slabs close the shaft";
    const auto ground = w.collision().groundProbe(vec3(-20199, 59500, mouth.z + 1000), 2000);
    ASSERT_TRUE(ground);
    place(w, ground->point + vec3(0, 0, 5), glm::radians(90.0f));
    for (int i = 0; i < 20; ++i) w.tick({});
    game::Actions press;
    press.grapple = true;
    w.tick(press), w.tick({});
    for (int i = 0; i < 60; ++i) w.tick({});
    ASSERT_EQ(w.player().state().grappleUid, 2794) << "the statue's ring is roped";
    game::Actions pull;
    pull.interact = true;
    for (int i = 0; i < 720 && (*w.uberState(2794))[0] != 2u; ++i) w.tick(pull);
    ASSERT_EQ((*w.uberState(2794))[0], 2u) << "fallen: 5 -> 3 -> 1 -> 4 -> 2";
    for (int i = 0; i < 120; ++i) w.tick({});
    EXPECT_FALSE(slabAt()) << "the slabs fell into the shaft";
    for (const int32_t section : {1, 3, 4}) {
        const auto body = w.uberSectionBody(2794, section);
        ASSERT_TRUE(body) << section;
        EXPECT_LT((*body)[3].z, -300.0f) << "section " << section << " fell";
    }
    for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, 2794) << key.second;
}

// l1_kraken_room gear rooms (C03-11 / C03-16). Both gears are grapple targets by a model feature (mask 4): gear 36
// (ms_ani_tentacle_gearl) on model 1 = section 1, the recessed gear on a prismatic joint (limit 0..515, a 15.8 brake),
// whose watch 512..537 sends trigger 14 (state 2, then 1: locked at 512..518, action 0x1A no target; event 0 = the
// script's "isAtLimit"); gear 32 (ms_ani_tentacle_gearr) on model 12 = section 1, the ring hinged on the column
// (section 12, a braked prismatic joint watched -15.8..237: leaving it is trigger 15, the column falls) [O data].
// Before the pull each room's switch only tries (section 0: state 0 -> 1 -> 7 -> 0 / 0 -> 7 -> 1 -> 0, the jammed
// clip); pulled with the grapple (interact held, the rope along the joint), the switch runs the mechanism.
TEST(ProgressionReal, KrakenGearsPulledByTheGrapple) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    struct Case { int32_t gear, sw; size_t pulled; uint32_t pulledState; };
    for (const Case c : {Case{36, 55, 1, 1}, Case{32, 57, 12, 1}}) {
        SCOPED_TRACE("gear " + std::to_string(c.gear));
        auto wp = receptacleWorld(bf, "l1_kraken_room");
        auto& w = *wp;
        for (int i = 0; i < 60; ++i) w.tick({});
        ASSERT_TRUE(w.uberState(c.gear) && w.script().find(c.sw));
        const auto use = [&] {
            place(w, w.script().find(c.sw)->pos, 0);
            game::Actions a;
            a.interact = true;
            for (int i = 0; i < 10; ++i) w.tick(a);
            std::set<uint32_t> seen;
            for (int i = 0; i < 900; ++i) w.tick({}), seen.insert((*w.uberState(c.gear))[0]);
            return seen;
        };
        const auto rest = *w.uberState(c.gear);
        use();
        EXPECT_EQ(*w.uberState(c.gear), rest) << "jammed: the switch only tries";
        // The pull: from a floor where the rope runs along the pulled joint (the page's "face it squarely").
        vec3 axis(0), target(0);
        for (int32_t j = 0; j < 32; ++j)
            if (const auto* jt = w.uberJoint(c.gear, j); jt && !jt->hinge) axis = jt->axis;
        for (const auto& u : w.units())
            for (const auto& g : u.data.grapples)
                if (g.uid == c.gear) {
                    target = g.pos + u.offset;
                    EXPECT_EQ(g.kind, game::GrappleKind::Mounted);
                }
        ASSERT_NE(axis, vec3(0));
        ASSERT_TRUE(grappleFrom(w, c.gear, 600, 3000, [&](vec3 p) { return std::abs(glm::dot(glm::normalize(p + vec3(0, 0, 400) - target), axis)) > 0.8f; }));
        game::Actions pull;
        pull.interact = true;
        for (int i = 0; i < 40; ++i) w.tick({}); // the throw; no interact: nothing moves
        EXPECT_EQ(*w.uberState(c.gear), rest);
        EXPECT_EQ(w.player().state().grappleUid, c.gear);
        for (int i = 0; i < 600 && w.player().state().grappleUid; ++i) w.tick(pull);
        EXPECT_EQ(w.player().state().grappleUid, 0) << "pulled out: no target any more (action 0x1A / its section gone), she lets go";
        for (int i = 0; i < 600; ++i) w.tick({});
        EXPECT_EQ((*w.uberState(c.gear))[c.pulled], c.pulledState);
        EXPECT_EQ((*w.uberState(c.gear))[0], 2u) << "section 0: freed (its condition on the pulled section)";
        EXPECT_EQ(w.script().find(c.sw)->state, 0) << "the switch is free again after its jammed try (off reaction, vt 58)";
        const auto seen = use();
        EXPECT_TRUE(seen.contains(8u)) << "the switch's command runs the mechanism (2 -> 8 -> ...)";
        EXPECT_NE((*w.uberState(c.gear))[0], 2u);
        for (const int32_t uid : {c.gear, c.sw})
            for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, uid) << key.second;
    }
}

// l1_baldrs_tomb gate puzzle (C04-06 / 07 / 08). Press plates [O data]: ms_rb_press_plate's joint record limit -50..0,
// motor +40 / s with bound 400 on a 100 kg body: it carries 39.7 kg more than itself. One ms_pt_weight_c (30 kg) does
// not press plate 222, both (60 kg) do; Lara presses 221. Then locks 69 / 70 are out and gate 45 (ms_rb_tomb_gate: a
// limit-only hinge, a grapple feature at its top ring) is free 0..90 (multibody 77) but stands until the rope pulls it
// over: grappled from pad 221, interact held.
TEST(ProgressionReal, TombGateNeedsBothBlocksAndThePull) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l1_baldrs_tomb");
    auto& w = *wp;
    const auto obj = [&](int32_t uid) { return w.script().find(uid); };
    for (const int32_t uid : {45, 69, 70, 218, 220, 221, 222}) ASSERT_TRUE(obj(uid)) << uid;
    const auto joint = [&](int32_t uid) { return obj(uid)->joint ? obj(uid)->joint->position : 0.0f; };
    game::Actions press, drop;
    press.interact = true, drop.drop = true;
    const auto run = [&](int n) { for (int i = 0; i < n; ++i) w.tick({}); };
    // Picked up where it lies (Interact: the hosted_pickup clip, 1.5 s), put down at `at` (Crouch, chart input 101:
    // hosted_putdown lets go at frame 20; Interact with a weight in her hands would swing it).
    const auto carryTo = [&](int32_t weight, vec3 at) {
        ASSERT_TRUE(interactFrom(w, engageSpots(bf, w, *obj(weight), 4), [&] { return w.heldPortable() == weight; })) << weight;
        run(150);
        ASSERT_EQ(w.heldPortable(), weight) << "in her hands after the pick-up clip";
        place(w, at, 0);
        run(20);
        w.tick(drop), w.tick({});
        run(240);
        ASSERT_EQ(w.heldPortable(), 0) << "put down";
    };
    const vec3 p221 = obj(221)->pos, p222 = obj(222)->pos;
    const vec3 away = p221 + vec3(600, 900, 60);
    // One block on 222: the plate stays up.
    carryTo(218, p222 + vec3(-226, -110, 30));
    place(w, away, 0);
    run(240);
    EXPECT_LT(glm::length(vec2(obj(218)->pos + obj(218)->offset - p222)), 250.0f) << "the block lies on the plate";
    EXPECT_GT(joint(222), -30.0f) << "30 kg: not pressed";
    // ... and Lara on 221: her plate sinks, the gate stays locked; the rope cannot move it.
    const vec3 ring = obj(45)->pos + vec3(0, 0, 1036);
    const float toGate = std::atan2(ring.y - p221.y, ring.x - p221.x);
    place(w, p221 + vec3(0, 0, 30), toGate);
    run(300);
    EXPECT_LE(joint(221), -40.0f) << "Lara presses a plate";
    EXPECT_LT(std::abs(joint(45)), 2.0f);
    game::Actions q;
    q.grapple = true;
    // The ring is grappled from in front of the gate; roped to it she walks back onto pad 221 (stick, no interact).
    const auto ropeToPad = [&] {
        ASSERT_TRUE(grappleFrom(w, 45, 600, 2400, [&](vec3 p) { return p.y > obj(45)->pos.y + 200; })) << "the gate's ring is a grapple target";
        run(60);
        ASSERT_EQ(w.player().state().state, game::State::GrapplePull);
        for (int i = 0; i < 900 && glm::length(vec2(w.player().state().pos - p221)) > 40.0f; ++i) {
            game::Actions walk; // camera-relative stick toward the pad
            const vec2 d = glm::normalize(vec2(p221 - w.player().state().pos));
            const float cy = w.camera().yaw;
            walk.move = vec2(d.x * std::sin(cy) - d.y * std::cos(cy), d.x * std::cos(cy) + d.y * std::sin(cy));
            w.tick(walk);
        }
        ASSERT_LT(glm::length(vec2(w.player().state().pos - p221)), 60.0f) << "walked back onto the pad, roped";
        ASSERT_EQ(w.player().state().grappleUid, 45);
        run(120);
    };
    ropeToPad();
    if (HasFatalFailure()) return;
    EXPECT_LE(joint(221), -40.0f);
    for (int i = 0; i < 300; ++i) w.tick(press);
    EXPECT_LT(std::abs(joint(45)), 2.0f) << "locked: the pull does nothing";
    if (w.player().state().grappleUid) w.tick(q), w.tick({});
    run(30);
    // Both blocks on 222: pressed.
    carryTo(220, p222 + vec3(-226, 110, 30));
    place(w, away, 0);
    run(240);
    EXPECT_LE(joint(222), -40.0f) << "60 kg: pressed; blocks at " << glm::to_string(obj(218)->pos + obj(218)->offset - p222) << " "
                                  << glm::to_string(obj(220)->pos + obj(220)->offset - p222);
    // Lara on 221: both locks out, the gate free, still standing.
    place(w, p221 + vec3(0, 0, 30), toGate);
    run(480);
    EXPECT_LE(joint(221), -40.0f);
    EXPECT_LE(joint(69), -1200.0f);
    EXPECT_LE(joint(70), -1200.0f);
    EXPECT_LT(std::abs(joint(45)), 5.0f) << "unlocked, it stands until it is pulled";
    // The pull from the pad.
    ropeToPad();
    if (HasFatalFailure()) return;
    EXPECT_LE(joint(221), -40.0f) << "still on the pad";
    EXPECT_LT(std::abs(joint(45)), 5.0f);
    for (int i = 0; i < 600 && joint(45) < 80.0f; ++i) w.tick(press);
    run(120);
    EXPECT_GE(joint(45), 80.0f) << "pulled down";
    EXPECT_LT(glm::length(vec2(w.player().state().pos - p221)), 150.0f) << "she stood on the pad throughout";
    for (const int32_t uid : {45, 69, 70, 221, 222})
        for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, uid) << key.second;
}

// Isolated return fixture: seed the old switch/door and the remote story
// flag. The waiting retail dispatcher must do the reset, and only once.
TEST(ProgressionReal, ManorReturnResetsBedroomOnce) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l3_main_bedroom");
    auto& w = *wp;
    auto slot = w.script().serialize();
    slot["4525"]["state"] = 2;
    slot["4520"]["state"] = 2;
    slot["boolProperties"].push_back({{4520, 11165}, true});
    slot["boolProperties"].push_back({{4086, 10817}, true});
    w.script().restore(slot);
    ASSERT_EQ(w.script().find(4525)->state, 2);
    runInput(w, 330);
    EXPECT_EQ(w.script().memberBits(4527, 120), 1u);
    EXPECT_EQ(w.script().find(4525)->state, 0);
    EXPECT_EQ(w.script().find(4520)->state, 0);
    EXPECT_TRUE(w.uberJoint(4526, 1));
    slot = w.script().serialize();
    slot["4525"]["state"] = 2;
    w.script().restore(slot);
    runInput(w, 330);
    EXPECT_EQ(w.script().find(4525)->state, 2);
    for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, 4527) << key.second;
}

// Prologue ring door (C01-07; l3_main_bedroom 4526, ma_uo_bedroom_door) [O data]: the ring is model 0's grapple feature
// (section 0, hinge 0 on the door), the door section 1 on slide 1 (limit 0..316 toward the room, watched over -47.4 ..
// 31.6); the slide leaving that range is trigger 15 -> state 1, which removes the joint (the door is a loose body, its
// ring with it) and bears squib_explode_door; 0.2 s later state 2. By input: the grapple key throws onto the ring, roped
// she walks back without moving it, Interact held (stick back) draws the door along its slide (World::pullGrappled)
// until it comes off 31.6 out; she lets go, the squib throws the leaf out of the doorway.
TEST(ProgressionReal, PrologueRingDoorPulledOffByTheGrapple) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l3_main_bedroom");
    auto& w = *wp;
    for (int i = 0; i < 60; ++i) w.tick({});
    ASSERT_TRUE(w.script().find(4526) && w.uberState(4526));
    ASSERT_GE(w.uberState(4526)->size(), 2u);
    EXPECT_EQ((*w.uberState(4526))[1], 0u);
    vec3 ring(0);
    for (const auto& u : w.units())
        for (const auto& g : u.data.grapples)
            if (g.uid == 4526) {
                ring = g.pos + u.offset;
                EXPECT_EQ(g.kind, game::GrappleKind::Mounted);
                EXPECT_EQ(g.model, 0);
            }
    const auto* slide = w.uberJoint(4526, 1);
    ASSERT_TRUE(slide && !slide->hinge);
    const vec3 axis = slide->axis;
    const auto* hinge = w.uberJoint(4526, 0); // the ring's hinge on the leaf (body A section 1, body B the ring)
    ASSERT_TRUE(hinge && hinge->hinge);
    const auto* door = w.script().find(4526);
    const glm::mat4 intro = glm::translate(glm::mat4(1), door->pos) * glm::rotate(glm::mat4(1), door->rot.x, {1, 0, 0}) *
                            glm::rotate(glm::mat4(1), door->rot.y, {0, 1, 0}) * glm::rotate(glm::mat4(1), door->rot.z, {0, 0, 1});
    const glm::vec4 pivot = glm::inverse(intro) * glm::vec4(hinge->pivot, 1); // model space, at rest
    // Squarely in front of the door, on the side its slide leads to.
    const auto spot = grappleFrom(w, 4526, 600, 2400, [&](vec3 p) { return glm::dot(glm::normalize(p + vec3(0, 0, 400) - ring), axis) > 0.8f; });
    ASSERT_TRUE(spot) << "the ring is a grapple target from the room";
    const vec3 through = glm::normalize(vec3(axis.x, axis.y, 0));
    // The doorway, seen along the door's own line from the room side at the leaf's half height.
    const vec3 eye = vec3(ring.x, ring.y, w.script().find(4526)->pos.z + 400) + through * 300.0f;
    const auto shut = [&] {
        const auto h = w.collision().raycast(eye, -through, 500);
        return h && h->dynamic >= 0;
    };
    EXPECT_TRUE(shut()) << "the door shuts the doorway";
    const auto bodiesOf = [&] {
        int n = 0;
        for (const auto& d : w.collision().dynamics) n += d.id == 4526;
        return n;
    };
    const int freshBodies = bodiesOf();
    for (int i = 0; i < 40; ++i) w.tick({}); // the throw
    ASSERT_EQ(w.player().state().state, game::State::GrapplePull);
    ASSERT_EQ(w.player().state().grappleUid, 4526);
    EXPECT_LT(std::abs(w.uberJoint(4526, 1)->x), 2.0f) << "roped only: the door stands";
    const vec3 from = w.player().state().pos;
    {
        game::Actions back; // the stick alone walks her back on the rope
        const float cy = w.camera().yaw;
        back.move = vec2(through.x * std::sin(cy) - through.y * std::cos(cy), through.x * std::cos(cy) + through.y * std::sin(cy));
        for (int i = 0; i < 20; ++i) w.tick(back);
    }
    EXPECT_GT(glm::dot(w.player().state().pos - from, through), 60.0f) << "walked back, roped";
    ASSERT_EQ(w.player().state().grappleUid, 4526);
    EXPECT_LT(std::abs(w.uberJoint(4526, 1)->x), 2.0f) << "no Interact: the door stands";
    game::Actions pull; // Interact held, the stick back (away from the door, camera-relative)
    pull.interact = true;
    {
        const float cy = w.camera().yaw;
        pull.move = vec2(through.x * std::sin(cy) - through.y * std::cos(cy), through.x * std::cos(cy) + through.y * std::sin(cy));
    }
    float farthest = 0;
    bool exploded = false;
    int crossed = -1, off = -1;
    for (int i = 0; i < 300 && w.player().state().grappleUid; ++i) {
        w.tick(pull);
        if (const auto* j = w.uberJoint(4526, 1)) farthest = std::max(farthest, j->x);
        if (crossed < 0 && farthest > 31.605f) crossed = i;
        exploded |= !w.explosions().empty();
        if (off < 0 && (*w.uberState(4526))[1] == 1u) off = i;
    }
    EXPECT_GT(farthest, 31.605f) << "drawn through the release watch";
    EXPECT_GE(crossed, 18);
    EXPECT_LE(crossed, 20);
    EXPECT_EQ(off, crossed + 5) << "action 10 follows the slide watch";
    EXPECT_EQ(w.player().state().grappleUid, 0) << "the door is off its slide: no target any more, she lets go";
    for (int i = 0; i < 300; ++i) w.tick({}), exploded |= !w.explosions().empty();
    // The squib's knock on the leaf that gave birth to it (tru.exe under Wine, gameplaygoal/prologue/wine/s4.txt: 1000
    // units/s toward world -X, the leaf tumbles out of the corridor and lands flat in the bedroom, its frame 656 from
    // the door's, face (-0.10, 0, 1.00) up; docs/GAMEPLAY.md "Explosion records"): leaf and ring are out of the frame
    // and the doorway is open. The tumble itself is chaotic in ours (where it lands moves with any change in the
    // scene) [I], so the band is the leaf's middle in the room, flat, below the sill, at rest, its ring still hinged
    // to it (Scene::Loose::hang about the pivot carried by the leaf, World::uberFreeSection).
    EXPECT_FALSE(shut()) << "the doorway is open";
    door = w.script().find(4526);
    const auto leaf = w.uberSectionBody(4526, 1);
    ASSERT_TRUE(leaf) << "the leaf is a loose body";
    const glm::mat4 leafWorld = intro * *leaf;
    const vec3 middle = vec3(leafWorld * glm::vec4(-6.5f, 2.0f, 398.3f, 1)); // its 100 kg slab's centre [O data]
    EXPECT_GT(glm::dot(middle - door->pos, through), 400.0f) << "thrown into the room";
    EXPECT_LT(middle.z, door->pos.z) << "down off the doorway's sill";
    EXPECT_GT(std::abs(leafWorld[0].z), 0.85f) << "lying flat: its face up or down";
    const glm::mat4 ringWorld = glm::translate(glm::mat4(1), door->offset) * intro * door->body; // the object's loose body
    const vec3 onLeaf = vec3(leafWorld * pivot), onRing = vec3(ringWorld * pivot);
    EXPECT_LT(glm::distance(onLeaf, onRing), 20.0f) << "the ring stays hinged to the leaf";
    EXPECT_GT(glm::dot(onRing - door->pos, through), 150.0f) << "the ring went into the room with it";
    for (int i = 0; i < 30; ++i) w.tick({});
    EXPECT_LT(glm::distance(vec3(intro * *w.uberSectionBody(4526, 1) * glm::vec4(-6.5f, 2.0f, 398.3f, 1)), middle), 5.0f) << "at rest";
    int bodies = 0;
    for (const auto& d : w.collision().dynamics) bodies += d.id == 4526;
    EXPECT_EQ(bodies, 2) << "the leaf and its ring";
    EXPECT_EQ((*w.uberState(4526))[1], 2u) << "trigger 15 (out of its range) -> state 1, 0.2 s -> state 2";
    EXPECT_FALSE(w.uberJoint(4526, 1)) << "the slide is removed";
    EXPECT_TRUE(exploded) << "squib_explode_door";
    EXPECT_FALSE(w.health().dead());
    EXPECT_FALSE(w.grappleTarget() && w.grappleTarget()->uid == 4526) << "the fallen ring is no target";
    for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, 4526) << key.second;
    // New Game after it (menu: the same process, the same World): the door is back on its slide, its ring a target again, no freed leaf left
    w.script().restore(nlohmann::json::object());
    w.startChapter(0);
    w.resetObjects();
    for (int i = 0; i < 60; ++i) w.tick({});
    EXPECT_EQ((*w.uberState(4526))[1], 0u) << "a new game starts with the door unpulled";
    EXPECT_TRUE(w.uberJoint(4526, 1)) << "the slide is back";
    EXPECT_TRUE(shut()) << "the door shuts the doorway again";
    EXPECT_EQ(bodiesOf(), freshBodies) << "no leaf of the last game is left";
    EXPECT_TRUE(grappleFrom(w, 4526, 600, 2400, [&](vec3 p) { return glm::dot(glm::normalize(p + vec3(0, 0, 400) - ring), axis) > 0.8f; }))
        << "the ring is a grapple target again";
}

// Two isolated starts at the recorded PC swim poses. The first starts at collect970
// tick 146, where only the low swimming query point can reach the key. The second
// starts at insert970 tick 97 with that same carried key. No inventory fixture.
TEST(ProgressionReal, EyeKeySwimAlignmentAndAnimationEvents) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }),
                  "l1_seafloor", game::loadLaraAnims(bf), game::Spawn{{8711.41f, -912.44f, -2936.05f}, glm::radians(61.215f)});
    w.script().setBigfile(&bf);
    game::Actions use;
    use.interact = true;
    runInput(w, 25);
    ASSERT_EQ(w.engaged().uid, 970);
    w.tick(use);
    ASSERT_EQ(w.player().state().clip, "swim_submerged_idle_turn_90");
    EXPECT_NEAR(w.player().state().pos.x, 8698.19f, 1);
    runInput(w, 11);
    const auto aligning = save::serialize(save::capture(w));
    auto loaded = receptacleWorld(bf, "l1_seafloor");
    ASSERT_NO_THROW(save::apply(save::parse(aligning), *loaded));
    for (auto* a : {&w, loaded.get()}) {
        runInput(*a, 36);
        const auto& s = a->player().state();
        ASSERT_EQ(s.clip, "hosted:2672");
        EXPECT_NEAR(s.pos.x, 8069.77f, 4);
        EXPECT_NEAR(s.pos.y, -728.31f, 4);
        EXPECT_NEAR(s.pos.z, -3323.18f, 4);
        EXPECT_NEAR(glm::degrees(s.yaw), 163.848f, 0.1f);
        EXPECT_NEAR(s.clipTime * 30, -3, 0.001);
        runInput(*a, 37);
        EXPECT_EQ(a->heldPortable(), 0);
        a->tick({});
        EXPECT_NEAR(s.clipTime * 30, 16, 0.001);
        ASSERT_EQ(a->heldPortable(), 970);
        runInput(*a, 39);
        ASSERT_EQ(s.state, game::State::Melee);
        a->tick({});
        ASSERT_EQ(s.state, game::State::SwimUnder);
        EXPECT_FLOAT_EQ(a->flinch().weight, 0);
        a->tick({});
        ASSERT_EQ(a->upperClip(), "hosted:2673");
        EXPECT_FLOAT_EQ(a->flinch().weight, 0.5f);
        a->tick({});
        EXPECT_FLOAT_EQ(a->flinch().weight, 1);
    }
    const auto idleSave = save::serialize(save::capture(w));
    auto fresh = receptacleWorld(bf, "l1_seafloor");
    ASSERT_NO_THROW(save::apply(save::parse(idleSave), *fresh));
    ASSERT_EQ(fresh->upperClip(), "hosted:2673");
    // PC carryBones4 and carryBones6, 520 samples with the same seafloor key model.
    const auto checkGrip = [](const game::World& world) {
        const auto key = world.objectOrigin(970);
        const auto hand = world.boneWorld(55);
        const auto markerBone = world.boneWorld(71);
        ASSERT_TRUE(key && hand && markerBone);
        EXPECT_NEAR(glm::distance(*key, *hand), 47.0f, 0.2f);
        EXPECT_NEAR(glm::distance(*key, *markerBone), 37.2f, 0.2f);
    };
    checkGrip(*fresh);
    game::Actions swimming;
    swimming.move.y = 1;
    for (int i = 0; i < 22; ++i) {
        fresh->tick(swimming);
        checkGrip(*fresh);
    }
    EXPECT_EQ(fresh->upperClip(), "hosted:2674");
    EXPECT_EQ(fresh->heldPortable(), 970);
    EXPECT_NE(fresh->player().state().clip, "hosted:2674"); // the legs still swim
    auto carrying = w.player().state();
    carrying.pos = {10562.08f, -1751.39f, -2675.73f};
    carrying.yaw = glm::radians(-89.872f);
    w.restore(carrying, carrying.yaw, 0);
    w.script().playerJumped();
    w.tick({});
    ASSERT_EQ(w.engaged().uid, 232);
    w.tick(use);
    ASSERT_EQ(w.player().state().clip, "hosted:2675"); // no preliminary S1398
    EXPECT_NEAR(w.flinch().weight, 0.875f, 0.001f); // PC insert971, S1303 entry
    runInput(w, 6);
    EXPECT_FLOAT_EQ(w.flinch().weight, 0.125f);
    w.tick({});
    EXPECT_EQ(w.upperClip(), "");
    EXPECT_FLOAT_EQ(w.flinch().weight, 0);
    // Wine insert970, S1303 ticks 98–248. The root turns back on X before the align event at 137.
    runInput(w, 27);
    EXPECT_NEAR(w.player().state().pos.x, 10753.06f, 1);
    runInput(w, 5);
    EXPECT_NEAR(w.player().state().pos.x, 10737.72f, 1);
    EXPECT_NEAR(w.player().state().pos.y, -2191.73f, 1);
    EXPECT_NEAR(w.player().state().pos.z, -2258.87f, 1);
    EXPECT_NEAR(w.player().state().yaw, 0, 0.001f);
    ASSERT_TRUE(w.boneWorld(1));
    EXPECT_NEAR(w.boneWorld(1)->x, 10833.40f, 0.1f);
    const auto inserting = save::serialize(save::capture(w));
    ASSERT_NO_THROW(save::apply(save::parse(inserting), *loaded));
    for (auto* a : {&w, loaded.get()}) {
        runInput(*a, 10);
        EXPECT_NEAR(a->player().state().pos.x, 10734.81f, 1);
        ASSERT_TRUE(a->boneWorld(1));
        EXPECT_NEAR(a->boneWorld(1)->x, 10833.40f, 0.1f);
        runInput(*a, 39);
        EXPECT_EQ(a->heldPortable(), 970);
        EXPECT_EQ(a->insertedIn(970), 0);
        EXPECT_FALSE(a->script().find(970)->hidden);
        EXPECT_NE(a->script().find(232)->hiddenGroups & 0x80u, 0u);
        a->tick({});
        EXPECT_NEAR(a->player().state().clipTime * 30, 45, 0.001);
        EXPECT_EQ(a->heldPortable(), 0);
        EXPECT_EQ(a->insertedIn(970), 232);
        EXPECT_TRUE(a->script().find(970)->hidden);
        EXPECT_EQ(a->script().find(232)->hiddenGroups & 0x80u, 0u);
        finishMove(*a);
        EXPECT_EQ(a->player().state().state, game::State::SwimUnder);
        EXPECT_EQ(graphStateId(*a, 232), 2);
        EXPECT_NEAR(a->player().state().pos.x, 10734.81f, 1);
        EXPECT_NEAR(a->player().state().pos.y, -2247.38f, 1);
        EXPECT_EQ(a->script().find(232)->hiddenGroups, 0x4eu);
    }
    // Wine rightTurn and rightTwice. S1409 aligns to marker 10, holds,
    // pushes off and finishes while the stone wheel keeps turning.
    w.tick(use);
    ASSERT_EQ(w.player().state().clip, "use:2671");
    runInput(w, 39);
    EXPECT_NEAR(w.player().state().pos.x, 10621.58f, 1);
    EXPECT_NEAR(w.player().state().pos.y, -2191.52f, 1);
    EXPECT_NEAR(w.player().state().pos.z, -2259.01f, 1);
    auto beforeFix = save::capture(w);
    beforeFix.script.at("970").at("hidden") = false; // 0.78 saved both copies
    const auto turning = save::serialize(beforeFix);
    ASSERT_NO_THROW(save::apply(save::parse(turning), *fresh));
    for (auto* a : {&w, fresh.get()}) {
        const auto& s = a->player().state();
        ASSERT_EQ(s.clip, "use:2671");
        EXPECT_TRUE(a->script().find(970)->hidden);
        EXPECT_EQ(a->script().find(232)->hiddenGroups & 0x80u, 0u);
        const auto mask = a->script().find(232)->hiddenGroups;
        a->tick(use);
        EXPECT_GT(s.clipTime, 0.66);
        EXPECT_EQ(a->script().find(232)->hiddenGroups, mask);
        runInput(*a, 105);
        EXPECT_EQ(s.state, game::State::SwimUnder);
        EXPECT_NEAR(s.pos.x, 10420.61f, 1);
        EXPECT_NEAR(s.pos.z, -2259.87f, 1);
        EXPECT_GE(a->script().find(232)->graph->transition, 0);
        runInput(*a, 110);
        EXPECT_EQ(a->script().find(232)->graph->transition, -1);
        EXPECT_EQ(a->script().find(232)->hiddenGroups, 0x6cu);
        // Marker 10 now lives on the second stop, not at its bind position.
        a->tick(use);
        ASSERT_EQ(s.clip, "use:2671");
        runInput(*a, 39);
        EXPECT_NEAR(s.pos.x, 10621.58f, 0.05f);
        EXPECT_NEAR(s.pos.y, -2191.72f, 0.05f);
        EXPECT_NEAR(s.pos.z, -2258.61f, 0.05f);
    }
}

// Isolated Windows starts at collect971 tick 15 and insert971 tick 11.
// Drop and recover the same portable through input, including a fresh load in flight.
TEST(ProgressionReal, EyeKeySwimDropRecoveryAndLeftInsertion) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }),
                  "l1_seafloor", game::loadLaraAnims(bf), game::Spawn{{-15855.49f, 140.54f, -3520.50f}, glm::radians(44.088f)});
    w.script().setBigfile(&bf);
    game::Actions use, aim;
    use.interact = true;
    aim.aim = true;
    runInput(w, 25);
    ASSERT_EQ(w.engaged().uid, 971);
    w.tick(use);
    runInput(w, 232);
    runInput(w, 23, aim);
    ASSERT_EQ(w.heldPortable(), 971);
    ASSERT_EQ(w.upperClip(), "hosted:2673");
    const auto grip = w.objectOrigin(971);
    ASSERT_TRUE(grip);
    const auto& s = w.player().state();
    EXPECT_NEAR(grip->z - s.pos.z, 80, 6);
    const vec3 forward(std::cos(s.yaw), std::sin(s.yaw), 0);
    aim.fire = true;
    w.tick(aim);
    EXPECT_EQ(w.heldPortable(), 0);
    EXPECT_EQ(w.insertedIn(971), 0);
    const auto falling = w.physics().looseMotion(971);
    ASSERT_TRUE(falling);
    // PC body +0xA0, mouseLeft971 / aimAndRelease971. Mass 75, impulse 300.
    EXPECT_NEAR(glm::dot(falling->vel, forward) / 30, 3.98f, 0.001f);
    EXPECT_NEAR(falling->vel.z / 30, -1.50003f, 0.001f);
    ASSERT_TRUE(w.objectOrigin(971));
    EXPECT_LT(glm::distance(*w.objectOrigin(971), *grip + falling->vel / 60.0f), 0.02f);
    runInput(w, 6, aim);
    const auto flight = save::serialize(save::capture(w));
    auto fresh = receptacleWorld(bf, "l1_seafloor");
    ASSERT_NO_THROW(save::apply(save::parse(flight), *fresh));
    for (auto* a : {&w, fresh.get()}) {
        runInput(*a, 13, aim);
        const auto midway = a->physics().looseMotion(971);
        ASSERT_TRUE(midway);
        EXPECT_NEAR(midway->vel.z / 30, -28.61741f, 0.002f);
        runInput(*a, 81);
        ASSERT_EQ(a->engaged().uid, 971);
        ASSERT_TRUE(a->objectOrigin(971));
        EXPECT_NEAR(a->objectOrigin(971)->z, -3964.3f, 3);
        a->tick(use);
        ASSERT_EQ(a->player().state().clip, "hosted:2672");
        runInput(*a, 37);
        EXPECT_EQ(a->heldPortable(), 0);
        a->tick({});
        ASSERT_EQ(a->heldPortable(), 971);
        EXPECT_FALSE(a->physics().loose(971));
        runInput(*a, 60);
        EXPECT_FALSE(a->physics().loose(971));
        EXPECT_EQ(a->upperClip(), "hosted:2673");
        ASSERT_TRUE(a->objectOrigin(971));
    }
    EXPECT_LT(glm::distance(*fresh->objectOrigin(971), *w.objectOrigin(971)), 0.1f);
    auto carrying = s;
    carrying.pos = {10313.45f, -394.43f, -2174.48f};
    carrying.yaw = glm::radians(13.906f);
    w.restore(carrying, carrying.yaw, 0);
    w.script().playerJumped();
    w.tick({});
    ASSERT_EQ(w.engaged().uid, 233);
    w.tick(use);
    ASSERT_EQ(s.clip, "hosted:2675");
    runInput(w, 39);
    EXPECT_NEAR(s.pos.x, 10737.72f, 0.1f);
    runInput(w, 49);
    EXPECT_EQ(w.heldPortable(), 971);
    EXPECT_EQ(w.insertedIn(971), 0);
    EXPECT_FALSE(w.script().find(971)->hidden);
    EXPECT_NE(w.script().find(233)->hiddenGroups & 0x80u, 0u);
    w.tick({});
    EXPECT_EQ(w.heldPortable(), 0);
    EXPECT_EQ(w.insertedIn(971), 233);
    EXPECT_TRUE(w.script().find(971)->hidden);
    EXPECT_EQ(w.script().find(233)->hiddenGroups & 0x80u, 0u);
    runInput(w, 62);
    EXPECT_EQ(s.state, game::State::SwimUnder);
    EXPECT_NEAR(s.pos.x, 10734.80f, 0.1f);
    EXPECT_NEAR(s.pos.y, -395.55f, 0.1f);
    EXPECT_NEAR(s.pos.z, -2253.10f, 0.1f);
    EXPECT_EQ(graphStateId(w, 233), 2);
}

// l1_seafloor eye door (C02-09 / 11 / 13; ms_ani_eye_puzzle_piece 232 right / 233 left, ms_ani_eye_puzzle_piece_center
// 231, keys ms_pt_seafloor_key_a 970 / 971): anim-graph objects with a script each [O bytecode / graph data].
//  - A side piece starts empty (graph state 0, one kind-5 record needing the key): the key Lara swims in with is inserted
//    (stimulus 0x20 -> state 2; vt 20(2) sets its "has key" sticky +244, shows draw group 7 and saves a checkpoint).
//  - Lara's use (the piece's kind-8 record; her press reaches the piece she engages, World::engagedUse) turns a keyed
//    side piece (state 2 -> 3 -> 2, Eye_rotation_right_120) or the centre (0 -> 3 -> 0, rotate_right_120); the scripts
//    hand the eye draw groups round between the pieces (side vt 19 / 20, centre vt 55-60) and switch the other pieces'
//    records off while one turns (vt 59 / 60 / 63 / 64 = instance 59, UseEngagementProperties 2 / 1).
//  - The centre's vt 61 checks its three position stickies (+64, +120, +176): all open eyes -> vt 62 "Eye Puzzle
//    Solved": modifiable 4 (2) = its "opening" transition (state id 2, opened_idle), the ping maps 236-238, reveal 235.
// The order below (top once, left once, right twice) solves it from the start state.
TEST(ProgressionReal, EyeDoorSolvedByItsHandles) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l1_seafloor");
    auto& w = *wp;
    std::vector<std::pair<int32_t, int16_t>> calls;
    w.script().onCall = [&](int32_t from, int32_t to, int16_t vt) { if (from == 231) calls.emplace_back(to, vt); };
    for (const int32_t uid : {231, 232, 233, 970, 971, 235}) ASSERT_TRUE(w.script().find(uid)) << uid;
    // Older yacht saves kept the eye scripts, but not their per-instance draw masks.
    const auto loadLegacyEyes = [&] {
        auto slot = save::capture(w);
        for (const char* key : {"231", "232", "233"}) slot.script.at(key).erase("hiddenGroups");
        save::apply(save::parse(save::serialize(slot)), w);
    };
    // Intro 230 waits a second before selecting among the coincident glyphs.
    runInput(w, 20); // tick 50, including the 30 ticks in receptacleWorld
    loadLegacyEyes();
    EXPECT_EQ(w.script().find(231)->hiddenGroups, 0x7eu);
    EXPECT_EQ(w.script().find(232)->hiddenGroups, 0xfeu);
    EXPECT_EQ(w.script().find(233)->hiddenGroups, 0xfeu);
    runInput(w, 42);
    loadLegacyEyes();
    EXPECT_EQ(w.script().find(231)->hiddenGroups, 0x34u);
    EXPECT_EQ(w.script().find(232)->hiddenGroups, 0xceu);
    EXPECT_EQ(w.script().find(233)->hiddenGroups, 0xb6u);
    const auto turning = [&](int32_t uid) { return w.script().find(uid)->graph->transition >= 0; };
    // Lara at piece `uid`'s use record presses interact; true when it began to turn. Then its turn is waited out.
    const auto use = [&](int32_t uid) {
        const bool began = interactFrom(w, engageSpots(bf, w, *w.script().find(uid), 8), [&] { return turning(uid); });
        for (int i = 0; i < 600 && (turning(231) || turning(232) || turning(233)); ++i) w.tick({});
        for (int i = 0; i < 30; ++i) w.tick({});
        return began;
    };
    const auto solved = [&] { return std::ranges::find(calls, std::pair<int32_t, int16_t>{231, 62}) != calls.end(); };
    EXPECT_EQ(graphStateId(w, 232), 0);
    EXPECT_EQ(graphStateId(w, 233), 0);
    EXPECT_FALSE(use(232)) << "no handle in it: nothing to turn";
    EXPECT_FALSE(w.script().graphAccepts(231, formats::kStimulusInsert)) << "the centre has its handle";
    // The door is shut: swimming at it from the tower side she stays on this side.
    const vec3 door = w.script().find(231)->pos;
    const auto swimThrough = [&] {
        place(w, door + vec3(-900, 0, -500), 0);
        game::Actions fwd;
        fwd.move.y = 1;
        for (int i = 0; i < 600 && w.currentUnit().data.name == "l1_seafloor"; ++i) w.tick(fwd);
        return w.player().state().pos.x - door.x;
    };
    EXPECT_LT(swimThrough(), 0.0f) << "the shut door stops her";
    EXPECT_EQ(w.currentUnit().data.name, "l1_seafloor");
    // First handle: picked up from its pedestal under water (its kind-4 record), swum to the right piece, inserted.
    ASSERT_TRUE(interactFrom(w, engageSpots(bf, w, *w.script().find(970), 4), [&] { return w.heldPortable() == 970; }));
    const auto st = w.player().state().state;
    EXPECT_TRUE(st == game::State::SwimUnder || st == game::State::SwimTread) << "carried swimming";
    ASSERT_TRUE(interactFrom(w, engageSpots(bf, w, *w.script().find(232), 5), [&] { return w.insertedIn(970) == 232; }));
    for (int i = 0; i < 60; ++i) w.tick({});
    EXPECT_EQ(graphStateId(w, 232), 2);
    EXPECT_EQ(w.script().find(232)->script->fields[244], 1u) << "vt 20(2): the piece has its key";
    loadLegacyEyes();
    EXPECT_EQ(w.script().find(232)->hiddenGroups, 0x4eu);
    EXPECT_EQ(w.script().find(233)->hiddenGroups, 0xb6u);
    EXPECT_TRUE(w.script().find(970)->hidden);
    EXPECT_FALSE(w.script().find(971)->hidden);
    // Second handle, from the mound, into the left piece.
    ASSERT_TRUE(interactFrom(w, engageSpots(bf, w, *w.script().find(971), 4), [&] { return w.heldPortable() == 971; }));
    ASSERT_TRUE(interactFrom(w, engageSpots(bf, w, *w.script().find(233), 5), [&] { return w.insertedIn(971) == 233; }));
    for (int i = 0; i < 60; ++i) w.tick({});
    EXPECT_EQ(graphStateId(w, 233), 2);
    loadLegacyEyes();
    EXPECT_EQ(w.script().find(232)->hiddenGroups, 0x4eu);
    EXPECT_EQ(w.script().find(233)->hiddenGroups, 0x36u);
    // Top once, left once, right once: not yet; the right piece a second time: solved.
    ASSERT_TRUE(use(231));
    ASSERT_TRUE(use(233));
    ASSERT_TRUE(use(232));
    EXPECT_FALSE(solved());
    EXPECT_EQ(graphStateId(w, 231), 0);
    // The second turn starts on the first turn's last pose, even across a save.
    const auto first = w.script().pose(*w.script().find(232));
    ASSERT_TRUE(first && !first->empty());
    ASSERT_TRUE(interactFrom(w, engageSpots(bf, w, *w.script().find(232), 8), [&] { return turning(232); }));
    for (int i = 0; i < 180 && w.script().find(232)->graph->t < 3.0; ++i) w.tick({});
    ASSERT_TRUE(turning(232));
    const auto& g = *w.script().find(232)->graph;
    const auto local = anim::sample(g.set->clips.at(g.clip), *g.set->skeleton, g.t, false);
    const auto expected = glm::mat3(first->front()) * anim::rotationFromVector(local.front().rot);
    const auto moving = w.script().pose(*w.script().find(232));
    ASSERT_TRUE(moving && !moving->empty());
    EXPECT_LT(glm::distance(vec3(moving->front()[2]), expected[2]), 0.001f);
    save::apply(save::parse(save::serialize(save::capture(w))), w);
    EXPECT_EQ(w.script().pose(*w.script().find(232)), moving);
    // The side wheels retain their last turn. The centre's one-frame open pose has
    // the full opening's event list; only the actual opening reaches those frames.
    fx::Library library(bf);
    fx::System effects;
    std::vector<int> sounds;
    int slots = 0;
    effects.sound = [&](const auto&, const fx::Event& e, vec3, uint8_t) { sounds.push_back(e.frame); };
    effects.slotSound = [&](const auto&, uint8_t, uint8_t, int32_t, vec3, uint8_t) { ++slots; };
    const auto listen = [&] {
        for (const auto& c : w.objectClips()) {
            if (c.uid < 231 || c.uid > 233) continue;
            const auto fx = library.get(c.object);
            ASSERT_TRUE(fx);
            ASSERT_TRUE(c.advanceFrom);
            if (const auto* events = fx->clip(c.clip))
                for (const auto& [a, z] : ou::fx::clipEventSpans(*c.advanceFrom, c.t, 1e9, true, {}))
                    effects.runEvents(fx, *events, c.model, c.uid, 0, a, z);
        }
    };
    for (int i = 0; i < 1200; ++i) {
        w.tick({});
        listen();
    }
    EXPECT_EQ(sounds, (std::vector<int>{100, 110, 35, 53, 60, 63, 67, 70, 75, 85, 145, 146, 147, 321, 338}));
    EXPECT_EQ(slots, 11); // three stops after the saved turn's frame 90, four starts and four stops on the opening
    EXPECT_TRUE(solved()) << "centre vt 61 -> vt 62 \"Eye Puzzle Solved\"";
    EXPECT_EQ(graphStateId(w, 231), 2) << "opened (modifiable 4 (2): the opening transition, opened_idle)";
    const auto checkEyes = [&] {
        EXPECT_EQ(w.script().find(231)->hiddenGroups, 0x2au); // all three eyes open
        EXPECT_EQ(w.script().find(232)->hiddenGroups, 0x5cu);
        EXPECT_EQ(w.script().find(233)->hiddenGroups, 0x74u);
    };
    checkEyes();
    // PC Avalon checkpoint 780: the center unwinds to 0°, both sides finish at 180°.
    // The hidden sector must face inward; the two visible eye pivots must clear the passage.
    const auto checkOpen = [&] {
        for (int uid : {231, 232, 233}) {
            const auto& o = *w.script().find(uid);
            const auto pose = w.script().pose(o);
            ASSERT_TRUE(pose && pose->size() >= 4);
            const auto frame = engagementFrame({}, o, -1);
            EXPECT_LT(glm::distance(vec3((frame * pose->front())[2]), vec3(0, 0, uid == 231 ? 1 : -1)), 0.02f) << uid;
            if (uid == 231) continue;
            const auto pivots = anim::bindPositions(*o.graph->set->skeleton);
            const auto colliders = snapshot(w, uid).dynamics;
            ASSERT_EQ(colliders.size(), 3u);
            for (int seg = 1; seg <= 3; ++seg) {
                const vec3 pivot(frame * (*pose)[seg] * glm::vec4(pivots[seg], 1));
                EXPECT_LT(glm::distance(pivot, vec3(colliders[seg - 1][3])), 0.1f);
                const uint32_t pair = 3u << (2 * seg - 1);
                EXPECT_EQ(glm::distance(pivot, door) < 200.f, (o.hiddenGroups & pair) == pair) << uid << ':' << seg;
            }
        }
    };
    checkOpen();
    loadLegacyEyes();
    checkEyes();
    checkOpen();
    save::apply(save::parse(save::serialize(save::capture(w))), w);
    checkOpen();
    EXPECT_NE(std::ranges::find(calls, std::pair<int32_t, int16_t>{235, 62}), calls.end()) << "the reveal camera";
    for (const int32_t ping : {236, 237, 238}) EXPECT_NE(std::ranges::find(calls, std::pair<int32_t, int16_t>{ping, 55}), calls.end()) << ping;
    EXPECT_FALSE(use(232)) << "solved: the pieces' records are off (reveal 235's end, vt 60 / 64)";
    // Through the open door into the flooded corridor: l1_norse_hallway_a.
    const auto seafloor = w.currentUnit().data.drm;
    EXPECT_GT(swimThrough(), 0.0f);
    game::Actions fwd;
    fwd.move.y = 1;
    for (int i = 0; i < 1800 && w.currentUnit().data.name == "l1_seafloor"; ++i) w.tick(fwd);
    EXPECT_EQ(w.currentUnit().data.name, "l1_norse_hallway_a");
    for (const int32_t uid : {231, 232, 233, 235, 970, 971})
        for (const auto& [key, n] : w.script().failures()) EXPECT_NE(key.first, uid) << key.second;

    // Re-enter after the unit streamed out. Dead dispatcher 230 must not run its
    // one-second setup again: that would put the starting glyphs on the open door.
    auto& scripts = w.script();
    scripts.setUnits({});
    scripts.setUnits({{"l1_seafloor", seafloor, {}}});
    sounds.clear();
    slots = 0;
    for (int i = 0; i < 90; ++i) {
        scripts.tick({});
        listen();
    }
    EXPECT_EQ(graphStateId(w, 231), 3); // solved constructor: opened_idle
    checkEyes();
    for (int i = 90; i < 700; ++i) { // past the last opening sound at frame 338
        scripts.tick({});
        listen();
    }
    EXPECT_EQ(sounds, std::vector<int>{});
    EXPECT_EQ(slots, 0);
}

// Research: placed solid objects Lara's collision does not meet (no ObjectBase oflags bit 0x08: collision::kLaraMask,
// OU-PLY-021), per unit, and the totals: OU_LARA_SOLID_SURVEY=1 (or a unit name: that unit, every shape and where it is).
TEST(ProgressionReal, LaraSolidSurvey) {
    const char* only = std::getenv("OU_LARA_SOLID_SURVEY");
    if (!gameDir() || !only) GTEST_SKIP();
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    std::set<int32_t> seen;
    size_t meets = 0, passes = 0, partly = 0;
    for (const auto& unit : unitNames(bf)) {
        if (std::string_view(only) != "1" && unit != only) continue;
        std::unique_ptr<game::World> w;
        try {
            w = std::make_unique<game::World>(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), unit, anims);
        } catch (const std::exception&) { continue; }
        w->script().setBigfile(&bf);
        w->onCinematic = [](const std::string&, bool) {};
        w->tick({});
        std::map<int32_t, std::pair<int, int>> solid; // uid -> object shapes Lara meets, shapes she passes
        for (const auto& d : w->collision().dynamics) {
            uint8_t m = 0;
            for (const auto& f : d.shape->faces) m |= f.mask;
            if (!(m & physics::kObjectMask)) continue;
            const bool hers = m & collision::kPlayerRayObjectMask;
            (hers ? solid[d.id].first : solid[d.id].second)++;
            if (std::string_view(only) != "1")
                std::printf("shape %d %s at %.0f %.0f %.0f mask 0x%02x %s\n", d.id, w->script().find(d.id) ? w->script().find(d.id)->name.c_str() : "?",
                            d.transform[3].x, d.transform[3].y, d.transform[3].z, m, hers ? "meets" : "passes");
        }
        for (const auto& [uid, s] : solid) {
            const auto* o = w->script().find(uid);
            if (!o || o->unit != unit || !seen.insert(uid).second) continue;
            (s.second == 0 ? meets : s.first == 0 ? passes : partly)++;
            if (s.second) std::printf("%s %s %d %s\n", s.first ? "partly" : "passes", unit.c_str(), uid, o->name.c_str());
        }
        if (std::string_view(only) != "1")
            for (const auto& o : w->script().objects()) {
                const auto bytes = o.unit == unit ? bf.read("pc-w\\" + o.name + ".drm") : std::nullopt;
                if (!bytes) continue;
                physics::ObjectPhysics p;
                try { p = physics::loadObjectPhysics(cdc::parseDrm(std::vector<uint8_t>(*bytes))); } catch (const std::exception&) { continue; }
                int segs = 0;
                for (int seg = 0; seg < int(p.segments.size()); ++seg) segs += physics::solidShape(p, seg) != nullptr;
                std::printf("object %d %s oflags 0x%08x solid segments %d at %.0f %.0f %.0f\n", o.uid, o.name.c_str(), p.oflags, segs, o.pos.x, o.pos.y, o.pos.z);
                for (const auto& pr : p.prims)
                    std::printf("  prim seg %d kind %d head %02x %02x %02x %02x pos %.0f %.0f %.0f size %.0f %.0f %.0f r %.0f\n", pr.segment, int(pr.kind),
                                pr.head[0], pr.head[1], pr.head[2], pr.head[3], pr.pos.x, pr.pos.y, pr.pos.z, pr.size.x, pr.size.y, pr.size.z, pr.radius);
            }
    }
    std::printf("solid objects: %zu Lara meets, %zu she passes through, %zu partly\n", meets, passes, partly);
}

// Research: every object's rigid-body joint record (limit, motor) and mass: OU_RB_MOTORS=1 (or a name substring).
TEST(ProgressionReal, RigidBodyMotors) {
    const char* only = std::getenv("OU_RB_MOTORS");
    if (!gameDir() || !only) GTEST_SKIP();
    const cdc::BigfileSet bf(gameDir());
    const auto list = bf.read("\\tr8\\pc-w\\objectlist.txt");
    ASSERT_TRUE(list);
    for (const auto& [id, name] : formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()})) {
        if (std::string_view(only) != "1" && name.find(only) == std::string::npos) continue;
        const auto bytes = bf.read("pc-w\\" + name + ".drm");
        if (!bytes) continue;
        physics::ObjectPhysics p;
        try { p = physics::loadObjectPhysics(cdc::parseDrm(std::vector<uint8_t>(*bytes))); } catch (const std::exception&) { continue; }
        if (p.physClass != physics::kClassRigidBody || !p.jointLimit) continue;
        std::printf("%-40s mass %7.1f limit %g..%g on %d motor %g bound %g on %d\n", name.c_str(), physics::massProps(p).mass, p.jointLimit->lo,
                    p.jointLimit->hi, p.jointLimitOn, p.jointMotor.speed, p.jointMotor.bound, p.jointMotor.on);
    }
}

// Uber object data of one intro (sections, states, transitions, commands, events, joints): OU_UBER_DUMP="unit:uid".
// Research aid (the kraken platform's chain links, docs/PROGRESSION.md).
TEST(ProgressionReal, DumpUber) {
    const char* spec = std::getenv("OU_UBER_DUMP");
    if (!gameDir() || !spec) GTEST_SKIP() << "OU_GAME_DIR and OU_UBER_DUMP not set";
    const cdc::BigfileSet bf(gameDir());
    const std::string s(spec);
    const std::string unit = s.substr(0, s.find(':'));
    const int32_t uid = std::atoi(s.substr(s.find(':') + 1).c_str());
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), unit, game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 5; ++i) w.tick({});
    const auto* o = w.script().find(uid);
    ASSERT_TRUE(o);
    const auto drm = cdc::parseDrm(*bf.read("pc-w\\" + o->name + ".drm"));
    const auto data = formats::loadUberObject(drm);
    ASSERT_TRUE(data);
    std::printf("object %d %s at (%.0f %.0f %.0f) class %u\n", uid, o->name.c_str(), o->pos.x, o->pos.y, o->pos.z, data->objectClass);
    for (size_t i = 0; i < data->sections.size(); ++i) {
        const auto& sec = data->sections[i];
        std::printf(" section %zu model %u default %u health %.0f damage %d states %zu\n", i, sec.model, sec.defaultState, sec.health,
                    int(sec.takesDamage), sec.stateOut.size());
        for (size_t st = 0; st < sec.stateActions.size(); ++st)
            for (const auto& a : sec.stateActions[st])
                std::printf("   state %zu action %u value %u joint %d param %d\n", st, a.type, a.value, a.joint, a.param);
        for (size_t t = 0; t < sec.transitions.size(); ++t) {
            const auto& tr = sec.transitions[t];
            std::printf("   t%zu %u -> %u trigger %u param %u (%g) joint %d range %d anim %d flags %x", t, tr.from, tr.to, tr.trigger, tr.param,
                        std::bit_cast<float>(tr.param), tr.joint, tr.range, tr.anim, tr.flags);
            for (const auto& c : tr.conditions) std::printf(" [sec %d kind %u value %u]", c.section, c.kind, c.value);
            std::printf("\n");
        }
    }
    for (size_t i = 0; i < data->commands.size(); ++i) {
        std::printf(" command %zu id %u:", i, data->commands[i].id);
        for (const auto& t : data->commands[i].targets) std::printf(" (sec %d type %u payload %u)", t.section, t.type, t.payload);
        std::printf("\n");
    }
    for (size_t i = 0; i < data->events.size(); ++i) {
        const auto& e = data->events[i];
        std::printf(" event %zu: section %d kind %u value %u once %d\n", i, e.section, e.kind, e.value, int(e.once));
    }
    for (size_t i = 0; i < data->joints.size(); ++i) {
        const auto& j = data->joints[i];
        std::printf(" joint %zu type %u bodies %d %d marker %u/%u limits %g %g motor %g %g flags %x\n", i, j.type, j.bodyA, j.bodyB, j.model,
                    j.marker, j.lo, j.hi, j.speed, j.force, j.flags);
    }
    for (size_t i = 0; i < data->params.size(); ++i)
        std::printf(" param %zu kind %u a %g b %g flag %d\n", i, data->params[i].kind, data->params[i].a, data->params[i].b, int(data->params[i].flag));
    if (const auto* st = w.uberState(uid)) {
        std::printf(" states now:");
        for (const uint32_t v : *st) std::printf(" %u", v);
        std::printf("\n");
    }
    for (const auto& d : w.collision().dynamics)
        if (d.id == uid) std::printf(" collider %d\n", d.id);
}

// l1_kraken_room, the kill (docs/PROGRESSION.md "Kraken"): switch 30 raises the sun-sphere platform 27 (section 0: state
// 1 -> 2 over its raise clip); that arms its chain sections 2 / 3 (1 -> 0) and lowers the two weak links 61 / 62
// (ms_ani_sunsphere_chain_shootable, riding the platform's markers 21 / 20) from the ceiling to the ends of the switch
// ledge. They are no lock targets: Lara must aim by hand. A pistol hit on a link runs its graph (damage stimulus), its
// script sends the platform command 5 / 6 (section 2 / 3: 0 -> 2, the chain goes), the first shifts the platform
// (section 0: 2 -> 4 or 5), the second drops it (-> 3); the platform script counts the two events and starts the
// kraken's death.
TEST(ProgressionReal, KrakenChainLinksByManualAim) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l1_kraken_room", anims);
    w.script().setBigfile(&bf);
    std::vector<std::string> cinematics;
    w.onCinematic = [&](const std::string& n, bool) { cinematics.push_back(n); };
    for (int i = 0; i < 60; ++i) w.tick({});
    const auto centre = [&](int32_t uid) -> std::optional<vec3> {
        for (const auto& d : w.shotOnlyShapes()) {
            if (d.id != uid) continue;
            vec3 lo(1e9f), hi(-1e9f);
            for (const vec3 v : d.shape->vertices) lo = glm::min(lo, vec3(d.transform * glm::vec4(v, 1))), hi = glm::max(hi, vec3(d.transform * glm::vec4(v, 1)));
            return (lo + hi) * 0.5f;
        }
        return std::nullopt;
    };
    ASSERT_TRUE(centre(61) && centre(62)) << "the links take shots";
    EXPECT_TRUE(std::ranges::none_of(w.collision().dynamics, [](const auto& d) { return d.id == 61 || d.id == 62; })) << "and only shots";
    EXPECT_EQ(w.script().anchor(61), (std::pair<int32_t, int32_t>{27, 21}));
    EXPECT_EQ(w.script().anchor(62), (std::pair<int32_t, int32_t>{27, 20}));
    const float high = centre(61)->z;
    const auto state = [&](size_t section) { return (*w.uberState(27))[section]; };
    EXPECT_EQ(state(2), 1u);
    const auto* sw = w.script().find(30);
    ASSERT_TRUE(sw);
    // 30 starts locked (vt 61 -> modifiable 7 (2)); the gear switches 55 / 57 free it (vt 62 + vt 63 -> 7 (1), OU-PZL-009)
    w.script().call(30, 62);
    w.script().call(30, 63);
    for (int i = 0; i < 30; ++i) w.tick({});
    place(w, sw->pos, 0);
    game::Actions use;
    use.interact = true;
    for (int i = 0; i < 10; ++i) w.tick(use);
    for (int i = 0; i < 3000 && state(0) != 2; ++i) w.tick({});
    ASSERT_EQ(state(0), 2u) << "raised";
    for (int i = 0; i < 30; ++i) w.tick({});
    for (int i = 0; i < 1800 && (w.splineCameraActive() || w.player().state().state != game::State::Idle); ++i) w.tick({}); // the reveal ends
    ASSERT_FALSE(w.splineCameraActive());
    EXPECT_EQ(state(2), 0u) << "chains armed";
    EXPECT_EQ(state(3), 0u);
    EXPECT_LT(centre(61)->z, high - 2500) << "the links came down with the chains";
    // The switch's origin lies in the wall behind the ledge (the gate fixture stood her there): she stands on the ledge
    // in front of it.
    {
        const vec3 beside = sw->pos + vec3(0, 300, 300);
        const auto floor = w.collision().raycast(beside, {0, 0, -1}, 3000, 0x0F);
        ASSERT_TRUE(floor);
        place(w, beside - vec3(0, 0, floor->t), 0);
        for (int i = 0; i < 60; ++i) w.tick({});
        ASSERT_EQ(w.player().state().state, game::State::Idle);
    }
    // the target lock finds nothing to lock: the links are no targets
    game::Actions lock;
    lock.aim = lock.fire = true;
    for (int i = 0; i < 120; ++i) w.tick(lock);
    EXPECT_EQ(w.combat().target, nullptr);
    EXPECT_EQ(state(0), 2u);
    for (int i = 0; i < 10; ++i) w.tick({});
    // manual aim
    game::Actions press;
    press.manualAim = true;
    w.tick(press);
    ASSERT_TRUE(w.combat().manualAim);
    const auto look = [&](vec3 at) {
        const auto& c = w.camera();
        const vec3 now = glm::normalize(c.target - c.position), want = glm::normalize(at - c.position);
        float dyaw = std::atan2(want.y, want.x) - std::atan2(now.y, now.x);
        while (dyaw > glm::pi<float>()) dyaw -= 2 * glm::pi<float>();
        while (dyaw < -glm::pi<float>()) dyaw += 2 * glm::pi<float>();
        return glm::vec2(std::clamp(dyaw * 20.0f, -2.5f, 2.5f), std::clamp((std::asin(want.z) - std::asin(now.z)) * 20.0f, -2.5f, 2.5f));
    };
    // She walks along the ledge (world +X / -X by the camera-relative stick) until nothing stands between her and the link.
    const auto walkToSee = [&](int32_t uid, float sign) {
        for (int i = 0; i < 600 && w.player().state().pos.y < sw->pos.y + 700; ++i) { // out from the wall, past the pillars
            game::Actions in;
            const float yaw = w.camera().yaw;
            in.move = {-std::cos(yaw), std::sin(yaw)};
            w.tick(in);
        }
        for (int i = 0; i < 1200; ++i) {
            const vec3 chest = w.player().state().pos + vec3(0, 0, 400), to = *centre(uid) - chest;
            if (!w.collision().raycast(chest, glm::normalize(to), glm::length(to) - 150, 0x0F) && glm::length(glm::vec2(to)) < 1200) break;
            game::Actions in;
            const float yaw = w.camera().yaw;
            in.move = glm::vec2(std::sin(yaw), std::cos(yaw)) * sign;
            w.tick(in);
        }
        for (int i = 0; i < 20; ++i) w.tick({});
    };
    const auto shoot = [&](int32_t uid, auto done) {
        walkToSee(uid, uid == 61 ? 1.0f : -1.0f);
        if (!w.combat().manualAim) w.tick(press), w.tick({}); // a reveal camera ended the aim view: again
        ASSERT_TRUE(w.combat().manualAim);
        for (int i = 0; i < 240; ++i) { // steer the reticle onto the link
            game::Actions in;
            in.look = look(*centre(uid));
            w.tick(in);
        }
        EXPECT_LT(glm::distance(w.manualAimPoint(), *centre(uid)), 200.0f) << "the reticle covers link " << uid;
        for (int i = 0; i < 600 && !done(); ++i) {
            game::Actions in;
            in.look = look(*centre(uid));
            in.fire = true;
            w.tick(in);
            for (const auto& shot : w.combat().shots) EXPECT_LT(glm::distance(shot.to, *centre(uid)), 250.0f) << "every shot goes where the reticle is";
        }
        EXPECT_TRUE(w.combat().manualAim);
    };
    shoot(61, [&] { return state(2) == 2; });
    ASSERT_EQ(state(2), 2u) << "link 61 shot: its chain section went";
    EXPECT_EQ(w.combat().weapon, game::Weapon::Pistols);
    for (int i = 0; i < 600 && (state(0) == 2 || state(0) == 0xFFFFFFFFu); ++i) w.tick({});
    EXPECT_EQ(state(0), 4u) << "the platform shifted";
    for (int i = 0; i < 1800 && w.splineCameraActive(); ++i) w.tick({}); // the reveal of the shifting platform
    EXPECT_EQ(state(3), 0u);
    EXPECT_TRUE(w.script().find(61)->dead);
    shoot(62, [&] { return state(3) == 2; });
    ASSERT_EQ(state(3), 2u);
    for (int i = 0; i < 1200 && state(0) != 3; ++i) w.tick({});
    EXPECT_EQ(state(0), 3u) << "the platform dropped";
    for (int i = 0; i < 600; ++i) w.tick({});
    for (const auto& [key, n] : w.script().failures()) {
        EXPECT_NE(key.first, 27) << key.second;
        EXPECT_NE(key.first, 61) << key.second;
        EXPECT_NE(key.first, 62) << key.second;
    }
    EXPECT_TRUE(std::ranges::find(cinematics, "049_med_kraken_death") != cinematics.end()) << "the platform's script starts the kraken's death";
}

// Situational adrenaline on its real script (docs/formats/SCRIPTS.md "Time scale"): l1_kraken_room plane 37 plays reveal
// 53, then starts adrenaline_tracker 51 (script 3533, base 3583): gamebase 24 (0.4, 0 s) and 23 (0.0148 / 0.4, 0 s) —
// the global scale 0.4 and the world scale 0.037, so the tentacle's world runs at 0.0148 and Lara at 0.4. The tracker's
// fail clock (+180, alarm = member +176 = 0.15 s of scaled script time, about 10 s real) ends it: gamebase 2 (1), 1 (1).
TEST(ProgressionReal, KrakenTentacleSlowMotionByItsScript) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l1_kraken_room", anims);
    w.script().setBigfile(&bf);
    w.tick({});
    const auto* t = w.script().find(37);
    ASSERT_TRUE(t && t->kind == script::Kind::Plane);
    const glm::mat4 rot = glm::rotate(glm::mat4(1), t->rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), t->rot.y, {0, 1, 0}) *
                          glm::rotate(glm::mat4(1), t->rot.z, {0, 0, 1});
    const vec3 n = glm::normalize(vec3(rot * glm::vec4(0, 1, 0, 0)));
    const vec3 base = t->pos - vec3(0, 0, script::kTestPointHeight);
    game::PlayerState s = w.player().state();
    // She crosses the plane toward its local +Y (up through the platform's top, as when she pulls up onto it); the first
    // step is taken twice: the room's opening cinematic moves her after the first tick.
    for (const vec3 p : {base - n * 300.0f, base - n * 300.0f, base + n * 300.0f}) {
        s.pos = p;
        w.restore(s, 0, 0);
        w.tick({});
    }
    EXPECT_FLOAT_EQ(w.combat().timeScale, 1);
    int start = -1, end = -1;
    for (int i = 0; i < 60 * 40 && end < 0; ++i) {
        w.tick({});
        const auto& c = w.combat();
        if (start < 0 && c.timeScale < 1) {
            start = i;
            EXPECT_FLOAT_EQ(c.timeScale, 0.4f) << "set at once: the tracker's ramp time (member +100) is 0";
            EXPECT_NEAR(c.worldScale, 0.0148f / 0.4f, 0.001f);
        } else if (start >= 0 && c.timeScale == 1 && c.worldScale == 1)
            end = i;
        else if (start >= 0) {
            EXPECT_FLOAT_EQ(c.timeScale, 0.4f);
            EXPECT_NEAR(c.worldScale, 0.037f, 0.001f);
        }
    }
    ASSERT_GE(start, 0) << "the tracker never slowed time";
    ASSERT_GE(end, 0) << "time never came back";
    // the fail clock: 0.15 s of script time at 0.4 x 0.037
    EXPECT_NEAR(float(end - start) / 60, 0.15f / 0.0148f, 1.0f);
    for (const auto& [key, count] : w.script().failures()) EXPECT_NE(key.first, 51) << key.second;
    std::printf("tentacle slow motion: from tick %d for %d ticks\n", start, end - start);
}

// An early shot at a kraken chain link (docs/PROGRESSION.md "Kraken kill"): before switch 30 the links hang at the
// ceiling over the ledge's ends. Their script (3608 vt 20 -> 3547 vt 54) is unconditional: a hit sends the platform its
// command and kills the link (the command does nothing while the chain section is in state 1), and switch 30's script
// puts the living links' graphs back in state 0 (modifiable 7) when it raises the platform.
TEST(ProgressionReal, KrakenLinkEarlyShot) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l1_kraken_room", anims);
    w.script().setBigfile(&bf);
    for (int i = 0; i < 60; ++i) w.tick({});
    const auto centre = [&](int32_t uid) -> std::optional<vec3> {
        for (const auto& d : w.shotOnlyShapes()) {
            if (d.id != uid) continue;
            vec3 lo(1e9f), hi(-1e9f);
            for (const vec3 v : d.shape->vertices) lo = glm::min(lo, vec3(d.transform * glm::vec4(v, 1))), hi = glm::max(hi, vec3(d.transform * glm::vec4(v, 1)));
            return (lo + hi) * 0.5f;
        }
        return std::nullopt;
    };
    ASSERT_TRUE(centre(61));
    const auto* sw = w.script().find(30);
    place(w, vec3(1100, sw->pos.y + 700, sw->pos.z), 0);
    for (int i = 0; i < 60; ++i) w.tick({});
    ASSERT_EQ(w.player().state().state, game::State::Idle);
    game::Actions press;
    press.manualAim = true;
    w.tick(press);
    ASSERT_TRUE(w.combat().manualAim);
    float nearest = 1e9f;
    for (int i = 0; i < 600 && !w.script().find(61)->dead; ++i) {
        const auto& c = w.camera();
        const vec3 now = glm::normalize(c.target - c.position), want = glm::normalize(*centre(61) - c.position);
        float dyaw = std::atan2(want.y, want.x) - std::atan2(now.y, now.x);
        while (dyaw > glm::pi<float>()) dyaw -= 2 * glm::pi<float>();
        while (dyaw < -glm::pi<float>()) dyaw += 2 * glm::pi<float>();
        game::Actions in;
        in.look = {std::clamp(dyaw * 20.0f, -2.5f, 2.5f), std::clamp((std::asin(want.z) - std::asin(now.z)) * 20.0f, -2.5f, 2.5f)};
        in.fire = i > 240;
        w.tick(in);
        nearest = std::min(nearest, glm::distance(w.manualAimPoint(), *centre(61)));
    }
    // From the ledge under it the reticle cannot be brought onto the link (3738 up, ~700 out): the pistols' shots end
    // short of it and nothing changes.
    EXPECT_GT(nearest, 1000.0f);
    EXPECT_FALSE(w.script().find(61)->dead);
    EXPECT_EQ((*w.uberState(27))[0], 1u);
    EXPECT_EQ((*w.uberState(27))[2], 1u);
    EXPECT_GE(w.combat().shotsFired, 10u);
    std::printf("early shot: link 61 %.0f above her, aim point came within %.0f, link dead %d, 27 sections %u %u %u, shots %u\n",
                centre(61)->z - w.player().state().pos.z, nearest, int(w.script().find(61)->dead), (*w.uberState(27))[0], (*w.uberState(27))[2],
                (*w.uberState(27))[3], w.combat().shotsFired);
}

// l1_ship_sinking_hall door 1167 (sh_ei_shiphall_door) rides the rolling hallway 1056 (its constructor anchors it on the
// hallway's marker: uberobjectbase 2 + instance 23). Volume 1176 in front of it opens it (vt 72 -> 1167 vt 54) like
// every ship door: its leaves' collision moves with the opening clip although it is a rider.
TEST(ProgressionReal, ShipSinkingHallDoorOpensOnItsHallway) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l1_ship_lower_hallway", game::loadLaraAnims(bf),
                  game::Spawn{{2842, 7541, 20}, glm::half_pi<float>()});
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    const auto collision = [&] {
        std::vector<glm::mat4> out;
        for (const auto& d : w.collision().dynamics)
            if (d.id == 1167) out.push_back(d.transform);
        return out;
    };
    for (int i = 0; i < 30; ++i) w.tick({});
    const auto closed = collision();
    ASSERT_FALSE(closed.empty());
    const auto* o = w.script().find(1167);
    ASSERT_TRUE(o);
    ASSERT_TRUE(w.script().anchor(1167)) << "a rider of hallway 1056";
    EXPECT_EQ(w.script().anchor(1167)->first, 1056);
    game::Actions back;
    back.move = {0, -1}; // the camera stands behind her (north): the stick back runs her south into volume 1176
    float most = 0;
    for (int i = 0; i < 400; ++i) {
        w.tick(i < 70 ? back : game::Actions{}); // she turns round on the spot first (ng_turn_center, 28 ticks), then runs
        const auto now = collision();
        for (size_t k = 0; k < now.size() && k < closed.size(); ++k) most = std::max(most, glm::length(vec3(now[k][3]) - vec3(closed[k][3])));
    }
    EXPECT_EQ(o->state, 2) << "open";
    EXPECT_GT(most, 100.0f) << "the leaves' collision moved with the opening clip";
}

// The carry states' clips come from the portable's request tables (tru.exe 0x75C790 PSCAF_ResolveIKTargetBone_PreEnter: chart property 213 looked up in portable
// data +0x1C, swimming +0x24; kind 1 = its animation pattern), not from the clip names: the sceptre weight inserts with
// hosted_insert_sceptor, the poles have a high insert, the pick-ups blend three clips by height (0x76CE90 Player_UpdateStowTargetHeightBlend_guess).
TEST(ProgressionReal, PortableStateClipsComeFromItsTables) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto wp = receptacleWorld(bf, "l4_ballcourt");
    auto& w = *wp;
    const auto clip = [&](const char* object, bool swim, uint16_t key) {
        const auto* d = w.portableDef(object);
        const auto* c = d ? d->stateClip(swim, key) : nullptr;
        return c ? c->clip : std::string();
    };
    EXPECT_EQ(clip("ca_pt_scepter_weight", false, 6), "hosted_insert_sceptor");
    EXPECT_EQ(clip("ca_pt_pole_a", false, 6), "hosted_insert");
    EXPECT_EQ(clip("ca_pt_pole_a", false, 7), "hosted_insert_high");
    EXPECT_EQ(clip("ca_pt_key_headdress", false, 7), "");
    EXPECT_EQ(clip("ca_pt_key_headdress", true, 6), "hosted_swim_insert");
    const auto* pole = w.portableDef("ca_pt_pole_a");
    ASSERT_TRUE(pole && pole->stateClip(false, 3));
    EXPECT_EQ(pole->stateClip(false, 3)->clip, "hosted_pickup");
    EXPECT_EQ(pole->stateClip(false, 3)->partners, (std::vector<std::string>{"hosted_pickup_mid", "hosted_pickup_high"}));
    EXPECT_EQ(pole->stateClip(false, 3)->blendType, 21);
}

// Isolated interactions. Place Lara on each ledge, then use the ordinary engagement and hosted clip.
// This exercises 19552's four flags, goo fall and 60 s clock without claiming the jumps or relic swing.
TEST(ProgressionReal, HelheimRunesTimeTheFallAndRestoreItsSoundAnchors) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto world = receptacleWorld(bf, "l7_helheim01", true);
    auto& w = *world;
    const auto shakes = bf.read("pc-w\\camerashakes.drm");
    ASSERT_TRUE(shakes);
    w.cameraShake.setLibrary(game::parseCameraShakes(*shakes));
    std::vector<std::tuple<int32_t, uint32_t, uint32_t, int32_t>> sounds;
    w.script().setSoundNative([&](int32_t uid, uint32_t member, cdc::Pointer, uint32_t fn, int32_t anchor) {
        if (uid == 8948 || uid == 8997) sounds.emplace_back(uid, member, fn, anchor);
        return true;
    });
    const auto state = [](const game::World& scene, int32_t uid) {
        const auto* states = scene.uberState(uid);
        return states && !states->empty() ? int((*states)[0]) : -2;
    };
    struct Rune { int32_t uid; vec3 ledge; float yaw; };
    const std::array<Rune, 4> runes{{
        {8996, {2360, -27882, 2400}, 180}, {8994, {-1589, -18327, 650}, 180},
        {8993, {3476, -12012, 650}, 180}, {8995, {-2198, -2232, 1900}, 0}
    }};
    game::Actions use;
    use.interact = true;
    for (const auto& rune : runes) {
        SCOPED_TRACE(rune.uid);
        EXPECT_EQ(state(w, 8998), 0);
        ASSERT_EQ(state(w, rune.uid), 1);
        place(w, rune.ledge, glm::radians(rune.yaw));
        runInput(w, 42);
        ASSERT_EQ(w.engaged().uid, rune.uid);
        w.tick(use);
        EXPECT_EQ(w.player().state().clip, "use:4129");
        runInput(w, 195);
        ASSERT_EQ(state(w, rune.uid), 0);
        ASSERT_FALSE(w.health().dead());
    }
    EXPECT_EQ(state(w, 8998), 1);
    EXPECT_TRUE(w.cameraShake.active());
    const auto upper = w.objectOrigin(9021), lower = w.objectOrigin(9022);
    ASSERT_TRUE(upper && lower);
    EXPECT_NEAR(upper->z, 3822.5f, 0.1f);
    EXPECT_NEAR(lower->z, 1519.2f, 0.1f);
    // 8948/14 plays the fall on entering sensor +16, stops it at +20. The fourth rune
    // explicitly stops both channels again, then plays its own cue at the upper marker.
    EXPECT_EQ(sounds, (decltype(sounds){{8948, 8, 3, 9021}, {8948, 12, 3, 9022},
                                        {8948, 8, 5, 0}, {8948, 12, 5, 0},
                                        {8948, 8, 5, 0}, {8948, 12, 5, 0}, {8997, 52, 3, 9021}}));
    sounds.clear();
    runInput(w, 180);
    EXPECT_FALSE(w.cameraShake.active());
    const auto snapshot = save::serialize(save::capture(w));
    auto loaded = receptacleWorld(bf, "l7_helheim01", true);
    ASSERT_NO_THROW(save::apply(save::parse(snapshot), *loaded));
    for (auto* a : {&w, loaded.get()}) {
        runInput(*a, 3300);
        EXPECT_EQ(state(*a, 8998), 1);
        for (const auto& rune : runes) EXPECT_EQ(state(*a, rune.uid), 0);
        runInput(*a, 180);
        EXPECT_EQ(state(*a, 8998), 0);
        for (const auto& rune : runes) EXPECT_EQ(state(*a, rune.uid), 1);
        EXPECT_FALSE(a->script().failures().contains({8997, "native marker fn 1"}));
    }
    EXPECT_EQ(sounds, (decltype(sounds){{8948, 8, 3, 9021}, {8948, 12, 3, 9022}}));
}

// The script births 5927 and supplies a waypointnode local. No path editing in the fixture.
TEST(ProgressionReal, XibalbaPlannerPointSurvivesLoad) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = receptacleWorld(bf, "l4_traprooms", true);
    w->script().call(5919, 66);
    runInput(*w, 2);
    const auto check = [&](game::World& scene) {
        EXPECT_FALSE(scene.script().failures().contains({5919, "native enemybase fn 24"}));
        const auto& actors = scene.enemies().all();
        auto spider = std::find_if(actors.begin(), actors.end(), [](const auto& e) { return e->uid() == 5927; });
        ASSERT_NE(spider, actors.end());
        const auto& st = (*spider)->state();
        ASSERT_TRUE(st.scriptedPoint);
        EXPECT_NEAR(st.scriptedPoint->pos.x, 1514.373f, 0.02f);
        EXPECT_NEAR(st.scriptedPoint->pos.y, -38437.672f, 0.02f);
        EXPECT_NEAR(st.scriptedPoint->pos.z, 6320.985f, 0.02f);
        EXPECT_EQ(st.patrolIndex, 0);
    };
    check(*w);
    auto loaded = receptacleWorld(bf, "l4_traprooms", true);
    ASSERT_NO_THROW(save::apply(save::parse(save::serialize(save::capture(*w))), *loaded));
    check(*loaded);
    // Isolate 5919's corpse placement while Jolt still owns the body. Damage is
    // fixture setup. The placement itself must come from vt68 and marker 6013.
    const auto& actors = loaded->enemies().all();
    auto spider = std::find_if(actors.begin(), actors.end(), [](const auto& e) { return e->uid() == 5927; });
    ASSERT_NE(spider, actors.end());
    const auto* actor = spider->get();
    ASSERT_TRUE(loaded->enemies().damage(5927, actor->state().health + 1.0f));
    for (int i = 0; i < 180 && !actor->state().ragdollPhase; ++i) runInput(*loaded, 1);
    ASSERT_EQ(actor->state().ragdollPhase, 2);
    ASSERT_TRUE(loaded->physics().ragdoll(5927));
    const vec3 marker{11604.041f, -32286.943f, -1124.713f};
    EXPECT_GT(glm::distance(actor->position(), marker), 5000.0f);
    loaded->script().call(5919, 68);
    runInput(*loaded, 2);
    EXPECT_LT(glm::distance(actor->position(), marker), 0.01f);
    EXPECT_NEAR(actor->state().yaw, -1.5707963f, 1e-5f);
    EXPECT_NEAR(actor->state().tilt.y, 0.001062f, 1e-5f);
    ASSERT_FALSE(actor->alive());
    const auto body = loaded->physics().ragdoll(5927);
    ASSERT_TRUE(body && !body->frames.empty());
    EXPECT_LT(glm::distance(vec3(body->frames.front()[3]), marker), 500.0f);
}

TEST(ProgressionReal, ValaskjalfFallingBridgeReleasesIndividualSlabs) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    // Stand in volume 7010 on the first pair of slabs. Its script progressively releases
    // the floor behind a runner; a single loose body would take the far landing with it.
    game::World w(game::UnitLoader([&](const std::string& n) { return game::loadUnitData(bf, n); }), "l5_valaskjalf", anims,
                  game::Spawn{{5368, -86600, -8180}, 0});
    w.script().setBigfile(&bf);
    w.tick({});
    const auto* bridge = w.script().find(6974);
    ASSERT_NE(bridge, nullptr);
    const vec3 top = bridge->pos + vec3(0, 0, 632);
    const auto supports = [&](float y) {
        return w.collision().raycast(top + vec3(0, y, 100), {0, 0, -1}, 120).has_value();
    };
    ASSERT_TRUE(supports(1145));
    ASSERT_TRUE(supports(1750));
    ASSERT_TRUE(supports(-2528));
    for (int i = 0; i < 160 && supports(1750); ++i) w.tick({});
    ASSERT_LT(w.script().find(6974)->offset.z, -20.0f);
    ASSERT_FALSE(supports(1750));
    ASSERT_TRUE(supports(-2528));
    const auto falling = save::serialize(save::capture(w));
    w.tick({});
    const auto motion = w.uberSectionBody(6974, 1);
    ASSERT_TRUE(motion);
    EXPECT_LT((*motion)[3].z, -20.0f);
    save::apply(save::parse(falling), w);
    w.tick({});
    const auto restored = w.uberSectionBody(6974, 1);
    ASSERT_TRUE(restored);
    EXPECT_NEAR((*restored)[3].z, (*motion)[3].z, 0.1f);
    EXPECT_FALSE(supports(1750));
    EXPECT_TRUE(supports(-2528));
    for (int i = 0; i < 240 && supports(-2528); ++i) w.tick({});
    EXPECT_FALSE(supports(-2528));
}

// The two banded stones ride opposite markers on a pair whose initial graph clip loops by itself.
// Its script has no modifiable or animated field. Both usable handholds must still travel.
TEST(ProgressionReal, ValaskjalfBandedCounterweightsTravel) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = receptacleWorld(bf, "l5_valaskjalf");
    const int left = w->markupIndex("@6953", 0), right = w->markupIndex("@6954", 0);
    ASSERT_GE(left, 0);
    ASSERT_GE(right, 0);
    const auto height = [&](int i) { return w->collision().markup.at(size_t(i)).points.at(0).z; };
    const float z0 = height(left), z1 = height(right);
    for (int i = 0; i < 600; ++i) {
        w->tick({});
        const float dl = height(left) - z0, dr = height(right) - z1;
        if ((dl > 1000 && dr < -1000) || (dl < -1000 && dr > 1000)) return;
    }
    FAIL() << "The banded handholds never exchanged height";
}

// The upper gear shafts rotate on their powered hinge. The later jammed set has the same
// motor, but its startup script locks the joint until the gear sends vt 54.
TEST(ProgressionReal, ValaskjalfGearShaftsRespectTheJam) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = receptacleWorld(bf, "l5_valaskjalf");
    const int first = w->markupIndex("@6983", 0), jammed = w->markupIndex("@6984", 0);
    ASSERT_GE(first, 0);
    ASSERT_GE(jammed, 0);
    const auto bar = [&](int i) { return w->collision().markup.at(size_t(i)).points.at(0); };
    const vec3 a = bar(first), b = bar(jammed);
    runInput(*w, 120);
    EXPECT_GT(glm::distance(bar(first), a), 300.0f);
    EXPECT_LT(glm::distance(bar(jammed), b), 1.0f);
    w->script().call(6984, 54);
    runInput(*w, 120);
    EXPECT_GT(glm::distance(bar(jammed), b), 300.0f);
}

// Angle watch 45..180 on the powered hinge. The block physically arrests it: merely waiting,
// reloading, or taking hold of the block must not start the shafts or the hammer.
TEST(ProgressionReal, ValaskjalfPullBlockFreesTheGear) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = receptacleWorld(bf, "l5_valaskjalf");
    ASSERT_TRUE(w->objectOrigin(6973));
    const vec3 start = *w->objectOrigin(6973);
    place(*w, start - vec3(0, 710, 0), glm::half_pi<float>());
    runInput(*w, 180);
    const auto checkJam = [&] {
        const auto* gear = w->rigidJoint(6985, 0, 1);
        const auto* bars = w->rigidJoint(6984, 0, 1);
        ASSERT_NE(gear, nullptr);
        ASSERT_NE(bars, nullptr);
        EXPECT_TRUE(gear->motor);
        EXPECT_LT(std::abs(glm::degrees(gear->x)), 45.0f);
        EXPECT_TRUE(bars->limited);
        EXPECT_LT(glm::distance(*w->objectOrigin(6973), start), 10.0f);
    };
    checkJam();
    const auto locked = save::serialize(save::capture(*w));
    save::apply(save::parse(locked), *w);
    runInput(*w, 180);
    checkJam();
    game::Actions pull;
    pull.interact = true;
    runInput(*w, 70, pull);
    ASSERT_EQ(w->player().state().state, game::State::Block);
    checkJam();
    pull.move = {0, -1};
    runInput(*w, 240, pull);
    runInput(*w, 120);
    EXPECT_LT(w->objectOrigin(6973)->y, start.y - 1000);
    const auto checkFree = [&] {
        const auto* gear = w->rigidJoint(6985, 0, 1);
        const auto* bars = w->rigidJoint(6984, 0, 1);
        ASSERT_NE(gear, nullptr);
        ASSERT_NE(bars, nullptr);
        EXPECT_GT(glm::degrees(gear->x), 45.0f);
        EXPECT_FALSE(bars->limited);
        EXPECT_GT(glm::degrees(bars->x), 15.0f);
        for (int uid : {6943, 6944}) {
            const auto* chain = w->uberState(uid);
            ASSERT_TRUE(chain && !chain->empty());
            EXPECT_EQ((*chain)[0], 1u);
        }
    };
    checkFree();
    const auto free = save::serialize(save::capture(*w));
    save::apply(save::parse(free), *w);
    runInput(*w, 30);
    checkFree();
}

// Independent script fixture. Here the point is a member of the caller, while
// the recipients are separate intros. The two commands use different records.
TEST(ProgressionReal, ValaskjalfDispatchersOwnTheWaypointReferences) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = receptacleWorld(bf, "l5_valaskjalf", true);
    for (const auto uid : {7085, 7086, 7096, 7110}) w->script().birth(uid);
    runInput(*w, 2);
    w->script().call(7080, 65);
    w->script().call(7110, 72);
    runInput(*w, 1);
    const auto& actors = w->enemies().all();
    for (const int32_t uid : {7085, 7086, 7096}) {
        SCOPED_TRACE(uid);
        const auto it = std::find_if(actors.begin(), actors.end(), [&](const auto& e) { return e->uid() == uid; });
        ASSERT_NE(it, actors.end());
        const auto& point = (*it)->state().scriptedPoint;
        ASSERT_TRUE(point);
        const vec3 expected = uid == 7096 ? vec3{4817.781f, -67585.828f, -10456.085f}   // 7080 +108, node 14
                                           : vec3{-10749.978f, -75429.492f, -11368.318f}; // 7110 +36, node 21
        EXPECT_LT(glm::distance(point->pos, expected), 0.02f);
    }
}

// Trigger 3643 calls dispatcher 2570. A missing disturbance native used to abort
// before either of the waypoints and the subsequent sound request could run.
TEST(ProgressionReal, JunglehubDisturbanceContinuesIntoBothPlannerPoints) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = receptacleWorld(bf, "l2_junglehub", true);
    w->script().call(2570, 62);
    runInput(*w, 2);
    int played = 0;
    w->script().setSoundNative([&](int32_t uid, uint32_t member, cdc::Pointer, uint32_t fn, int32_t) {
        if (uid == 2570 && member == 192 && fn == 4) ++played;
        return true;
    });
    w->script().call(3643, 72);
    runInput(*w, 1);
    EXPECT_FALSE(w->script().failures().contains({3643, "native enemybase fn 6"}));
    EXPECT_EQ(played, 1);
    const auto& actors = w->enemies().all();
    for (const int32_t uid : {2576, 2577}) {
        const auto it = std::find_if(actors.begin(), actors.end(), [&](const auto& e) { return e->uid() == uid; });
        ASSERT_NE(it, actors.end()) << uid;
        const auto& point = (*it)->state().scriptedPoint;
        ASSERT_TRUE(point) << uid;
        EXPECT_LT(glm::distance(point->pos, vec3{-10696.103f, 13087.250f, 3596.418f}), 0.02f) << uid;
    }
}

// The explicit unitref is returned by instance 27 to a local at +4 before
// enemybase 25 sees the waypointnode at +16. The caller also births the recipient.
TEST(ProgressionReal, BhogavatiPlannerPointUsesTheDispatchersUnit) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = receptacleWorld(bf, "l2_puzzleroom", true);
    w->script().call(2055, 62);
    runInput(*w, 1);
    EXPECT_FALSE(w->script().failures().contains({2055, "native enemybase fn 25"}));
    const auto& actors = w->enemies().all();
    const auto it = std::find_if(actors.begin(), actors.end(), [](const auto& e) { return e->uid() == 2052; });
    ASSERT_NE(it, actors.end());
    const auto& point = (*it)->state().scriptedPoint;
    ASSERT_TRUE(point);
    EXPECT_LT(glm::distance(point->pos, vec3{-17794.873f, 42793.926f, -868.979f}), 0.02f);
    EXPECT_EQ((*it)->state().patrolIndex, 0);
}

// The two templeside actors are deliberately left at one HP. Using Lara's health
// for another instance kills them outright before the 0.1 s wait even elapses.
// Script fixtures. The entry-room and final-chamber dispatchers are called
// directly to isolate their timers, integer queries and death behavior.
TEST(ProgressionReal, ValaskjalfFallWaitsForTheScriptedDeath) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = receptacleWorld(bf, "l5_valaskjalf_entry");
    ASSERT_FALSE(w->health().dead());
    w->script().call(7232, 73); // state 1: fade 20, wait 30 frames, health.5
    runInput(*w, 50);
    EXPECT_FALSE(w->health().dead());
    runInput(*w, 20);
    ASSERT_TRUE(w->health().scriptDeath());
    EXPECT_EQ(w->player().state().state, game::State::Dead);
    EXPECT_FALSE(w->player().state().clip.starts_with("death_"));
    runInput(*w, 80);
    EXPECT_EQ(w->combat().ragdollPhase, 0);
    EXPECT_GT(w->combat().deathTime, 1.0f);
}

TEST(ProgressionReal, YggdrasilMonitorTestsADecreaseInIntegerHealthPercent) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = receptacleWorld(bf, "l7_yggdrasil_end");
    ASSERT_EQ(w->health().max(), 1000);
    w->setHealth(997.75f);
    w->script().call(8235, 63, {1}); // monitor the first linked pair
    runInput(*w, 5);
    const auto* o = w->script().find(8235);
    ASSERT_TRUE(o && o->script);
    ASSERT_EQ(o->script->fields.at(12), 99u);
    w->setHealth(990.25f);
    runInput(*w, 5);
    EXPECT_FALSE(w->health().dead());
    w->setHealth(989.75f);
    runInput(*w, 5);
    EXPECT_TRUE(w->health().dead()); // health.1 with 12345 after the scripted comparison
}

TEST(ProgressionReal, TempleAmbushReadsActorHealthAndPairsRivals) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = receptacleWorld(bf, "l4_temple", true);
    w->script().call(5287, 54); // entry plane → 5261 vt62
    runInput(*w, 3);
    for (const int uid : {5255, 5256, 5263, 5266, 5267}) ASSERT_NE(w->enemies().find(uid), nullptr) << uid;
    for (const int uid : {5255, 5263}) EXPECT_FLOAT_EQ(w->enemies().find(uid)->health(), 1) << uid;
    EXPECT_EQ(w->enemies().find(5256)->state().preferredTarget, 0);
    runInput(*w, 9);
    const auto check = [&] {
        const auto* a = w->enemies().find(5256);
        const auto* b = w->enemies().find(5263);
        ASSERT_TRUE(a && b);
        EXPECT_EQ(a->state().preferredTarget, 5263);
        EXPECT_EQ(b->state().preferredTarget, 5256);
        EXPECT_TRUE(a->state().targetScore == 1 || a->state().targetScore == 100);
        EXPECT_FLOAT_EQ(a->state().targetScore + b->state().targetScore, 101);
    };
    check();
    EXPECT_FALSE(w->script().failures().contains({5261, "native enemybase fn 20"}));
    save::apply(save::parse(save::serialize(save::capture(*w))), *w);
    check();
    w->script().call(5289, 72); // upper approach → 5261 vt63
    runInput(*w, 12);
    const auto* rival = w->enemies().find(5258);
    const auto* poacher = w->enemies().find(5265);
    ASSERT_TRUE(rival && poacher);
    EXPECT_EQ(rival->state().preferredTarget, 5265);
    EXPECT_FLOAT_EQ(rival->state().targetScore, 100);
    EXPECT_FLOAT_EQ(poacher->health(), 1);
}

TEST(ProgressionReal, PoolBarkResolvesDtpAndOwner) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto w = receptacleWorld(bf, "l4_pool", true);
    const auto drm = cdc::parseDrm(*bf.read("pc-w\\l4_pool.drm"));
    w->script().call(5636, 64); // the encounter manager births 5645
    runInput(*w, 3);
    ASSERT_TRUE(w->script().find(5645));
    int starts = 0;
    w->script().setSoundNative([&](int32_t uid, uint32_t member, cdc::Pointer at, uint32_t fn, int32_t anchor) {
        if (uid == 5645 && member == 16 && at.section < drm.sections.size()) {
            EXPECT_EQ(drm.sections[at.section].type, cdc::SectionType::DtpData);
            EXPECT_EQ(drm.sections[at.section].id, 14171u);
            EXPECT_EQ(at.offset, 0u);
            EXPECT_EQ(fn, 1u);
            EXPECT_EQ(anchor, uid);
            ++starts;
        }
        return true;
    });
    w->script().setSoundBusy([&](int32_t uid, uint32_t member) { return uid == 5645 && member == 16 && starts > 0; });
    w->script().call(5645, 69);
    runInput(*w, 1);
    EXPECT_EQ(starts, 1);
    w->script().call(5645, 69);
    runInput(*w, 1);
    EXPECT_EQ(starts, 1);
    EXPECT_FALSE(w->script().failures().contains({5645, "native enemybase fn 19"}));
}

// Dispatcher 5919 receives these messages from the cinematic and seal. Supply only those
// boundary events, then exercise its authored calls to all eight link records and a reload.
TEST(ProgressionReal, XibalbaJumpLinksFollowTheSealAcrossLoad) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto here = "l4_traprooms";
    auto w = receptacleWorld(bf, here, true);
    const auto* dispatcher = w->script().find(5919);
    ASSERT_TRUE(dispatcher && dispatcher->script);
    const auto cinematic = dispatcher->script->fields.at(36), seal = dispatcher->script->fields.at(256);
    w->script().sendMessage(cinematic, 0, "cinematic_ended");
    runInput(*w, 2);
    const auto check = [&](game::World& scene, bool disabled) {
        const auto& links = scene.enemies().disabledLinks();
        EXPECT_FALSE(links.contains({here, 10}));
        for (uint32_t i = 11; i <= 18; ++i) EXPECT_EQ(links.contains({here, i}), disabled) << i;
        EXPECT_FALSE(scene.script().failures().contains({5919, "native jumphelper fn 1"}));
    };
    check(*w, true);
    auto loaded = receptacleWorld(bf, here, true);
    ASSERT_NO_THROW(save::apply(save::parse(save::serialize(save::capture(*w))), *loaded));
    check(*loaded, true);
    for (auto* a : {w.get(), loaded.get()}) {
        a->script().sendMessage(seal, 0, "seal_rise");
        runInput(*a, 2);
        check(*a, false);
    }
}
