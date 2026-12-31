// Vulkan backend against a real window: swapchain recreation on an SDL resize. Skips without a
// display or a usable Vulkan 1.3 device.
#include <SDL3/SDL.h>
#include <gtest/gtest.h>

#include <array>
#include <cstdlib>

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

// The image averaged over 16x16 blocks: what two upscalers must agree on, whatever fine detail each one makes.
ou::render::Image blocks(const ou::render::Image& img) {
    ou::render::Image out{img.width / 16, img.height / 16, {}};
    for (int y = 0; y < out.height; ++y)
        for (int x = 0; x < out.width; ++x)
            for (int c = 0; c < 3; ++c) {
                int sum = 0;
                for (int j = 0; j < 256; ++j) sum += img.rgb[size_t(((y * 16 + j / 16) * img.width + x * 16 + j % 16) * 3 + c)];
                out.rgb.push_back(uint8_t(sum / 256));
            }
    return out;
}

size_t brightness(const ou::render::Image& img) {
    size_t s = 0;
    for (uint8_t v : img.rgb) s += v;
    return s;
}

// A 320x240 Vulkan window + renderer; `ok` false = skip (no display / no Vulkan 1.3).
struct VkWindow {
    std::unique_ptr<ou::render::Renderer> r = ou::render::createVulkanRenderer();
    SDL_Window* w = nullptr;
    std::string skip;
    ou::render::Camera cam;
    VkWindow() {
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
    // Moved again: only its own BLAS, refitted in place (a mesh's own BLAS allows updates), then a TLAS update.
    EXPECT_TRUE(v.r->updateVertices(0, scene.meshes[0].vertices));
    v.frame(enhanced(RayTracing::Full));
    EXPECT_EQ(v.r->rtStatus().blasRebuilds, 2u);
    EXPECT_EQ(v.r->rtStatus().blasRefits, 1u);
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
    EXPECT_EQ(v.r->rtStatus().blasRefits, 2u);
    EXPECT_EQ(v.r->rtStatus().blasRebuilds, 2u);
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

// GPU culling must not change a pixel, whatever the camera and the meshes do, and must really drop what a wall hides:
// 36 dense bumpy balls behind a wall; a camera cut to their side of it (all appear in one frame), a turn away and back, a
// ball moved in front of the wall by updateVertices.
TEST(VulkanRenderer, GpuCullingDropsHiddenTrianglesAndNoPixels) {
    constexpr uint32_t n = 40;
    auto ball = [](glm::vec3 at, float r) {
        ou::scene::MeshData m;
        for (uint32_t i = 0; i <= n; ++i)
            for (uint32_t j = 0; j <= n; ++j) {
                const float a = float(i) / n * 6.2831853f, b = float(j) / n * 3.1415927f, s = r * (1 + 0.06f * std::sin(9 * a) * std::sin(b));
                const glm::vec3 d(std::cos(a) * std::sin(b), std::sin(a) * std::sin(b), -std::cos(b)), p = at + s * d;
                ou::scene::Vertex& v = m.vertices.emplace_back();
                for (int c = 0; c < 3; ++c) v.position[c] = p[c], v.normal[c] = d[c];
                v.color = 0xFF000000u | (i * 6) | (j * 6) << 8 | 0x600000u;
            }
        for (uint32_t i = 0; i < n; ++i)
            for (uint32_t j = 0; j < n; ++j) {
                const uint32_t k = i * (n + 1) + j;
                m.indices.insert(m.indices.end(), {k, k + n + 1, k + n + 2, k, k + n + 2, k + 1});
            }
        for (int c = 0; c < 4; ++c) m.transform[c * 5] = 1;
        m.submeshes.push_back({0, uint32_t(m.indices.size()), 0});
        return m;
    };
    ou::scene::SceneData scene;
    for (int y = 0; y < 6; ++y)
        for (int z = 0; z < 6; ++z) scene.meshes.push_back(ball({600.0f, y * 220.0f - 550.0f, z * 220.0f - 550.0f}, 100));
    ou::scene::MeshData wall = ball({0, 0, 0}, 1); // for its transform and submesh; a slab at x = 0 facing both ways
    wall.vertices.clear(), wall.indices.clear();
    for (const auto& [y, z] : {std::pair{-900.f, -900.f}, {900.f, -900.f}, {900.f, 900.f}, {-900.f, 900.f}}) {
        ou::scene::Vertex& v = wall.vertices.emplace_back();
        v.position[1] = y, v.position[2] = z, v.normal[0] = -1, v.color = 0xFF4080C0u;
    }
    wall.indices = {0, 1, 2, 0, 2, 3}, wall.submeshes = {{0, 6, 0}}, wall.submeshes[0].doubleSided = true;
    scene.meshes.push_back(wall);
    const auto moved = ball({-300.0f, 0.0f, 0.0f}, 100);

    struct Run { std::vector<ou::render::Image> images; uint32_t submitted = 0, hidden = 0; std::string skip; };
    auto run = [&](const ou::render::Culling& culling, int msaa, ou::render::AmbientOcclusion ao) {
        Run out;
        VkWindow v;
        if (!v.skip.empty()) { out.skip = v.skip; return out; }
        v.r->upload(scene);
        ou::render::FrameOptions o;
        o.msaa = msaa, o.ao = ao, o.culling = culling;
        auto look = [&](glm::vec3 from, glm::vec3 to, int frames) {
            v.cam.position = from, v.cam.lookAt(to);
            for (int f = 0; f < frames; ++f) out.images.push_back(v.frame(o));
        };
        look({-1200, 30, 40}, {0, 0, 0}, 5); // the wall hides every ball
        out.submitted = v.r->rtStatus().cullSubmitted, out.hidden = v.r->rtStatus().cullDrawn;
        look({1500, 60, 80}, {600, 0, 0}, 3);
        look({1500, 60, 80}, {3000, 0, 0}, 2);
        look({1300, -400, 80}, {600, 0, 0}, 2);
        v.r->updateVertices(0, moved.vertices);
        look({-1200, 30, 40}, {0, 0, 0}, 4);
        return out;
    };
    using ou::render::AmbientOcclusion;
    for (const auto& [msaa, ao] : {std::pair{1, AmbientOcclusion::Cortao}, {4, AmbientOcclusion::Cortao}, {1, AmbientOcclusion::Off}}) {
        const Run off = run({}, msaa, ao);
        if (!off.skip.empty()) GTEST_SKIP() << off.skip;
        EXPECT_EQ(off.submitted, 0u);
        for (const bool occlusion : {false, true}) {
            const Run on = run({true, 0, 0, occlusion, true, true}, msaa, ao);
            if (!on.submitted) GTEST_SKIP() << "no GPU culling on this device";
            ASSERT_EQ(on.images.size(), off.images.size());
            for (size_t i = 0; i < off.images.size(); ++i)
                EXPECT_EQ(on.images[i].rgb, off.images[i].rgb) << "frame " << i << " msaa " << msaa << " occlusion " << occlusion;
            EXPECT_EQ(on.submitted, 36 * n * n * 2 + 2);
            EXPECT_LT(on.hidden, on.submitted * 3 / 5); // back faces go
            if (occlusion && ao != AmbientOcclusion::Off) EXPECT_LE(on.hidden, 2u); // only the wall is left
        }
    }
}

// A flat wall seen head-on far from the world origin: its clusters' nearest depth is the depth they drew themselves, to
// the rounding of coordinates of 30000 units. The occlusion test must not find the wall hidden behind itself: the pre-pass
// wrote its depth, so the colour pass would leave a hole.
TEST(VulkanRenderer, GpuCullingKeepsFarFlatWallSeenHeadOn) {
    constexpr uint32_t n = 48;
    const glm::vec3 at(31234.5f, -28765.25f, 9876.75f);
    ou::scene::SceneData scene;
    ou::scene::MeshData& m = scene.meshes.emplace_back();
    for (uint32_t i = 0; i <= n; ++i)
        for (uint32_t j = 0; j <= n; ++j) {
            ou::scene::Vertex& v = m.vertices.emplace_back();
            v.position[0] = at.x, v.position[1] = at.y + (float(i) / n - 0.5f) * 6000, v.position[2] = at.z + (float(j) / n - 0.5f) * 6000;
            v.normal[0] = -1, v.color = 0xFF000000u | (40 + i * 4) | (40 + j * 4) << 8 | 0x800000u;
        }
    for (uint32_t i = 0; i < n; ++i)
        for (uint32_t j = 0; j < n; ++j) {
            const uint32_t k = i * (n + 1) + j;
            m.indices.insert(m.indices.end(), {k, k + n + 1, k + n + 2, k, k + n + 2, k + 1});
        }
    for (int c = 0; c < 4; ++c) m.transform[c * 5] = 1;
    m.submeshes.push_back({0, uint32_t(m.indices.size()), 0});
    m.submeshes[0].doubleSided = true;

    std::string skip;
    auto run = [&](const ou::render::Culling& culling) {
        std::vector<ou::render::Image> images;
        VkWindow v;
        if (!v.skip.empty()) { skip = v.skip; return images; }
        v.r->upload(scene);
        ou::render::FrameOptions o;
        o.ao = ou::render::AmbientOcclusion::Cortao, o.culling = culling;
        for (int f = 0; f < 240; ++f) {
            // 60 .. 9700 units away. The tiny turns bring the large y and z into the depth's rounding without tilting the
            // wall by a depth step.
            const float d = 60.0f * std::pow(1.09f, float(f / 4));
            v.cam.position = at + glm::vec3(-d, 3.0f * float(f % 7), 2.0f * float(f % 5));
            v.cam.yaw = 1.7e-5f * float(f % 11 - 5), v.cam.pitch = 2.3e-5f * float(f % 13 - 6);
            images.push_back(v.frame(o));
        }
        return images;
    };
    const auto off = run({});
    if (!skip.empty()) GTEST_SKIP() << skip;
    const auto on = run({true, 0, 0, true, true, true});
    ASSERT_EQ(on.size(), off.size());
    for (size_t i = 0; i < off.size(); ++i) {
        size_t bad = 0;
        for (size_t p = 0; p < off[i].rgb.size(); ++p) bad += on[i].rgb[p] != off[i].rgb[p];
        EXPECT_EQ(bad, 0u) << "frame " << i;
    }
}

// An open wall far from the world origin has nothing to occlude it: the rays start from a point rebuilt from the depth,
// whose rounding there (~10 units) must not put them behind the wall (l2_cliffclimb: cliff faces black for one frame while
// the camera turned). Each frame starts without history, which would average the bad ones away.
TEST(VulkanRenderer, RayTracedAoLeavesFarOpenWallLit) {
    VkWindow v;
    if (!v.skip.empty()) GTEST_SKIP() << v.skip;
    if (!v.r->rtStatus().supported) GTEST_SKIP() << "no ray tracing: " << v.r->rtStatus().reason;
    ou::scene::SceneData scene = ou::scene::makePlaceholderScene();
    ou::scene::MeshData wall;
    const float x = -27000.0f, y = -14700.0f;
    for (const auto& c : {std::array{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}})
        wall.vertices.push_back({{x, y - 20000.0f * c[0], 15000.0f * c[1]}, {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f}});
    wall.indices = {0, 1, 2, 0, 2, 3};
    wall.submeshes = {{0, 6}};
    wall.submeshes[0].doubleSided = true;
    scene.meshes = {wall};
    EXPECT_TRUE(v.r->upload(scene).empty());
    ou::render::FrameOptions off = enhanced(ou::render::RayTracing::Full), on = off;
    off.msaa = on.msaa = 1;
    off.rtGi = on.rtGi = false;
    on.ao = ou::render::AmbientOcclusion::Rt;
    v.cam.nearZ = 5.0f;
    for (int i = 0; i < 200; ++i) {
        v.cam.position = {-34749.2f + 3.7f * float(i), -14716.0f + (i % 2 ? 600.0f : 0.0f), 200.0f + 1.3f * float(i)};
        v.cam.yaw = 0.004f * float(i - 100), v.cam.pitch = 0.0f;
        const ou::render::Image open = blocks(v.frame(off)), ao = blocks(v.frame(on));
        int darkest = 0;
        for (size_t k = 0; k < ao.rgb.size(); ++k) darkest = std::max(darkest, int(open.rgb[k]) - int(ao.rgb[k]));
        EXPECT_GT(brightness(open), 0u);
        EXPECT_LE(darkest, 30) << "frame " << i; // one-frame ray noise: at most 12; a wall behind itself: ~100
    }
}

// A ridged object the camera travels with looks the same every frame, so its ray-traced AO must settle: the history has to
// follow the mesh (Lara's skin flickered in dark blotches while she moved: only the camera's motion was reprojected).
TEST(VulkanRenderer, RayTracedAoFollowsMovingMesh) {
    VkWindow v;
    if (!v.skip.empty()) GTEST_SKIP() << v.skip;
    if (!v.r->rtStatus().supported || !v.r->fsrSupported()) GTEST_SKIP() << "no ray tracing or no FSR";
    ou::scene::SceneData scene = ou::scene::makePlaceholderScene();
    ou::scene::MeshData ridges; // vertical folds, 120 units apart and 60 deep
    for (int i = -12; i < 12; ++i)
        for (const float side : {-1.0f, 1.0f}) {
            const uint32_t b = uint32_t(ridges.vertices.size());
            const float y0 = 60.0f * float(2 * i) + (side > 0 ? 60.0f : 0.0f), x0 = side > 0 ? 60.0f : 0.0f, x1 = 60.0f - x0;
            const std::array<float, 3> n{-0.7071f, side * 0.7071f, 0.0f};
            for (const auto& c : {std::array{x0, y0, -600.0f}, {x1, y0 + 60.0f, -600.0f}, {x1, y0 + 60.0f, 600.0f}, {x0, y0, 600.0f}})
                ridges.vertices.push_back({{c[0], c[1], c[2]}, {n[0], n[1], n[2]}, {0.0f, 0.0f}});
            ridges.indices.insert(ridges.indices.end(), {b, b + 1, b + 2, b, b + 2, b + 3});
        }
    ridges.submeshes = {{0, uint32_t(ridges.indices.size())}};
    ridges.submeshes[0].doubleSided = true;
    scene.meshes = {ridges};
    EXPECT_TRUE(v.r->upload(scene).empty());
    ou::render::FrameOptions o = enhanced(ou::render::RayTracing::Full);
    o.msaa = 1, o.sharpness = 0, o.rtGi = false, o.fsrQuality = 0;
    o.upscaler = ou::render::Upscaler::Fsr;
    o.ao = ou::render::AmbientOcclusion::Rt;
    o.rtProfile = ou::render::RtProfile::HighRefresh;
    // Mean change between consecutive frames (16x16 blocks), travelling `step` units a frame.
    auto unrest = [&](float step) {
        ou::render::Image last;
        double sum = 0;
        for (int i = 0; i < 48; ++i) {
            std::vector<ou::scene::Vertex> moved = ridges.vertices;
            for (auto& p : moved) p.position[1] += step * float(i);
            EXPECT_TRUE(v.r->updateVertices(0, moved));
            v.cam.position = {-700.0f, step * float(i), 0.0f};
            v.cam.yaw = v.cam.pitch = 0.0f;
            const ou::render::Image img = blocks(v.frame(o));
            if (i >= 24) sum += meanAbsDiff(img, last) / 24;
            last = img;
        }
        return sum;
    };
    const double still = unrest(0.0f), moving = unrest(47.0f);
    EXPECT_LT(moving, 2.0 * still + 0.1); // measured: 0.16 / 0.06; following the camera alone 1.48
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

// PCFeedbackEffect feeds back the previous frame (tru.exe 0x509630 cdc::PCRenderDevice::EndFrame -> 0x51A2E0 PCFeedbackEffect_CopyFrame copy, 0x51A530 cdc::PCFeedbackEffect::EffectDrawable::EffectDrawable draw): nothing on the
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

// FSR 4.1 INT8 draws the scene FSR 3.1 draws (colour path, orientation, motion and depth inputs), with frame generation and at
// every quality mode, and an odd output size, which the network cannot do, runs FSR 3.1 until the window is even again.
TEST(VulkanRenderer, Fsr4MatchesFsr3AndFallsBack) {
    VkWindow v;
    if (!v.skip.empty()) GTEST_SKIP() << v.skip;
    if (!v.r->fsr4Supported()) GTEST_SKIP() << "no FSR 4 on this device";
    EXPECT_TRUE(v.r->upload(ou::scene::makePlaceholderScene()).empty());
    ou::render::FrameOptions o = enhanced();
    o.sharpness = 0;
    const ou::render::Image native = blocks(v.frame(o));
    auto settle = [&] {
        ou::render::Image img;
        for (int i = 0; i < 16; ++i) img = v.frame(o);
        return blocks(img);
    };
    auto active = [&](const char* version) { return v.r->upscalerSummary().find(version) != std::string::npos; };
    for (const int quality : {0, 1, 2, 3, 4}) {
        o.fsrQuality = quality, o.frameGeneration = quality == 1;
        o.upscaler = ou::render::Upscaler::Fsr;
        const ou::render::Image fsr3 = settle();
        EXPECT_TRUE(active("FSR 3.1")) << v.r->upscalerSummary();
        o.upscaler = ou::render::Upscaler::Fsr4;
        const ou::render::Image fsr4 = settle();
        EXPECT_TRUE(active("FSR 4.1.2 INT8")) << v.r->upscalerSummary();
        EXPECT_LT(meanAbsDiff(fsr4, fsr3), 2.0) << quality; // measured: at most 1.3; without the non-linear colour flag 2.1-2.7
        EXPECT_LT(meanAbsDiff(fsr4, native), 2.0) << quality;
    }
    auto resize = [&](int w, int h) {
        SDL_SetWindowSize(v.w, w, h);
        SDL_SyncWindow(v.w);
        SDL_PumpEvents();
        settle();
    };
    resize(321, 241);
    EXPECT_TRUE(active("FSR 3.1") && active("even output size")) << v.r->upscalerSummary();
    resize(322, 242);
    EXPECT_TRUE(active("FSR 4.1.2 INT8")) << v.r->upscalerSummary();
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
