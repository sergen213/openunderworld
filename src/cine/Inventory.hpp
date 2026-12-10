// Cutscene inventory: every pc-w\cinstream stream (found through the units' cinematic tables), what starts it, its actors,
// and the full-screen Bink movies. Written as the TSVs in docs/formats/cinematics/ (`ou-asset cine-inventory`); columns
// and provenance: docs/formats/cinematics/README.md.
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>

namespace ou::cine {

struct Inventory {
    std::string streams, actors; // inventory.tsv, actors.tsv (header line + one row per stream / movie, per instance)
    size_t streamCount = 0, movieCount = 0, instances = 0, players = 0, fixInstances = 0, lights = 0, subtitles = 0, triggered = 0;
};
// Throws cdc::FormatError when the install is not readable or a stream does not parse.
Inventory inventory(const std::filesystem::path& gameDir);

} // namespace ou::cine
