// Strand hair on the Vulkan backend (docs/RENDERING.md "Strand hair", docs/hair/ENGINE_ARCHITECTURE.md §2.5): GPU
// resources, pipelines and the per-frame passes, owned by VkRenderer (member hair_) which only calls in at fixed points,
// as vkfsr::Context does for FSR. A frame without hair::Frame (original hair) or without a groom records nothing.
#pragma once

#include <cstdint>
#include <string>

#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

#include "hair/HairTypes.hpp"

namespace ou::render::vkhair {

// Why strand hair cannot run on this device; empty = it can. OU_VK_NO_HAIR=1 simulates an unsupported device.
std::string probe(VkPhysicalDevice gpu);

struct Device {
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkPipelineCache cache = VK_NULL_HANDLE;
    bool rayQuery = false; // the scene's RT is available (hair BLAS, transmittance rays)
};
// The scene targets the hair draws into (VkRenderer::applySettings recreates them with the scene pipelines).
struct Targets {
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkFormat color = VK_FORMAT_UNDEFINED, depth = VK_FORMAT_UNDEFINED, prepassNormal = VK_FORMAT_UNDEFINED;
    bool prepass = false;
};
struct View {
    glm::mat4 viewProj{1}; // jittered (FSR) Vulkan clip space, as the scene's draws
    glm::vec3 eye{0};
};

// Draw calls leave viewport, scissor, cull mode and depth-write state to the caller's next draw (the scene sets them per
// draw) but may bind their own pipelines, descriptor sets, vertex / index buffers and push constants: when one returns
// true the caller forgets what it had bound.
class HairRenderer {
public:
    // GPU timestamp passes (VkRenderer kHairMarks): begin / end query pairs.
    enum Pass : uint32_t { kSim, kShadow, kDraw, kResolve, kPassCount };

    ~HairRenderer() { shutdown(); }
    // reason: probe()'s answer; non-empty = unsupported (every call below then records nothing).
    void init(const Device& d, std::string reason);
    void shutdown();
    // The scene pipelines' targets changed (the device is idle): hair pipelines follow.
    void applySettings(const Targets& t);
    void destroyPipelines();

    // First call of a frame, after its fence: this frame's input (nullptr = original hair).
    void beginFrame(const hair::Frame* frame, uint32_t frameIndex);
    bool active() const { return active_; } // strands to simulate and draw this frame

    void simulate(VkCommandBuffer cmd);  // after the CPU-skinned meshes' uploads, before the TLAS update
    bool refitBlas(VkCommandBuffer cmd); // true: the hair BLAS moved, the TLAS needs its update
    bool drawShadow(VkCommandBuffer cmd, const glm::mat4& lightViewProj); // one sun shadow cascade tile
    bool drawPrepass(VkCommandBuffer cmd, const View& v); // depth + normals for RT AO / GI and CORTAO
    bool drawMain(VkCommandBuffer cmd, const View& v);    // before the blended scenery; also the planar reflection
    bool drawMotion(VkCommandBuffer cmd, const View& v, const glm::mat4& prevViewProj); // FSR motion vectors

    // The last timed frame's GPU milliseconds (OU_VK_PRESENT_STATS).
    void setTimes(float simMs, float shadowMs, float drawMs);
    const hair::Status& status() const { return status_; }

private:
    Device dev_{};
    Targets targets_{};
    hair::Status status_;
    const hair::Frame* frame_ = nullptr;
    uint32_t frameIndex_ = 0;
    bool active_ = false;
};

} // namespace ou::render::vkhair
