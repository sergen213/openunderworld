// Vulkan backend against a real window: swapchain recreation on an SDL resize. Skips without a
// display or a usable Vulkan 1.3 device.
#include <SDL3/SDL.h>
#include <gtest/gtest.h>

#include <cstdlib>

#include "cdc/Cdc.hpp"
#include "formats/Formats.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include "render/Renderer.hpp"
#include "scene/Placeholder.hpp"

namespace {

size_t nonClearPixels(const ou::render::Image& img) {
    size_t n = 0;
    for (size_t i = 0; i + 2 < img.rgb.size(); i += 3) // clear colour is (20, 23, 28)
        n += std::abs(img.rgb[i] - 20) + std::abs(img.rgb[i + 1] - 23) + std::abs(img.rgb[i + 2] - 28) > 6;
    return n;
}

double meanAbsDiff(const ou::render::Image& a, const ou::render::Image& b) {
    if (a.rgb.size() != b.rgb.size() || a.rgb.empty()) return 1e9;
    double s = 0;
    for (size_t i = 0; i < a.rgb.size(); ++i) s += std::abs(int(a.rgb[i]) - int(b.rgb[i]));
    return s / double(a.rgb.size());
}

size_t brightness(const ou::render::Image& img) {
    size_t s = 0;
    for (uint8_t v : img.rgb) s += v;
    return s;
}

// A 320x240 window + renderer (Vulkan, or OpenGL with vulkan = false); `skip` set = skip (no display / no Vulkan 1.3).
struct VkWindow {
    std::unique_ptr<ou::render::Renderer> r;
    SDL_Window* w = nullptr;
    std::string skip;
    ou::render::Camera cam;
    explicit VkWindow(bool vulkan = true) : r(ou::render::createBackend(vulkan)) {
        if (!SDL_Init(SDL_INIT_VIDEO)) { skip = std::string("no display: ") + SDL_GetError(); return; }
        std::string err;
        if (!r->preWindowSetup(err)) { skip = "Vulkan unavailable: " + err; return; }
        w = SDL_CreateWindow("ou vk rt test", 320, 240, SDL_WindowFlags(r->windowFlags()));
        if (!w || !r->init(w, err)) { skip = "init: " + err; return; }
        cam.position = {-1100.0f, -1300.0f, 700.0f};
        cam.lookAt({0.0f, 0.0f, 100.0f});
    }
    ~VkWindow() {
        r->shutdown();
        if (w) SDL_DestroyWindow(w);
        SDL_Quit();
    }
    ou::render::Image frame(const ou::render::FrameOptions& o) {
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(w, &pw, &ph);
        r->drawFrame(cam, {pw, ph}, o);
        ou::render::Image img = r->readBackbuffer({pw, ph});
        r->present();
        return img;
    }
};

ou::render::FrameOptions enhanced(ou::render::RayTracing rt = ou::render::RayTracing::Off) {
    ou::render::FrameOptions o;
    o.msaa = 4, o.shadows = true, o.rt = rt;
    return o;
}

// Backend whose preWindowSetup succeeds or fails on demand (selectRenderer logic, no GPU).
struct FakeRenderer final : ou::render::Renderer {
    bool vulkan, usable;
    FakeRenderer(bool vk, bool ok) : vulkan(vk), usable(ok) {}
    uint64_t windowFlags() const override { return 0; }
    bool preWindowSetup(std::string& e) override {
        if (!usable) e = vulkan ? "no Vulkan 1.3 device" : "no GL";
        return usable;
    }
    bool init(SDL_Window*, std::string&) override { return true; }
    std::vector<std::string> upload(const ou::scene::SceneData&) override { return {}; }
    bool updateVertices(size_t, std::span<const ou::scene::Vertex>) override { return false; }
    void resize(ou::render::Viewport) override {}
    void drawFrame(const ou::render::Camera&, ou::render::Viewport, const ou::render::FrameOptions&) override {}
    ou::render::Image readBackbuffer(ou::render::Viewport) override { return {}; }
    void present() override {}
    bool setVsync(bool) override { return true; }
    std::string description() const override { return vulkan ? "fake vulkan" : "fake gl"; }
    void shutdown() override {}
};

} // namespace

// "auto" prefers Vulkan and falls back to OpenGL with a note; explicit backends never fall back.
TEST(RendererSelect, AutoFallsBackToOpenGl) {
    auto pick = [](std::string_view name, bool vulkanOk, bool glOk, std::string& chosen, std::string& note, std::string& err) {
        return ou::render::selectRenderer(
            name, [&](bool vk) { return std::make_unique<FakeRenderer>(vk, vk ? vulkanOk : glOk); }, chosen, note, err);
    };
    std::string chosen, note, err;
    auto r = pick("auto", true, true, chosen, note, err);
    ASSERT_TRUE(r);
    EXPECT_EQ(chosen, "vulkan");
    EXPECT_EQ(r->description(), "fake vulkan");
    EXPECT_TRUE(note.empty());
    r = pick("auto", false, true, chosen, note, err);
    ASSERT_TRUE(r);
    EXPECT_EQ(chosen, "opengl");
    EXPECT_EQ(note, "Vulkan unavailable (no Vulkan 1.3 device), falling back to OpenGL");
    EXPECT_TRUE(err.empty());
    note.clear();
    EXPECT_FALSE(pick("vulkan", false, true, chosen, note, err)); // explicit: no fallback
    EXPECT_EQ(err, "no Vulkan 1.3 device");
    EXPECT_TRUE(note.empty());
    err.clear();
    r = pick("opengl", true, true, chosen, note, err);
    ASSERT_TRUE(r);
    EXPECT_EQ(chosen, "opengl");
    EXPECT_FALSE(pick("auto", false, false, chosen, note, err));
    EXPECT_FALSE(pick("d3d9", true, true, chosen, note, err));
    EXPECT_EQ(err, "renderer must be auto, opengl or vulkan, got d3d9");
}

// Ray tracing on a capable device: acceleration structures for the scene (built by the first RT
// frame), counts, the merged static BLAS and a mesh leaving it on its first updateVertices (TLAS rebuild), BLAS refit
// of skinned meshes + TLAS update, shading close to the shadow map, RT off unchanged, teardown. Skips without RT support.
TEST(VulkanRenderer, RayTracingBuildsUpdatesAndTearsDown) {
    using ou::render::RayTracing;
    VkWindow v;
    if (!v.skip.empty()) GTEST_SKIP() << v.skip;
    if (!v.r->rtStatus().supported) GTEST_SKIP() << "no ray tracing: " << v.r->rtStatus().reason;

    ou::scene::SceneData scene = ou::scene::makePlaceholderScene();
    uint32_t traced = 0, geometries = 0; // meshes / submeshes that cast shadows (Opaque + Alpha blends)
    for (const auto& m : scene.meshes) {
        uint32_t n = 0;
        for (const auto& s : m.submeshes) n += s.blend == ou::scene::Blend::Opaque || s.blend == ou::scene::Blend::Alpha;
        traced += n > 0, geometries += n;
    }
    ASSERT_GT(traced, 0u);
    EXPECT_TRUE(v.r->upload(scene).empty());
    const ou::render::Image offBefore = v.frame(enhanced());
    EXPECT_EQ(v.r->rtStatus().blas, 0u); // nothing built while RT is off
    EXPECT_FALSE(v.r->rtStatus().active);

    const ou::render::Image rt = v.frame(enhanced(RayTracing::Shadows));
    auto st = v.r->rtStatus();
    EXPECT_TRUE(st.active);
    // The placeholder's traced submeshes are all solid casters (one ray mask): every mesh gets its own BLAS, and the
    // static ones (all, before any updateVertices) are traced through one merged BLAS, the only TLAS instance.
    EXPECT_EQ(st.blas, traced + 1);
    EXPECT_EQ(st.instances, 1u);
    EXPECT_EQ(st.geometries, 2 * geometries);
    EXPECT_EQ(st.waterInstances, 0u);
    EXPECT_EQ(st.tlasBuilds, 1u);
    EXPECT_EQ(st.tlasUpdates, 0u);
    // RT shadows darken like the shadow map and land close to it (same sun, same casters).
    ou::render::FrameOptions unshadowed = enhanced();
    unshadowed.shadows = false;
    EXPECT_LT(brightness(rt), brightness(v.frame(unshadowed)));
    EXPECT_LT(meanAbsDiff(rt, offBefore), 3.0);
    EXPECT_GT(meanAbsDiff(rt, offBefore), 0.0); // but traced, not the map

    // A static mesh changed: its own BLAS rebuilt, the merged one rebuilt without it, the TLAS rebuilt with its instance.
    EXPECT_TRUE(v.r->updateVertices(0, scene.meshes[0].vertices));
    EXPECT_EQ(v.r->rtStatus().blasRebuilds, 0u); // staged; nothing submitted yet
    v.frame(enhanced(RayTracing::Full));
    EXPECT_EQ(v.r->rtStatus().blasRebuilds, 2u);
    EXPECT_EQ(v.r->rtStatus().tlasBuilds, 2u);
    EXPECT_EQ(v.r->rtStatus().instances, 2u);
    // Moved again: only its own BLAS, then a TLAS update.
    EXPECT_TRUE(v.r->updateVertices(0, scene.meshes[0].vertices));
    v.frame(enhanced(RayTracing::Full));
    EXPECT_EQ(v.r->rtStatus().blasRebuilds, 3u);
    EXPECT_EQ(v.r->rtStatus().tlasUpdates, 1u);
    v.frame(enhanced(RayTracing::Full));
    EXPECT_EQ(v.r->rtStatus().tlasUpdates, 1u); // clean TLAS: no update

    // RT off again renders exactly what it did before any acceleration structure existed.
    EXPECT_EQ(meanAbsDiff(v.frame(enhanced()), offBefore), 0.0);

    // Skinned mesh: refit (ALLOW_UPDATE BLAS) instead of rebuild.
    scene.meshes[0].skin.assign(scene.meshes[0].vertices.size(), {});
    EXPECT_TRUE(v.r->upload(scene).empty());
    v.frame(enhanced(RayTracing::Shadows));
    EXPECT_EQ(v.r->rtStatus().tlasBuilds, 3u);
    std::vector<ou::scene::Vertex> moved = scene.meshes[0].vertices;
    for (auto& p : moved) p.position[2] += 50.0f;
    EXPECT_TRUE(v.r->updateVertices(0, scene.meshes[0].vertices));
    EXPECT_TRUE(v.r->updateVertices(0, moved)); // overwrites the staged pose: one copy, one refit
    v.frame(enhanced(RayTracing::Shadows));
    EXPECT_EQ(v.r->rtStatus().blasRefits, 1u);
    EXPECT_EQ(v.r->rtStatus().blasRebuilds, 3u);
    EXPECT_EQ(v.r->rtStatus().tlasUpdates, 2u);
}

// Batch LODs in the TLAS: a model's three overlapping LODs are merged per LOD (one instance each) and only the one in
// range is traced; the others are masked out (mask 0), as the raster passes skip them.
TEST(VulkanRenderer, RayTracingTracesOneBatchLod) {
    using ou::render::RayTracing;
    VkWindow v;
    if (!v.skip.empty()) GTEST_SKIP() << v.skip;
    if (!v.r->rtStatus().supported) GTEST_SKIP() << "no ray tracing: " << v.r->rtStatus().reason;
    ou::scene::SceneData scene = ou::scene::makePlaceholderScene();
    const ou::scene::MeshData base = scene.meshes[0];
    const float ranges[3][2] = {{0.0f, 1e30f}, {1e30f, 2e30f}, {2e30f, std::numeric_limits<float>::max()}};
    for (const auto& r : ranges) {
        ou::scene::MeshData& m = scene.meshes.emplace_back(base);
        m.lodNear = r[0], m.lodFar = r[1];
    }
    EXPECT_TRUE(v.r->upload(scene).empty());
    v.frame(enhanced(RayTracing::Shadows));
    const auto st = v.r->rtStatus();
    EXPECT_TRUE(st.active);
    EXPECT_EQ(st.instances, 4u); // the merged static group + one merged group per LOD
    EXPECT_EQ(st.lodHidden, 2u); // only the near LOD traced
    EXPECT_EQ(st.tlasBuilds, 2u); // the upload's build, then the LOD masks (no BLAS work)
    v.frame(enhanced(RayTracing::Shadows));
    EXPECT_EQ(v.r->rtStatus().tlasBuilds, 2u); // unchanged LODs: no TLAS work
    EXPECT_EQ(v.r->rtStatus().tlasUpdates, 0u);
}

// OU_VK_NO_RT=1 simulates a device without ray queries: RT requests fall back to the shadow map.
TEST(VulkanRenderer, RayTracingFallsBackToShadowMap) {
    using ou::render::RayTracing;
    setenv("OU_VK_NO_RT", "1", 1);
    VkWindow v;
    unsetenv("OU_VK_NO_RT");
    if (!v.skip.empty()) GTEST_SKIP() << v.skip;
    const auto st = v.r->rtStatus();
    EXPECT_FALSE(st.supported);
    EXPECT_EQ(st.reason, "OU_VK_NO_RT=1");
    EXPECT_TRUE(v.r->upload(ou::scene::makePlaceholderScene()).empty());
    const ou::render::Image map = v.frame(enhanced());
    const ou::render::Image fallback = v.frame(enhanced(RayTracing::Full));
    EXPECT_FALSE(v.r->rtStatus().active);
    EXPECT_GT(nonClearPixels(fallback), fallback.rgb.size() / 30);
    EXPECT_EQ(meanAbsDiff(fallback, map), 0.0);
    ou::render::FrameOptions noShadows = enhanced(RayTracing::Shadows);
    noShadows.shadows = false; // a requested RT mode still shadows (via the map)
    EXPECT_EQ(meanAbsDiff(v.frame(noShadows), map), 0.0);
}

TEST(VulkanRenderer, ResizeRecreatesSwapchain) {
    if (!SDL_Init(SDL_INIT_VIDEO)) GTEST_SKIP() << "no display: " << SDL_GetError();
    auto r = ou::render::createVulkanRenderer();
    std::string err;
    if (!r->preWindowSetup(err)) {
        SDL_Quit();
        GTEST_SKIP() << "Vulkan unavailable: " << err;
    }
    SDL_Window* w = SDL_CreateWindow("ou vk resize test", 320, 240, SDL_WindowFlags(r->windowFlags()) | SDL_WINDOW_RESIZABLE);
    ASSERT_NE(w, nullptr) << SDL_GetError();
    ASSERT_TRUE(r->init(w, err)) << err;
    EXPECT_TRUE(r->upload(ou::scene::makePlaceholderScene()).empty()); // replaced below: exercises re-upload

    const ou::scene::SceneData scene = ou::scene::makePlaceholderScene();
    EXPECT_TRUE(r->upload(scene).empty());
    EXPECT_TRUE(r->updateVertices(0, scene.meshes[0].vertices));
    EXPECT_FALSE(r->updateVertices(0, std::span(scene.meshes[0].vertices).first(1))); // count mismatch
    EXPECT_FALSE(r->updateVertices(scene.meshes.size(), scene.meshes[0].vertices));    // no such mesh
    ou::render::Camera cam;
    cam.position = {-1100.0f, -1300.0f, 700.0f};
    cam.lookAt({0.0f, 0.0f, 100.0f});
    auto frame = [&](const ou::render::FrameOptions& options = {}) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) // same wiring as ou-viewer
            if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) r->resize({e.window.data1, e.window.data2});
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(w, &pw, &ph);
        r->drawFrame(cam, {pw, ph}, options);
        ou::render::Image img = r->readBackbuffer({pw, ph});
        r->present();
        EXPECT_EQ(img.width, pw);
        EXPECT_EQ(img.height, ph);
        return img;
    };
    ou::render::Image a = frame();
    ASSERT_TRUE(SDL_SetWindowSize(w, 640, 200));
    SDL_SyncWindow(w);
    ou::render::Image b = frame();
    b = frame(); // and once more on the new swapchain
    EXPECT_NE(a.width, b.width);
    EXPECT_GT(b.width, b.height); // 640x200 logical, any HiDPI scale
    EXPECT_GT(nonClearPixels(a), a.rgb.size() / 30);
    EXPECT_GT(nonClearPixels(b), b.rgb.size() / 30);

    // Debug lines: pure red segments floating above the ground must show up (and nothing red without them).
    std::vector<ou::render::DebugLine> lines;
    for (int i = -5; i <= 5; ++i)
        lines.push_back({{-600.0f, i * 100.0f, 300.0f}, {600.0f, i * 100.0f, 300.0f}, 0xFF0000FFu});
    auto red = [](const ou::render::Image& img) {
        size_t n = 0;
        for (size_t i = 0; i + 2 < img.rgb.size(); i += 3) n += img.rgb[i] > 250 && img.rgb[i + 1] < 5 && img.rgb[i + 2] < 5;
        return n;
    };
    ou::render::FrameOptions withLines;
    withLines.debugLines = lines;
    EXPECT_EQ(red(frame()), 0u);
    EXPECT_GT(red(frame(withLines)), size_t(b.width)); // 11 lines, each a few hundred pixels long

    // Enhanced settings rebuild targets/pipelines (4x MSAA, shadow map, FXAA, HDR) and back again.
    ou::render::FrameOptions enhanced = withLines;
    enhanced.msaa = 4, enhanced.shadows = true, enhanced.fxaa = true, enhanced.hdr = true;
    ou::render::Image e = frame(enhanced);
    EXPECT_GT(nonClearPixels(e), e.rgb.size() / 30);
    EXPECT_GT(red(frame(withLines)), size_t(b.width));
    // Shadows only darken: the plain frame is at least as bright overall as the shadowed one.
    ou::render::FrameOptions shadowed;
    shadowed.shadows = true;
    auto sum = [](const ou::render::Image& img) { size_t s = 0; for (uint8_t v : img.rgb) s += v; return s; };
    const size_t lit = sum(frame()), dark = sum(frame(shadowed));
    EXPECT_LT(dark, lit);

    r->shutdown();
    SDL_DestroyWindow(w);
    SDL_Quit();
}

// Keyed content stays resident (Renderer::upload / uploadPart): a part prefetched then listed renders exactly as a
// full upload, re-uploads don't grow the resident set, and releasing the part frees what no upload lists.
TEST(VulkanRenderer, ResidentPartsMatchFullUpload) {
    VkWindow v;
    if (!v.skip.empty()) GTEST_SKIP() << v.skip;
    const ou::scene::SceneData plain = ou::scene::makePlaceholderScene();
    EXPECT_TRUE(v.r->upload(plain).empty());
    const ou::render::Image full = v.frame(enhanced());
    EXPECT_EQ(v.r->residentCount(), 0u);
    auto keyed = std::make_shared<ou::scene::SceneData>(plain);
    ou::scene::assignKeys(*keyed);
    const size_t keys = keyed->meshes.size() + keyed->textures.size();
    v.r->uploadPart(1, keyed);
    v.frame(enhanced()); // created over frames
    EXPECT_EQ(v.r->residentCount(), keys);
    for (int i = 0; i < 2; ++i) {
        EXPECT_TRUE(v.r->upload(*keyed).empty());
        EXPECT_EQ(meanAbsDiff(v.frame(enhanced()), full), 0.0);
        EXPECT_EQ(v.r->residentCount(), keys);
    }
    EXPECT_TRUE(v.r->upload(plain).empty()); // the part keeps its content parked
    EXPECT_EQ(v.r->residentCount(), keys);
    v.r->releasePart(1);
    EXPECT_EQ(v.r->residentCount(), 0u);
    EXPECT_EQ(meanAbsDiff(v.frame(enhanced()), full), 0.0);
}

// PCFeedbackEffect feeds back the previous frame (tru.exe 0x509630 -> 0x51A2E0 copy, 0x51A530 draw): nothing on the
// first frame it runs (no copy yet, not even the keep darkening), afterwards scene x keep + last frame x amount.
TEST(VulkanRenderer, ScreenFeedbackUsesPreviousFrame) {
    VkWindow v;
    if (!v.skip.empty()) GTEST_SKIP() << v.skip;
    EXPECT_TRUE(v.r->upload(ou::scene::makePlaceholderScene()).empty());
    const ou::render::Image plain = v.frame({});
    ou::render::ScreenFilter sf;
    sf.feedbackKeep = 0; // scene x 0 + last frame x 0: black once a copy exists
    ou::render::FrameOptions o;
    o.screenFilter = &sf;
    EXPECT_LT(meanAbsDiff(v.frame(o), plain), 0.5); // first frame: no copy, nothing drawn
    EXPECT_LT(brightness(v.frame(o)), plain.rgb.size()); // < 1 per channel on average
    v.frame({});         // effect off: the copy is dropped
    sf.feedbackAmount = 1; // scene x 0 + last frame (half size) x 1
    EXPECT_LT(meanAbsDiff(v.frame(o), plain), 0.5);
    const ou::render::Image fed = v.frame(o);
    // The previous (plain) frame through the half-size copy: blurred (the checkerboard greys out), same overall level.
    const double ratio = double(brightness(fed)) / double(brightness(plain));
    EXPECT_GT(ratio, 0.9);
    EXPECT_LT(ratio, 1.1);
}

// FrameOptions::sceneRect: the scene lands in the rect (at the rect's size), the rest of the window is black; a move of
// the same size shows the same pixels elsewhere; a new size and unsetting it render correctly again.
TEST(VulkanRenderer, SceneRectPlacesTheSceneInTheWindow) {
    VkWindow v;
    if (!v.skip.empty()) GTEST_SKIP() << v.skip;
    EXPECT_TRUE(v.r->upload(ou::scene::makePlaceholderScene()).empty());
    auto crop = [](const ou::render::Image& img, ou::render::ScreenRect r) {
        ou::render::Image out{r.width, r.height, {}};
        for (int y = r.y; y < r.y + r.height; ++y)
            for (int x = r.x; x < r.x + r.width; ++x)
                for (int c = 0; c < 3; ++c) out.rgb.push_back(img.rgb[(size_t(y) * size_t(img.width) + size_t(x)) * 3 + size_t(c)]);
        return out;
    };
    auto litOutside = [](const ou::render::Image& img, ou::render::ScreenRect r) {
        size_t n = 0;
        for (int y = 0; y < img.height; ++y)
            for (int x = 0; x < img.width; ++x) {
                if (x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height) continue;
                const uint8_t* p = &img.rgb[(size_t(y) * size_t(img.width) + size_t(x)) * 3];
                n += p[0] | p[1] | p[2] ? 1 : 0;
            }
        return n;
    };
    const ou::render::Image plain = v.frame({});
    ou::render::FrameOptions o;
    const ou::render::ScreenRect a{40, 30, 200, 150}, moved{100, 80, 200, 150}, resized{0, 0, 160, 240};
    o.sceneRect = a;
    v.frame(o); // the first frame at a new size rebuilds the targets; the next one is the steady state
    const ou::render::Image atA = v.frame(o);
    ASSERT_EQ(atA.width, plain.width); // read-back is still the whole window
    EXPECT_EQ(litOutside(atA, a), 0u);
    EXPECT_GT(nonClearPixels(crop(atA, a)), size_t(a.width * a.height / 4));
    o.sceneRect = moved;
    const ou::render::Image atMoved = v.frame(o);
    EXPECT_EQ(litOutside(atMoved, moved), 0u);
    EXPECT_LT(meanAbsDiff(crop(atMoved, moved), crop(atA, a)), 0.5);
    // A resize keeps the swapchain: the old-size image is stretched into the new rect until the size held a few frames,
    // then the targets are rebuilt at it (the same frame as targets built directly at that size).
    o.sceneRect = resized;
    const ou::render::Image stretched = v.frame(o);
    EXPECT_EQ(litOutside(stretched, resized), 0u);
    EXPECT_GT(nonClearPixels(crop(stretched, resized)), size_t(resized.width * resized.height / 4));
    for (int i = 0; i < 8; ++i) v.frame(o);
    const ou::render::Image atResized = v.frame(o);
    EXPECT_EQ(litOutside(atResized, resized), 0u);
    EXPECT_GT(nonClearPixels(crop(atResized, resized)), size_t(resized.width * resized.height / 4));
    v.frame({});
    v.frame(o); // rect on again: built directly at the resized size
    EXPECT_LT(meanAbsDiff(crop(v.frame(o), resized), crop(atResized, resized)), 0.5);
    EXPECT_GT(meanAbsDiff(crop(stretched, resized), crop(atResized, resized)), 0.5); // the stretch was not the rebuild
    v.frame({});
    EXPECT_LT(meanAbsDiff(v.frame({}), plain), 0.5);
}

// FrameOptions::debugView: every view the backend draws replaces the lit frame, and none leaves state behind (lit again
// = lit before). Only the wireframe may be unsupported (no fillModeNonSolid).
TEST(VulkanRenderer, DebugViewsReplaceTheSceneAndLeaveLitUnchanged) {
    VkWindow v;
    if (!v.skip.empty()) GTEST_SKIP() << v.skip;
    EXPECT_TRUE(v.r->upload(ou::scene::makePlaceholderScene()).empty());
    ou::render::FrameOptions o = enhanced();
    v.frame(o);
    const ou::render::Image lit = v.frame(o);
    for (int i = 1; i < ou::render::kDebugViewCount; ++i) {
        const auto view = ou::render::DebugView(i);
        SCOPED_TRACE(ou::render::debugViewName(view));
        if (!v.r->supportsDebugView(view)) {
            EXPECT_EQ(view, ou::render::DebugView::Wireframe);
            continue;
        }
        o.debugView = view;
        v.frame(o);
        const ou::render::Image img = v.frame(o);
        EXPECT_GT(meanAbsDiff(img, lit), 1.0);
        EXPECT_GT(brightness(img), 0u);
    }
    o.debugView = ou::render::DebugView::Lit;
    v.frame(o);
    EXPECT_LT(meanAbsDiff(v.frame(o), lit), 0.5);
}

// renderPreview of `part` on one backend: the object fills a good share of the image, a second call is identical, the
// uploaded scene's next frame is unchanged; uiTexture hands out the scene's textures and nothing else. Empty = skipped.
static ou::render::Image checkPreview(bool vulkan, const ou::scene::SceneData& part) {
    VkWindow v(vulkan);
    if (!v.skip.empty()) return {};
    const ou::scene::SceneData placeholder = ou::scene::makePlaceholderScene();
    EXPECT_TRUE(v.r->upload(placeholder).empty());
    const ou::render::FrameOptions o = enhanced();
    v.frame(o);
    const ou::render::Image before = v.frame(o);
    const ou::render::Camera cam = ou::render::previewCamera(part, 160.0f / 120.0f);
    const ou::render::Image a = v.r->renderPreview(part, cam, 160, 120, {}), b = v.r->renderPreview(part, cam, 160, 120, {});
    EXPECT_EQ(a.width, 160);
    EXPECT_EQ(a.height, 120);
    EXPECT_LT(meanAbsDiff(a, b), 0.01);
    size_t object = 0; // pixels off the background (0.16, 0.17, 0.19)
    for (size_t i = 0; i + 2 < a.rgb.size(); i += 3) object += std::abs(a.rgb[i] - 41) + std::abs(a.rgb[i + 1] - 43) + std::abs(a.rgb[i + 2] - 48) > 6;
    EXPECT_GT(object, size_t(160 * 120 / 40)); // Lara's bind pose (arms out) covers ~5 %
    EXPECT_LT(meanAbsDiff(v.frame(o), before), 0.5);
    // Kept (renderPreviewKept): the same image; a new pose (vertices only) shows at once, or with `pipelined` on
    // Vulkan one call later (that call returns the previous image without waiting).
    EXPECT_LT(meanAbsDiff(v.r->renderPreviewKept(7, part, cam, 160, 120, {}), a), 0.01);
    ou::scene::SceneData posed = part;
    for (auto& m : posed.meshes)
        for (auto& vx : m.vertices) vx.position[2] *= 0.5f;
    const ou::render::Image fresh = v.r->renderPreview(posed, cam, 160, 120, {});
    EXPECT_GT(meanAbsDiff(fresh, a), 1.0);
    EXPECT_LT(meanAbsDiff(v.r->renderPreviewKept(7, posed, cam, 160, 120, {}, true), vulkan ? a : fresh), 0.01);
    EXPECT_LT(meanAbsDiff(v.r->renderPreviewKept(7, posed, cam, 160, 120, {}), fresh), 0.01);
    v.r->releasePreview(7);
    // For the UI (renderPreviewUi): the image stays on the GPU (readPreview reads it back, row 0 at the top); a new pose
    // shows at once, a size change hands out a new image; frames in between do not disturb it.
    const ou::render::NativeTexture ui = v.r->renderPreviewUi(8, part, cam, 160, 120, {});
    EXPECT_EQ(ui.api, vulkan ? ou::render::NativeUi::Api::Vulkan : ou::render::NativeUi::Api::OpenGL);
    EXPECT_EQ(ui.width, 160u);
    EXPECT_TRUE(vulkan ? ui.vkImageView && ui.vkLayout : ui.glTexture != 0);
    EXPECT_LT(meanAbsDiff(v.r->readPreview(8), a), 0.01);
    v.frame(o);
    v.r->renderPreviewUi(8, posed, cam, 160, 120, {});
    v.frame(o);
    EXPECT_LT(meanAbsDiff(v.r->readPreview(8), fresh), 0.01);
    const ou::render::NativeTexture bigger = v.r->renderPreviewUi(8, part, cam, 200, 150, {});
    if (vulkan) EXPECT_NE(bigger.vkImageView, ui.vkImageView);
    const ou::render::Image big = v.r->readPreview(8);
    EXPECT_EQ(big.width, 200);
    EXPECT_LT(meanAbsDiff(big, v.r->renderPreview(part, cam, 200, 150, {})), 0.01);
    v.frame(o);
    v.r->releasePreview(8);
    EXPECT_TRUE(v.r->readPreview(8).rgb.empty());
    const ou::scene::TextureData& t = placeholder.textures.front();
    const ou::render::NativeTexture n = v.r->uiTexture(t.id);
    EXPECT_EQ(n.api, vulkan ? ou::render::NativeUi::Api::Vulkan : ou::render::NativeUi::Api::OpenGL);
    EXPECT_EQ(n.width, t.mips[0].width);
    EXPECT_EQ(n.height, t.mips[0].height);
    EXPECT_GE(n.mips, 1u);
    EXPECT_TRUE(vulkan ? n.vkImageView && n.vkSampler : n.glTexture != 0);
    EXPECT_EQ(v.r->uiTexture(0xFFFFFFF0u).api, ou::render::NativeUi::Api::None);
    return a;
}

// Renderer::renderPreview / uiTexture with a real object DRM (OU_GAME_DIR): both backends draw it the same.
TEST(VulkanRenderer, PreviewRendersAnObjectOffscreenLikeGl) {
    const char* game = std::getenv("OU_GAME_DIR");
    if (!game) GTEST_SKIP() << "OU_GAME_DIR unset";
    const ou::scene::SceneData part = ou::formats::loadDrmScene(ou::cdc::BigfileSet(game), "pc-w\\lara.drm");
    ASSERT_FALSE(part.meshes.empty());
    const ou::render::Image vk = checkPreview(true, part), gl = checkPreview(false, part);
    if (vk.rgb.empty()) GTEST_SKIP() << "no Vulkan window";
    ASSERT_FALSE(gl.rgb.empty());
    EXPECT_LT(meanAbsDiff(vk, gl), 2.0);
}

// setMeshTransform: a mesh moved after upload renders as if it had been uploaded there, rasterised and ray traced (RT
// shadows: its TLAS instance moves, and the static mesh leaves its merged BLAS); an unknown index is refused.
TEST(VulkanRenderer, MeshTransformMatchesUploadedPlacement) {
    VkWindow v;
    if (!v.skip.empty()) GTEST_SKIP() << v.skip;
    std::vector<ou::render::RayTracing> modes{ou::render::RayTracing::Off};
    if (v.r->rtStatus().supported) modes.push_back(ou::render::RayTracing::Shadows);
    for (const ou::render::RayTracing rt : modes) {
        SCOPED_TRACE(rt == ou::render::RayTracing::Off ? "raster" : "ray traced");
        ou::scene::SceneData scene = ou::scene::makePlaceholderScene();
        const size_t mesh = 13; // the centre cube
        float* t = scene.meshes[mesh].transform;
        const glm::mat4 moved = glm::translate(glm::mat4(1.0f), {250.0f, 150.0f, 200.0f}) *
                                glm::mat4(t[0], t[1], t[2], t[3], t[4], t[5], t[6], t[7], t[8], t[9], t[10], t[11], t[12], t[13], t[14], t[15]);
        ASSERT_TRUE(v.r->upload(scene).empty());
        const ou::render::FrameOptions o = enhanced(rt);
        v.frame(o);
        const ou::render::Image plain = v.frame(o);
        ASSERT_TRUE(v.r->setMeshTransform(mesh, moved));
        const ou::render::Image viaHook = v.frame(o);
        const double movedBy = meanAbsDiff(viaHook, plain);
        EXPECT_GT(movedBy, 0.3); // it moved, from the very next frame
        for (int i = 0; i < 16; ++i) t[i] = moved[i / 4][i % 4];
        ASSERT_TRUE(v.r->upload(scene).empty());
        v.frame(o);
        EXPECT_LT(meanAbsDiff(v.frame(o), viaHook), movedBy / 10);
    }
    EXPECT_FALSE(v.r->setMeshTransform(100000, glm::mat4(1.0f)));
}

// Resident meshes keep their BLASes (and the merged static BLASes of their part): a second upload of the same keyed
// scene builds no BLAS, only the TLAS, and traces the same image. A mesh moved by updateVertices is re-sent by the next
// upload (new BLAS, merged BLAS rebuilt without it), after which uploads build nothing again.
TEST(VulkanRenderer, ResidentMeshesKeepBlases) {
    using ou::render::RayTracing;
    VkWindow v;
    if (!v.skip.empty()) GTEST_SKIP() << v.skip;
    if (!v.r->rtStatus().supported) GTEST_SKIP() << "no ray tracing: " << v.r->rtStatus().reason;
    auto keyed = std::make_shared<ou::scene::SceneData>(ou::scene::makePlaceholderScene());
    ou::scene::assignKeys(*keyed);
    v.r->uploadPart(1, keyed);
    EXPECT_TRUE(v.r->upload(*keyed).empty());
    const ou::render::Image first = v.frame(enhanced(RayTracing::Full));
    const auto st = v.r->rtStatus();
    EXPECT_GT(st.blasBuilds, 0u);
    EXPECT_EQ(st.blasBuilds, st.instances); // static meshes' own BLASes are only created: the merged one is built
    EXPECT_TRUE(v.r->upload(*keyed).empty());
    EXPECT_LT(meanAbsDiff(v.frame(enhanced(RayTracing::Full)), first), 0.5);
    auto again = v.r->rtStatus();
    EXPECT_EQ(again.blasBuilds, st.blasBuilds);
    EXPECT_EQ(again.tlasBuilds, st.tlasBuilds + 1);
    EXPECT_EQ(again.blas, st.blas);
    EXPECT_EQ(again.instances, st.instances);
    EXPECT_EQ(again.geometries, st.geometries);

    EXPECT_TRUE(v.r->updateVertices(0, keyed->meshes[0].vertices));
    v.frame(enhanced(RayTracing::Full));
    EXPECT_TRUE(v.r->upload(*keyed).empty()); // mesh 0 re-sent: its BLAS + the merged one without it
    v.frame(enhanced(RayTracing::Full));
    const uint32_t builds = v.r->rtStatus().blasBuilds;
    EXPECT_GT(builds, again.blasBuilds);
    EXPECT_EQ(v.r->rtStatus().instances, again.instances + 1); // mesh 0 traced through its own instance from now on
    EXPECT_TRUE(v.r->upload(*keyed).empty());
    v.frame(enhanced(RayTracing::Full));
    EXPECT_EQ(v.r->rtStatus().blasBuilds, builds);
}

// The interactive wave field's compute passes (render/WaterField.hpp) run each Enhanced frame with an active field:
// kicks, a moving body, a window scroll and a restart, then rest again, without disturbing the scene (the placeholder
// has no water surface to show them) or the teardown.
TEST(VulkanRenderer, WaveFieldRunsScrollsAndRests) {
    VkWindow v;
    if (!v.skip.empty()) GTEST_SKIP() << v.skip;
    EXPECT_TRUE(v.r->upload(ou::scene::makePlaceholderScene()).empty());
    ou::render::FrameOptions o = enhanced();
    o.water = ou::render::WaterQuality::Enhanced;
    const ou::render::Image calm = v.frame(o);
    const std::vector<ou::render::WaveKick> kicks = {{0, 0, -45, 64}, {300, 100, 20, 40}};
    std::vector<uint8_t> mask(256 * 256, 255);
    o.waterField.active = true;
    o.waterField.cellSize = 290.0f * 40.0f / 512.0f;
    o.waterField.depth = 600;
    o.waterField.mask = mask, o.waterField.maskSize = 256;
    o.waterField.generation = 1;
    for (int i = 0; i < 6; ++i) {
        o.time = 1.0f + float(i) / 60.0f;
        o.waterField.originX = -256 * o.waterField.cellSize + float(2 * i) * o.waterField.cellSize;
        o.waterField.originY = -256 * o.waterField.cellSize;
        o.waterField.kicks = i == 0 ? std::span<const ou::render::WaveKick>(kicks) : std::span<const ou::render::WaveKick>();
        const std::vector<ou::render::WaveBody> body = {{float(20 * i), 0, 90, 20, 1200, 0, 0, 0}};
        o.waterField.bodies = body;
        if (i == 4) o.waterField.generation = 2;
        EXPECT_LT(meanAbsDiff(v.frame(o), calm), 0.5) << i;
    }
    o.waterField.active = false;
    EXPECT_LT(meanAbsDiff(v.frame(o), calm), 0.5);
}
