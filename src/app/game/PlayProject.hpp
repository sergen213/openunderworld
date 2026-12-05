// `ou-game --project DIR`: an OpenUnderworld Editor project played by the standalone game (docs/EDITOR_HOOKS.md
// "Playing a project"). Its levels/<unit>.json overrides are published as the editor publishes them
// (formats::setUnitOverrides) and its levels/<unit>.graph.json event graphs run in a game::graph::GraphRuntime on
// World::onScriptTick, so what Play in the editor shows plays here. Without --project nothing of this runs.
//
// Every part of a project the game loads is one entry of kSections (PlayProject.cpp): a project section is added there
// with one line. `--project-watch` reads the project again when its files change (ProjectWatch).
#pragma once

#include "cdc/Cdc.hpp"
#include "game/EventGraph.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace ou::app {

struct PlayProject {
    std::string name;                     // project.json "name"
    std::string id;                       // "<name> <16 hex>": the name and a fingerprint of the sections' files (saves record it)
    size_t levels = 0;                    // override documents published
    size_t animObjects = 0;               // objects with animation overrides (anim/<object>.json) published
    std::vector<game::graph::Graph> graphs;
};

// Reads DIR/project.json (schema "ou-editor-project") and every section of the project (kSections), then publishes
// them. Throws std::runtime_error naming the file on anything malformed: nothing is published then, so a game that
// loads again keeps what it had.
PlayProject loadPlayProject(const std::filesystem::path& dir, const cdc::BigfileSet& bigfile);

// `--project-watch`: notices that the project's files changed and none was written in the last 150 ms (the editor writes
// a save's files one after the other).
class ProjectWatch {
public:
    explicit ProjectWatch(std::filesystem::path dir);
    // True when the files differ from the last taken() state (and stay so until taken()).
    bool changed();
    void taken(); // the changed state was handled (loaded, or refused): it is the baseline, not offered again until it changes
private:
    std::pair<std::string, std::filesystem::file_time_type> signature() const; // every file's name, size and mtime; the newest mtime
    std::filesystem::path dir_;
    std::string known_, pending_;
};

} // namespace ou::app
