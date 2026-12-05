#include "game/EventGraph.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <optional>
#include <set>
#include <stdexcept>

#include <glm/gtc/matrix_transform.hpp>

#include "game/Game.hpp"
#include "script/Script.hpp"

namespace ou::game::graph {
namespace {

using nlohmann::json;

std::vector<std::string> stateNames() {
    std::vector<std::string> out;
    for (int s = 0;; ++s) {
        const std::string_view n = stateName(State(s));
        if (n == "unknown") break;
        out.emplace_back(n);
    }
    return out;
}

std::vector<NodeSpec> buildSpecs() {
    using K = ParamKind;
    const ParamSpec uid{"uid", "Instance", K::Uid, 0, {}, "intro unique id"};
    const auto volume = [&](const char* help) { ParamSpec p = uid; p.label = "Trigger", p.help = help; return p; };
    std::vector<NodeSpec> s;
    const auto event = [&](const char* type, const char* label, const char* help, std::vector<ParamSpec> params) {
        s.push_back({type, label, help, Category::Event, false, false, {"out"}, {}, false, std::move(params)});
    };
    event("event.enter", "On Enter", "the trigger volume's Enter event (Lara or a tracked mover entered it)", {volume("trigger volume uid")});
    event("event.exit", "On Exit", "the trigger volume's Out event (what was inside left it)", {volume("trigger volume uid")});
    event("event.firstIn", "On First In", "the trigger volume's FirstIn event (the first entry)", {volume("trigger volume uid")});
    event("event.use", "On Use", "the switch's Use event (Lara used it)", {[&] { ParamSpec p = uid; p.label = "Switch", p.help = "switch uid"; return p; }()});
    event("event.tick", "On Tick", "every N ticks (60 ticks = 1 s) of the session", {{"every", "Every (ticks)", K::Int, 60, {}, ">= 1"}});
    event("event.levelStart", "On Level Start", "the first tick the graph's unit is loaded in a session", {});
    const auto condition = [&](const char* type, const char* label, const char* help, std::vector<ParamSpec> params) {
        s.push_back({type, label, help, Category::Condition, true, false, {"true", "false"}, {}, true, std::move(params)});
    };
    condition("cond.compare", "Compare", "value <op> number",
              {{"value", "Value", K::Choice, "lara.health", {"lara.health", "lara.x", "lara.y", "lara.z", "session.ticks", "counter", "object.state"}, ""},
               {"name", "Counter", K::Text, "", {}, "counter name (value = counter)"},
               {"uid", "Instance", K::Uid, 0, {}, "script object (value = object.state)"},
               {"op", "Op", K::Choice, "<", {"<", "<=", "==", "!=", ">=", ">"}, ""},
               {"number", "Number", K::Float, 0.0, {}, ""}});
    condition("cond.flag", "Flag", "a graph flag (Set Flag) is set", {{"name", "Flag", K::Text, "", {}, ""}});
    const auto states = stateNames();
    condition("cond.laraState", "Lara State", "Lara's player state is this one", {{"state", "State", K::Choice, states.front(), states, ""}});
    condition("cond.inside", "Inside", "Lara is inside the trigger volume this tick", {volume("trigger volume uid")});
    const auto gate = [&](const char* type, const char* label, const char* help, std::vector<std::string> in) {
        s.push_back({type, label, help, Category::Logic, true, false, {"true", "false"}, std::move(in), true, {}});
    };
    gate("logic.and", "And", "a and b (unlinked inputs are false)", {"a", "b"});
    gate("logic.or", "Or", "a or b (unlinked inputs are false)", {"a", "b"});
    gate("logic.not", "Not", "not a (an unlinked input is false)", {"a"});
    s.push_back({"logic.delay", "Delay", "continues N ticks later (60 ticks = 1 s)", Category::Logic, true, false, {"out"}, {}, false,
                 {{"ticks", "Ticks", K::Int, 60, {}, ">= 0"}}});
    s.push_back({"logic.sequence", "Sequence", "runs outputs 0, 1, 2, 3 in order", Category::Logic, true, false, {"0", "1", "2", "3"}, {}, false, {}});
    s.push_back({"logic.once", "Once", "lets the first flow through per session (reset opens it again)", Category::Logic, true, true, {"out"}, {}, false, {}});
    const auto action = [&](const char* type, const char* label, const char* help, std::vector<ParamSpec> params) {
        s.push_back({type, label, help, Category::Action, true, false, {"out"}, {}, false, std::move(params)});
    };
    action("action.call", "Call Script", "runs the instance script's vtable slot (script::Runtime::call, next tick)",
           {uid, {"vt", "Vtable slot", K::Int, 0, {}, ""}, {"args", "Arguments", K::Text, "", {}, "integers, comma separated"}});
    action("action.message", "Send Message", "posts a message on a messagechannel (script::Runtime::sendMessage, next tick)",
           {{"channel", "Channel", K::Text, "", {}, "channel name"}, {"id", "Id", K::Int, 0, {}, ""}, {"payload", "Payload", K::Text, "", {}, ""}});
    action("action.birth", "Birth", "introduces a dormant intro (instanceref Birth: created at the end of the tick)", {uid});
    action("action.hide", "Set Hidden", "the instance's draw flag", {uid, {"hidden", "Hidden", K::Bool, true, {}, ""}});
    action("action.sound", "Play Sound", "a 2D sound by generalbank DTP id", {{"dtp", "DTP id", K::Int, 0, {}, ""}});
    action("action.effect", "Start Effect", "an object's particle definition at an instance (0 = at Lara)",
           {{"object", "Object", K::Text, "", {}, "objectlist name"}, {"def", "Definition", K::Int, 0, {}, ""}, {"uid", "At", K::Uid, 0, {}, "0 = Lara"}});
    action("action.move", "Move Instance", "the script object displaced from its intro placement (its body transform)",
           {uid, {"offset", "Offset", K::Vec3, json::array({0.0, 0.0, 0.0}), {}, "world units"}});
    action("action.shake", "Camera Shake", "a camera shake by DTP id (World::cameraShake)",
           {{"id", "Shake id", K::Int, 0, {}, ""}, {"seconds", "Seconds", K::Float, 1.0, {}, ""}});
    action("action.print", "Print", "writes text to the log", {{"text", "Text", K::Text, "", {}, ""}});
    action("action.setFlag", "Set Flag", "sets a graph flag", {{"name", "Flag", K::Text, "", {}, ""}, {"value", "Value", K::Bool, true, {}, ""}});
    action("action.counter", "Add To Counter", "adds to a graph counter (starts at 0)", {{"name", "Counter", K::Text, "", {}, ""}, {"add", "Add", K::Float, 1.0, {}, ""}});
    action("action.laraClip", "Play Lara Clip", "Lara plays an animation of her library once (an edited or added clip too), then stands idle",
           {{"clip", "Clip", K::Text, "", {}, "animation name (Animation panel)"}, {"mirror", "Mirror", K::Bool, false, {}, ""}});
    return s;
}

bool typeOk(const ParamSpec& p, const json& v) {
    switch (p.kind) {
    case ParamKind::Int: case ParamKind::Uid: return v.is_number_integer();
    case ParamKind::Float: return v.is_number();
    case ParamKind::Bool: return v.is_boolean();
    case ParamKind::Text: return v.is_string();
    case ParamKind::Choice: return v.is_string() && std::ranges::find(p.choices, v.get<std::string>()) != p.choices.end();
    case ParamKind::Vec3: return v.is_array() && v.size() == 3 && std::ranges::all_of(v, [](const json& x) { return x.is_number(); });
    }
    return false;
}

std::vector<uint32_t> parseInts(const std::string& text) {
    std::vector<uint32_t> out;
    for (size_t a = 0; a < text.size();) {
        size_t b = text.find(',', a);
        if (b == std::string::npos) b = text.size();
        std::string_view t(text.data() + a, b - a);
        while (!t.empty() && t.front() == ' ') t.remove_prefix(1);
        while (!t.empty() && t.back() == ' ') t.remove_suffix(1);
        int64_t v = 0;
        if (!t.empty() && std::from_chars(t.data(), t.data() + t.size(), v).ec == std::errc()) out.push_back(uint32_t(v));
        a = b + 1;
    }
    return out;
}

} // namespace

const char* categoryName(Category c) {
    switch (c) {
    case Category::Event: return "Event";
    case Category::Condition: return "Condition";
    case Category::Logic: return "Logic";
    case Category::Action: return "Action";
    }
    return "?";
}

const std::vector<NodeSpec>& nodeSpecs() {
    static const std::vector<NodeSpec> specs = buildSpecs();
    return specs;
}

const NodeSpec* nodeSpec(std::string_view type) {
    for (const auto& s : nodeSpecs())
        if (s.type == type) return &s;
    return nullptr;
}

const Node* Graph::node(int id) const {
    for (const auto& n : nodes)
        if (n.id == id) return &n;
    return nullptr;
}

bool isExecOut(const Node& n, std::string_view pin) {
    const NodeSpec* s = nodeSpec(n.type);
    return s && std::ranges::find(s->execOut, pin) != s->execOut.end();
}
bool isExecIn(const Node& n, std::string_view pin) {
    const NodeSpec* s = nodeSpec(n.type);
    return s && ((s->execIn && pin == "in") || (s->resetIn && pin == "reset"));
}
bool isBoolOut(const Node& n, std::string_view pin) {
    const NodeSpec* s = nodeSpec(n.type);
    return s && s->boolOut && pin == "value";
}
bool isBoolIn(const Node& n, std::string_view pin) {
    const NodeSpec* s = nodeSpec(n.type);
    return s && std::ranges::find(s->boolIn, pin) != s->boolIn.end();
}

std::string checkLink(const Graph& g, const Link& l) {
    const Node* a = g.node(l.from.node);
    const Node* b = g.node(l.to.node);
    if (!a || !b) return "a link names a node that does not exist";
    if (a == b) return "a node cannot link to itself";
    if (std::ranges::find(g.links, l) != g.links.end()) return "already linked";
    if (isExecOut(*a, l.from.pin)) return isExecIn(*b, l.to.pin) ? "" : "an exec output links to an exec input (in / reset)";
    if (isBoolOut(*a, l.from.pin)) {
        if (!isBoolIn(*b, l.to.pin)) return "a bool output links to a bool input (a / b)";
        for (const auto& x : g.links)
            if (x.to == l.to) return "that bool input is linked already";
        return "";
    }
    return "no output pin '" + l.from.pin + "' on node " + std::to_string(a->id);
}

Node makeNode(int id, std::string_view type, glm::vec2 pos) {
    const NodeSpec* s = nodeSpec(type);
    if (!s) throw std::invalid_argument("unknown node type " + std::string(type));
    Node n;
    n.id = id, n.type = std::string(type), n.pos = pos;
    for (const auto& p : s->params) n.params[p.name] = p.def;
    return n;
}

Graph fromJson(const json& j) {
    std::vector<std::string> problems;
    Graph g;
    if (!j.is_object() || j.value("schema", "") != kSchema) throw std::runtime_error("not an event graph (\"schema\": \"ou-event-graph\")");
    if (!j.contains("version") || !j["version"].is_number_integer()) throw std::runtime_error("\"version\" missing");
    if (j["version"].get<int>() > kVersion) throw std::runtime_error("version " + std::to_string(j["version"].get<int>()) + " is newer than this build reads");
    g.unit = j.value("unit", "");
    if (g.unit.empty()) problems.push_back("\"unit\" missing");
    const json nodes = j.value("nodes", json::array()), links = j.value("links", json::array());
    if (!nodes.is_array() || !links.is_array()) throw std::runtime_error("\"nodes\" / \"links\" must be arrays");
    std::set<int> ids;
    for (size_t i = 0; i < nodes.size(); ++i) {
        const json& r = nodes[i];
        const std::string where = "node #" + std::to_string(i);
        if (!r.is_object() || !r.contains("id") || !r["id"].is_number_integer() || !r.contains("type") || !r["type"].is_string()) {
            problems.push_back(where + ": needs an integer \"id\" and a \"type\"");
            continue;
        }
        Node n;
        n.id = r["id"].get<int>(), n.type = r["type"].get<std::string>();
        const NodeSpec* s = nodeSpec(n.type);
        if (n.id <= 0 || !ids.insert(n.id).second) problems.push_back(where + ": id " + std::to_string(n.id) + " is not positive or not unique");
        if (!s) {
            problems.push_back(where + ": unknown type " + n.type);
            continue;
        }
        if (r.contains("pos")) {
            if (r["pos"].is_array() && r["pos"].size() == 2 && r["pos"][0].is_number() && r["pos"][1].is_number())
                n.pos = {r["pos"][0].get<float>(), r["pos"][1].get<float>()};
            else
                problems.push_back(where + ": pos must be [x, y]");
        }
        n.comment = r.value("comment", "");
        const json params = r.value("params", json::object());
        if (!params.is_object()) problems.push_back(where + ": params must be an object");
        for (const auto& p : s->params) {
            if (params.is_object() && params.contains(p.name)) {
                if (!typeOk(p, params[p.name])) problems.push_back(where + " (" + n.type + "): param " + p.name + " has the wrong type");
                n.params[p.name] = params[p.name];
            } else {
                n.params[p.name] = p.def;
            }
        }
        if (params.is_object())
            for (const auto& [k, v] : params.items())
                if (std::ranges::none_of(s->params, [&](const ParamSpec& p) { return p.name == k; }))
                    problems.push_back(where + " (" + n.type + "): unknown param " + k);
        g.nodes.push_back(std::move(n));
    }
    for (size_t i = 0; i < links.size(); ++i) {
        const json& r = links[i];
        const auto pin = [](const json& p) -> std::optional<Pin> {
            if (!p.is_array() || p.size() != 2 || !p[0].is_number_integer() || !p[1].is_string()) return std::nullopt;
            return Pin{p[0].get<int>(), p[1].get<std::string>()};
        };
        const auto from = r.is_object() && r.contains("from") ? pin(r["from"]) : std::nullopt;
        const auto to = r.is_object() && r.contains("to") ? pin(r["to"]) : std::nullopt;
        if (!from || !to) {
            problems.push_back("link #" + std::to_string(i) + ": needs \"from\" and \"to\" as [node, \"pin\"]");
            continue;
        }
        const Link l{*from, *to};
        if (const std::string why = checkLink(g, l); !why.empty()) problems.push_back("link #" + std::to_string(i) + ": " + why);
        else g.links.push_back(l);
    }
    if (!problems.empty()) {
        std::string all = "invalid event graph:";
        for (const auto& p : problems) all += "\n  " + p;
        throw std::runtime_error(all);
    }
    return g;
}

json toJson(const Graph& g) {
    json nodes = json::array(), links = json::array();
    for (const auto& n : g.nodes) {
        json r{{"id", n.id}, {"type", n.type}, {"pos", {n.pos.x, n.pos.y}}, {"params", n.params}};
        if (!n.comment.empty()) r["comment"] = n.comment;
        nodes.push_back(std::move(r));
    }
    for (const auto& l : g.links) links.push_back({{"from", {l.from.node, l.from.pin}}, {"to", {l.to.node, l.to.pin}}});
    return {{"schema", kSchema}, {"version", kVersion}, {"unit", g.unit}, {"nodes", std::move(nodes)}, {"links", std::move(links)}};
}

// ---- runtime -------------------------------------------------------------------------------------------------------

void GraphRuntime::setGraphs(std::vector<Graph> graphs) {
    graphs_ = std::move(graphs);
    compiled_.assign(graphs_.size(), {});
    for (size_t g = 0; g < graphs_.size(); ++g) {
        Compiled& c = compiled_[g];
        for (size_t i = 0; i < graphs_[g].nodes.size(); ++i) c.index[graphs_[g].nodes[i].id] = i;
        for (const auto& l : graphs_[g].links) {
            const Node* from = graphs_[g].node(l.from.node);
            if (from && isBoolOut(*from, l.from.pin)) c.boolIn[l.to] = l.from.node;
            else c.out[l.from].push_back(l.to);
        }
    }
    reset();
    world_ = nullptr;
}

void GraphRuntime::reset() {
    session_ = 0;
    flags_.clear(), counters_.clear(), once_.clear(), started_.clear(), pending_.clear(), fired_.clear();
}

uint64_t GraphRuntime::fired(const std::string& unit, int node) const {
    for (size_t g = 0; g < graphs_.size(); ++g)
        if (graphs_[g].unit == unit)
            if (const auto it = fired_.find({g, node}); it != fired_.end()) return it->second;
    return 0;
}

void GraphRuntime::note(size_t g, int node, std::string what) {
    trace_.push_back({session_, graphs_[g].unit, node, std::move(what)});
    while (trace_.size() > kTrace) trace_.pop_front();
}

void GraphRuntime::push(size_t g, const Pin& from, std::deque<Pin>& queue) const {
    if (const auto it = compiled_[g].out.find(from); it != compiled_[g].out.end())
        for (const Pin& to : it->second) queue.push_back(to);
}

void GraphRuntime::tick(World& w) {
    if (&w != world_ || w.ticks() != lastTick_ + 1) reset(); // a new session
    world_ = &w, lastTick_ = w.ticks();
    ++session_, steps_ = 0;
    if (graphs_.empty()) return;
    std::set<std::string> loaded;
    for (const auto& u : w.units()) loaded.insert(u.data.name);
    const auto& events = w.script().events();
    for (size_t g = 0; g < graphs_.size(); ++g) {
        const Graph& gr = graphs_[g];
        if (!loaded.contains(gr.unit)) {
            started_.erase(g);
            std::erase_if(pending_, [&](const Pending& p) { return p.graph == g; });
            continue;
        }
        std::deque<Pin> queue;
        const auto start = [&](const Node& n, std::string why) {
            ++fired_[{g, n.id}];
            note(g, n.id, std::move(why));
            push(g, {n.id, "out"}, queue);
        };
        // delays due now, in the order they were made
        for (auto it = pending_.begin(); it != pending_.end();)
            if (it->graph == g && it->at <= session_) push(g, it->from, queue), it = pending_.erase(it);
            else ++it;
        const bool first = started_.insert(g).second;
        for (const Node& n : gr.nodes) {
            if (n.type == "event.levelStart" && first) start(n, "level start");
            else if (n.type == "event.tick" && session_ % uint64_t(std::max<int64_t>(1, n.params["every"].get<int64_t>())) == 0) start(n, "tick");
        }
        for (const auto& e : events) {
            const char* type = e.kind == script::EventKind::Enter ? "event.enter" : e.kind == script::EventKind::Out ? "event.exit"
                             : e.kind == script::EventKind::FirstIn ? "event.firstIn" : e.kind == script::EventKind::Use ? "event.use" : nullptr;
            if (!type) continue;
            for (const Node& n : gr.nodes)
                if (n.type == type && n.params["uid"].get<int64_t>() == e.source) start(n, std::string(type + 6) + " " + std::to_string(e.source));
        }
        run(w, g, queue);
    }
}

void GraphRuntime::run(World& w, size_t g, std::deque<Pin>& queue) {
    const Graph& gr = graphs_[g];
    while (!queue.empty()) {
        if (++steps_ > kStepBudget) {
            note(g, queue.front().node, "failed: step budget exceeded (a loop?)");
            std::fprintf(stderr, "graph: %s: step budget of %zu exceeded, flows stopped this tick\n", gr.unit.c_str(), kStepBudget);
            return;
        }
        const Pin p = queue.front();
        queue.pop_front();
        const auto it = compiled_[g].index.find(p.node);
        if (it == compiled_[g].index.end()) continue;
        const Node& n = gr.nodes[it->second];
        ++fired_[{g, n.id}];
        exec(w, g, n, p.pin, queue);
    }
}

double GraphRuntime::value(World& w, const Node& n) const {
    const std::string v = n.params["value"];
    const auto& pos = w.player().state().pos;
    if (v == "lara.health") return w.health().value();
    if (v == "lara.x") return pos.x;
    if (v == "lara.y") return pos.y;
    if (v == "lara.z") return pos.z;
    if (v == "session.ticks") return double(session_);
    if (v == "counter") {
        const auto it = counters_.find(n.params["name"].get<std::string>());
        return it == counters_.end() ? 0 : it->second;
    }
    if (v == "object.state") {
        const script::Object* o = w.script().find(int32_t(n.params["uid"].get<int64_t>()));
        return o ? o->state : -1;
    }
    return 0;
}

bool GraphRuntime::eval(World& w, size_t g, int node, int depth) const {
    if (depth > 64) return false; // a cycle of gates
    const auto it = compiled_[g].index.find(node);
    if (it == compiled_[g].index.end()) return false;
    const Node& n = graphs_[g].nodes[it->second];
    const auto input = [&](const char* pin) {
        const auto in = compiled_[g].boolIn.find({node, pin});
        return in != compiled_[g].boolIn.end() && eval(w, g, in->second, depth + 1);
    };
    const auto& t = n.type;
    if (t == "logic.and") return input("a") && input("b");
    if (t == "logic.or") return input("a") || input("b");
    if (t == "logic.not") return !input("a");
    if (t == "cond.flag") {
        const auto f = flags_.find(n.params["name"].get<std::string>());
        return f != flags_.end() && f->second;
    }
    if (t == "cond.laraState") return stateName(w.player().state().state) == n.params["state"].get<std::string>();
    if (t == "cond.inside") {
        const script::Object* o = w.script().find(int32_t(n.params["uid"].get<int64_t>()));
        return o && o->inside;
    }
    if (t == "cond.compare") {
        const double a = value(w, n), b = n.params["number"].get<double>();
        const std::string op = n.params["op"];
        return op == "<" ? a < b : op == "<=" ? a <= b : op == "==" ? a == b : op == "!=" ? a != b : op == ">=" ? a >= b : a > b;
    }
    return false;
}

void GraphRuntime::exec(World& w, size_t g, const Node& n, const std::string& pin, std::deque<Pin>& queue) {
    const auto& t = n.type;
    const auto& p = n.params;
    const auto out = [&](const char* o) { push(g, {n.id, o}, queue); };
    if (t == "logic.once") {
        if (pin == "reset") return void(once_.erase({g, n.id}));
        if (once_.insert({g, n.id}).second) out("out");
        return;
    }
    if (t == "logic.delay") return pending_.push_back({session_ + uint64_t(std::max<int64_t>(0, p["ticks"].get<int64_t>())), g, {n.id, "out"}});
    if (t == "logic.sequence") {
        for (const char* o : {"0", "1", "2", "3"}) out(o);
        return;
    }
    if (const NodeSpec* s = nodeSpec(t); s && s->boolOut) return out(eval(w, g, n.id, 0) ? "true" : "false");
    // actions
    const int32_t uid = p.contains("uid") ? int32_t(p["uid"].get<int64_t>()) : 0;
    auto& script = w.script();
    std::string what, failed;
    if (t == "action.call") {
        const auto args = parseInts(p["args"].get<std::string>());
        if (!script.find(uid)) failed = "no script object " + std::to_string(uid);
        else script.call(uid, int16_t(p["vt"].get<int>()), args);
        what = "call " + std::to_string(uid) + " vt " + std::to_string(p["vt"].get<int>());
    } else if (t == "action.message") {
        script.sendMessage(script::channelId(p["channel"].get<std::string>()), uint32_t(p["id"].get<int64_t>()), p["payload"].get<std::string>());
        what = "message " + p["channel"].get<std::string>() + " " + std::to_string(p["id"].get<int64_t>());
    } else if (t == "action.birth") {
        script.birth(uid);
        what = "birth " + std::to_string(uid);
    } else if (t == "action.hide") {
        if (!script.find(uid)) failed = "no script object " + std::to_string(uid);
        else script.setHidden(uid, p["hidden"].get<bool>());
        what = std::string(p["hidden"].get<bool>() ? "hide " : "show ") + std::to_string(uid);
    } else if (t == "action.laraClip") {
        what = "lara clip " + p["clip"].get<std::string>();
        if (!w.playLaraClip(p["clip"].get<std::string>(), p["mirror"].get<bool>())) failed = "no such clip in Lara's library";
    } else if (t == "action.sound") {
        what = "sound " + std::to_string(p["dtp"].get<int64_t>());
        if (!host.playSound || !host.playSound(uint32_t(p["dtp"].get<int64_t>()))) failed = "not played (no sound host / unknown DTP)";
    } else if (t == "action.effect") {
        const script::Object* o = uid ? script.find(uid) : nullptr;
        const glm::vec3 at = uid ? (o ? o->pos : glm::vec3(0)) : w.player().state().pos;
        what = "effect " + p["object"].get<std::string>() + " " + std::to_string(p["def"].get<int>());
        if (uid && !o) failed = "no script object " + std::to_string(uid);
        else if (!host.startEffect || !host.startEffect(p["object"].get<std::string>(), p["def"].get<int>(), glm::translate(glm::mat4(1), at), -1))
            failed = "not started (effects off / no such object effect)";
    } else if (t == "action.move") {
        const script::Object* o = script.find(uid);
        const glm::vec3 d(p["offset"][0].get<float>(), p["offset"][1].get<float>(), p["offset"][2].get<float>());
        what = "move " + std::to_string(uid);
        if (!o) {
            failed = "no script object " + std::to_string(uid);
        } else { // body is model space: the world offset turned into the intro's frame (R = Rx * Ry * Rz)
            glm::mat4 r(1);
            r = glm::rotate(r, o->rot.x, {1, 0, 0}), r = glm::rotate(r, o->rot.y, {0, 1, 0}), r = glm::rotate(r, o->rot.z, {0, 0, 1});
            script.setBody(uid, glm::translate(glm::mat4(1), glm::transpose(glm::mat3(r)) * d));
        }
    } else if (t == "action.shake") {
        what = "shake " + std::to_string(p["id"].get<int64_t>());
        if (!w.cameraShake.start(uint32_t(p["id"].get<int64_t>()), p["seconds"].get<float>())) failed = "no such shake / every slot busy";
    } else if (t == "action.print") {
        what = "print " + p["text"].get<std::string>();
        std::fprintf(stderr, "graph: %s: %s\n", graphs_[g].unit.c_str(), p["text"].get<std::string>().c_str());
    } else if (t == "action.setFlag") {
        flags_[p["name"].get<std::string>()] = p["value"].get<bool>();
        what = "flag " + p["name"].get<std::string>() + (p["value"].get<bool>() ? " set" : " cleared");
    } else if (t == "action.counter") {
        counters_[p["name"].get<std::string>()] += p["add"].get<double>();
        what = "counter " + p["name"].get<std::string>();
    } else {
        return;
    }
    note(g, n.id, failed.empty() ? what : what + ": failed: " + failed);
    if (!failed.empty()) std::fprintf(stderr, "graph: %s node %d: %s: %s\n", graphs_[g].unit.c_str(), n.id, what.c_str(), failed.c_str());
    out("out");
}

} // namespace ou::game::graph
