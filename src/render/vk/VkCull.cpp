#include "render/vk/VkCull.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <span>
#include <stdexcept>
#include <utility>

#include "render/Clusters.hpp"

namespace ou::render::vkcull {
namespace {

const uint32_t kTest[] = {
#include "cull_0.comp.inc"
};
const uint32_t kBlock[] = {
#include "cull_1.comp.inc"
};
const uint32_t kTop[] = {
#include "cull_2.comp.inc"
};
const uint32_t kEmit[] = {
#include "cull_3.comp.inc"
};
const uint32_t kArgs[] = {
#include "cull_4.comp.inc"
};
const uint32_t kPyramid[] = {
#include "cull_pyramid.comp.inc"
};
const uint32_t kPyramidMs[] = {
#include "cull_pyramid_ms.comp.inc"
};

constexpr uint32_t kMaxDraws = 16384;    // a frame's views together
constexpr uint32_t kMaxClusters = 65536; // a view: cull.comp's 256 blocks of 256
constexpr uint32_t kGroupsX = 1024;      // cull.comp
static_assert(sizeof(scene::Vertex) == 18 * sizeof(float)); // cull.comp kVertexFloats
static_assert(kClusterTriangles == 64);                     // cull.comp

struct GpuDraw { // cull.comp Draw
    glm::mat4 clip;
    glm::vec4 eye;
    VkDeviceAddress vertices, indices, clusters;
    uint32_t firstIndex, triangles, firstCluster, clusterCount, flags, pad;
};
static_assert(sizeof(GpuDraw) == 128);
struct Push {
    VkDeviceAddress draws, work, scan, blocks, args, out0, out1, stats;
    uint32_t drawCount, clusterCount, phase, flags;
    glm::vec2 size;
    uint32_t maxDraws;
};
static_assert(sizeof(Push) <= 128);

void check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw std::runtime_error(std::string("culling: ") + what + " failed: " + std::to_string(int(r)));
}
#define CULL_CHECK(x) check((x), #x)

void barrier(VkCommandBuffer cmd, VkPipelineStageFlags2 from, VkAccessFlags2 wrote, VkPipelineStageFlags2 to, VkAccessFlags2 reads) {
    const VkMemoryBarrier2 m{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, nullptr, from, wrote, to, reads};
    VkDependencyInfo d{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    d.memoryBarrierCount = 1, d.pMemoryBarriers = &m;
    vkCmdPipelineBarrier2(cmd, &d);
}
constexpr VkPipelineStageFlags2 kCompute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
constexpr VkAccessFlags2 kStorage = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;

} // namespace

uint32_t Culler::memoryType(uint32_t bits, VkMemoryPropertyFlags want) const {
    VkPhysicalDeviceMemoryProperties p;
    vkGetPhysicalDeviceMemoryProperties(gpu_, &p);
    for (uint32_t i = 0; i < p.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (p.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

Culler::Buf Culler::create(VkDeviceSize size, VkBufferUsageFlags usage, bool host) {
    Buf b;
    b.size = size;
    const VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, size, usage | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr};
    CULL_CHECK(vkCreateBuffer(device_, &ci, nullptr, &b.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device_, b.buffer, &req);
    constexpr VkMemoryPropertyFlags mapped = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    // The draw table is searched per cluster: in video memory where the host can write it.
    uint32_t type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | (host ? mapped : 0));
    if (type == UINT32_MAX && host) type = memoryType(req.memoryTypeBits, mapped);
    if (type == UINT32_MAX) throw std::runtime_error("culling: no memory type");
    const VkMemoryAllocateFlagsInfo flags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, nullptr, VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT, 0};
    const VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &flags, req.size, type};
    CULL_CHECK(vkAllocateMemory(device_, &ai, nullptr, &b.memory));
    CULL_CHECK(vkBindBufferMemory(device_, b.buffer, b.memory, 0));
    if (host) CULL_CHECK(vkMapMemory(device_, b.memory, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(&b.mapped)));
    const VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, b.buffer};
    b.address = vkGetBufferDeviceAddress(device_, &info);
    return b;
}

void Culler::destroy(Buf& b) {
    vkDestroyBuffer(device_, b.buffer, nullptr);
    vkFreeMemory(device_, b.memory, nullptr);
    b = {};
}

void Culler::grow(Buf& b, VkDeviceSize size, VkBufferUsageFlags usage) {
    if (b.size >= size) return;
    if (b.buffer) retired_[frame_].push_back(b);
    b = create(std::bit_ceil(size), usage, false);
}

void Culler::init(VkPhysicalDevice gpu, VkDevice device, VkPipelineCache cache) {
    gpu_ = gpu, device_ = device;
    const VkDescriptorSetLayoutBinding b[2] = {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
                                               {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
    const VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 2, b};
    CULL_CHECK(vkCreateDescriptorSetLayout(device_, &dl, nullptr, &setLayout_));
    const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push)};
    const VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &setLayout_, 1, &push};
    CULL_CHECK(vkCreatePipelineLayout(device_, &pl, nullptr, &layout_));
    auto pipeline = [&](std::span<const uint32_t> code) {
        const VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, code.size_bytes(), code.data()};
        VkShaderModule m;
        CULL_CHECK(vkCreateShaderModule(device_, &mi, nullptr, &m));
        VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", nullptr};
        ci.layout = layout_;
        VkPipeline p = VK_NULL_HANDLE;
        const VkResult r = vkCreateComputePipelines(device_, cache, 1, &ci, nullptr, &p);
        vkDestroyShaderModule(device_, m, nullptr);
        check(r, "vkCreateComputePipelines");
        return p;
    };
    stages_ = {pipeline(kTest), pipeline(kBlock), pipeline(kTop), pipeline(kEmit), pipeline(kArgs)};
    pyramid_ = {pipeline(kPyramid), pipeline(kPyramidMs)};
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; // texelFetch only
    si.maxLod = VK_LOD_CLAMP_NONE;
    CULL_CHECK(vkCreateSampler(device_, &si, nullptr, &sampler_));
    for (Buf& d : draws_) d = create(kMaxDraws * sizeof(GpuDraw), 0, true);
    for (Buf& c : counts_) c = create(6 * sizeof(uint32_t), 0, true);
    args_ = create(2 * kMaxDraws * sizeof(VkDrawIndexedIndirectCommand), VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, false);
    blocks_ = create(257 * sizeof(glm::uvec2), 0, false);
}

void Culler::shutdown() {
    if (!device_) return;
    destroyTarget();
    for (auto* set : {&draws_, &counts_})
        for (Buf& b : *set) destroy(b);
    for (Buf* b : {&work_, &scan_, &blocks_, &args_, &out_[0], &out_[1]}) destroy(*b);
    for (auto& r : retired_) {
        for (Buf& b : r) destroy(b);
        r.clear();
    }
    for (VkPipeline& p : stages_) vkDestroyPipeline(device_, std::exchange(p, VK_NULL_HANDLE), nullptr);
    for (VkPipeline& p : pyramid_) vkDestroyPipeline(device_, std::exchange(p, VK_NULL_HANDLE), nullptr);
    vkDestroySampler(device_, std::exchange(sampler_, VK_NULL_HANDLE), nullptr);
    vkDestroyPipelineLayout(device_, std::exchange(layout_, VK_NULL_HANDLE), nullptr);
    vkDestroyDescriptorSetLayout(device_, std::exchange(setLayout_, VK_NULL_HANDLE), nullptr);
    device_ = VK_NULL_HANDLE;
}

void Culler::destroyTarget() {
    for (VkImageView v : levels_) vkDestroyImageView(device_, v, nullptr);
    levels_.clear(), levelSets_.clear();
    vkDestroyImageView(device_, std::exchange(view_, VK_NULL_HANDLE), nullptr);
    vkDestroyImage(device_, std::exchange(image_, VK_NULL_HANDLE), nullptr);
    vkFreeMemory(device_, std::exchange(imageMemory_, VK_NULL_HANDLE), nullptr);
    vkDestroyDescriptorPool(device_, std::exchange(pool_, VK_NULL_HANDLE), nullptr);
}

void Culler::setTarget(VkImageView depth, VkExtent2D extent, VkSampleCountFlagBits samples) {
    destroyTarget();
    depthExtent_ = extent, samples_ = samples, fresh_ = true;
    extent_ = {std::bit_ceil((extent.width + 1) / 2), std::bit_ceil((extent.height + 1) / 2)};
    const uint32_t n = uint32_t(std::bit_width(std::max(extent_.width, extent_.height)));
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = VK_FORMAT_R32_SFLOAT;
    ci.extent = {extent_.width, extent_.height, 1};
    ci.mipLevels = n, ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    CULL_CHECK(vkCreateImage(device_, &ci, nullptr, &image_));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(device_, image_, &req);
    const VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size,
                                  memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    CULL_CHECK(vkAllocateMemory(device_, &ai, nullptr, &imageMemory_));
    CULL_CHECK(vkBindImageMemory(device_, image_, imageMemory_, 0));
    auto view = [&](uint32_t level, uint32_t count) {
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = image_, vi.viewType = VK_IMAGE_VIEW_TYPE_2D, vi.format = VK_FORMAT_R32_SFLOAT;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, count, 0, 1};
        VkImageView v;
        CULL_CHECK(vkCreateImageView(device_, &vi, nullptr, &v));
        return v;
    };
    view_ = view(0, n);
    for (uint32_t l = 0; l < n; ++l) levels_.push_back(view(l, 1));

    const VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, n + 1}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, n + 1}};
    const VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, n + 1, 2, sizes};
    CULL_CHECK(vkCreateDescriptorPool(device_, &pi, nullptr, &pool_));
    auto set = [&](VkImageView source, VkImageLayout layout, VkImageView level) {
        const VkDescriptorSetAllocateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, pool_, 1, &setLayout_};
        VkDescriptorSet s;
        CULL_CHECK(vkAllocateDescriptorSets(device_, &si, &s));
        const VkDescriptorImageInfo in{sampler_, source, layout}, out{VK_NULL_HANDLE, level, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
        w[0].dstSet = w[1].dstSet = s, w[1].dstBinding = 1, w[0].descriptorCount = w[1].descriptorCount = 1;
        w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, w[0].pImageInfo = &in;
        w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, w[1].pImageInfo = &out;
        vkUpdateDescriptorSets(device_, 2, w, 0, nullptr);
        return s;
    };
    for (uint32_t l = 0; l < n; ++l)
        levelSets_.push_back(l ? set(levels_[l - 1], VK_IMAGE_LAYOUT_GENERAL, levels_[l])
                               : set(depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, levels_[0]));
    cullSet_ = set(view_, VK_IMAGE_LAYOUT_GENERAL, levels_[0]);
}

void Culler::beginFrame(uint32_t frameIndex) {
    frame_ = frameIndex;
    viewFirst_ = drawCount_ = clusterCount_ = triangles_ = 0;
    for (Buf& b : retired_[frame_]) destroy(b);
    retired_[frame_].clear();
    stats_.lastSubmitted = stats_.lastDrawn = 0;
    if (const uint32_t n = std::exchange(submitted_[frame_], 0)) {
        uint32_t t[2];
        std::memcpy(t, counts_[frame_].mapped + size_t(last_[frame_]) * sizeof t, sizeof t);
        ++stats_.frames, stats_.submitted += n, stats_.drawn += t[0], stats_.late += t[1];
        stats_.lastSubmitted = n, stats_.lastDrawn = t[0];
    }
}

void Culler::beginView() {
    viewFirst_ += drawCount_;
    drawCount_ = clusterCount_ = triangles_ = 0;
}

uint32_t Culler::add(const Draw& d) {
    const uint32_t clusters = clusterCount(d.indexCount);
    if (!clusters || viewFirst_ + drawCount_ >= kMaxDraws || clusterCount_ + clusters > kMaxClusters) return kNone;
    const GpuDraw g{d.clip, glm::vec4(d.eye, 0), d.vertices, d.indices, d.clusters, d.firstIndex, d.indexCount / 3, clusterCount_, clusters, d.flags, 0};
    std::memcpy(draws_[frame_].mapped + size_t(viewFirst_ + drawCount_) * sizeof g, &g, sizeof g);
    clusterCount_ += clusters, triangles_ += d.indexCount / 3;
    return drawCount_++;
}

void Culler::layOut(VkCommandBuffer cmd) {
    if (!std::exchange(fresh_, false)) return;
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.dstStageMask = kCompute, b.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image_, b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
    VkDependencyInfo d{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    d.imageMemoryBarrierCount = 1, d.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &d);
}

void Culler::record(VkCommandBuffer cmd, Phase phase, glm::vec2 size, bool triangles, VkSampleCountFlagBits samples, bool mainView) {
    if (!drawCount_) return;
    grow(work_, VkDeviceSize(clusterCount_) * 24, 0); // cull.comp Work
    grow(scan_, VkDeviceSize(clusterCount_) * sizeof(glm::uvec2), 0);
    for (Buf& b : out_) grow(b, VkDeviceSize(triangles_) * 3 * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    layOut(cmd);
    // Uploaded meshes and clusters, and the lists' readers (the view, phase or frame before).
    barrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT | kCompute | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT,
            VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, kCompute, kStorage);
    const Push push{draws_[frame_].address + VkDeviceSize(viewFirst_) * sizeof(GpuDraw), work_.address, scan_.address, blocks_.address, args_.address,
                    out_[0].address, out_[1].address, counts_[frame_].address, drawCount_, clusterCount_, uint32_t(phase),
                    (triangles ? 1u : 0u) | (samples == VK_SAMPLE_COUNT_1_BIT ? 2u : 0u), size, kMaxDraws}; // sample points vary with MSAA
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &cullSet_, 0, nullptr);
    vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, &push);
    const uint32_t rows = (clusterCount_ + kGroupsX - 1) / kGroupsX, columns = std::min(clusterCount_, kGroupsX);
    const std::array<glm::uvec2, 5> groups = {glm::uvec2(columns, rows), {(clusterCount_ + 255) / 256, 1}, {1, 1}, {columns, rows}, {(drawCount_ + 63) / 64, 1}};
    for (size_t s = 0; s < stages_.size(); ++s) {
        if (s) barrier(cmd, kCompute, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, kCompute, kStorage);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, stages_[s]);
        vkCmdDispatch(cmd, groups[s].x, groups[s].y, 1);
    }
    barrier(cmd, kCompute, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, // the draws, and beginFrame's read of the counts
            VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT | VK_PIPELINE_STAGE_2_HOST_BIT,
            VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT | VK_ACCESS_2_HOST_READ_BIT);
    if (mainView && phase != Phase::Early) submitted_[frame_] = triangles_, last_[frame_] = phase;
}

void Culler::recordPyramid(VkCommandBuffer cmd) {
    layOut(cmd);
    barrier(cmd, kCompute, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, kCompute, kStorage | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    glm::ivec2 source(depthExtent_.width, depthExtent_.height);
    for (size_t l = 0; l < levels_.size(); ++l) {
        if (l < 2) vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pyramid_[l == 0 && samples_ != VK_SAMPLE_COUNT_1_BIT]);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &levelSets_[l], 0, nullptr);
        vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof source, &source);
        const uint32_t w = std::max(1u, extent_.width >> l), h = std::max(1u, extent_.height >> l);
        vkCmdDispatch(cmd, (w + 7) / 8, (h + 7) / 8, 1);
        barrier(cmd, kCompute, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, kCompute, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        source = {int(w), int(h)};
    }
}

void Culler::draw(VkCommandBuffer cmd, uint32_t slot, int list) const {
    constexpr VkDeviceSize stride = sizeof(VkDrawIndexedIndirectCommand);
    vkCmdDrawIndexedIndirect(cmd, args_.buffer, (VkDeviceSize(list) * kMaxDraws + slot) * stride, 1, uint32_t(stride));
}

} // namespace ou::render::vkcull
