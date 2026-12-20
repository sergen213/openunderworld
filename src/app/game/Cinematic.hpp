// ou-game cutscene playback: a cinstream (src/cine) played in the loaded world with its camera, posed actors
// (unit intros + Lara), the .mul's audio and the subtitle ticker. Docs: docs/formats/CINEMATICS.md.
#pragma once

#include <cmath>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "audio/Mixer.hpp"
#include "cdc/Cdc.hpp"
#include "cine/Cine.hpp"
#include "game/Game.hpp"
#include "fx/Fx.hpp"
#include "hair/Controller.hpp"
#include "render/Renderer.hpp"
#include "ui/Ui.hpp"

struct SDL_Window;
namespace ou::ui { struct Art; }
namespace ou::locale { class Strings; }

namespace ou::app {

inline render::Camera cinematicCamera(const cine::CameraPose& pose, float aspect) {
    render::Camera cam;
    cam.position = pose.position;
    // Adding a unit direction to a distant eye rounds a slow pan to the world's float grid.
    const auto& d = pose.forward;
    cam.yaw = std::atan2(d.y, d.x);
    cam.pitch = std::atan2(d.z, glm::length(glm::vec2(d)));
    cam.up = pose.up;
    cam.verticalFovDeg = glm::degrees(pose.verticalFov(aspect));
    return cam;
}

struct CineView {
    const cdc::BigfileSet& bigfile;
    const game::World& world;          // loaded units and their offsets; Lara's skeleton
    render::Renderer& renderer;
    SDL_Window* window;
    audio::Mixer* mixer = nullptr;     // null: silent
    const scene::SceneData& scene;     // the game scene now uploaded (units, Lara, ...); re-upload it afterwards
    std::vector<size_t> laraMeshes;    // Lara's skinned meshes in `scene`
    std::vector<size_t> hide;          // Lara's weapon meshes of `scene` (CombatView), then her grapple's: collapsed, posed where shown
    std::vector<std::pair<game::Weapon, int>> gunSlots; // per `hide` mesh: its weapon and hand
    std::vector<std::pair<uint32_t, uint32_t>> unitMeshes; // per World::units() entry: its first mesh in `scene`, count
    render::FrameOptions frame{};      // graphics settings
    // Strand hair for Lara's actor (docs/hair/ENGINE_ARCHITECTURE.md §2.4): called each frame with her palette, world matrix,
    // head height and the stream's cut state, after the frame's world state (water volumes) is in `fo`; returns the frame's
    // hair::Frame (nullptr: original hair). Null: original hair all along.
    std::function<const hair::Frame*(hair::Inputs& in, const render::FrameOptions& fo)> hair;
    double renderHz = 0;               // > 0: fixed frame time (replays, screenshots)
    int maxFrames = 0;                 // > 0: stop after this many frames and keep the last image
    int shots = 0;                     // > 0: hand `shot` this many images, evenly spread over the stream's frames
    std::vector<int> shotFrames;       // ascending stream frames whose images `shot` also gets (--cine-frames)
    std::function<void(int frame, const render::Image&)> shot;
    bool overlay = false;
    bool inspect = false;              // start with the inspection panel shown (F9 toggles it; app/game/CineInspect.hpp)
    int inspectAt = -1;                // >= 0: shown from the start, held at this stream frame
    std::string dumpPath;              // non-empty: write the per-frame capture dump there when the stream ends (cine/Dump.hpp)
    bool depthOfField = false;         // graphics cine_dof: draw the DOF cameras' focus (the original's filter has it off)
    const ui::Art* art = nullptr;      // the game font for the subtitles (null: none drawn)
    int language = 0;                  // subtitle language (locale::Language index)
    // The frame's fog (RENDERING.md "After geometry"): the unit's own filter (weight 1, 0x5C78A0 Unit_ApplyOwnScreenFilter) and the DOF cameras'
    // filter (0x4547D0 Cinematic_ApplyDofFilter, while the camera has the flag) sum their fog blocks, topped up by fogSet (the unit look's set).
    bool fog = false;
    const fx::FilterResource* unitFilter = nullptr;
    render::Fog fogSet;
    float fogTint[3] = {1, 1, 1}; // x the resolved fog colour (the time of day, render/TimeOfDay.hpp)
    float farZ = 200000.0f; // camera far plane (Original: the unit look's; Enhanced: at least the look's, as in play)
    // The unit look at Lara's streamed position (tru.exe blends it every drawn frame at the player instance, which the stream moves with
    // Lara's root bone; CINEMATICS.md "Missing environment"): called each frame of a stream with a Lara track, updates `frame.unitLook`'s look
    // and writes the frame's fog set and far plane (the values `fogSet` / `farZ` hold at the start). Null: the start's look all along.
    std::function<void(const glm::vec3& playerPosition, render::Fog& fogSet, float& farZ)> playerLook;
    // The game's running effects (torches, fires, waterfalls and the actors' own emitters, e.g. co_fx_hell_gate in
    // 290_hel_gate): ticked at 60 Hz on the frame clock, the actors' emitters riding on their posed bones (moved back
    // afterwards), drawn by `drawFx` (sprites into the frame) for the cinematic camera. Null: none (--fx off).
    fx::System* fx = nullptr;
    std::function<void(const render::Camera&, float aspect, render::FrameOptions&)> drawFx;
    // The effect library (null: the stream's effect events start no effects; their script calls still run). The stream's effect events (fx::StreamEvents, CINEMATICS.md "Stream effect
    // events") run on `fx` with their targets' object effects and the stream DRM's own event lists, whose textures join the cutscene's scene.
    fx::Library* fxLibrary = nullptr;
    // The game's screen wipe (globaleffect FadeOut / FadeIn) keeps running under the cutscene: called each frame with the game seconds since
    // the last one (0 when tickWorld runs the world, whose ticks step the wipe), returns the wipe (0 clear, 1 black) to draw over it. Null: none.
    std::function<float(double seconds)> fade;
    // One 60 Hz world tick (World::tickWhileCinematicPlays), run once per 1/60 s of stream time: tru.exe's game loop keeps running under a stream
    // (CINEMATICS.md "Game loop during a stream"). Null: the world holds while the stream plays.
    std::function<void()> tickWorld;
    // The level's animated objects posed from the world's animation state, as play poses them each frame (app/game/main.cpp: script objects,
    // uber sections, bending plants), seen from `camera`; called every frame. `drawnByCutscene(uid)`: the cutscene draws that object itself
    // (a stream actor) or keeps its meshes collapsed (hidden), so its meshes are left alone. Returns the objects whose pose it uploaded.
    // Null: they keep the pose they had at the start.
    std::function<std::vector<int32_t>(const render::Camera& camera, const std::function<bool(int32_t uid)>& drawnByCutscene)> poseWorld;
    // The world's render state for this frame as play fills it (water volumes and their waves, the frame and sea clocks, the wave field, fading
    // instances; app/game/main.cpp fillWorldRenderState), seen from the cutscene camera. tickFraction: the part of the next 60 Hz world tick
    // the stream time has already covered. Null: the frame keeps `frame`'s values (every clock 0: the water stands still).
    std::function<void(const render::Camera&, double tickFraction, render::FrameOptions&)> worldFrame;
    // The player's controls in a cutscene (CINEMATICS.md "Skipping"): drop (Left Ctrl / pad B) opens / closes the skip prompt, jump (Space / pad A)
    // confirms it (skipInput -> World::cinematicSkipInput; the world decides), pause (Esc / pad Start) pauses the stream and the world, jump resumes.
    // Null controls: no input (replays; the stream plays to its end).
    const game::Controls* controls = nullptr;
    std::function<void(game::World::CinematicSkipInput)> skipInput;
    const locale::Strings* strings = nullptr; // the prompts' text (locals.bin 1283..1285, 103); null: none drawn
    const ui::PromptNames* prompts = nullptr; // their control names
    // A stream record's script call (command 0x33, tru.exe 0x5BBFD0 -> 0x799800): event `id` to the script of intro `uid` (World::cinematicStreamEvent;
    // the cinematic_object's events 0 / 1 at the start / release are World's own). Null: none.
    std::function<void(int32_t uid, uint32_t id)> streamEvent;
    // The chapter's loading screen over a chapter-opening stream (CINEMATICS.md "Loading screen over the opening stream"): called each frame
    // with the seconds since the stream's first frame (the frame clock: real time, or --render-hz steps); draws it (ui::drawLoading, its image
    // to `image`, the frame's UI image 1) under the subtitles and returns false once it has faded out. Null: none.
    std::function<bool(ui::Canvas&, double seconds, render::RgbaImage& image)> loadingScreen;
};

struct CineResult {
    int frames = 0;                    // rendered
    bool skipped = false;              // the skip prompt was confirmed (World::cinematicSkipRequested)
    bool quit = false;                 // window closed
    std::optional<render::Image> lastImage; // maxFrames reached
};

// Throws on a missing or malformed stream.
CineResult playCinematic(const std::string& name, const CineView& view);

// Portal clips (render::portalClips) of the loaded units whose meshes are `unitMeshes` (per World::units() entry, as
// StreamedScene builds the scene; `meshes` that scene's meshes), seen from `camera` in unit `cameraUnit`; only
// World::currentUnit() keeps its exterior terrain. Empty when the ranges are stale.
std::vector<render::UnitClip> unitClips(const game::World& world, std::span<const std::pair<uint32_t, uint32_t>> unitMeshes,
                                        std::span<const scene::MeshData> meshes, const std::string& cameraUnit,
                                        const render::Camera& camera, float aspect);

} // namespace ou::app
