#include "NativeUiTest.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <epoxy/gl.h>
#include <shaderc/shaderc.h>
#include <vulkan/vulkan.h>

#include "render/RenderCommon.hpp"

namespace ou::viewer {
namespace {

// One source for both APIs. Positions are in Vulkan clip space (y down); GL's is y up, so it flips: the same picture
// lands in both backends' frames, which is what the check below asserts.
constexpr const char* kVert = R"(#version 450
#ifdef VULKAN
#define VID gl_VertexIndex
#else
#define VID gl_VertexID
#endif
const vec2 P[9] = vec2[](vec2(-1, -1), vec2(-0.5, -1), vec2(-1, -0.5),   // red: top-left
                         vec2(1, -1), vec2(1, -0.5), vec2(0.5, -1),      // green: top-right
                         vec2(-0.25, 1), vec2(0.25, 1), vec2(0, 0.5));   // blue: bottom centre
const vec3 C[3] = vec3[](vec3(1, 0, 0), vec3(0, 1, 0), vec3(0, 0, 1));
layout(location = 0) out vec3 color;
void main() {
    vec2 p = P[VID];
#ifndef VULKAN
    p.y = -p.y;
#endif
    gl_Position = vec4(p, 0, 1);
    color = C[VID / 3];
}
)";
constexpr const char* kFrag = R"(#version 450
layout(location = 0) in vec3 color;
layout(location = 0) out vec4 outColor;
void main() { outColor = vec4(color, 1); }
)";

std::vector<uint32_t> spirv(const char* source, shaderc_shader_kind kind, std::string& error) {
    shaderc_compiler_t compiler = shaderc_compiler_initialize();
    shaderc_compile_options_t options = shaderc_compile_options_initialize();
    // The Vulkan target env predefines VULKAN (the shader's API switch).
    shaderc_compile_options_set_target_env(options, shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_3);
    shaderc_compilation_result_t r = shaderc_compile_into_spv(compiler, source, std::strlen(source), kind, "ui_test", "main", options);
    std::vector<uint32_t> words;
    if (shaderc_result_get_compilation_status(r) == shaderc_compilation_status_success) {
        const auto* p = reinterpret_cast<const uint32_t*>(shaderc_result_get_bytes(r));
        words.assign(p, p + shaderc_result_get_length(r) / 4);
    } else {
        error = shaderc_result_get_error_message(r);
    }
    shaderc_result_release(r);
    shaderc_compile_options_release(options);
    shaderc_compiler_release(compiler);
    return words;
}

class VulkanTest final : public NativeUiTest {
public:
    VulkanTest(render::Renderer& renderer, const render::NativeUi& ui)
        : renderer_(renderer), device_(VkDevice(ui.device)), format_(VkFormat(ui.colorFormat)) {}
    ~VulkanTest() override {
        renderer_.withQueue([&] { vkDeviceWaitIdle(device_); }); // frames in flight may still use the pipeline
        if (pipeline_) vkDestroyPipeline(device_, pipeline_, nullptr);
        if (layout_) vkDestroyPipelineLayout(device_, layout_, nullptr);
    }

    bool init(std::string& error) {
        const std::vector<uint32_t> vs = spirv(kVert, shaderc_vertex_shader, error), fs = spirv(kFrag, shaderc_fragment_shader, error);
        if (vs.empty() || fs.empty()) return false;
        VkShaderModule modules[2]{};
        for (int i = 0; i < 2; ++i) {
            const std::vector<uint32_t>& code = i ? fs : vs;
            VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            ci.codeSize = code.size() * 4, ci.pCode = code.data();
            if (vkCreateShaderModule(device_, &ci, nullptr, &modules[i]) != VK_SUCCESS) return error = "shader module", false;
        }
        VkPipelineLayoutCreateInfo lci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        VkResult result = vkCreatePipelineLayout(device_, &lci, nullptr, &layout_);
        VkPipelineShaderStageCreateInfo stages[2]{};
        for (int i = 0; i < 2; ++i) {
            stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
            stages[i].module = modules[i], stages[i].pName = "main";
        }
        VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.cullMode = VK_CULL_MODE_NONE, raster.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState attachment{};
        attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blend.attachmentCount = 1, blend.pAttachments = &attachment;
        const VkDynamicState dynamic[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dyn.dynamicStateCount = 2, dyn.pDynamicStates = dynamic;
        VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO}; // NativeUi contract
        rendering.colorAttachmentCount = 1, rendering.pColorAttachmentFormats = &format_;
        VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        ci.pNext = &rendering;
        ci.stageCount = 2, ci.pStages = stages;
        ci.pVertexInputState = &vertexInput, ci.pInputAssemblyState = &assembly, ci.pViewportState = &viewport;
        ci.pRasterizationState = &raster, ci.pMultisampleState = &multisample, ci.pColorBlendState = &blend;
        ci.pDynamicState = &dyn, ci.layout = layout_;
        if (result == VK_SUCCESS) result = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &ci, nullptr, &pipeline_);
        for (VkShaderModule m : modules) vkDestroyShaderModule(device_, m, nullptr);
        if (result != VK_SUCCESS) return error = "pipeline: VkResult " + std::to_string(int(result)), false;
        return true;
    }

    void record(void* commandBuffer) override {
        const auto cmd = VkCommandBuffer(commandBuffer);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
        vkCmdDraw(cmd, 9, 1, 0, 0); // viewport + scissor: the renderer's upright display ones
    }

private:
    render::Renderer& renderer_;
    VkDevice device_;
    VkFormat format_;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
};

class GlTest final : public NativeUiTest {
public:
    ~GlTest() override {
        if (program_) glDeleteProgram(program_);
        if (vao_) glDeleteVertexArrays(1, &vao_);
    }

    bool init(std::string& error) {
        GLuint shaders[2] = {glCreateShader(GL_VERTEX_SHADER), glCreateShader(GL_FRAGMENT_SHADER)};
        program_ = glCreateProgram();
        for (int i = 0; i < 2; ++i) {
            const char* src = i ? kFrag : kVert;
            glShaderSource(shaders[i], 1, &src, nullptr);
            glCompileShader(shaders[i]);
            glAttachShader(program_, shaders[i]);
        }
        glLinkProgram(program_);
        for (GLuint s : shaders) glDeleteShader(s);
        GLint ok = 0;
        glGetProgramiv(program_, GL_LINK_STATUS, &ok);
        if (!ok) {
            char log[1024] = {};
            glGetProgramInfoLog(program_, sizeof log, nullptr, log);
            return error = log, false;
        }
        glCreateVertexArrays(1, &vao_); // core profile draws need one bound
        return true;
    }

    // Leaves the GL state as found (the FrameOptions::nativeUi rule).
    void record(void*) override {
        GLint program = 0, vao = 0;
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        const GLenum caps[] = {GL_DEPTH_TEST, GL_CULL_FACE, GL_BLEND, GL_SCISSOR_TEST};
        GLboolean was[4];
        for (int i = 0; i < 4; ++i) was[i] = glIsEnabled(caps[i]), glDisable(caps[i]);
        glUseProgram(program_);
        glBindVertexArray(vao_);
        glDrawArrays(GL_TRIANGLES, 0, 9);
        glBindVertexArray(GLuint(vao));
        glUseProgram(GLuint(program));
        for (int i = 0; i < 4; ++i)
            if (was[i]) glEnable(caps[i]);
    }

private:
    GLuint program_ = 0, vao_ = 0;
};

} // namespace

std::unique_ptr<NativeUiTest> NativeUiTest::create(render::Renderer& renderer, std::string& error) {
    const render::NativeUi ui = renderer.nativeUi();
    if (ui.api == render::NativeUi::Api::Vulkan) {
        auto t = std::make_unique<VulkanTest>(renderer, ui);
        if (t->init(error)) return t;
    } else if (ui.api == render::NativeUi::Api::OpenGL) {
        auto t = std::make_unique<GlTest>();
        if (t->init(error)) return t;
    } else {
        error = "the backend has no native UI";
    }
    return nullptr;
}

std::string checkNativeUiTest(const render::Image& frame, const std::optional<render::ScreenRect>& sceneRect) {
    struct Probe {
        float x, y;
        int r, g, b; // 1 = channel full, 0 = channel dark
        const char* what;
    };
    // Inside each triangle: a flipped pass would put red and green at the bottom, blue at the top.
    std::vector<Probe> probes = {{0.04f, 0.04f, 1, 0, 0, "red triangle top-left"},
                                 {0.96f, 0.04f, 0, 1, 0, "green triangle top-right"},
                                 {0.50f, 0.96f, 0, 0, 1, "blue triangle bottom centre"}};
    if (sceneRect) { // FrameOptions::sceneRect: the middle of the widest margin, clear of the triangles, is black
        const float W = float(frame.width), H = float(frame.height);
        const render::ScreenRect r = render::fitSceneRect(*sceneRect, {frame.width, frame.height});
        const float left = float(r.x), right = W - float(r.x + r.width), top = float(r.y), bottom = H - float(r.y + r.height);
        const float widest = std::max({left, right, top, bottom});
        if (widest >= 2.0f) {
            const Probe margin = widest == left    ? Probe{left / 2 / W, 0.5f, 0, 0, 0, "black left of the scene rect"}
                                 : widest == right ? Probe{(W - right / 2) / W, 0.5f, 0, 0, 0, "black right of the scene rect"}
                                 : widest == top   ? Probe{0.5f, top / 2 / H, 0, 0, 0, "black above the scene rect"}
                                                   : Probe{0.3f, (H - bottom / 2) / H, 0, 0, 0, "black below the scene rect"};
            probes.push_back(margin);
        }
    }
    std::string fail;
    for (const Probe& p : probes) {
        const int x = int(p.x * float(frame.width)), y = int(p.y * float(frame.height));
        const uint8_t* px = &frame.rgb[(size_t(y) * size_t(frame.width) + size_t(x)) * 3];
        const int want[3] = {p.r, p.g, p.b};
        bool ok = true;
        for (int c = 0; c < 3; ++c)
            if ((want[c] == 1 && px[c] < 240) || (want[c] == 0 && px[c] > 15)) ok = false;
        if (!ok) {
            char line[160];
            std::snprintf(line, sizeof line, "%s%s: pixel (%d,%d) = %d,%d,%d", fail.empty() ? "" : "; ", p.what, x, y, px[0], px[1], px[2]);
            fail += line;
        }
    }
    return fail;
}

} // namespace ou::viewer
