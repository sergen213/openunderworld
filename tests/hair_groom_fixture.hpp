// Synthetic test groom for the solver tests and the GPU parity harness (docs/hair/GPU_SIMULATION.md "Tolerances").
#pragma once
#include "hair/Groom.hpp"

#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>

namespace ou::hair::test {
// The solver parameters the tolerances were measured with, in hair::SimParams units: light damping, stiff local shape,
// a weak global pull, Earth gravity, VSP 0.6 above 3 g, air drag 1.5/s, strong buoyancy.
inline SimParams testSimParams()
{
    SimParams p;
    p.damping = 0.06f;
    p.localStiffness = 0.9f;
    p.globalStiffness = 0.05f;
    p.globalRange = 0.3f;
    p.lengthStiffness = 1.0f;
    p.gravity = 9.81f;                    // m/s²
    p.vspCoeff = 0.6f;
    p.vspAccelThreshold = 9500.0f / 3600; // 9500 units/s² as a per-1/60 s pseudo-acceleration
    p.friction = 0.3f;
    p.drag = 1.0f - std::exp(-1.5f / 60); // 1.5/s toward the air
    p.buoyancy = 0.9f;
    p.localIterations = 3;
    p.lengthIterations = 3;
    p.windScale = 1.0f;
    p.wetScale = 1.0f;
    p.collisionMargin = 1.0f;
    return p;
}

// Head (bone 1) sphere of radius 28 centred at (0, 0, 175); body capsule (bone 0) from z 100 to 140, radius 22.
// `guides` strands of 16 points, 4 units per segment, rooted on the back of the head (y < 0) and hanging down behind
// it, curving slightly outward; points 0 and 1 pinned. Each root is skinned to both bones (weights 0.7 / 0.3) so the
// influence blending is exercised. `horizontal` builds strands sticking straight out backwards instead.
inline Groom makeTestGroom(uint32_t guides = 64, uint32_t follow = 4, bool horizontal = false)
{
    Groom g;
    g.name = "synthetic";
    g.skeletonBones = 2;
    Group& gr = g.groups.emplace_back();
    gr.name = "ponytail";
    gr.pointsPerStrand = 16;
    gr.followPerGuide = follow;
    gr.followTipSpread = 0.5f;
    gr.sim = testSimParams();
    const glm::vec3 head(0, 0, 175);
    for (uint32_t s = 0; s < guides; ++s) {
        float a = (float(s) + 0.5f) / float(guides) * 2.4f - 1.2f; // around the back of the head
        float e = 0.15f * std::sin(float(s) * 1.7f);
        glm::vec3 dir = glm::normalize(glm::vec3(std::sin(a), -std::cos(a), e));
        glm::vec3 root = head + 30.0f * dir;
        glm::vec3 p = root;
        for (uint32_t i = 0; i < gr.pointsPerStrand; ++i) {
            gr.restPositions.push_back(glm::vec4(p, i < 2 ? 0.0f : 1.0f));
            glm::vec3 step = horizontal ? dir : glm::normalize(glm::vec3(0, 0, -1) + (0.6f - 0.03f * float(i)) * dir);
            p += 4.0f * step;
        }
        gr.influenceCount.push_back(2);
        for (uint32_t k = 0; k < kMaxInfluences; ++k) {
            gr.influenceBone.push_back(k == 0 ? 1 : 0);
            gr.influenceWeight.push_back(k == 0 ? 0.7f : k == 1 ? 0.3f : 0.0f);
        }
        for (uint32_t f = 0; f < follow; ++f) {
            float ang = float(f) * 2.399963f + float(s);
            gr.followRootOffsets.push_back(glm::vec4(1.2f * std::cos(ang), 0.0f, 1.2f * std::sin(ang), 0.5f));
        }
    }
    Collider headC;
    headC.kind = Collider::Kind::Sphere;
    headC.bone = 1;
    headC.p0 = head;
    headC.radius = 28;
    headC.name = "head";
    Collider body;
    body.kind = Collider::Kind::Capsule;
    body.bone = 0;
    body.p0 = glm::vec3(0, 0, 100);
    body.p1 = glm::vec3(0, 0, 140);
    body.radius = 22;
    body.name = "body";
    g.colliders = {headC, body};
    return g;
}
} // namespace ou::hair::test
