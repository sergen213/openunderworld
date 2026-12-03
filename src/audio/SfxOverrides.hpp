// The editor's ambient sound emitter edits (formats::SfxMarkerOverride, docs/EDITOR_HOOKS.md "Sound emitter overrides")
// applied to a unit's parsed sfxmarkers. Header only: ou_audio does not link ou_formats; GameSound (ou_game_app) and the
// editor include it. With no override registry set (the game) nothing calls it.
#pragma once

#include <cmath>
#include <string>
#include <vector>

#include "audio/SoundPlex.hpp"
#include "formats/Overrides.hpp"

namespace ou::audio {

// Applies `o.sfxMarkers` to `markers` (audio::parseSfxMarkers of that unit). Returns what it skipped and why: an index
// past the list, a record whose id or position is not the override's original (made for other data), a trigger index
// past the marker's triggers.
inline std::vector<std::string> applySfxOverrides(std::vector<SfxMarker>& markers, const formats::UnitOverrides& o) {
    std::vector<std::string> skipped;
    for (const auto& [index, e] : o.sfxMarkers) {
        const std::string what = "sfxmarker " + std::to_string(index);
        if (index >= markers.size()) {
            skipped.push_back(what + ": the unit has " + std::to_string(markers.size()) + " markers");
            continue;
        }
        SfxMarker& m = markers[index];
        const bool same = m.id == e.id && std::abs(m.position.x - e.original[0]) < 0.01f &&
                          std::abs(m.position.y - e.original[1]) < 0.01f && std::abs(m.position.z - e.original[2]) < 0.01f;
        if (!same) {
            skipped.push_back(what + ": its record is not the one the override was made for (id / position differ)");
            continue;
        }
        if (e.position) m.position = {(*e.position)[0], (*e.position)[1], (*e.position)[2]};
        for (const auto& [t, r] : e.radius) {
            if (t >= m.triggers.size()) skipped.push_back(what + ": no trigger " + std::to_string(t));
            else m.triggers[t].radius = r;
        }
    }
    return skipped;
}

} // namespace ou::audio
