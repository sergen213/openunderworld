// ou-game --self-test FILE.json: a gameplay scenario run in the real game (bigfile, level load / streaming, scripts,
// physics, the Actions path of --input-script) at fixed 60 Hz ticks. Each step sends scripted input and / or an autopilot
// plan, then its expectations are checked against the World's own state and against what was measured while the step
// ran; the result is a JSON report. Contract (schema, probes, operators, report): docs/SELFTEST.md.
#pragma once

#include "app/game/Autopilot.hpp"
#include "game/Game.hpp"
#include "platform/Input.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ou::app {
namespace selftest {

// A probe's value; monostate = unavailable (the object is not loaded, Lara is not on a bike, ...).
using Value = std::variant<std::monostate, bool, double, std::string, std::vector<std::string>>;
nlohmann::json toJson(const Value& v); // null / bool / number / string / array of strings

// What of the step's ticks a condition is tested on: the state when the step ends, the largest / smallest value seen
// (numbers), or the operators holding at one tick / at every tick.
enum class Over : uint8_t { End, Max, Min, Any, All };

// One condition: a probe and operators; every operator given must hold.
struct Condition {
    std::string probe;       // "player.state", "step.peak_height", ... (docs/SELFTEST.md "Probes")
    Over over = Over::End;
    nlohmann::json expected; // the operators as written, for the report
    std::optional<nlohmann::json> eq, ne;         // a scalar; numbers compare within 1e-6
    std::optional<double> min, max, near;         // numbers; near with tol
    double tol = 0;
    std::optional<std::vector<nlohmann::json>> in; // equal to one of them
    std::optional<std::vector<std::string>> seq;   // lists: these appear in this order (other entries may lie between)
    std::optional<std::vector<std::string>> has;   // lists: every one of these is in it; a string: equal to one
    // Throws std::runtime_error naming `where` for anything but a well-formed condition with at least one operator.
    static Condition parse(const nlohmann::json& j, const std::string& where);
    bool holds(const Value& v) const; // false for an unavailable value or an operator its type cannot answer
};

// A condition followed over a step: sample() after every tick, finish() with the value at the step's end.
class Tracker {
public:
    explicit Tracker(Condition c) : c_(std::move(c)) {}
    void sample(const Value& v);
    struct Result { bool passed = false; Value actual; };
    Result finish(const Value& end) const;
    const Condition& condition() const { return c_; }

private:
    Condition c_;
    Value seen_;        // Max / Min: the extreme; Any: the first value that held (else the last); All: the first that did not
    bool any_ = false, all_ = true, sampled_ = false;
};

// What a step did, recorded for every step whether or not it is expected (the report's "measurements", and the
// `step.*` probes). Speeds are Lara's root displacement per tick x 60; a tick that moves her more than kTeleport, or
// the tick she leaves the dead state, is a relocation (respawn, cinematic placement) and counts as a teleport, not as
// motion.
struct Measurements {
    static constexpr float kTeleport = 600.0f; // units in one tick (36 000 units/s; clip-end root snaps reach ~350)
    glm::vec3 start{0}, end{0};
    double travelled = 0;           // path length
    float peakZ = 0, minZ = 0;      // highest / lowest root z
    float peakSpeed = 0;            // horizontal, units/s
    float peakRise = 0, peakFall = 0; // vertical speed up / down, units/s (both >= 0)
    int ticks = 0, airTicks = 0, teleports = 0;
    float healthStart = 0, healthEnd = 0, healthMin = 0;
    float speed = 0, vspeed = 0;    // the last tick's
    float ropeMin = 0, ropeMax = 0; // grapple.rope's range over the step's roped ticks (step.rope_change)
    bool ropeSeen = false;
    std::vector<std::string> states, clips; // distinct in the order entered (a state re-entered is listed again)
    std::vector<std::string> calls;         // script virtual calls "callee:vt", first-call order
    std::vector<std::string> events;        // script events "kind:source>target", in order (repeats kept once)
    std::vector<std::string> pickups;       // "kind:id" collected
    std::vector<std::string> pickupFrames;  // "id@frame" on the active clip's 30 Hz clock
    std::vector<std::string> hazards;       // "object name:damage" of each contact-hazard hit that hurt her, in order
    // What ou-game around the World did (from selftest::Engine, first-seen order): sound events started ("script:<owner>:
    // <member>", "anim:<object>:<dtp>", ...; app/game/Sound.hpp GameSound::started), HUD toasts / title cards / hints shown.
    std::vector<std::string> sounds, toasts, titles, hints;

    void begin(glm::vec3 pos, std::string_view state, std::string_view clip, float health);
    void tick(glm::vec3 pos, std::string_view state, std::string_view clip, bool airborne, float health);
    void note(std::vector<std::string>& list, std::string entry); // appended unless already there
    void rope(float length); // a roped tick's rope length (begin and every tick while roped)
    Value get(std::string_view name) const; // "moved", "peak_height", "states", ...; monostate = no such measurement
    nlohmann::json json() const;
};
// The measurement names Measurements::get answers (the probes "step.<name>").
const std::vector<std::string_view>& measurementNames();

// What ou-game around the World did, for the engine.* / hud.* / audio.* probes (docs/SELFTEST.md "Engine, HUD,
// audio"). main.cpp fills it: SDL once it is up, the renderer's part after every drawn frame, the HUD's and the
// mixer's after every tick. Plain values copied out of their owners: a probe never reaches into the renderer or the
// mixer. Without one attached (the unit tests) these probes are unavailable.
struct Engine {
    bool sdlVideo = false, sdlAudio = false, sdlGamepad = false, sdlEvents = false; // SDL_WasInit
    std::string videoDriver, audioDriver;    // SDL_GetCurrentVideoDriver / SDL_GetCurrentAudioDriver ("" none)
    std::string renderer, device;            // the backend ("opengl" / "vulkan"); Renderer::description()
    uint64_t frames = 0;                     // frames drawn (Renderer::drawFrame) since the start
    std::string water;                       // the last frame's water quality: "original" / "enhanced" ("" no frame)
    uint32_t waterSurfaces = 0;              // its surface draws with our water shading (render::RtStatus::waterSurfaces)
    std::string aoRequested, ao;             // FrameOptions::ao of the last frame; the AO it drew (RtStatus::ao): off / cortao / rt
    std::string rtRequested;                 // FrameOptions::rt of the last frame: off / shadows / full
    bool rtSupported = false, rtActive = false; // RtStatus: the device can trace; the last frame traced rays
    std::string hairRequested;               // GraphicsSettings::hair of the last frame: original / low / ... / adaptive
    bool hairActive = false;                 // hair::Status::active: the last frame simulated and drew strands
    std::string hairReason;                  // hair::Status::reason ("" = available)
    uint32_t hairStrands = 0;                // hair::Status::strands
    uint64_t hudFrames = 0;                  // frames that drew the HUD with one of its groups showing
    std::array<float, 3> hudAlpha{};         // ui::Hud group opacity: health, weapons, gear (after the last tick)
    float hudHealth = 0, hudBar = 0;         // the health meter's fill 0..1; the adrenaline / breath bar's fill 0..1
    bool hudBreath = false;                  // that bar shows the breath
    int hudHealthPacks = 0, hudClip = 0;     // the d-pad's health pack count; rounds in the drawn weapon's clip(s)
    std::string reticle = "none";            // the combat reticle the HUD shows: none / free / target / locked / manual
    bool reticleSlowMo = false;              // it shows the head-shot window (adrenaline slow motion)
    std::string toast, title, hint;          // the HUD's notification, title card and hint shown now ("" none)
    std::vector<std::string> sounds;         // sound events GameSound started during the last tick (GameSound::started)
    bool fxUnderwater = false;               // 0x540B80 emitter gate at the simulation camera
    bool audioOn = false;                    // a device (or --music-wav) is open
    size_t voices = 0;                       // the mixer's active voices
    std::vector<std::string> music;          // tracks playing in the music player's slots, slot order
    bool musicIdle = true;                   // no slot holds, plays or waits for a track
};
// The engine probe `name` from `e` (monostate for a name that is not one); engineProbeNames: the names it answers.
Value engineProbe(const Engine& e, std::string_view name);
const std::vector<std::string_view>& engineProbeNames();
// Why a scenario's save / load input must not run here (empty: it may): saves go to $XDG_DATA_HOME/openunderworld/saves,
// so XDG_DATA_HOME must be set and must not be the user's own data directory ($HOME/.local/share).
std::string unsafeSaveReason();
// tru.exe camera mode number -> name (camera.mode_name): "foot", "climb", "hang", "underwater", ...; "mode N" unnamed.
std::string cameraModeName(int mode);

} // namespace selftest

class SelfTest {
public:
    // Throws std::runtime_error (malformed scenario: bad JSON, unknown keys / probes / operators, a step without
    // expectations, bad input or plan lines).
    static SelfTest load(const std::filesystem::path& file);
    static SelfTest parse(const nlohmann::json& scenario, std::string file = {});

    // How the scenario enters gameplay (ou-game's --level / --spawn / --chapter / --load).
    struct Entry {
        std::string level;                         // unit name ("l4_pool"), empty with chapter / load
        std::optional<std::array<float, 4>> spawn; // x, y, z (unit frame), yaw degrees
        int chapter = -1;
        int levelChapter = -1;   // "level_chapter": the chapter a `level` entry plays in (a unit of two chapters: the manor)
        std::string load;        // save slot
        bool cinematics = false; // "cinematics": true plays script cutscenes (default: skipped, their events still run)
        // "sea_swell": true keeps the drawn FFT swell in the sim's sea (game::setSeaSwell) as default play has it.
        // Default false: the run sees tru.exe's own waves only (ou-game draws them with --ocean procedural), so
        // scenarios measured against tru.exe under Wine keep its numbers whatever the config's ocean.
        bool seaSwell = false;
        // "chart_state": with --traversal chart, the chart enters this state when the run starts (as --chart-state N@0:
        // a hold state's markup is seeded from where she stands), for a spawn the original reaches only through a
        // traversal the scenario skips (standing on a beam) [I: harness only]. Legacy traversal ignores it.
        int chartState = -1;
        // "chart_spawn": with --traversal chart, this spawn instead of "spawn" (a Wine take's standing start the legacy
        // controller does not handle the same way); legacy keeps "spawn" [I: harness only].
        std::optional<std::array<float, 4>> chartSpawn;
    };
    const Entry& entry() const { return entry_; }
    const std::string& name() const { return name_; }
    bool trace = false; // --self-test-trace: one stderr line per tick (state, clip, position, speed)

    // Before the first tick: the scenario's fixtures, the script-call hook. `w` must outlive the run.
    void attach(game::World& w);
    game::Actions actions(game::World& w, const game::Actions& devices = {}); // this tick's input (starts the next step when one is due)
    // The SDL device events due this tick (a step's "events"; starts the next step when one is due). ou-game feeds them
    // through its own input handling (platform::DeviceState, the bindings, menus) and passes readDevices' Actions to
    // actions(), which uses them while the step has events. At a step's start the previous step's held keys, buttons and
    // axes are released by events of their own.
    std::vector<SDL_Event> deviceEvents(game::World& w);
    bool usesEvents() const { return usesEvents_; } // some step has "events" (read through ou-game's bindings: the defaults without --config)
    void observe(game::World& w);          // after World::tick: measure, test `until` / the timeout, close the step
    void paused();                         // a tick the world did not run (a menu is up): counts toward the timeout
    bool done() const { return cur_ >= steps_.size(); }
    // A step's input has save / load lines (they run, through ou-game's quicksave slot; see unsafeSaveReason).
    bool usesSaves() const { return usesSaves_; }
    // ou-game ran a save / load the scenario's input asked for (ok: it succeeded); read the World's state for the
    // save.* probes. Called before the tick it happens in.
    void saved(const game::World& w, bool ok);
    void loaded(const game::World& w, bool ok);
    void setEngine(const selftest::Engine* e) { engine_ = e; } // must outlive the run
    bool passed() const;
    nlohmann::json report() const;
    std::string summary() const; // one line per step + the verdict (stdout)

    // The value of probe `name` now; monostate when it cannot be answered. probeKnown: `name` is a probe this build
    // answers (checked when a scenario loads).
    selftest::Value probe(game::World& w, std::string_view name) const;
    static bool probeKnown(std::string_view name);

private:
    struct Step {
        std::string id, input, plan, events; // events: platform::EventLog text with ticks from the step's start
        uint64_t ticks = 0; // duration
        std::vector<selftest::Condition> until, expect;
        std::vector<nlohmann::json> fixtures;
    };
    struct StepResult {
        bool ran = false, passed = false;
        std::string detail, endedBy;
        selftest::Measurements m;
        nlohmann::json expectations = nlohmann::json::array(), end = nlohmann::json::object();
    };
    void applyFixture(game::World& w, const nlohmann::json& f, const std::string& step);
    void begin(game::World& w);
    void close(game::World& w, const std::string& endedBy, bool endedOk, const std::string& why);

    std::string name_, file_, chapterLabel_, walkthrough_;
    Entry entry_;
    bool stopOnFail_ = true;
    std::vector<nlohmann::json> fixtures_;
    std::vector<Step> steps_;
    std::vector<StepResult> results_;
    nlohmann::json fixturesUsed_ = nlohmann::json::array();
    size_t cur_ = 0;
    bool started_ = false;
    uint64_t stepTick_ = 0, totalTicks_ = 0;
    game::InputScript script_;
    std::optional<Autopilot> pilot_;
    std::vector<selftest::Tracker> trackers_;
    selftest::Measurements m_;
    std::vector<std::unique_ptr<game::DummyTarget>> dummies_; // "target" fixtures (World::targets holds the pointers)
    uint64_t simHash_ = 0;
    bool usesSaves_ = false, usesEvents_ = false;
    platform::EventLog events_;              // the current step's
    std::vector<SDL_Event> release_;         // its start's releases of what earlier steps' events held, not sent yet
    // What the events this far hold down (released at the next step's start): keys, mouse buttons, (pad, button), (pad, axis).
    std::set<int> heldKeys_, heldMouse_;
    std::set<std::pair<SDL_JoystickID, int>> heldButtons_, heldAxes_;
    const selftest::Engine* engine_ = nullptr;
    // save / load: the state one tick after the last save and one tick after the last load (World::stateParts; the
    // loaded World holds the saved physics state until its first step, so the first tick after each is compared).
    struct SaveTrack {
        int saves = 0, loads = 0, failed = 0;
        bool afterSave = false, afterLoad = false; // the next observe() records the state
        std::vector<std::pair<std::string, uint64_t>> saved, loaded;
        bool haveSaved = false, haveLoaded = false;
    } save_;
};

} // namespace ou::app
