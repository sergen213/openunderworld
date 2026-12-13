// hair::LaraGroom — Lara's strand groom, generated at runtime from the game's own hair mesh (docs/hair/LARA_GROOM.md
// "Generated groom"). Nothing derived from game data is stored in the repository: the generator reads the outfit DRM
// (cap / cards / tie submeshes, skeleton) and applies authored parameters (assets/hair/lara_groom.json, our own data).
// Same game files + same parameters -> identical groom bytes.
#pragma once

#include "hair/Groom.hpp"

#include <glm/glm.hpp>

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace ou::cdc { class BigfileSet; }

namespace ou::hair {

// One hair part of the outfit model, bind-pose model space (game units, +Z up, facing -Y).
struct LaraHairMesh {
    std::vector<glm::vec3> pos;
    std::vector<glm::vec2> uv;
    std::vector<std::array<uint16_t, 4>> bone;
    std::vector<std::array<uint8_t, 4>> weight;   // sum 255
    std::vector<glm::uvec3> tris;
};

struct LaraHairSource {
    std::string outfit;                           // object name, e.g. "lara_casual"
    std::vector<glm::vec3> boneBind;              // bind positions of the outfit skeleton (153 bones with the hair chains)
    std::vector<int32_t> boneParent;
    LaraHairMesh cap, cards, tie, head;           // head = face / neck skin (previews and proxy checks), not hair
    uint32_t cardTexWidth = 0, cardTexHeight = 0; // the cards' colour + coverage texture (RGBA8, V = 0 at the root), or empty
    std::vector<uint8_t> cardTexture;
};

// Outfit objects that carry Lara's hair (docs/hair/LARA_GROOM.md "One hairstyle for every outfit").
const std::vector<std::string>& laraOutfits();

// Reads `pc-w\<outfit>.drm` through the engine's DRM scene reader. Throws std::runtime_error when the outfit or its hair
// submeshes are missing.
LaraHairSource loadLaraHairSource(const cdc::BigfileSet& bigfile, const std::string& outfit);

// The authored parameters shipped with the engine (assets/hair/lara_groom.json, embedded at build time).
std::string_view defaultLaraGroomParams();

// Builds the groom (groups scalp, ponytail, front_locks, flyaways; colliders; presets) bound to the source skeleton.
// Throws std::runtime_error on malformed parameters or when the result fails validate().
Groom generateLaraGroom(const LaraHairSource& src, std::string_view paramsJson = defaultLaraGroomParams());

} // namespace ou::hair
