// Strand hair renderer contract (docs/hair/ENGINE_ARCHITECTURE.md §2.3, §3): what the app hands the renderer each frame
// (hair::Frame, by pointer in render::FrameOptions::hair; nullptr = the original hair cards, no hair work) and what the
// renderer reports back (hair::Status). Header-only PODs: no GPU API, no game types.
#pragma once

#include <cstdint>
#include <span>
#include <string>

#include <glm/glm.hpp>

namespace ou::hair {

struct Groom; // src/hair/Groom.hpp (the groom asset: groups, guide strands, material, colliders)

// config "hair" spellings in this order (config::kHairQualities); GraphicsSettings::hair is the index.
enum class Quality : uint8_t { Original, Low, Medium, High, Ultra, Cinematic, Adaptive };

struct Instance { // one character (Phase 1: Lara only)
    const Groom* groom = nullptr;
    uint64_t groomVersion = 0;          // backend uploads when the version changes
    std::span<const glm::mat4> palette; // anim::skinPalette output (model space), this frame's alpha
    glm::mat4 toWorld{1};               // LaraMeshes::pose `m`; identity in cutscenes (world-space bones)
    bool reset = false;                 // discontinuity: load, respawn, level change, cine cut, teleport
    float wetness = 0, submersion = 0;  // 0..1 (World::wetness head bones; head under water)
    float waterSurfaceZ = -1e30f;       // per-strand submersion test
    glm::vec3 wind{0}, waterFlow{0};    // world units/s
};

struct Frame {
    Quality quality = Quality::Original; // resolved preset fields below
    int simRate = 120, iterations = 2, strandsPerGuide = 4; // simRate Hz, local-shape iterations
    float thickness = 1, budgetMs = 0, lodScale = 1;
    uint8_t collision = 0, transparency = 0, shadows = 1; // 0 capsules/1 sdf; 0 opaque/1 blended; 0 off/1 map/2 deep
    bool wind = true, wetness = true, rt = false;
    bool cameraHidden = false;
    float gameTime = 0;                 // FrameOptions::time (pause holds it): the sim clock
    std::span<const Instance> instances;
    uint8_t debug = 0;                  // 0 off, 1 guides, 2 roots, 3 colliders, 4 LOD, 5 tangents, 6 SDF slice (editor / OU_HAIR_DEBUG)
};

struct Status {
    bool supported = false, active = false; // device can; last frame simulated + drew strands
    std::string reason;                 // why not ("OpenGL: original hair", "OU_VK_NO_HAIR", shader / OOM error)
    uint32_t guides = 0, strands = 0, vertices = 0;
    uint64_t bytes = 0;                 // GPU memory held by hair
    float simMs = 0, drawMs = 0, shadowMs = 0; // last timed frame (OU_VK_PRESENT_STATS or a hair test)
};

} // namespace ou::hair
