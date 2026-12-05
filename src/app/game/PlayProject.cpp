#include "app/game/PlayProject.hpp"

#include "anim/AnimOverrides.hpp"
#include "formats/Overrides.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace ou::app {
namespace {
std::string readText(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    if (!f) throw std::runtime_error(p.string() + ": cannot read");
    return s.str();
}
} // namespace

PlayProject loadPlayProject(const std::filesystem::path& dir, const cdc::BigfileSet& bigfile) {
    namespace fs = std::filesystem;
    PlayProject p;
    const nlohmann::json pj = nlohmann::json::parse(readText(dir / "project.json"), nullptr, false);
    if (!pj.is_object() || pj.value("schema", "") != "ou-editor-project")
        throw std::runtime_error((dir / "project.json").string() + ": not an OpenUnderworld Editor project");
    p.name = pj.value("name", std::string());
    // levels/ in name order: the overrides, the graphs, and the fingerprint of every file's bytes (FNV-1a 64)
    std::vector<fs::path> files;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir / "levels", ec))
        if (e.is_regular_file() && e.path().extension() == ".json") files.push_back(e.path());
    std::ranges::sort(files);
    uint64_t h = 1469598103934665603ull;
    for (const auto& f : files) {
        const std::string text = readText(f);
        for (const char c : f.filename().string() + '\0' + text) h = (h ^ uint8_t(c)) * 1099511628211ull;
        if (f.stem().extension() != ".graph") continue;
        try {
            p.graphs.push_back(game::graph::fromJson(nlohmann::json::parse(text)));
        } catch (const std::exception& e) {
            throw std::runtime_error(f.string() + ": " + e.what());
        }
    }
    // animations/<object>.json: animation overrides (anim/AnimOverrides.hpp), part of the fingerprint too
    std::vector<fs::path> animFiles;
    for (const auto& e : fs::directory_iterator(dir / "animations", ec))
        if (e.is_regular_file() && e.path().extension() == ".json") animFiles.push_back(e.path());
    std::ranges::sort(animFiles);
    for (const auto& f : animFiles)
        for (const char c : "animations/" + f.filename().string() + '\0' + readText(f)) h = (h ^ uint8_t(c)) * 1099511628211ull;
    anim::AnimOverrideSet animSet;
    if (!animFiles.empty()) {
        std::vector<std::string> problems;
        animSet = anim::loadAnimOverrides((dir / "animations").string(), &problems);
        if (!problems.empty()) throw std::runtime_error((dir / "animations" / problems.front()).string());
    }
    p.animObjects = animSet.size();
    char hex[17];
    std::snprintf(hex, sizeof hex, "%016llx", (unsigned long long)h);
    p.id = p.name + " " + hex;
    try {
        auto overrides = fs::is_directory(dir / "levels") ? formats::loadOverrides(dir / "levels") : decltype(formats::loadOverrides(dir)){};
        p.levels = overrides.size();
        formats::setUnitOverrides(bigfile, std::move(overrides));
    } catch (const cdc::FormatError& e) {
        throw std::runtime_error(e.what());
    }
    anim::setAnimOverrides(std::move(animSet)); // before the first World reads an object DRM
    return p;
}

} // namespace ou::app
