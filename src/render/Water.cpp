// See Water.hpp for the technique and the uniform layout. Shader sources live in
// src/render/shaders/ (embedded below for GL runtime compilation; Vulkan compiles the same
// files with glslc -DVULKAN=1 at build time).
#include "render/Water.hpp"

#include "render/Ocean.hpp"
#include "render/WaterField.hpp"
#include "render/OriginalShading.hpp"
#include "render/RenderCommon.hpp"

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>

namespace ou::render {

namespace {
const char* kWaterVert =
#include "water.vert.inc"
    ;
const char* kWaterTesc =
#include "water.tesc.inc"
    ;
const char* kWaterTese =
#include "water.tese.inc"
    ;
const char* kWaterFrag =
#include "water.frag.inc"
    ;
const char* kSplashVert =
#include "splash.vert.inc"
    ;
const char* kSplashSplat =
#include "splash_splat.frag.inc"
    ;
const char* kSplashScreen =
#include "splash_screen.vert.inc"
    ;
const char* kSplashBlur =
#include "splash_blur.frag.inc"
    ;
const char* kSplashComposite =
#include "splash_composite.frag.inc"
    ;
const char* kFluid = // shaders/fluid.glsl: the splash fluid's particle layout (render/Fluid.hpp)
#include "fluid.glsl.inc"
    ;
const char* kUnderwater =
#include "underwater.glsl.inc"
    ;
const char* kAtmosphere =
#include "atmosphere.glsl.inc"
    ;
const char* kFilter =
#include "filter.glsl.inc"
    ;
const char* kWaves =
#include "waves.glsl.inc"
    ;
const char* kWaterSurface =
#include "water_surface.glsl.inc"
    ;
const char* kUwMedium =
#include "uw_medium.glsl.inc"
    ;
const char* kUwParticles =
#include "uw_particles.glsl.inc"
    ;
const char* kUwLight =
#include "uw_light.glsl.inc"
    ;
const char* kUwSnowVert =
#include "uw_snow.vert.inc"
    ;
const char* kUwSnowFrag =
#include "uw_snow.frag.inc"
    ;
const char* kUwBubbleVert =
#include "uw_bubble.vert.inc"
    ;
const char* kUwBubbleFrag =
#include "uw_bubble.frag.inc"
    ;
const char* kShaftSources[2] = { // shaders/uw_shafts*.frag (render/Water.hpp underwaterShaftSource)
#include "uw_shafts.frag.inc"
    ,
#include "uw_shafts_blur.frag.inc"
};
const char* kAgWaterFrag = // shaders/uw_water.frag (render/Water.hpp agWaterSource)
#include "uw_water.frag.inc"
    ;
const char* kAgCaustics[2] = { // shaders/uw_caustics.* (render/Water.hpp agCausticSource)
#include "uw_caustics.vert.inc"
    ,
#include "uw_caustics.frag.inc"
};
const char* kUwBloom =
#include "uw_bloom.frag.inc"
    ;
const char* kUwGrade =
#include "uw_grade.frag.inc"
    ;
} // namespace

bool isWaterSurface(std::string_view meshOrigin) { return meshOrigin.find("watersurface") != std::string_view::npos; }

bool reflectsWater(glm::vec3 center, float radius, float reflectZ, std::span<const WaterVolume> volumes) {
    if (std::isnan(reflectZ)) return false;
    for (const auto& v : volumes)
        if (center.x + radius >= v.min[0] && center.x - radius <= v.max[0] && center.y + radius >= v.min[1] &&
            center.y - radius <= v.max[1] && reflectZ >= v.min[2] && reflectZ <= v.max[2] + 500.0f)
            return true;
    return false;
}

glm::mat4 waterWaves(glm::vec3 center, float radius, std::span<const WaterVolume> volumes) {
    sm3::ObjectBlock o{};
    original::fillWaves(o, volumes, center, radius);
    glm::mat4 m;
    std::memcpy(&m, o.waves, sizeof m);
    return m;
}

float waterRestZ(const scene::MeshData& m, const std::unordered_map<uint32_t, const scene::Material*>& materials) {
    std::unordered_map<int32_t, uint32_t> counts; // z rounded to whole units
    for (const auto& s : m.submeshes) {
        const auto it = materials.find(s.materialId);
        if (it == materials.end() || !original::reflectionSamplers(*it->second)) continue;
        for (uint32_t i = s.firstIndex; i < s.firstIndex + s.indexCount && i < m.indices.size(); ++i)
            ++counts[int32_t(std::lround(m.vertices[m.indices[i]].position[2]))];
    }
    if (counts.empty()) return std::numeric_limits<float>::max();
    const auto best = std::max_element(counts.begin(), counts.end(), [](const auto& a, const auto& b) {
        return a.second != b.second ? a.second < b.second : a.first > b.first; // ties: the lower plane
    });
    return float(best->first);
}

bool cameraUnderwater(const Camera& camera, std::span<const WaterVolume> volumes) {
    for (const auto& v : volumes) {
        const glm::vec3 p = camera.position;
        if (p.x >= v.min[0] && p.x <= v.max[0] && p.y >= v.min[1] && p.y <= v.max[1] && p.z >= v.min[2] &&
            p.z <= v.max[2])
            return true;
    }
    return false;
}

float waterColumnTop(glm::vec3 p, float top, std::span<const WaterVolume> volumes) {
    for (bool raised = true; raised;) { // each pass climbs strictly higher: ends within volumes.size() passes
        raised = false;
        for (const auto& v : volumes)
            if (p.x >= v.min[0] && p.x <= v.max[0] && p.y >= v.min[1] && p.y <= v.max[1] && top >= v.min[2] && top < v.max[2])
                top = v.max[2], raised = true;
    }
    return top;
}

EyeUnder eyeUnderWater(glm::vec3 eye, glm::vec3 lo, glm::vec3 hi, float surface, std::span<const WaterVolume> volumes) {
    Camera c;
    c.position = eye;
    const bool inWater = cameraUnderwater(c, volumes);
    const bool xy = eye.x >= lo.x && eye.x <= hi.x && eye.y >= lo.y && eye.y <= hi.y;
    const float h = eye.z - (inWater ? waterColumnTop(eye, surface, volumes) : surface);
    return {h < 0 && ((xy && eye.z >= lo.z) || inWater), h};
}

namespace {
// NeuralSpecOcean demo.js WATER_PALETTES (absorption, scatter; their keys emerald, maldives, pacific, jade, nordic),
// verbatim; clear: pure water (Pope & Fry 1997: 0.34 / 0.0565 / 0.0092 per m at 650 / 550 / 450 nm), scatter [I] a
// pale tiled-pool cyan.
constexpr std::array<WaterOpticsPreset, 6> kPresets{{
    {"emerald", {0.68f, 0.148f, 0.068f}, {0.012f, 0.192f, 0.228f}},
    {"coral_lagoon", {0.54f, 0.092f, 0.040f}, {0.018f, 0.268f, 0.305f}},
    {"pelagic_cobalt", {0.86f, 0.215f, 0.046f}, {0.005f, 0.096f, 0.225f}},
    {"mineral_jade", {0.66f, 0.118f, 0.112f}, {0.019f, 0.228f, 0.162f}},
    {"subpolar_slate", {0.82f, 0.245f, 0.158f}, {0.010f, 0.108f, 0.142f}},
    {"clear", {0.34f, 0.0565f, 0.0092f}, {0.020f, 0.220f, 0.300f}},
}};
} // namespace

const WaterOpticsPreset* waterPreset(WaterColor c) {
    const size_t i = size_t(c);
    return c == WaterColor::Original || c == WaterColor::Auto || i > kPresets.size() ? nullptr : &kPresets[i - 1];
}

WaterColor chapterWaterColor(int chapter) {
    using C = WaterColor;
    static constexpr std::array<C, 9> kByChapter{
        C::Clear,         // 0 prologue (burning Croft Manor)
        C::PelagicCobalt, // 1 Mediterranean Sea (open deep sea)
        C::CoralLagoon,   // 2 Coastal Thailand (clear shallow reef: clearer than TRU's teal)
        C::Clear,         // 3 Croft Manor
        C::MineralJade,   // 4 Southern Mexico (limestone cenotes)
        C::SubpolarSlate, // 5 Jan Mayen Island
        C::PelagicCobalt, // 6 Andaman Sea (the ship in open water)
        C::SubpolarSlate, // 7 Arctic Sea
        C::SubpolarSlate, // 8 epilogue (l7_himalaya_end)
    };
    return chapter >= 0 && chapter < int(kByChapter.size()) ? kByChapter[size_t(chapter)] : C::Original;
}

WaterColor waterColorFor(WaterColor setting, int chapter) {
    return setting == WaterColor::Auto ? chapterWaterColor(chapter) : setting;
}

WaterColor waterColorSetting(int configIndex) {
    return configIndex <= 0 || configIndex > int(kPresets.size()) + 1 ? WaterColor::Auto : WaterColor(configIndex - 1);
}

std::string_view waterColorName(WaterColor c) {
    if (const WaterOpticsPreset* p = waterPreset(c)) return p->name;
    return c == WaterColor::Auto ? "auto" : "original";
}

std::array<glm::vec4, 3> waterOptics(WaterColor c) {
    const WaterOpticsPreset* p = waterPreset(c);
    if (!p) return {};
    constexpr float kUnitsPerMetre = 290.0f; // shaders/waves.glsl kM
    const float perUnit = 1.0f / (kUnitsPerMetre * kWaterClarity);
    const glm::vec3 hue = p->scatter / (p->absorption + p->scatter);
    const float lum = glm::dot(hue, glm::vec3(0.2126f, 0.7152f, 0.0722f));
    return {glm::vec4(p->absorption * (1.16f * perUnit), 1.0f), glm::vec4(hue / lum, 0.0f),
            glm::vec4(p->absorption * glm::vec3(0.22f, 0.34f, 0.48f) * perUnit, 0.0f)};
}

WaterBlock waterBlock(const Camera& camera, Viewport vp, const glm::mat4& viewProj, const scene::Environment& env,
                      const FrameOptions& options) {
    WaterBlock w{};
    w.viewProj = viewProj;
    w.invViewProj = glm::inverse(viewProj);
    w.eye = glm::vec4(camera.position, options.time);
    w.screen = {float(vp.width), float(vp.height), 1.0f / vp.width, 1.0f / vp.height};
    w.sunDir = glm::vec4(sunToward(env), 1.0f);
    w.sunColor = glm::vec4(env.sun ? glm::vec3(env.sunColor[0], env.sunColor[1], env.sunColor[2]) : glm::vec3(1), env.sun ? 0.8f : 0.0f);
    const glm::vec3 fog = env.valid ? glm::vec3(env.fogColor[0], env.fogColor[1], env.fogColor[2]) : glm::vec3(0.08f, 0.09f, 0.11f);
    w.fogColor = glm::vec4(fog, cameraUnderwater(camera, options.waterVolumes) ? 1.0f : 0.0f);
    w.fogRange = {env.valid ? env.fogNear : 1000.0f, env.valid && env.fogFar > env.fogNear ? env.fogFar : 30000.0f, 1.0f, 1.0f};
    w.medium = glm::vec4(1.0f);
    if (const Underwater* u = options.underwater) {
        if (u->fog) {
            w.fogColor = glm::vec4(u->fogColor[0], u->fogColor[1], u->fogColor[2], w.fogColor.w);
            w.fogRange.x = u->fogNear, w.fogRange.y = std::max(u->fogFar, u->fogNear + 1.0f);
        }
        // The colours always (the Enhanced surface tints and clears by them, water.frag ouWaterLook); the full-screen
        // pass only runs with a strength (post: waterPass[2].x > 0).
        if (u->pass[1][3] > 0) {
            w.waterPass[0] = glm::vec4(u->pass[0][0], u->pass[0][1], u->pass[0][2], u->pass[0][3]);
            w.waterPass[1] = glm::vec4(u->pass[1][0], u->pass[1][1], u->pass[1][2], u->pass[1][3]);
            w.waterPass[2].x = u->strength;
            w.waterPass[3] = glm::vec4(u->passFar[0], u->passFar[1], u->passFar[2], u->passFar[3]);
        }
        if (u->rayWeight > 0) {
            w.waterPass[2].y = u->rayWeight;
            std::memcpy(w.rays, u->rays.data(), u->rays.size());
        }
        w.medium = {u->light[0], u->light[1], u->light[2], u->light[3]};
        for (int i = 0; i < u->shaftCount && i < Underwater::kMaxShafts; ++i) {
            const auto& s = u->shafts[size_t(i)];
            glm::vec4* b = &w.shafts[6 * i];
            b[0] = {s.origin[0], s.origin[1], s.origin[2], s.length};
            b[1] = {s.axes[0][0], s.axes[0][1], s.axes[0][2], s.size[0]};
            b[2] = {s.axes[1][0], s.axes[1][1], s.axes[1][2], s.size[1]};
            b[3] = {s.axes[2][0], s.axes[2][1], s.axes[2][2], s.size[2]};
            b[4] = {s.size[3], s.alpha[0], s.alpha[1], float(s.grid)};
            b[5] = {s.lengthBase, 0, 0, 0};
            std::memcpy(&w.shaftMask[8 * i], s.mask.data(), sizeof s.mask);
        }
        if (u->shaftCount > 0) w.shaftTint = {u->shaftTint[0], u->shaftTint[1], u->shaftTint[2], float(u->shaftCount)};
    }
    if (const ScreenFilter* f = options.screenFilter; f && f->active()) {
        w.filter[0] = {f->alphaA, f->blurA, f->dof ? 1.0f : 0.0f, f->colourMatrix ? 1.0f : 0.0f};
        w.filter[1] = {f->tintA[0], f->tintA[1], f->tintA[2], f->finishMatrix ? 1.0f : 0.0f};
        w.filter[2] = {options.bloom ? f->amountC : 0.0f, f->blurC, f->dofScale, f->dofBias};
        w.filter[3] = {f->tintAdd[0], f->tintAdd[1], f->tintAdd[2], 0};
        w.filter[4] = {f->tintMix[0], f->tintMix[1], f->tintMix[2], f->tintMix[3]};
        w.filter[5] = {f->feedbackKeep, f->feedbackAmount, f->feedbackBlur, f->feedbackZoom[0]};
        w.filter[6] = {f->feedbackColour[0], f->feedbackColour[1], f->feedbackColour[2], f->feedbackAngle};
        w.filter[7] = {f->feedbackZoom[1], f->noiseAlpha, f->noiseCells, 0};
        w.filter[8] = {f->noiseColour[0], f->noiseColour[1], f->noiseColour[2], f->noiseSeed};
        std::memcpy(w.filterLut, f->lut.data(), sizeof w.filterLut);
    } else {
        w.filter[5] = {1, 0, 0, 1}, w.filter[7] = {1, 0, 0, 0}; // feedback off: keep the scene
    }
    // The interactive wave field (render/WaterField.hpp; shaders/water_surface.glsl C1): the renderer clears
    // rippleInfo.y when its simulation cannot run.
    const auto& field = options.waterField;
    w.ripple = {field.originX, field.originY, field.cellSize, field.surfaceZ};
    // z: the projection's focal length in pixels (water.tesc sizes the surface's subdivision by it).
    const float focal = 0.5f * float(vp.height) / std::tan(0.5f * glm::radians(camera.verticalFovDeg));
    w.rippleInfo = {float(waterfield::kN), waterfield::wanted(options) ? 1.0f : 0.0f, focal, 0};
    w.seaWaves = waterWaves(camera.position, 1.0f, options.waterVolumes); // the sea the caustics look through
    if (ocean::wanted(options)) { // the renderer clears ocean[0].x when its FFT pass cannot run
        const int n = ocean::gridSize(options);
        const ocean::Grid& g = ocean::grid(n);
        w.ocean[0] = {1.0f, float(ocean::gridLod(n)), float(n), std::sqrt(g.sigma[0] * g.sigma[0] + g.sigma[1] * g.sigma[1])};
        w.ocean[1] = {g.length[0] * ocean::kMetre, g.length[1] * ocean::kMetre, g.length[2] * ocean::kMetre, 1.0f};
    }
    if (options.water == WaterQuality::Enhanced) { // Original water never reads it (its post pass keeps TRU's colours)
        const auto o = waterOptics(options.waterColor);
        std::copy(o.begin(), o.end(), w.optics);
    }
    w.ambient = env.valid ? glm::vec4(env.ambient[0], env.ambient[1], env.ambient[2], 0) : glm::vec4(0.35f, 0.35f, 0.38f, 0);

    const glm::vec3 eye = camera.position;
    // Water volumes, nearest first (box distance): the atmosphere ends its rays on their surfaces (the Enhanced
    // water pass does not write depth) and the debug view marks them. Slot 0 is the eye's volume, whose top (volumes[1].z
    // = ouUwSurfaceZ: the under-water medium's surface, its depth, exposure and shaft / snow plane) is the sea's surface
    // over the eye (waterColumnTop): of the boxes holding the eye the one reaching highest, raised through boxes stacked
    // over it. Nearest by box distance alone, the eye diving out of l1_seatop's box (bottom -7177) into l1_seafloor's
    // (top -6295) took the lower box's top: its depth snapped from ~30 m to ~3 m.
    std::vector<std::pair<float, const WaterVolume*>> vols;
    for (const auto& v : options.waterVolumes) {
        const glm::vec3 lo(v.min[0], v.min[1], v.min[2]), hi(v.max[0], v.max[1], v.max[2]);
        vols.push_back({glm::distance(glm::clamp(eye, lo, hi), eye), &v});
    }
    std::sort(vols.begin(), vols.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (size_t i = 1; i < vols.size() && vols[i].first == 0.0f; ++i) // several hold the eye: the highest first
        if (vols[i].second->max[2] > vols[0].second->max[2]) std::swap(vols[0], vols[i]);
    const size_t nv = std::min<size_t>(vols.size(), 8);
    for (size_t i = 0; i < nv; ++i) {
        w.volumes[2 * i] = {vols[i].second->min[0], vols[i].second->min[1], vols[i].second->min[2], 0};
        w.volumes[2 * i + 1] = {vols[i].second->max[0], vols[i].second->max[1], vols[i].second->max[2], 0};
    }
    if (nv && vols[0].first == 0.0f) w.volumes[1].z = waterColumnTop(eye, vols[0].second->max[2], options.waterVolumes);
    const float debug = float(std::clamp(options.waterDebug, 0, kWaterDebugViews - 1));
    w.detail = {options.waterDetail ? 1.0f : 0.0f, debug, 0.12f * 290.0f, float(nv)}; // z: Godot heightstrength 0.12 m
    if (options.waterDetail) { // the four lamps nearest the camera, reflected by the water [I radius cut]
        std::vector<std::pair<float, const scene::Light*>> lamps;
        for (const auto& l : env.lights)
            if (l.radius > 0) lamps.push_back({glm::distance(glm::vec3(l.position[0], l.position[1], l.position[2]), eye), &l});
        std::sort(lamps.begin(), lamps.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (size_t i = 0; i < std::min<size_t>(lamps.size(), 4); ++i) {
            const auto& l = *lamps[i].second;
            w.lamps[i] = {l.position[0], l.position[1], l.position[2], l.radius};
            w.lampColor[i] = {l.color[0], l.color[1], l.color[2], 0};
        }
    }
    // Atmosphere [I values, tuned on l2 jungle / l5 Jan Mayen / l4 pool]: haze over the whole view thinning with
    // height above the camera's floor, plus a denser ground mist hugging the lowest water surface or the ground.
    const int level = int(options.atmosphere);
    if (level > 0) {
        const float floorZ = nv ? std::min(eye.z, w.volumes[1].z) : eye.z - 250.0f;
        w.haze = {1.0f / 60000.0f, 1.0f / 2200.0f, floorZ, float(level)};
        const bool sun = env.valid && env.sun; // mist.w: 0 no sun, 1 sun scattering, 2 + shafts
        const float flags = !sun ? 0.0f : options.lightShafts && level >= 2 ? 2.0f : 1.0f;
        w.mist = {1.0f / 30000.0f, 1.0f / 300.0f, floorZ, flags};
    }
    using K = Weather::Kind;
    if (options.weather.kind != K::None && options.weather.intensity > 0)
        w.weather = {options.weather.kind == K::Rain ? 1.0f : 2.0f, std::clamp(options.weather.intensity, 0.0f, 1.0f),
                     options.weather.wind[0], options.weather.wind[1]};
    return w;
}

namespace {
float rayRandom(uint32_t& s) { // tru.exe: (rand() & 0x7FFFFF) / 8388607 [I: generator]
    s = s * 1664525u + 1013904223u;
    return float(s >> 9) / 8388607.0f;
}
} // namespace

void selectInteriorShafts(std::span<const PlacedInteriorRays> records, const glm::vec3& eye, Underwater& out) {
    struct Pick {
        float distance;
        const PlacedInteriorRays* p;
        float fade;
    };
    std::vector<Pick> picks;
    for (const auto& p : records) {
        const auto& r = *p.rays;
        const glm::vec3 o = glm::vec3(r.origin[0], r.origin[1], r.origin[2]) + p.offset, x = glm::make_vec3(r.axes[0]),
                        y = glm::make_vec3(r.axes[1]), d = glm::make_vec3(r.axes[2]);
        // 0x6D7030: the bounds of the box of half width max(+0x54, +0x58, +0x5C, +0x60) / 2 from the window along the length
        const float h = 0.5f * std::max(std::max(r.size[0], r.size[2]), std::max(r.size[1], r.size[3]));
        glm::vec3 lo(std::numeric_limits<float>::max()), hi(-std::numeric_limits<float>::max());
        for (int c = 0; c < 8; ++c) {
            const glm::vec3 q = o + h * ((c & 1) ? x : -x) + h * ((c & 2) ? y : -y) + ((c & 4) ? r.length * d : glm::vec3(0));
            lo = glm::min(lo, q), hi = glm::max(hi, q);
        }
        if (glm::any(glm::lessThan(eye, lo)) || glm::any(glm::greaterThan(eye, hi))) continue;
        // 0x6D9660: distance to the shaft's centre (window + axis x length / 2, +0x3D0) against +0xBC / +0xC0
        const float dist = glm::distance(o + 0.5f * r.length * d, eye);
        const float fade = dist <= r.fade[0] ? 1.0f : dist >= r.fade[1] ? 0.0f : 1.0f - (dist - r.fade[0]) / (r.fade[1] - r.fade[0]);
        if (fade > 0) picks.push_back({dist, &p, fade});
    }
    std::ranges::sort(picks, {}, &Pick::distance);
    out.shaftCount = int(std::min(picks.size(), size_t(Underwater::kMaxShafts)));
    for (int i = 0; i < out.shaftCount; ++i) {
        const auto& r = *picks[size_t(i)].p->rays;
        auto& s = out.shafts[size_t(i)];
        s = {};
        for (int c = 0; c < 3; ++c) {
            s.origin[c] = r.origin[c] + picks[size_t(i)].p->offset[c];
            for (int a = 0; a < 3; ++a) s.axes[a][c] = r.axes[a][c];
        }
        std::copy(r.size, r.size + 4, s.size);
        s.length = r.length, s.lengthBase = r.lengthBase;
        // PS lib 623: colour c136.w (the fade x +0x3A8 = 1) x alpha (vertex alpha x c136.w)
        const float f2 = picks[size_t(i)].fade * picks[size_t(i)].fade;
        s.alpha[0] = r.alpha[0] * f2, s.alpha[1] = r.alpha[1] * f2;
        s.grid = r.grid;
        for (size_t k = 0; k < r.mask.size() && k < 1024; ++k)
            if (r.mask[k]) s.mask[k >> 5] |= 1u << (k & 31);
    }
    if (out.shaftCount > 0) std::copy(picks[0].p->rays->colour, picks[0].p->rays->colour + 3, out.shaftTint);
}

void UnderwaterRays::reset(const scene::Environment::WaterRays& r) {
    rec = r;
    const size_t n = size_t(r.grid) * size_t(r.grid);
    life.resize(n), darkUntil.resize(n);
    time = 0, cursor = 0;
    for (size_t i = 0; i < n; ++i) // 0x6D64D0 UnderwaterRays_InitTexcoords (texcoord u random, v 0), 0x6D6EA0 UnderwaterRays_InitDarkTimes (dark for up to 20 s)
        life[i] = {rayRandom(rng), 0.0f}, darkUntil[i] = rayRandom(rng) * 20.0f;
}

void UnderwaterRays::step(float dt) {
    time += dt;
    for (int k = 0; k < 100 && !life.empty(); ++k, cursor = (cursor + 1) % life.size()) {
        const float a = rayRandom(rng);
        if (life[cursor].y >= time || darkUntil[cursor] >= time) continue;
        const float spell = rec.dark[0] * rayRandom(rng);
        if (spell > rec.dark[1]) darkUntil[cursor] = time + spell;
        life[cursor] = {time, time + rec.life[0] + a * rec.life[1] * rayRandom(rng)};
    }
}

bool UnderwaterRays::draw(const Camera& camera, float aspect, const float (&wv)[4][4], std::array<uint8_t, 2500>& out) {
    const int g = rec.grid;
    if (g < 2 || life.size() != size_t(g) * size_t(g)) return false;
    // 0x6D8C20 Water_DrawUnderwaterPass: the rays fade in between the two depth markers (camera z), and are drawn only above 0
    float depth = (camera.position.z - rec.depthZ[0]) / (rec.depthZ[1] - rec.depthZ[0]);
    if (!(depth <= 1.0f)) depth = 1.0f;
    if (!(depth > 0.0f)) return false;
    const size_t n = life.size();
    const glm::vec3 o(rec.origin[0], rec.origin[1], rec.origin[2]), sun(rec.sun[0], rec.sun[1], rec.sun[2]), eye = camera.position;
    const float facing = std::clamp(1.0f + camera.forward().z, 0.0f, 1.0f); // c63.x [I: camera matrix row 2 = forward]
    const auto height = [&](float x, float y) { // c61.z + 100 (sin a0 - 1) + 75 (sin a1 - 1), a = x c57 + y c58 + c59
        float h = o.z;
        for (int i = 0; i < 2; ++i) h += (i ? 75.0f : 100.0f) * (std::sin(x * wv[0][i] + y * wv[1][i] + wv[2][i]) - 1.0f);
        return h;
    };
    const glm::mat4 vp = camera.projection(aspect) * camera.view();
    struct V {
        glm::vec4 c;
        float v;
    };
    std::vector<V> verts(2 * n); // top (surface) corners, then their bottom ends
    for (size_t k = 0; k < verts.size(); ++k) {
        const size_t i = k % n;
        const glm::vec2 p = glm::vec2(o) + rec.halfSize * glm::vec2(-1.0f + 2.0f * float(i % size_t(g)) / float(g),
                                                                   -1.0f + 2.0f * float(i / size_t(g)) / float(g));
        const float h = height(p.x, p.y);
        const glm::vec3 nrm = glm::normalize(glm::vec3(-2.0f * (height(p.x + 2, p.y) - h), -2.0f * (height(p.x, p.y + 2) - h), 4.0f));
        const float tilt = (1.0f - nrm.z) * (1.0f - nrm.z) * 0.99f + 0.01f;
        const glm::vec3 in = glm::normalize(glm::vec3(p, o.z) - sun);
        glm::vec3 pos(p, h);
        float ext, scatter = 0;
        if (k < n) { // forward scattering toward the eye, extinction over the view distance (+0xAC vsExtinction)
            const float c = glm::dot(glm::normalize(glm::vec3(p, o.z) - eye), -in);
            scatter = std::min(2.0f * std::clamp(0.0795774683f * (std::pow((1.0f + c) * 0.4f, 5.0f) * 4.5f + 0.8f), 0.0f, 1.0f), 1.0f);
            ext = std::exp(-glm::distance(pos, eye) * rec.vsExtinction * rec.extinction[1]);
        } else { // refracted (eta 0.8) and extended; extinction over depth + view distance (+0xA8)
            pos += glm::refract(in, nrm, 0.8f) * rec.length;
            ext = std::exp(-(o.z - eye.z + glm::distance(pos, eye)) * rec.vsExtinction * rec.extinction[0]);
        }
        const float t = (time - life[i].x) / (life[i].y - life[i].x);
        // ponytail: negative envelopes (a corner's first life) clamp per vertex, tru.exe clamps the blended pixels
        const float env = std::max(t <= 0.25f ? 4.0f * t : t <= 0.5f ? 2.0f - 4.0f * t : 0.0f, 0.0f);
        const float nearFade = std::clamp(glm::distance(glm::vec2(pos), glm::vec2(eye)) * 12.5f, 0.0f, 1.0f); // murk 0
        verts[k] = {vp * glm::vec4(pos, 1.0f), env * facing * depth * nearFade * ext * (tilt + scatter) * 0.07f};
    }
    std::array<float, kSize * kSize> img{};
    const auto fill = [&](const V& a, const V& b, const V& c) { // perspective-correct, pixel centres, rows down
        const V* v[3] = {&a, &b, &c};
        glm::vec2 s[3];
        float iw[3], vw[3];
        for (int i = 0; i < 3; ++i) {
            iw[i] = 1.0f / v[i]->c.w, vw[i] = v[i]->v * iw[i];
            s[i] = {(v[i]->c.x * iw[i] * 0.5f + 0.5f) * kSize, (0.5f - v[i]->c.y * iw[i] * 0.5f) * kSize};
        }
        const auto edge = [](glm::vec2 p, glm::vec2 q, glm::vec2 r) { return (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x); };
        const float area = edge(s[0], s[1], s[2]);
        if (area >= 0) return; // back face (counter-clockwise in NDC is front; rows run down here)
        const int x0 = std::max(0, int(std::floor(std::min({s[0].x, s[1].x, s[2].x})))), x1 = std::min(kSize - 1, int(std::max({s[0].x, s[1].x, s[2].x})));
        const int y0 = std::max(0, int(std::floor(std::min({s[0].y, s[1].y, s[2].y})))), y1 = std::min(kSize - 1, int(std::max({s[0].y, s[1].y, s[2].y})));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const glm::vec2 p(float(x) + 0.5f, float(y) + 0.5f);
                const float b0 = edge(s[1], s[2], p) / area, b1 = edge(s[2], s[0], p) / area, b2 = edge(s[0], s[1], p) / area;
                if (b0 < 0 || b1 < 0 || b2 < 0) continue;
                img[size_t(y * kSize + x)] += (b0 * vw[0] + b1 * vw[1] + b2 * vw[2]) / (b0 * iw[0] + b1 * iw[1] + b2 * iw[2]);
            }
    };
    const auto tri = [&](size_t a, size_t b, size_t c) { // clipped against the near plane (z > -w) first
        const V in[3] = {verts[a], verts[b], verts[c]};
        if (in[0].v <= 0 && in[1].v <= 0 && in[2].v <= 0) return;
        V poly[4];
        int m = 0;
        for (int i = 0; i < 3; ++i) {
            const V &p = in[i], &q = in[(i + 1) % 3];
            const float dp = p.c.z + p.c.w, dq = q.c.z + q.c.w;
            if (dp >= 0) poly[m++] = p;
            if ((dp >= 0) != (dq >= 0)) {
                const float f = dp / (dp - dq);
                poly[m++] = {glm::mix(p.c, q.c, f), p.v + (q.v - p.v) * f};
            }
        }
        for (int i = 1; i + 1 < m; ++i) fill(poly[0], poly[i], poly[i + 1]);
    };
    for (size_t ca = 0; ca + 2 <= size_t(g); ++ca) // 0x6D6640 UnderwaterRays_BuildMesh: the four side walls of every masked cell
        for (size_t cb = 0; cb + 2 <= size_t(g); ++cb) {
            if (!rec.mask[cb * size_t(g) + ca]) continue;
            const size_t A = size_t(g) * ca + cb, B = A + size_t(g);
            tri(B, B + 1, B + 1 + n), tri(B, B + 1 + n, B + n), tri(A, B, B + n), tri(A, B + n, A + n);
            tri(A, A + n, A + 1 + n), tri(A, A + 1 + n, A + 1), tri(A + 1, B + 1 + n, B + 1), tri(A + 1, A + 1 + n, B + 1 + n);
        }
    for (size_t i = 0; i < img.size(); ++i) out[i] = uint8_t(std::lround(std::clamp(img[i], 0.0f, 1.0f) * 255.0f)); // A8R8G8B8
    return true;
}

namespace {
std::string withVersion(const char* source, bool vulkan) {
    (void)vulkan; // the files carry #version 460; glslc defines VULKAN for the descriptor syntax
    return source;
}
// GL has no #include: splice the shared files in place of their #include lines (glslc resolves them for Vulkan); every
// occurrence (waves.glsl and water_surface.glsl have include guards; water_surface.glsl, which includes waves.glsl,
// expands first).
std::string expandIncludes(std::string s) {
    const std::pair<const char*, const char*> files[] = {{"#include \"sun.glsl\"", sunGlsl()},
                                                         {"#include \"shaders/water_surface.glsl\"", kWaterSurface},
                                                         {"#include \"shaders/waves.glsl\"", kWaves},
                                                         {"#include \"shaders/uw_medium.glsl\"", kUwMedium},
                                                         {"#include \"shaders/fluid.glsl\"", kFluid}};
    for (const auto& [line, text] : files)
        for (size_t at; (at = s.find(line)) != std::string::npos;) s.replace(at, std::strlen(line), text);
    return s;
}
} // namespace

std::string waterVertexSource(bool vulkan, bool tessellated) {
    std::string s = expandIncludes(withVersion(kWaterVert, vulkan));
    if (tessellated) s.insert(s.find('\n') + 1, "#define OU_TESS 1\n"); // after #version (glslc: -DOU_TESS)
    return s;
}
std::string waterTessControlSource(bool vulkan) { return withVersion(kWaterTesc, vulkan); }
std::string waterTessEvalSource(bool vulkan) { return expandIncludes(withVersion(kWaterTese, vulkan)); }
std::string waterFragmentSource(bool vulkan) { return expandIncludes(withVersion(kWaterFrag, vulkan)); }

std::string splashVertexSource(bool vulkan) { return expandIncludes(withVersion(kSplashVert, vulkan)); }
std::string splashSplatSource(bool vulkan) { return withVersion(kSplashSplat, vulkan); }
std::string splashScreenVertexSource(bool vulkan) { return withVersion(kSplashScreen, vulkan); }
std::string splashBlurSource(bool vulkan) { return expandIncludes(withVersion(kSplashBlur, vulkan)); }
std::string splashCompositeSource(bool vulkan) { return expandIncludes(withVersion(kSplashComposite, vulkan)); }

namespace {
// The particle shaders' own includes (the post pass's underwater / atmosphere files and uw_*.glsl), then the shared ones.
std::string expandParticleIncludes(const char* source) {
    std::string s = source;
    const std::pair<const char*, const char*> files[] = {{"#include \"shaders/underwater.glsl\"", kUnderwater},
                                                         {"#include \"shaders/atmosphere.glsl\"", kAtmosphere},
                                                         {"#include \"shaders/uw_particles.glsl\"", kUwParticles},
                                                         {"#include \"shaders/uw_light.glsl\"", kUwLight}};
    for (const auto& [line, text] : files)
        for (size_t at; (at = s.find(line)) != std::string::npos;) s.replace(at, std::strlen(line), text);
    return expandIncludes(std::move(s));
}
float uwSurfaceZ(const WaterBlock& wb) { return wb.detail.w > 0.5f ? wb.volumes[1].z : wb.eye.z; } // = uw_medium ouUwSurfaceZ
} // namespace

UwParticlePush uwParticlePush(const Camera& camera, const WaterBlock& wb) {
    const glm::vec3 right = camera.right(), up = glm::cross(camera.forward(), right);
    return {wb.viewProj, wb.eye, glm::vec4(right, 0), glm::vec4(up, 0),
            glm::vec4(float(kUwSnowCount), uwSurfaceZ(wb), ocean::kMetre, 0)};
}
std::string uwSnowVertexSource(bool) { return expandParticleIncludes(kUwSnowVert); }
std::string uwSnowFragmentSource(bool) { return expandParticleIncludes(kUwSnowFrag); }
std::string uwBubbleVertexSource(bool) { return expandParticleIncludes(kUwBubbleVert); }
std::string uwBubbleFragmentSource(bool) { return expandParticleIncludes(kUwBubbleFrag); }

UwGrade uwGrade(const WaterBlock& wb) {
    if (wb.fogColor.w <= 0.5f || wb.waterPass[2].x <= 0.0f || wb.detail.w <= 0.5f || wb.eye.z >= wb.volumes[1].z) return {};
    // main.js: ek = sat((-cam.y - 8) / 26), cam.y = the eye's ag height (shaders/uw_medium.glsl agEye), through agLightY [I]
    // (the light terms' depth, soft past 20 m towards 56 m) as the light it exposes for
    const float y = std::min(0.0f, (wb.eye.z - wb.volumes[1].z) / ocean::kMetre);
    const float ly = y >= -20.0f ? y : -20.0f - 36.0f * (1.0f - std::exp((y + 20.0f) / 36.0f));
    const float ek = std::clamp((-ly - 8.0f) / 26.0f, 0.0f, 1.0f);
    return {true, 0.62f * (0.6f + 0.4f * ek), std::min(wb.waterPass[2].x, 1.0f)};
}
std::string uwBloomSource() { return kUwBloom; }
std::string uwGradeSource() { return kUwGrade; }

std::string underwaterPostSource(bool vulkan) {
    return expandIncludes(std::string(vulkan ? "#define VULKAN 1\n" : "") + kUnderwater + kAtmosphere + kFilter);
}

bool underwaterShaftsActive(const WaterBlock& b) {
    return b.fogColor.w > 0.5f && b.sunColor.w > 0.0f && b.sunDir.z >= 0.05f && b.detail.w > 0.5f && b.eye.z < b.volumes[1].z &&
           b.medium.w > 0.0f; // medium.w: the time of day's sunlight (0 by moonlight)
}

std::string underwaterShaftSource(int pass) {
    std::string s = kShaftSources[std::clamp(pass, 0, 1)];
    for (const auto& [line, text] : {std::pair{"#include \"shaders/underwater.glsl\"", kUnderwater},
                                     std::pair{"#include \"shaders/atmosphere.glsl\"", kAtmosphere}})
        if (const size_t at = s.find(line); at != std::string::npos) s.replace(at, std::strlen(line), text);
    return expandIncludes(std::move(s));
}

std::string agWaterSource() { return kAgWaterFrag; }
std::string agCausticSource(bool vertex) { return kAgCaustics[vertex ? 0 : 1]; }

} // namespace ou::render
