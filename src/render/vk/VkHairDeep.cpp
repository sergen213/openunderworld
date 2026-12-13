// Strand hair deep opacity shadow (VkHairDeep.hpp; docs/hair/DEEP_SHADOWS.md). Per frame with deep hair shadows: the map
// is fitted around the groom's bind bounds carried by its dominant root bone (texel-snapped in light space, a constant
// size per groom, so it does not swim as Lara moves), then hair_strands.vert draws the shadow-LOD ribbons twice: depth
// only (hair_deep_front.frag) and additive into the 4 slabs behind that depth (hair_deep.frag).
#include "render/vk/VkHairDeep.hpp"

#include "hair/Groom.hpp"
#include "render/vk/VkHair.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

namespace ou::render::vkhair {

namespace {
const uint32_t kStrandsVert[] = {
#include "hair_strands.vert.inc"
};
const uint32_t kFrontFrag[] = {
#include "hair_deep_front.frag.inc"
};
const uint32_t kLayersFrag[] = {
#include "hair_deep.frag.inc"
};

void check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw std::runtime_error(std::string("hair deep: ") + what + " failed (" + std::to_string(int(r)) + ")");
}

struct DrawPush { // hair_strands.glsl HairDrawPush (= VkHair.cpp DrawPush)
    glm::mat4 viewProj;
    glm::vec4 eye, viewport;
};
static_assert(sizeof(DrawPush) == 96);
constexpr VkFormat kLayersFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr float kModeShadow = 1.0f;          // hair_strands.glsl kHairModeShadow: the shadow LOD's strands
constexpr float kStrandOpacity = 0.6f;       // hair_shading.glsl kOuHairStrandOpacity
// Strand layers counted per opaque layer of kStrandOpacity. The groom's strands are clumps ~5x a fibre's width packed
// ~5 deep per unit at the crown: counted at full opacity, every strand but the very first came out black (debug view,
// docs/hair/DEEP_SHADOWS.md "Density"). 0.15 keeps the outer ~1 unit (3 mm) lit and the ponytail's core at a few %.
// sun.glsl kOuHairRtOpacity = 1 - (1 - kStrandOpacity)^kDensity: a traced tube crossing counts as one such layer.
constexpr float kDensity = 0.15f;
// Slab ends behind the first strand (units): the crown's few units of hair resolved finely, the ponytail's depth coarsely.
constexpr glm::vec4 kLayers{1.0f, 2.5f, 6.0f, 14.0f};

uint32_t sizeFor(hair::Quality q) {
    switch (q) {
    case hair::Quality::Low: return 256;
    case hair::Quality::Medium: return 384;
    case hair::Quality::Ultra: return 768;
    case hair::Quality::Cinematic: return 1024;
    default: return 512;
    }
}

void imageBarrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to,
                  VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = srcStage, b.srcAccessMask = srcAccess, b.dstStageMask = dstStage, b.dstAccessMask = dstAccess;
    b.oldLayout = from, b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {aspect, 0, 1, 0, 1};
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.imageMemoryBarrierCount = 1;
    di.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &di);
}

// The groom's bind-pose bounds (centre, radius over every rest point) and the bone most of its roots ride.
struct Bounds {
    const hair::Groom* groom = nullptr;
    uint64_t version = 0;
    glm::vec3 centre{0};
    float radius = 0;
    uint32_t bone = 0;
};
Bounds boundsOf(const hair::Groom& g) {
    Bounds b;
    glm::vec3 lo(1e30f), hi(-1e30f);
    std::vector<float> weight(std::max<size_t>(g.skeletonBones, 256), 0.0f);
    for (const hair::Group& gr : g.groups) {
        for (const glm::vec4& p : gr.restPositions) lo = glm::min(lo, glm::vec3(p)), hi = glm::max(hi, glm::vec3(p));
        for (uint32_t s = 0; s < gr.guideCount(); ++s)
            for (uint32_t k = 0; k < gr.influenceCount[s]; ++k) {
                const uint16_t bone = gr.influenceBone[size_t(s) * hair::kMaxInfluences + k];
                if (bone < weight.size()) weight[bone] += gr.influenceWeight[size_t(s) * hair::kMaxInfluences + k];
            }
    }
    b.centre = 0.5f * (lo + hi);
    for (const hair::Group& gr : g.groups)
        for (const glm::vec4& p : gr.restPositions) b.radius = std::max(b.radius, glm::distance(glm::vec3(p), b.centre));
    b.bone = uint32_t(std::max_element(weight.begin(), weight.end()) - weight.begin());
    return b;
}
} // namespace

void HairDeep::init(VkPhysicalDevice gpu, VkDevice device, VkPipelineCache cache, VkQueue queue, uint32_t queueFamily, VkFormat depthFormat) {
    gpu_ = gpu, device_ = device, cache_ = cache, depthFormat_ = depthFormat;
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    sci.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK; // no strands outside the map
    sci.maxLod = 0;
    check(vkCreateSampler(device, &sci, nullptr, &sampler_), "vkCreateSampler");
    sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    check(vkCreateSampler(device, &sci, nullptr, &nearest_), "vkCreateSampler");
    const VkDescriptorSetLayoutBinding b[2] = {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                                               {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
    const VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 2, b};
    check(vkCreateDescriptorSetLayout(device, &lci, nullptr, &setLayout_), "vkCreateDescriptorSetLayout");
    const VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kFrames}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kFrames}};
    const VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, kFrames, 2, ps};
    check(vkCreateDescriptorPool(device, &pci, nullptr, &pool_), "vkCreateDescriptorPool");
    const VkDescriptorSetLayout layouts[kFrames] = {setLayout_, setLayout_};
    const VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, pool_, kFrames, layouts};
    check(vkAllocateDescriptorSets(device, &ai, sets_), "vkAllocateDescriptorSets");
    for (uint32_t f = 0; f < kFrames; ++f) {
        ubo_[f] = createBuffer(gpu, device, sizeof(Block), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true);
        std::memcpy(ubo_[f].map, &block_, sizeof block_); // params.x 0: no hair shadow
    }
    // The 1-texel placeholders the shadow sets hold while no hair draws: no strands, the first strand at the far plane.
    createMaps(1);
    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    cpci.queueFamilyIndex = queueFamily;
    VkCommandPool cpool;
    check(vkCreateCommandPool(device, &cpci, nullptr, &cpool), "vkCreateCommandPool");
    VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, cpool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    VkCommandBuffer cmd;
    check(vkAllocateCommandBuffers(device, &cbai, &cmd), "vkAllocateCommandBuffers");
    const VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
    vkBeginCommandBuffer(cmd, &bi);
    constexpr VkPipelineStageFlags2 kCopy = VK_PIPELINE_STAGE_2_CLEAR_BIT;
    imageBarrier(cmd, map_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                 VK_PIPELINE_STAGE_2_NONE, 0, kCopy, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    imageBarrier(cmd, front_.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                 VK_PIPELINE_STAGE_2_NONE, 0, kCopy, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    const VkClearColorValue zero{};
    const VkClearDepthStencilValue far{1.0f, 0};
    const VkImageSubresourceRange color{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}, depth{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cmd, map_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &color);
    vkCmdClearDepthStencilImage(cmd, front_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &far, 1, &depth);
    for (auto [img, aspect] : {std::pair{map_.image, VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT)}, std::pair{front_.image, VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT)}})
        imageBarrier(cmd, img, aspect, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, kCopy,
                     VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                     VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    const VkResult sr = vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE);
    if (sr == VK_SUCCESS) vkQueueWaitIdle(queue);
    vkDestroyCommandPool(device, cpool, nullptr);
    check(sr, "vkQueueSubmit");
    fresh_ = false;
}

void HairDeep::shutdown() {
    if (!device_) return;
    destroyPipelines();
    for (Old& o : retired_) destroy(device_, o.map), destroy(device_, o.front);
    retired_.clear();
    destroy(device_, map_), destroy(device_, front_);
    for (GpuBuffer& b : ubo_) destroy(device_, b);
    vkDestroyPipelineLayout(device_, std::exchange(layout_, VK_NULL_HANDLE), nullptr);
    vkDestroyDescriptorPool(device_, std::exchange(pool_, VK_NULL_HANDLE), nullptr);
    vkDestroyDescriptorSetLayout(device_, std::exchange(setLayout_, VK_NULL_HANDLE), nullptr);
    vkDestroySampler(device_, std::exchange(sampler_, VK_NULL_HANDLE), nullptr);
    vkDestroySampler(device_, std::exchange(nearest_, VK_NULL_HANDLE), nullptr);
    device_ = VK_NULL_HANDLE;
    active_ = false;
}

void HairDeep::destroyPipelines() {
    if (!device_) return;
    vkDestroyPipeline(device_, std::exchange(front_p_, VK_NULL_HANDLE), nullptr);
    vkDestroyPipeline(device_, std::exchange(layers_p_, VK_NULL_HANDLE), nullptr);
}

void HairDeep::applySettings(VkDescriptorSetLayout drawSetLayout) {
    if (!device_ || !drawSetLayout) return;
    destroyPipelines();
    if (!layout_) { // set 0 = the hair's draw set, push constants = its DrawPush: compatible with its sets
        const VkDescriptorSetLayout sets[2] = {drawSetLayout, setLayout_};
        const VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(DrawPush)};
        const VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 2, sets, 1, &pcr};
        check(vkCreatePipelineLayout(device_, &plci, nullptr, &layout_), "vkCreatePipelineLayout");
    }
    auto module = [&](const uint32_t* code, size_t bytes) {
        const VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, bytes, code};
        VkShaderModule m;
        check(vkCreateShaderModule(device_, &ci, nullptr, &m), "vkCreateShaderModule");
        return m;
    };
    const VkShaderModule vs = module(kStrandsVert, sizeof kStrandsVert);
    auto make = [&](bool front) {
        const VkShaderModule fs = front ? module(kFrontFrag, sizeof kFrontFrag) : module(kLayersFrag, sizeof kLayersFrag);
        const VkPipelineShaderStageCreateInfo stages[2] = {
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", nullptr},
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", nullptr},
        };
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; // HairPerf: a strip per strand (hair_strands.vert)
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vp.viewportCount = vp.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds.depthTestEnable = ds.depthWriteEnable = front;
        ds.depthCompareOp = VK_COMPARE_OP_LESS;
        VkPipelineColorBlendAttachmentState add{};
        add.blendEnable = VK_TRUE;
        add.srcColorBlendFactor = add.dstColorBlendFactor = add.srcAlphaBlendFactor = add.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        add.colorBlendOp = add.alphaBlendOp = VK_BLEND_OP_ADD;
        add.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount = front ? 0 : 1;
        cb.pAttachments = &add;
        const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        const VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, 2, dyn};
        VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
        rendering.colorAttachmentCount = cb.attachmentCount;
        rendering.pColorAttachmentFormats = &kLayersFormat;
        rendering.depthAttachmentFormat = front ? depthFormat_ : VK_FORMAT_UNDEFINED;
        VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rendering};
        ci.stageCount = 2;
        ci.pStages = stages;
        ci.pVertexInputState = &vi;
        ci.pInputAssemblyState = &ia;
        ci.pViewportState = &vp;
        ci.pRasterizationState = &rs;
        ci.pMultisampleState = &ms;
        ci.pDepthStencilState = &ds;
        ci.pColorBlendState = &cb;
        ci.pDynamicState = &dy;
        ci.layout = layout_;
        VkPipeline p;
        const VkResult r = vkCreateGraphicsPipelines(device_, cache_, 1, &ci, nullptr, &p);
        vkDestroyShaderModule(device_, fs, nullptr);
        check(r, "vkCreateGraphicsPipelines");
        return p;
    };
    try {
        front_p_ = make(true);
        layers_p_ = make(false);
    } catch (...) {
        vkDestroyShaderModule(device_, vs, nullptr);
        destroyPipelines(); // no deep shadows (beginFrame stays inactive)
        return;
    }
    vkDestroyShaderModule(device_, vs, nullptr);
}

void HairDeep::createMaps(uint32_t size) {
    ++serial_;
    map_ = createImage(gpu_, device_, kLayersFormat, size,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    front_ = createImage(gpu_, device_, depthFormat_, size,
                         VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                         VK_IMAGE_ASPECT_DEPTH_BIT);
}

void HairDeep::retireMaps() { // frames in flight may still sample them
    retired_.push_back({map_, front_, kFrames + 1});
    map_ = front_ = {};
}

void HairDeep::beginFrame(const hair::Frame* frame, bool hairActive, uint32_t frameIndex, glm::vec3 toSun, bool sunShadows, bool rtSun) {
    if (!device_) return;
    frameIndex_ = frameIndex;
    std::erase_if(retired_, [&](Old& o) {
        if (o.frames-- > 0) return false;
        destroy(device_, o.map), destroy(device_, o.front);
        return true;
    });
    // Deep shadows; or map shadows under traced sun shadows (they never trace the strands: sun.glsl kOuMaskSun).
    const bool wanted = frame && (frame->shadows == 2 || (frame->shadows == 1 && rtSun));
    active_ = wanted && hairActive && sunShadows && front_p_ && layers_p_ && glm::dot(toSun, toSun) > 0.5f;
    // The fit: the union of the hair instances' bounds, each its groom's bind bounds carried by its dominant root bone.
    glm::vec3 lo(1e30f), hi(-1e30f);
    float radius = 0;
    static Bounds cache; // shortcut: one groom cached (Phase 1: Lara); a map per groom if more characters get hair
    if (active_)
        for (const hair::Instance& in : frame->instances) {
            if (!in.groom || in.palette.empty()) continue;
            if (cache.groom != in.groom || cache.version != in.groomVersion)
                cache = boundsOf(*in.groom), cache.groom = in.groom, cache.version = in.groomVersion;
            const glm::mat4 m = in.toWorld * (cache.bone < in.palette.size() ? in.palette[cache.bone] : glm::mat4(1));
            const glm::vec3 c(m * glm::vec4(cache.centre, 1.0f));
            // The ponytail swings about the neck: half as much room again, plus the follow strands' spread.
            const float r = cache.radius * 1.5f + 4.0f;
            lo = glm::min(lo, c - r), hi = glm::max(hi, c + r);
            radius = std::max(radius, r);
        }
    active_ = active_ && radius > 0;
    const uint32_t size = active_ ? sizeFor(frame->quality == hair::Quality::Adaptive ? hair::Quality::High : frame->quality) : 1;
    if (map_.size != size) {
        retireMaps();
        if (size == 1) createMaps(1), block_ = {}; // placeholders: initialised by record() before first use
        else createMaps(size);
        fresh_ = true;
    }
    block_.params = glm::vec4(0);
    if (active_) {
        const glm::vec3 centre = 0.5f * (lo + hi);
        const float R = std::max(0.5f * std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z}), radius);
        const glm::vec3 w = -glm::normalize(toSun); // depth grows away from the sun
        const glm::vec3 u = glm::normalize(glm::cross(w, std::abs(w.z) < 0.99f ? glm::vec3(0, 0, 1) : glm::vec3(1, 0, 0)));
        const glm::vec3 v = glm::cross(w, u);
        // Texel-snapped centre (stable texels while Lara moves); R is fixed per groom, so is the texel.
        const float texel = 2.0f * R / float(size);
        const float cu = std::round(glm::dot(centre, u) / texel) * texel, cv = std::round(glm::dot(centre, v) / texel) * texel;
        const float range = 2.0f * R + 2.0f, near = std::round(glm::dot(centre, w)) - R - 1.0f;
        glm::mat4 clip(0.0f);
        for (int i = 0; i < 3; ++i) clip[i][0] = u[i] / R, clip[i][1] = v[i] / R, clip[i][2] = w[i] / range;
        clip[3] = glm::vec4(-cu / R, -cv / R, -near / range, 1.0f);
        clip_ = clip;
        glm::mat4 look(0.0f); // uv = clip * 0.5 + 0.5, z in units from the near plane
        for (int i = 0; i < 3; ++i) look[i] = glm::vec4(0.5f * clip[i][0], 0.5f * clip[i][1], range * clip[i][2], 0.0f);
        look[3] = glm::vec4(0.5f * clip[3][0] + 0.5f, 0.5f * clip[3][1] + 0.5f, range * clip[3][2], 1.0f);
        block_.lightViewProj = look;
        block_.params = glm::vec4(1.0f, 0.0f, kDensity * std::log2(1.0f - kStrandOpacity), range);
        block_.layers = kLayers;
    }
    std::memcpy(ubo_[frameIndex].map, &block_, sizeof block_);
    const VkDescriptorImageInfo front{nearest_, front_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorBufferInfo ubo{ubo_[frameIndex].buf, 0, sizeof(Block)};
    VkWriteDescriptorSet wr[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    wr[0].dstSet = wr[1].dstSet = sets_[frameIndex];
    wr[0].descriptorCount = wr[1].descriptorCount = 1;
    wr[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, wr[0].pImageInfo = &front;
    wr[1].dstBinding = 1, wr[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, wr[1].pBufferInfo = &ubo;
    vkUpdateDescriptorSets(device_, 2, wr, 0, nullptr);
}

void HairDeep::record(VkCommandBuffer cmd, const HairRenderer& hair) {
    if (!device_) return;
    constexpr VkPipelineStageFlags2 kReaders = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    constexpr VkPipelineStageFlags2 kDepth = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    if (!active_) {
        if (fresh_) { // new placeholders: empty, read-only
            imageBarrier(cmd, map_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            imageBarrier(cmd, front_.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            const VkClearColorValue zero{};
            const VkClearDepthStencilValue far{1.0f, 0};
            const VkImageSubresourceRange color{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}, depth{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
            vkCmdClearColorImage(cmd, map_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &color);
            vkCmdClearDepthStencilImage(cmd, front_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &far, 1, &depth);
            imageBarrier(cmd, map_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                         VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, kReaders, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            imageBarrier(cmd, front_.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                         VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, kReaders, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            fresh_ = false;
        }
        return;
    }
    fresh_ = false;
    std::vector<HairRenderer::DrawGroup> groups;
    hair.drawGroups(groups);
    const uint32_t n = map_.size;
    // Contents are redrawn: no need to keep the last frame's (its readers ran before, in submission order).
    imageBarrier(cmd, front_.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                 kReaders, 0, kDepth, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    imageBarrier(cmd, map_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                 kReaders, 0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                 VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    const VkViewport viewport{0, 0, float(n), float(n), 0, 1};
    const VkRect2D area{{0, 0}, {n, n}};
    DrawPush push{clip_, glm::vec4(0, 0, 0, kModeShadow), glm::vec4(float(n), float(n), 1.0f, 1.0f)}; // HairPerf: w = LOD fraction
    auto draws = [&](VkPipeline p, bool layers) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &area);
        vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
        if (layers) vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 1, 1, &sets_[frameIndex_], 0, nullptr);
        for (const auto& g : groups) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &g.set, 0, nullptr);
            const uint32_t strands = (g.strands + g.shadowStride - 1) / g.shadowStride; // the shadow LOD (hair_strands.vert)
            push.viewport.w = float(strands) / float(g.strands); // HairPerf: the drawn prefix's fraction (width compensated)
            vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push); // HairPerf
            vkCmdDraw(cmd, strands * (2 * g.pps + 2), 1, 0, 0); // HairPerf: strip, 2 * pps + 2 vertices per strand
        }
    };
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView = front_.view;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depth.clearValue.depthStencil = {1.0f, 0};
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = area;
    ri.layerCount = 1;
    ri.pDepthAttachment = &depth;
    vkCmdBeginRendering(cmd, &ri);
    draws(front_p_, false);
    vkCmdEndRendering(cmd);
    imageBarrier(cmd, front_.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                 kDepth, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, kReaders, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView = map_.view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    ri.pDepthAttachment = nullptr;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &color;
    vkCmdBeginRendering(cmd, &ri);
    draws(layers_p_, true);
    vkCmdEndRendering(cmd);
    imageBarrier(cmd, map_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                 VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, kReaders,
                 VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

} // namespace ou::render::vkhair
