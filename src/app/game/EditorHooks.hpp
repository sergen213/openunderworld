// The editor's way into ou-game's host loop (docs/EDITOR_HOOKS.md). ou-game runs app::gameMain(argc, argv, nullptr);
// the editor (openunderworld-editor, ou-editor) passes its own EditorHooks. Every call site in gameMain is
// `if (hooks)`, so with no hooks the game, its replays, goldens and self-tests are unchanged. Pure C++: no UI library
// types; the editor's Dear ImGui stays in the editor repository.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

#include "app/game/Graphics.hpp"
#include "cdc/Cdc.hpp"
#include "config/Config.hpp"
#include "engine/FrameClock.hpp"
#include "game/Game.hpp"
#include "render/Renderer.hpp"
#include "save/Save.hpp"

namespace ou::audio { class Mixer; }
namespace ou::fx { class System; struct ObjectFx; }

namespace ou::app {

class GameSound;

// What gameMain owns and the editor reads or drives. One object for the whole run (the pointer handed to
// EditorHooks::start stays valid until EditorHooks::shutdown returns); gameMain refreshes `window`, `renderer`,
// `rendererName` after a renderer swap (then EditorHooks::rendererChanged) and `sceneVersion` after every upload.
//
// Requests marked "deferred" run at the start of the next frame, before its events, never inside a tick or between the
// scene build and the draw: the render scene, the poses and the World stay consistent within a frame.
struct HostContext {
    SDL_Window* window = nullptr;
    render::Renderer* renderer = nullptr;
    std::string rendererName; // "opengl" | "vulkan" (render::selectRenderer's choice)
    game::World* world = nullptr;
    const cdc::BigfileSet* bigfile = nullptr;
    // The composed render scene the renderer holds (mesh index = Renderer mesh index: setMeshTransform, MeshOpacity).
    const scene::SceneData* scene = nullptr;
    uint64_t sceneVersion = 0; // +1 per upload of `scene` (stream join, load, respawn, outfit, swap, rebuildScene)
    // Script objects' own meshes: intro unique id -> scene mesh indices (rebuilt with each upload; uber sections that
    // show other models are not listed).
    const std::map<int32_t, std::vector<size_t>>* objectMeshes = nullptr;
    // Per World::units() entry: its first scene mesh and mesh count.
    const std::vector<std::pair<uint32_t, uint32_t>>* unitMeshes = nullptr;
    const engine::FrameClock* clock = nullptr; // the fixed 60 Hz tick clock (ticks(), alpha())
    audio::Mixer* mixer = nullptr;             // always present (device-less with --no-audio)
    GameSound* sound = nullptr;                // null when the sound events failed to load
    const fx::System* fx = nullptr; // the effects (particle / ribbon / glow / light counts: particleCount() ...)
    // Starts particle definition `def` of object `object`'s effects (fx::Library: pc-w\<object>.drm) now at `world`, as
    // owner `owner` (an intro uid; < 0 transient). false: effects are off, the object has none, `def` is out of range.
    std::function<bool(const std::string& object, int def, const glm::mat4& world, int32_t owner)> startEffect;
    // Effect previews (the editor's Effects panel): object `object`'s decoded effects (fx::Library, pc-w\<object>.drm;
    // null: none / effects off); their birth records started at `world` as `owner` (fx::System::startBirth: `fx` may be
    // an editor-modified copy, used only by what it starts); stopOwner; one 60 Hz fx::System::tick seen from `camera`
    // (the world does not tick in Edit mode: the editor advances the effects while a preview runs; every live effect
    // moves on with it).
    std::function<std::shared_ptr<const fx::ObjectFx>(const std::string& object)> objectFx;
    std::function<int(std::shared_ptr<const fx::ObjectFx> fx, const glm::mat4& world, int32_t owner)> startBirth;
    std::function<bool(std::shared_ptr<const fx::ObjectFx> fx, int def, const glm::mat4& world, int32_t owner)> startDef; // fx::System::start
    std::function<void(int32_t owner)> stopEffects;
    std::function<void(const glm::vec3& camera)> tickEffects;
    const config::GraphicsConfig* graphics = nullptr; // as applied
    const config::GraphicsSettings* gfx = nullptr;    // resolved
    double drawMs = 0; // CPU time of the last frame's Renderer::drawFrame (command recording / submission), ms

    std::function<Display()> display; // renderer, window size, fullscreen, vsync, fov as applied
    // The AUDIO/VISUAL > GRAPHICS apply path with these values (graphics.brightness is kept: the menu slider owns it):
    // live settings, vsync / window size / fullscreen, a renderer change swaps the backend before the next frame's
    // upload. false: config::resolve refused `g` (nothing changed). With an editor attached, graphics are never written
    // back to --config's file (neither these nor the in-game menu's).
    std::function<bool(const config::GraphicsConfig& g, const Display& d)> setGraphics;
    std::function<void(float brightness)> setBrightness; // the post pass's gamma (gfx->brightness), clamped to 0.5..2, live
    // Time of day (render/TimeOfDay.hpp): the hour (0..24) the last frame showed, negative when none applies (mode
    // Default, an indoor unit). setTimeOfDayHours re-phases the cycle (TimeOfDay::Cycle) to show `hours` at the current
    // clock; it runs on game time, so it stands still while the World does not tick. Day / Night are fixed hours.
    std::function<double()> timeOfDayHours;
    std::function<void(double hours)> setTimeOfDayHours;
    std::function<void(const char* why)> resetAudio;  // everything stops, as a level change (tru.exe 0x593D10)
    std::function<void(const char* why)> resumeAudio; // the scripts' music slots and reverb back, as after a load
    // Deferred: a level load of `unit` (World::enterUnit; spawn in the unit frame, none = its player intro), audio reset
    // and resumed around it.
    std::function<void(const std::string& unit, std::optional<game::Spawn> spawn)> enterUnit;
    std::function<void(int chapter)> startChapter; // deferred: New Game's chapter start (loading screen included)
    // Deferred: a snapshot taken with save::capture(*world) put back (save::apply, audio reset / resumed, effects
    // cleared, scene rebuilt), as a quick load from memory. Errors are logged; the world is then as apply left it.
    std::function<void(save::SaveGame snapshot)> restore;
    // Deferred: the World destroyed and a fresh one made as gameMain makes it at startup (World::reloaded: the unit
    // overrides published then, streaming, the host setup), `chapter` set with its gear and loadout as a direct
    // --level/--chapter start, effects cleared, GameSound re-attached, audio reset and resumed, scene rebuilt. `world`
    // then points at the new World (the old pointer dangles). A fresh load's World::stateHash exactly: the PIE Stop.
    // On a failed load the old World stays (logged).
    std::function<void(const std::string& unit, std::optional<game::Spawn> spawn, int chapter)> reloadWorld;
    // Deferred: Lara placed at `spawn` in the loaded unit `unit` (its frame) without a level load (World::placePlayer),
    // effects cleared: the PIE "Play from here". A unit not loaded is logged and nothing changes.
    std::function<void(const std::string& unit, game::Spawn spawn)> playFrom;
    // Deferred: the render scene rebuilt and uploaded, every loaded unit's scene decoded again (World data edited in
    // place; new unit overrides published, World::reenterUnit).
    std::function<void()> rebuildScene;
    std::function<void(std::filesystem::path ppm)> screenshot; // the next drawn frame's backbuffer written as PPM
    std::function<void()> quit; // the loop ends after this frame (EditorHooks::shutdown, then gameMain returns)
};

// Per frame, after the events (EditorHooks::control). The default is the game's own behaviour.
struct FrameControl {
    std::optional<bool> relativeMouse; // none: the game decides (relative in play, absolute in menus)
    bool tick = true;     // false: the world does not tick (editor mode); the clock keeps its phase
    bool step = false;    // exactly one tick this frame, whatever `tick` (single-step while paused)
    double timeScale = 1; // scales the frame time fed to the FrameClock (slow motion / fast forward); ticks stay 1/60 s
    bool playerInput = true; // false: live device input does not reach the world (Simulate: Actions are empty)
    bool freeCamera = false; // the render camera is the editor's (EditorHooks::camera): enemies pose without culling
};

class EditorHooks {
public:
    virtual ~EditorHooks() = default;
    // Window, renderer, World and the first scene exist, before the first frame. false: gameMain returns 1.
    virtual bool start(HostContext& host) = 0;
    // A renderer swap is about to shut the current renderer down (its new one is ready): release what was made with
    // its device / context and the old window (host.window / renderer are still the old ones).
    virtual void rendererChanging() {}
    // The renderer and its window were replaced (graphics renderer change); host.window / renderer are the new ones.
    virtual void rendererChanged(HostContext&) {}
    // Each polled SDL event of an interactive run, after the game's own quit / resize / gamepad handling, before its
    // input handling. true: consumed (the game does not see it). Never called in replay, self-test, input-script or
    // autopilot runs (their input must stay what was recorded).
    virtual bool event(const SDL_Event&) { return false; }
    virtual FrameControl control() { return {}; }
    // The render camera after the game's (and --camera's); called every drawn frame. Changes it when FrameControl::
    // freeCamera is set; may read it otherwise. Never feeds back into a tick.
    virtual void camera(render::Camera&) {}
    // After each World::tick of the frame (several per frame when catching up or fast-forwarding): its last-tick state
    // (script events, tickTimes) can be read here before the next tick replaces it. Read only; never changes the World.
    virtual void ticked(const game::World&) {}
    // Just before Renderer::drawFrame: add debug lines, sceneRect, nativeUi, meshOpacity. Spans set here must point at
    // storage the editor keeps until the next frame (the GL backend caches line uploads by pointer and size).
    // `loading`: a loading-screen frame (the game draws only its 2D loading image; no scene, the World mid-load).
    virtual void frame(render::FrameOptions&, bool /*loading*/) {}
    // The window was asked to close (SDL_EVENT_QUIT: the close button, the desktop's quit, SIGINT/SIGTERM) in an
    // interactive run or while a load waits. true: the loop ends (the default); false: it keeps running (the editor asks
    // about unsaved changes first and quits through HostContext::quit later).
    virtual bool closeRequested() { return true; }
    // The loop ended (quit, --frames, self-test end), before the renderer shuts down.
    virtual void shutdown() {}
};

// ou-game's host loop: the whole game. hooks = nullptr: the game as shipped.
int gameMain(int argc, char** argv, EditorHooks* hooks);

} // namespace ou::app
