// Per-frame capture dump of a playing cinstream (ou-game --cine-dump FILE.json): the Linux side of the original-vs-ours
// comparison. Values we do not have stay null. Format: docs/formats/CINEMATICS.md "Frame dump".
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "cine/Cine.hpp"

namespace ou::cine {

// What playback drew for one header instance; instances without one are dumped from the stream alone.
struct DumpActor {
    const Instance* instance = nullptr;
    std::string object;                    // objectlist name; empty: not known (the player, or not loaded)
    std::optional<uint32_t> renderModelId; // render model section of the drawn skeleton; nullopt: not known
};

class FrameDump {
public:
    FrameDump(std::string cutsceneId, int language);
    // Records the player's current frame number once (a number already recorded is skipped). `eventsSent`: the event ids the
    // game sent since the last call (kept for the next record when this one is skipped); `aspect`: viewport width / height;
    // `world`: what the frame drew of the world (its clocks and water; null when not known).
    void record(const Player& player, std::span<const DumpActor> actors, float aspect, std::span<const uint32_t> eventsSent,
                const nlohmann::json& world = nullptr);
    const nlohmann::json& json() const { return json_; }
    void write(const std::string& path) const; // throws std::runtime_error

private:
    std::string cutsceneId_;
    int language_ = 0;
    int lastRecordedFrame_ = -1;
    std::vector<uint32_t> unrecordedEvents_;
    std::vector<locale::CineSubtitle> unrecordedSubtitles_; // decoded ahead of their frame
    nlohmann::json json_;
};

// Euler angles (x, y, z radians) of a rotation built as R = Rz * Ry * Rx, the stream's channel order (0x49C6F0 Quaternion_FromEuler);
// the columns are normalised first, so scale does not count.
glm::vec3 eulerXyzOfRotation(const glm::mat4& matrix);

} // namespace ou::cine
