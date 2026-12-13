// Strand hair on the Vulkan backend (docs/RENDERING.md "Strand hair", docs/hair/ENGINE_ARCHITECTURE.md §2.5): GPU
// resources, pipelines and the per-frame passes, owned by VkRenderer (member hair_) which only calls in at fixed points,
// as vkfsr::Context does for FSR. A frame without hair::Frame (original hair) or without a groom records nothing.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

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
    VkQueue queue = VK_NULL_HANDLE; // readback() only (tests)
    uint32_t queueFamily = 0;
};
// The scene targets the hair draws into (VkRenderer::applySettings recreates them with the scene pipelines).
struct Targets {
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkFormat color = VK_FORMAT_UNDEFINED, depth = VK_FORMAT_UNDEFINED, prepassNormal = VK_FORMAT_UNDEFINED;
    bool prepass = false;
    VkFormat shadowDepth = VK_FORMAT_UNDEFINED;               // sun cascade atlas and PSSM atlas
    VkDescriptorSetLayout shadowLayout = VK_NULL_HANDLE;      // the scene's shadow set (sun.glsl OU_SHADOW_SET)
};
struct View {
    glm::mat4 viewProj{1}; // jittered (FSR) Vulkan clip space, as the scene's draws
    glm::vec3 eye{0};
    glm::vec2 size{1};     // the target's pixels (minimum strand width)
    VkDescriptorSet shadowSet = VK_NULL_HANDLE; // this frame's shadow set (colour draws: sun shadow, AO)
    const float* light = nullptr; // HairLook hook: 9 vec4 (hair_strands.glsl HairDrawBlock::light); nullptr = generic light
};
// One shadow map tile: its pixels, depth bias (vkCmdSetDepthBias) and whether z stores the linear depth (PSSM spots).
struct ShadowTile {
    float size = 1;
    float constantBias = 0, slopeBias = 0;
    bool linearDepth = false;
};

// Draw calls set cull mode NONE and depth writes themselves (dynamic state), keep the caller's viewport and scissor and
// bind their own pipelines, descriptor sets and push constants: when one returns true the caller forgets what it had
// bound.
class HairRenderer {
public:
    // GPU timestamp passes (VkRenderer kHairMarks): begin / end query pairs.
    enum Pass : uint32_t { kSim, kShadow, kDraw, kResolve, kPassCount };
    static constexpr uint32_t kFrames = 2; // = VkRenderer kFramesInFlight

    HairRenderer();
    ~HairRenderer();
    // reason: probe()'s answer; non-empty = unsupported (every call below then records nothing).
    void init(const Device& d, std::string reason);
    void shutdown();
    // The scene pipelines' targets changed (the device is idle): hair pipelines follow.
    void applySettings(const Targets& t);
    void destroyPipelines();

    // First call of a frame, after its fence: this frame's input (nullptr = original hair: GPU memory is released).
    void beginFrame(const hair::Frame* frame, uint32_t frameIndex);
    bool active() const { return active_; } // strands to simulate and draw this frame

    void simulate(VkCommandBuffer cmd);  // after the CPU-skinned meshes' uploads, before the TLAS update (vkhair::HairRt)
    bool drawShadow(VkCommandBuffer cmd, const glm::mat4& lightViewProj, const ShadowTile& tile); // one shadow map tile
    bool drawPrepass(VkCommandBuffer cmd, const View& v); // depth + normals for RT AO / GI and CORTAO
    bool drawMain(VkCommandBuffer cmd, const View& v);    // before the blended scenery; also the planar reflection
    // FSR motion vectors: v.viewProj jittered, current / previous the unjittered view-projections of this / last frame.
    bool drawMotion(VkCommandBuffer cmd, const View& v, const glm::mat4& current, const glm::mat4& previous);

    // Tests only, device idle and the queue free: the last frame's simulated guide points (world, w inverse mass), groups in
    // Groom order (those drawn at this quality), each lodGuides x pointsPerStrand. False without hair.
    bool readback(std::vector<glm::vec4>& positions);

    // status() times come from VkHair's own timestamps around every hair call (each frame, read back kFrames later):
    // the adaptive preset needs them without OU_VK_PRESENT_STATS. OU_HAIR_PROFILE=1 adds a mark after every compute
    // stage; shutdown prints the per-pass means (with OU_VK_PRESENT_STATS or OU_HAIR_PROFILE).
    const hair::Status& status() const { return status_; }

    // HairRt: this frame's drawn groups, read by vkhair::HairRt (BLAS from the render buffer) and vkhair::HairDeep (deep
    // shadow draws with `set` bound as set 0 of a layout whose set 0 is drawSetLayout()).
    struct DrawGroup {
        VkDescriptorSet set = VK_NULL_HANDLE; // this frame's draw set (render, tangent, uniforms)
        VkBuffer render = VK_NULL_HANDLE;     // this frame's render positions (vec4 per point)
        uint32_t pps = 0, strands = 0, shadowStride = 1;
        float thicknessRoot = 0, thicknessTip = 0; // units, the thickness setting applied
        glm::vec3 color{0};                         // sRGB base colour
    };
    void drawGroups(std::vector<DrawGroup>& out) const;
    VkDescriptorSetLayout drawSetLayout() const { return drawSetLayout_; }

    struct Res; // per-instance GPU resources (VkHair.cpp)

private:
    bool draw(VkCommandBuffer cmd, VkPipeline pipeline, const glm::mat4& viewProj, glm::vec3 eye, float mode, glm::vec2 size,
              VkDescriptorSet shadowSet, bool motion, bool depthWrite);
    void retireAll();
    void collect(bool all);
    void mark(VkCommandBuffer cmd, const char* label, uint32_t pass); // label nullptr: an interval begins here
    void readTimes();
    void printTimes();

    static constexpr uint32_t kMaxMarks = 256;
    struct Timer {
        VkQueryPool pool = VK_NULL_HANDLE;
        uint32_t used = 0;
        std::array<const char*, kMaxMarks> label{};
        std::array<uint8_t, kMaxMarks> pass{};
    };
    Timer timers_[kFrames];
    double tickMs_ = 0;
    bool profile_ = false, report_ = false;
    uint64_t timedFrames_ = 0;
    std::vector<std::pair<std::string, double>> profMs_; // label -> summed ms over timedFrames_ (first-use order)
    std::vector<std::pair<std::string, uint64_t>> drawnStrands_; // label -> strands drawn, summed over the frames after 30

    Device dev_{};
    Targets targets_{};
    hair::Status status_;
    const hair::Frame* frame_ = nullptr;
    uint32_t frameIndex_ = 0;
    uint64_t serial_ = 0; // beginFrame calls
    uint64_t prepassSerial_ = 0; // the frame whose hair pre-pass drew, for the view prepassViewProj_
    glm::mat4 prepassViewProj_{0};
    bool active_ = false;
    VkDescriptorSetLayout simSetLayout_ = VK_NULL_HANDLE, drawSetLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout simLayout_ = VK_NULL_HANDLE, drawLayout_ = VK_NULL_HANDLE;
    VkPipeline skin_ = VK_NULL_HANDLE, sim_ = VK_NULL_HANDLE, follow_ = VK_NULL_HANDLE, sdf_ = VK_NULL_HANDLE;
    VkPipeline color_ = VK_NULL_HANDLE, prepass_ = VK_NULL_HANDLE, shadow_ = VK_NULL_HANDLE, motion_ = VK_NULL_HANDLE;
    VkPipeline soft_ = VK_NULL_HANDLE; // HairLook hook: soft-edge pass (blended strand edges / tips after color_)
    std::vector<std::unique_ptr<Res>> live_; // per hair::Frame instance
    std::vector<std::unique_ptr<Res>> retired_; // destroyed once no frame in flight can use them
};

} // namespace ou::render::vkhair
