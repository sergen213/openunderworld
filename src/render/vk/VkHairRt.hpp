// Strand hair in the scene's ray tracing (docs/hair/RAY_TRACING.md): a procedural BLAS of a reduced strand subset (one
// AABB per segment, tubes as wide as the strands they stand for), rebuilt from the frame's simulated render buffers on
// the GPU, one TLAS instance with mask 16 (sun.glsl kOuMaskHair). Sun and local-light shadow rays take its transmittance
// in their candidate loop, reflection rays see its tube cores as a surface; RT AO / GI rays leave it out. Owned by
// VkRenderer (member hairRt_), which calls in at fixed points as for vkhair::HairRenderer.
#pragma once

#include <cstdint>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

#include "hair/HairTypes.hpp"

namespace ou::render::vkhair {

class HairRenderer;

// Small allocation helpers shared by HairRt and HairDeep (dedicated allocations: a handful per hair instance).
struct GpuBuffer {
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    void* map = nullptr;
    VkDeviceSize size = 0;
    VkDeviceAddress address = 0; // with VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT
};
struct GpuImage {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    uint32_t size = 0;
};
GpuBuffer createBuffer(VkPhysicalDevice gpu, VkDevice device, VkDeviceSize size, VkBufferUsageFlags usage, bool host);
void destroy(VkDevice device, GpuBuffer& b);
GpuImage createImage(VkPhysicalDevice gpu, VkDevice device, VkFormat format, uint32_t size, VkImageUsageFlags usage, VkImageAspectFlags aspect);
void destroy(VkDevice device, GpuImage& i);

// = VkRenderer RtGeometry = sun.glsl OuGeom (48 bytes).
struct HairRtRecord {
    VkDeviceAddress vertices = 0, indices = 0;
    uint32_t firstIndex = 0, texture = 0;
    float alphaRef = 0;
    uint32_t skinned = 0;
    VkDeviceAddress transform = 0;
    uint32_t emissive = 0, pad = 0;
};
static_assert(sizeof(HairRtRecord) == 48);

class HairRt {
public:
    static constexpr uint32_t kMaxRecords = 8; // geometry records VkRenderer reserves (one per hair group)
    static constexpr uint32_t kFrames = 2;

    ~HairRt() { shutdown(); }
    // Loads the acceleration-structure entry points and the build pipeline; false (and every call a no-op) when it cannot.
    bool init(VkPhysicalDevice gpu, VkDevice device, VkPipelineCache cache);
    void shutdown();

    // After hair.simulate, with RT on and hair_rt set: the strand subset's points / AABBs from this frame's render buffers
    // and the BLAS rebuilt (or refit). True: the BLAS changed (TLAS update). Inactive (false, no instance) otherwise.
    bool build(VkCommandBuffer cmd, const HairRenderer& hair, const hair::Frame* frame, uint32_t frameIndex);
    void deactivate();                                      // a frame without hair RT: no instance
    bool active() const { return active_; }
    // The TLAS instance (custom index = the first reserved geometry record); false = none this frame.
    bool instance(VkAccelerationStructureInstanceKHR& out, uint32_t customIndex) const;
    bool takeInstanceChange() { return std::exchange(instanceChanged_, false); } // instance appeared / vanished / moved
    // The groups' geometry records (kMaxRecords at most), and whether they changed since the last take.
    const std::vector<HairRtRecord>& records() const { return records_; }
    bool takeRecordChange() { return std::exchange(recordsChanged_, false); }

    struct Stats { uint32_t strands = 0, segments = 0, rebuilds = 0, refits = 0; VkDeviceSize blasBytes = 0; };
    const Stats& stats() const { return stats_; }

private:
    struct Group { VkBuffer render = VK_NULL_HANDLE; uint32_t pps = 0, strands = 0, pointBase = 0, segBase = 0; };
    void destroyStructures();

    VkPhysicalDevice gpu_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    PFN_vkCreateAccelerationStructureKHR create_ = nullptr;
    PFN_vkDestroyAccelerationStructureKHR destroy_ = nullptr;
    PFN_vkGetAccelerationStructureBuildSizesKHR sizes_ = nullptr;
    PFN_vkCmdBuildAccelerationStructuresKHR build_ = nullptr;
    PFN_vkGetAccelerationStructureDeviceAddressKHR asAddress_ = nullptr;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> sets_;          // per group and frame
    // The structures of one group layout (rebuilt when the hair's groups / counts change).
    std::vector<Group> groups_;
    GpuBuffer points_, aabbs_, scratch_, asBuffer_;
    VkAccelerationStructureKHR blas_ = VK_NULL_HANDLE;
    VkDeviceAddress blasAddress_ = 0;
    VkDeviceSize scratchAlign_ = 256;
    std::vector<HairRtRecord> records_;
    uint32_t framesSinceBuild_ = 0;
    bool built_ = false, active_ = false, instanceChanged_ = false, recordsChanged_ = false;
    Stats stats_;
};

} // namespace ou::render::vkhair
