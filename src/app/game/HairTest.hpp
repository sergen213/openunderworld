// ou-game --self-test-hair / --benchmark-hair (docs/hair/ENGINE_ARCHITECTURE.md §2.9, docs/hair/TEST_RESULTS.md): strand
// hair checks and timings on Lara's outfit model with the game's renderer, written as a JSON report (spec §33 fields).
// Exit codes: 0 every check passed, 1 a check failed, 77 skipped / not runnable (no game data, display or Vulkan, or a
// check could not measure: e.g. hair readback unavailable).
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

#include "config/Config.hpp"

namespace ou::app::hairtest {

enum class Kind { SelfTest, Benchmark };

struct Request {
    Kind kind = Kind::SelfTest;
    std::filesystem::path report;   // REPORT.json
    std::filesystem::path gameDir;  // --game-dir
    uint32_t specMask = 0;          // bigfile language mask (locale::specMask of the game language)
    std::string level;              // --level: recorded only (the runner draws Lara's outfit model alone)
    std::string renderer;           // --renderer
    std::filesystem::path groom;    // --hair-groom (dev): a groom file instead of the generated one
    config::GraphicsSettings gfx;   // resolved graphics settings (the quality under test; original -> high)
    int width = 1280, height = 720; // --width / --height
    int frames = 0;                 // --frames: benchmark frames per phase (0 = 600)
    bool strictBudget = false;      // --hair-strict-budget: a GPU time over the preset budget fails (else warns)
};

// Runs the request and writes its report; returns the process exit code.
int run(const Request& r);

} // namespace ou::app::hairtest
