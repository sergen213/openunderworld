// GPU culling of the camera draws on the Vulkan backend (docs/RENDERING.md "Culling"): compute passes test each submesh's
// clusters and triangles and write the survivors' indices plus one indirect draw per submesh. Owned by VkRenderer
// (member cull_), which binds state and issues draw() where it drew the submesh itself.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

namespace ou::render::vkcull {

inline constexpr uint32_t kNone = UINT32_MAX; // DrawRef::cull: not in the culler, drawn whole
// The two-pass scheme: Early = what the last frame saw, then the depth pyramid of it, then Late = everything against the
// pyramid (list 0: all that is visible; list 1: of it what Early did not draw). Single = one pass without occlusion.
enum class Phase : uint32_t { Early, Late, Single };
enum DrawFlags : uint32_t {
    kBackfaces = 1, // drawn with back-face culling
    kBounds = 2,    // the clusters' boxes hold (not after updateVertices)
    kCone = 4,      // their normal cones too, and the model does not mirror
    kOccluder = 8,  // opaque: drawn by the early pass
};
struct Draw {
    glm::mat4 clip; // mesh space -> D3D clip space, as the draw's vertex shader
    glm::vec3 eye;  // mesh space
    VkDeviceAddress vertices, indices, clusters; // clusters: the submesh's first (render::Cluster)
    uint32_t firstIndex, indexCount, flags;
};
struct Stats { // triangles of the main view
    uint64_t frames = 0, submitted = 0, drawn = 0, late = 0;
    uint32_t lastSubmitted = 0, lastDrawn = 0; // the last retired frame, 0 = not culled
};

class Culler {
public:
    static constexpr uint32_t kFrames = 2; // = VkRenderer kFramesInFlight

    void init(VkPhysicalDevice gpu, VkDevice device, VkPipelineCache cache);
    void shutdown();
    bool ready() const { return device_ != VK_NULL_HANDLE; }
    // The scene's depth target changed (the device is idle).
    void setTarget(VkImageView depth, VkExtent2D extent, VkSampleCountFlagBits samples);
    // First call of a frame, after its fence.
    void beginFrame(uint32_t frameIndex);

    // One view at a time: its draws, then its passes; the next view reuses the lists once this one is drawn.
    void beginView();
    uint32_t add(const Draw& d); // its slot, kNone when the tables are full
    // `size`: the view's pixels; `triangles`: per-triangle tests; `mainView`: counted in stats().
    void record(VkCommandBuffer cmd, Phase phase, glm::vec2 size, bool triangles, VkSampleCountFlagBits samples, bool mainView);
    // The pyramid of the depth target, in DEPTH_STENCIL_READ_ONLY_OPTIMAL.
    void recordPyramid(VkCommandBuffer cmd);

    VkBuffer indexBuffer(int list) const { return out_[size_t(list)].buffer; }
    void draw(VkCommandBuffer cmd, uint32_t slot, int list) const;
    const Stats& stats() const { return stats_; }

private:
    struct Buf {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkDeviceSize size = 0;
        VkDeviceAddress address = 0;
        uint8_t* mapped = nullptr;
    };
    Buf create(VkDeviceSize size, VkBufferUsageFlags usage, bool host);
    void destroy(Buf& b);
    void grow(Buf& b, VkDeviceSize size, VkBufferUsageFlags usage);
    void destroyTarget();
    void layOut(VkCommandBuffer cmd); // the pyramid's first layout: the cull set binds it in every pass
    uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags want) const; // UINT32_MAX: none

    VkPhysicalDevice gpu_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    std::array<VkPipeline, 5> stages_{};  // cull.comp STAGE
    std::array<VkPipeline, 2> pyramid_{}; // cull_pyramid.comp: single-sampled source, MSAA depth
    VkSampler sampler_ = VK_NULL_HANDLE;

    VkImage image_ = VK_NULL_HANDLE;
    VkDeviceMemory imageMemory_ = VK_NULL_HANDLE;
    VkImageView view_ = VK_NULL_HANDLE; // every level
    std::vector<VkImageView> levels_;
    std::vector<VkDescriptorSet> levelSets_;
    VkDescriptorSet cullSet_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkExtent2D depthExtent_{}, extent_{};
    VkSampleCountFlagBits samples_ = VK_SAMPLE_COUNT_1_BIT;
    bool fresh_ = false; // the image has no layout yet

    std::array<Buf, kFrames> draws_, counts_; // host-written draw table, host-read totals
    Buf work_, scan_, blocks_, args_;
    std::array<Buf, 2> out_;
    std::array<std::vector<Buf>, kFrames> retired_; // replaced while frames in flight may use them
    uint32_t frame_ = 0, viewFirst_ = 0, drawCount_ = 0, clusterCount_ = 0, triangles_ = 0;
    std::array<uint32_t, kFrames> submitted_{}; // the main view's triangles, 0 = none recorded
    std::array<Phase, kFrames> last_{};
    Stats stats_;
};

} // namespace ou::render::vkcull
