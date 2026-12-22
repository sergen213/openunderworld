// AUDIO/VISUAL > GRAPHICS (ui::GraphicsOptions) <-> config: the launcher's graphics and display settings, which ou-game
// applies live and writes back to its --config file.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "config/Config.hpp"
#include "ui/Ui.hpp"

namespace ou::app {

// The display keys of config::Config.
struct Display {
    std::string renderer = "auto";
    int width = 1280, height = 720;
    bool fullscreen = false, vsync = true;
    std::optional<float> fov; // config::Config::fov: unset = config::defaultFov(preset)
};

namespace graphics_detail {
// Menu index order of each config string (ui::GraphicsOptions field comments).
inline constexpr std::array<std::string_view, 3> kRenderers{"auto", "vulkan", "opengl"};
inline constexpr std::array<std::string_view, 2> kPresets{"enhanced", "original"};
inline constexpr std::array<std::string_view, 4> kRt{"auto", "off", "shadows", "full"};
inline constexpr std::array<std::string_view, 3> kRtQuality{"low", "medium", "high"};
inline constexpr std::array<std::string_view, 3> kRtProfile{"quality", "balanced", "high_refresh"};
inline constexpr std::array<std::string_view, 4> kAo{"auto", "off", "cortao", "rt"};
inline constexpr std::array<std::string_view, 4> kAoQuality{"low", "medium", "high", "ultra"};
inline constexpr std::array<int, 5> kMsaa{0, 1, 2, 4, 8};
inline constexpr std::array<std::string_view, 3> kWater{"auto", "original", "enhanced"};
inline constexpr std::array<std::string_view, 3> kWaterDetail{"auto", "standard", "high"};
inline constexpr std::array<std::string_view, 2> kOcean{"fft", "procedural"};
inline constexpr std::array<std::string_view, 5> kAtmosphere{"auto", "off", "low", "medium", "high"};
inline constexpr std::array<std::string_view, 4> kWeather{"auto", "off", "rain", "snow"};
inline constexpr std::array<std::string_view, 3> kUpscaler{"off", "fsr", "fsr4"};
inline constexpr std::array<std::string_view, 5> kFsrQuality{"native", "quality", "balanced", "performance", "ultra_performance"};
inline constexpr std::array<std::string_view, 2> kTonemap{"original", "agx"};
inline constexpr std::array<int, 4> kDayLengths{12, 24, 48, 96}; // minutes (DAY LENGTH)

int indexOf(const auto& values, const auto& v) { // unknown: 0
    const auto it = std::find(values.begin(), values.end(), v);
    return it == values.end() ? 0 : int(it - values.begin());
}
template <class T, size_t N> T at(const std::array<T, N>& values, int i) { return values[size_t(std::clamp(i, 0, int(N) - 1))]; }
inline int toTri(std::optional<bool> v) { return !v ? 0 : *v ? 1 : 2; } // 0 default, 1 on, 2 off
inline std::optional<bool> fromTri(int v) { return v == 1 ? std::optional(true) : v == 2 ? std::optional(false) : std::nullopt; }
inline int fovStep(float fov) { return std::clamp(int(std::lround(fov)), 30, 120); }
inline int sharpnessStep(float s) { return std::clamp(int(std::lround(s * 10)), 0, 10); }
inline int dayLengthStep(float minutes) { // nearest kDayLengths index
    int best = 0;
    for (int i = 1; i < int(kDayLengths.size()); ++i)
        if (std::abs(float(kDayLengths[size_t(i)]) - minutes) < std::abs(float(kDayLengths[size_t(best)]) - minutes)) best = i;
    return best;
}
} // namespace graphics_detail

// Window sizes offered: the launcher's presets, the desktop and the current size, sorted, no duplicates.
inline std::vector<std::pair<int, int>> resolutionChoices(std::pair<int, int> desktop, std::pair<int, int> current) {
    std::vector<std::pair<int, int>> r{{1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3840, 2160}, current};
    if (desktop.first > 0 && desktop.second > 0) r.push_back(desktop);
    std::sort(r.begin(), r.end());
    r.erase(std::unique(r.begin(), r.end()), r.end());
    return r;
}

// Menu values of a graphics config + display. The *Supported flags stay true (the app sets them from the renderer).
inline ui::GraphicsOptions graphicsMenu(const config::GraphicsConfig& g, const Display& d, std::pair<int, int> desktop) {
    using namespace graphics_detail;
    ui::GraphicsOptions m;
    m.renderer = indexOf(kRenderers, d.renderer);
    m.resolutions = resolutionChoices(desktop, {d.width, d.height});
    m.resolution = indexOf(m.resolutions, std::pair(d.width, d.height));
    m.fullscreen = d.fullscreen, m.vsync = d.vsync, m.fov = fovStep(d.fov.value_or(config::defaultFov(g.preset)));
    m.preset = indexOf(kPresets, g.preset), m.rt = indexOf(kRt, g.rt), m.rtQuality = indexOf(kRtQuality, g.rtQuality);
    m.rtProfile = indexOf(kRtProfile, g.rtProfile);
    m.rtLights = toTri(g.rtLights), m.rtReflections = toTri(g.rtReflections), m.rtGi = toTri(g.rtGi);
    m.ao = indexOf(kAo, g.ao), m.aoQuality = indexOf(kAoQuality, g.aoQuality);
    m.msaa = indexOf(kMsaa, g.msaa), m.shadows = toTri(g.shadows), m.originalShaders = g.originalShaders.value_or(true);
    m.water = indexOf(kWater, g.water), m.waterDetail = indexOf(kWaterDetail, g.waterDetail), m.ocean = indexOf(kOcean, g.ocean);
    m.waterColor = indexOf(config::kWaterColors, g.waterColor);
    m.atmosphere = indexOf(kAtmosphere, g.atmosphere), m.lightShafts = toTri(g.lightShafts), m.cineDof = toTri(g.cineDof), m.weather = indexOf(kWeather, g.weather);
    m.snowAccumulation = toTri(g.snowAccumulation);
    m.upscaler = indexOf(kUpscaler, g.upscaler), m.fsrQuality = indexOf(kFsrQuality, g.fsrQuality), m.sharpness = sharpnessStep(g.sharpness);
    m.frameGeneration = g.frameGeneration, m.effects = g.effects, m.bloom = g.bloom, m.antiLag = g.antiLag, m.tonemap = indexOf(kTonemap, g.tonemap);
    m.timeOfDay = indexOf(config::kTimesOfDay, g.timeOfDay), m.dayLength = dayLengthStep(g.dayLength);
    m.hair = indexOf(config::kHairQualities, g.hair);
    m.hairStyle = indexOf(config::kHairStyles, g.hairStyle);
    return m;
}

// Menu values back into the config + display. Keys the menu does not show (brightness, fxaa, hdr) stay; finer launcher
// values (fov 62.5, sharpness 0.33, day length 30) stay while their slider / choice step is unchanged, and an unset fov
// stays unset (following the preset) while its slider is untouched. Sanitized so config::resolve() accepts it: explicit RT
// with the original preset -> "auto" (off), frame generation needs FSR.
inline void applyGraphicsMenu(const ui::GraphicsOptions& m, config::GraphicsConfig& g, Display& d) {
    using namespace graphics_detail;
    d.renderer = at(kRenderers, m.renderer);
    if (m.resolution >= 0 && m.resolution < int(m.resolutions.size())) std::tie(d.width, d.height) = m.resolutions[size_t(m.resolution)];
    d.fullscreen = m.fullscreen, d.vsync = m.vsync;
    if (m.fov != fovStep(d.fov.value_or(config::defaultFov(g.preset)))) d.fov = float(std::clamp(m.fov, 30, 120)); // before the preset
    g.preset = at(kPresets, m.preset);
    g.rt = at(kRt, m.rt);
    if (g.preset == "original" && (g.rt == "shadows" || g.rt == "full")) g.rt = "auto";
    g.rtQuality = at(kRtQuality, m.rtQuality), g.rtProfile = at(kRtProfile, m.rtProfile);
    g.rtLights = fromTri(m.rtLights), g.rtReflections = fromTri(m.rtReflections), g.rtGi = fromTri(m.rtGi);
    g.ao = at(kAo, m.ao), g.aoQuality = at(kAoQuality, m.aoQuality);
    g.msaa = at(kMsaa, m.msaa), g.shadows = fromTri(m.shadows);
    g.originalShaders = m.originalShaders ? std::nullopt : std::optional(false); // unset = original (as the launcher writes it)
    g.water = at(kWater, m.water), g.waterDetail = at(kWaterDetail, m.waterDetail), g.ocean = at(kOcean, m.ocean);
    g.waterColor = at(config::kWaterColors, m.waterColor);
    g.atmosphere = at(kAtmosphere, m.atmosphere), g.lightShafts = fromTri(m.lightShafts), g.cineDof = fromTri(m.cineDof), g.weather = at(kWeather, m.weather);
    g.snowAccumulation = fromTri(m.snowAccumulation);
    g.upscaler = at(kUpscaler, m.upscaler), g.fsrQuality = at(kFsrQuality, m.fsrQuality);
    g.tonemap = at(kTonemap, m.tonemap);
    if (m.sharpness != sharpnessStep(g.sharpness)) g.sharpness = float(std::clamp(m.sharpness, 0, 10)) / 10;
    g.frameGeneration = m.upscaler && m.frameGeneration, g.effects = m.effects, g.bloom = m.bloom, g.antiLag = m.antiLag;
    g.timeOfDay = at(config::kTimesOfDay, m.timeOfDay);
    if (m.dayLength != dayLengthStep(g.dayLength)) g.dayLength = float(at(kDayLengths, m.dayLength));
    g.hair = at(config::kHairQualities, m.hair); // the advanced hair keys stay (launcher / config only)
    g.hairStyle = at(config::kHairStyles, m.hairStyle);
}

} // namespace ou::app
