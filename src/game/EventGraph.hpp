// Authored event graphs: an editor extension layer on top of the original SCMD scripts (docs/EDITOR_HOOKS.md "Event
// graphs"). Not tru.exe data: a project stores one graph per unit (levels/<unit>.graph.json, editor repository
// docs/event-graph.md) and a GraphRuntime, attached to World::onScriptTick, runs it inside the fixed tick right after
// the script tick. It acts only through the World's public script / feedback APIs (script::Runtime::call, sendMessage,
// birth, setHidden, setBody, CameraShake::start) and the host's sound / effect callbacks. Deterministic: it reads the
// tick's state only (script events, objects, Lara) and counts ticks, never wall time.
//
// Execution model (as Unreal Blueprints): exec pins carry control flow ("in" -> "out" / "true" / "false" / "0".."3");
// condition and logic-gate nodes also have a pure bool output "value" that and / or / not read through their "a" / "b"
// inputs. Events start flows; a delay resumes its flow N ticks later; actions do one thing each.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

namespace ou::game {

class World;

namespace graph {

inline constexpr int kVersion = 1;
inline constexpr const char* kSchema = "ou-event-graph";

enum class Category : uint8_t { Event, Condition, Logic, Action };
const char* categoryName(Category c);

enum class ParamKind : uint8_t { Int, Float, Bool, Text, Uid, Vec3, Choice };
struct ParamSpec {
    std::string name, label;
    ParamKind kind = ParamKind::Int;
    nlohmann::json def;               // default value (fromJson fills absent params with it)
    std::vector<std::string> choices; // Choice: the allowed values
    std::string help;
};

struct NodeSpec {
    std::string type, label, help;
    Category category = Category::Action;
    bool execIn = false;               // "in"
    bool resetIn = false;              // "reset" (once)
    std::vector<std::string> execOut;  // "out", "true" / "false", "0".."3"
    std::vector<std::string> boolIn;   // "a", "b"
    bool boolOut = false;              // "value"
    std::vector<ParamSpec> params;
};
const std::vector<NodeSpec>& nodeSpecs(); // every node type, in palette order
const NodeSpec* nodeSpec(std::string_view type);

struct Node {
    int id = 0;
    std::string type;
    nlohmann::json params = nlohmann::json::object(); // every param of its spec (defaults filled in)
    glm::vec2 pos{0};                                 // editor canvas position (the runtime ignores it)
    std::string comment;
};
struct Pin {
    int node = 0;
    std::string pin;
    auto operator<=>(const Pin&) const = default;
};
struct Link {
    Pin from, to; // exec: an output exec pin -> "in" / "reset"; bool: "value" -> "a" / "b"
    auto operator<=>(const Link&) const = default;
};
struct Graph {
    std::string unit;
    std::vector<Node> nodes;
    std::vector<Link> links;
    const Node* node(int id) const;
};

// Kinds of a pin of a node: exec input / output, bool input / output; false: no such pin.
bool isExecOut(const Node& n, std::string_view pin);
bool isExecIn(const Node& n, std::string_view pin);
bool isBoolOut(const Node& n, std::string_view pin);
bool isBoolIn(const Node& n, std::string_view pin);
// Why `l` cannot join `g` ("" = it can): unknown nodes / pins, exec to bool, a second link into a bool input, a
// duplicate, a link from a node to itself.
std::string checkLink(const Graph& g, const Link& l);

// {"schema": "ou-event-graph", "version": 1, "unit", "nodes": [{"id", "type", "pos": [x, y], "params": {}, "comment"}],
//  "links": [{"from": [node, "pin"], "to": [node, "pin"]}]}. fromJson throws std::runtime_error listing every problem
// (malformed records, unknown node types / params / pins, duplicate ids, wrong param types, invalid links).
Graph fromJson(const nlohmann::json& j);
nlohmann::json toJson(const Graph& g);
Node makeNode(int id, std::string_view type, glm::vec2 pos = glm::vec2(0)); // params at their defaults; type must exist

// Runs graphs against a World. Attach: world.onScriptTick = [&rt](World& w) { rt.tick(w); }.
class GraphRuntime {
public:
    struct Host {
        std::function<bool(uint32_t dtp)> playSound; // a 2D sound (generalbank DTP id); unset / false: not played
        // `object`'s particle definition `def` at `world` (app::HostContext::startEffect)
        std::function<bool(const std::string& object, int def, const glm::mat4& world, int32_t owner)> startEffect;
    } host;

    // Replaces the graphs (one per unit; a graph runs while its unit is loaded). Resets the session state.
    void setGraphs(std::vector<Graph> graphs);
    const std::vector<Graph>& graphs() const { return graphs_; }
    // One tick. A new World, or ticks that do not follow the last one (a restore, a level load, Play after Stop), start
    // a new session first: flags, counters, once gates, pending delays and timers cleared, OnLevelStart fires again.
    void tick(World& w);
    void reset();

    struct Fired { // an executed node (events, actions; the editor's trace)
        uint64_t tick = 0; // session tick
        std::string unit;
        int node = 0;
        std::string what; // "hide 1234", "print hello", "failed: ..."
    };
    const std::deque<Fired>& trace() const { return trace_; } // newest last, at most kTrace
    static constexpr size_t kTrace = 256;
    uint64_t sessionTicks() const { return session_; }
    const std::map<std::string, bool>& flags() const { return flags_; }
    const std::map<std::string, double>& counters() const { return counters_; }
    uint64_t fired(const std::string& unit, int node) const; // executions of that node this session
    static constexpr size_t kStepBudget = 4096;              // node executions per tick (a loop stops there, logged)

private:
    struct Compiled {
        std::map<Pin, std::vector<Pin>> out; // exec out pin -> targets
        std::map<Pin, int> boolIn;           // bool input pin -> source node
        std::map<int, size_t> index;         // node id -> Graph::nodes index
    };
    struct Pending {
        uint64_t at = 0;
        size_t graph = 0;
        Pin from; // resume: the flows out of this pin
    };
    void run(World& w, size_t g, std::deque<Pin>& queue);
    void exec(World& w, size_t g, const Node& n, const std::string& pin, std::deque<Pin>& queue);
    bool eval(World& w, size_t g, int node, int depth) const;
    double value(World& w, const Node& n) const;
    void push(size_t g, const Pin& from, std::deque<Pin>& queue) const;
    void note(size_t g, int node, std::string what);

    std::vector<Graph> graphs_;
    std::vector<Compiled> compiled_;
    const World* world_ = nullptr;
    uint64_t lastTick_ = 0;
    uint64_t session_ = 0;
    std::map<std::string, bool> flags_;
    std::map<std::string, double> counters_;
    std::set<std::pair<size_t, int>> once_;
    std::set<size_t> started_; // graphs whose unit was loaded on the last tick (OnLevelStart fired)
    std::vector<Pending> pending_;
    std::map<std::pair<size_t, int>, uint64_t> fired_;
    std::deque<Fired> trace_;
    size_t steps_ = 0;
};

} // namespace graph
} // namespace ou::game
