// Clustered light culling (docs/RENDERING.md "Light clusters"): which lights of the frame's table can reach each cell of a
// world-space grid around the camera. Its readers are the loops over the whole table, which all run where a ray hit
// something (sun.glsl ouRtLitTable, rt_indirect.comp directAt): on or off the screen, so the clusters are world cells, not
// view-frustum tiles. The raster draws take at most 6 lights an object from tru.exe's own list and have no such loop.
#pragma once

#include "render/ShaderTranslate.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>

namespace ou::render {

struct LightGrid {
    // sun.glsl kOuLightGrid / kOuLightCell. The extent is the GI probe volume's; all points outside it share one more cell.
    static constexpr glm::ivec3 kDim{16, 16, 8};
    static constexpr int kCells = kDim.x * kDim.y * kDim.z;
    static constexpr float kCell = 800.0f;

    glm::ivec4 origin{0};                // world cell of cells[0]
    std::vector<glm::uvec2> cells;       // x fastest; bit i = light i of the table (0-31 / 32-63); cells[kCells]: outside
    std::vector<glm::vec4> built;        // the registers `cells` was built from

    // The cells around `eye` for the light registers R0-R3 (original::fillLights) of the table's first `count` lights:
    // conservative against sun.glsl OU_DEFINE_LIGHT_AT (inside the radius about the apex, inside the cone). Colours are
    // left out (they flicker and fade), so a unit's fixed lights cost nothing until the camera enters another cell.
    // True if the cells changed.
    bool build(const sm3::FrameBlock& f, int count, glm::vec3 eye) {
        const glm::ivec4 first(glm::ivec3(glm::floor(eye / kCell)) - kDim / 2, 0);
        scratch_.clear();
        for (int i = 0; i < count; ++i)
            for (int r = 0; r < 4; ++r) scratch_.push_back(glm::make_vec4(f.lights[i * sm3::kLightRegs + r]));
        if (!cells.empty() && first == origin && scratch_ == built) return false;
        origin = first, built.swap(scratch_);
        cells.assign(size_t(kCells) + 1, glm::uvec2(0));
        // A point the shader's float arithmetic puts into this cell, or finds just inside the light, can lie this far out.
        constexpr float kSlack = 1.0f;
        const glm::vec3 half(kCell * 0.5f + kSlack);
        const float ball = glm::length(half);
        for (int i = 0; i < count; ++i) {
            const glm::vec4 *r = &built[size_t(i) * 4], &r2 = r[2], &r3 = r[3];
            const glm::vec3 apex(r[0]), dir(r[1]);
            const float reach = (1.0f - r2.z) / r2.x;                 // d * r2.x + r2.z < 1
            const float cosOuter = r3.x > 0 ? -r3.y / r3.x : -1.0f;   // cos * r3.x + r3.y > 0; points: no cone
            const bool cone = cosOuter > 0;                           // up to half a turn
            const float sinOuter = std::sqrt(std::max(1.0f - cosOuter * cosOuter, 0.0f));
            const auto cell = [&](float s) { return glm::ivec3(glm::floor(glm::clamp((apex + s) / kCell, -1e6f, 1e6f))) - glm::ivec3(first); };
            glm::ivec3 lo = cell(-reach - kSlack), hi = cell(reach + kSlack);
            if (glm::any(glm::lessThan(lo, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(hi, kDim))) cells[size_t(kCells)][i >> 5] |= 1u << (i & 31);
            lo = glm::max(lo, 0), hi = glm::min(hi, kDim - 1);
            for (int z = lo.z; z <= hi.z; ++z)
                for (int y = lo.y; y <= hi.y; ++y)
                    for (int x = lo.x; x <= hi.x; ++x) {
                        const glm::vec3 v = (glm::vec3(glm::ivec3(first) + glm::ivec3(x, y, z)) + 0.5f) * kCell - apex;
                        const glm::vec3 out = glm::max(glm::abs(v) - half, 0.0f);
                        if (glm::dot(out, out) >= reach * reach) continue;
                        if (cone) { // the cell's bounding sphere against the cone
                            const float along = glm::dot(v, dir), across = std::sqrt(std::max(glm::dot(v, v) - along * along, 0.0f));
                            if (along < -ball || cosOuter * across - sinOuter * along > ball) continue;
                        }
                        cells[size_t((z * kDim.y + y) * kDim.x + x)][i >> 5] |= 1u << (i & 31);
                    }
        }
        return true;
    }

    // sun.glsl ouLightsNear.
    glm::uvec2 at(glm::vec3 p) const {
        const glm::ivec3 c = glm::ivec3(glm::floor(p / kCell)) - glm::ivec3(origin);
        const bool outside = glm::any(glm::lessThan(c, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(c, kDim));
        return cells[size_t(outside ? kCells : (c.z * kDim.y + c.y) * kDim.x + c.x)];
    }

private:
    std::vector<glm::vec4> scratch_;
};

} // namespace ou::render
