#include "app/game/TestSuite.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>

namespace ou::app {
namespace fs = std::filesystem;
using nlohmann::json;

namespace {
struct Scenario {
    // Joined campaigns can exceed the compiler's constexpr loop limit for strlen.
    template<size_t N>
    constexpr Scenario(std::string_view id, const char (&jsonText)[N]) : name(id), contents(jsonText, N - 1) {}
    std::string_view name, contents;
};
constexpr Scenario scenarios[] = {
#include "Scenarios.inc"
};

bool puzzleScenario(std::string_view name) {
    if (name.starts_with("ch") || name.starts_with("prologue_") || name.starts_with("natla_")) return true;
    for (const auto extra : {"campaign_yacht", "carry_throw", "death_respawn", "gauntlet_move", "gauntlet_pillar", "grapple_swing",
                             "kraken_kill", "moving_markup", "push_block", "puzzle_pole_block_door", "rappel",
                             "save_load", "save_load_bedroom_doors", "treasure_urn", "urn_kick", "wall_run"})
        if (name == extra) return true;
    return false;
}

struct Scratch {
    fs::path dir;
    explicit Scratch(const fs::path& parent = fs::temp_directory_path()) {
        std::string pattern = (parent / "ou-tests-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("cannot create private test directory");
        dir = pattern;
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(dir, ec);
        if (ec) std::fprintf(stderr, "ou-game: test directory %s: %s\n", dir.c_str(), ec.message().c_str());
    }
};

// A fresh process per scenario, as in CTest. Never share the user's saves, settings or audio device.
int runCase(const fs::path& game, const fs::path& input, const fs::path& report, const std::string& hz,
            const std::string& renderer, const std::string& rt, bool draw) {
    const auto dir = input.parent_path();
    const pid_t pid = fork();
    if (pid < 0) throw std::runtime_error("cannot start scenario");
    if (!pid) {
        if (setenv("XDG_DATA_HOME", dir.c_str(), 1) || setenv("XDG_CONFIG_HOME", dir.c_str(), 1) ||
            setenv("SDL_AUDIO_DRIVER", "dummy", 1)) _exit(126);
        execl("/proc/self/exe", "ou-game", "--game-dir", game.c_str(), "--self-test", input.c_str(),
              "--self-test-report", report.c_str(), "--render-hz", hz.c_str(), "--renderer", renderer.c_str(),
              "--rt", rt.c_str(), "--no-vsync", "--no-overlay", "--no-movies", "--sync-loads", "--width", "320", "--height", "240",
              draw ? static_cast<char*>(nullptr) : "--no-audio", "--draw-last", static_cast<char*>(nullptr));
        _exit(127);
    }
    int status;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR) throw std::runtime_error("waiting for scenario failed");
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
} // namespace

// --self-test retains its original scenario-file meaning. Only a new path or a previous suite report is output.
bool suiteOutput(const fs::path& path) {
    if (path.extension() != ".json") return false;
    std::error_code ec;
    const auto st = fs::symlink_status(path, ec);
    if (st.type() == fs::file_type::not_found) return true;
    if (ec || !fs::is_regular_file(st)) return false;
    std::ifstream f(path);
    if (!f) return false;
    auto j = json::parse(f, nullptr, false);
    return j.is_object() && j.contains("ou_test_suite") && j["ou_test_suite"] == 1 &&
           j.contains("results") && j["results"].is_array() && !j.contains("steps");
}

int runSuite(const fs::path& gameDir, const fs::path& output, bool puzzles, const std::string& rate,
             const std::string& renderer, const std::string& rt) try {
    if (!suiteOutput(output)) throw std::runtime_error("specify a new .json path or a previous suite report");
    Scratch stage(output.parent_path());
    const auto selected = [puzzles](const Scenario& s) { return !puzzles || puzzleScenario(s.name); };
    const size_t total = std::count_if(std::begin(scenarios), std::end(scenarios), selected);
    json suite = {{"ou_test_suite", 1}, {"suite", puzzles ? "puzzles" : "gameplay"}, {"render_hz", rate},
                  {"simulation_hz", 60}, {"renderer", renderer}, {"rt_requested", rt}, {"planned", total},
                  {"campaign_parity_verified", false}, {"results", json::array()}};
    size_t failures = 0;
    for (const auto& s : scenarios) {
        if (!selected(s)) continue;
        Scratch scratch;
        const auto input = scratch.dir / (std::string(s.name) + ".json"), report = scratch.dir / "result.json";
        {
            std::ofstream file(input);
            file.exceptions(std::ios::failbit | std::ios::badbit);
            file << s.contents;
            file.close();
        }
        const auto start = std::chrono::steady_clock::now();
        const bool draw = s.name == "engine" || rate == "uncapped" || renderer == "vulkan";
        const int code = runCase(gameDir, input, report, rate, renderer, rt, draw);
        const auto elapsed = std::chrono::steady_clock::now() - start;
        std::ifstream in(report);
        auto result = json::parse(in, nullptr, false);
        std::string reason;
        if (!result.is_object() || !result.contains("steps") || result["steps"].empty()) {
            result = json::object();
            reason = code == 77 ? "display or renderer unavailable" : "no scenario report";
        } else {
            for (const auto& step : result["steps"])
                if (!step.at("passed").get<bool>()) {
                    reason = step.at("detail").get<std::string>();
                    break;
                }
            if (reason.empty() && (code || !result.at("passed").get<bool>())) reason = "scenario failed";
        }
        const auto def = json::parse(s.contents);
        if (reason.empty() && def.at("steps").size() != result.at("steps").size()) reason = "incomplete scenario";
        if (reason.empty() && !result.at("script_failures").empty()) {
            const auto& fault = result.at("script_failures").front();
            reason = "handler stopped for uid " + fault.at("uid").dump() + ": " + fault.at("reason").get<std::string>();
        }
        if (reason.empty() && draw && result.at("timing").at("drawn") == 0) reason = "no gameplay frames drawn";
        if (reason.empty() && (rt == "shadows" || rt == "full") && !result.at("rt_active").get<bool>())
            reason = "requested ray tracing inactive";
        result.erase("file");
        result["puzzle_id"] = s.name;
        result["chapter"] = def.value("chapter", "shared");
        result["execution_ms"] = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
        result["exit_code"] = code;
        result["failure_reason"] = reason;
        result["expectations_passed"] = result.value("passed", false);
        result["passed"] = reason.empty();
        result["render_hz"] = rate;
        const bool stepFixtures = std::ranges::any_of(def.at("steps"), [](const auto& step) { return step.contains("fixtures"); });
        result["evidence"] = def.contains("fixtures") || stepFixtures || !result.value("fixtures", json::array()).empty() ||
                             def.contains("spawn") || def.contains("chart_spawn") || def.contains("chart_state") ? "fixture"
                             : def.contains("start_chapter") ? "chapter_input" : "local_input";
        suite["results"].push_back(std::move(result));
        failures += !reason.empty();
        if (code == 77) break;
    }
    suite["failed"] = failures;
    suite["executed"] = suite["results"].size();
    suite["not_run"] = total - suite["results"].size();
    suite["passed"] = failures == 0 && total > 0 && suite["results"].size() == total;
    const auto staged = stage.dir / "report.json";
    std::ofstream out(staged);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out << suite.dump(2) << '\n';
    out.close();
    if (!suiteOutput(output)) throw std::runtime_error("output changed during test run");
    fs::rename(staged, output);
    std::printf("ou-game: %zu of %zu scenarios failed (%s)\n", failures, suite["results"].size(), output.c_str());
    return suite.at("passed").get<bool>() ? 0 : 1;
} catch (const std::exception& e) {
    std::fprintf(stderr, "ou-game suite %s: %s\n", output.c_str(), e.what());
    return 2;
}

} // namespace ou::app
