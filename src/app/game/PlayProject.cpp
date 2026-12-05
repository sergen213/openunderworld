#include "app/game/PlayProject.hpp"

#include "anim/AnimOverrides.hpp"
#include "formats/Overrides.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <memory>
#include <sstream>
#include <stdexcept>

namespace ou::app {
namespace {
namespace fs = std::filesystem;

std::string readText(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    if (!f) throw std::runtime_error(p.string() + ": cannot read");
    return s.str();
}

// What a section reads: the project folder and the project being made. `read` hashes every file a section reads into
// the project id (FNV-1a 64 of name and bytes, in call order: a section reads its files in name order). A section's
// load throws on a malformed file and returns what publishes it; the publishes run only after every section loaded.
struct Ctx {
    const fs::path& dir;
    const cdc::BigfileSet& bigfile;
    PlayProject& project;
    uint64_t hash = 1469598103934665603ull;
    std::string read(const fs::path& p) {
        std::string text = readText(p);
        for (const char c : p.filename().string() + '\0' + text) hash = (hash ^ uint8_t(c)) * 1099511628211ull;
        return text;
    }
    std::vector<fs::path> files(const fs::path& sub, std::string_view ext = ".json") const { // regular files, name order
        std::vector<fs::path> out;
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(dir / sub, ec))
            if (e.is_regular_file() && e.path().extension() == ext) out.push_back(e.path());
        std::ranges::sort(out);
        return out;
    }
};
using Publish = std::function<void()>;

// levels/<unit>.json (the override documents) and levels/<unit>.graph.json (the event graphs).
Publish loadLevels(Ctx& c) {
    for (const auto& f : c.files("levels")) {
        const std::string text = c.read(f);
        if (f.stem().extension() != ".graph") continue;
        try {
            c.project.graphs.push_back(game::graph::fromJson(nlohmann::json::parse(text)));
        } catch (const std::exception& e) {
            throw std::runtime_error(f.string() + ": " + e.what());
        }
    }
    try {
        auto overrides = fs::is_directory(c.dir / "levels") ? formats::loadOverrides(c.dir / "levels") : decltype(formats::loadOverrides(c.dir)){};
        c.project.levels = overrides.size();
        return [&c, o = std::make_shared<decltype(overrides)>(std::move(overrides))] { formats::setUnitOverrides(c.bigfile, std::move(*o)); };
    } catch (const cdc::FormatError& e) {
        throw std::runtime_error(e.what());
    }
}

// animations/<object>.json: animation overrides (anim/AnimOverrides.hpp). Published even when empty, so a reload that
// removed the last file clears the edits.
Publish loadAnimations(Ctx& c) {
    const auto files = c.files("animations");
    for (const auto& f : files) c.read(f);
    anim::AnimOverrideSet set;
    if (!files.empty()) {
        std::vector<std::string> problems;
        set = anim::loadAnimOverrides((c.dir / "animations").string(), &problems);
        if (!problems.empty()) throw std::runtime_error((c.dir / "animations" / problems.front()).string());
    }
    c.project.animObjects = set.size();
    return [s = std::make_shared<anim::AnimOverrideSet>(std::move(set))] { anim::setAnimOverrides(std::move(*s)); };
}

// Every part of a project the game loads: add a line here for a new project section (a Publish is what makes it live).
constexpr Publish (*kSections[])(Ctx&) = {loadLevels, loadAnimations};
} // namespace

PlayProject loadPlayProject(const fs::path& dir, const cdc::BigfileSet& bigfile) {
    PlayProject p;
    const nlohmann::json pj = nlohmann::json::parse(readText(dir / "project.json"), nullptr, false);
    if (!pj.is_object() || pj.value("schema", "") != "ou-editor-project")
        throw std::runtime_error((dir / "project.json").string() + ": not an OpenUnderworld Editor project");
    p.name = pj.value("name", std::string());
    Ctx c{dir, bigfile, p};
    std::vector<Publish> publish;
    for (const auto load : kSections) publish.push_back(load(c));
    char hex[17];
    std::snprintf(hex, sizeof hex, "%016llx", (unsigned long long)c.hash);
    p.id = p.name + " " + hex;
    for (const auto& f : publish)
        if (f) f();
    return p;
}

// ---- ProjectWatch ---------------------------------------------------------------------------------------------------

ProjectWatch::ProjectWatch(fs::path dir) : dir_(std::move(dir)), known_(signature().first) {}

// shortcut: a file's size and mtime stand for its bytes; a rewrite of equal size within the filesystem's timestamp
// resolution is missed (the editor's saves differ in size or arrive a poll apart).
std::pair<std::string, fs::file_time_type> ProjectWatch::signature() const {
    std::string s;
    fs::file_time_type newest = fs::file_time_type::clock::now() - std::chrono::hours(1); // before any file
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir_, fs::directory_options::skip_permission_denied, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (it->is_directory(ec) && (name.starts_with('.') || name == "screenshots")) { // the editor's recovery copies, throwaway files
            it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec) || name.ends_with(".tmp") || name.ends_with(".bak")) continue; // a save in flight / the previous file
        const auto t = it->last_write_time(ec);
        newest = std::max(newest, t);
        s += it->path().string() + ' ' + std::to_string(it->file_size(ec)) + ' ' + std::to_string(t.time_since_epoch().count()) + '\n';
    }
    return {s, newest};
}

bool ProjectWatch::changed() {
    auto [now, newest] = signature();
    if (now == known_) return false;
    if (fs::file_time_type::clock::now() - newest < std::chrono::milliseconds(150)) return false; // a writer may still be at it
    pending_ = std::move(now);
    return true;
}

void ProjectWatch::taken() { known_ = std::move(pending_); }

} // namespace ou::app
