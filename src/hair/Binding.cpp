// hair::Binding (docs/hair/SKELETAL_BINDING.md).
#include "hair/Binding.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace ou::hair {

void rebind(Groom& g, std::span<const glm::vec3> fromBind, std::span<const glm::vec3> toBind) {
    auto delta = [&](uint32_t b) { return b < fromBind.size() && b < toBind.size() ? toBind[b] - fromBind[b] : glm::vec3(0); };
    for (auto& gr : g.groups)
        for (uint32_t s = 0; s < gr.guideCount(); ++s) {
            glm::vec3 d(0);
            for (uint32_t j = 0; j < gr.influenceCount[s]; ++j)
                d += gr.influenceWeight[size_t(s) * kMaxInfluences + j] * delta(gr.influenceBone[size_t(s) * kMaxInfluences + j]);
            if (d == glm::vec3(0)) continue;
            for (auto& p : gr.strand(s)) p += glm::vec4(d, 0);
        }
    for (auto& c : g.colliders) {
        c.p0 += delta(uint32_t(c.bone));
        c.p1 += delta(uint32_t(c.bone1 >= 0 ? c.bone1 : c.bone));
    }
}

std::vector<std::string> bindToSkeleton(Groom& g, std::span<const glm::vec3> boneBind) {
    if (!g.boneBind.empty() && g.boneBind.size() == boneBind.size()) rebind(g, g.boneBind, boneBind);
    g.boneBind.assign(boneBind.begin(), boneBind.end());
    g.skeletonBones = uint32_t(boneBind.size());
    return validate(g);
}

void bindNearestBones(Group& gr, std::span<const glm::vec3> boneBind, std::span<const uint16_t> candidates, uint32_t maxInfluences, float cutoff) {
    const uint32_t n = gr.guideCount();
    maxInfluences = std::clamp(maxInfluences, 1u, kMaxInfluences);
    gr.influenceCount.assign(n, 1);
    gr.influenceBone.assign(size_t(n) * kMaxInfluences, 0);
    gr.influenceWeight.assign(size_t(n) * kMaxInfluences, 0);
    std::vector<std::pair<float, uint16_t>> d;
    for (uint32_t s = 0; s < n; ++s) {
        const glm::vec3 root(gr.strand(s)[0]);
        d.clear();
        for (const uint16_t b : candidates)
            if (b < boneBind.size()) d.push_back({glm::length(root - boneBind[b]), b});
        if (d.empty()) { gr.influenceWeight[size_t(s) * kMaxInfluences] = 1; continue; }
        std::sort(d.begin(), d.end()); // distance, then bone index: deterministic
        const float limit = d[0].first * cutoff + 1e-3f;
        uint32_t c = 0;
        float sum = 0;
        for (; c < std::min<uint32_t>(maxInfluences, uint32_t(d.size())) && d[c].first <= limit; ++c) {
            const float w = 1.0f / ((d[c].first + 1.0f) * (d[c].first + 1.0f));
            gr.influenceBone[size_t(s) * kMaxInfluences + c] = d[c].second;
            gr.influenceWeight[size_t(s) * kMaxInfluences + c] = w;
            sum += w;
        }
        for (uint32_t j = 0; j < c; ++j) gr.influenceWeight[size_t(s) * kMaxInfluences + j] /= sum;
        gr.influenceCount[s] = uint8_t(c);
    }
}

glm::vec3 closestOnTriangle(const glm::vec3& p, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, glm::vec2& bary) {
    // Ericson, Real-Time Collision Detection 5.1.5 (Voronoi regions).
    const glm::vec3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) return bary = {0, 0}, a;
    const glm::vec3 bp = p - b;
    const float d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) return bary = {1, 0}, b;
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) { const float v = d1 / (d1 - d3); return bary = {v, 0}, a + v * ab; }
    const glm::vec3 cp = p - c;
    const float d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) return bary = {0, 1}, c;
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) { const float w = d2 / (d2 - d6); return bary = {0, w}, a + w * ac; }
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) {
        const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return bary = {1 - w, w}, b + w * (c - b);
    }
    const float den = 1.0f / (va + vb + vc), v = vb * den, w = vc * den;
    return bary = {v, w}, a + ab * v + ac * w;
}

float bindRootsToTriangles(Group& gr, std::span<const glm::vec3> verts, std::span<const glm::uvec3> tris) {
    const uint32_t n = gr.guideCount();
    gr.rootTriangle.assign(n, -1);
    gr.rootBarycentric.assign(n, glm::vec2(0));
    float worst = 0;
    for (uint32_t s = 0; s < n; ++s) {
        const glm::vec3 root(gr.strand(s)[0]);
        float best = std::numeric_limits<float>::max();
        for (size_t t = 0; t < tris.size(); ++t) {
            const auto& tr = tris[t];
            if (tr.x >= verts.size() || tr.y >= verts.size() || tr.z >= verts.size()) continue;
            glm::vec2 bc;
            const float d = glm::length(closestOnTriangle(root, verts[tr.x], verts[tr.y], verts[tr.z], bc) - root);
            if (d < best) best = d, gr.rootTriangle[s] = int32_t(t), gr.rootBarycentric[s] = bc;
        }
        if (gr.rootTriangle[s] >= 0) worst = std::max(worst, best);
    }
    return worst;
}

glm::vec3 skinPoint(const Group& gr, uint32_t guide, const glm::vec3& p, std::span<const glm::mat4> palette) {
    glm::vec3 out(0);
    for (uint32_t j = 0; j < gr.influenceCount[guide]; ++j) {
        const uint16_t b = gr.influenceBone[size_t(guide) * kMaxInfluences + j];
        const float w = gr.influenceWeight[size_t(guide) * kMaxInfluences + j];
        out += w * glm::vec3(palette[b] * glm::vec4(p, 1));
    }
    return out;
}

} // namespace ou::hair
