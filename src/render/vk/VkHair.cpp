// Strand hair, Vulkan side (VkHair.hpp). Wave 1: the lifetime, status and per-frame gate every call site goes through;
// resources, pipelines and the passes land with the groom / simulation / rendering slices (hair_*.comp/.vert/.frag via
// CMake OU_VK_HAIR_SPV, included here as <name>.inc).
#include "render/vk/VkHair.hpp"

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace ou::render::vkhair {

std::string probe(VkPhysicalDevice gpu) {
    if (const char* off = std::getenv("OU_VK_NO_HAIR"); off && *off == '1') return "OU_VK_NO_HAIR=1";
    // Every hair stage is compute + vertex pulling on core Vulkan 1.3 (storage buffers, subgroup basics): nothing to probe yet.
    (void)gpu;
    return {};
}

void HairRenderer::init(const Device& d, std::string reason) {
    dev_ = d;
    status_ = {};
    status_.supported = reason.empty();
    status_.reason = std::move(reason);
}

void HairRenderer::shutdown() {
    destroyPipelines();
    dev_ = {};
    frame_ = nullptr, active_ = false;
}

void HairRenderer::applySettings(const Targets& t) { targets_ = t; }

void HairRenderer::destroyPipelines() {}

void HairRenderer::beginFrame(const hair::Frame* frame, uint32_t frameIndex) {
    frame_ = status_.supported && status_.reason.empty() ? frame : nullptr;
    frameIndex_ = frameIndex;
    active_ = frame_ && std::any_of(frame_->instances.begin(), frame_->instances.end(),
                                    [](const hair::Instance& i) { return i.groom && !i.palette.empty(); });
    status_.active = false; // set by the passes once they draw strands
}

void HairRenderer::simulate(VkCommandBuffer cmd) {
    if (!active_) return;
    (void)cmd;
}

bool HairRenderer::refitBlas(VkCommandBuffer cmd) {
    (void)cmd;
    return false;
}

bool HairRenderer::drawShadow(VkCommandBuffer cmd, const glm::mat4& lightViewProj) {
    (void)cmd, (void)lightViewProj;
    return false;
}

bool HairRenderer::drawPrepass(VkCommandBuffer cmd, const View& v) {
    (void)cmd, (void)v;
    return false;
}

bool HairRenderer::drawMain(VkCommandBuffer cmd, const View& v) {
    (void)cmd, (void)v;
    return false;
}

bool HairRenderer::drawMotion(VkCommandBuffer cmd, const View& v, const glm::mat4& prevViewProj) {
    (void)cmd, (void)v, (void)prevViewProj;
    return false;
}

void HairRenderer::setTimes(float simMs, float shadowMs, float drawMs) {
    status_.simMs = simMs, status_.shadowMs = shadowMs, status_.drawMs = drawMs;
}

} // namespace ou::render::vkhair
