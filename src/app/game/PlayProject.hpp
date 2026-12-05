// `ou-game --project DIR`: an OpenUnderworld Editor project played by the standalone game (docs/EDITOR_HOOKS.md
// "Playing a project"). Its levels/<unit>.json overrides are published as the editor publishes them
// (formats::setUnitOverrides) and its levels/<unit>.graph.json event graphs run in a game::graph::GraphRuntime on
// World::onScriptTick, so what Play in the editor shows plays here. Without --project nothing of this runs.
#pragma once

#include "cdc/Cdc.hpp"
#include "game/EventGraph.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace ou::app {

struct PlayProject {
    std::string name;                     // project.json "name"
    std::string id;                       // "<name> <16 hex>": the name and a fingerprint of levels/ (saves record it)
    size_t levels = 0;                    // override documents published
    size_t animObjects = 0;               // objects with animation overrides (anim/<object>.json) published
    std::vector<game::graph::Graph> graphs;
};

// Reads DIR/project.json (schema "ou-editor-project"), every levels/<unit>.json (formats::loadOverrides) and
// levels/<unit>.graph.json (game::graph::fromJson), then publishes the overrides. Throws std::runtime_error naming the
// file on anything malformed (nothing is published then).
PlayProject loadPlayProject(const std::filesystem::path& dir, const cdc::BigfileSet& bigfile);

} // namespace ou::app
