#pragma once

#include "game/Game.hpp"
#include "render/Renderer.hpp"
#include <fstream>
#include <nlohmann/json.hpp>

namespace ou::app {

// --puzzle-log FILE --report-objects UID,...  Records the live game, including failed attempts.
class PuzzleInspect {
public:
    PuzzleInspect(game::World& world, std::vector<int32_t> ids, const std::filesystem::path& path);
    ~PuzzleInspect();
    PuzzleInspect(const PuzzleInspect&) = delete;
    PuzzleInspect& operator=(const PuzzleInspect&) = delete;
    bool tick(const game::Actions& input, const std::vector<std::string>& sounds);
    std::vector<render::DebugLine> lines;
    std::vector<std::string> overlay;

private:
    game::World& world_;
    decltype(script::Runtime::onCall) previousCall_;
    decltype(script::Runtime::onEvent) previousEvent_;
    decltype(game::World::onEngagement) previousEngagement_;
    std::vector<int32_t> ids_;
    std::ofstream out_;
    nlohmann::json calls_ = nlohmann::json::array(), engagements_ = nlohmann::json::array(), events_ = nlohmann::json::array();
    std::map<int32_t, glm::vec3> last_;
    bool watches(int32_t uid) const;
    void line(glm::vec3 a, glm::vec3 b, uint32_t color);
    void cross(glm::vec3 p, float radius, uint32_t color);
};

} // namespace ou::app
