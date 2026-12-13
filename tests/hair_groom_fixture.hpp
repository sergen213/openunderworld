// Header-only stand-in for src/hair/Groom.hpp (owned by the Groom slice) with the agreed field names, plus a synthetic
// test groom. shortcut: only the fields the solver reads; delete the struct part once hair/Groom.hpp is merged and keep
// makeTestGroom (it only uses contract fields).
#pragma once
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
#include <glm/glm.hpp>

#if __has_include("hair/Groom.hpp")
#include "hair/Groom.hpp"
#else
namespace ou::hair {
inline constexpr uint32_t kMaxInfluences = 16;
struct SimParams {
    float damping = 0.06f, localStiffness = 0.9f, globalStiffness = 0.05f, globalRange = 0.3f, lengthStiffness = 1.0f,
          gravity = 3100.0f, vspCoeff = 0.6f, vspAccelThreshold = 9500.0f, friction = 0.3f, drag = 6.0f, buoyancy = 0.9f;
    int localIterations = 3, lengthIterations = 3;
    float windScale = 1.0f, wetScale = 1.0f, collisionMargin = 1.0f;
};
struct Material {
    glm::vec3 baseColorSrgb{0.2f, 0.12f, 0.07f};
    float melanin = 0.8f, redness = 0.3f, rootDarken = 0.2f, tipLighten = 0.1f, roughnessR = 0.25f, shift = 0.05f,
          thicknessRoot = 0.08f, thicknessTip = 0.02f, wetDarken = 0.4f;
};
struct Collider {
    enum class Kind : uint8_t { Sphere, Capsule } kind = Kind::Capsule;
    int32_t bone = 0;
    int32_t bone1 = -1;
    glm::vec3 p0{0}, p1{0};
    float radius = 0;
    uint32_t groupMask = ~0u;
    std::string name;
};
struct Group {
    std::string name;
    uint32_t pointsPerStrand = 16;
    uint32_t guideCount() const { return pointsPerStrand ? uint32_t(restPositions.size() / pointsPerStrand) : 0; }
    std::vector<glm::vec4> restPositions;
    std::vector<uint8_t> influenceCount;
    std::vector<uint16_t> influenceBone;
    std::vector<float> influenceWeight;
    std::vector<int32_t> rootTriangle;
    std::vector<glm::vec2> rootBarycentric;
    uint32_t followPerGuide = 0;
    std::vector<glm::vec4> followRootOffsets;
    float followTipSpread = 0.5f, followCurl = 0;
    SimParams sim;
    Material material;
};
struct Groom {
    uint32_t version = 1;
    std::string name;
    std::vector<Group> groups;
    std::vector<Collider> colliders;
    uint32_t skeletonBones = 0;
};
} // namespace ou::hair
#endif

namespace ou::hair::test {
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
