// Bounded cdc SCMD interpreter. Opcode semantics: tru.exe 0x57CE50 ScriptExec_Interpret; layouts in Script.hpp.
#pragma once

#include "script/Script.hpp"

#include <functional>
#include <deque>
#include <unordered_map>

namespace ou::script::vm {

class Program;
struct Instance {
    int32_t uid = 0;
    uint32_t typeId = 0;
    std::shared_ptr<Program> program;
    std::map<uint32_t, uint32_t> fields, initial;
    std::map<uint32_t, std::string> strings, initialStrings;
    std::map<uint64_t, uint32_t> properties, initialProperties; // (member offset << 32) | property id
};

class Program : public std::enable_shared_from_this<Program> {
public:
    explicit Program(std::vector<ScriptType> types);
    const ScriptType* type(uint32_t id) const;
    const Member* member(uint32_t typeId, uint32_t offset) const;
    const char* nativeName(uint32_t id) const;
    bool isA(uint32_t derived, uint32_t base) const;
    const Function* method(uint32_t typeId, int16_t vt) const;
    const Function* startup(uint32_t typeId) const; // first function if vt -1 (a vt 20 state callback is not run at birth: l7 puzzle_cheat_button 9279 lowered drawbridge 9116); state 0 (Run, 0x57B560 ScriptObject_Run) is not used [U: breaks the l2 elevator chain]
    const Function* state(uint32_t typeId, uint32_t n) const; // most-derived state table with entry n
    const Function* mainFunction(uint32_t typeId) const; // function 2: WAIT-based multibody polling script
    const Function* method(cdc::Pointer p) const; // Function record or Prototype
    std::shared_ptr<Instance> instantiate(int32_t uid, uint32_t typeId);
    uint32_t functionIndex(const Function* f) const;
    uint32_t owner(const Function* f) const;
    std::string unit; // the unit whose DRM holds these types (Runtime::addUnit); keys unit / global scripts in saves

private:
    std::vector<ScriptType> types_;
    std::unordered_map<uint32_t, size_t> byId_;
    std::map<std::pair<uint32_t, uint32_t>, std::pair<uint32_t, size_t>> methods_;
};

struct Value {
    enum class Kind : uint8_t { Scalar, Object, Local, Member, Constant } kind = Kind::Scalar;
    uint32_t bits = 0;
    int32_t uid = 0;
    uint32_t offset = 0, frame = 0;
    cdc::Pointer ptr{};
    const std::string* text = nullptr; // Constant string; owned by Instr or Instance::strings
    static Value scalar(uint32_t v) { Value x; x.bits = v; return x; }
    static Value object(int32_t uid) { Value x; x.kind = Kind::Object; x.uid = uid; return x; }
};

struct NativeContext {
    uint32_t typeId = 0;
    uint32_t function = 0;
    Value receiver;
    std::span<const Value> args;
    Value result;
    // A native value result wider than one word (a 16-byte `vector`: anchor 0 / 1 / 3..5): `wordCount` words written at
    // the result address and the slots 4, 8, 12 bytes after it (locals and members are byte-offset keyed); then `result`
    // is unused.
    std::array<uint32_t, 4> words{};
    uint8_t wordCount = 0;
    const char* name = "";  // native type name ("instanceref", ...)
    bool wait = false;      // set by a blocking native: the call is retried next tick (stack untouched)
    bool resuming = false;  // retry of an existing sequence, e.g. poll an animation without replaying it
};

class Machine {
public:
    static constexpr uint32_t stepLimit = 100000;
    using Resolve = std::function<std::shared_ptr<Instance>(int32_t uid)>;
    using Native = std::function<bool(NativeContext&)>; // false = unsupported binding
    using Event = std::function<bool(Instance&, int16_t vt)>; // true = virtual handler consumed inline
    Machine(Resolve resolve, Native native, Event event = {}) : resolve_(std::move(resolve)), native_(std::move(native)),
        event_(std::move(event)) {}
    bool call(Instance& object, int16_t vt, std::span<const Value> args = {}); // false: unsupported opcode/call/binding or budget exceeded
    bool start(Instance& object, const Function& f, std::span<const Value> args = {}); // a new thread running f (entered state)
    bool tick(float seconds);                // resume after SLEEP/WAIT; false on execution failure
    bool active() const { return !cancelled_ && !frames_.empty(); }
    // A listener may replace the sender's state during a native call. The sender still owns
    // references into its current frame; it unwinds at the instruction boundary, not here.
    void cancel() { cancelled_ = true; }
    bool ready(uint64_t tick) const { return active() && created_ != tick; }
    using ChangeState = std::function<void(int32_t, const Machine*, const Function*)>;
    void attach(uint64_t tick, uint32_t& steps, ChangeState change) {
        created_ = tick;
        sharedSteps_ = &steps;
        changeState_ = std::move(change);
    }
    bool uses(const Instance& instance) const {
        for (const auto& frame : frames_)
            if (frame.object == &instance) return true;
        return false;
    }
    const std::string& failure() const { return failure_; } // why the last call/tick failed ("op 0x78", "native x fn 3", ...)
    // Saves (Runtime::serialize): the suspended frames (object uid, function as owner type + index, pc, locals, stack),
    // the WAIT time and the step budget. load() resolves the objects through Resolve; false (and inactive) when a frame's
    // object or function no longer exists. Constant texts come back as copies the machine owns.
    nlohmann::json save() const;
    bool load(const nlohmann::json& j);

private:
    struct Frame {
        Instance* object = nullptr;
        const Function* function = nullptr;
        std::vector<Value> locals, stack;
        size_t pc = 0;
        bool nativeWait = false;
    };
    enum class Step { Continue, Complete, Suspended, Failed };
    Step run();
    Step step();
    bool push(Instance& object, const Function& f, std::span<const Value> args = {});
    int invoke(Instance& object, const Function& f, Value receiver, Frame& frame); // 0 failed, 1 inline, 2 child pushed
    bool builtin(const Instr& in, Frame& frame); // CALLU on a builtin container method (Instr::builtinType)
    // `vector` / `rotation` natives (pure value methods; the receiver and native-typed arguments are addresses): true =
    // handled (`ok` = the call is supported), false = not a value native.
    bool valueNative(const char* type, uint32_t function, const Value& receiver, std::span<const Value> args,
                     const Value* resultAddress, bool& ok);
    Value valueAt(Value address) const; // a local holding a caller's address (by-reference argument) -> that address
    std::shared_ptr<Instance> resolveObject(const Value& v);
    uint32_t load(const Value& v) const;
    Value read(const Value& v) const;
    bool store(const Value& v, uint32_t bits);
    bool write(const Value& destination, const Value& source);
    bool truth(const Value& v) const { return (load(v) & 0xFF) != 0; }

    Resolve resolve_;
    Native native_;
    Event event_;
    std::deque<Frame> frames_;
    size_t steps_ = 0;
    float wait_ = 0;
    std::string failure_;
    bool cancelled_ = false;
    uint64_t created_ = 0;
    uint32_t* sharedSteps_ = nullptr;
    ChangeState changeState_;
    std::deque<std::string> texts_; // Constant texts of loaded frames (load())
};

} // namespace ou::script::vm
