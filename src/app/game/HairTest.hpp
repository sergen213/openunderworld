// ou-game --self-test-hair / --benchmark-hair (docs/hair/ENGINE_ARCHITECTURE.md §2.9): strand hair checks and timings
// on a real level, written as a JSON report (spec §33 fields). Exit codes: 0 pass, 1 fail, 77 skipped / not runnable.
#pragma once

#include <filesystem>
#include <string>

#include "config/Config.hpp"

namespace ou::app::hairtest {

enum class Kind { SelfTest, Benchmark };

struct Request {
    Kind kind = Kind::SelfTest;
    std::filesystem::path report;   // REPORT.json
    std::string level;              // --level, "" = the runner's default
    std::string renderer;           // --renderer
    std::filesystem::path groom;    // --hair-groom (dev): a groom file instead of the built-in one
    config::GraphicsSettings gfx;   // resolved graphics settings (the quality under test)
};

// Runs the request and writes its report; returns the process exit code.
// shortcut: wave 1 writes a "not implemented" report and skips (77); the level runner lands with the hair renderer.
int run(const Request& r);

} // namespace ou::app::hairtest
