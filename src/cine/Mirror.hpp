// Cutscene mirrors (docs/formats/CINEMATICS.md "Mirrors and monitors"): the glass plane from the co_mirror_rig's bones and the
// reflection strength by Lara's distance to it, as tru.exe's MonitorDrawable in mirror mode. The renderer draws the reflection
// (render::MonitorView). Camera-mode monitors: the picture's handedness.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "scene/Assets.hpp"

namespace ou::cine {

struct MirrorPlane {
    std::array<glm::vec3, 4> corners; // A, B, C, D of the glass quad
    glm::vec3 normal{0.0f, 0.0f, 1.0f};
    glm::vec3 point{0.0f}; // on the plane: the rig's bone 0
    glm::vec4 plane{0.0f}; // (normal, -normal . point)
};

// tru.exe 0x6D1450 MirrorMonitor_BuildQuadAndPlane: bones 1, 2, 3 are corners A, B, C of the glass, D = A + C - B;
// normal = normalize(cross(D - A, B - A)); the plane goes through bone 0. Needs 4 world-space bone matrices.
inline MirrorPlane mirrorPlane(std::span<const glm::mat4> rigBones) {
    MirrorPlane m;
    const glm::vec3 a(rigBones[1][3]), b(rigBones[2][3]), c(rigBones[3][3]);
    m.corners = {a, b, c, a + c - b};
    m.normal = glm::normalize(glm::cross(m.corners[3] - a, b - a));
    m.point = glm::vec3(rigBones[0][3]);
    m.plane = glm::vec4(m.normal, -glm::dot(m.normal, m.point));
    return m;
}

// tru.exe 0x6D0CC0 MirrorMonitor_SetSurfaceParams: full strength while Lara's bone 1 is within fadeNear of the plane, none beyond fadeFar.
inline float mirrorOpacity(const MirrorPlane& m, glm::vec3 laraBone1, float maxOpacity, float fadeNear, float fadeFar) {
    const float distance = std::abs(glm::dot(m.normal, laraBone1 - m.point));
    const float fade = fadeFar > fadeNear ? std::clamp((distance - fadeNear) / (fadeFar - fadeNear), 0.0f, 1.0f) : distance > fadeFar ? 1.0f : 0.0f;
    return maxOpacity * (1.0f - fade);
}

// A camera-mode monitor (the yacht laptop) films the scene through a unit camera record (Unit +0x130 / +0x134): tru.exe 0x6D1680 copies the
// record unchanged into the camera matrix, so its row 0 is the picture's right. The records are left-handed (row 0 = row 1 (up) x row 2 (look);
// the gameplay camera's right is look x up), so tru.exe's picture is the mirror image of a camera built from the look and up rows.
inline bool recordMirrorsPicture(const std::array<float, 16>& r) {
    const glm::vec3 right(r[0], r[1], r[2]), up(r[4], r[5], r[6]), look(r[8], r[9], r[10]);
    return glm::dot(right, glm::cross(up, look)) > 0.0f;
}

// Mirrors the picture a monitor's screen submeshes `picture` show: u -> 1 - u on the vertices they draw, as sampling a left-right flipped
// render target. A vertex another submesh also draws is copied first (with its skin / bend entry), so that one keeps its texture.
inline void mirrorPictureU(scene::MeshData& m, std::span<const size_t> picture) {
    std::vector<uint8_t> use(m.vertices.size()); // bit 0: a picture submesh draws it, bit 1: another one
    for (size_t s = 0; s < m.submeshes.size(); ++s) {
        const uint8_t bit = std::ranges::find(picture, s) != picture.end() ? 1 : 2;
        for (uint32_t k = m.submeshes[s].firstIndex; k < m.submeshes[s].firstIndex + m.submeshes[s].indexCount; ++k) use[m.indices[k]] |= bit;
    }
    std::vector<uint32_t> copy(m.vertices.size(), UINT32_MAX);
    std::vector<bool> flip(m.vertices.size());
    for (const size_t s : picture)
        for (uint32_t k = m.submeshes[s].firstIndex; k < m.submeshes[s].firstIndex + m.submeshes[s].indexCount; ++k) {
            uint32_t& i = m.indices[k];
            if (use[i] == 3) {
                if (copy[i] == UINT32_MAX) {
                    copy[i] = uint32_t(m.vertices.size());
                    m.vertices.push_back(m.vertices[i]);
                    if (!m.skin.empty()) m.skin.push_back(m.skin[i]);
                    if (!m.bend.empty()) m.bend.push_back(m.bend[i]);
                    flip.push_back(false);
                }
                i = copy[i];
            }
            if (!flip[i]) flip[i] = true, m.vertices[i].uv[0] = 1.0f - m.vertices[i].uv[0];
        }
    m.key = 0; // no longer the content its key named
}

} // namespace ou::cine
