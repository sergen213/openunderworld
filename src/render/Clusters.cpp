#include "render/Clusters.hpp"

#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>

namespace ou::render {

void buildClusters(std::span<const scene::Vertex> vertices, std::span<const uint32_t> indices, std::vector<Cluster>& out) {
    const size_t triangles = indices.size() / 3;
    auto position = [&](size_t i) { return glm::make_vec3(vertices[indices[i]].position); };
    for (size_t first = 0; first < triangles; first += kClusterTriangles) {
        const size_t begin = first * 3, end = std::min(triangles, first + kClusterTriangles) * 3;
        glm::vec3 lo = position(begin), hi = lo, axis(0.0f), normals[kClusterTriangles];
        size_t n = 0;
        for (size_t i = begin; i < end; i += 3) {
            const glm::vec3 a = position(i), b = position(i + 1), c = position(i + 2), normal = glm::cross(b - a, c - a);
            lo = glm::min(lo, glm::min(a, glm::min(b, c))), hi = glm::max(hi, glm::max(a, glm::max(b, c)));
            if (const float l = glm::length(normal); l > 0) axis += normals[n++] = normal / l; // no area: no pixel, no side
        }
        const glm::vec3 center = 0.5f * (lo + hi);
        float radius = 0, cutoff = 1;
        for (size_t i = begin; i < end; ++i) radius = std::max(radius, glm::distance(center, position(i)));
        if (const float l = glm::length(axis); l > 0) {
            axis /= l;
            float widest = 1;
            for (size_t i = 0; i < n; ++i) widest = std::min(widest, glm::dot(axis, normals[i]));
            // Past ~84 degrees no eye outside the sphere sees only back faces; the slack covers the rounding above.
            if (widest > 0.1f) cutoff = std::min(1.0f, std::sqrt(1 - widest * widest) + 1e-3f);
        }
        Cluster& k = out.emplace_back();
        const glm::vec3 extent = 0.5f * (hi - lo);
        for (int i = 0; i < 3; ++i) k.center[i] = center[i], k.extent[i] = extent[i], k.axis[i] = axis[i];
        k.radius = radius * 1.0001f, k.coneCutoff = cutoff, k.visible = 0;
    }
}

} // namespace ou::render
