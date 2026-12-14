// Strand hair orchestration per render frame (docs/hair/ENGINE_ARCHITECTURE.md §2.4, §2.8): the resolved settings,
// Lara's hair::Instance from the pose the app already skins with, the environment, discontinuity resets and the
// adaptive strand budget. Render-side only: nothing here feeds back into the World (saves, replays, stateHash).
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>

#include <glm/glm.hpp>

#include "config/Config.hpp"
#include "hair/Groom.hpp"
#include "hair/HairTypes.hpp"

namespace ou::cdc { class BigfileSet; }

namespace ou::hair {

// What the app knows about Lara this render frame (play: LaraMeshes::pose; cutscenes: Cinematic.cpp).
struct Inputs {
    std::span<const glm::mat4> palette; // anim::skinPalette (model space), this frame's alpha; must outlive the frame
    glm::mat4 toWorld{1};               // play: Player::modelMatrix; cutscenes with world-space bones: identity
    uint64_t levelLoads = 0;            // World::levelLoads()
    uint32_t respawns = 0;              // World::respawns()
    uint64_t sceneBuilds = 0;           // the app's count of Lara scene rebuilds (StreamedScene::build)
    std::string_view outfit;            // World::outfit
    int cineFrame = -1, cineCut = -1;   // cutscene: Player::decodedFrame / clothResetFrame; play: -1
    float wetness = 0;                  // head wetness 0..1 (World::wetness().bone[kHeadBone])
    glm::vec3 head{0};                  // world position of the head bone
    float waterSurfaceZ = -1e30f;       // the water surface over the head (FrameOptions::waterVolumes), else -1e30
    glm::vec3 wind{0};                  // world units/s (unit wind; 0 without)
    bool cameraHidden = false;          // Camera inside Lara: hide colour/depth, keep simulation and shadows.
};

class Controller {
public:
    static constexpr uint16_t kHeadBone = 17;            // docs/hair/LARA_GROOM.md: every root is rigid on it
    static constexpr float kTeleport = 600.0f;           // root jump per frame that resets (selftest::Measurements::kTeleport)

    Controller();                                        // reads OU_HAIR_DEBUG (guides | roots | colliders | lod | tangents | sdf)
    // Resolved graphics settings (config::resolve); rt: the scene traces this frame (hair rays ride it).
    void configure(const config::GraphicsSettings& s, bool rt);
    // The groom of the current outfit (Groom slice); nullptr until one is loaded. A new version re-uploads.
    void setGroom(const Groom* groom, uint64_t version);
    const Groom* groom() const { return instance_.groom; }
    // Lara's groom for `outfit` (the pc-w\<outfit>.drm her meshes come from): generated from the game files on first use
    // (hair::generateLaraGroom; the braid style: hair::generateLaraBraidGroom), cached per outfit and style, set as the current groom. With a groom file (--hair-groom) that file
    // serves every outfit. False when it cannot be built (reason(); retried only for another outfit): original hair.
    bool useOutfit(const cdc::BigfileSet& bigfile, const std::string& outfit);
    void setGroomFile(std::filesystem::path path) { groomFile_ = std::move(path); }
    const std::string& reason() const { return reason_; } // why the last useOutfit failed; empty = it did not
    void requestReset() { resetPending_ = true; }
    bool enabled() const { return frame_.quality != Quality::Original; }
    // This frame's hair input, or nullptr when the quality is original (no hair work at all). Valid until the next call.
    const Frame* frame(const Inputs& in, float gameTime);
    // The renderer's report on the last frame: adaptive scales the strand count toward the GPU budget.
    void feedback(const Status& s);
    const Frame& settings() const { return frame_; }

private:
    Frame frame_;
    Instance instance_;
    uint8_t debug_ = 0;
    bool resetPending_ = true, haveLast_ = false;
    uint64_t levelLoads_ = 0, sceneBuilds_ = 0;
    uint32_t respawns_ = 0;
    std::string outfit_;
    int cineConsumed_ = -1, lastCineFrame_ = -1;
    glm::vec3 lastRoot_{0};
    float smoothedMs_ = 0; // adaptive: hair GPU ms, exponentially smoothed
    std::map<std::string, std::unique_ptr<Groom>> grooms_; // by outfit ("" = the groom file); null = it failed
    std::string groomOutfit_, reason_;
    std::filesystem::path groomFile_;
    int style_ = 0; // HairBraid hook: config::kHairStyles index the cached grooms are keyed by (0 ponytail, 1 braid)
};

} // namespace ou::hair
