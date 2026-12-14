// GPU parity: hair_skin.comp + hair_sim.comp + hair_follow.comp + hair_sdf.comp on a headless Vulkan compute queue vs
// hair::RefSolver / RefSdf on the synthetic groom. Prints the numbers; exit 0 pass, 1 fail, 77 no Vulkan 1.3 device.
// Tolerances: docs/hair/GPU_SIMULATION.md "Tolerances".
#include "hair/RefSolver.hpp"
#include "hair_groom_fixture.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <glm/gtc/matrix_transform.hpp>
#include <vulkan/vulkan.h>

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

constexpr float kPosTolerance = 0.01f;    // units (0.03 mm), every frame of 151 substeps
constexpr float kRenderTolerance = 0.01f; // units, render buffer
constexpr float kSdfTolerance = 1e-3f;    // units, SDF cells
constexpr float kPi = 3.14159265358979f;

#define VK(x)                                                                                                         \
    do {                                                                                                              \
        VkResult r_ = (x);                                                                                            \
        if (r_ != VK_SUCCESS) {                                                                                       \
            std::fprintf(stderr, "%s failed: %d\n", #x, int(r_));                                                     \
            std::exit(1);                                                                                             \
        }                                                                                                             \
    } while (0)

struct Gpu {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = 0;
    VkPhysicalDeviceMemoryProperties mem{};
    char name[256] = {};
    char driver[520] = {};
};

struct Buf {
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    void* map = nullptr;
    VkDeviceSize size = 0;
};

bool initGpu(Gpu& g)
{
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "ou_hair_gpu_parity";
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    if (vkCreateInstance(&ici, nullptr, &g.instance) != VK_SUCCESS) return false;
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(g.instance, &n, nullptr);
    std::vector<VkPhysicalDevice> devs(n);
    vkEnumeratePhysicalDevices(g.instance, &n, devs.data());
    int best = -1;
    for (VkPhysicalDevice d : devs) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(d, &p);
        if (p.apiVersion < VK_API_VERSION_1_3) continue;
        uint32_t qn = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(d, &qn, nullptr);
        std::vector<VkQueueFamilyProperties> qs(qn);
        vkGetPhysicalDeviceQueueFamilyProperties(d, &qn, qs.data());
        for (uint32_t q = 0; q < qn; ++q) {
            if (!(qs[q].queueFlags & VK_QUEUE_COMPUTE_BIT)) continue;
            int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? 0 : 1;
            if (score > best) {
                best = score;
                g.phys = d;
                g.family = q;
                std::snprintf(g.name, sizeof g.name, "%s", p.deviceName);
            }
            break;
        }
    }
    if (!g.phys) return false;
    VkPhysicalDeviceDriverProperties drv{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &drv};
    vkGetPhysicalDeviceProperties2(g.phys, &p2);
    std::snprintf(g.driver, sizeof g.driver, "%s %s", drv.driverName, drv.driverInfo);
    vkGetPhysicalDeviceMemoryProperties(g.phys, &g.mem);
    float prio = 1;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = g.family;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    f13.synchronization2 = VK_TRUE;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.pNext = &f13;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    if (vkCreateDevice(g.phys, &dci, nullptr, &g.device) != VK_SUCCESS) return false;
    vkGetDeviceQueue(g.device, g.family, 0, &g.queue);
    return true;
}

Buf makeBuf(const Gpu& g, VkDeviceSize size, VkBufferUsageFlags usage)
{
    Buf b;
    b.size = std::max<VkDeviceSize>(size, 16);
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = b.size;
    bci.usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VK(vkCreateBuffer(g.device, &bci, nullptr, &b.buf));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(g.device, b.buf, &req);
    uint32_t type = ~0u;
    VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (uint32_t i = 0; i < g.mem.memoryTypeCount; ++i)
        if ((req.memoryTypeBits >> i & 1u) && (g.mem.memoryTypes[i].propertyFlags & want) == want &&
            !(g.mem.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD)) {
            type = i;
            break;
        }
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = type;
    VK(vkAllocateMemory(g.device, &mai, nullptr, &b.mem));
    VK(vkBindBufferMemory(g.device, b.buf, b.mem, 0));
    VK(vkMapMemory(g.device, b.mem, 0, VK_WHOLE_SIZE, 0, &b.map));
    std::memset(b.map, 0, size_t(b.size));
    return b;
}

template <class T> void upload(Buf& b, const T* data, size_t count) { std::memcpy(b.map, data, sizeof(T) * count); }

VkPipeline makePipeline(const Gpu& g, VkPipelineLayout layout, const uint32_t* code, size_t bytes)
{
    VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smci.codeSize = bytes;
    smci.pCode = code;
    VkShaderModule mod;
    VK(vkCreateShaderModule(g.device, &smci, nullptr, &mod));
    VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpci.stage.module = mod;
    cpci.stage.pName = "main";
    cpci.layout = layout;
    VkPipeline p;
    VK(vkCreateComputePipelines(g.device, VK_NULL_HANDLE, 1, &cpci, nullptr, &p));
    vkDestroyShaderModule(g.device, mod, nullptr);
    return p;
}

void barrier(VkCommandBuffer cmd)
{
    VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    mb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
    mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.memoryBarrierCount = 1;
    di.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &di);
}

float maxDiff(const glm::vec4* a, std::span<const glm::vec4> b)
{
    float d = 0;
    for (size_t i = 0; i < b.size(); ++i) d = std::max(d, glm::length(glm::vec3(a[i]) - glm::vec3(b[i])));
    return d;
}
} // namespace

int main()
{
    using namespace ou::hair;
    Gpu g;
    if (!initGpu(g)) {
        std::printf("hair_gpu_parity: no Vulkan 1.3 compute device, skipping\n");
        return 77;
    }
    std::printf("hair_gpu_parity: %s (%s)\n", g.name, g.driver);

    Groom groom = test::makeTestGroom(64, 4);
    groom.groups[0].followCurl = 0.22f;
    RefSolver cpu;
    if (!cpu.init(groom, 0, {})) return 1;
    const uint32_t guides = cpu.guides(), pps = cpu.pointsPerStrand(), verts = guides * pps;
    const uint32_t fpg = uint32_t(cpu.uniforms().counts1.z);
    const uint32_t renderVerts = guides * (fpg + 1) * pps;

    // Collision mesh for the SDF: a closed box (bone 0) through the lower part of the hair.
    std::vector<gpu::HairCollVertex> coll;
    for (int i = 0; i < 8; ++i) {
        gpu::HairCollVertex v{};
        v.pos = glm::vec4(i & 1 ? 25.0f : -25.0f, i & 2 ? -20.0f : -60.0f, i & 4 ? 140.0f : 110.0f, 1.0f);
        v.bone = glm::uvec4(0);
        v.weight = glm::vec4(1, 0, 0, 0);
        coll.push_back(v);
    }
    const uint32_t quads[6][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
    std::vector<uint32_t> collIdx;
    for (auto& q : quads) collIdx.insert(collIdx.end(), {q[0], q[1], q[2], q[0], q[2], q[3]});
    RefSdf refSdf;
    const glm::ivec3 dims = refSdf.dims;
    const uint32_t cells = uint32_t(dims.x * dims.y * dims.z);

    // Set 0, bindings 0-17 (hair_common.glsl).
    VkDescriptorSetLayoutBinding binds[18];
    for (uint32_t i = 0; i < 18; ++i)
        binds[i] = {i, i == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                    VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dslci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dslci.bindingCount = 18;
    dslci.pBindings = binds;
    VkDescriptorSetLayout dsl;
    VK(vkCreateDescriptorSetLayout(g.device, &dslci, nullptr, &dsl));
    VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(gpu::HairPush)};
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &dsl;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pcr;
    VkPipelineLayout layout;
    VK(vkCreatePipelineLayout(g.device, &plci, nullptr, &layout));
    VkPipeline skin = makePipeline(g, layout, kSkinSpv, sizeof kSkinSpv);
    VkPipeline sim = makePipeline(g, layout, kSimSpv, sizeof kSimSpv);
    VkPipeline follow = makePipeline(g, layout, kFollowSpv, sizeof kFollowSpv);
    VkPipeline sdfPipe = makePipeline(g, layout, kSdfSpv, sizeof kSdfSpv);

    const VkBufferUsageFlags ssbo = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    Buf b[18];
    b[0] = makeBuf(g, sizeof(gpu::HairSimUniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    b[1] = makeBuf(g, cpu.bones().size_bytes(), ssbo);
    b[2] = makeBuf(g, cpu.rest().size_bytes(), ssbo);
    b[3] = makeBuf(g, cpu.influences().size_bytes(), ssbo);
    b[4] = makeBuf(g, verts * sizeof(glm::vec4), ssbo);
    b[5] = makeBuf(g, verts * sizeof(glm::vec4), ssbo);
    b[6] = makeBuf(g, cpu.states().size_bytes(), ssbo);
    b[7] = makeBuf(g, cpu.colliders().size_bytes(), ssbo);
    b[8] = makeBuf(g, cpu.colliders().size() * sizeof(gpu::HairCapsule), ssbo);
    b[9] = makeBuf(g, cpu.followOffsets().size_bytes(), ssbo);
    b[10] = makeBuf(g, renderVerts * sizeof(glm::vec4), ssbo);
    b[11] = makeBuf(g, renderVerts * sizeof(glm::vec4), ssbo);
    b[12] = makeBuf(g, cells * sizeof(uint32_t), ssbo);
    b[13] = makeBuf(g, 8 * sizeof(uint32_t), ssbo);
    b[14] = makeBuf(g, coll.size() * sizeof(gpu::HairCollVertex), ssbo);
    b[15] = makeBuf(g, coll.size() * sizeof(glm::vec4), ssbo);
    b[16] = makeBuf(g, collIdx.size() * sizeof(uint32_t), ssbo);
    b[17] = makeBuf(g, verts * sizeof(glm::vec4), ssbo);
    upload(b[2], cpu.rest().data(), cpu.rest().size());
    upload(b[3], cpu.influences().data(), cpu.influences().size());
    upload(b[4], cpu.positions().data(), verts);
    upload(b[5], cpu.prevPositions().data(), verts);
    upload(b[17], cpu.lastPositions().data(), verts);
    upload(b[6], cpu.states().data(), cpu.states().size());
    upload(b[7], cpu.colliders().data(), cpu.colliders().size());
    upload(b[9], cpu.followOffsets().data(), cpu.followOffsets().size());
    upload(b[14], coll.data(), coll.size());
    upload(b[16], collIdx.data(), collIdx.size());

    VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 17}};
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.maxSets = 1;
    dpci.poolSizeCount = 2;
    dpci.pPoolSizes = sizes;
    VkDescriptorPool pool;
    VK(vkCreateDescriptorPool(g.device, &dpci, nullptr, &pool));
    VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dsai.descriptorPool = pool;
    dsai.descriptorSetCount = 1;
    dsai.pSetLayouts = &dsl;
    VkDescriptorSet set;
    VK(vkAllocateDescriptorSets(g.device, &dsai, &set));
    VkDescriptorBufferInfo infos[18];
    VkWriteDescriptorSet writes[18];
    for (uint32_t i = 0; i < 18; ++i) {
        infos[i] = {b[i].buf, 0, VK_WHOLE_SIZE};
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstSet = set;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = binds[i].descriptorType;
        writes[i].pBufferInfo = &infos[i];
    }
    vkUpdateDescriptorSets(g.device, 18, writes, 0, nullptr);

    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = g.family;
    VkCommandPool cmdPool;
    VK(vkCreateCommandPool(g.device, &cpci, nullptr, &cmdPool));
    VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cbai.commandPool = cmdPool;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    VkCommandBuffer cmd;
    VK(vkAllocateCommandBuffers(g.device, &cbai, &cmd));

    auto dispatch = [&](VkPipeline p, uint32_t mode, uint32_t flags, float alpha, float frac, uint32_t threads) {
        gpu::HairPush pc{mode, flags, alpha, frac};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p);
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cmd, (threads + 63) / 64, 1, 1);
        barrier(cmd);
    };
    auto submit = [&] {
        VK(vkEndCommandBuffer(cmd));
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        VK(vkQueueSubmit(g.queue, 1, &si, VK_NULL_HANDLE));
        VK(vkQueueWaitIdle(g.queue));
    };
    auto begin = [&] {
        VK(vkResetCommandBuffer(cmd, 0));
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK(vkBeginCommandBuffer(cmd, &bi));
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
    };
    auto uniforms = [&] {
        gpu::HairSimUniforms u = cpu.uniforms();
        u.counts1.w = int(coll.size());
        u.sdfDims = glm::ivec4(dims, int(collIdx.size() / 3));
        u.sdfParams = glm::vec4(refSdf.padding, refSdf.margin, float(refSdf.band), 0);
        upload(b[0], &u, 1);
    };
    const uint32_t spg = 64 / pps;
    const uint32_t simGroups = (guides + spg - 1) / spg * 64; // threads for hair_sim / hair_follow

    // 60 frames at 60 fps on the 120 Hz sim (+ the reset frame: 1 + 30 settle substeps): 151 substeps, 120 in motion.
    SimEnv env;
    env.wind = glm::vec3(200, 0, 0);
    env.wetness = 0.3f;
    env.submersion = 1;
    env.waterSurfaceZ = 140;
    int substeps = 0, capsuleContacts = 0;
    float worstPos = 0;
    for (int f = 0; f <= 60; ++f) {
        float t = float(f) / 60.0f;
        glm::mat4 m = glm::rotate(glm::translate(glm::mat4(1), glm::vec3(20 * std::sin(2 * kPi * 1.3f * t), -250 * t * t, 0)),
                                  0.9f * std::sin(2 * kPi * 0.8f * t), glm::vec3(0, 0, 1));
        glm::mat4 bones[2] = {m, m};
        cpu.setFrame(bones, env);
        std::span<const RefSolver::Substep> planned = cpu.plan(1.0f / 60.0f);
        std::vector<RefSolver::Substep> plan(planned.begin(), planned.end());
        upload(b[1], cpu.bones().data(), cpu.bones().size());
        uniforms();
        begin();
        for (const RefSolver::Substep& s : plan) {
            dispatch(skin, 0, s.reset ? 1u : 0u, s.alpha, 0, guides + uint32_t(cpu.colliders().size()));
            dispatch(sim, 0, 0, 0, 0, simGroups);
            cpu.substep(s);
            ++substeps;
        }
        cpu.finishFrame();
        dispatch(skin, 1, 0, 1, 0, guides);
        dispatch(follow, 0, 0, 0, cpu.renderFraction(), simGroups);
        submit();
        float d = maxDiff(static_cast<const glm::vec4*>(b[4].map), cpu.positions());
        if (std::getenv("OU_HAIR_PARITY_VERBOSE")) std::printf("frame %d: %zu substeps, max diff %.6f\n", f, plan.size(), d);
        worstPos = std::max(worstPos, d);
        for (glm::vec4 p : cpu.positions()) // points resting on a collider (within margin + 0.05): contact code covered
            for (const gpu::HairCapsule& c : cpu.capsules()) {
                glm::vec3 a(c.a), seg = glm::vec3(c.b) - a, x(p);
                float l2 = glm::dot(seg, seg);
                float s = l2 > 0 ? glm::clamp(glm::dot(x - a, seg) / l2, 0.0f, 1.0f) : 0.0f;
                if (p.w > 0 && glm::length(x - (a + s * seg)) < c.a.w + cpu.uniforms().shape3.z + 0.05f) ++capsuleContacts;
            }
    }
    float prevDiff = maxDiff(static_cast<const glm::vec4*>(b[5].map), cpu.prevPositions());
    std::vector<glm::vec4> tangents;
    std::vector<glm::vec4> render = cpu.renderPositions(&tangents);
    float renderDiff = maxDiff(static_cast<const glm::vec4*>(b[10].map), render);
    float tangentDiff = maxDiff(static_cast<const glm::vec4*>(b[11].map), tangents);
    float extent = 0;
    for (glm::vec4 p : cpu.positions()) extent = std::max(extent, glm::length(glm::vec3(p) - glm::vec3(cpu.positions()[0])));

    // SDF: skin the box at the frame-end pose, GPU bounds, build; CPU: RefSdf.
    begin();
    vkCmdFillBuffer(cmd, b[13].buf, 0, 16, ~0u);
    vkCmdFillBuffer(cmd, b[13].buf, 16, 16, 0u);
    barrier(cmd);
    dispatch(skin, 2, 0, 1, 0, uint32_t(coll.size()));
    dispatch(sdfPipe, 1, 0, 0, 0, cells); // one pass per cell (hair_sdf.comp)
    submit();
    glm::mat4 m = cpu.bones()[cpu.bones().size() / 2]; // this frame's bone 0
    std::vector<glm::vec3> world;
    for (const gpu::HairCollVertex& v : coll) world.push_back(glm::vec3(m * glm::vec4(glm::vec3(v.pos), 1.0f)));
    refSdf.build(world, collIdx);
    float sdfDiff = 0;
    const float* gcells = static_cast<const float*>(b[12].map);
    int sdfFinite = 0;
    for (uint32_t i = 0; i < cells; ++i) {
        if (refSdf.cells[i] == 1e10f && gcells[i] == 1e10f) continue;
        sdfDiff = std::max(sdfDiff, std::abs(gcells[i] - refSdf.cells[i]));
        ++sdfFinite;
    }

    // collision = sdf in the frame loop, VkHair's order (substeps, then bounds + build + collide at the frame-end pose):
    // the hair self-test's walk on both sides, RefSolver with Options::sdf (its proxy of the groom's shared colliders).
    RefSolver cs;
    RefSolver::Options so;
    so.sdf = true;
    if (!cs.init(groom, 0, so)) return 1;
    std::vector<gpu::HairCollVertex> proxy(cs.sdfMeshVertices().begin(), cs.sdfMeshVertices().end());
    std::vector<uint32_t> proxyIdx(cs.sdfMeshIndices().begin(), cs.sdfMeshIndices().end());
    for (int i : {14, 15, 16}) vkDestroyBuffer(g.device, b[i].buf, nullptr), vkFreeMemory(g.device, b[i].mem, nullptr);
    b[14] = makeBuf(g, proxy.size() * sizeof(gpu::HairCollVertex), ssbo);
    b[15] = makeBuf(g, proxy.size() * sizeof(glm::vec4), ssbo);
    b[16] = makeBuf(g, proxyIdx.size() * sizeof(uint32_t), ssbo);
    upload(b[14], proxy.data(), proxy.size());
    upload(b[16], proxyIdx.data(), proxyIdx.size());
    for (uint32_t i = 14; i <= 16; ++i) infos[i] = {b[i].buf, 0, VK_WHOLE_SIZE};
    vkUpdateDescriptorSets(g.device, 3, writes + 14, 0, nullptr);
    upload(b[4], cs.positions().data(), verts);
    upload(b[5], cs.prevPositions().data(), verts);
    upload(b[17], cs.lastPositions().data(), verts);
    upload(b[6], cs.states().data(), cs.states().size());
    const uint32_t sdfCells = uint32_t(so.sdfCells * so.sdfCells * so.sdfCells);
    float sdfLoopDiff = 0, gpuStretch = 0, cpuStretch = 0;
    int sdfFrames = 0, contacts = 0;
    auto stretch = [&](const glm::vec4* p) {
        float worst = 0;
        for (uint32_t s = 0; s < guides; ++s)
            for (uint32_t i = 0; i + 1 < pps; ++i)
                if (p[s * pps + i + 1].w > 0)
                    worst = std::max(worst, glm::length(glm::vec3(p[s * pps + i + 1]) - glm::vec3(p[s * pps + i])) / cs.restLength(s, i) - 1.0f);
        return worst;
    };
    for (int f = 0; f <= 120; ++f) {
        float t = float(f) / 60.0f; // HairTest.cpp selfTest `walk`
        glm::mat4 m = glm::rotate(glm::translate(glm::mat4(1), glm::vec3(8.0f * std::sin(2 * kPi * 1.8f * t), -474.084f * t, 4.0f * std::sin(2 * kPi * 3.6f * t))),
                                  0.3f * std::sin(2 * kPi * 0.9f * t), glm::vec3(0, 0, 1));
        glm::mat4 bones[2] = {m, m};
        cs.setFrame(bones, {});
        std::span<const RefSolver::Substep> planned = cs.plan(1.0f / 60.0f);
        std::vector<RefSolver::Substep> plan(planned.begin(), planned.end());
        upload(b[1], cs.bones().data(), cs.bones().size());
        gpu::HairSimUniforms u = cs.uniforms();
        u.counts1.w = int(proxy.size());
        u.sdfDims = glm::ivec4(glm::ivec3(so.sdfCells), int(proxyIdx.size() / 3));
        upload(b[0], &u, 1);
        begin();
        for (const RefSolver::Substep& s : plan) {
            dispatch(skin, 0, s.reset ? 1u : 0u, s.alpha, 0, guides + uint32_t(cs.colliders().size()));
            dispatch(sim, 0, 0, 0, 0, simGroups);
            cs.substep(s);
        }
        if (!plan.empty()) {
            vkCmdFillBuffer(cmd, b[13].buf, 0, 16, ~0u);
            vkCmdFillBuffer(cmd, b[13].buf, 16, 16, 0u);
            barrier(cmd);
            dispatch(skin, 2, 0, 1, 0, uint32_t(proxy.size()));
            dispatch(sdfPipe, 1, 0, 0, 0, sdfCells);
            dispatch(sdfPipe, 3, 0, 0, 0, guides); // one thread per strand
            std::vector<glm::vec4> before(cs.positions().begin(), cs.positions().end());
            cs.collideSdf();
            for (uint32_t i = 0; i < verts; ++i) contacts += before[i] != cs.positions()[i];
            ++sdfFrames;
        }
        cs.finishFrame();
        submit();
        const auto* gp = static_cast<const glm::vec4*>(b[4].map);
        sdfLoopDiff = std::max(sdfLoopDiff, maxDiff(gp, cs.positions()));
        gpuStretch = std::max(gpuStretch, stretch(gp));
        cpuStretch = std::max(cpuStretch, stretch(cs.positions().data()));
    }

    std::printf("substeps %d, guides %u x %u points, strand extent %.1f units, capsule contacts (point-frames) %d\n",
                substeps, guides, pps, extent, capsuleContacts);
    std::printf("max |gpu - cpu| positions over all frames %.6f, prev %.6f, render %.6f (tol %.3f / %.3f), tangents %.6f\n",
                worstPos, prevDiff, renderDiff, kPosTolerance, kRenderTolerance, tangentDiff);
    std::printf("SDF %d cells near the mesh: max |gpu - cpu| %.6f (tol %.4f)\n", sdfFinite, sdfDiff, kSdfTolerance);
    std::printf("SDF in the frame loop (walk 2 s, %d SDF frames, %zu proxy triangles, %d point-frames moved by it): max |gpu - cpu| %.6f, "
                "stretch gpu %.4f cpu %.4f\n", sdfFrames, proxyIdx.size() / 3, contacts, sdfLoopDiff, gpuStretch, cpuStretch);
    bool ok = worstPos <= kPosTolerance && prevDiff <= kPosTolerance && renderDiff <= kRenderTolerance &&
              tangentDiff <= 1e-2f && sdfDiff <= kSdfTolerance && sdfFinite > 0 && capsuleContacts > 0 && contacts > 0 &&
              sdfLoopDiff <= kPosTolerance && gpuStretch < 0.05f; // contact segments included (selftest: kTolStretchHard)
    std::printf("hair_gpu_parity: %s\n", ok ? "PASS" : "FAIL");
    vkDeviceWaitIdle(g.device);
    for (Buf& x : b) {
        vkDestroyBuffer(g.device, x.buf, nullptr);
        vkFreeMemory(g.device, x.mem, nullptr);
    }
    for (VkPipeline p : {skin, sim, follow, sdfPipe}) vkDestroyPipeline(g.device, p, nullptr);
    vkDestroyCommandPool(g.device, cmdPool, nullptr);
    vkDestroyDescriptorPool(g.device, pool, nullptr);
    vkDestroyPipelineLayout(g.device, layout, nullptr);
    vkDestroyDescriptorSetLayout(g.device, dsl, nullptr);
    vkDestroyDevice(g.device, nullptr);
    vkDestroyInstance(g.instance, nullptr);
    return ok ? 0 : 1;
}
