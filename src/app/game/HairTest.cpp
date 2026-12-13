#include "app/game/HairTest.hpp"

#include <cstdio>
#include <fstream>

#include <nlohmann/json.hpp>

namespace ou::app::hairtest {

int run(const Request& r) {
    const bool bench = r.kind == Kind::Benchmark;
    const auto& g = r.gfx;
    nlohmann::json j = {
        {"test", bench ? "hair_benchmark" : "hair_selftest"},
        {"status", "not implemented"},
        {"pass", nullptr},
        {"expected", nullptr},
        {"actual", nullptr},
        {"level", r.level},
        {"renderer", r.renderer},
        {"groom", r.groom.string()},
        {"gpu", nullptr},
        {"driver", nullptr},
        {"settings",
         {{"hair", std::string(config::kHairQualities[size_t(g.hair) % config::kHairQualities.size()])},
          {"sim_rate", g.hairSimRate}, {"iterations", g.hairIterations}, {"thickness", g.hairThickness},
          {"collision", g.hairCollision ? "sdf" : "capsules"}, {"transparency", g.hairTransparency ? "blended" : "opaque"},
          {"shadows", g.hairShadows == 0 ? "off" : g.hairShadows == 1 ? "map" : "deep"}, {"wind", g.hairWind},
          {"wetness", g.hairWetness}, {"rt", g.hairRt}, {"budget_ms", g.hairBudgetMs}}},
        {"timings", nlohmann::json::object()},
        {"memory", nlohmann::json::object()},
    };
    std::ofstream out(r.report);
    out << j.dump(2) << "\n";
    if (!out) {
        std::fprintf(stderr, "ou-game: cannot write %s\n", r.report.string().c_str());
        return 1;
    }
    std::fprintf(stderr, "ou-game: %s: not implemented yet (report %s)\n", bench ? "--benchmark-hair" : "--self-test-hair",
                 r.report.string().c_str());
    return 77;
}

} // namespace ou::app::hairtest
