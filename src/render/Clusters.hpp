// Triangle clusters of a submesh for GPU culling (docs/RENDERING.md "Culling"): consecutive runs of its index list, so
// what survives keeps the submesh's triangle order.
#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "scene/Assets.hpp"

namespace ou::render {

inline constexpr uint32_t kClusterTriangles = 64;

// cull.comp `Cluster` (std430, mesh space).
struct Cluster {
    float center[3], radius;    // box centre; bounding sphere around it
    float extent[3], coneCutoff; // half box; 1 = no cone
    // Every triangle is a back face seen from `eye` when dot(center - eye, axis) >= coneCutoff |center - eye| + radius.
    float axis[3];
    uint32_t visible; // written by the GPU: passed the last frame's occlusion test
};
static_assert(sizeof(Cluster) == 48);

inline uint32_t clusterCount(uint32_t indexCount) { return (indexCount / 3 + kClusterTriangles - 1) / kClusterTriangles; }
// Appends the clusters of `indices` (a submesh's range, counter-clockwise front faces).
void buildClusters(std::span<const scene::Vertex> vertices, std::span<const uint32_t> indices, std::vector<Cluster>& out);

} // namespace ou::render
