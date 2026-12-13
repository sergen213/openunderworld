// --self-test-hair / --benchmark-hair (HairTest.hpp). Lara's outfit model (hair::LaraGroom source) is drawn at the origin
// by the game's renderer; scripted root motion moves its world matrix, hair::Controller turns it into hair::Frame exactly as
// main.cpp does, and the strands are read back (Renderer::hairReadback, tests only) and compared with the CPU reference
// (hair::RefSolver, run in lockstep on the same frame sequence). Tolerances and their reasons: docs/hair/TEST_RESULTS.md.
#include "app/game/HairTest.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <mutex>
#include <numbers>
#include <thread>

#include <SDL3/SDL.h>
#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>
#include <unistd.h>

#include "anim/Anim.hpp"
#include "cdc/Cdc.hpp"
#include "formats/Formats.hpp"
#include "hair/Binding.hpp"
#include "hair/Controller.hpp"
#include "hair/Groom.hpp"
#include "hair/LaraGroom.hpp"
#include "hair/Legacy.hpp"
#include "hair/RefSolver.hpp"
#include "platform/Sdl.hpp"
#include "render/Renderer.hpp"

namespace ou::app::hairtest {

namespace {

using json = nlohmann::json;
constexpr int kExitSkip = 77;
constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kMeter = 316.056f; // game units per metre

// Tolerances (docs/hair/TEST_RESULTS.md "Tolerances"), game units unless stated.
constexpr float kTolRoot = 0.01f;         // GPU root vs CPU skinning of the rest root (float rounding at ~5000 units)
constexpr float kTolStretchWalk = 0.03f;  // segment extension, walking (RefSolver: 2 % strain limit + final contact push)
constexpr float kTolStretchHard = 0.05f;  // segment extension, spin / sprint stop (GPU_SIMULATION.md extreme motion)
constexpr float kTolPenetration = 0.1f;   // movable point inside a collider beyond its margin
constexpr float kTolParity = 0.05f;       // GPU vs RefSolver per point (parity harness: 0.01 over 151 substeps; longer runs)
constexpr float kTolFrameRate = 0.25f;    // 30/60/144 vs 240 fps after 1 s (RefSolver: 0.1 + GPU float slack)
constexpr float kTolResetBind = 64.0f;    // every point near its new bind position right after a reset
constexpr float kSpeedSlack = 1.05f;      // x RefSolver::Options::maxSpeed for movable points between frames
constexpr float kBudgetMs[] = {0, 0.30f, 0.50f, 0.80f, 1.30f, 2.50f, 0}; // spec §28 upper targets at 4K, by hair::Quality

// ---- stderr tap: counts the Vulkan debug messenger's "[vk error]" / "[vk warn]" lines, passing everything through ----
class StderrTap {
public:
    bool start() {
        int fds[2];
        if (pipe(fds) != 0) return false;
        std::fflush(stderr);
        saved_ = dup(2);
        dup2(fds[1], 2);
        close(fds[1]);
        reader_ = std::thread([this, in = fds[0]] {
            char buf[4096];
            std::string line;
            for (ssize_t n; (n = read(in, buf, sizeof buf)) > 0;) {
                [[maybe_unused]] ssize_t w = write(saved_, buf, size_t(n));
                for (ssize_t i = 0; i < n; ++i) {
                    if (buf[i] != '\n') { line += buf[i]; continue; }
                    const bool err = line.starts_with("[vk error]");
                    if (err || line.starts_with("[vk warn]")) {
                        ++(err ? errors : warnings);
                        std::lock_guard lock(mutex_);
                        if (first_.size() < 8) first_.push_back(line.substr(0, 300));
                    }
                    line.clear();
                }
            }
            close(in);
        });
        return true;
    }
    void stop() {
        if (saved_ < 0) return;
        std::fflush(stderr);
        dup2(saved_, 2); // the pipe's last writer goes away: the reader sees EOF
        reader_.join();
        close(saved_);
        saved_ = -1;
    }
    ~StderrTap() { stop(); }
    std::vector<std::string> first() {
        std::lock_guard lock(mutex_);
        return first_;
    }
    std::atomic<int> errors{0}, warnings{0};

private:
    int saved_ = -1;
    std::thread reader_;
    std::mutex mutex_;
    std::vector<std::string> first_;
};

std::string cpuName() {
    std::ifstream in("/proc/cpuinfo");
    for (std::string l; std::getline(in, l);)
        if (l.starts_with("model name")) return l.substr(l.find(':') + 2);
    return "";
}

json hardware(const render::Renderer* r, const std::string& backend) {
    json h = {{"cpu", cpuName()}, {"renderer", backend}, {"description", r ? r->description() : ""}};
    if (r && backend == "vulkan") { // "Vulkan 1.3.x | device | driver | ..."
        std::vector<std::string> parts;
        const std::string d = r->description();
        for (size_t at = 0, next; at <= d.size(); at = next + 3) {
            next = d.find(" | ", at);
            if (next == std::string::npos) next = d.size();
            parts.push_back(d.substr(at, next - at));
        }
        if (parts.size() > 2) h["api"] = parts[0], h["gpu"] = parts[1], h["driver"] = parts[2];
    }
    return h;
}

json graphicsJson(const config::GraphicsSettings& g, int width, int height) {
    return {{"hair", std::string(config::kHairQualities[size_t(g.hair) % config::kHairQualities.size()])},
            {"resolution", {width, height}}, {"msaa", g.msaa}, {"rt", g.rt}, {"fsr", g.fsr}, {"frame_generation", false},
            {"vsync", false}, {"hair_thickness", g.hairThickness}, {"hair_collision", g.hairCollision ? "sdf" : "capsules"},
            {"hair_transparency", g.hairTransparency ? "blended" : "opaque"},
            {"hair_shadows", g.hairShadows == 0 ? "off" : g.hairShadows == 1 ? "map" : "deep"}, {"hair_rt", g.hairRt},
            {"hair_budget_ms", g.hairBudgetMs}};
}

bool finite(glm::vec4 p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && std::isfinite(p.w); }

// The preset a quality draws (the Controller's mapping: by Preset::quality, adaptive = high's).
const hair::Preset* presetFor(const hair::Groom& g, int quality) {
    const int q = quality == int(hair::Quality::Adaptive) ? int(hair::Quality::High) : quality;
    for (const auto& p : g.presets)
        if (p.quality == q) return &p;
    return nullptr;
}

// Cuts every per-guide array of `g` to its first `n` guides (LOD = guide prefix, Groom.hpp).
void keepGuides(hair::Group& g, uint32_t n) {
    g.restPositions.resize(size_t(n) * g.pointsPerStrand);
    g.influenceCount.resize(n);
    g.influenceBone.resize(size_t(n) * hair::kMaxInfluences);
    g.influenceWeight.resize(size_t(n) * hair::kMaxInfluences);
    if (!g.rootTriangle.empty()) g.rootTriangle.resize(n);
    if (!g.rootBarycentric.empty()) g.rootBarycentric.resize(n);
    if (!g.strandUV.empty()) g.strandUV.resize(n);
    g.followRootOffsets.resize(size_t(n) * g.followPerGuide);
}

// ---- CPU reference: one RefSolver per drawn group on the first kRefGuides guides of its LOD prefix ----------------
// Guides are simulated independently (each strand only meets the colliders), so a guide prefix is an exact reference for
// those guides; the full-groom CPU solve costs ~0.4 s per frame in a Debug build.
constexpr uint32_t kRefGuides = 48;
struct Reference {
    int quality = -1;
    hair::Groom groom;                 // groups cut to their LOD prefix (the readback layout; indices kept for collider masks)
    std::vector<uint32_t> groups;      // drawn group indices, readback order
    std::vector<size_t> offset;        // per drawn group: first point in the readback
    std::vector<uint32_t> refGuides;   // per drawn group: guides the solver runs (prefix)
    std::vector<hair::RefSolver> solvers;
    size_t points = 0;                 // readback points (all drawn guides)

    bool build(const hair::Groom& src, const hair::Frame& f) {
        *this = {};
        const hair::Preset* p = presetFor(src, int(f.quality));
        if (!p) return false;
        quality = int(f.quality);
        groom = src;
        hair::Groom sub = src;
        for (uint32_t gi = 0; gi < groom.groups.size(); ++gi) {
            auto& g = groom.groups[gi];
            if (g.minQuality > p->quality) continue;
            const uint32_t n = hair::lodGuides(g, *p), k = std::min(n, kRefGuides);
            keepGuides(g, n);
            keepGuides(sub.groups[gi], k);
            if (f.iterations > 0) sub.groups[gi].sim.localIterations = f.iterations; // Frame::iterations overrides localIterations only
            hair::RefSolver::Options o;
            o.simRate = f.simRate;
            o.follow = uint32_t(f.strandsPerGuide);
            hair::RefSolver s;
            if (!s.init(sub, gi, o)) return false;
            groups.push_back(gi);
            offset.push_back(points);
            refGuides.push_back(k);
            solvers.push_back(std::move(s));
            points += g.restPositions.size();
        }
        return !groups.empty();
    }
    void step(float dt, std::span<const glm::mat4> worldPalette, const hair::Instance& in) {
        const hair::SimEnv env{in.wind, in.waterFlow, in.wetness, in.submersion, in.waterSurfaceZ};
        for (auto& s : solvers) {
            if (in.reset) s.reset();
            s.step(dt, worldPalette, env);
        }
    }
    // The reference guides' positions and the readback's matching points, both in group order.
    std::vector<glm::vec4> positions() const {
        std::vector<glm::vec4> out;
        for (const auto& s : solvers) out.insert(out.end(), s.positions().begin(), s.positions().end());
        return out;
    }
    std::vector<glm::vec4> matching(const std::vector<glm::vec4>& readback) const {
        std::vector<glm::vec4> out;
        for (size_t k = 0; k < solvers.size(); ++k)
            out.insert(out.end(), readback.begin() + ptrdiff_t(offset[k]), readback.begin() + ptrdiff_t(offset[k] + solvers[k].positions().size()));
        return out;
    }
};

// What one frame did.
struct Sample {
    const hair::Frame* frame = nullptr; // this frame's input (valid until the next frame); nullptr = original hair
    hair::Instance instance;            // its Lara instance (copied)
    hair::Status status;                // the renderer's report after drawing it
    bool readback = false;              // positions holds this frame's strands in the agreed layout
    float dt = 0;
};

// Checks over frames of GPU readback (each a max / min over every checked frame).
struct Metrics {
    int frames = 0, readbackFrames = 0, activeFrames = 0, resetFrames = 0, nonFinite = 0, layoutMismatch = 0;
    float stretch = 0, rootError = 0, penetration = 0, parity = 0, speed = 0, bindDistance = 0;
    json toJson() const {
        return {{"frames", frames}, {"active_frames", activeFrames}, {"readback_frames", readbackFrames},
                {"reset_frames", resetFrames}, {"non_finite_frames", nonFinite}, {"layout_mismatch_frames", layoutMismatch},
                {"max_stretch", stretch}, {"max_root_error", rootError}, {"deepest_penetration", penetration},
                {"max_gpu_cpu_diff", parity}, {"max_point_speed", speed}, {"max_bind_distance_after_reset", bindDistance}};
    }
};

class Harness {
public:
    explicit Harness(const Request& r) : req_(r), gfx_(r.gfx) {
        if (gfx_.hair == int(hair::Quality::Original)) gfx_.hair = int(hair::Quality::High); // the quality under test
    }

    // ---- setup -------------------------------------------------------------------------------------------------------
    // Game data + groom; throws on failure (asset tests report it).
    void loadAssets() {
        bigfile_ = std::make_unique<cdc::BigfileSet>(req_.gameDir, req_.specMask);
        outfit_ = hair::laraOutfits().front();
        base_ = formats::loadDrmScene(*bigfile_, "pc-w\\" + outfit_ + ".drm");
        for (const auto& sk : base_.skeletons)
            if (sk.bones.size() > hair::kHairBoneLast) {
                for (const auto& p : anim::bindPositions(sk)) boneBind_.push_back(p);
                break;
            }
        if (boneBind_.empty()) throw std::runtime_error(outfit_ + ": no skeleton with the hair chain bones");
        const auto t0 = std::chrono::steady_clock::now();
        if (!req_.groom.empty()) {
            groom_ = hair::loadFile(req_.groom.string());
            bindErrors_ = hair::bindToSkeleton(groom_, boneBind_);
        } else {
            groom_ = hair::generateLaraGroom(hair::loadLaraHairSource(*bigfile_, outfit_));
        }
        groomMs_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        groomVersion_ = groom_.contentHash();
        palette_.assign(std::max<size_t>(groom_.skeletonBones, boneBind_.size()), glm::mat4(1));
        legacyMaterials_ = hair::legacyHairMaterials(base_.meshes);
    }

    // Window + renderer; false = not runnable (why in `error`). Sets the renderer's timing env first.
    bool openRenderer(std::string& error) {
        setenv("OU_VK_PRESENT_STATS", "1", 0); // GPU pass timestamps -> hair::Status times (read at construction)
        std::string note;
        renderer_ = render::selectRenderer(req_.renderer.empty() ? "vulkan" : req_.renderer, render::createBackend, backend_, note, error);
        if (!renderer_) return false;
        window_.reset(SDL_CreateWindow("OpenUnderworld hair test", req_.width, req_.height,
                                       SDL_WindowFlags(renderer_->windowFlags()) | SDL_WINDOW_HIGH_PIXEL_DENSITY));
        if (!window_) { error = std::string("SDL_CreateWindow: ") + SDL_GetError(); return false; }
        if (!renderer_->init(window_.get(), error)) return false;
        renderer_->setVsync(false);
        int w = req_.width, h = req_.height;
        SDL_GetWindowSizeInPixels(window_.get(), &w, &h);
        viewport_ = {w, h};
        renderer_->resize(viewport_);
        built_ = std::nullopt;
        return true;
    }
    void closeRenderer() {
        if (renderer_) renderer_->shutdown();
        renderer_.reset();
        window_.reset();
    }

    // ---- one frame ---------------------------------------------------------------------------------------------------
    Sample step(float dt) {
        gameTime_ += dt;
        const bool rt = gfx_.rt != 0 && renderer_->rtStatus().supported;
        ctl_.configure(gfx_, rt);
        const bool available = hairAvailable();
        rebuildIfNeeded(available ? hair::LegacyMode::ShadowOnly : hair::LegacyMode::Visible);
        skinBody();
        const hair::Frame* f = nullptr;
        if (available) {
            ctl_.setGroom(&groom_, groomVersion_);
            ctl_.feedback(renderer_->hairStatus());
            hair::Inputs in;
            in.palette = palette_;
            in.toWorld = toWorld_;
            in.levelLoads = levelLoads, in.respawns = respawns, in.sceneBuilds = sceneBuilds_;
            in.outfit = outfit_;
            in.wetness = wetness;
            in.head = head();
            in.waterSurfaceZ = waterSurfaceZ;
            in.wind = wind;
            f = ctl_.frame(in, gameTime_);
        } else {
            ctl_.requestReset(); // as main.cpp: the next enabled frame starts from the bind shape
        }
        render::FrameOptions fo;
        fo.msaa = gfx_.msaa, fo.shadows = gfx_.shadows, fo.hdr = gfx_.hdr, fo.fxaa = gfx_.fxaa;
        fo.rt = render::RayTracing(gfx_.rt), fo.rtRays = gfx_.rtRays, fo.rtProfile = render::RtProfile(gfx_.rtProfile);
        fo.ao = render::AmbientOcclusion(gfx_.ao), fo.aoSamples = gfx_.aoSamples;
        fo.tonemap = render::Tonemap(gfx_.tonemap), fo.brightness = gfx_.brightness;
        fo.time = gameTime_;
        fo.hair = f;
        renderer_->drawFrame(camera(), viewport_, fo);
        renderer_->present();
        SDL_PumpEvents();

        Sample s;
        s.dt = dt;
        s.frame = f;
        if (f && !f->instances.empty()) s.instance = f->instances[0];
        s.status = renderer_->hairStatus();
        everActive_ = everActive_ || s.status.active;
        if (f && useReference) {
            if (ref_.quality != int(f->quality) && !ref_.build(groom_, *f)) ref_ = {};
            if (ref_.quality >= 0) {
                worldPalette_.resize(palette_.size());
                for (size_t b = 0; b < palette_.size(); ++b) worldPalette_[b] = toWorld_ * palette_[b];
                ref_.step(dt, worldPalette_, s.instance);
            }
        } else {
            ref_ = {};
        }
        positions_.clear();
        if (f && renderer_->hairReadback(positions_)) {
            readbackEver_ = true;
            s.readback = ref_.quality >= 0 && positions_.size() == ref_.points;
            layoutMismatch_ = !s.readback;
        } else {
            layoutMismatch_ = false;
        }
        return s;
    }

    // Accumulates the strand checks of frame `s` into `m` (prevPos: the previous frame's readback, for speeds).
    void check(const Sample& s, Metrics& m, std::vector<glm::vec4>& prevPos, bool bindCheck = false) {
        ++m.frames;
        m.activeFrames += s.status.active;
        m.resetFrames += s.instance.reset;
        if (layoutMismatch_) ++m.layoutMismatch;
        if (!s.readback) { prevPos.clear(); return; }
        ++m.readbackFrames;
        bool fin = true;
        for (const auto& p : positions_) fin = fin && finite(p);
        if (!fin) { ++m.nonFinite; prevPos.clear(); return; }
        for (size_t k = 0; k < ref_.groups.size(); ++k) {
            const auto& g = ref_.groom.groups[ref_.groups[k]];
            const auto& sol = ref_.solvers[k];
            const auto ref = sol.positions(); // the first refGuides[k] guides
            const uint32_t pps = g.pointsPerStrand, guides = g.guideCount();
            const float margin = sol.uniforms().shape3.z;
            const size_t base = ref_.offset[k];
            for (uint32_t gd = 0; gd < guides; ++gd) {
                const size_t o = base + size_t(gd) * pps, r = size_t(gd) * pps;
                const glm::vec3 root = hair::skinPoint(g, gd, glm::vec3(g.restPositions[r]), worldPalette_);
                m.rootError = std::max(m.rootError, glm::length(glm::vec3(positions_[o]) - root));
                for (uint32_t i = 0; i < pps; ++i) {
                    const glm::vec4 p = positions_[o + i];
                    if (gd < ref_.refGuides[k]) m.parity = std::max(m.parity, glm::length(glm::vec3(p) - glm::vec3(ref[r + i])));
                    if (bindCheck) {
                        const glm::vec3 b = hair::skinPoint(g, gd, glm::vec3(g.restPositions[r + i]), worldPalette_);
                        m.bindDistance = std::max(m.bindDistance, glm::length(glm::vec3(p) - b));
                    }
                    if (i + 1 < pps && (p.w > 0 || positions_[o + i + 1].w > 0)) {
                        const float l = glm::length(glm::vec3(positions_[o + i + 1]) - glm::vec3(p));
                        const float rest = glm::length(glm::vec3(g.restPositions[r + i + 1]) - glm::vec3(g.restPositions[r + i]));
                        m.stretch = std::max(m.stretch, l / rest - 1.0f);
                    }
                    if (p.w <= 0) continue;
                    if (!prevPos.empty() && !s.instance.reset && s.dt > 0)
                        m.speed = std::max(m.speed, glm::length(glm::vec3(p) - glm::vec3(prevPos[o + i])) / s.dt);
                    for (const auto& c : sol.capsules()) {
                        const glm::vec3 a(c.a), b(c.b), x(p), seg = b - a;
                        const float len2 = glm::dot(seg, seg);
                        const float t = len2 > 0 ? std::clamp(glm::dot(x - a, seg) / len2, 0.0f, 1.0f) : 0.0f;
                        m.penetration = std::min(m.penetration, glm::length(x - (a + t * seg)) - c.a.w - margin);
                    }
                }
            }
        }
        prevPos = positions_;
    }

    // Runs `seconds` at `hz` with the world matrix motion(t) (t from the sequence start); calls `each` after every frame.
    void run(float seconds, float hz, const std::function<glm::mat4(float)>& motion, const std::function<void(const Sample&)>& each) {
        const int frames = std::min(int(std::lround(seconds * hz)), maxRunFrames);
        for (int i = 1; i <= frames; ++i) {
            if (motion) toWorld_ = motion(float(i) / hz);
            const Sample s = step(1.0f / hz);
            if (each) each(s);
        }
    }

    // ---- state the tests drive ---------------------------------------------------------------------------------------
    config::GraphicsSettings& gfx() { return gfx_; }
    hair::Controller& controller() { return ctl_; }
    render::Renderer& renderer() { return *renderer_; }
    const std::string& backend() const { return backend_; }
    const hair::Groom& groom() const { return groom_; }
    const std::vector<std::string>& bindErrors() const { return bindErrors_; }
    size_t skeletonBones() const { return boneBind_.size(); }
    double groomMs() const { return groomMs_; }
    const std::string& outfit() const { return outfit_; }
    const std::vector<glm::vec4>& positions() const { return positions_; }
    const Reference& reference() const { return ref_; }
    bool readbackEver() const { return readbackEver_; }
    bool everActive() const { return everActive_; }
    hair::LegacyMode builtLegacy() const { return built_.value_or(hair::LegacyMode::Visible); }
    size_t legacyMaterialCount() const { return legacyMaterials_.size(); }
    int shadowOnlyHairSubmeshes() const { return shadowOnlyCount_; }
    void setWorld(const glm::mat4& m) { toWorld_ = m; }
    void rebuildScene() { built_ = std::nullopt; } // a Lara scene rebuild (checkpoint load): the next frame uploads again

    // main.cpp's rule (hairAvailable / hairLegacyMode): the quality asks for strands and the renderer can draw them.
    bool hairAvailable() const {
        if (gfx_.hair == int(hair::Quality::Original)) return false;
        const auto hs = renderer_->hairStatus();
        return hs.supported && hs.reason.empty();
    }
    glm::vec3 head() const { return glm::vec3(toWorld_ * glm::vec4(boneBind_[hair::Controller::kHeadBone], 1)); }

    float wetness = 0, waterSurfaceZ = -1e30f;
    glm::vec3 wind{0};
    // Strand hair inactive: the strand checks skip anyway, so motion sequences shrink to a few frames (Controller-level
    // checks still run; the report says so).
    int maxRunFrames = 1 << 30;
    bool useReference = true; // the benchmark times the game's work only
    uint64_t levelLoads = 1;
    uint32_t respawns = 0;

private:
    void rebuildIfNeeded(hair::LegacyMode mode) {
        if (built_ == mode) return;
        scene::SceneData sc = base_;
        shadowOnlyCount_ = 0;
        if (mode != hair::LegacyMode::Visible)
            for (auto& m : sc.meshes) {
                hair::stripLegacyHair(m, mode, legacyMaterials_); // ShadowOnly keeps every submesh
                for (const auto& sm : m.submeshes) shadowOnlyCount_ += sm.shadowOnly;
            }
        renderer_->upload(sc);
        built_ = mode;
        ++sceneBuilds_; // as StreamedScene::build in main.cpp: the Controller resets on a Lara rebuild
        skinnedWith_.reset();
    }
    // Rigid "skinning" of the bind-pose body to the world matrix (the palette is the bind pose), as LaraMeshes::pose does.
    void skinBody() {
        if (skinnedWith_ && *skinnedWith_ == toWorld_) return;
        const glm::mat3 r(toWorld_);
        std::vector<scene::Vertex> v;
        for (size_t i = 0; i < base_.meshes.size(); ++i) {
            v = base_.meshes[i].vertices;
            for (auto& x : v) {
                const glm::vec3 p = glm::vec3(toWorld_ * glm::vec4(x.position[0], x.position[1], x.position[2], 1));
                const glm::vec3 n = r * glm::vec3(x.normal[0], x.normal[1], x.normal[2]);
                const glm::vec3 t = r * glm::vec3(x.tangent[0], x.tangent[1], x.tangent[2]);
                const glm::vec3 b = r * glm::vec3(x.binormal[0], x.binormal[1], x.binormal[2]);
                for (int k = 0; k < 3; ++k) x.position[k] = p[k], x.normal[k] = n[k], x.tangent[k] = t[k], x.binormal[k] = b[k];
            }
            renderer_->updateVertices(i, v);
        }
        skinnedWith_ = toWorld_;
    }
    // Behind and to the right of her head (she faces -Y), following her position, not her turn: hair fills the view.
    render::Camera camera() const {
        const glm::vec3 target = glm::vec3(toWorld_[3]) + boneBind_[hair::Controller::kHeadBone] - glm::vec3(0, 0, 20);
        const glm::vec3 eye = target + glm::vec3(70, 120, 30);
        const glm::vec3 d = glm::normalize(target - eye);
        render::Camera c;
        c.position = eye;
        c.yaw = std::atan2(d.y, d.x);
        c.pitch = std::asin(d.z);
        c.verticalFovDeg = 50;
        c.nearZ = 2;
        return c;
    }

    const Request& req_;
    config::GraphicsSettings gfx_;
    std::unique_ptr<cdc::BigfileSet> bigfile_;
    std::string outfit_, backend_;
    scene::SceneData base_;
    std::vector<glm::vec3> boneBind_;
    hair::Groom groom_;
    uint64_t groomVersion_ = 0;
    std::vector<std::string> bindErrors_;
    double groomMs_ = 0;
    std::vector<glm::mat4> palette_, worldPalette_;
    std::vector<uint32_t> legacyMaterials_;
    platform::WindowPtr window_; // before the renderer: its surface dies first
    std::unique_ptr<render::Renderer> renderer_;
    render::Viewport viewport_{};
    std::optional<hair::LegacyMode> built_;
    std::optional<glm::mat4> skinnedWith_;
    int shadowOnlyCount_ = 0;
    uint64_t sceneBuilds_ = 0;
    hair::Controller ctl_;
    Reference ref_;
    std::vector<glm::vec4> positions_;
    glm::mat4 toWorld_{1};
    float gameTime_ = 0;
    bool readbackEver_ = false, everActive_ = false, layoutMismatch_ = false;
};

glm::mat4 pose(glm::vec3 p, float yaw) { return glm::rotate(glm::translate(glm::mat4(1), p), yaw, glm::vec3(0, 0, 1)); }

// ---- report ------------------------------------------------------------------------------------------------------------
struct Report {
    json tests = json::array();
    int fails = 0, skips = 0;
    // status: "pass" | "fail" | "skip"; details: why (a skip / failure), or warnings.
    void add(const std::string& id, const std::string& expected, const std::string& status, json actual, const std::string& details = "") {
        fails += status == "fail";
        skips += status == "skip";
        tests.push_back({{"id", id}, {"expected", expected}, {"actual", std::move(actual)}, {"status", status},
                         {"pass", status == "skip" ? json(nullptr) : json(status == "pass")}, {"details", details}});
        std::fprintf(stderr, "ou-game: hair test %-28s %s%s%s\n", id.c_str(), status.c_str(), details.empty() ? "" : ": ", details.c_str());
    }
};

// Why a test reading strands back cannot judge: "" = it can.
std::string gpuGate(Harness& h, const Metrics& m) {
    const auto st = h.renderer().hairStatus();
    if (!st.supported) return "strand hair unsupported (" + st.reason + ")";
    if (!st.reason.empty()) return "strand hair failed (" + st.reason + ")";
    if (!m.activeFrames) return "strand hair never active (see gpu.active)";
    if (m.layoutMismatch && !m.readbackFrames) return "readback layout differs from the reference (see gpu.readback)";
    if (!m.readbackFrames) return "readback unavailable";
    return "";
}

void judge(Report& rep, Harness& h, const std::string& id, const std::string& expected, const Metrics& m, bool ok,
           const std::string& failWhy, json extra = json::object()) {
    json actual = m.toJson();
    actual.update(extra);
    if (const std::string gate = gpuGate(h, m); !gate.empty()) return rep.add(id, expected, "skip", actual, gate);
    if (m.nonFinite) return rep.add(id, expected, "fail", actual, std::to_string(m.nonFinite) + " frames with non-finite positions");
    rep.add(id, expected, ok ? "pass" : "fail", actual, ok ? "" : failWhy);
}

std::string fmt(const char* f, double v) {
    char b[96];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

// ---- self-test --------------------------------------------------------------------------------------------------------
int selfTest(Harness& h, Report& rep, StderrTap& tap, json& out) {
    auto& gfx = h.gfx();
    const int quality = gfx.hair;
    const auto walk = [](float t) {
        return pose(glm::vec3(8.0f * std::sin(2 * kPi * 1.8f * t), -1.5f * kMeter * t, 4.0f * std::sin(2 * kPi * 3.6f * t)),
                    0.3f * std::sin(2 * kPi * 0.9f * t));
    };
    const int tapErrors0 = tap.errors;

    // GPU init / shaders: three frames at the quality under test.
    hair::Status st0 = h.renderer().hairStatus();
    rep.add("gpu.init", "Vulkan renderer reports strand hair supported with no error", st0.supported && st0.reason.empty() ? "pass"
            : h.backend() == "vulkan" ? "fail" : "skip",
            {{"supported", st0.supported}, {"reason", st0.reason}, {"renderer", h.backend()}},
            st0.supported ? st0.reason : "renderer " + h.backend() + ": " + st0.reason);
    Sample s;
    for (int i = 0; i < 3; ++i) s = h.step(1.0f / 60);
    const bool active = s.status.active;
    rep.add("gpu.active", "with a groom and quality " + std::string(config::kHairQualities[size_t(quality)]) +
                              ": the renderer simulated and drew strands (shaders + pipelines built, Status.active)",
            !st0.supported ? "skip" : active && s.status.reason.empty() ? "pass" : "fail",
            {{"active", active}, {"reason", s.status.reason}, {"guides", s.status.guides}, {"strands", s.status.strands},
             {"vertices", s.status.vertices}, {"bytes", s.status.bytes}, {"frame_sent", s.frame != nullptr}},
            !st0.supported ? "strand hair unsupported" : active ? "" : "Status.active false after 3 frames" + (s.status.reason.empty() ? std::string() : ": " + s.status.reason));
    if (!active) {
        h.maxRunFrames = 4;
        out["motion_frames_capped"] = "strand hair inactive: motion sequences cut to 4 frames (strand checks skip)";
    }
    {
        const bool rb = h.readbackEver();
        const size_t expect = h.reference().points;
        json a = {{"returned", rb}, {"points", h.positions().size()}, {"expected_points", expect}};
        if (!st0.supported || !active) rep.add("gpu.readback", "hairReadback returns the guide points of the drawn groups", "skip", a, "strand hair not active");
        else if (!rb) rep.add("gpu.readback", "hairReadback returns the guide points of the drawn groups", "skip", a, "readback unavailable");
        else rep.add("gpu.readback", "hairReadback returns the guide points of the drawn groups (sum of lodGuides x pointsPerStrand)",
                     s.readback ? "pass" : "fail", a, s.readback ? "" : "size differs from the reference layout");
    }

    // Legacy hair under strand hair: the cards leave the colour passes (ShadowOnly), cap and tie stay.
    {
        const bool avail = h.hairAvailable();
        const int n = h.shadowOnlyHairSubmeshes();
        const bool ok = avail ? h.builtLegacy() == hair::LegacyMode::ShadowOnly && n > 0 : h.builtLegacy() == hair::LegacyMode::Visible && n == 0;
        rep.add("legacy.hidden", avail ? "strand hair on: the original card submeshes are shadow-only (out of every colour pass)"
                                       : "strand hair unavailable: original hair cards visible",
                ok ? "pass" : "fail",
                {{"mode", int(h.builtLegacy())}, {"shadow_only_submeshes", n}, {"card_materials", h.legacyMaterialCount()}},
                ok ? "" : "legacy hair state does not match the hair state");
    }

    // Walking sway, 3 s at 60 fps: roots, finiteness, lengths, colliders, GPU vs CPU.
    h.controller().requestReset();
    Metrics walkM;
    std::vector<glm::vec4> prev;
    double timeSum = 0;
    int timed = 0;
    uint64_t bytesOn = 0;
    h.run(3, 60, walk, [&](const Sample& f) {
        h.check(f, walkM, prev);
        bytesOn = std::max(bytesOn, f.status.bytes);
        if (const float ms = f.status.simMs + f.status.drawMs + f.status.shadowMs; f.status.active && ms > 0) timeSum += ms, ++timed;
    });
    judge(rep, h, "sim.root_attachment", "every guide root within " + fmt("%.3f", kTolRoot) + " units of its CPU-skinned rest root",
          walkM, walkM.rootError <= kTolRoot, "root error " + fmt("%.4f", walkM.rootError));
    judge(rep, h, "sim.finite", "every position finite; movable point speed <= " + fmt("%.0f", 4740 * kSpeedSlack) + " units/s",
          walkM, walkM.speed <= 4740 * kSpeedSlack, "speed " + fmt("%.0f", walkM.speed));
    judge(rep, h, "sim.length", "segment extension < " + fmt("%.0f %%", kTolStretchWalk * 100) + " while walking", walkM,
          walkM.stretch < kTolStretchWalk, "stretch " + fmt("%.4f", walkM.stretch));
    judge(rep, h, "sim.collision", "no movable point deeper than " + fmt("%.2f", kTolPenetration) + " units inside a collider beyond its margin",
          walkM, walkM.penetration > -kTolPenetration, "penetration " + fmt("%.4f", walkM.penetration));
    judge(rep, h, "sim.parity", "GPU positions within " + fmt("%.3f", kTolParity) + " units of hair::RefSolver on the same frames",
          walkM, walkM.parity <= kTolParity, "max diff " + fmt("%.4f", walkM.parity));

    // Extreme motion: spin, sprint stop, teleport.
    auto extreme = [&](const char* id, const char* what, float seconds, const std::function<glm::mat4(float)>& m) {
        h.controller().requestReset();
        Metrics em;
        std::vector<glm::vec4> pp;
        h.run(seconds, 60, m, [&](const Sample& f) { h.check(f, em, pp); });
        judge(rep, h, id, std::string(what) + ": finite, extension < " + fmt("%.0f %%", kTolStretchHard * 100) + ", speed <= " +
                              fmt("%.0f", 4740 * kSpeedSlack) + " units/s, GPU vs CPU <= " + fmt("%.3f", kTolParity),
              em, em.stretch < kTolStretchHard && em.speed <= 4740 * kSpeedSlack && em.parity <= kTolParity,
              "stretch " + fmt("%.4f", em.stretch) + ", speed " + fmt("%.0f", em.speed) + ", diff " + fmt("%.4f", em.parity));
    };
    extreme("sim.stability.spin", "spin 4 rev/s for 2 s", 2, [](float t) { return pose(glm::vec3(0), 2 * kPi * 4 * t); });
    extreme("sim.stability.sprint_stop", "0 -> 8 m/s in 1 s, stop in one frame, hold 1 s", 2, [](float t) {
        const float v = 8 * kMeter, x = t < 1 ? 0.5f * v * t * t : 0.5f * v;
        return pose(glm::vec3(0, -x, 0), 0);
    });
    {
        h.controller().requestReset();
        Metrics tm, after;
        std::vector<glm::vec4> pp;
        h.run(1, 60, walk, [&](const Sample& f) { h.check(f, tm, pp); });
        const glm::mat4 far = pose(glm::vec3(3000, -2000, 400), 1.0f);
        h.setWorld(far);
        const Sample f = h.step(1.0f / 60);
        h.check(f, after, pp, true);
        const bool flag = f.instance.reset;
        rep.add("controller.teleport_reset", "a 3000-unit root jump sets Instance::reset (Controller::kTeleport = 600)",
                f.frame ? flag ? "pass" : "fail" : "skip", {{"reset", flag}}, f.frame ? "" : "no hair frame (strand hair unavailable)");
        judge(rep, h, "sim.stability.teleport", "after the jump every point within " + fmt("%.0f", kTolResetBind) +
                                                     " units of its new bind position, finite",
              after, after.bindDistance <= kTolResetBind, "bind distance " + fmt("%.1f", after.bindDistance));
    }

    // Frame-rate independence: the same 1 s of motion at 240/144/60/30 fps, readback after equal game time.
    {
        const auto m = [](float t) {
            return pose(glm::vec3(30.0f * std::sin(2 * kPi * 0.7f * t), -kMeter * t * t, 0), 0.8f * std::sin(2 * kPi * 0.5f * t));
        };
        std::vector<glm::vec4> gpuRef, cpuRef;
        json per = json::object();
        float worst = 0, worstCpu = 0;
        Metrics fm;
        for (float hz : {240.0f, 144.0f, 60.0f, 30.0f}) {
            h.controller().requestReset();
            h.setWorld(m(0));
            Sample last = h.step(1.0f / hz); // reset frame at t = 0
            h.run(1, hz, m, [&](const Sample& f) { last = f; });
            std::vector<glm::vec4> pp;
            h.check(last, fm, pp);
            const auto cpu = h.reference().positions();
            float d = -1, dc = -1;
            if (last.readback) {
                if (gpuRef.empty()) gpuRef = h.positions();
                d = 0;
                for (size_t i = 0; i < gpuRef.size(); ++i) d = std::max(d, glm::length(glm::vec3(h.positions()[i]) - glm::vec3(gpuRef[i])));
                worst = std::max(worst, d);
            }
            if (!cpu.empty()) {
                if (cpuRef.empty()) cpuRef = cpu;
                dc = 0;
                for (size_t i = 0; i < cpuRef.size() && i < cpu.size(); ++i) dc = std::max(dc, glm::length(glm::vec3(cpu[i]) - glm::vec3(cpuRef[i])));
                worstCpu = std::max(worstCpu, dc);
            }
            per[fmt("%.0f", hz)] = {{"gpu_diff_vs_240", d}, {"cpu_ref_diff_vs_240", dc}};
        }
        judge(rep, h, "sim.frame_rate_independence", "at sim " + std::to_string(gfx.hairSimRate) + " Hz the GPU state after 1 s at 144/60/30 fps within " +
                                                         fmt("%.2f", kTolFrameRate) + " units of 240 fps",
              fm, worst <= kTolFrameRate, "max diff " + fmt("%.4f", worst), {{"render_rates", per}, {"max_gpu_diff", worst}, {"max_cpu_ref_diff", worstCpu}});
    }

    // Continuous LOD: adaptive with the smallest budget shrinks the strand count without resets.
    {
        const auto saved = gfx;
        gfx.hair = int(hair::Quality::Adaptive), gfx.hairBudgetMs = 0.1f;
        Metrics lm;
        std::vector<glm::vec4> pp;
        float firstScale = -1, lastScale = 1;
        uint32_t lastStrands = ~0u, firstStrands = 0;
        bool scaleMonotonic = true, strandsMonotonic = true;
        int resetsAfterFirst = 0, n = 0;
        h.run(2, 60, walk, [&](const Sample& f) {
            ++n;
            h.check(f, lm, pp);
            if (!f.frame) return;
            if (n > 1 && f.instance.reset) ++resetsAfterFirst;
            const float sc = f.frame->lodScale;
            if (firstScale < 0) firstScale = sc;
            scaleMonotonic = scaleMonotonic && sc <= lastScale + 1e-6f;
            lastScale = sc;
            if (f.status.active) {
                if (!firstStrands) firstStrands = f.status.strands;
                strandsMonotonic = strandsMonotonic && f.status.strands <= lastStrands;
                lastStrands = f.status.strands;
            }
        });
        gfx = saved;
        json a = lm.toJson();
        a.update({{"lod_scale_first", firstScale}, {"lod_scale_last", lastScale}, {"strands_first", firstStrands},
                  {"strands_last", lastStrands == ~0u ? 0u : lastStrands}, {"resets_after_first_frame", resetsAfterFirst}});
        const std::string exp = "adaptive at a 0.1 ms budget: lodScale and Status.strands never grow, no reset after the first frame, positions finite";
        if (const std::string gate = gpuGate(h, lm); !lm.activeFrames) rep.add("lod.continuous", exp, "skip", a, gate);
        else if (lastScale >= firstScale) rep.add("lod.continuous", exp, "skip", a, "hair GPU time under the budget: no LOD change to observe");
        else {
            const bool ok = scaleMonotonic && strandsMonotonic && !resetsAfterFirst && !lm.nonFinite;
            rep.add("lod.continuous", exp, ok ? "pass" : "fail", a, ok ? "" : "LOD grew, reset or non-finite positions");
        }
    }

    // Wetness and underwater transitions (Instance environment), no resets, GPU vs CPU.
    auto envRun = [&](const char* id, const char* what, const std::function<void(float)>& setEnv, const std::function<bool(const Sample&, float)>& cpuOk) {
        h.controller().requestReset();
        h.setWorld(glm::mat4(1));
        h.step(1.0f / 60);
        Metrics em;
        std::vector<glm::vec4> pp;
        int resets = 0, bad = 0;
        float t = 0;
        h.run(3, 60, nullptr, [&](const Sample& f) {
            t += 1.0f / 60;
            h.check(f, em, pp);
            if (f.instance.reset) ++resets;
            if (f.frame && !cpuOk(f, t)) ++bad;
            setEnv(t);
        });
        setEnv(-1);
        const bool hairFrames = em.frames && h.hairAvailable();
        if (!hairFrames) return rep.add(id, what, "skip", em.toJson(), "no hair frames (strand hair unavailable)");
        json extra = {{"env_mismatch_frames", bad}, {"resets", resets}};
        if (bad || resets) {
            json a = em.toJson();
            a.update(extra);
            return rep.add(id, what, "fail", a, "Instance environment wrong or reset during the transition");
        }
        judge(rep, h, id, what, em, em.parity <= kTolParity && em.stretch < kTolStretchHard,
              "diff " + fmt("%.4f", em.parity) + ", stretch " + fmt("%.4f", em.stretch), extra);
    };
    const auto ramp = [](float t) { return t < 0 ? 0.0f : t < 1 ? t : t < 2 ? 1.0f : std::max(0.0f, 3 - t); };
    envRun("env.wetness", "wetness 0 -> 1 -> 0 over 3 s: Instance::wetness follows, no reset, GPU vs CPU within tolerance",
           [&](float t) { h.wetness = ramp(t); },
           [&](const Sample& f, float t) { return std::abs(f.instance.wetness - (gfx.hairWetness ? ramp(t - 1.0f / 60) : 0.0f)) < 1e-4f; });
    {
        h.setWorld(glm::mat4(1)); // envRun holds her here
        const float headZ = h.head().z;
        envRun("env.underwater", "water surface rises over the head and falls (3 s): submersion 0 -> 1 -> 0, no reset, GPU vs CPU within tolerance",
               [&, headZ](float t) { h.waterSurfaceZ = t < 0 ? -1e30f : headZ - 100 + 300 * ramp(t); },
               [&, headZ](const Sample& f, float t) {
                   const float surf = headZ - 100 + 300 * ramp(t - 1.0f / 60);
                   const float sub = std::clamp((surf - (headZ - 25.0f)) / 50.0f, 0.0f, 1.0f);
                   return std::abs(f.instance.submersion - sub) < 1e-3f;
               });
    }

    // Respawn, checkpoint reload, level transition: each resets the strands to the bind shape.
    auto resetCase = [&](const char* id, const char* what, const std::function<void()>& event) {
        h.controller().requestReset();
        Metrics before, after;
        std::vector<glm::vec4> pp;
        h.run(1, 60, walk, [&](const Sample& f) { h.check(f, before, pp); });
        event();
        const Sample f = h.step(1.0f / 60);
        h.check(f, after, pp, true);
        const Sample g = h.step(1.0f / 60);
        if (!f.frame) return rep.add(id, what, "skip", after.toJson(), "no hair frame (strand hair unavailable)");
        json extra = {{"reset_on_event", f.instance.reset}, {"reset_next_frame", g.instance.reset}};
        if (!f.instance.reset || g.instance.reset) {
            json a = after.toJson();
            a.update(extra);
            return rep.add(id, what, "fail", a, "Instance::reset not set exactly on the event frame");
        }
        judge(rep, h, id, what, after, after.bindDistance <= kTolResetBind && after.parity <= kTolParity,
              "bind distance " + fmt("%.1f", after.bindDistance) + ", diff " + fmt("%.4f", after.parity), extra);
    };
    resetCase("reset.respawn", "World::respawns changes: Instance::reset on that frame only; strands back at the bind shape (GPU = CPU reset)",
              [&] { ++h.respawns; });
    resetCase("reset.checkpoint", "checkpoint reload (level load + Lara scene rebuild): reset on that frame only, strands at the bind shape",
              [&] { ++h.levelLoads, h.rebuildScene(); });
    resetCase("reset.level_transition", "level change (level load, Lara placed 5000 units away): reset on that frame only, strands at the bind shape",
              [&] { ++h.levelLoads, h.setWorld(pose(glm::vec3(5000, 2000, -300), 2.0f)); });

    // Runtime quality switching: every quality, then original (no hair work, cards back, GPU memory freed) and back.
    {
        json perQuality = json::object();
        bool strandsGrow = true, allActive = true;
        uint32_t lastStrands = 0;
        for (int q = int(hair::Quality::Low); q <= int(hair::Quality::Cinematic); ++q) {
            gfx.hair = q;
            Sample last;
            Metrics qm;
            std::vector<glm::vec4> pp;
            h.run(0.25f, 60, walk, [&](const Sample& f) { last = f; h.check(f, qm, pp); });
            perQuality[std::string(config::kHairQualities[size_t(q)])] = {{"active", last.status.active}, {"guides", last.status.guides},
                                                              {"strands", last.status.strands}, {"vertices", last.status.vertices},
                                                              {"bytes", last.status.bytes}, {"readback_points", h.positions().size()},
                                                              {"reference_points", h.reference().points}, {"non_finite_frames", qm.nonFinite}};
            allActive = allActive && last.status.active && !qm.nonFinite;
            strandsGrow = strandsGrow && last.status.strands > lastStrands;
            lastStrands = last.status.strands;
            bytesOn = std::max(bytesOn, last.status.bytes);
        }
        gfx.hair = int(hair::Quality::Original);
        Sample off;
        h.run(0.2f, 60, walk, [&](const Sample& f) { off = f; });
        const auto offLegacy = h.builtLegacy();
        const bool offOk = !off.frame && offLegacy == hair::LegacyMode::Visible && h.shadowOnlyHairSubmeshes() == 0;
        gfx.hair = quality;
        Sample back = h.step(1.0f / 60);
        const bool backReset = back.instance.reset;
        Metrics bm;
        std::vector<glm::vec4> pp;
        h.run(0.25f, 60, walk, [&](const Sample& f) { back = f; h.check(f, bm, pp); });
        json a = {{"qualities", perQuality}, {"original", {{"frame_sent", off.frame != nullptr}, {"legacy_mode", int(offLegacy)},
                                                           {"bytes", off.status.bytes}, {"active", off.status.active}}},
                  {"back", {{"reset_first_frame", backReset}, {"active", back.status.active}, {"non_finite_frames", bm.nonFinite}}}};
        const std::string exp = "low..cinematic each active with more strands than the last; original: no hair::Frame, cards visible; back: reset then active";
        if (!h.renderer().hairStatus().supported) rep.add("quality.switch", exp, "skip", a, "strand hair unsupported");
        else if (!offOk) rep.add("quality.switch", exp, "fail", a, "original did not restore the cards / stop hair work");
        else if (!h.everActive()) rep.add("quality.switch", exp, "skip", a, "strand hair never active (see gpu.active); original + back: legacy cards and reset correct");
        else {
            const bool ok = allActive && strandsGrow && offOk && backReset && back.status.active && !bm.nonFinite;
            rep.add("quality.switch", exp, ok ? "pass" : "fail", a, ok ? "" : !offOk ? "original did not restore the cards / stop hair work"
                                                                            : !allActive ? "a quality was not active" : !strandsGrow ? "strand count not increasing with quality" : "switching back failed");
        }
        const std::string cexp = "after a frame at quality original the renderer holds no hair GPU memory (Status.bytes == 0)";
        json ca = {{"bytes_while_on", bytesOn}, {"bytes_after_original", off.status.bytes}};
        if (!bytesOn) rep.add("resources.cleanup", cexp, "skip", ca, "hair never held GPU memory (Status.bytes 0 while on)");
        else rep.add("resources.cleanup", cexp, off.status.bytes == 0 ? "pass" : "fail", ca, off.status.bytes ? "bytes left after original" : "");
        if (!bytesOn) rep.add("memory.vram", "hair GPU memory reported (> 0, < 1 GiB) at every active quality", "skip", {{"per_quality", perQuality}},
                              "Status.bytes never > 0");
        else rep.add("memory.vram", "hair GPU memory reported (> 0, < 1 GiB) at every active quality",
                     bytesOn < (1ull << 30) ? "pass" : "fail", {{"max_bytes", bytesOn}, {"max_mib", double(bytesOn) / 1048576.0}, {"per_quality", perQuality}});
        out["memory"] = {{"max_bytes", bytesOn}, {"per_quality", perQuality}};
    }

    // GPU budget at the quality under test (walk average; warn-only unless --hair-strict-budget).
    {
        const float budget = quality == int(hair::Quality::Adaptive) ? gfx.hairBudgetMs : kBudgetMs[size_t(quality)];
        const double mean = timed ? timeSum / timed : 0;
        json a = {{"mean_hair_ms", mean}, {"timed_frames", timed}, {"budget_ms", budget}, {"strict", out.value("strict_budget", false)}};
        const std::string exp = "hair GPU time (sim + shadow + draw) <= " + fmt("%.2f", budget) + " ms (spec §28 target at 4K; measured at the test resolution)";
        out["timings"] = a;
        if (!timed) rep.add("perf.budget", exp, "skip", a, "no hair GPU timings (strand hair not active)");
        else if (mean <= budget) rep.add("perf.budget", exp, "pass", a);
        else rep.add("perf.budget", exp, out.value("strict_budget", false) ? "fail" : "pass", a, "warning: over budget " + fmt("%.3f ms", mean));
    }

    // Vulkan validation during the hair frames above.
    {
        const bool on = h.renderer().description().find("validation on") != std::string::npos;
        const int errs = tap.errors - tapErrors0;
        json a = {{"validation_layer", on}, {"errors", errs}, {"warnings_total", int(tap.warnings)}, {"first_messages", tap.first()}};
        const std::string exp = "no Vulkan validation errors during the hair frames";
        if (!on) rep.add("vulkan.validation", exp, "skip", a, "validation layer off (Debug build with VK_LAYER_KHRONOS_validation, or OU_VK_VALIDATION=1)");
        else rep.add("vulkan.validation", exp, errs == 0 ? "pass" : "fail", a, errs ? std::to_string(errs) + " validation errors" : "");
    }
    return 0;
}

// Original-hair fallback: a renderer that cannot draw strands (OU_VK_NO_HAIR=1) keeps the cards and ignores hair frames.
void fallbackTest(Harness& h, Report& rep, const json& hw) {
    const std::string exp = "OU_VK_NO_HAIR=1: Status unsupported with a reason, original cards visible, hair frames ignored (not active)";
    if (h.backend() != "vulkan") {
        const auto st = h.renderer().hairStatus();
        rep.add("fallback.original", "non-Vulkan renderer: original hair", !st.supported && h.builtLegacy() == hair::LegacyMode::Visible ? "pass" : "fail",
                {{"supported", st.supported}, {"reason", st.reason}});
        return;
    }
    h.closeRenderer();
    setenv("OU_VK_NO_HAIR", "1", 1);
    std::string error;
    if (!h.openRenderer(error)) {
        unsetenv("OU_VK_NO_HAIR");
        rep.add("fallback.original", exp, "fail", {{"error", error}}, "renderer with OU_VK_NO_HAIR=1 failed to start");
        return;
    }
    Sample s;
    for (int i = 0; i < 5; ++i) s = h.step(1.0f / 60);
    const auto st = h.renderer().hairStatus();
    const bool ok = !st.supported && !st.reason.empty() && !st.active && !s.frame && h.builtLegacy() == hair::LegacyMode::Visible &&
                    h.shadowOnlyHairSubmeshes() == 0 && st.bytes == 0;
    rep.add("fallback.original", exp, ok ? "pass" : "fail",
            {{"supported", st.supported}, {"reason", st.reason}, {"active", st.active}, {"frame_sent", s.frame != nullptr},
             {"legacy_mode", int(h.builtLegacy())}, {"bytes", st.bytes}, {"device", hw.value("gpu", "")}},
            ok ? "" : "fallback state wrong");
    unsetenv("OU_VK_NO_HAIR");
}

// ---- benchmark --------------------------------------------------------------------------------------------------------
json frameStats(std::vector<double> ms) {
    if (ms.empty()) return json::object();
    std::sort(ms.begin(), ms.end());
    double sum = 0;
    for (double t : ms) sum += t;
    const size_t n = ms.size();
    auto pct = [&](double p) { return ms[std::min(n - 1, size_t(p * double(n)))]; };
    auto low = [&](double frac) { // FPS from the mean frame time of the slowest `frac` of frames
        const size_t k = std::max<size_t>(1, size_t(frac * double(n)));
        double s = 0;
        for (size_t i = n - k; i < n; ++i) s += ms[i];
        return 1000.0 / (s / double(k));
    };
    return {{"frames", n}, {"mean_ms", sum / double(n)}, {"avg_fps", 1000.0 * double(n) / sum}, {"p95_ms", pct(0.95)},
            {"p99_ms", pct(0.99)}, {"max_ms", ms.back()}, {"low_1pct_fps", low(0.01)}, {"low_0_1pct_fps", low(0.001)}};
}

int benchmark(Harness& h, const Request& r, json& out) {
    const int frames = r.frames > 0 ? r.frames : 600, warmup = 60;
    h.useReference = false;
    const int quality = h.gfx().hair;
    const auto idle = [](float t) { // standing sway: the same frames in both phases
        return pose(glm::vec3(3.0f * std::sin(2 * kPi * 0.4f * t), 0, 1.5f * std::sin(2 * kPi * 0.8f * t)), 0.15f * std::sin(2 * kPi * 0.25f * t));
    };
    json phases = json::object();
    bool hairActive = false;
    std::string reason;
    for (int phase = 0; phase < 2; ++phase) {
        h.gfx().hair = phase == 0 ? int(hair::Quality::Original) : quality;
        h.controller().requestReset();
        const uint64_t gen0 = h.renderer().generatedFrames();
        std::vector<double> ms;
        double sim = 0, shadow = 0, draw = 0;
        int timed = 0;
        uint64_t bytes = 0;
        uint32_t strands = 0;
        float t = 0;
        for (int i = 0; i < warmup + frames; ++i) {
            t += 1.0f / 60; // the motion clock; frames run as fast as they can (no vsync)
            h.setWorld(idle(t));
            const auto t0 = std::chrono::steady_clock::now();
            const Sample s = h.step(1.0f / 60);
            const double wall = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            if (i < warmup) continue;
            ms.push_back(wall);
            if (s.status.active) hairActive = true;
            if (s.status.simMs + s.status.drawMs + s.status.shadowMs > 0) sim += s.status.simMs, shadow += s.status.shadowMs, draw += s.status.drawMs, ++timed;
            bytes = std::max(bytes, s.status.bytes), strands = s.status.strands;
            reason = s.status.reason;
        }
        json p = frameStats(ms);
        p["hair"] = std::string(config::kHairQualities[size_t(h.gfx().hair)]);
        p["generated_frames_excluded"] = h.renderer().generatedFrames() - gen0; // FG off: 0; never counted as native
        if (phase == 1) {
            p["hair_gpu_ms"] = {{"sim", timed ? sim / timed : 0}, {"shadow", timed ? shadow / timed : 0}, {"draw", timed ? draw / timed : 0},
                                {"total", timed ? (sim + shadow + draw) / timed : 0}, {"timed_frames", timed}};
            p["hair_bytes"] = bytes;
            p["strands"] = strands;
        }
        phases[phase == 0 ? "original" : "hair"] = p;
    }
    h.gfx().hair = quality;
    out["phases"] = phases;
    if (phases["original"].contains("mean_ms") && phases["hair"].contains("mean_ms"))
        out["incremental_frame_ms"] = phases["hair"]["mean_ms"].get<double>() - phases["original"]["mean_ms"].get<double>();
    out["method"] = "wall time per frame (prep + drawFrame + present, vsync off, frame generation off) after 60 warm-up frames; "
                    "1 % / 0.1 % low = FPS of the mean frame time of the slowest 1 % / 0.1 % of frames";
    if (!hairActive) {
        out["status"] = "skipped";
        out["details"] = "strand hair not active (" + (reason.empty() ? std::string("no strands drawn") : reason) + "): no incremental cost measured";
        return kExitSkip;
    }
    out["status"] = "measured";
    return 0;
}

bool writeReport(const std::filesystem::path& path, const json& j) {
    std::ofstream out(path);
    out << j.dump(2) << "\n";
    if (!out) std::fprintf(stderr, "ou-game: cannot write %s\n", path.string().c_str());
    return bool(out);
}

} // namespace

int run(const Request& r) {
    const bool bench = r.kind == Kind::Benchmark;
    Harness h(r);
    json j = {{"test", bench ? "hair_benchmark" : "hair_selftest"}, {"version", 1}, {"level", r.level},
              {"scene", "Lara's outfit model at the origin, bind pose, scripted root motion (no level geometry)"},
              {"graphics", graphicsJson(h.gfx(), r.width, r.height)},
              {"simulation", {{"sim_rate_hz", h.gfx().hairSimRate}, {"iterations", h.gfx().hairIterations}, {"wind", h.gfx().hairWind},
                              {"wetness", h.gfx().hairWetness}, {"frame_dt", "1/60 s unless stated"}}},
              {"tolerances", {{"root_units", kTolRoot}, {"stretch_walk", kTolStretchWalk}, {"stretch_extreme", kTolStretchHard},
                              {"penetration_units", kTolPenetration}, {"gpu_cpu_units", kTolParity}, {"frame_rate_units", kTolFrameRate},
                              {"reset_bind_units", kTolResetBind}, {"speed_slack", kSpeedSlack}}},
              {"strict_budget", r.strictBudget}};
    auto finish = [&](int code, const std::string& status) {
        j["exit_code"] = code;
        if (!j.contains("status")) j["status"] = status;
        if (!writeReport(r.report, j)) return 1;
        std::fprintf(stderr, "ou-game: %s: %s (report %s)\n", bench ? "--benchmark-hair" : "--self-test-hair", status.c_str(), r.report.string().c_str());
        return code;
    };
    Report rep;
    // Assets first: they need no display.
    if (r.gameDir.empty() || !std::filesystem::exists(r.gameDir)) return finish(kExitSkip, "skipped: no game directory");
    try {
        h.loadAssets();
        const auto& g = h.groom();
        json presets = json::object();
        for (const auto& p : g.presets) {
            const auto st = hair::stats(g, &p);
            presets[p.name] = {{"quality", p.quality}, {"guides", st.guides}, {"strands", st.strands}, {"vertices", st.vertices}};
        }
        rep.add("asset.load", "Lara's groom generated from " + h.outfit() + " (or --hair-groom loaded)", "pass",
                {{"groups", g.groups.size()}, {"colliders", g.colliders.size()}, {"presets", presets}, {"ms", h.groomMs()}});
        auto errors = hair::validate(g);
        bool presetsOk = true;
        uint32_t last = 0;
        for (int q = int(hair::Quality::Low); q <= int(hair::Quality::Cinematic); ++q) {
            const hair::Preset* p = presetFor(g, q);
            const uint32_t n = p ? hair::stats(g, p).strands : 0;
            presetsOk = presetsOk && p && n > last;
            last = n;
        }
        rep.add("asset.validate", "hair::validate reports no error; presets low..cinematic exist with growing strand counts",
                errors.empty() && presetsOk ? "pass" : "fail", {{"errors", errors}, {"presets_ok", presetsOk}},
                errors.empty() ? presetsOk ? "" : "preset missing or strand counts not increasing" : errors.front());
        auto bindErr = hair::validate(g, uint32_t(h.skeletonBones()));
        bindErr.insert(bindErr.end(), h.bindErrors().begin(), h.bindErrors().end());
        const bool bones = g.skeletonBones == h.skeletonBones();
        rep.add("binding.skeleton", "groom bound to the outfit skeleton: skeletonBones equal, every influence / collider bone inside it",
                bindErr.empty() && bones ? "pass" : "fail",
                {{"groom_bones", g.skeletonBones}, {"skeleton_bones", h.skeletonBones()}, {"errors", bindErr}},
                bindErr.empty() ? bones ? "" : "skeleton bone count differs" : bindErr.front());
    } catch (const std::exception& e) {
        rep.add("asset.load", "Lara's groom generated from the game data", "fail", {{"error", e.what()}}, e.what());
        j["tests"] = rep.tests;
        return finish(1, "failed: hair asset");
    }

    platform::SdlInit sdl(SDL_INIT_VIDEO);
    if (!sdl.ok) {
        j["tests"] = rep.tests;
        return finish(kExitSkip, std::string("skipped: no display (") + SDL_GetError() + ")");
    }
    StderrTap tap;
    tap.start();
    std::string error;
    if (!h.openRenderer(error)) {
        tap.stop();
        j["tests"] = rep.tests;
        j["error"] = error;
        return finish(kExitSkip, "skipped: renderer unavailable (" + error + ")");
    }
    const json hw = hardware(&h.renderer(), h.backend());
    j["hardware"] = hw;
    int code = 0;
    if (bench) {
        code = benchmark(h, r, j);
    } else {
        j["strict_budget"] = r.strictBudget;
        selfTest(h, rep, tap, j);
        fallbackTest(h, rep, hw);
    }
    h.closeRenderer();
    tap.stop();
    j["validation"] = {{"errors", int(tap.errors)}, {"warnings", int(tap.warnings)}, {"first_messages", tap.first()}};
    if (bench) return finish(code, code == 0 ? "measured" : "skipped");
    j["tests"] = rep.tests;
    int passed = 0;
    for (const auto& t : rep.tests) passed += t["status"] == "pass";
    j["summary"] = {{"passed", passed}, {"failed", rep.fails}, {"skipped", rep.skips}};
    code = rep.fails ? 1 : rep.skips ? kExitSkip : 0;
    return finish(code, rep.fails ? "failed" : rep.skips ? "incomplete (skipped checks)" : "passed");
}

} // namespace ou::app::hairtest
