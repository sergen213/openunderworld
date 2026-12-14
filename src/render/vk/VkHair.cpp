// Strand hair, Vulkan side (VkHair.hpp; docs/hair/GPU_SIMULATION.md "One frame", docs/RENDERING.md "Strand hair").
// Per instance and groom: the groups drawn at this quality, each simulated as hair::RefSolver packs it (a guide prefix =
// the LOD, same uniforms), in the frame's one command buffer: hair_skin (root frames, capsules) -> hair_sim per substep ->
// hair_sdf (collision=sdf: a closed proxy built from the groom's capsules) -> hair_skin render frames -> hair_follow into
// render positions, which shadow / pre-pass / main / motion draws pull as camera-facing ribbons (hair_strands.vert).
#include "render/vk/VkHair.hpp"

#include "hair/Groom.hpp"
#include "hair/RefSolver.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace ou::render::vkhair {

namespace {
const uint32_t kSkinSpv[] = {
#include "hair_skin.comp.inc"
};
const uint32_t kSimSpv[] = {
#include "hair_sim.comp.inc"
};
const uint32_t kFollowSpv[] = {
#include "hair_follow.comp.inc"
};
const uint32_t kSdfSpv[] = {
#include "hair_sdf.comp.inc"
};
const uint32_t kStrandsVert[] = {
#include "hair_strands.vert.inc"
};
const uint32_t kStrandsFrag[] = {
#include "hair_strands.frag.inc"
};
const uint32_t kPrepassFrag[] = {
#include "hair_prepass.frag.inc"
};
const uint32_t kShadowFrag[] = {
#include "hair_shadow.frag.inc"
};
const uint32_t kMotionFrag[] = {
#include "hair_motion.frag.inc"
};
// HairOit: blended transparency (docs/hair/OIT.md) and the debug views.
const uint32_t kOitAccumFrag[] = { // hair_strands.frag -DOU_HAIR_OIT
#include "hair_oit_accum.frag.inc"
};
const uint32_t kOitDepthFrag[] = {
#include "hair_oit_depth.frag.inc"
};
const uint32_t kOitCompositeFrag[] = {
#include "hair_oit_composite.frag.inc"
};
const uint32_t kOitCompositeMsFrag[] = {
#include "hair_oit_composite_ms.frag.inc"
};
const uint32_t kFullscreenVert[] = { // the scene's fullscreen triangle
#include "post.vert.inc"
};
const uint32_t kDebugVert[] = {
#include "hair_debug.vert.inc"
};
const uint32_t kDebugFrag[] = {
#include "hair_debug.frag.inc"
};

using hair::gpu::HairCapsule;
using hair::gpu::HairCollVertex;
using hair::gpu::HairPush;
using hair::gpu::HairSimUniforms;

constexpr uint32_t kSimBindings = 18;          // hair_common.glsl set 0
constexpr uint32_t kGroup = 64;                // hair compute workgroup (kHairGroupSize)
// Continuous LOD (docs/hair/CONTINUOUS_LOD.md): a view draws the fraction of the strands at which each one, widened to
// keep the coverage, is kLodPixels wide in that view (sun cascade texels for the shadow tiles), at least kLodMin.
constexpr float kLodPixels = 1.0f, kLodMin = 1.0f / 64.0f;
constexpr float kMinStrandPixels = 1.0f;       // ribbons are at least this wide; thinner strands keep coverage by dither
constexpr float kModeColor = 0, kModeShadow = 1, kModeLinear = 2, kModeMotion = 3; // hair_strands.glsl
constexpr float kModeSoft = 4; // HairLook hook: hair_strands.vert / .frag soft-edge pass
constexpr float kModeCore = 5, kModeFringe = 6, kModeMotionBlended = 7; // HairOit: hair_strands.glsl blended modes
// HairOit: the fringe's targets (hair_oit.glsl): weighted sums, transmittance, nearest depth (R32 when it blends).
constexpr VkFormat kOitAccumFormat = VK_FORMAT_R16G16B16A16_SFLOAT, kOitRevealFormat = VK_FORMAT_R16_SFLOAT;
constexpr uint32_t kDebugBindings = 8; // hair_debug.vert set 0
struct DebugPush { // hair_debug.vert HairDebugPush
    glm::mat4 viewProj;
    glm::vec4 view;   // width, height, kind, LOD fraction
    glm::ivec4 counts; // points per strand, guides, strands, drawn strands
};
static_assert(sizeof(DebugPush) == 96);

void check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw std::runtime_error(std::string("hair: ") + what + " failed (" + std::to_string(int(r)) + ")");
}

struct alignas(16) DrawUniforms { // hair_strands.glsl HairDrawBlock (std140)
    glm::mat4 current{1}, previous{1};
    glm::vec4 colorRoot{0}, colorTip{0}, shape{0}, shade{0};
    glm::ivec4 counts{0};
    glm::vec4 light[9]{}; // HairLook hook: View::light; light[0].w < 0 = none (generic light)
};
struct DrawPush { // hair_strands.glsl HairDrawPush
    glm::mat4 viewProj;
    glm::vec4 eye, viewport;
};
static_assert(sizeof(DrawPush) == 96);

struct Buffer {
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    void* map = nullptr;
    VkDeviceSize size = 0;
};

hair::Quality presetQuality(hair::Quality q) { return q == hair::Quality::Adaptive ? hair::Quality::High : q; }

} // namespace

// ---- per-instance resources ----
struct HairRenderer::Res {
    struct Group {
        uint32_t index = 0, pps = 0, guides = 0, follow = 0, strands = 0, colliders = 0;
        int localIterations = 2;
        float lodFraction = 1; // Main view, for debug roots and LOD.
        HairSimUniforms base{};
        hair::Material material;
        Buffer rest, infl, pos, prev, last, state, collider, capsules, followOff, tangent, render[kFrames];
        Buffer simUbo[kFrames], drawUbo[kFrames];
        VkDescriptorSet sim[kFrames]{}, draw[kFrames][2]{}; // draw[f][0]: previous = the other frame's render, [1]: own
        VkDescriptorSet debug[kFrames]{}; // HairOit: hair_debug.vert set 0
    };
    VkDevice device = VK_NULL_HANDLE;
    const hair::Groom* groom = nullptr;
    uint64_t version = 0;
    hair::Quality quality = hair::Quality::Original;
    int follow = 0;
    std::vector<Group> groups;
    uint32_t boneCount = 0, collVerts = 0, collTris = 0;
    Buffer bones[kFrames], collRest, collSkinned, collIdx, sdf, sdfBounds;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    std::vector<std::pair<Buffer, Buffer*>> uploads; // staging -> device buffer, recorded by the first simulate
    std::vector<Buffer> staging;
    std::vector<VkDeviceMemory> memory;             // every allocation (destroy)
    std::vector<VkBuffer> buffers;
    uint64_t bytes = 0, lastUse = 0;
    hair::SubstepClock clock;
    std::vector<hair::SubstepClock::Substep> plan;
    std::vector<glm::mat4> lastBones;
    // Bounding sphere of the drawn strands (bind space, around the root bone; radius = farthest root + its strand length,
    // so it holds every pose) and its world centre this frame: LOD scale and view culling.
    glm::vec3 centre{0}, centreWorld{0};
    float radius = 0;
    uint32_t centreBone = 0;
    float lastGameTime = 0;
    bool haveBones = false, fresh = true, sdfOn = false;
    uint64_t renderSerial[kFrames]{};
    bool prevValid = false;

    ~Res() {
        if (!device) return;
        for (VkBuffer b : buffers) vkDestroyBuffer(device, b, nullptr);
        for (VkDeviceMemory m : memory) vkFreeMemory(device, m, nullptr);
        if (pool) vkDestroyDescriptorPool(device, pool, nullptr);
    }
};

namespace {
uint32_t memoryType(VkPhysicalDevice gpu, uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(gpu, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
        if ((bits >> i & 1u) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    throw std::runtime_error("hair: no memory type");
}

Buffer makeBuffer(HairRenderer::Res& r, VkPhysicalDevice gpu, VkDeviceSize size, VkBufferUsageFlags usage, bool host) {
    Buffer b;
    b.size = std::max<VkDeviceSize>(size, 16);
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = b.size;
    bci.usage = usage;
    check(vkCreateBuffer(r.device, &bci, nullptr, &b.buf), "vkCreateBuffer");
    r.buffers.push_back(b.buf);
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(r.device, b.buf, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = memoryType(gpu, req.memoryTypeBits,
                                     host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                          : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    check(vkAllocateMemory(r.device, &mai, nullptr, &b.mem), "vkAllocateMemory");
    r.memory.push_back(b.mem);
    check(vkBindBufferMemory(r.device, b.buf, b.mem, 0), "vkBindBufferMemory");
    if (host) check(vkMapMemory(r.device, b.mem, 0, VK_WHOLE_SIZE, 0, &b.map), "vkMapMemory");
    r.bytes += req.size;
    return b;
}

constexpr VkBufferUsageFlags kSsbo = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                     VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

// Device-local SSBO filled from `bytes` by the first simulate (staging copy).
Buffer staticBuffer(HairRenderer::Res& r, VkPhysicalDevice gpu, const void* data, size_t bytes, Buffer* slot) {
    *slot = makeBuffer(r, gpu, bytes, kSsbo, false);
    if (bytes) {
        Buffer s = makeBuffer(r, gpu, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
        r.bytes -= s.size; // staging is short-lived: not counted
        std::memcpy(s.map, data, bytes);
        r.uploads.push_back({s, slot});
    }
    return *slot;
}

void memoryBarrier(VkCommandBuffer cmd, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage,
                   VkAccessFlags2 dstAccess) {
    VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    mb.srcStageMask = srcStage, mb.srcAccessMask = srcAccess, mb.dstStageMask = dstStage, mb.dstAccessMask = dstAccess;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.memoryBarrierCount = 1;
    di.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &di);
}
void computeBarrier(VkCommandBuffer cmd) {
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
}

VkShaderModule shaderModule(VkDevice device, const uint32_t* code, size_t bytes) {
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = bytes;
    ci.pCode = code;
    VkShaderModule m;
    check(vkCreateShaderModule(device, &ci, nullptr, &m), "vkCreateShaderModule");
    return m;
}
} // namespace

std::string probe(VkPhysicalDevice gpu) {
    if (const char* off = std::getenv("OU_VK_NO_HAIR"); off && *off == '1') return "OU_VK_NO_HAIR=1";
    // Every hair stage is compute + vertex pulling (storage buffer reads in the vertex stage) on core Vulkan 1.3.
    (void)gpu;
    return {};
}

HairRenderer::HairRenderer() = default;
HairRenderer::~HairRenderer() { shutdown(); }

void HairRenderer::init(const Device& d, std::string reason) {
    dev_ = d;
    status_ = {};
    status_.supported = reason.empty();
    status_.reason = std::move(reason);
    if (!status_.supported) return;
    try {
        VkDescriptorSetLayoutBinding sb[kSimBindings];
        for (uint32_t i = 0; i < kSimBindings; ++i)
            sb[i] = {i, i == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        lci.bindingCount = kSimBindings;
        lci.pBindings = sb;
        check(vkCreateDescriptorSetLayout(dev_.device, &lci, nullptr, &simSetLayout_), "vkCreateDescriptorSetLayout");
        const VkShaderStageFlags drawStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        const VkDescriptorSetLayoutBinding db[4] = {
            {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
            {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
            {3, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, drawStages, nullptr},
        };
        lci.bindingCount = 4;
        lci.pBindings = db;
        check(vkCreateDescriptorSetLayout(dev_.device, &lci, nullptr, &drawSetLayout_), "vkCreateDescriptorSetLayout");
        const VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(HairPush)};
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.setLayoutCount = 1;
        plci.pSetLayouts = &simSetLayout_;
        plci.pushConstantRangeCount = 1;
        plci.pPushConstantRanges = &pcr;
        check(vkCreatePipelineLayout(dev_.device, &plci, nullptr, &simLayout_), "vkCreatePipelineLayout");
        auto compute = [&](const uint32_t* code, size_t bytes) {
            VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
            ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
            ci.stage.module = shaderModule(dev_.device, code, bytes);
            ci.stage.pName = "main";
            ci.layout = simLayout_;
            VkPipeline p;
            const VkResult r = vkCreateComputePipelines(dev_.device, dev_.cache, 1, &ci, nullptr, &p);
            vkDestroyShaderModule(dev_.device, ci.stage.module, nullptr);
            check(r, "vkCreateComputePipelines");
            return p;
        };
        skin_ = compute(kSkinSpv, sizeof kSkinSpv);
        sim_ = compute(kSimSpv, sizeof kSimSpv);
        follow_ = compute(kFollowSpv, sizeof kFollowSpv);
        sdf_ = compute(kSdfSpv, sizeof kSdfSpv);
        { // HairOit: the debug views' set (this frame's hair buffers) and the blended composite's (its three targets)
            VkDescriptorSetLayoutBinding b[kDebugBindings];
            for (uint32_t i = 0; i < kDebugBindings; ++i)
                b[i] = {i, i == 7 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr};
            lci.bindingCount = kDebugBindings;
            lci.pBindings = b;
            check(vkCreateDescriptorSetLayout(dev_.device, &lci, nullptr, &debugSetLayout_), "vkCreateDescriptorSetLayout");
            for (uint32_t i = 0; i < 3; ++i) b[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
            lci.bindingCount = 3;
            check(vkCreateDescriptorSetLayout(dev_.device, &lci, nullptr, &oitSetLayout_), "vkCreateDescriptorSetLayout");
            lci.bindingCount = 1;
            check(vkCreateDescriptorSetLayout(dev_.device, &lci, nullptr, &oitNearestSetLayout_), "vkCreateDescriptorSetLayout");
            const VkPushConstantRange dpc{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(DebugPush)};
            plci.pSetLayouts = &debugSetLayout_;
            plci.pPushConstantRanges = &dpc;
            check(vkCreatePipelineLayout(dev_.device, &plci, nullptr, &debugLayout_), "vkCreatePipelineLayout");
            const VkPushConstantRange opc{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 2 * sizeof(glm::vec4)}; // hair_oit.glsl HairOitPush
            plci.pSetLayouts = &oitSetLayout_;
            plci.pPushConstantRanges = &opc;
            check(vkCreatePipelineLayout(dev_.device, &plci, nullptr, &oitLayout_), "vkCreatePipelineLayout");
            VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; // texelFetch only
            sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            check(vkCreateSampler(dev_.device, &sci, nullptr, &oitSampler_), "vkCreateSampler");
            const VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4};
            const VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 2, 1, &ps};
            check(vkCreateDescriptorPool(dev_.device, &dpci, nullptr, &oitPool_), "vkCreateDescriptorPool");
            const VkDescriptorSetLayout oitLayouts[2] = {oitSetLayout_, oitNearestSetLayout_};
            VkDescriptorSet oitSets[2];
            const VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, oitPool_, 2, oitLayouts};
            check(vkAllocateDescriptorSets(dev_.device, &ai, oitSets), "vkAllocateDescriptorSets");
            oitSet_ = oitSets[0], oitNearestSet_ = oitSets[1];
            // The nearest fringe depth blends with MIN: R32 where that blends (most desktop GPUs), else R16 float.
            VkFormatProperties fp;
            vkGetPhysicalDeviceFormatProperties(dev_.gpu, VK_FORMAT_R32_SFLOAT, &fp);
            oitNearestFormat_ = fp.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT ? VK_FORMAT_R32_SFLOAT
                                                                                                          : VK_FORMAT_R16_SFLOAT;
        }
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(dev_.gpu, &props);
        tickMs_ = double(props.limits.timestampPeriod) * 1e-6;
        const VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, nullptr, 0, VK_QUERY_TYPE_TIMESTAMP, kMaxMarks};
        for (Timer& t : timers_) check(vkCreateQueryPool(dev_.device, &qi, nullptr, &t.pool), "vkCreateQueryPool");
        auto on = [](const char* name) { const char* v = std::getenv(name); return v && *v && *v != '0'; };
        profile_ = on("OU_HAIR_PROFILE");
        report_ = profile_ || on("OU_VK_PRESENT_STATS");
    } catch (const std::exception& e) {
        status_.reason = e.what();
    }
}

void HairRenderer::shutdown() {
    if (!dev_.device) return;
    live_.clear();
    retired_.clear();
    destroyPipelines();
    destroyOit();
    printTimes();
    for (Timer& t : timers_) vkDestroyQueryPool(dev_.device, std::exchange(t.pool, VK_NULL_HANDLE), nullptr), t.used = 0;
    profMs_.clear(), drawnStrands_.clear(), timedFrames_ = 0;
    for (VkPipeline* p : {&skin_, &sim_, &follow_, &sdf_}) vkDestroyPipeline(dev_.device, std::exchange(*p, VK_NULL_HANDLE), nullptr);
    vkDestroyPipelineLayout(dev_.device, std::exchange(simLayout_, VK_NULL_HANDLE), nullptr);
    vkDestroyPipelineLayout(dev_.device, std::exchange(drawLayout_, VK_NULL_HANDLE), nullptr);
    vkDestroyDescriptorSetLayout(dev_.device, std::exchange(simSetLayout_, VK_NULL_HANDLE), nullptr);
    vkDestroyDescriptorSetLayout(dev_.device, std::exchange(drawSetLayout_, VK_NULL_HANDLE), nullptr);
    for (VkPipelineLayout* l : {&oitLayout_, &oitAccumLayout_, &debugLayout_}) // HairOit
        vkDestroyPipelineLayout(dev_.device, std::exchange(*l, VK_NULL_HANDLE), nullptr);
    for (VkDescriptorSetLayout* l : {&oitSetLayout_, &oitNearestSetLayout_, &debugSetLayout_})
        vkDestroyDescriptorSetLayout(dev_.device, std::exchange(*l, VK_NULL_HANDLE), nullptr);
    vkDestroyDescriptorPool(dev_.device, std::exchange(oitPool_, VK_NULL_HANDLE), nullptr), oitSet_ = oitNearestSet_ = VK_NULL_HANDLE;
    vkDestroySampler(dev_.device, std::exchange(oitSampler_, VK_NULL_HANDLE), nullptr);
    dev_ = {};
    frame_ = nullptr, active_ = false;
}

void HairRenderer::destroyPipelines() {
    if (!dev_.device) return;
    for (VkPipeline* p : {&color_, &prepass_, &shadow_, &motion_, &soft_}) vkDestroyPipeline(dev_.device, std::exchange(*p, VK_NULL_HANDLE), nullptr); // HairLook hook: soft_
    for (VkPipeline* p : {&oitNearest_, &oitAccum_, &oitColor_, &oitDepth_, &debugOverlay_, &debugTested_}) // HairOit
        vkDestroyPipeline(dev_.device, std::exchange(*p, VK_NULL_HANDLE), nullptr);
}

// HairOit: the blended transparency targets (device idle).
void HairRenderer::destroyOit() {
    if (!dev_.device) return;
    for (OitImage* i : {&oitAccumImg_, &oitRevealImg_, &oitNearestImg_}) {
        vkDestroyImageView(dev_.device, i->view, nullptr);
        vkDestroyImage(dev_.device, i->image, nullptr);
        vkFreeMemory(dev_.device, i->mem, nullptr);
        *i = {};
    }
    oitExtent_ = {}, oitBytes_ = 0;
}

bool HairRenderer::ensureOit(VkExtent2D extent) {
    if (oitAccumImg_.image && extent.width == oitExtent_.width && extent.height == oitExtent_.height) return true;
    if (oitAccumImg_.image) { // the window changed size without a settings change: the frames in flight still use them
        vkDeviceWaitIdle(dev_.device);
        destroyOit();
    }
    try {
        const VkFormat formats[3] = {kOitAccumFormat, kOitRevealFormat, oitNearestFormat_};
        OitImage* images[3] = {&oitAccumImg_, &oitRevealImg_, &oitNearestImg_};
        for (int k = 0; k < 3; ++k) {
            OitImage& o = *images[k];
            VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            ici.imageType = VK_IMAGE_TYPE_2D;
            ici.format = formats[k];
            ici.extent = {extent.width, extent.height, 1};
            ici.mipLevels = ici.arrayLayers = 1;
            ici.samples = k == 2 ? VK_SAMPLE_COUNT_1_BIT : targets_.samples; // the nearest distance: one per pixel
            ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            check(vkCreateImage(dev_.device, &ici, nullptr, &o.image), "vkCreateImage");
            VkMemoryRequirements req;
            vkGetImageMemoryRequirements(dev_.device, o.image, &req);
            VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            mai.allocationSize = req.size;
            mai.memoryTypeIndex = memoryType(dev_.gpu, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            check(vkAllocateMemory(dev_.device, &mai, nullptr, &o.mem), "vkAllocateMemory");
            check(vkBindImageMemory(dev_.device, o.image, o.mem, 0), "vkBindImageMemory");
            oitBytes_ += req.size;
            VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vci.image = o.image;
            vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vci.format = formats[k];
            vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            check(vkCreateImageView(dev_.device, &vci, nullptr, &o.view), "vkCreateImageView");
        }
        VkDescriptorImageInfo info[4];
        VkWriteDescriptorSet w[4];
        for (uint32_t k = 0; k < 4; ++k) { // the composite's three, then the nearest for the accumulation (set 2)
            info[k] = {oitSampler_, images[std::min(k, 2u)]->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            w[k] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w[k].dstSet = k < 3 ? oitSet_ : oitNearestSet_, w[k].dstBinding = k < 3 ? k : 0, w[k].descriptorCount = 1;
            w[k].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, w[k].pImageInfo = &info[k];
        }
        vkUpdateDescriptorSets(dev_.device, 4, w, 0, nullptr);
        oitExtent_ = extent;
        return true;
    } catch (const std::exception& e) { // never used: freed now; blended stays off for this run (opaque strands)
        std::fprintf(stderr, "ou: strand hair blended transparency unavailable (%s): opaque strands\n", e.what());
        destroyOit();
        oitNearestFormat_ = VK_FORMAT_UNDEFINED;
        return false;
    }
}

void HairRenderer::applySettings(const Targets& t) {
    targets_ = t;
    if (!status_.supported || !status_.reason.empty() || !dev_.device) return;
    destroyPipelines();
    destroyOit(); // HairOit: the scene's samples / size may change
    try {
        if (!drawLayout_) {
            const VkDescriptorSetLayout sets[2] = {drawSetLayout_, t.shadowLayout};
            const VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(DrawPush)};
            VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            plci.setLayoutCount = t.shadowLayout ? 2 : 1;
            plci.pSetLayouts = sets;
            plci.pushConstantRangeCount = 1;
            plci.pPushConstantRanges = &pcr;
            check(vkCreatePipelineLayout(dev_.device, &plci, nullptr, &drawLayout_), "vkCreatePipelineLayout");
        }
        if (!oitAccumLayout_ && t.shadowLayout) { // HairOit: the draw layout + the nearest fringe distance as set 2
            const VkDescriptorSetLayout sets[3] = {drawSetLayout_, t.shadowLayout, oitNearestSetLayout_};
            const VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(DrawPush)};
            VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            plci.setLayoutCount = 3;
            plci.pSetLayouts = sets;
            plci.pushConstantRangeCount = 1;
            plci.pPushConstantRanges = &pcr;
            check(vkCreatePipelineLayout(dev_.device, &plci, nullptr, &oitAccumLayout_), "vkCreatePipelineLayout");
        }
        const VkShaderModule vs = shaderModule(dev_.device, kStrandsVert, sizeof kStrandsVert);
        enum class Kind { Color, Prepass, Shadow, Motion, Soft, Oit, OitNearest }; // HairLook hook: Soft; HairOit: Oit, OitNearest (blended fringe)
        auto make = [&](Kind kind, const uint32_t* fsCode, size_t fsBytes) {
            const VkShaderModule fs = shaderModule(dev_.device, fsCode, fsBytes);
            const VkPipelineShaderStageCreateInfo stages[2] = {
                {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", nullptr},
                {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", nullptr},
            };
            VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
            VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
            ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; // a strip per strand, degenerate joins (hair_strands.vert)
            VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
            vp.viewportCount = vp.scissorCount = 1;
            VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
            rs.polygonMode = VK_POLYGON_MODE_FILL;
            rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
            rs.lineWidth = 1;
            rs.depthBiasEnable = kind == Kind::Shadow || kind == Kind::Motion;
            if (kind == Kind::Motion) rs.depthBiasConstantFactor = -64.0f, rs.depthBiasSlopeFactor = -1.0f; // as the mesh motion
            VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
            ms.rasterizationSamples = kind == Kind::Color || kind == Kind::Prepass || kind == Kind::Soft || kind == Kind::Oit ? t.samples : VK_SAMPLE_COUNT_1_BIT; // HairLook hook: Soft; HairOit: Oit
            VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
            ds.depthTestEnable = kind != Kind::OitNearest; // HairOit: OitNearest has no depth target
            ds.depthWriteEnable = kind != Kind::Motion; // dynamic for the others (always on)
            ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
            VkPipelineColorBlendAttachmentState blend[3]{}; // HairOit: 3 (Oit)
            constexpr VkColorComponentFlags kRG = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT;
            blend[0].colorWriteMask = kind == Kind::Color || kind == Kind::Soft ? kRG | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT : kRG; // HairLook hook: Soft
            if (kind == Kind::Soft) { // HairLook hook: colour over, the target's alpha kept
                blend[0].blendEnable = VK_TRUE; // HairLook hook
                blend[0].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA, blend[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; // HairLook hook
                blend[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO, blend[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE; // HairLook hook
            } // HairLook hook
            if (kind == Kind::Oit) { // HairOit: weighted sums added, transmittance multiplied (hair_oit.glsl)
                for (int k = 0; k < 2; ++k) blend[k].blendEnable = VK_TRUE;
                blend[0].colorWriteMask = kRG | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
                blend[0].srcColorBlendFactor = blend[0].dstColorBlendFactor = blend[0].srcAlphaBlendFactor = blend[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                blend[1].colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
                blend[1].srcColorBlendFactor = blend[1].srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
                blend[1].dstColorBlendFactor = blend[1].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
            }
            if (kind == Kind::OitNearest) { // HairOit: the nearest fringe distance by MIN (hair_oit_depth.frag)
                blend[0].blendEnable = VK_TRUE, blend[0].colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
                blend[0].srcColorBlendFactor = blend[0].dstColorBlendFactor = blend[0].srcAlphaBlendFactor = blend[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                blend[0].colorBlendOp = blend[0].alphaBlendOp = VK_BLEND_OP_MIN;
            }
            VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
            cb.attachmentCount = kind == Kind::Shadow ? 0 : kind == Kind::Motion || kind == Kind::Oit ? 2 : 1; // HairOit: Oit
            cb.pAttachments = blend;
            std::array<VkDynamicState, 5> dyn = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_CULL_MODE,
                                                 VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE, VK_DYNAMIC_STATE_DEPTH_BIAS};
            VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
            dy.dynamicStateCount = kind == Kind::Shadow ? 5 : kind == Kind::Motion ? 3 : 4;
            dy.pDynamicStates = dyn.data();
            const VkFormat motionFormats[2] = {VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R8_UNORM};
            const VkFormat oitFormats[2] = {kOitAccumFormat, kOitRevealFormat}; // HairOit
            VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
            rendering.colorAttachmentCount = cb.attachmentCount;
            rendering.pColorAttachmentFormats = kind == Kind::Motion ? motionFormats : kind == Kind::Prepass ? &t.prepassNormal : kind == Kind::Oit ? oitFormats // HairOit: Oit
                                                : kind == Kind::OitNearest ? &oitNearestFormat_ : &t.color; // HairOit: OitNearest
            rendering.depthAttachmentFormat = kind == Kind::Shadow ? t.shadowDepth : kind == Kind::OitNearest ? VK_FORMAT_UNDEFINED : t.depth; // HairOit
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
            ci.layout = kind == Kind::Oit ? oitAccumLayout_ : drawLayout_; // HairOit: Oit reads the nearest (set 2)
            VkPipeline p;
            const VkResult r = vkCreateGraphicsPipelines(dev_.device, dev_.cache, 1, &ci, nullptr, &p);
            vkDestroyShaderModule(dev_.device, fs, nullptr);
            check(r, "vkCreateGraphicsPipelines");
            return p;
        };
        try {
            if (t.color != VK_FORMAT_UNDEFINED && t.shadowLayout) color_ = make(Kind::Color, kStrandsFrag, sizeof kStrandsFrag);
            if (color_) soft_ = make(Kind::Soft, kStrandsFrag, sizeof kStrandsFrag); // HairLook hook
            if (t.prepass && t.prepassNormal != VK_FORMAT_UNDEFINED && t.shadowLayout)
                prepass_ = make(Kind::Prepass, kPrepassFrag, sizeof kPrepassFrag);
            if (t.shadowDepth != VK_FORMAT_UNDEFINED) shadow_ = make(Kind::Shadow, kShadowFrag, sizeof kShadowFrag);
            motion_ = make(Kind::Motion, kMotionFrag, sizeof kMotionFrag);
            // HairOit: blended transparency needs the scene's sample count to be sampleable (composite texelFetch).
            VkPhysicalDeviceProperties props;
            vkGetPhysicalDeviceProperties(dev_.gpu, &props);
            if (color_ && oitAccumLayout_ && oitNearestFormat_ != VK_FORMAT_UNDEFINED && (props.limits.sampledImageColorSampleCounts & t.samples)) {
                oitNearest_ = make(Kind::OitNearest, kOitDepthFrag, sizeof kOitDepthFrag);
                oitAccum_ = make(Kind::Oit, kOitAccumFrag, sizeof kOitAccumFrag);
            }
        } catch (...) {
            vkDestroyShaderModule(dev_.device, vs, nullptr);
            throw;
        }
        vkDestroyShaderModule(dev_.device, vs, nullptr);
        if (color_) makeOverlayPipelines(t);
    } catch (const std::exception& e) {
        status_.reason = e.what(); // the app falls back to the original hair cards
        destroyPipelines();
    }
}

// HairOit: the blended composite (post.vert fullscreen triangle + hair_oit_composite) and the debug views
// (hair_debug.vert line lists), all drawn into the scene's colour / depth targets.
void HairRenderer::makeOverlayPipelines(const Targets& t) {
    enum class Kind { OitColor, OitDepth, DebugOverlay, DebugTested };
    auto make = [&](Kind kind) {
        const bool oit = kind == Kind::OitColor || kind == Kind::OitDepth;
        const VkShaderModule vs = oit ? shaderModule(dev_.device, kFullscreenVert, sizeof kFullscreenVert)
                                      : shaderModule(dev_.device, kDebugVert, sizeof kDebugVert);
        const VkShaderModule fs = !oit ? shaderModule(dev_.device, kDebugFrag, sizeof kDebugFrag)
                                  : t.samples == VK_SAMPLE_COUNT_1_BIT ? shaderModule(dev_.device, kOitCompositeFrag, sizeof kOitCompositeFrag)
                                                                       : shaderModule(dev_.device, kOitCompositeMsFrag, sizeof kOitCompositeMsFrag);
        const VkPipelineShaderStageCreateInfo stages[2] = {
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", nullptr},
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", nullptr},
        };
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology = oit ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST : VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vp.viewportCount = vp.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = t.samples;
        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds.depthTestEnable = kind == Kind::OitDepth || kind == Kind::DebugTested;
        ds.depthWriteEnable = kind == Kind::OitDepth;
        ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        VkPipelineColorBlendAttachmentState blend{};
        blend.colorWriteMask = kind == Kind::OitDepth ? 0 : VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
        if (kind == Kind::OitColor) { // the fringe's colour x opacity over the scene x its transmittance; the target's alpha kept
            blend.blendEnable = VK_TRUE;
            blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE, blend.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO, blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            blend.colorWriteMask |= VK_COLOR_COMPONENT_A_BIT;
        }
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount = 1;
        cb.pAttachments = &blend;
        const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dy.dynamicStateCount = 2;
        dy.pDynamicStates = dyn;
        VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachmentFormats = &t.color;
        rendering.depthAttachmentFormat = t.depth;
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
        ci.layout = oit ? oitLayout_ : debugLayout_;
        VkPipeline p;
        const VkResult r = vkCreateGraphicsPipelines(dev_.device, dev_.cache, 1, &ci, nullptr, &p);
        vkDestroyShaderModule(dev_.device, vs, nullptr);
        vkDestroyShaderModule(dev_.device, fs, nullptr);
        check(r, "vkCreateGraphicsPipelines");
        return p;
    };
    try { // without them: opaque strands, no debug views
        if (oitAccum_) oitColor_ = make(Kind::OitColor), oitDepth_ = make(Kind::OitDepth);
        debugOverlay_ = make(Kind::DebugOverlay);
        debugTested_ = make(Kind::DebugTested);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ou: strand hair overlay pipelines: %s\n", e.what());
    }
}

void HairRenderer::collect(bool all) {
    std::erase_if(retired_, [&](const std::unique_ptr<Res>& r) { return all || serial_ >= r->lastUse + kFrames; });
}

void HairRenderer::retireAll() {
    for (auto& r : live_) retired_.push_back(std::move(r));
    live_.clear();
}

// Timestamps: pass 0 simulation, 1 shadow, 2 draws (pre-pass, main, motion) = hair::Status simMs / shadowMs / drawMs.
void HairRenderer::mark(VkCommandBuffer cmd, const char* label, uint32_t pass) {
    Timer& t = timers_[frameIndex_];
    if (!t.pool || t.used >= kMaxMarks) return;
    t.label[t.used] = label, t.pass[t.used] = uint8_t(pass);
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, t.pool, t.used++);
}

void HairRenderer::readTimes() { // this frame index's last use: its fence was waited (beginFrame's contract)
    Timer& t = timers_[frameIndex_];
    const uint32_t n = std::exchange(t.used, 0);
    if (n < 2) return;
    uint64_t ts[kMaxMarks];
    if (vkGetQueryPoolResults(dev_.device, t.pool, 0, n, sizeof(uint64_t) * n, ts, sizeof ts[0], VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) return;
    float ms[3] = {};
    for (uint32_t i = 1; i < n; ++i) {
        if (!t.label[i]) continue;
        const double d = double(ts[i] - ts[i - 1]) * tickMs_;
        ms[t.pass[i]] += float(d);
        if (!report_ || serial_ <= 30) continue; // the report skips the first frames (settle substeps, pipeline warm-up)
        auto it = std::find_if(profMs_.begin(), profMs_.end(), [&](const auto& p) { return p.first == t.label[i]; });
        if (it == profMs_.end()) it = profMs_.insert(profMs_.end(), {t.label[i], 0.0});
        it->second += d;
    }
    status_.simMs = ms[0], status_.shadowMs = ms[1], status_.drawMs = ms[2];
    timedFrames_ += serial_ > 30;
}

void HairRenderer::printTimes() {
    if (!report_ || !timedFrames_) return;
    std::string s;
    double total = 0;
    for (const auto& [label, sum] : profMs_) {
        const double m = sum / double(timedFrames_);
        char buf[96];
        std::snprintf(buf, sizeof buf, "%s%s %.3f", s.empty() ? "" : ", ", label.c_str(), m);
        s += buf;
        total += m;
    }
    std::fprintf(stderr, "ou: strand hair GPU ms per frame (VkHair, %llu frames): %s; total %.3f\n", (unsigned long long)timedFrames_,
                 s.c_str(), total);
    s.clear();
    for (const auto& [label, sum] : drawnStrands_) s += (s.empty() ? "" : ", ") + label + " " + std::to_string(sum / (serial_ - 30));
    std::fprintf(stderr, "ou: strand hair strands drawn per frame (all views of a pass): %s\n", s.c_str());
}

void HairRenderer::beginFrame(const hair::Frame* frame, uint32_t frameIndex) {
    ++serial_;
    frameIndex_ = frameIndex;
    collect(false);
    readTimes();
    const bool usable = status_.supported && status_.reason.empty() && color_;
    frame_ = usable ? frame : nullptr;
    active_ = false;
    blended_ = frame_ && frame_->transparency == 1 && oitNearest_ && oitAccum_ && oitColor_ && oitDepth_ && oitNearestFormat_ != VK_FORMAT_UNDEFINED; // HairOit
    status_.active = false;
    status_.guides = status_.strands = status_.vertices = 0;
    if (!frame) status_.simMs = status_.shadowMs = status_.drawMs = 0;
    status_.bytes = 0;
    if (!frame_) { // original hair: no hair work and no hair memory (freed once the frames in flight are done)
        retireAll();
        return;
    }
    const hair::Quality q = presetQuality(frame_->quality);
    while (live_.size() > frame_->instances.size()) {
        retired_.push_back(std::move(live_.back()));
        live_.pop_back();
    }
    live_.resize(frame_->instances.size());
    for (size_t ii = 0; ii < frame_->instances.size(); ++ii) {
        const hair::Instance& in = frame_->instances[ii];
        std::unique_ptr<Res>& res = live_[ii];
        if (!in.groom || in.palette.empty()) {
            if (res) retired_.push_back(std::move(res));
            continue;
        }
        // (Re)build when the groom, the preset or the follow count (the render layout) changes.
        if (res && (res->groom != in.groom || res->version != in.groomVersion || res->quality != q || res->follow != frame_->strandsPerGuide)) {
            retired_.push_back(std::move(res));
        }
        if (!res) {
            try {
                auto r = std::make_unique<Res>();
                r->device = dev_.device;
                r->groom = in.groom, r->version = in.groomVersion, r->quality = q, r->follow = frame_->strandsPerGuide;
                const hair::Groom& g = *in.groom;
                const hair::Preset* preset = nullptr;
                for (const hair::Preset& p : g.presets)
                    if (p.quality == uint8_t(q)) preset = &p;
                hair::RefSolver::Options opt;
                opt.simRate = frame_->simRate;
                opt.follow = uint32_t(std::max(frame_->strandsPerGuide, 0));
                r->groups.reserve(g.groups.size()); // staging uploads point at the groups' buffers
                for (uint32_t gi = 0; gi < g.groups.size(); ++gi) {
                    const hair::Group& src = g.groups[gi];
                    if (src.minQuality > uint8_t(q)) continue;
                    // The LOD guide prefix as its own one-group groom (colliders of this group), packed by RefSolver.
                    const uint32_t keep = preset ? hair::lodGuides(src, *preset) : src.guideCount();
                    hair::Groom one;
                    one.skeletonBones = g.skeletonBones;
                    hair::Group& dst = one.groups.emplace_back();
                    dst.name = src.name;
                    dst.pointsPerStrand = src.pointsPerStrand;
                    dst.restPositions.assign(src.restPositions.begin(), src.restPositions.begin() + size_t(keep) * src.pointsPerStrand);
                    dst.influenceCount.assign(src.influenceCount.begin(), src.influenceCount.begin() + keep);
                    dst.influenceBone.assign(src.influenceBone.begin(), src.influenceBone.begin() + size_t(keep) * hair::kMaxInfluences);
                    dst.influenceWeight.assign(src.influenceWeight.begin(), src.influenceWeight.begin() + size_t(keep) * hair::kMaxInfluences);
                    dst.followPerGuide = src.followPerGuide;
                    dst.followRootOffsets.assign(src.followRootOffsets.begin(),
                                                 src.followRootOffsets.begin() + size_t(keep) * src.followPerGuide);
                    dst.followTipSpread = src.followTipSpread, dst.followCurl = src.followCurl;
                    dst.followBraid = src.followBraid; // HairBraid hook: plait follow strands (RefSolver packs limits.yzw)
                    dst.sim = src.sim;
                    if (frame_->iterations > 0) dst.sim.localIterations = frame_->iterations;
                    for (const hair::Collider& c : g.colliders)
                        if (c.groupMask >> gi & 1u) one.colliders.push_back(c), one.colliders.back().groupMask = 1;
                    hair::RefSolver pack;
                    if (!pack.init(one, 0, opt)) throw std::runtime_error("hair: group " + src.name + " is not simulatable");
                    Res::Group& rg = r->groups.emplace_back();
                    rg.index = gi;
                    rg.pps = pack.pointsPerStrand();
                    rg.guides = pack.guides();
                    rg.base = pack.uniforms();
                    rg.follow = uint32_t(rg.base.counts1.z);
                    rg.strands = rg.guides * (rg.follow + 1);
                    rg.colliders = uint32_t(pack.colliders().size());
                    rg.localIterations = src.sim.localIterations;
                    rg.material = src.material;
                    r->boneCount = std::max(r->boneCount, uint32_t(rg.base.counts1.x));
                    const VkPhysicalDevice gpu = dev_.gpu;
                    const size_t verts = size_t(rg.guides) * rg.pps;
                    staticBuffer(*r, gpu, pack.rest().data(), pack.rest().size_bytes(), &rg.rest);
                    staticBuffer(*r, gpu, pack.influences().data(), pack.influences().size_bytes(), &rg.infl);
                    staticBuffer(*r, gpu, pack.colliders().data(), pack.colliders().size_bytes(), &rg.collider);
                    staticBuffer(*r, gpu, pack.followOffsets().data(), pack.followOffsets().size_bytes(), &rg.followOff);
                    rg.pos = makeBuffer(*r, gpu, verts * 16, kSsbo, false);
                    rg.prev = makeBuffer(*r, gpu, verts * 16, kSsbo, false);
                    rg.last = makeBuffer(*r, gpu, verts * 16, kSsbo, false);
                    rg.state = makeBuffer(*r, gpu, pack.states().size_bytes(), kSsbo, false);
                    rg.capsules = makeBuffer(*r, gpu, rg.colliders * sizeof(HairCapsule), kSsbo, false);
                    const size_t renderVerts = size_t(rg.strands) * rg.pps;
                    rg.tangent = makeBuffer(*r, gpu, renderVerts * 16, kSsbo, false);
                    for (uint32_t f = 0; f < kFrames; ++f) {
                        rg.render[f] = makeBuffer(*r, gpu, renderVerts * 16, kSsbo, false);
                        rg.simUbo[f] = makeBuffer(*r, gpu, sizeof(HairSimUniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true);
                        rg.drawUbo[f] = makeBuffer(*r, gpu, sizeof(DrawUniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true);
                    }
                }
                if (r->groups.empty()) throw std::runtime_error("hair: no group at this quality");
                { // bounding sphere of the drawn guides (follow offsets add at most a few units: margin below)
                    glm::vec3 lo(3e38f), hi(-3e38f);
                    for (const auto& rg : r->groups) {
                        const hair::Group& src = g.groups[rg.index];
                        for (size_t i = 0; i < size_t(rg.guides) * src.pointsPerStrand; ++i)
                            lo = glm::min(lo, glm::vec3(src.restPositions[i])), hi = glm::max(hi, glm::vec3(src.restPositions[i]));
                    }
                    r->centre = 0.5f * (lo + hi);
                    for (const auto& rg : r->groups) {
                        const hair::Group& src = g.groups[rg.index];
                        for (uint32_t s = 0; s < rg.guides; ++s) {
                            const glm::vec4* p = &src.restPositions[size_t(s) * src.pointsPerStrand];
                            float len = 0;
                            for (uint32_t i = 1; i < src.pointsPerStrand; ++i) len += glm::length(glm::vec3(p[i] - p[i - 1]));
                            r->radius = std::max(r->radius, glm::length(glm::vec3(p[0]) - r->centre) + len);
                        }
                    }
                    r->radius += 8.0f; // follow spread and wetness / wind margins
                    const hair::Group& g0 = g.groups[r->groups[0].index];
                    int best = 0; // the first guide's strongest influence: the head
                    for (int k = 1; k < int(hair::kMaxInfluences); ++k)
                        if (g0.influenceWeight[k] > g0.influenceWeight[best]) best = k;
                    r->centreBone = g0.influenceBone[best];
                }
                // Shared by the groups: bones (both frames' palettes), the SDF and its collision proxy.
                for (uint32_t f = 0; f < kFrames; ++f)
                    r->bones[f] = makeBuffer(*r, dev_.gpu, size_t(r->boneCount) * 2 * sizeof(glm::mat4), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
                std::vector<HairCollVertex> coll;
                std::vector<uint32_t> collIdx;
                hair::sdfProxy(g, coll, collIdx);
                r->collVerts = uint32_t(coll.size()), r->collTris = uint32_t(collIdx.size() / 3);
                staticBuffer(*r, dev_.gpu, coll.data(), coll.size() * sizeof(HairCollVertex), &r->collRest);
                staticBuffer(*r, dev_.gpu, collIdx.data(), collIdx.size() * sizeof(uint32_t), &r->collIdx);
                r->collSkinned = makeBuffer(*r, dev_.gpu, coll.size() * 16, kSsbo, false);
                hair::RefSdf sdfShape;
                sdfShape.dims = glm::ivec3(32); // ~2-unit cells over the head / neck / chest proxy; 48³ cost 1.1 ms at medium [O]
                r->sdf = makeBuffer(*r, dev_.gpu, size_t(sdfShape.dims.x) * sdfShape.dims.y * sdfShape.dims.z * 4, kSsbo, false);
                r->sdfBounds = makeBuffer(*r, dev_.gpu, 32, kSsbo, false);
                for (auto& rg : r->groups) { // pass sizes shared by every group's uniforms
                    rg.base.counts1.x = int(r->boneCount);
                    rg.base.counts1.w = int(r->collVerts);
                    rg.base.sdfDims = glm::ivec4(sdfShape.dims, int(r->collTris));
                    rg.base.sdfParams = glm::vec4(sdfShape.padding, rg.base.sdfParams.y, float(sdfShape.band), 0.0f);
                }
                // Descriptor sets: per group and frame one compute set, two draw sets and a debug set (HairOit).
                const uint32_t n = uint32_t(r->groups.size());
                const VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, n * kFrames * 4},
                                                       {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, n * kFrames * (17 + 6 + kDebugBindings - 1)}};
                VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
                dpci.maxSets = n * kFrames * 4;
                dpci.poolSizeCount = 2;
                dpci.pPoolSizes = sizes;
                check(vkCreateDescriptorPool(dev_.device, &dpci, nullptr, &r->pool), "vkCreateDescriptorPool");
                for (auto& rg : r->groups)
                    for (uint32_t f = 0; f < kFrames; ++f) {
                        const VkDescriptorSetLayout layouts[4] = {simSetLayout_, drawSetLayout_, drawSetLayout_, debugSetLayout_};
                        VkDescriptorSet sets[4];
                        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
                        ai.descriptorPool = r->pool;
                        ai.descriptorSetCount = 4;
                        ai.pSetLayouts = layouts;
                        check(vkAllocateDescriptorSets(dev_.device, &ai, sets), "vkAllocateDescriptorSets");
                        rg.sim[f] = sets[0], rg.draw[f][0] = sets[1], rg.draw[f][1] = sets[2], rg.debug[f] = sets[3];
                        const Buffer* simBufs[kSimBindings] = {&rg.simUbo[f], &r->bones[f], &rg.rest, &rg.infl, &rg.pos, &rg.prev,
                                                               &rg.state, &rg.collider, &rg.capsules, &rg.followOff, &rg.render[f],
                                                               &rg.tangent, &r->sdf, &r->sdfBounds, &r->collRest, &r->collSkinned,
                                                               &r->collIdx, &rg.last};
                        VkDescriptorBufferInfo info[kSimBindings + 8 + kDebugBindings];
                        VkWriteDescriptorSet w[kSimBindings + 8 + kDebugBindings];
                        uint32_t nw = 0;
                        auto write = [&](VkDescriptorSet set, uint32_t binding, const Buffer& b, VkDescriptorType type) {
                            info[nw] = {b.buf, 0, VK_WHOLE_SIZE};
                            w[nw] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                            w[nw].dstSet = set, w[nw].dstBinding = binding, w[nw].descriptorCount = 1;
                            w[nw].descriptorType = type, w[nw].pBufferInfo = &info[nw];
                            ++nw;
                        };
                        for (uint32_t b = 0; b < kSimBindings; ++b)
                            write(sets[0], b, *simBufs[b], b == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
                        for (uint32_t k = 0; k < 2; ++k) {
                            write(sets[1 + k], 0, rg.render[f], VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
                            write(sets[1 + k], 1, rg.tangent, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
                            write(sets[1 + k], 2, rg.render[k == 0 ? (f + 1) % kFrames : f], VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
                            write(sets[1 + k], 3, rg.drawUbo[f], VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
                        }
                        const Buffer* debugBufs[kDebugBindings] = {&rg.render[f], &rg.tangent, &rg.capsules, &r->collSkinned, // HairOit
                                                                   &r->collIdx, &r->sdf, &r->sdfBounds, &rg.simUbo[f]};
                        for (uint32_t b = 0; b < kDebugBindings; ++b)
                            write(sets[3], b, *debugBufs[b], b == 7 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
                        vkUpdateDescriptorSets(dev_.device, nw, w, 0, nullptr);
                    }
                r->clock = hair::SubstepClock{frame_->simRate, opt.settleSteps};
                res = std::move(r);
            } catch (const std::exception& e) {
                status_.reason = e.what(); // the app falls back to the original hair cards
                retireAll();
                frame_ = nullptr;
                return;
            }
        }
        Res& r = *res;
        r.lastUse = serial_;
        // Bones: this frame's world palette after the last one's (the substeps blend them).
        const uint32_t nb = r.boneCount;
        auto* bones = static_cast<glm::mat4*>(r.bones[frameIndex].map);
        if (r.lastBones.size() != nb) r.lastBones.assign(nb, glm::mat4(1)), r.haveBones = false;
        for (uint32_t b = 0; b < nb; ++b) {
            const glm::mat4 m = in.toWorld * (b < in.palette.size() ? in.palette[b] : glm::mat4(1));
            bones[nb + b] = m;
            bones[b] = r.haveBones ? r.lastBones[b] : m;
            r.lastBones[b] = m;
        }
        r.haveBones = true;
        r.centreWorld = glm::vec3(bones[nb + std::min(r.centreBone, nb - 1)] * glm::vec4(r.centre, 1.0f));
        // Substeps from the game clock (FrameOptions::time deltas: a pause takes none).
        static_assert(sizeof(float) == 4);
        if (in.reset || r.fresh) r.clock.pendingReset = true;
        r.clock.rate = std::max(frame_->simRate, 1);
        const float now = frame_->gameTime;
        float dt = r.fresh || in.reset ? 0.0f : now - r.lastGameTime;
        r.lastGameTime = now;
        r.clock.plan(std::clamp(dt, 0.0f, 0.25f), r.plan);
        r.sdfOn = frame_->collision == 1 && r.collTris > 0;
        r.prevValid = !in.reset && !r.fresh && r.renderSerial[(frameIndex + 1) % kFrames] + 1 == serial_;
        r.renderSerial[frameIndex] = serial_;
        const float h = 1.0f / float(r.clock.rate);
        for (auto& rg : r.groups) {
            HairSimUniforms u = rg.base;
            u.counts0.x = frame_->iterations > 0 ? frame_->iterations : rg.localIterations;
            u.shape2.w = h;
            u.wind = glm::vec4(in.wind, frame_->wetness ? in.wetness : 0.0f);
            u.water = glm::vec4(in.waterFlow, in.submersion);
            u.env.x = in.waterSurfaceZ;
            std::memcpy(rg.simUbo[frameIndex].map, &u, sizeof u);
            DrawUniforms d;
            const hair::Material& m = rg.material;
            d.colorRoot = glm::vec4(m.baseColorSrgb, m.melanin);
            d.colorTip = glm::vec4(m.redness, m.rootDarken, m.tipLighten, m.wetDarken);
            d.shape = glm::vec4(m.thicknessRoot, m.thicknessTip, frame_->thickness, m.roughnessR);
            d.shade = glm::vec4(m.shift, frame_->wetness ? in.wetness : 0.0f, 0, 0);
            // Draw the woven layers before the coincident centre guides at reduced density.
            d.counts = glm::ivec4(int(rg.pps), int(rg.strands), rg.base.limits.y > 0 && rg.follow ? int(rg.guides) : 0, int(rg.guides));
            d.light[0].w = -1.0f; // HairLook hook: generic light until drawMain gets View::light
            std::memcpy(rg.drawUbo[frameIndex].map, &d, sizeof d);
            status_.guides += rg.guides; // strands / vertices: the main view's LOD (drawMain)
        }
        status_.bytes += r.bytes;
        active_ = true;
    }
    if (blended_) status_.bytes += oitBytes_; // HairOit
}

void HairRenderer::simulate(VkCommandBuffer cmd) {
    if (!active_) return;
    const uint32_t f = frameIndex_;
    if (timers_[f].pool) vkCmdResetQueryPool(cmd, timers_[f].pool, 0, kMaxMarks);
    mark(cmd, nullptr, 0);
    auto stage = [&](const char* label) { // fine marks: OU_HAIR_PROFILE only (each one waits for the work before it)
        if (profile_) mark(cmd, label, 0);
    };
    // The previous frames' draws read the render buffers this frame rewrites; their compute wrote what this one reads.
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                  VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    auto dispatch = [&](const Res::Group& rg, VkPipeline p, uint32_t mode, uint32_t flags, float alpha, float frac, uint32_t threads) {
        if (!threads) return;
        const HairPush pc{mode, flags, alpha, frac};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, simLayout_, 0, 1, &rg.sim[f], 0, nullptr);
        vkCmdPushConstants(cmd, simLayout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cmd, (threads + kGroup - 1) / kGroup, 1, 1);
    };
    auto strandThreads = [](const Res::Group& rg) { // hair_sim / hair_follow: whole strands per 64-thread group
        const uint32_t spg = kGroup / rg.pps;
        return (rg.guides + spg - 1) / spg * kGroup;
    };
    for (auto& res : live_) {
        if (!res || res->lastUse != serial_) continue;
        Res& r = *res;
        if (r.fresh) { // first frame: static data in, simulation state cleared (the reset re-poses every strand)
            for (auto& [staging, dst] : r.uploads) {
                const VkBufferCopy copy{0, 0, staging.size};
                vkCmdCopyBuffer(cmd, staging.buf, dst->buf, 1, &copy);
                r.staging.push_back(staging);
            }
            r.uploads.clear();
            for (auto& rg : r.groups)
                for (const Buffer* b : {&rg.pos, &rg.prev, &rg.last, &rg.state, &rg.tangent, &rg.render[0], &rg.render[1]})
                    vkCmdFillBuffer(cmd, b->buf, 0, VK_WHOLE_SIZE, 0);
            memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                          VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
            r.fresh = false;
        }
        stage("sim:barrier+upload");
        for (const hair::SubstepClock::Substep& s : r.plan) {
            for (auto& rg : r.groups) dispatch(rg, skin_, 0, s.reset ? 1u : 0u, s.alpha, 0, rg.guides + rg.colliders);
            computeBarrier(cmd);
            stage("sim:skin");
            for (auto& rg : r.groups) dispatch(rg, sim_, 0, 0, 0, 0, strandThreads(rg));
            computeBarrier(cmd);
            stage("sim:solve");
        }
        if (r.sdfOn && !r.plan.empty()) { // Match the capsules at the last simulated pose, not the later render pose.
            vkCmdFillBuffer(cmd, r.sdfBounds.buf, 0, 16, ~0u);
            vkCmdFillBuffer(cmd, r.sdfBounds.buf, 16, 16, 0u);
            memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                          VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
            const Res::Group& g0 = r.groups[0];
            const uint32_t cells = uint32_t(g0.base.sdfDims.x * g0.base.sdfDims.y * g0.base.sdfDims.z);
            dispatch(g0, skin_, 2, 0, r.plan.back().alpha, 0, r.collVerts);
            computeBarrier(cmd);
            dispatch(g0, sdf_, 1, 0, 0, 0, cells);
            computeBarrier(cmd);
            stage("sim:sdf build");
            for (auto& rg : r.groups) dispatch(rg, sdf_, 3, 0, 0, 0, rg.guides); // one thread per strand
            computeBarrier(cmd);
            stage("sim:sdf collide");
        }
        for (auto& rg : r.groups) dispatch(rg, skin_, 1, 0, 1, 0, rg.guides);
        computeBarrier(cmd);
        stage("sim:render frames");
        const float frac = r.clock.fraction();
        for (auto& rg : r.groups) dispatch(rg, follow_, 0, 0, 0, frac, strandThreads(rg));
    }
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
    mark(cmd, profile_ ? "sim:follow" : "sim", 0);
}

// HairRt: what vkhair::HairRt / HairDeep build and draw from.
void HairRenderer::drawGroups(std::vector<DrawGroup>& out) const {
    out.clear();
    if (!active_) return;
    for (const auto& res : live_) {
        if (!res || res->lastUse != serial_) continue;
        for (const auto& rg : res->groups)
            // HairPerf: every strand of the follow-major render layout (a prefix is a uniform subset); HairDeep's map
            // draws every k-th fraction, about 4 k strands per group (hair_strands.vert continuous LOD, push viewport.w).
            out.push_back({rg.draw[frameIndex_][1], rg.render[frameIndex_].buf, rg.pps, rg.strands, std::clamp(rg.strands / 4096u, 1u, 16u),
                           rg.material.thicknessRoot * frame_->thickness, rg.material.thicknessTip * frame_->thickness,
                           rg.material.baseColorSrgb});
    }
}

bool HairRenderer::draw(VkCommandBuffer cmd, VkPipeline pipeline, const glm::mat4& viewProj, glm::vec3 eye, float mode,
                        glm::vec2 size, VkDescriptorSet shadowSet, bool motion, bool depthWrite) {
    if (!active_ || !pipeline) return false;
    const uint32_t f = frameIndex_;
    const bool shadow = mode == kModeShadow || mode == kModeLinear;
    mark(cmd, nullptr, 0);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdSetCullMode(cmd, VK_CULL_MODE_NONE);
    if (!motion) vkCmdSetDepthWriteEnable(cmd, depthWrite ? VK_TRUE : VK_FALSE);
    if (shadowSet) vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, drawLayout_, 1, 1, &shadowSet, 0, nullptr);
    const glm::vec3 r0(viewProj[0][0], viewProj[1][0], viewProj[2][0]), r1(viewProj[0][1], viewProj[1][1], viewProj[2][1]),
        r3(viewProj[0][3], viewProj[1][3], viewProj[2][3]);
    const float w0 = viewProj[3][0], w1 = viewProj[3][1], w3 = viewProj[3][3];
    const bool mainView = color_ && pipeline == color_;
    if (mainView) status_.strands = status_.vertices = 0;
    const char* label = shadow ? "shadow" : motion ? "motion" : pipeline == prepass_ ? "prepass" : pipeline == soft_ ? "soft" // HairLook hook: soft
                        : pipeline == oitAccum_ ? "oit accum" : pipeline == oitNearest_ ? "oit nearest" : "main"; // HairOit
    uint64_t drawn = 0;
    for (auto& res : live_) {
        if (!res || res->lastUse != serial_) continue;
        // Culled when the sphere is outside a side plane of the view (near / far: shadow casters in front still cast).
        const glm::vec3 c = res->centreWorld;
        const float rad = res->radius, cw = glm::dot(r3, c) + w3;
        const float cx = glm::dot(r0, c) + w0, cy = glm::dot(r1, c) + w1;
        auto outside = [&](glm::vec3 n, float d) { return glm::dot(n, c) + d < -rad * glm::length(n); };
        if (outside(r3 + r0, w3 + w0) || outside(r3 - r0, w3 - w0) || outside(r3 + r1, w3 + w1) || outside(r3 - r1, w3 - w1)) continue;
        // The sphere includes the entire swinging tail. Crossing it does not make subpixel
        // scalp hairs resolvable; keep using projected density until the centre is behind us.
        const bool close = cw <= 1e-3f;
        float density = 0;
        if (!close) {
            const float sx = glm::length(r0 - (cx / cw) * r3) / cw * 0.5f * size.x, sy = glm::length(r1 - (cy / cw) * r3) / cw * 0.5f * size.y;
            density = frame_->thickness * std::max(sx, sy) / kLodPixels;
        }
        // A thick plait must not increase the number of scalp and flyaway ribbons.
        for (auto& rg : res->groups) {
            const float coverage = close ? 1.0f : std::min(1.0f, rg.material.thicknessRoot * density);
            const float fraction = std::clamp(coverage * std::clamp(frame_->lodScale, 0.0f, 1.0f), kLodMin, 1.0f);
            if (mainView) rg.lodFraction = fraction;
            const DrawPush push{viewProj, glm::vec4(eye, mode), glm::vec4(size, kMinStrandPixels, fraction)};
            vkCmdPushConstants(cmd, drawLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
            const VkDescriptorSet set = rg.draw[f][motion && res->prevValid ? 0 : 1];
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, drawLayout_, 0, 1, &set, 0, nullptr);
            const uint32_t strands = std::clamp(uint32_t(std::ceil(double(fraction) * rg.strands)), 1u, rg.strands);
            vkCmdDraw(cmd, strands * (2 * rg.pps + 2), 1, 0, 0);
            if (mainView) status_.strands += strands, status_.vertices += strands * rg.pps;
            drawn += strands;
        }
    }
    mark(cmd, label, shadow ? 1 : 2);
    if (report_ && serial_ > 30) {
        auto it = std::find_if(drawnStrands_.begin(), drawnStrands_.end(), [&](const auto& p) { return p.first == label; });
        if (it == drawnStrands_.end()) it = drawnStrands_.insert(drawnStrands_.end(), {label, 0});
        it->second += drawn;
    }
    return true;
}

bool HairRenderer::drawShadow(VkCommandBuffer cmd, const glm::mat4& lightViewProj, const ShadowTile& tile) {
    if (!active_ || !shadow_ || !frame_ || frame_->shadows == 0) return false;
    vkCmdSetDepthBias(cmd, tile.constantBias, 0.0f, tile.slopeBias); // kept by draw()'s pipeline (dynamic)
    return draw(cmd, shadow_, lightViewProj, glm::vec3(0), tile.linearDepth ? kModeLinear : kModeShadow, glm::vec2(tile.size), VK_NULL_HANDLE, false, true);
}

bool HairRenderer::drawPrepass(VkCommandBuffer cmd, const View& v) {
    if (frame_ && frame_->cameraHidden) return false;
    // HairOit: blended: only the opaque core is in the depth (the fringe in front of it blends; hair_strands.glsl).
    const bool drawn = draw(cmd, prepass_, v.viewProj, v.eye, blended_ ? kModeCore : kModeColor, v.size, VK_NULL_HANDLE, false, true);
    if (drawn) prepassSerial_ = serial_, prepassViewProj_ = v.viewProj;
    return drawn;
}

bool HairRenderer::drawMain(VkCommandBuffer cmd, const View& v) {
    if (!v.shadowSet || (frame_ && frame_->cameraHidden)) return false;
    for (auto& res : live_) // HairLook hook: the original hair light joins this frame's draw uniforms (host-coherent)
        if (res && res->lastUse == serial_) // HairLook hook
            for (auto& rg : res->groups) { // HairLook hook
                auto* d = static_cast<DrawUniforms*>(rg.drawUbo[frameIndex_].map); // HairLook hook
                if (v.light) std::memcpy(d->light, v.light, sizeof d->light); else d->light[0].w = -1.0f; // HairLook hook
            } // HairLook hook
    // After this view's hair pre-pass the depth is final: no writes, so the discarding shader still gets the early depth
    // test and only the front fragments are shaded ([O] high 1080p bedroom: main 2.53 ms with writes).
    const bool prepassed = prepassSerial_ == serial_ && prepassViewProj_ == v.viewProj;
    if (blended_ && v.resume && drawBlended(cmd, v, prepassed)) { // HairOit: hair_transparency blended (docs/hair/OIT.md)
        drawDebug(cmd, v);
        vkCmdSetDepthWriteEnable(cmd, prepassed ? VK_FALSE : VK_TRUE); // the main pass's state, as after the soft pass
        status_.active = true;
        return true;
    }
    const bool drawn = draw(cmd, color_, v.viewProj, v.eye, kModeColor, v.size, v.shadowSet, false, !prepassed);
    if (drawn && soft_) { // HairLook hook: blended edges / tips over the opaque strands (no depth writes), then the main pass's depth-write state back
        draw(cmd, soft_, v.viewProj, v.eye, kModeSoft, v.size, v.shadowSet, false, false); // HairLook hook
        vkCmdSetDepthWriteEnable(cmd, prepassed ? VK_FALSE : VK_TRUE); // HairLook hook
    } // HairLook hook
    if (drawn && v.resume) { // HairOit: debug views over the main view; the scissor left at the whole target (VkHair.hpp)
        drawDebug(cmd, v);
        vkCmdSetScissor(cmd, 0, 1, &v.resume->renderArea);
    }
    status_.active = status_.active || drawn;
    return drawn;
}

bool HairRenderer::drawMotion(VkCommandBuffer cmd, const View& v, const glm::mat4& current, const glm::mat4& previous) {
    if (!active_ || !motion_ || frame_->cameraHidden) return false;
    for (auto& res : live_) // the matrices join this frame's draw uniforms (host-coherent, read after the submit)
        if (res && res->lastUse == serial_)
            for (auto& rg : res->groups) {
                auto* d = static_cast<DrawUniforms*>(rg.drawUbo[frameIndex_].map);
                d->current = current, d->previous = previous;
            }
    // HairOit: blended: the motion of every fragment a quarter covered or more (the fringe composite wrote its depth).
    return draw(cmd, motion_, v.viewProj, v.eye, blended_ ? kModeMotionBlended : kModeMotion, v.size, VK_NULL_HANDLE, true, false);
}

// HairOit: hair_transparency blended (docs/hair/OIT.md). The strands' opaque core (fragments of full coverage) draws as
// the opaque path does, into colour and depth (or the pre-pass put it in the depth); the rest, the fringe (edges, tips,
// strands thinner than a pixel), goes to weighted blended targets in a pass of its own over the hair's screen rectangle,
// depth tested against the scene and the core; the composite then lays it over the scene in the resumed render pass and
// writes its nearest depth where it covers half the pixel or more. False (nothing drawn): no targets, the opaque path.
bool HairRenderer::drawBlended(VkCommandBuffer cmd, const View& v, bool prepassed) {
    const VkRenderingInfo& resume = *v.resume;
    if (!active_ || resume.colorAttachmentCount != 1 || !resume.pDepthAttachment || !ensureOit(resume.renderArea.extent)) return false;
    // The hair's screen rectangle: every drawn sphere's box corners (y down: the scene's flipped viewport); a corner
    // behind the eye: the whole target.
    const glm::mat4& vp = v.viewProj;
    glm::vec2 lo(1e9f), hi(-1e9f);
    bool whole = false;
    for (auto& res : live_) {
        if (!res || res->lastUse != serial_) continue;
        for (int k = 0; k < 8; ++k) {
            const glm::vec3 p = res->centreWorld + res->radius * glm::vec3(k & 1 ? 1 : -1, k & 2 ? 1 : -1, k & 4 ? 1 : -1);
            const glm::vec4 q = vp * glm::vec4(p, 1.0f);
            whole = whole || q.w < 1e-3f;
            if (q.w >= 1e-3f) lo = glm::min(lo, glm::vec2(q) / q.w), hi = glm::max(hi, glm::vec2(q) / q.w);
        }
    }
    if (whole) lo = glm::vec2(-1), hi = glm::vec2(1);
    const VkExtent2D ext = resume.renderArea.extent;
    const int x0 = std::clamp(int(std::floor((lo.x * 0.5f + 0.5f) * float(ext.width))) - 2, 0, int(ext.width));
    const int x1 = std::clamp(int(std::ceil((hi.x * 0.5f + 0.5f) * float(ext.width))) + 2, 0, int(ext.width));
    const int y0 = std::clamp(int(std::floor((0.5f - hi.y * 0.5f) * float(ext.height))) - 2, 0, int(ext.height));
    const int y1 = std::clamp(int(std::ceil((0.5f - lo.y * 0.5f) * float(ext.height))) + 2, 0, int(ext.height));
    const VkRect2D full{{0, 0}, ext};
    // The core, opaque (pre-passed: depth final, no writes).
    if (!draw(cmd, color_, v.viewProj, v.eye, kModeCore, v.size, v.shadowSet, false, !prepassed)) return false;
    if (x1 <= x0 || y1 <= y0) { // off screen: no fringe
        vkCmdSetScissor(cmd, 0, 1, &full);
        return true;
    }
    const VkRect2D rect{{x0, y0}, {uint32_t(x1 - x0), uint32_t(y1 - y0)}};
    vkCmdEndRendering(cmd);
    auto barrier = [&](std::initializer_list<const OitImage*> images, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 srcStage,
                       VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess, VkPipelineStageFlags2 memSrc = 0,
                       VkAccessFlags2 memSrcAccess = 0, VkPipelineStageFlags2 memDst = 0, VkAccessFlags2 memDstAccess = 0) {
        VkImageMemoryBarrier2 ib[3];
        uint32_t n = 0;
        for (const OitImage* image : images) {
            VkImageMemoryBarrier2& b = ib[n++];
            b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
            b.srcStageMask = srcStage, b.srcAccessMask = srcAccess, b.dstStageMask = dstStage, b.dstAccessMask = dstAccess;
            b.oldLayout = from, b.newLayout = to;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = image->image;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        }
        VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        mb.srcStageMask = memSrc, mb.srcAccessMask = memSrcAccess, mb.dstStageMask = memDst, mb.dstAccessMask = memDstAccess;
        VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        di.memoryBarrierCount = memSrc ? 1 : 0, di.pMemoryBarriers = &mb;
        di.imageMemoryBarrierCount = n, di.pImageMemoryBarriers = ib;
        vkCmdPipelineBarrier2(cmd, &di);
    };
    auto attachment = [](const OitImage& image, float clear) {
        VkRenderingAttachmentInfo a{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        a.imageView = image.view;
        a.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        a.clearValue.color = {{clear, 0, 0, 0}};
        return a;
    };
    constexpr VkPipelineStageFlags2 kTests = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    constexpr VkPipelineStageFlags2 kColorOut = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, kFrag = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    constexpr VkAccessFlags2 kDepthRW = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    constexpr VkAccessFlags2 kColorRW = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    constexpr VkAccessFlags2 kSampled = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    // 1. The nearest fringe distance per pixel (single sample, no depth test: hair_oit_depth.frag). The targets' last
    // use was the previous frame's composite (contents discarded); the core's depth writes -> the fringe pass's tests.
    barrier({&oitAccumImg_, &oitRevealImg_, &oitNearestImg_}, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, kFrag, 0,
            kColorOut, kColorRW, kTests, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, kTests, kDepthRW);
    VkRenderingAttachmentInfo att[2] = {attachment(oitNearestImg_, 65504.0f)}; // far (R16 float's largest)
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = rect;
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = att;
    vkCmdBeginRendering(cmd, &ri);
    vkCmdSetScissor(cmd, 0, 1, &rect);
    draw(cmd, oitNearest_, v.viewProj, v.eye, kModeFringe, v.size, VK_NULL_HANDLE, false, false);
    vkCmdEndRendering(cmd);
    // 2. The fringe's weighted sums and transmittance, depth tested against the scene and the core (not written).
    barrier({&oitNearestImg_}, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, kColorOut,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, kFrag, kSampled);
    att[0] = attachment(oitAccumImg_, 0.0f), att[1] = attachment(oitRevealImg_, 1.0f); // sums 0, transmittance 1
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView = resume.pDepthAttachment->imageView;
    depth.imageLayout = resume.pDepthAttachment->imageLayout;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_NONE;
    ri.colorAttachmentCount = 2;
    ri.pDepthAttachment = &depth;
    vkCmdBeginRendering(cmd, &ri);
    vkCmdSetScissor(cmd, 0, 1, &rect);
    // Set 2 first: draw() binds sets 1 / 0 with the compatible draw layout, which leaves it bound.
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, oitAccumLayout_, 2, 1, &oitNearestSet_, 0, nullptr);
    draw(cmd, oitAccum_, v.viewProj, v.eye, kModeFringe, v.size, v.shadowSet, false, false);
    vkCmdEndRendering(cmd);
    // 3. Composite in the resumed scene pass: targets -> sampled; the scene's colour (stored by the first part, resolves
    // included) and depth (read by the fringe pass) -> the resumed pass.
    barrier({&oitAccumImg_, &oitRevealImg_}, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, kColorOut,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, kFrag, kSampled, kTests | kColorOut,
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, kTests | kColorOut, kDepthRW | kColorRW);
    VkRenderingAttachmentInfo colorLoad = *resume.pColorAttachments, depthLoad = *resume.pDepthAttachment;
    colorLoad.loadOp = depthLoad.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    VkRenderingInfo again = resume;
    again.pColorAttachments = &colorLoad;
    again.pDepthAttachment = &depthLoad;
    vkCmdBeginRendering(cmd, &again);
    vkCmdSetScissor(cmd, 0, 1, &rect);
    // The nearest distance w back to depth: perspective clip z = a w + b (rows 2 and 3 of the view-projection are parallel).
    const glm::vec3 rowZ(vp[0][2], vp[1][2], vp[2][2]), rowW(vp[0][3], vp[1][3], vp[2][3]);
    const float a = glm::dot(rowZ, rowW) / std::max(glm::dot(rowW, rowW), 1e-20f), b = vp[3][2] - a * vp[3][3];
    struct { glm::ivec4 p; glm::vec4 z; } push{glm::ivec4(int(targets_.samples), 0, 0, 0), glm::vec4(a, b, 0, 0)};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, oitColor_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, oitLayout_, 0, 1, &oitSet_, 0, nullptr);
    vkCmdPushConstants(cmd, oitLayout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    push.p.y = 1;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, oitDepth_);
    vkCmdPushConstants(cmd, oitLayout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdSetScissor(cmd, 0, 1, &full);
    mark(cmd, "oit resolve", 2);
    return true;
}

// HairOit: OU_HAIR_DEBUG / hair::Frame::debug over the main view (hair_debug.vert): 1 guides, 2 roots, 3 colliders (and
// the SDF proxy mesh with collision = sdf), 4 LOD, 5 tangents, 6 the SDF's middle slice.
void HairRenderer::drawDebug(VkCommandBuffer cmd, const View& v) {
    if (!active_ || !frame_ || !frame_->debug || !debugOverlay_ || !debugTested_) return;
    const uint32_t f = frameIndex_, view = frame_->debug;
    VkPipeline bound = VK_NULL_HANDLE;
    auto drawKind = [&](const Res::Group& rg, VkPipeline p, float kind, float fraction, int drawn, uint32_t vertices) {
        if (!vertices) return;
        if (p != bound) vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, bound = p);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, debugLayout_, 0, 1, &rg.debug[f], 0, nullptr);
        const DebugPush push{v.viewProj, glm::vec4(v.size, kind, fraction), glm::ivec4(int(rg.pps), int(rg.guides), int(rg.strands), drawn)};
        vkCmdPushConstants(cmd, debugLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
        vkCmdDraw(cmd, vertices, 1, 0, 0);
    };
    for (auto& res : live_) {
        if (!res || res->lastUse != serial_) continue;
        for (size_t gi = 0; gi < res->groups.size(); ++gi) {
            const Res::Group& rg = res->groups[gi];
            const uint32_t drawn = std::clamp(uint32_t(std::ceil(double(rg.lodFraction) * rg.strands)), 1u, rg.strands);
            const uint32_t sdfCells = uint32_t(rg.base.sdfDims.x * rg.base.sdfDims.y);
            switch (view) {
            case 1: drawKind(rg, debugOverlay_, 0, 1, 0, rg.guides * (rg.pps - 1) * 2); break;
            case 2: drawKind(rg, debugOverlay_, 1, 1, 0, drawn * 4); break;
            case 3:
                drawKind(rg, debugOverlay_, 2, 1, 0, rg.colliders * 200);
                if (gi == 0 && res->sdfOn) drawKind(rg, debugOverlay_, 3, 1, 0, res->collTris * 6);
                break;
            case 4: drawKind(rg, debugTested_, 4, rg.lodFraction, int(drawn), drawn * (rg.pps - 1) * 2); break;
            case 5: drawKind(rg, debugOverlay_, 5, 1, 0, rg.guides * rg.pps * 2); break;
            case 6: if (gi == 0 && res->sdfOn) drawKind(rg, debugOverlay_, 6, 1, 0, sdfCells * 4); break;
            default: break;
            }
        }
    }
}

bool HairRenderer::readback(std::vector<glm::vec4>& positions) {
    positions.clear();
    if (live_.empty() || !live_[0] || !dev_.queue) return false;
    Res& r = *live_[0];
    VkDeviceSize total = 0;
    for (const auto& rg : r.groups) total += VkDeviceSize(rg.guides) * rg.pps * 16;
    Res tmp;
    tmp.device = dev_.device;
    Buffer staging = makeBuffer(tmp, dev_.gpu, total, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    cpci.queueFamilyIndex = dev_.queueFamily;
    VkCommandPool pool;
    check(vkCreateCommandPool(dev_.device, &cpci, nullptr, &pool), "vkCreateCommandPool");
    VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cbai.commandPool = pool;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    VkCommandBuffer cmd;
    check(vkAllocateCommandBuffers(dev_.device, &cbai, &cmd), "vkAllocateCommandBuffers");
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    // The frame's hair compute (an earlier submission) must be finished and visible before the copy.
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkDeviceSize at = 0;
    for (const auto& rg : r.groups) {
        const VkBufferCopy copy{0, at, VkDeviceSize(rg.guides) * rg.pps * 16};
        vkCmdCopyBuffer(cmd, rg.pos.buf, staging.buf, 1, &copy);
        at += copy.size;
    }
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    const VkResult sr = vkQueueSubmit(dev_.queue, 1, &si, VK_NULL_HANDLE);
    if (sr == VK_SUCCESS) vkQueueWaitIdle(dev_.queue);
    vkDestroyCommandPool(dev_.device, pool, nullptr);
    if (sr != VK_SUCCESS) return false;
    const auto* p = static_cast<const glm::vec4*>(staging.map);
    positions.assign(p, p + total / 16);
    return true;
}

} // namespace ou::render::vkhair
