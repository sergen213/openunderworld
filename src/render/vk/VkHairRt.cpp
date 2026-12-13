// Strand hair BLAS (VkHairRt.hpp; docs/hair/RAY_TRACING.md). Per frame with hair RT: hair_rt_build.comp writes the traced
// subset's points and segment AABBs from the render buffers hair_follow.comp just wrote, then one procedural BLAS (a
// geometry per group) is rebuilt (PREFER_FAST_BUILD) or refit in place; its TLAS instance and geometry records go to
// VkRenderer. Structures of an old group layout are destroyed once the frames in flight are done with them.
#include "render/vk/VkHairRt.hpp"

#include "render/vk/VkHair.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

namespace ou::render::vkhair {

namespace {
const uint32_t kRtBuildSpv[] = {
#include "hair_rt_build.comp.inc"
};

void check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw std::runtime_error(std::string("hair rt: ") + what + " failed (" + std::to_string(int(r)) + ")");
}

uint32_t memoryType(VkPhysicalDevice gpu, uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(gpu, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
        if ((bits >> i & 1u) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    throw std::runtime_error("hair: no memory type");
}

void barrier(VkCommandBuffer cmd, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
    VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    mb.srcStageMask = srcStage, mb.srcAccessMask = srcAccess, mb.dstStageMask = dstStage, mb.dstAccessMask = dstAccess;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.memoryBarrierCount = 1;
    di.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &di);
}

struct BuildPush { // hair_rt_build.comp RtBuildPush
    uint32_t pps, strands, drawStrands, pad2;
    glm::vec4 radius;
    uint32_t pointBase, segBase, pad0, pad1;
};
static_assert(sizeof(BuildPush) == 48);

constexpr VkPipelineStageFlags2 kAsBuild = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
constexpr VkPipelineStageFlags2 kTracers = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

// Traced strands per group: the trace cost is flat from 512 to 1024 and grows past 2048 [O docs/hair/RAY_TRACING.md
// profile]; reflections and local-light shadows of ~1k widened tubes read as the drawn hair. OU_HAIR_RT_STRANDS overrides.
uint32_t tracedTarget(hair::Quality q) {
    if (const char* e = std::getenv("OU_HAIR_RT_STRANDS"); e && std::atoi(e) > 0) return uint32_t(std::atoi(e));
    switch (q) {
    case hair::Quality::Ultra: return 1536;
    case hair::Quality::Cinematic: return 2048;
    case hair::Quality::Low:
    case hair::Quality::Medium: return 512;
    default: return 1024;
    }
}
// Frames between full rebuilds; refits in between (OU_HAIR_RT_REBUILD: 1 = rebuild every frame).
uint32_t rebuildEvery() {
    static const uint32_t n = [] {
        const char* e = std::getenv("OU_HAIR_RT_REBUILD");
        return e && std::atoi(e) > 0 ? uint32_t(std::atoi(e)) : 8u;
    }();
    return n;
}

struct Retired {
    VkDevice device;
    GpuBuffer buffers[4];
    VkAccelerationStructureKHR as;
    PFN_vkDestroyAccelerationStructureKHR destroyAs;
    VkDescriptorPool pool;
    uint32_t frames;
};
std::vector<Retired> gRetired; // shortcut: one HairRt per process (VkRenderer's member); a member list if that changes

void collectRetired(bool all) {
    std::erase_if(gRetired, [&](Retired& r) {
        if (!all && r.frames-- > 0) return false;
        if (r.as) r.destroyAs(r.device, r.as, nullptr);
        for (GpuBuffer& b : r.buffers) destroy(r.device, b);
        if (r.pool) vkDestroyDescriptorPool(r.device, r.pool, nullptr);
        return true;
    });
}
} // namespace

GpuBuffer createBuffer(VkPhysicalDevice gpu, VkDevice device, VkDeviceSize size, VkBufferUsageFlags usage, bool host) {
    GpuBuffer b;
    b.size = std::max<VkDeviceSize>(size, 16);
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = b.size;
    bci.usage = usage;
    check(vkCreateBuffer(device, &bci, nullptr, &b.buf), "vkCreateBuffer");
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device, b.buf, &req);
    const bool addr = usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateFlagsInfo flags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, nullptr, VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT, 0};
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, addr ? &flags : nullptr};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = memoryType(gpu, req.memoryTypeBits,
                                     host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                          : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    check(vkAllocateMemory(device, &mai, nullptr, &b.mem), "vkAllocateMemory");
    check(vkBindBufferMemory(device, b.buf, b.mem, 0), "vkBindBufferMemory");
    if (host) check(vkMapMemory(device, b.mem, 0, VK_WHOLE_SIZE, 0, &b.map), "vkMapMemory");
    if (addr) {
        const VkBufferDeviceAddressInfo ai{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, b.buf};
        b.address = vkGetBufferDeviceAddress(device, &ai);
    }
    return b;
}

void destroy(VkDevice device, GpuBuffer& b) {
    if (b.buf) vkDestroyBuffer(device, b.buf, nullptr);
    if (b.mem) vkFreeMemory(device, b.mem, nullptr);
    b = {};
}

GpuImage createImage(VkPhysicalDevice gpu, VkDevice device, VkFormat format, uint32_t size, VkImageUsageFlags usage, VkImageAspectFlags aspect) {
    GpuImage img;
    img.size = size;
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = format;
    ici.extent = {size, size, 1};
    ici.mipLevels = ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = usage;
    check(vkCreateImage(device, &ici, nullptr, &img.image), "vkCreateImage");
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(device, img.image, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = memoryType(gpu, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    check(vkAllocateMemory(device, &mai, nullptr, &img.mem), "vkAllocateMemory");
    check(vkBindImageMemory(device, img.image, img.mem, 0), "vkBindImageMemory");
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = img.image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = format;
    vci.subresourceRange = {aspect, 0, 1, 0, 1};
    check(vkCreateImageView(device, &vci, nullptr, &img.view), "vkCreateImageView");
    return img;
}

void destroy(VkDevice device, GpuImage& i) {
    if (i.view) vkDestroyImageView(device, i.view, nullptr);
    if (i.image) vkDestroyImage(device, i.image, nullptr);
    if (i.mem) vkFreeMemory(device, i.mem, nullptr);
    i = {};
}

bool HairRt::init(VkPhysicalDevice gpu, VkDevice device, VkPipelineCache cache) {
    gpu_ = gpu, device_ = device;
    auto load = [&](auto& fn, const char* name) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(vkGetDeviceProcAddr(device, name));
        return fn != nullptr;
    };
    if (!load(create_, "vkCreateAccelerationStructureKHR") || !load(destroy_, "vkDestroyAccelerationStructureKHR") ||
        !load(sizes_, "vkGetAccelerationStructureBuildSizesKHR") || !load(build_, "vkCmdBuildAccelerationStructuresKHR") ||
        !load(asAddress_, "vkGetAccelerationStructureDeviceAddressKHR")) {
        device_ = VK_NULL_HANDLE;
        return false;
    }
    VkPhysicalDeviceAccelerationStructurePropertiesKHR ap{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
    VkPhysicalDeviceProperties2 p{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &ap};
    vkGetPhysicalDeviceProperties2(gpu, &p);
    scratchAlign_ = std::max<VkDeviceSize>(ap.minAccelerationStructureScratchOffsetAlignment, 1);
    VkDescriptorSetLayoutBinding b[3];
    for (uint32_t i = 0; i < 3; ++i) b[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    const VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 3, b};
    check(vkCreateDescriptorSetLayout(device, &lci, nullptr, &setLayout_), "vkCreateDescriptorSetLayout");
    const VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(BuildPush)};
    const VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &setLayout_, 1, &pcr};
    check(vkCreatePipelineLayout(device, &plci, nullptr, &layout_), "vkCreatePipelineLayout");
    const VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, sizeof kRtBuildSpv, kRtBuildSpv};
    VkShaderModule m;
    check(vkCreateShaderModule(device, &smci, nullptr, &m), "vkCreateShaderModule");
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", nullptr};
    ci.layout = layout_;
    const VkResult r = vkCreateComputePipelines(device, cache, 1, &ci, nullptr, &pipeline_);
    vkDestroyShaderModule(device, m, nullptr);
    check(r, "vkCreateComputePipelines");
    return true;
}

void HairRt::shutdown() {
    if (!device_) return;
    destroyStructures();
    collectRetired(true);
    vkDestroyPipeline(device_, std::exchange(pipeline_, VK_NULL_HANDLE), nullptr);
    vkDestroyPipelineLayout(device_, std::exchange(layout_, VK_NULL_HANDLE), nullptr);
    vkDestroyDescriptorSetLayout(device_, std::exchange(setLayout_, VK_NULL_HANDLE), nullptr);
    device_ = VK_NULL_HANDLE;
}

// Into the retired list: frames in flight may still trace the BLAS / read the points.
void HairRt::destroyStructures() {
    if (blas_ || points_.buf || pool_)
        gRetired.push_back({device_, {points_, aabbs_, scratch_, asBuffer_}, blas_, destroy_, pool_, kFrames + 1});
    points_ = aabbs_ = scratch_ = asBuffer_ = {};
    blas_ = VK_NULL_HANDLE, blasAddress_ = 0, pool_ = VK_NULL_HANDLE;
    sets_.clear();
    groups_.clear();
    built_ = false;
    stats_.blasBytes = 0;
}

void HairRt::deactivate() {
    if (active_) instanceChanged_ = true;
    active_ = false;
    if (device_) destroyStructures(); // hair memory goes with the hair (rebuilt in a frame when it returns)
    collectRetired(false);
}

bool HairRt::build(VkCommandBuffer cmd, const HairRenderer& hair, const hair::Frame* frame, uint32_t frameIndex) {
    if (!device_ || !frame || !frame->rt || !hair.active()) {
        deactivate();
        return false;
    }
    collectRetired(false);
    std::vector<HairRenderer::DrawGroup> drawn;
    hair.drawGroups(drawn);
    if (drawn.empty() || drawn.size() > kMaxRecords) {
        deactivate();
        return false;
    }
    // This frame's group layout: up to `target` of the drawn strands traced, spread evenly (a fixed count, so the LOD's
    // changing draw count keeps the structures and refits).
    const uint32_t target = tracedTarget(frame->quality);
    std::vector<Group> want(drawn.size());
    uint32_t points = 0, segs = 0;
    for (size_t i = 0; i < drawn.size(); ++i) {
        const auto& d = drawn[i];
        Group& g = want[i];
        g.render = d.render, g.pps = d.pps;
        g.strands = std::min(target, d.strands);
        g.pointBase = points, g.segBase = segs;
        points += g.strands * g.pps, segs += g.strands * (g.pps - 1);
    }
    const bool same = want.size() == groups_.size() && std::equal(want.begin(), want.end(), groups_.begin(), [](const Group& a, const Group& b) {
        return a.pps == b.pps && a.strands == b.strands;
    });
    std::vector<VkAccelerationStructureGeometryKHR> geoms(want.size(), {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR});
    std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges(want.size());
    std::vector<uint32_t> counts(want.size());
    auto fillGeometries = [&] {
        for (size_t i = 0; i < want.size(); ++i) {
            auto& g = geoms[i];
            g.geometryType = VK_GEOMETRY_TYPE_AABBS_KHR;
            // Not opaque (the candidate loop decides); each segment reported once (transmittance multiplies per hit).
            g.flags = VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;
            g.geometry.aabbs.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR;
            g.geometry.aabbs.data.deviceAddress = aabbs_.address + VkDeviceAddress(want[i].segBase) * sizeof(VkAabbPositionsKHR);
            g.geometry.aabbs.stride = sizeof(VkAabbPositionsKHR);
            counts[i] = want[i].strands * (want[i].pps - 1);
            ranges[i] = {counts[i], 0, 0, 0};
        }
    };
    VkAccelerationStructureBuildGeometryInfoKHR bi{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    bi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    bi.flags = VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
    bi.geometryCount = uint32_t(geoms.size());
    bi.pGeometries = geoms.data();
    try {
        if (!same) {
            destroyStructures();
            groups_ = want;
            const VkBufferUsageFlags addr = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
            points_ = createBuffer(gpu_, device_, VkDeviceSize(points) * 16, addr, false);
            aabbs_ = createBuffer(gpu_, device_, VkDeviceSize(segs) * sizeof(VkAabbPositionsKHR),
                                  addr | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, false);
            fillGeometries();
            bi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
            VkAccelerationStructureBuildSizesInfoKHR sz{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
            sizes_(device_, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bi, counts.data(), &sz);
            asBuffer_ = createBuffer(gpu_, device_, sz.accelerationStructureSize,
                                     VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, false);
            scratch_ = createBuffer(gpu_, device_, std::max(sz.buildScratchSize, sz.updateScratchSize) + scratchAlign_, addr, false);
            VkAccelerationStructureCreateInfoKHR aci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
            aci.buffer = asBuffer_.buf;
            aci.size = sz.accelerationStructureSize;
            aci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
            check(create_(device_, &aci, nullptr, &blas_), "vkCreateAccelerationStructureKHR");
            const VkAccelerationStructureDeviceAddressInfoKHR dai{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR, nullptr, blas_};
            blasAddress_ = asAddress_(device_, &dai);
            stats_.blasBytes = sz.accelerationStructureSize;
            const uint32_t nsets = uint32_t(groups_.size()) * kFrames;
            const VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nsets * 3};
            const VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, nsets, 1, &ps};
            check(vkCreateDescriptorPool(device_, &pci, nullptr, &pool_), "vkCreateDescriptorPool");
            sets_.resize(nsets);
            const std::vector<VkDescriptorSetLayout> layouts(nsets, setLayout_);
            const VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, pool_, nsets, layouts.data()};
            check(vkAllocateDescriptorSets(device_, &ai, sets_.data()), "vkAllocateDescriptorSets");
            instanceChanged_ = true;
        } else {
            for (size_t i = 0; i < want.size(); ++i) groups_[i].render = want[i].render;
            fillGeometries();
        }
    } catch (const std::exception&) {
        deactivate(); // out of memory: the hair stays out of the rays this frame
        return false;
    }
    // Records: the groups' points, pps and albedo (sun.glsl ouHairCandidate / ouRtHit).
    std::vector<HairRtRecord> recs(groups_.size());
    for (size_t i = 0; i < groups_.size(); ++i) {
        const glm::vec3 c = glm::clamp(drawn[i].color, glm::vec3(0), glm::vec3(1));
        recs[i].vertices = points_.address + VkDeviceAddress(groups_[i].pointBase) * 16;
        recs[i].firstIndex = groups_[i].pps;
        recs[i].pad = uint32_t(std::lround(c.r * 255)) | uint32_t(std::lround(c.g * 255)) << 8 | uint32_t(std::lround(c.b * 255)) << 16 | 0xFF000000u;
    }
    if (recs.size() != records_.size() || std::memcmp(recs.data(), records_.data(), recs.size() * sizeof(HairRtRecord)) != 0) {
        records_ = std::move(recs);
        recordsChanged_ = true;
    }

    // Points / AABBs from this frame's render buffers (hair_follow.comp wrote them; earlier frames may still trace the
    // previous ones and the BLAS).
    barrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | kTracers | kAsBuild, VK_ACCESS_2_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_);
    for (size_t i = 0; i < groups_.size(); ++i) {
        const Group& g = groups_[i];
        const VkDescriptorSet set = sets_[i * kFrames + frameIndex];
        const VkDescriptorBufferInfo infos[3] = {{g.render, 0, VK_WHOLE_SIZE}, {points_.buf, 0, VK_WHOLE_SIZE}, {aabbs_.buf, 0, VK_WHOLE_SIZE}};
        VkWriteDescriptorSet w[3];
        for (uint32_t b = 0; b < 3; ++b) {
            w[b] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w[b].dstSet = set, w[b].dstBinding = b, w[b].descriptorCount = 1;
            w[b].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, w[b].pBufferInfo = &infos[b];
        }
        vkUpdateDescriptorSets(device_, 3, w, 0, nullptr);
        const auto& d = drawn[i];
        const float k = float(d.strands) / float(g.strands); // drawn strands per tube: as wide as they are together
        const BuildPush pc{g.pps, g.strands, d.strands, 0, glm::vec4(0.5f * d.thicknessRoot * k, 0.5f * d.thicknessTip * k, 0, 0),
                           g.pointBase, g.segBase, 0, 0};
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cmd, (g.strands * g.pps + 63) / 64, 1, 1);
    }
    barrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT, kAsBuild,
            VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
    // Refit between periodic rebuilds: the strands keep their order, only their bounds move.
    const bool refit = built_ && framesSinceBuild_ + 1 < rebuildEvery();
    bi.mode = refit ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    bi.srcAccelerationStructure = refit ? blas_ : VK_NULL_HANDLE;
    bi.dstAccelerationStructure = blas_;
    bi.scratchData.deviceAddress = (scratch_.address + scratchAlign_ - 1) / scratchAlign_ * scratchAlign_;
    const VkAccelerationStructureBuildRangeInfoKHR* rp = ranges.data();
    build_(cmd, 1, &bi, &rp);
    framesSinceBuild_ = refit ? framesSinceBuild_ + 1 : 0;
    ++(refit ? stats_.refits : stats_.rebuilds);
    built_ = true;
    barrier(cmd, kAsBuild | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT, kAsBuild | kTracers,
            VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT);
    stats_.strands = stats_.segments = 0;
    for (const Group& g : groups_) stats_.strands += g.strands, stats_.segments += g.strands * (g.pps - 1);
    if (!active_) instanceChanged_ = true;
    active_ = true;
    return true;
}

bool HairRt::instance(VkAccelerationStructureInstanceKHR& out, uint32_t customIndex) const {
    if (!active_ || !blasAddress_) return false;
    out = {};
    out.transform.matrix[0][0] = out.transform.matrix[1][1] = out.transform.matrix[2][2] = 1.0f; // render points are world
    out.instanceCustomIndex = customIndex;
    out.mask = 16; // sun.glsl kOuMaskHair
    out.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    out.accelerationStructureReference = blasAddress_;
    return true;
}

} // namespace ou::render::vkhair
