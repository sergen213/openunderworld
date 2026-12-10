// Cutscene mirrors (docs/formats/CINEMATICS.md "Mirrors and monitors"): the glass plane from the co_mirror_rig's bones and the
// reflection strength by Lara's distance to it, as tru.exe's MonitorDrawable in mirror mode. The renderer draws the reflection
// (render::MonitorView).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <span>

#include <glm/glm.hpp>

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

} // namespace ou::cine
