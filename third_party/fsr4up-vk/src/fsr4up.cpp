// fsr4up-vk: a native Vulkan provider of AMD FSR 4.1.2 upscaling (the machine-learning one: FP8, and INT8), for Linux.
//
// AMD ships FSR 4.1.2 for Vulkan only as a Windows DLL (amd_fidelityfx_upscaler_vk.dll, FSR SDK 2.4.0). This library
// answers the same FSR API entry points (ffxCreateContext, ffxConfigure, ffxQuery, ffxDispatch, ffxDestroyContext) and
// records the same compute passes over the same shaders and initializer data, which tools/setup.py takes out of AMD's
// DLL at build time. What the passes are, in what order, over which images, with which constants, was read off AMD's DLL
// at work (harness/trace.cpp, run under Wine). The jitter and quality-mode helpers follow AMD's open FSR 3 code (MIT).
//
// An upscale is, as AMD's DLL records it:
//   [auto exposure: an SPD pass over the colour]  (FFX_UPSCALE_ENABLE_AUTO_EXPOSURE)
//   prepass: colour, depth, motion and the history reprojected into the network's input in the scratch buffer
//   the network: 25 passes (pass0_post, pass1, pass1_post, ..., pass12_post; 8 for FSR4-Lite) over the scratch buffer,
//            built for one of three size buckets (display up to 1920x1080, up to 3840x2160, or larger)
//   postpass: the network's output into the output (or, to be sharpened, an image of ours), the history and the
//            recurrent state
//   [RCAS sharpening into the output]  (enableSharpening)
//   [the debug view over the output]   (FFX_UPSCALE_FLAG_DRAW_DEBUG_VIEW, with FFX_UPSCALE_ENABLE_DEBUG_VISUALIZATION)
// Which of AMD's variants of the prepass and postpass runs follows the create and dispatch flags (GEN_NETS, from traces
// of every combination).
//
// The networks (AMD's DLL has four, all reported as 4.1.2): FP8 (AMD's "FSR4", RDNA 4), and three INT8 ones, which AMD's
// DLL offers on other AMD GPUs by their family and revision as its Windows kernel driver reports them: FSR4-i8 (RDNA 3),
// FSR4-i8-2 (RDNA 2) and FSR4L-i8 (FSR 4 Lite: the Steam Deck's Van Gogh, Strix Point). See choose_net().
//
// For FP8 the device must support, and the caller must have enabled on its VkDevice: Vulkan 1.3; VK_KHR_cooperative_matrix
// (cooperativeMatrix); VK_EXT_shader_float8 (shaderFloat8, shaderFloat8CooperativeMatrix); shaderInt8, shaderInt16,
// shaderFloat16, storageBuffer16BitAccess, vulkanMemoryModel, variablePointers(StorageBuffer),
// shaderStorageImageWriteWithoutFormat; subgroupSizeControl with 32-wide compute subgroups. For INT8: Vulkan 1.3,
// shaderIntegerDotProduct, shaderFloat16, shaderInt8 and VK_KHR_compute_shader_derivatives (computeDerivativeGroupLinear)
// but for FSR4-i8-2, shaderStorageImageWriteWithoutFormat, the 32-wide subgroups (see missing_int8()).
//
// Threads: one context is single-threaded, as AMD's is. Frames in flight: up to RING - 1 frames of one context's work may
// be on the GPU unfinished. ffxDestroyContext does not wait for the GPU: the caller must have finished the work.
//
// Changed for OpenUnderworld ("ou patch N", listed in ../README.md): a provider inside ou_ffx, the FSR4-i8 network only.
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <vector>

// ou patch 1: AMD's headers and provider interface of third_party/fidelityfx-sdk (the same SDK 2.4.0).
#include "api/include/vk/ffx_api_vk.h"
#include "api/internal/ffx_provider.h"
#include "upscalers/include/ffx_upscale.h"

#include "assets_gen.h"

extern "C" const unsigned char fsr4up_assets[];   // (assets.S: build/gen/assets.bin)

namespace {

// AMD's id for its 4.1.2 provider, so a caller that picks it from GET_VERSIONS (or overrides with it) lands here
constexpr uint64_t VERSION_ID = 0xf5a5ca1e01001002ull;
constexpr const char* VERSION_NAME = "4.1.2 INT8";
constexpr uint32_t RING = 16;
constexpr uint32_t SLOT_BYTES = 2048;   // a frame's constants: MLSR at 0 (and 256 for the debug pass), tensors at 512, SPD at 1024, RCAS at 1280
enum : uint32_t { OFF_MLSR = 0, OFF_TENSOR = 512, OFF_SPD = 1024, OFF_RCAS = 1280 };

// ---------------------------------------------------------------- logging
void say(const char* fmt, ...) { // ou patch 2: errors only, to stderr
    char text[256];
    va_list a;
    va_start(a, fmt);
    vsnprintf(text, sizeof text, fmt, a);
    va_end(a);
    fprintf(stderr, "ou: FSR 4: %s\n", text);
}

// ---------------------------------------------------------------- the device's functions
#define DEVICE_FUNCS(X)                                                                                                \
    X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindBufferMemory) \
    X(MapMemory) X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(BindImageMemory) X(CreateImageView)     \
    X(DestroyImageView) X(CreateSampler) X(DestroySampler) X(CreateShaderModule) X(DestroyShaderModule)                \
    X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreatePipelineLayout) X(DestroyPipelineLayout)        \
    X(CreateComputePipelines) X(DestroyPipeline) X(CreateDescriptorPool) X(DestroyDescriptorPool)                      \
    X(ResetDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CmdBindPipeline)                        \
    X(CmdBindDescriptorSets) X(CmdDispatch) X(CmdPipelineBarrier) X(CmdCopyBuffer) X(CmdCopyBufferToImage)             \
    X(CmdClearColorImage)
struct Vk {
#define DECL(n) PFN_vk##n n = nullptr;
    DEVICE_FUNCS(DECL)
#undef DECL
};

struct Image {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0, height = 0;
    bool fresh = true;   // (not yet transitioned out of UNDEFINED)
};
struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
    void* map = nullptr;
};
struct Pipe {
    const GenModule* gen = nullptr;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
};

/// A caller's image for one dispatch: its handle, the format to view it in, and the layout it is in (by its FFX state)
struct Ext {
    VkImage image = VK_NULL_HANDLE;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageLayout layout = VK_IMAGE_LAYOUT_GENERAL;
    uint32_t width = 0, height = 0;
    VkImageView view = VK_NULL_HANDLE;
};

struct Context {
    InternalContextHeader header{}; // first: ffx_api.cpp finds the provider through it
    Vk vk;
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties memory{};

    uint32_t flags = 0;
    uint32_t max_rw = 0, max_rh = 0;   // maxRenderSize
    uint32_t width = 0, height = 0;    // maxUpscaleSize
    const GenNet* net = nullptr;       // the network: FP8 or one of the INT8 ones
    const GenBucket* bucket = nullptr;

    Buffer scratch, init, init_ultra, init_staging, ubo, staging;   // (staging: the default exposure and the SPD counter)
    Image recurrent, history, reprojected, rcas_tmp, autoexp, exposure1, spd_atomic, spd_mip5, debug_vis;
    VkSampler sampler = VK_NULL_HANDLE;
    std::map<uint16_t, Pipe> pipes;   // by GEN_MODULES index, made on first use
    VkDescriptorPool pools[RING]{};
    std::vector<VkImageView> views[RING];

    bool initialised = false;   // (our images out of UNDEFINED, the uploads done)
    // AMD's DLL initialises its network again (traced: new pipelines, the initializer uploaded again, reset forced) at the
    // first upscale, when the sRGB/PQ flags change, and, without DYNAMIC_RESOLUTION, when the render or upscale size
    // changes; each time it picks the preset (ultra performance, or the standard one) by the upscale ratio then.
    bool have_last = false;
    uint32_t last_colour = 0, last_rw = 0, last_rh = 0, last_w = 0, last_h = 0;
    bool ultra = false;
    uint32_t slot = 0;
    uint64_t frames = 0;
    float jitter_prev[2] = {0.0f, 0.0f};
    float pre_exposure_prev = 0.0f;
};

uint32_t memory_type(Context& c, uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < c.memory.memoryTypeCount; i++)
        if ((bits >> i & 1) && (c.memory.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}
bool make_buffer(Context& c, Buffer& b, VkDeviceSize size, VkBufferUsageFlags usage, bool host) {
    VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    ci.size = size, ci.usage = usage;
    if (c.vk.CreateBuffer(c.device, &ci, nullptr, &b.buffer) != VK_SUCCESS) return false;
    VkMemoryRequirements mr;
    c.vk.GetBufferMemoryRequirements(c.device, b.buffer, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex = memory_type(c, mr.memoryTypeBits, host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX || c.vk.AllocateMemory(c.device, &ai, nullptr, &b.memory) != VK_SUCCESS) return false;
    if (c.vk.BindBufferMemory(c.device, b.buffer, b.memory, 0) != VK_SUCCESS) return false;
    b.size = size;
    if (host && c.vk.MapMemory(c.device, b.memory, 0, VK_WHOLE_SIZE, 0, &b.map) != VK_SUCCESS) return false;
    return true;
}
void drop_buffer(Context& c, Buffer& b) {
    if (b.buffer) c.vk.DestroyBuffer(c.device, b.buffer, nullptr);
    if (b.memory) c.vk.FreeMemory(c.device, b.memory, nullptr);
    b = Buffer{};
}
bool make_image(Context& c, Image& im, VkFormat format, uint32_t w, uint32_t h) {
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D, ci.format = format, ci.extent = {w, h, 1}, ci.mipLevels = 1, ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT, ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (c.vk.CreateImage(c.device, &ci, nullptr, &im.image) != VK_SUCCESS) return false;
    VkMemoryRequirements mr;
    c.vk.GetImageMemoryRequirements(c.device, im.image, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = mr.size, ai.memoryTypeIndex = memory_type(c, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX || c.vk.AllocateMemory(c.device, &ai, nullptr, &im.memory) != VK_SUCCESS) return false;
    if (c.vk.BindImageMemory(c.device, im.image, im.memory, 0) != VK_SUCCESS) return false;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = im.image, vi.viewType = VK_IMAGE_VIEW_TYPE_2D, vi.format = format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (c.vk.CreateImageView(c.device, &vi, nullptr, &im.view) != VK_SUCCESS) return false;
    im.format = format, im.width = w, im.height = h;
    return true;
}
void drop_image(Context& c, Image& im) {
    if (im.view) c.vk.DestroyImageView(c.device, im.view, nullptr);
    if (im.image) c.vk.DestroyImage(c.device, im.image, nullptr);
    if (im.memory) c.vk.FreeMemory(c.device, im.memory, nullptr);
    im = Image{};
}

// ---------------------------------------------------------------- formats (as AMD's open FFX Vulkan backend maps them, MIT)
VkFormat vk_format(uint32_t fmt, bool uav) {
    switch (fmt) {
    case FFX_API_SURFACE_FORMAT_R32G32B32A32_TYPELESS: case FFX_API_SURFACE_FORMAT_R32G32B32A32_FLOAT: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case FFX_API_SURFACE_FORMAT_R32G32B32A32_UINT: return VK_FORMAT_R32G32B32A32_UINT;
    case FFX_API_SURFACE_FORMAT_R16G16B16A16_FLOAT: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case FFX_API_SURFACE_FORMAT_R32G32B32_FLOAT: return VK_FORMAT_R32G32B32_SFLOAT;
    case FFX_API_SURFACE_FORMAT_R32G32_FLOAT: return VK_FORMAT_R32G32_SFLOAT;
    case FFX_API_SURFACE_FORMAT_R32G32_UINT: return VK_FORMAT_R32G32_UINT;
    case FFX_API_SURFACE_FORMAT_R8_UINT: return VK_FORMAT_R8_UINT;
    case FFX_API_SURFACE_FORMAT_R32_UINT: return VK_FORMAT_R32_UINT;
    case FFX_API_SURFACE_FORMAT_R8G8B8A8_TYPELESS: case FFX_API_SURFACE_FORMAT_R8G8B8A8_UNORM: return VK_FORMAT_R8G8B8A8_UNORM;
    case FFX_API_SURFACE_FORMAT_R8G8B8A8_SNORM: return VK_FORMAT_R8G8B8A8_SNORM;
    case FFX_API_SURFACE_FORMAT_R8G8B8A8_SRGB: return uav ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R8G8B8A8_SRGB;
    case FFX_API_SURFACE_FORMAT_B8G8R8A8_TYPELESS: case FFX_API_SURFACE_FORMAT_B8G8R8A8_UNORM: return VK_FORMAT_B8G8R8A8_UNORM;
    case FFX_API_SURFACE_FORMAT_B8G8R8A8_SRGB: return uav ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_B8G8R8A8_SRGB;
    case FFX_API_SURFACE_FORMAT_R11G11B10_FLOAT: return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    case FFX_API_SURFACE_FORMAT_R10G10B10A2_UNORM: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    case FFX_API_SURFACE_FORMAT_R16G16_FLOAT: return VK_FORMAT_R16G16_SFLOAT;
    case FFX_API_SURFACE_FORMAT_R16G16_UINT: return VK_FORMAT_R16G16_UINT;
    case FFX_API_SURFACE_FORMAT_R16G16_SINT: return VK_FORMAT_R16G16_SINT;
    case FFX_API_SURFACE_FORMAT_R16_FLOAT: return VK_FORMAT_R16_SFLOAT;
    case FFX_API_SURFACE_FORMAT_R16_UINT: return VK_FORMAT_R16_UINT;
    case FFX_API_SURFACE_FORMAT_R16_UNORM: return VK_FORMAT_R16_UNORM;
    case FFX_API_SURFACE_FORMAT_R16_SNORM: return VK_FORMAT_R16_SNORM;
    case FFX_API_SURFACE_FORMAT_R8_UNORM: return VK_FORMAT_R8_UNORM;
    case FFX_API_SURFACE_FORMAT_R8G8_UNORM: return VK_FORMAT_R8G8_UNORM;
    case FFX_API_SURFACE_FORMAT_R8G8_UINT: return VK_FORMAT_R8G8_UINT;
    case FFX_API_SURFACE_FORMAT_R32_FLOAT: return VK_FORMAT_R32_SFLOAT;
    case FFX_API_SURFACE_FORMAT_R9G9B9E5_SHAREDEXP: return VK_FORMAT_E5B9G9R9_UFLOAT_PACK32;
    default: return VK_FORMAT_UNDEFINED;
    }
}
VkImageLayout layout_of_state(uint32_t state) {
    switch (state) {
    case FFX_API_RESOURCE_STATE_COMPUTE_READ: case FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ: case FFX_API_RESOURCE_STATE_PIXEL_READ:
        return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    case FFX_API_RESOURCE_STATE_COPY_SRC: return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    case FFX_API_RESOURCE_STATE_COPY_DEST: return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    case FFX_API_RESOURCE_STATE_PRESENT: return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    case FFX_API_RESOURCE_STATE_RENDER_TARGET: return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    case FFX_API_RESOURCE_STATE_DEPTH_ATTACHMENT: return VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    default: return VK_IMAGE_LAYOUT_GENERAL;   // (COMMON, GENERIC_READ, UNORDERED_ACCESS)
    }
}

// ---------------------------------------------------------------- the passes
const GenBucket* bucket_for(const GenNet& net, uint32_t w, uint32_t h) {
    for (const GenBucket& b : net.buckets)
        if (w <= b.max_w && h <= b.max_h) return &b;
    return &net.buckets[2];
}
/// AMD's choice of prepass and postpass (traced over every combination of the flags that change it; the bits, in order)
uint32_t prepass_key(uint32_t cf, uint32_t df) {
    return (cf & FFX_UPSCALE_ENABLE_DISPLAY_RESOLUTION_MOTION_VECTORS ? 1 : 0) | (cf & FFX_UPSCALE_ENABLE_MOTION_VECTORS_JITTER_CANCELLATION ? 2 : 0) |
           (cf & FFX_UPSCALE_ENABLE_DEPTH_INVERTED ? 4 : 0) | (cf & FFX_UPSCALE_ENABLE_AUTO_EXPOSURE ? 8 : 0) |
           (cf & FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE ? 16 : 0) | (df & FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB ? 32 : 0) |
           (df & FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_PQ ? 64 : 0);
}
uint32_t postpass_key(uint32_t cf, uint32_t df) {
    return (cf & FFX_UPSCALE_ENABLE_AUTO_EXPOSURE ? 1 : 0) | (cf & FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE ? 2 : 0) |
           (cf & FFX_UPSCALE_ENABLE_DEBUG_VISUALIZATION ? 4 : 0) | (df & FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB ? 8 : 0) |
           (df & FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_PQ ? 16 : 0);
}
uint32_t div_up(uint32_t a, uint32_t b) { return (a + b - 1) / b; }

/// The tensor sizes the network's passes read (CsTensorSizes): the display size padded to 8, by the level of each
/// (traced: the same at every size; 17 of them, 9 for FSR4-Lite)
void tensor_sizes(const GenNet& net, uint32_t w, uint32_t h, uint32_t out[17][4]) {
    const uint32_t pw = (w + 7) & ~7u, ph = (h + 7) & ~7u;
    memset(out, 0, sizeof(uint32_t) * 17 * 4);
    for (int i = 0; i < net.tensors; i++) out[i][0] = pw >> net.tensor_shift[i], out[i][1] = ph >> net.tensor_shift[i];
}
/// The groups of a pass (the prepass, a network pass, the postpass), as AMD's DLL dispatches them (traced: GenGroups)
void pass_groups(const GenGroups& r, const GenModule& m, uint32_t w, uint32_t h, const uint32_t t[17][4], uint32_t g[3]) {
    g[2] = 1;
    if (r.s == 255) {   // a border pass: one thread an element of the border it zeroes (the shader's own count)
        const uint32_t tx = t[m.post_tensor][0], ty = t[m.post_tensor][1];
        const uint32_t px = std::min(m.post_b[0] - tx, (uint32_t)m.post_cap[0]), py = std::min(m.post_b[1] - ty, (uint32_t)m.post_cap[1]);
        const uint32_t row = 1 + tx + px;
        const uint32_t count = row + ty + ty * px + row * py;
        g[0] = div_up(count, m.local), g[1] = 1;
        return;
    }
    const uint32_t pw = (w + 7) & ~7u, ph = (h + 7) & ~7u;
    g[0] = div_up(pw >> r.s, r.a), g[1] = div_up(ph >> r.s, r.b);
}

// The constants blocks, as AMD's shaders declare them (the member names are theirs, from the SPIR-V's debug names).
struct MlsrConstants {
    float inv_size[2], scale[2], inv_scale[2], jitter[2], mv_scale[2], tex_size[2], max_renderSize[2], fMotionVectorJitterCancellation[2];
    uint32_t width, height, reset, width_lr, height_lr;
    float preExposure, previous_preExposure;
    uint32_t rcas_enabled;
    float rcas_sharpness, pad;
};
struct SpdConstants {
    uint32_t mips, numWorkGroups, workGroupOffset[2];
    float invInputSize[2], preExposure, padding;
};
struct RcasConstants {
    uint32_t rcasConfig[4];
    float preExposure;
    uint32_t pad[3];
};
static_assert(sizeof(MlsrConstants) == 104 && sizeof(SpdConstants) == 32 && sizeof(RcasConstants) == 32);

Pipe* pipe(Context& c, uint16_t index) {
    auto it = c.pipes.find(index);
    if (it != c.pipes.end()) return &it->second;
    const GenModule& m = GEN_MODULES[index];
    Pipe p;
    p.gen = &m;
    VkDescriptorSetLayoutBinding b[16];
    for (uint32_t i = 0; i < m.bind_count; i++) {
        static const VkDescriptorType types[] = {VK_DESCRIPTOR_TYPE_SAMPLER, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                                 VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
        b[i] = {m.binds[i].binding, types[m.binds[i].kind], 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    }
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl.bindingCount = m.bind_count, dl.pBindings = b;
    VkShaderModuleCreateInfo si{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    si.codeSize = m.size, si.pCode = (const uint32_t*)(fsr4up_assets + m.offset);
    VkShaderModule module = VK_NULL_HANDLE;
    bool ok = c.vk.CreateDescriptorSetLayout(c.device, &dl, nullptr, &p.set_layout) == VK_SUCCESS;
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1, pl.pSetLayouts = &p.set_layout;
    ok = ok && c.vk.CreatePipelineLayout(c.device, &pl, nullptr, &p.layout) == VK_SUCCESS;
    ok = ok && c.vk.CreateShaderModule(c.device, &si, nullptr, &module) == VK_SUCCESS;
    if (ok) {
        // (AMD's DLL builds the FSR 4 passes for 32-wide subgroups, and the others as the driver likes: traced)
        VkPipelineShaderStageRequiredSubgroupSizeCreateInfo sub{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO};
        sub.requiredSubgroupSize = 32;
        VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        ci.stage.pNext = strncmp(m.entry, "fsr4_", 5) == 0 ? &sub : nullptr;
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT, ci.stage.module = module, ci.stage.pName = m.entry;
        ci.layout = p.layout;
        ok = c.vk.CreateComputePipelines(c.device, VK_NULL_HANDLE, 1, &ci, nullptr, &p.pipeline) == VK_SUCCESS;
    }
    if (module) c.vk.DestroyShaderModule(c.device, module, nullptr);
    if (!ok) {
        say("the pipeline of %s (module %u) was not made", m.entry, index);
        if (p.pipeline) c.vk.DestroyPipeline(c.device, p.pipeline, nullptr);
        if (p.layout) c.vk.DestroyPipelineLayout(c.device, p.layout, nullptr);
        if (p.set_layout) c.vk.DestroyDescriptorSetLayout(c.device, p.set_layout, nullptr);
        return nullptr;
    }
    return &c.pipes.emplace(index, p).first->second;
}

void destroy(Context* c) {
    for (auto& [i, p] : c->pipes) {
        c->vk.DestroyPipeline(c->device, p.pipeline, nullptr);
        c->vk.DestroyPipelineLayout(c->device, p.layout, nullptr);
        c->vk.DestroyDescriptorSetLayout(c->device, p.set_layout, nullptr);
    }
    for (uint32_t s = 0; s < RING; s++) {
        for (VkImageView v : c->views[s]) c->vk.DestroyImageView(c->device, v, nullptr);
        if (c->pools[s]) c->vk.DestroyDescriptorPool(c->device, c->pools[s], nullptr);
    }
    if (c->sampler) c->vk.DestroySampler(c->device, c->sampler, nullptr);
    for (Image* im : {&c->recurrent, &c->history, &c->reprojected, &c->rcas_tmp, &c->autoexp, &c->exposure1, &c->spd_atomic, &c->spd_mip5, &c->debug_vis})
        drop_image(*c, *im);
    for (Buffer* b : {&c->scratch, &c->init, &c->init_ultra, &c->init_staging, &c->ubo, &c->staging}) drop_buffer(*c, *b);
}

// ou patch 3: upstream's memory-usage answers, device checks and choice among four networks are gone; the renderer checks
// and enables what FSR4-i8 needs (vkfsr::probeFsr4).

const ffxApiHeader* find(const ffxApiHeader* h, uint64_t type) {
    for (; h; h = h->pNext)
        if (h->type == type) return h;
    return nullptr;
}

// ---------------------------------------------------------------- recording a frame
struct Recorder {
    Context& c;
    VkCommandBuffer cb;
    VkDescriptorPool pool;
    uint32_t slot;
    bool first = true;

    void barrier(bool transfer_before = false) {
        VkMemoryBarrier m{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        m.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        m.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        c.vk.CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT | (transfer_before ? VK_PIPELINE_STAGE_HOST_BIT : 0),
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &m, 0, nullptr, 0, nullptr);
    }
    void layout(VkImage im, VkImageLayout from, VkImageLayout to, VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
        b.dstAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
        b.oldLayout = from, b.newLayout = to;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = im, b.subresourceRange = {aspect, 0, 1, 0, 1};
        c.vk.CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    }
};

/// What each resource of AMD's shaders is, this frame
struct Bindings {
    VkImageView image[RES_COUNT]{};
    VkBuffer buffer[RES_COUNT]{};
    VkDeviceSize offset[RES_COUNT]{}, range[RES_COUNT]{};
};

bool run(Recorder& r, uint16_t module, const Bindings& b, const uint32_t groups[3]) {
    Pipe* p = pipe(r.c, module);
    if (!p) return false;
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = r.pool, ai.descriptorSetCount = 1, ai.pSetLayouts = &p->set_layout;
    VkDescriptorSet set;
    if (r.c.vk.AllocateDescriptorSets(r.c.device, &ai, &set) != VK_SUCCESS) return false;
    VkWriteDescriptorSet w[16];
    VkDescriptorImageInfo ii[16];
    VkDescriptorBufferInfo bi[16];
    const GenModule& m = *p->gen;
    for (uint32_t i = 0; i < m.bind_count; i++) {
        const GenBind& g = m.binds[i];
        w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w[i].dstSet = set, w[i].dstBinding = g.binding, w[i].descriptorCount = 1;
        switch (g.kind) {
        case KIND_SAMPLER:
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, ii[i] = {r.c.sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED}, w[i].pImageInfo = &ii[i];
            break;
        case KIND_SAMPLED:
        case KIND_STORAGE:
            if (!b.image[g.res]) {
                say("%s binding %u: no image for resource %u", m.entry, g.binding, g.res);
                return false;
            }
            w[i].descriptorType = g.kind == KIND_SAMPLED ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            ii[i] = {VK_NULL_HANDLE, b.image[g.res], VK_IMAGE_LAYOUT_GENERAL}, w[i].pImageInfo = &ii[i];
            break;
        case KIND_UBO:
        case KIND_SSBO:
            if (!b.buffer[g.res]) {
                say("%s binding %u: no buffer for resource %u", m.entry, g.binding, g.res);
                return false;
            }
            w[i].descriptorType = g.kind == KIND_UBO ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            bi[i] = {b.buffer[g.res], b.offset[g.res], b.range[g.res]}, w[i].pBufferInfo = &bi[i];
            break;
        }
    }
    r.c.vk.UpdateDescriptorSets(r.c.device, m.bind_count, w, 0, nullptr);
    if (!r.first) r.barrier();
    r.first = false;
    r.c.vk.CmdBindPipeline(r.cb, VK_PIPELINE_BIND_POINT_COMPUTE, p->pipeline);
    r.c.vk.CmdBindDescriptorSets(r.cb, VK_PIPELINE_BIND_POINT_COMPUTE, p->layout, 0, 1, &set, 0, nullptr);
    r.c.vk.CmdDispatch(r.cb, groups[0], groups[1], groups[2]);
    return true;
}

ffxReturnCode_t dispatch_upscale(Context& c, const ffxDispatchDescUpscale& d) {
    VkCommandBuffer cb = (VkCommandBuffer)d.commandList;
    if (!cb || !d.color.resource || !d.depth.resource || !d.motionVectors.resource || !d.output.resource) {
        say("an input or the output is missing");
        return FFX_API_RETURN_ERROR_PARAMETER;
    }
    const bool debug_view = (d.flags & FFX_UPSCALE_FLAG_DRAW_DEBUG_VIEW) != 0;
    if (debug_view && !(c.flags & FFX_UPSCALE_ENABLE_DEBUG_VISUALIZATION)) return FFX_API_RETURN_ERROR_PARAMETER;   // (as AMD's: traced)
    if ((c.flags & FFX_UPSCALE_ENABLE_DEBUG_CHECKING) && !d.exposure.resource && !(c.flags & FFX_UPSCALE_ENABLE_AUTO_EXPOSURE)) {
        say("exposure resource is null and auto exposure flag is unset");
        return FFX_API_RETURN_ERROR_PARAMETER;
    }
    const uint32_t rw = d.renderSize.width, rh = d.renderSize.height;
    if (!rw || !rh) {
        say("the render size is zero");
        return FFX_API_RETURN_ERROR_PARAMETER;
    }
    const uint32_t W = d.upscaleSize.width ? d.upscaleSize.width : c.width, H = d.upscaleSize.height ? d.upscaleSize.height : c.height;
    const uint32_t cf = c.flags, df = d.flags;

    // the slot: its descriptor pool and the views of the caller's images it made RING frames ago are free again
    const uint32_t slot = c.slot;
    c.slot = (c.slot + 1) % RING;
    for (VkImageView v : c.views[slot]) c.vk.DestroyImageView(c.device, v, nullptr);
    c.views[slot].clear();
    c.vk.ResetDescriptorPool(c.device, c.pools[slot], 0);
    Recorder r{c, cb, c.pools[slot], slot};

    auto ext = [&](const FfxApiResource& res, bool uav) {
        Ext e;
        e.image = (VkImage)res.resource, e.format = vk_format(res.description.format, uav), e.layout = layout_of_state(res.state);
        e.width = res.description.width, e.height = res.description.height;
        // ou patch 4: a depth attachment sampled directly (upstream takes colour images only, as AMD's Windows samples pass)
        if (res.description.usage & FFX_API_RESOURCE_USAGE_DEPTHTARGET) {
            e.aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
            e.format = e.format == VK_FORMAT_R32_SFLOAT ? VK_FORMAT_D32_SFLOAT : e.format == VK_FORMAT_R16_UNORM ? VK_FORMAT_D16_UNORM : VK_FORMAT_X8_D24_UNORM_PACK32;
        }
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = e.image, vi.viewType = VK_IMAGE_VIEW_TYPE_2D, vi.format = e.format;
        vi.subresourceRange = {e.aspect, 0, 1, 0, 1};
        if (c.vk.CreateImageView(c.device, &vi, nullptr, &e.view) == VK_SUCCESS) c.views[slot].push_back(e.view);
        else e.view = VK_NULL_HANDLE;
        return e;
    };
    Ext color = ext(d.color, false), depth = ext(d.depth, false), motion = ext(d.motionVectors, false), output = ext(d.output, true);
    Ext exposure = d.exposure.resource ? ext(d.exposure, false) : Ext{};
    if (!color.view || !depth.view || !motion.view || !output.view || (d.exposure.resource && !exposure.view)) return FFX_API_RETURN_ERROR_RUNTIME_ERROR;

    // what the caller wrote before made visible to the passes (AMD's DLL always starts with a barrier, whatever the
    // resources' states), and the caller's images in GENERAL for the frame, back to their own layouts after
    {
        VkMemoryBarrier m{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        m.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        m.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        c.vk.CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &m,
                                0, nullptr, 0, nullptr);
    }
    std::vector<Ext*> callers = {&color, &depth, &motion, &output};
    if (exposure.image) callers.push_back(&exposure);
    for (Ext* e : callers)
        if (e->layout != VK_IMAGE_LAYOUT_GENERAL) r.layout(e->image, e->layout, VK_IMAGE_LAYOUT_GENERAL, e->aspect);
    // our own images: out of UNDEFINED once; the default exposure (1, 1), the SPD counter (0) and the initializer uploaded
    if (!c.initialised) {
        for (Image* im : {&c.recurrent, &c.history, &c.reprojected, &c.rcas_tmp, &c.autoexp, &c.exposure1, &c.spd_atomic, &c.spd_mip5, &c.debug_vis})
            if (im->image) r.layout(im->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
        VkBufferImageCopy bc{};
        bc.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, bc.imageExtent = {1, 1, 1};
        c.vk.CmdCopyBufferToImage(cb, c.staging.buffer, c.exposure1.image, VK_IMAGE_LAYOUT_GENERAL, 1, &bc);
        bc.bufferOffset = 256;
        c.vk.CmdCopyBufferToImage(cb, c.staging.buffer, c.spd_atomic.image, VK_IMAGE_LAYOUT_GENERAL, 1, &bc);
        VkBufferCopy copy{0, 0, c.net->init_size};
        c.vk.CmdCopyBuffer(cb, c.init_staging.buffer, c.init.buffer, 1, &copy);
        copy.srcOffset = c.net->init_size;
        c.vk.CmdCopyBuffer(cb, c.init_staging.buffer, c.init_ultra.buffer, 1, &copy);
        r.barrier(true);
        c.initialised = true;
    }

    // a new start of the network, as AMD's DLL makes one (see Context::have_last)
    const uint32_t colour = df & (FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB | FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_PQ);
    const bool dynamic = (cf & FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION) != 0;
    const bool restart = !c.have_last || colour != c.last_colour ||
                         (!dynamic && (rw != c.last_rw || rh != c.last_rh || W != c.last_w || H != c.last_h));
    if (restart) {
        // (the ratio of the upscale width to the render width, or with DYNAMIC_RESOLUTION to the largest: traced, 2.99 the
        // edge, the widths as they are, not padded)
        c.ultra = (float)W / (float)(dynamic ? c.max_rw : rw) >= 2.99f;
    }
    c.have_last = true, c.last_colour = colour, c.last_rw = rw, c.last_rh = rh, c.last_w = W, c.last_h = H;

    // the constants
    uint8_t* slot_bytes = (uint8_t*)c.ubo.map + (size_t)slot * SLOT_BYTES;
    const VkDeviceSize slot_off = (VkDeviceSize)slot * SLOT_BYTES;
    MlsrConstants k{};
    k.inv_size[0] = 1.0f / (float)W, k.inv_size[1] = 1.0f / (float)H;
    k.scale[0] = (float)W / (float)rw, k.scale[1] = (float)H / (float)rh;
    k.inv_scale[0] = 1.0f / k.scale[0], k.inv_scale[1] = 1.0f / k.scale[1];   // (as AMD's: not render / display, traced)
    k.jitter[0] = d.jitterOffset.x, k.jitter[1] = d.jitterOffset.y;
    const bool display_mv = (cf & FFX_UPSCALE_ENABLE_DISPLAY_RESOLUTION_MOTION_VECTORS) != 0;
    k.mv_scale[0] = d.motionVectorScale.x / (float)(display_mv ? W : rw);
    k.mv_scale[1] = d.motionVectorScale.y / (float)(display_mv ? H : rh);
    k.tex_size[0] = (float)c.width, k.tex_size[1] = (float)c.height;   // (the largest upscale size: traced)
    k.max_renderSize[0] = (float)c.max_rw, k.max_renderSize[1] = (float)c.max_rh;
    if (cf & FFX_UPSCALE_ENABLE_MOTION_VECTORS_JITTER_CANCELLATION) {
        // (over the motion vectors' size: the render size, or the upscale size with display-sized ones: traced)
        k.fMotionVectorJitterCancellation[0] = (c.jitter_prev[0] - d.jitterOffset.x) / (float)(display_mv ? W : rw);
        k.fMotionVectorJitterCancellation[1] = (c.jitter_prev[1] - d.jitterOffset.y) / (float)(display_mv ? H : rh);
    }
    k.width = W, k.height = H, k.reset = d.reset || restart ? 1 : 0, k.width_lr = rw, k.height_lr = rh;
    k.preExposure = d.preExposure, k.previous_preExposure = c.pre_exposure_prev;
    k.rcas_enabled = d.enableSharpening ? 1 : 0, k.rcas_sharpness = d.enableSharpening ? d.sharpness : 0.0f;
    memcpy(slot_bytes + OFF_MLSR, &k, sizeof k);
    uint32_t tensors[17][4];
    tensor_sizes(*c.net, W, H, tensors);
    memcpy(slot_bytes + OFF_TENSOR, tensors, sizeof tensors);
    c.jitter_prev[0] = d.jitterOffset.x, c.jitter_prev[1] = d.jitterOffset.y;
    c.pre_exposure_prev = d.preExposure;

    Bindings b;
    b.buffer[RES_SCRATCH] = c.scratch.buffer, b.range[RES_SCRATCH] = VK_WHOLE_SIZE;
    b.buffer[RES_INIT] = c.ultra ? c.init_ultra.buffer : c.init.buffer, b.range[RES_INIT] = VK_WHOLE_SIZE;
    b.buffer[RES_UBO_MLSR] = c.ubo.buffer, b.offset[RES_UBO_MLSR] = slot_off + OFF_MLSR, b.range[RES_UBO_MLSR] = sizeof(MlsrConstants);
    b.buffer[RES_UBO_TENSOR] = c.ubo.buffer, b.offset[RES_UBO_TENSOR] = slot_off + OFF_TENSOR, b.range[RES_UBO_TENSOR] = 16 * c.net->tensors;
    b.buffer[RES_UBO_SPD] = c.ubo.buffer, b.offset[RES_UBO_SPD] = slot_off + OFF_SPD, b.range[RES_UBO_SPD] = sizeof(SpdConstants);
    b.buffer[RES_UBO_RCAS] = c.ubo.buffer, b.offset[RES_UBO_RCAS] = slot_off + OFF_RCAS, b.range[RES_UBO_RCAS] = sizeof(RcasConstants);
    b.image[RES_HISTORY] = c.history.view, b.image[RES_RECURRENT] = c.recurrent.view, b.image[RES_REPROJECTED] = c.reprojected.view;
    b.image[RES_AUTOEXP] = c.autoexp.view, b.image[RES_SPD_ATOMIC] = c.spd_atomic.view, b.image[RES_SPD_MIP5] = c.spd_mip5.view;
    b.image[RES_COLOR] = color.view, b.image[RES_DEPTH] = depth.view, b.image[RES_MOTION] = motion.view;
    b.image[RES_EXPOSURE] = exposure.view ? exposure.view : c.exposure1.view;
    b.image[RES_MLSR_OUT] = d.enableSharpening ? c.rcas_tmp.view : output.view;
    b.image[RES_DEBUG_VIS] = c.debug_vis.view;

    // (the INT8 networks have passes of their own for ultra performance, and postpasses: traced; FP8's are the same)
    const GenPreset& preset = c.bucket->preset[c.ultra ? 1 : 0];
    const GenNet& net = *c.net;
    uint32_t g[3];
    bool ok = true;
    if (debug_view && c.debug_vis.image) {
        const VkClearColorValue zero{};
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        c.vk.CmdClearColorImage(cb, c.debug_vis.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &range);
        r.first = false;
    }
    if (cf & FFX_UPSCALE_ENABLE_AUTO_EXPOSURE) {   // SPD over the colour (at the render size), as AMD's FFX SPD setup counts it
        SpdConstants s{};
        const uint32_t ex = (rw - 1) / 64, ey = (rh - 1) / 64;
        g[0] = ex + 1, g[1] = ey + 1, g[2] = 1;
        s.numWorkGroups = g[0] * g[1];
        s.mips = (uint32_t)std::log2((float)std::max(rw, rh));
        s.invInputSize[0] = 1.0f / (float)rw, s.invInputSize[1] = 1.0f / (float)rh;
        s.preExposure = d.preExposure;
        memcpy(slot_bytes + OFF_SPD, &s, sizeof s);
        ok = ok && run(r, GEN_SPD, b, g);
    }
    const uint16_t pre = preset.prepass[prepass_key(cf, df)];
    pass_groups(preset.groups[0], GEN_MODULES[pre], W, H, tensors, g);
    ok = ok && run(r, pre, b, g);
    for (int place = 0; place < net.passes && ok; place++) {
        pass_groups(preset.groups[1 + place], GEN_MODULES[preset.model[place]], W, H, tensors, g);
        ok = run(r, preset.model[place], b, g);
    }
    const uint16_t post = preset.postpass[postpass_key(cf, df)];
    pass_groups(preset.groups[1 + net.passes], GEN_MODULES[post], W, H, tensors, g);
    ok = ok && run(r, post, b, g);
    if (ok && d.enableSharpening) {
        RcasConstants rc{};
        // (FSR's RCAS: sharpness in stops, 0 the sharpest; the API's 0..1 the other way round)
        const float stops = -2.0f * d.sharpness + 2.0f;
        const float sharp = exp2f(-stops);
        memcpy(&rc.rcasConfig[0], &sharp, 4);
        uint16_t h;
        {
            // (half of sharp, as packHalf2x16)
            uint32_t x;
            memcpy(&x, &sharp, 4);
            const uint32_t sign = (x >> 16) & 0x8000;
            int e = (int)((x >> 23) & 0xff) - 127 + 15;
            uint32_t man = x & 0x7fffff;
            if (e <= 0) h = (uint16_t)(e < -10 ? sign : sign | (((man | 0x800000) >> (1 - e)) + 0x1000) >> 13);
            else if (e >= 31) h = (uint16_t)(sign | 0x7c00);
            else h = (uint16_t)(sign | (e << 10) | ((man + 0x1000) >> 13));
        }
        rc.rcasConfig[1] = (uint32_t)h | (uint32_t)h << 16;
        rc.preExposure = d.preExposure;
        memcpy(slot_bytes + OFF_RCAS, &rc, sizeof rc);
        b.image[RES_RCAS_IN] = c.rcas_tmp.view, b.image[RES_RCAS_OUT] = output.view;
        // (AMD's variants by the colour: PQ, else sRGB, else non-linear, else with auto exposure, else the plain one: traced)
        const uint16_t rcas = (df & FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_PQ)     ? GEN_RCAS_219
                              : (df & FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB) ? GEN_RCAS_223
                              : (cf & FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE) ? GEN_RCAS_225
                              : (cf & FFX_UPSCALE_ENABLE_AUTO_EXPOSURE)       ? GEN_RCAS_220
                                                                              : GEN_RCAS_222;
        g[0] = div_up(W, 16), g[1] = div_up(H, 16), g[2] = 1;
        ok = run(r, rcas, b, g);
    }
    if (ok && debug_view) {
        b.image[RES_RESULT] = output.view, b.image[RES_RCAS_OUT] = output.view, b.image[RES_MLSR_OUT] = output.view;
        g[0] = div_up(W, 8), g[1] = div_up(H, 8), g[2] = 1;
        ok = run(r, GEN_DEBUG, b, g);
    }
    {   // (the output, and anything else written, made visible to whatever the caller records next)
        VkMemoryBarrier m{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        m.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        m.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        c.vk.CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &m,
                                0, nullptr, 0, nullptr);
    }
    for (Ext* e : callers)
        if (e->layout != VK_IMAGE_LAYOUT_GENERAL) r.layout(e->image, VK_IMAGE_LAYOUT_GENERAL, e->layout, e->aspect);
    c.frames++;
    return ok ? FFX_API_RETURN_OK : FFX_API_RETURN_ERROR_RUNTIME_ERROR;
}

// ---------------------------------------------------------------- the queries every provider answers the same way
// (AMD's open FSR 3 code, ffx_fsr3upscaler.cpp, MIT: the jitter sequence)
float halton(int32_t index, int32_t base) {
    float f = 1.0f, result = 0.0f;
    for (int32_t i = index; i > 0;) {
        f /= (float)base;
        result = result + f * (float)(i % base);
        i = (int32_t)(uint32_t)(floorf((float)i / (float)base));
    }
    return result;
}

// ---------------------------------------------------------------- the provider (ou patch 1: upstream exports the FSR API)
class Fsr4Provider final : public ffxProvider {
public:
    Fsr4Provider() : ffxProvider(VERSION_ID, FFX_API_EFFECT_ID_UPSCALE, VERSION_NAME) {}
    ffxReturnCode_t CreateContext(ffxContext* context, ffxCreateContextDescHeader* desc, Allocator& alloc) override;
    ffxReturnCode_t DestroyContext(ffxContext* context, Allocator& alloc) override;
    ffxReturnCode_t Configure(ffxContext*, const ffxConfigureDescHeader*) const override { return FFX_API_RETURN_ERROR_UNKNOWN_DESCTYPE; }
    ffxReturnCode_t Query(ffxContext* context, ffxQueryDescHeader* desc) const override;
    ffxReturnCode_t Dispatch(ffxContext* context, const ffxDispatchDescHeader* desc) const override;
};

ffxReturnCode_t Fsr4Provider::CreateContext(ffxContext* context, ffxCreateContextDescHeader* desc, Allocator& alloc) {
    const auto* up = (const ffxCreateContextDescUpscale*)find(desc, FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE);
    if (!up) return FFX_API_RETURN_ERROR_UNKNOWN_DESCTYPE;
    const auto* be = (const ffxCreateBackendVKDesc*)find(desc, FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK);
    if (!be) be = (const ffxCreateBackendVKDesc*)find(desc, FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK_DEPRECATED);
    if (!be || !be->deviceContext.vkDevice || !be->deviceContext.vkPhysicalDevice || !be->deviceContext.vkDeviceProcAddr) return FFX_API_RETURN_ERROR_PARAMETER;
    // ou patch 5: refuse what the network's buffers cannot hold (upstream runs its largest bucket whatever the size)
    const GenNet& net = GEN_NETS[NET_I8];
    const GenBucket* bucket = bucket_for(net, up->maxUpscaleSize.width, up->maxUpscaleSize.height);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(be->deviceContext.vkPhysicalDevice, &props);
    if (up->maxUpscaleSize.width > bucket->max_w || up->maxUpscaleSize.height > bucket->max_h || bucket->scratch > props.limits.maxStorageBufferRange)
        return FFX_API_RETURN_NO_PROVIDER;
    Context* c = alloc.construct<Context>();
    c->header.provider = this;
    c->device = be->deviceContext.vkDevice, c->physical = be->deviceContext.vkPhysicalDevice;
    PFN_vkGetDeviceProcAddr gdpa = be->deviceContext.vkDeviceProcAddr;
    bool loaded = true;
#define LOAD(n) loaded = loaded && (c->vk.n = (PFN_vk##n)gdpa(c->device, "vk" #n)) != nullptr;
    DEVICE_FUNCS(LOAD)
#undef LOAD
    if (!loaded) {
        say("the device's functions are not all there");
        alloc.destruct(c); // nothing made yet
        return FFX_API_RETURN_ERROR_RUNTIME_ERROR;
    }
    vkGetPhysicalDeviceMemoryProperties(c->physical, &c->memory);
    c->flags = up->flags;
    c->max_rw = up->maxRenderSize.width, c->max_rh = up->maxRenderSize.height;
    c->width = up->maxUpscaleSize.width, c->height = up->maxUpscaleSize.height;
    c->net = &net;
    c->bucket = bucket;
    const uint32_t W = c->width, H = c->height;
    bool ok = true;
    // AMD's resources (traced): the recurrent state, the history, the reprojected colour, the sharpening's input, the
    // exposure from auto exposure, a default exposure of 1, SPD's counter and its fifth mip, the debug view's image
    ok = ok && make_image(*c, c->recurrent, VK_FORMAT_R8G8B8A8_UNORM, W, H);
    ok = ok && make_image(*c, c->history, VK_FORMAT_R16G16B16A16_SFLOAT, W, H);
    ok = ok && make_image(*c, c->reprojected, VK_FORMAT_R16G16B16A16_SFLOAT, W, H);
    ok = ok && make_image(*c, c->rcas_tmp, VK_FORMAT_R16G16B16A16_SFLOAT, W, H);
    ok = ok && make_image(*c, c->autoexp, VK_FORMAT_R32_SFLOAT, 2, 1);
    ok = ok && make_image(*c, c->exposure1, VK_FORMAT_R32G32_SFLOAT, 1, 1);
    ok = ok && make_image(*c, c->spd_atomic, VK_FORMAT_R32_UINT, 1, 1);
    ok = ok && make_image(*c, c->spd_mip5, VK_FORMAT_R32_SFLOAT, div_up(c->max_rw, 16), div_up(c->max_rh, 16));
    if (c->flags & FFX_UPSCALE_ENABLE_DEBUG_VISUALIZATION) ok = ok && make_image(*c, c->debug_vis, VK_FORMAT_R16_UNORM, W, H);
    ok = ok && make_buffer(*c, c->scratch, c->bucket->scratch, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
    const uint32_t init_size = c->net->init_size;
    ok = ok && make_buffer(*c, c->init, init_size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
    ok = ok && make_buffer(*c, c->init_ultra, init_size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
    ok = ok && make_buffer(*c, c->init_staging, 2 * init_size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
    ok = ok && make_buffer(*c, c->staging, 512, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
    ok = ok && make_buffer(*c, c->ubo, (VkDeviceSize)SLOT_BYTES * RING, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true);
    if (ok) {
        memcpy(c->init_staging.map, fsr4up_assets + c->net->init_offset[0], init_size);
        memcpy((uint8_t*)c->init_staging.map + init_size, fsr4up_assets + c->net->init_offset[1], init_size);
        const float one[2] = {1.0f, 1.0f};
        memset(c->staging.map, 0, 512);
        memcpy(c->staging.map, one, sizeof one);
        // (AMD's sampler: linear, clamped to the edge, every pass the same: traced)
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_LINEAR, si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.maxLod = 1000.0f;
        ok = c->vk.CreateSampler(c->device, &si, nullptr, &c->sampler) == VK_SUCCESS;
        const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_SAMPLER, 8}, {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 64},
                                              {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 64}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 64},
                                              {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 64}};
        VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pi.maxSets = 40, pi.poolSizeCount = 5, pi.pPoolSizes = sizes;
        for (uint32_t s = 0; s < RING && ok; s++) ok = c->vk.CreateDescriptorPool(c->device, &pi, nullptr, &c->pools[s]) == VK_SUCCESS;
    }
    // the pipelines of the passes the create flags call for (AMD's DLL makes them at the first dispatch)
    if (ok) {
        // ou patch 6: those vkfsr::Context::upscale dispatches (no dispatch flags, the preset of this ratio), so a failure shows here
        const uint32_t df = 0;
        const GenPreset& b = c->bucket->preset[(float)W / (float)c->max_rw >= 2.99f ? 1 : 0];
        ok = pipe(*c, b.prepass[prepass_key(c->flags, df)]) && pipe(*c, b.postpass[postpass_key(c->flags, df)]);
        for (int i = 0; i < c->net->passes && ok; i++) ok = pipe(*c, b.model[i]) != nullptr;
    }
    if (!ok) {
        destroy(c);
        alloc.destruct(c);
        return FFX_API_RETURN_ERROR_RUNTIME_ERROR;
    }
    *context = (ffxContext)c;
    return FFX_API_RETURN_OK;
}

ffxReturnCode_t Fsr4Provider::DestroyContext(ffxContext* context, Allocator& alloc) {
    auto* c = (Context*)*context;
    destroy(c);
    alloc.destruct(c);
    *context = nullptr;
    return FFX_API_RETURN_OK;
}

ffxReturnCode_t Fsr4Provider::Query(ffxContext* context, ffxQueryDescHeader* desc) const {
    switch (desc->type) {
    case FFX_API_QUERY_DESC_TYPE_UPSCALE_GETJITTERPHASECOUNT: {
        auto* q = (ffxQueryDescUpscaleGetJitterPhaseCount*)desc;
        if (q->pOutPhaseCount) *q->pOutPhaseCount = (int32_t)(8.0f * powf((float)q->displayWidth / (float)q->renderWidth, 2.0f));
        return FFX_API_RETURN_OK;
    }
    case FFX_API_QUERY_DESC_TYPE_UPSCALE_GETJITTEROFFSET: {
        auto* q = (ffxQueryDescUpscaleGetJitterOffset*)desc;
        if (q->phaseCount <= 0) return FFX_API_RETURN_ERROR_PARAMETER;
        if (q->pOutX) *q->pOutX = halton((q->index % q->phaseCount) + 1, 2) - 0.5f;
        if (q->pOutY) *q->pOutY = halton((q->index % q->phaseCount) + 1, 3) - 0.5f;
        return FFX_API_RETURN_OK;
    }
    case FFX_API_QUERY_DESC_TYPE_UPSCALE_GET_RESOURCE_REQUIREMENTS: {
        auto* q = (ffxQueryDescUpscaleGetResourceRequirements*)desc;
        // (traced: colour, depth, motion and exposure required, nothing optional; auto exposure: see the suite)
        const uint32_t cf = context && *context ? ((Context*)*context)->flags : 0;
        q->required_resources = FFX_API_QUERY_RESOURCE_INPUT_COLOR | FFX_API_QUERY_RESOURCE_INPUT_DEPTH | FFX_API_QUERY_RESOURCE_INPUT_MV |
                                ((cf & FFX_UPSCALE_ENABLE_AUTO_EXPOSURE) ? 0 : FFX_API_QUERY_RESOURCE_INPUT_EXPOSURE);
        q->optional_resources = 0;
        return FFX_API_RETURN_OK;
    }
    default:
        return FFX_API_RETURN_ERROR_UNKNOWN_DESCTYPE;
    }
}

ffxReturnCode_t Fsr4Provider::Dispatch(ffxContext* context, const ffxDispatchDescHeader* desc) const {
    Context& c = *(Context*)*context;
    if (desc->type == FFX_API_DISPATCH_DESC_TYPE_UPSCALE) return dispatch_upscale(c, *(const ffxDispatchDescUpscale*)desc);
    // (AMD's 4.1.2 takes a reactive mask request, records nothing for it and returns OK: traced. FSR 4 makes no use of one.)
    if (desc->type == FFX_API_DISPATCH_DESC_TYPE_UPSCALE_GENERATEREACTIVEMASK) return FFX_API_RETURN_OK;
    return FFX_API_RETURN_ERROR_UNKNOWN_DESCTYPE;
}

} // namespace

ffxProvider& ouFsr4Provider() {
    static Fsr4Provider provider;
    return provider;
}
