#include "hair/Controller.hpp"

#include "hair/LaraBraid.hpp"
#include "hair/LaraGroom.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <iterator>
#include <utility>

namespace ou::hair {

namespace {
// Follow strands per guide by quality (docs/hair/LARA_GROOM.md "Recommendation: groom groups": High 8-12, Ultra /
// Cinematic double); the groom's own followPerGuide caps it. Index = Quality.
constexpr int kStrandsPerGuide[] = {0, 2, 4, 8, 16, 16, 8};
static_assert(std::size(kStrandsPerGuide) == size_t(Quality::Adaptive) + 1);
} // namespace

Controller::Controller() {
    if (const char* d = std::getenv("OU_HAIR_DEBUG")) {
        static constexpr const char* kViews[] = {"guides", "roots", "colliders", "lod", "tangents", "sdf"}; // hair::Frame::debug 1..6
        for (uint8_t i = 0; i < std::size(kViews); ++i)
            if (std::strcmp(d, kViews[i]) == 0) debug_ = uint8_t(i + 1);
    }
}

void Controller::configure(const config::GraphicsSettings& s, bool rt) {
    const auto q = Quality(std::clamp(s.hair, 0, int(Quality::Adaptive)));
    if (q != frame_.quality) resetPending_ = true, frame_.lodScale = 1, smoothedMs_ = 0;
    frame_.quality = q;
    if (frame_.simRate != s.hairSimRate) resetPending_ = true; // Verlet history encodes displacement per substep.
    frame_.simRate = s.hairSimRate;
    frame_.iterations = s.hairIterations;
    frame_.strandsPerGuide = kStrandsPerGuide[size_t(q)];
    frame_.thickness = s.hairThickness;
    frame_.budgetMs = q == Quality::Adaptive ? s.hairBudgetMs : 0;
    if (q != Quality::Adaptive) frame_.lodScale = 1;
    frame_.collision = uint8_t(s.hairCollision);
    frame_.transparency = uint8_t(s.hairTransparency);
    frame_.shadows = uint8_t(s.hairShadows);
    frame_.wind = s.hairWind, frame_.wetness = s.hairWetness, frame_.rt = s.hairRt && rt;
    frame_.debug = debug_;
    if (s.hairStyle != style_) style_ = s.hairStyle, resetPending_ = true; // HairBraid hook: useOutfit regenerates the groom
}

void Controller::setGroom(const Groom* groom, uint64_t version) {
    if (groom != instance_.groom || version != instance_.groomVersion) resetPending_ = true;
    instance_.groom = groom, instance_.groomVersion = version;
}

bool Controller::useOutfit(const cdc::BigfileSet& bigfile, const std::string& outfit) {
    const std::string key = groomFile_.empty() ? outfit + (style_ == 1 ? "#braid" : "") : std::string(); // HairBraid hook
    if (key == groomOutfit_ && (instance_.groom || !reason_.empty())) return instance_.groom != nullptr;
    groomOutfit_ = key;
    auto it = grooms_.find(key);
    if (it == grooms_.end()) { // first use of this outfit: build (the generator reads the outfit DRM; ~1 s in Release)
        std::unique_ptr<Groom> g;
        try {
            g = std::make_unique<Groom>(key.empty()   ? loadFile(groomFile_.string())
                                        : style_ == 1 ? generateLaraBraidGroom(loadLaraHairSource(bigfile, outfit)) // HairBraid hook
                                                      : generateLaraGroom(loadLaraHairSource(bigfile, outfit)));
            reason_.clear();
        } catch (const std::exception& e) {
            reason_ = std::string("groom: ") + e.what();
        }
        it = grooms_.emplace(key, std::move(g)).first;
    }
    if (!it->second) {
        setGroom(nullptr, 0);
        if (reason_.empty()) reason_ = "groom: " + (key.empty() ? groomFile_.string() : outfit) + " failed";
        return false;
    }
    reason_.clear();
    setGroom(it->second.get(), it->second->contentHash());
    return true;
}

const Frame* Controller::frame(const Inputs& in, float gameTime) {
    if (!enabled() || in.palette.empty()) {
        haveLast_ = false; // the next enabled frame starts from the bind shape
        return nullptr;
    }
    // Discontinuities (§2.4): the strands go back to the bind shape and settle within the frame.
    bool reset = std::exchange(resetPending_, false) || !haveLast_ || in.levelLoads != levelLoads_ || in.respawns != respawns_ ||
                 in.sceneBuilds != sceneBuilds_ || in.outfit != outfit_;
    // Cutscenes as cine::ActorCloth::pose: decoded frame 1 and each armed cut once it is reached; play <-> cutscene too.
    if ((in.cineFrame < 0) != (lastCineFrame_ < 0)) reset = true, cineConsumed_ = -1;
    if (in.cineFrame == 1 && lastCineFrame_ != 1) reset = true;
    if (in.cineCut > 0 && in.cineCut <= in.cineFrame && in.cineCut != cineConsumed_) reset = true, cineConsumed_ = in.cineCut;
    const glm::vec3 root(in.toWorld * in.palette[0] * glm::vec4(0, 0, 0, 1));
    if (haveLast_ && glm::length(root - lastRoot_) > kTeleport) reset = true;
    levelLoads_ = in.levelLoads, respawns_ = in.respawns, sceneBuilds_ = in.sceneBuilds, outfit_ = in.outfit;
    lastCineFrame_ = in.cineFrame, lastRoot_ = root, haveLast_ = true;

    instance_.palette = in.palette;
    instance_.toWorld = in.toWorld;
    instance_.reset = reset;
    instance_.wetness = frame_.wetness ? std::clamp(in.wetness, 0.0f, 1.0f) : 0.0f;
    // 0 with the head out, 1 once the surface is a head (~50 units) over its lower half.
    instance_.submersion = std::clamp((in.waterSurfaceZ - (in.head.z - 25.0f)) / 50.0f, 0.0f, 1.0f);
    instance_.waterSurfaceZ = in.waterSurfaceZ;
    instance_.wind = frame_.wind ? in.wind : glm::vec3(0);
    frame_.gameTime = gameTime;
    frame_.cameraHidden = in.cameraHidden;
    frame_.instances = std::span<const Instance>(&instance_, 1);
    // The groom's preset for this quality sets the follow strands per guide (its strand counts, LARA_GROOM.md).
    if (instance_.groom) {
        const auto q = uint8_t(frame_.quality == Quality::Adaptive ? Quality::High : frame_.quality);
        for (const Preset& p : instance_.groom->presets)
            if (p.quality == q) frame_.strandsPerGuide = int(p.followCount);
    }
    return &frame_;
}

void Controller::feedback(const Status& s) {
    if (frame_.quality != Quality::Adaptive || !s.active || frame_.budgetMs <= 0) return;
    const float ms = s.simMs + s.drawMs + s.shadowMs;
    if (ms <= 0) return;
    // Hair GPU time (VkHair's timestamps, every frame), smoothed over ~10 frames; the strand fraction moves only outside
    // a hold band of 85-100 % of the budget, at most 2 % down / 1 % up per frame: no hunting around the budget, and the
    // renderer's LOD fade turns each step into a gradual change (docs/hair/CONTINUOUS_LOD.md "Adaptive").
    smoothedMs_ = smoothedMs_ > 0 ? smoothedMs_ + 0.1f * (ms - smoothedMs_) : ms;
    const float b = frame_.budgetMs;
    float scale = frame_.lodScale;
    if (smoothedMs_ > b) scale *= std::max(b / smoothedMs_, 0.98f);
    else if (smoothedMs_ < 0.85f * b) scale *= std::min(0.92f * b / smoothedMs_, 1.01f);
    frame_.lodScale = std::clamp(scale, 0.1f, 1.0f);
}

} // namespace ou::hair
