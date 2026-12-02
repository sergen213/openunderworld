// ou-viewer --ui-test: draws three triangles through FrameOptions::nativeUi with the backend's own API (raw Vulkan or
// GL, no UI library) and checks them in the read-back frame. Proves the editor's UI hook end to end: the pass runs last,
// over the whole display, upright, into a dynamic rendering of NativeUi::colorFormat (Vulkan) / framebuffer 0 (GL).
#pragma once

#include <memory>
#include <optional>
#include <string>

#include "render/Renderer.hpp"

namespace ou::viewer {

class NativeUiTest {
public:
    // nullptr + error when the backend exposes no native UI or the pipeline cannot be built.
    static std::unique_ptr<NativeUiTest> create(render::Renderer& renderer, std::string& error);
    virtual ~NativeUiTest() = default;
    // FrameOptions::nativeUi body.
    virtual void record(void* commandBuffer) = 0;
};

// Red right-angled triangle in the top-left corner, green in the top-right, blue centred at the bottom: "" when the
// read-back frame shows them where they belong (so neither flipped nor clipped), else what is wrong. With a
// FrameOptions::sceneRect the UI still covers the whole window and the window outside the rect is black.
std::string checkNativeUiTest(const render::Image& frame, const std::optional<render::ScreenRect>& sceneRect = std::nullopt);

} // namespace ou::viewer
