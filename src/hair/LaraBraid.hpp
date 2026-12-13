// hair::LaraBraid — the braid hair style (config graphics.hair_style "braid", docs/hair/BRAID.md): Lara's generated groom
// with the ponytail group replaced by a 3-strand braid. The braid group's guides are its centre line (a rope draped from
// the tie down her back, length / taper measured from the Doppelgaenger's own braid); the follow strands plait around them
// in the follow pass (Group::followBraid, hair_common.glsl hairBraidOffset), so the plait can swing but never unravels.
// Like LaraGroom, nothing derived from game data is stored: same game files + same parameters -> identical groom bytes.
#pragma once

#include "hair/Groom.hpp"
#include "hair/LaraGroom.hpp"

#include <string_view>

namespace ou::hair {

// assets/hair/lara_braid.json, embedded at build time.
std::string_view defaultLaraBraidParams();

// The braid group for `src`, draped against `colliders` (those whose groupMask has bit `groupIndex`). Throws
// std::runtime_error on malformed parameters.
Group buildLaraBraid(const LaraHairSource& src, std::span<const Collider> colliders, uint32_t groupIndex,
                     std::string_view braidParams = defaultLaraBraidParams());

// generateLaraGroom(src, groomParams) with its "ponytail" group replaced by buildLaraBraid (same index: colliders and
// presets apply unchanged). Throws std::runtime_error like generateLaraGroom.
Groom generateLaraBraidGroom(const LaraHairSource& src, std::string_view braidParams = defaultLaraBraidParams(),
                             std::string_view groomParams = defaultLaraGroomParams());

} // namespace ou::hair
