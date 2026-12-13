// Strand hair deep opacity shadow from the sun (docs/hair/DEEP_SHADOWS.md): a hair-only light-space map fitted to the
// hair's bounds (texel-snapped), the first strand's depth (front pass) and the strand layers counted in 4 depth slabs
// behind it (layer pass, additive RGBA16F). sun.glsl ouHairDeepT reads it (shadow set bindings 11-13): the hair's own
// self-shadowing (hair_strands.frag) and its semi-transparent shadow on Lara and the scene (ouSunVisibility). Owned by
// VkRenderer (member hairDeep_).
#pragma once

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

#include "hair/HairTypes.hpp"
#include "render/vk/VkHairRt.hpp"

namespace ou::render::vkhair {

class HairRenderer;

class HairDeep {
public:
    static constexpr uint32_t kFrames = 2;
    struct Block { // sun.glsl OuHairDeep (std140)
        glm::mat4 lightViewProj{1}; // world -> uv, units from the near plane
        glm::vec4 params{0};        // valid, RT rays blind to hair, log2(1 - opacity), depth range (units)
        glm::vec4 layers{0};        // slab ends behind the first strand (units)
    };

    ~HairDeep() { shutdown(); }
    // depthFormat: the shadow atlas's (sampled + depth attachment). A 1-texel placeholder map is bound until hair draws.
    void init(VkPhysicalDevice gpu, VkDevice device, VkPipelineCache cache, VkQueue queue, uint32_t queueFamily, VkFormat depthFormat);
    void shutdown();
    void applySettings(VkDescriptorSetLayout drawSetLayout); // after HairRenderer::applySettings (device idle)
    void destroyPipelines();

    // After the frame's fence and HairRenderer::beginFrame, before the frame binds its shadow set: decides this frame's
    // map (hair drawn, sun shadows on, hair shadows deep, or map with rtSun = traced sun shadows) and fits it.
    void beginFrame(const hair::Frame* frame, bool hairActive, uint32_t frameIndex, glm::vec3 toSun, bool sunShadows, bool rtSun);
    bool active() const { return active_; }
    // The two passes (after the hair simulation, before anything samples the shadow set).
    void record(VkCommandBuffer cmd, const HairRenderer& hair);
    // Shadow set bindings 11 (layers), 12 (first strand depth), 13 (Block) of frame `frameIndex`.
    VkDescriptorImageInfo layersInfo() const { return {sampler_, map_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}; }
    VkDescriptorImageInfo frontInfo() const { return {nearest_, front_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}; }
    VkDescriptorBufferInfo blockInfo(uint32_t frameIndex) const { return {ubo_[frameIndex].buf, 0, sizeof(Block)}; }
    uint32_t mapSize() const { return map_.size; }
    uint64_t mapSerial() const { return serial_; } // changes with the maps (the shadow sets' bindings 11 / 12 follow)

private:
    void createMaps(uint32_t size);
    void retireMaps();

    VkPhysicalDevice gpu_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkPipelineCache cache_ = VK_NULL_HANDLE;
    VkFormat depthFormat_ = VK_FORMAT_UNDEFINED;
    VkSampler sampler_ = VK_NULL_HANDLE, nearest_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline front_p_ = VK_NULL_HANDLE, layers_p_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet sets_[kFrames]{};
    GpuBuffer ubo_[kFrames];
    GpuImage map_, front_;                     // this frame's (the placeholders while no hair draws)
    bool fresh_ = true;                         // map_ / front_ not yet in SHADER_READ_ONLY (layout to set up)
    struct Old { GpuImage map, front; uint32_t frames; };
    std::vector<Old> retired_;
    Block block_;
    glm::mat4 clip_{1};                         // world -> Vulkan clip of the map (the draws)
    uint32_t frameIndex_ = 0;
    uint64_t serial_ = 0;
    bool active_ = false;
};

} // namespace ou::render::vkhair
