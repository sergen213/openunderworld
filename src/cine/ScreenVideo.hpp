// In-cutscene video screens (docs/formats/CINEMATICS.md "Video screens"): the laptop of the yacht cutscenes (co_zip_laptop) shows Zip and
// Alister's video call. The original has no movie for it (the only Bink caller, 0x4A0C70 MOVIE_Open, is the full-screen player): the
// stream animates the call partners' models (`zip`, `co_alister`) far above the yacht, and the screen's material (8142) samples its
// class-1 instance texture, which holds the picture. Ours renders those two actors from a fixed camera with a small CPU rasteriser, in step
// with the stream's frame counter, and hands the pixels to Renderer::updateTexture.
#pragma once

#include "scene/Assets.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ou::cine {

inline constexpr int kVideoWidth = 512, kVideoHeight = 320; // the picture's size; the screen's UVs map it
inline constexpr int kVideoFrameStep = 2;                    // the call plays at 15 fps: a new picture every 2nd stream frame [I]
inline constexpr uint32_t kVideoBackdrop = 0xFF73574F;       // RGBA (R low byte): texture 143's (79, 87, 115), the screen's own placeholder = the call's backdrop [I]

// The call picture due at stream frame `frame` (stream frames run at kFps = 30): 0, 0, 1, 1, 2, ...
constexpr int videoFrameAt(int frame) { return frame < 0 ? 0 : frame / kVideoFrameStep; }

// Which actors a screen object shows: the objectlist names of the call partners, empty for an object that is no video screen.
std::span<const std::string_view> videoSources(std::string_view screenObject);

// Triangle rasteriser: z-buffered, perspective-correct bilinear texturing, one directional light plus ambient.
class SoftView {
public:
    struct Texture {
        int width = 0, height = 0;
        std::vector<uint8_t> rgba; // top row first
    };
    struct Draw {
        std::span<const scene::Vertex> vertices; // world space
        std::span<const uint32_t> indices;       // triangle list, CCW front faces (cdc)
        const Texture* texture = nullptr;        // null: flat grey
        uint8_t alphaRef = 0;                    // texels with alpha < alphaRef / 255 are skipped (0: off)
        bool doubleSided = false;
    };
    SoftView(int width, int height) : w_(width), h_(height), rgba_(size_t(width) * height * 4), depth_(size_t(width) * height) {}
    void clear(uint32_t rgba);
    // `viewProj` maps world to clip space; `toLight` is the unit vector towards the light.
    void draw(const glm::mat4& viewProj, const glm::vec3& toLight, const Draw& d);
    std::span<const uint8_t> pixels() const { return rgba_; }
    int width() const { return w_; }
    int height() const { return h_; }

private:
    int w_, h_;
    std::vector<uint8_t> rgba_;
    std::vector<float> depth_;
};

// The call's camera for partners whose bones stay inside the box [lo, hi]: from the +y side they face, looking at the box's middle (a little above it, for the
// heads), far enough to hold the box plus a margin of 25 units, vertical FOV 30 degrees.
glm::mat4 videoViewProj(const glm::vec3& lo, const glm::vec3& hi);

} // namespace ou::cine
