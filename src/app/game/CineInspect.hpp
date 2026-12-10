// ou-game cutscene inspection (F9 while a cutscene plays, --cine-inspect / --cine-inspect-at FRAME): a text panel and debug lines
// over the playing cinstream (camera, shots, actors, lights, subtitles, events), with pause, frame step, restart and seek.
// Debug only: switched off it changes nothing. Docs: docs/formats/CINEMATICS.md "Inspecting a cutscene".
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

#include "cine/Cine.hpp"
#include "render/Renderer.hpp"

union SDL_Event;

namespace ou::app {

struct InspectActor {
    const cine::Instance* instance = nullptr;
    const scene::Skeleton* skeleton = nullptr; // null: one bone (rigid meshes ride on bone 0)
    std::string object;                        // objectlist name; empty: the player (Lara)
    size_t meshes = 0;                         // its meshes in the cinematic scene
    size_t firstLight = 0;                     // its lights' first slot in the posed lights
};

class CineInspect {
public:
    // `mul`: the stream's .mul, decoded once more when first shown (total frames, shots, camera path, subtitles). `placePlayer` sets a
    // player's scene origin (the area marker) as playback does. `startFrame` >= 0: shown from the start, held at that frame.
    CineInspect(std::string name, std::span<const uint8_t> mul, std::vector<InspectActor> actors, std::function<void(cine::Player&)> placePlayer,
                int language, bool shown, int startFrame = -1);
    bool shown() const { return shown_; }
    // The stream runs on the inspector's time (held, stepped or sought), without its sound track; ends by restart (R).
    bool drivesStreamTime() const { return drivesStreamTime_; }
    // F9 toggles; while shown: Space / P pause, Right / '.' and Left / ',' step a frame, PgDn / PgUp +- 30 frames, Home / End first /
    // last frame, digits + Enter seek, R restart (with sound). True when it took the event; Esc never (it still skips).
    bool handleEvent(const SDL_Event& e);
    // The stream time the loop plays this frame instead of its clock's (nullopt: the clock's). `restart`: `player` went back to frame 0
    // and the clock, sound track, subtitles and hair start over. Restarts `player` itself when seeking backwards.
    struct Timing {
        double seconds = 0, step = 0; // stream seconds; seconds advanced since the last frame
        bool restart = false;
    };
    std::optional<Timing> streamTimeOverride(cine::Player& player, double dt);
    // The panel (appended to `overlay`) and the lines (into `lines`) of the current frame; nothing while off.
    void draw(const cine::Player& player, std::span<const scene::Light> lights, const locale::SubtitleTicker& ticker,
              std::span<const std::pair<int, uint32_t>> pendingEvents, std::vector<std::string>& overlay, std::vector<render::DebugLine>& lines);

private:
    void scanStream();
    struct ScannedFrame {
        glm::vec3 cameraPosition{0}; // active camera position (world)
        bool startsShot = false; // this frame starts a shot
    };
    std::string name_;
    std::span<const uint8_t> mulBytes_;
    std::vector<InspectActor> actors_;
    std::function<void(cine::Player&)> placePlayer_;
    int language_ = 0;
    bool shown_ = false, drivesStreamTime_ = false, paused_ = false, restartRequested_ = false, pauseToggleRequested_ = false;
    int pendingStepFrames_ = 0;
    std::optional<double> pendingSeekFrame_;
    std::string typedSeekDigits_; // digits of a seek
    double manualPosition_ = 0;    // stream frame position while manual
    bool streamScanned_ = false;
    std::vector<ScannedFrame> scannedFrames_;
    std::vector<locale::CineSubtitle> languageSubtitles_; // the language's subtitle entries
};

} // namespace ou::app
