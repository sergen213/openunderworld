#include "config/Config.hpp"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <fstream>
#include <stdexcept>

namespace ou::config {

namespace {
fs::path xdg(const char* var, const char* fallback) {
    if (const char* v = std::getenv(var); v && *v == '/') return v;
    const char* home = std::getenv("HOME");
    return fs::path(home ? home : "/tmp") / fallback;
}
} // namespace

fs::path configHome() { return xdg("XDG_CONFIG_HOME", ".config"); }
fs::path dataHome() { return xdg("XDG_DATA_HOME", ".local/share"); }
fs::path stateHome() { return xdg("XDG_STATE_HOME", ".local/state"); }
fs::path defaultConfigPath() { return configHome() / "openunderworld" / "config.json"; }

namespace {
// Strand hair presets (docs/hair/ENGINE_ARCHITECTURE.md §2.8; Phase F tunes them by measurement). Original keeps the
// GraphicsSettings defaults: it runs no hair work. Adaptive = High's fields, its strand count scaled to hair_budget_ms.
struct HairPreset { int simRate, iterations, collision, transparency, shadows; bool rt; };
constexpr HairPreset kHairPresets[] = {
    {120, 2, 0, 0, 1, false}, // original
    {60, 1, 0, 0, 1, false},  // low
    {120, 2, 1, 0, 1, false}, // medium
    {120, 3, 1, 0, 2, true},  // high (transparency opaque: blended costs 0.4-2.2 ms more at 4K, docs/hair/OIT.md §5)
    {120, 4, 1, 1, 2, true},  // ultra
    {240, 5, 1, 1, 2, true},  // cinematic
    {120, 3, 1, 0, 2, true},  // adaptive
};
static_assert(std::size(kHairPresets) == kHairQualities.size());

int pick(std::string_view what, const std::string& value, std::initializer_list<std::string_view> names, int presetValue) {
    if (value == "auto") return presetValue;
    int i = 0;
    for (const auto n : names) {
        if (n == value) return i;
        ++i;
    }
    std::string list;
    for (const auto n : names) list += std::string(list.empty() ? "" : ", ") + std::string(n);
    throw std::runtime_error(std::string(what) + " must be auto, " + list + ", got " + value);
}

void resolveHair(const GraphicsConfig& g, GraphicsSettings& s) {
    const auto q = std::find(kHairQualities.begin(), kHairQualities.end(), g.hair);
    if (q == kHairQualities.end()) throw std::runtime_error("hair must be original, low, medium, high, ultra, cinematic or adaptive, got " + g.hair);
    s.hair = int(q - kHairQualities.begin());
    const HairPreset& p = kHairPresets[s.hair];
    if (g.hairSimRate != 0 && g.hairSimRate != 60 && g.hairSimRate != 120 && g.hairSimRate != 240)
        throw std::runtime_error("hair sim rate must be 0, 60, 120 or 240, got " + std::to_string(g.hairSimRate));
    s.hairSimRate = g.hairSimRate ? g.hairSimRate : p.simRate;
    if (g.hairIterations < 0 || g.hairIterations > 20) throw std::runtime_error("hair iterations must be within 0..20");
    s.hairIterations = g.hairIterations ? g.hairIterations : p.iterations;
    if (!(g.hairThickness >= 0.25f && g.hairThickness <= 4.0f)) throw std::runtime_error("hair thickness must be within 0.25..4.0");
    s.hairThickness = g.hairThickness;
    s.hairCollision = pick("hair collision", g.hairCollision, {"capsules", "sdf"}, p.collision);
    s.hairTransparency = pick("hair transparency", g.hairTransparency, {"opaque", "blended"}, p.transparency);
    s.hairShadows = pick("hair shadows", g.hairShadows, {"off", "map", "deep"}, p.shadows);
    s.hairWind = g.hairWind.value_or(true);
    s.hairWetness = g.hairWetness.value_or(true);
    s.hairRt = g.hairRt.value_or(p.rt) && s.rt > 0; // hair rays ride the scene's RT: off with it (ENGINE_ARCHITECTURE §2.7)
    if (g.hairBudgetMs != 0 && !(g.hairBudgetMs >= 0.1f && g.hairBudgetMs <= 5.0f))
        throw std::runtime_error("hair budget must be 0 or within 0.1..5.0 ms");
    s.hairBudgetMs = g.hairBudgetMs ? g.hairBudgetMs : 0.8f;
    const auto st = std::find(kHairStyles.begin(), kHairStyles.end(), g.hairStyle);
    if (st == kHairStyles.end()) throw std::runtime_error("hair style must be ponytail or braid, got " + g.hairStyle);
    s.hairStyle = int(st - kHairStyles.begin());
}
} // namespace

GraphicsSettings resolve(const GraphicsConfig& g) {
    GraphicsSettings s;
    if (g.preset == "enhanced") s.msaa = 4, s.shadows = true;
    else if (g.preset != "original") throw std::runtime_error("graphics preset must be original or enhanced, got " + g.preset);
    if (g.msaa != 0 && g.msaa != 1 && g.msaa != 2 && g.msaa != 4 && g.msaa != 8)
        throw std::runtime_error("msaa must be 1, 2, 4 or 8");
    if (g.msaa) s.msaa = g.msaa;
    s.shadows = g.shadows.value_or(s.shadows);
    // Original with TRU's shaders: `shadows` is tru.exe's own PSSM (on unless turned off), not our shadow map.
    if (g.preset == "original" && g.originalShaders.value_or(true)) s.pssm = g.shadows.value_or(true), s.shadows = false;
    s.fxaa = g.fxaa.value_or(s.fxaa);
    s.hdr = g.hdr.value_or(s.hdr);
    s.originalShaders = g.originalShaders.value_or(s.originalShaders);
    if (g.rt == "shadows") s.rt = 1;
    else if (g.rt == "full") s.rt = 2;
    else if (g.rt == "auto") s.rt = g.preset == "enhanced" ? 1 : 0;
    else if (g.rt != "off") throw std::runtime_error("rt must be auto, off, shadows or full, got " + g.rt);
    if (s.rt && g.preset != "enhanced") throw std::runtime_error("rt needs the enhanced preset");
    if (g.rtQuality == "low") s.rtRays = 1;
    else if (g.rtQuality == "high") s.rtRays = 4;
    else if (g.rtQuality != "medium") throw std::runtime_error("rt quality must be low, medium or high, got " + g.rtQuality);
    if (g.rtProfile == "balanced") s.rtProfile = 1;
    else if (g.rtProfile == "high_refresh") s.rtProfile = 2;
    else if (g.rtProfile != "quality") throw std::runtime_error("rt profile must be quality, balanced or high_refresh, got " + g.rtProfile);
    s.rtLights = s.rt != 0 && g.rtLights.value_or(s.rt == 2); // needs RT; an explicit override wins over the mode
    s.rtReflections = s.rt != 0 && g.rtReflections.value_or(s.rt == 2); // explicit on also works with rt shadows
    if (g.ao == "auto") s.ao = g.preset == "enhanced" ? 1 : 0;
    else if (g.ao == "off") s.ao = 0;
    else if (g.ao == "cortao") s.ao = 1;
    else if (g.ao == "rt") s.ao = 2;
    else throw std::runtime_error("ao must be auto, off, cortao or rt, got " + g.ao);
    if (g.aoQuality == "low") s.aoSamples = 8;
    else if (g.aoQuality == "medium") s.aoSamples = 12;
    else if (g.aoQuality == "high") s.aoSamples = 16;
    else if (g.aoQuality == "ultra") s.aoSamples = 32;
    else throw std::runtime_error("ao quality must be low, medium, high or ultra, got " + g.aoQuality);
    s.rtGi = s.rt != 0 && g.rtGi.value_or(s.rt == 2);
    if (g.water == "enhanced") s.water = 1;
    else if (g.water == "original") s.water = 0;
    else if (g.water == "auto") s.water = g.preset == "enhanced" ? 1 : 0;
    else throw std::runtime_error("water must be auto, original or enhanced, got " + g.water);
    const bool enhanced = g.preset == "enhanced";
    if (g.waterDetail == "high") s.waterDetail = true;
    else if (g.waterDetail == "auto") s.waterDetail = enhanced && s.water == 1;
    else if (g.waterDetail != "standard") throw std::runtime_error("water detail must be auto, standard or high, got " + g.waterDetail);
    const auto wc = std::find(kWaterColors.begin(), kWaterColors.end(), g.waterColor);
    if (wc == kWaterColors.end())
        throw std::runtime_error("water color must be auto, original, emerald, coral_lagoon, pelagic_cobalt, mineral_jade, "
                                 "subpolar_slate or clear, got " + g.waterColor);
    s.waterColor = int(wc - kWaterColors.begin());
    if (g.ocean == "fft") s.oceanFft = true;
    else if (g.ocean == "procedural") s.oceanFft = false;
    else throw std::runtime_error("ocean must be fft or procedural, got " + g.ocean);
    if (g.atmosphere == "auto") s.atmosphere = enhanced ? 2 : 0;
    else if (g.atmosphere == "off") s.atmosphere = 0;
    else if (g.atmosphere == "low") s.atmosphere = 1;
    else if (g.atmosphere == "medium") s.atmosphere = 2;
    else if (g.atmosphere == "high") s.atmosphere = 3;
    else throw std::runtime_error("atmosphere must be auto, off, low, medium or high, got " + g.atmosphere);
    s.lightShafts = g.lightShafts.value_or(true);
    s.cineDof = g.cineDof.value_or(false);
    s.snowAccumulation = g.snowAccumulation.value_or(true);
    if (g.weather == "auto") s.weather = enhanced ? 1 : 0;
    else if (g.weather == "off") s.weather = 0;
    else if (g.weather == "rain") s.weather = 2;
    else if (g.weather == "snow") s.weather = 3;
    else throw std::runtime_error("weather must be auto, off, rain or snow, got " + g.weather);
    if (!(g.brightness >= 0.5f && g.brightness <= 2.0f)) throw std::runtime_error("brightness must be within 0.5..2.0");
    s.brightness = g.brightness;
    if (g.tonemap == "agx") s.tonemap = 1;
    else if (g.tonemap != "original") throw std::runtime_error("tonemap must be original or agx, got " + g.tonemap);
    s.fsr4 = g.upscaler == "fsr4";
    s.fsr = s.fsr4 || g.upscaler == "fsr";
    if (!s.fsr && g.upscaler != "off") throw std::runtime_error("upscaler must be off, fsr or fsr4, got " + g.upscaler);
    static const std::string kFsrQuality[] = {"native", "quality", "balanced", "performance", "ultra_performance"};
    const auto q = std::find(std::begin(kFsrQuality), std::end(kFsrQuality), g.fsrQuality);
    if (q == std::end(kFsrQuality))
        throw std::runtime_error("fsr quality must be native, quality, balanced, performance or ultra_performance, got " + g.fsrQuality);
    s.fsrQuality = int(q - std::begin(kFsrQuality));
    if (!(g.sharpness >= 0.0f && g.sharpness <= 1.0f)) throw std::runtime_error("sharpness must be within 0..1");
    s.sharpness = g.sharpness;
    if (g.frameGeneration && !s.fsr) throw std::runtime_error("frame generation needs upscaler fsr or fsr4");
    s.frameGeneration = g.frameGeneration;
    s.effects = g.effects;
    s.antiLag = g.antiLag;
    s.bloom = g.bloom;
    const auto tod = std::find(kTimesOfDay.begin(), kTimesOfDay.end(), g.timeOfDay);
    if (tod == kTimesOfDay.end()) throw std::runtime_error("time of day must be default, day, night or cycle, got " + g.timeOfDay);
    s.timeOfDay = int(tod - kTimesOfDay.begin());
    if (!(g.dayLength >= 1.0f && g.dayLength <= 240.0f)) throw std::runtime_error("day length must be within 1..240 minutes");
    s.dayLength = g.dayLength;
    resolveHair(g, s);
    const auto cull = std::find(kCullings.begin(), kCullings.end(), g.culling);
    if (cull == kCullings.end()) throw std::runtime_error("culling must be off, basic or full, got " + g.culling);
    s.culling = int(cull - kCullings.begin());
    s.cullDistance = g.cullDistance, s.cullPixels = g.cullPixels.value_or(enhanced ? 1.0f : 0.0f);
    if (!(s.cullDistance >= 0 && s.cullDistance <= 1e6f)) throw std::runtime_error("cull distance must be within 0..1000000");
    if (!(s.cullPixels >= 0 && s.cullPixels <= 1e6f)) throw std::runtime_error("cull pixels must be within 0..1000000");
    return s;
}

bool applyGraphicsFlag(GraphicsConfig& g, std::string_view flag, std::string_view value) {
    if (flag == "--shadows" || flag == "--fxaa" || flag == "--hdr" || flag == "--shafts" || flag == "--snow-accumulation") {
        if (value != "on" && value != "off") throw std::runtime_error(std::string(flag) + " wants on or off");
        (flag == "--shadows" ? g.shadows : flag == "--fxaa" ? g.fxaa : flag == "--hdr" ? g.hdr
                                         : flag == "--shafts" ? g.lightShafts : g.snowAccumulation) = value == "on";
    } else if (flag == "--shaders") {
        if (value != "original" && value != "generic") throw std::runtime_error("--shaders wants original or generic");
        g.originalShaders = value == "original";
    } else if (flag == "--preset") g.preset = value;
    else if (flag == "--msaa") g.msaa = std::atoi(std::string(value).c_str());
    else if (flag == "--rt") g.rt = value;
    else if (flag == "--water") g.water = value;
    else if (flag == "--water-detail") g.waterDetail = value;
    else if (flag == "--water-color") g.waterColor = value;
    else if (flag == "--ocean") g.ocean = value;
    else if (flag == "--atmosphere") g.atmosphere = value;
    else if (flag == "--weather") g.weather = value;
    else if (flag == "--rt-quality") g.rtQuality = value;
    else if (flag == "--rt-profile") g.rtProfile = value;
    else if (flag == "--rt-reflections") {
        if (value != "on" && value != "off") throw std::runtime_error("--rt-reflections wants on or off");
        g.rtReflections = value == "on";
    }
    else if (flag == "--brightness") g.brightness = std::strtof(std::string(value).c_str(), nullptr);
    else if (flag == "--tonemap") g.tonemap = value;
    else if (flag == "--upscaler") g.upscaler = value;
    else if (flag == "--fsr-quality") g.fsrQuality = value;
    else if (flag == "--sharpness") g.sharpness = std::strtof(std::string(value).c_str(), nullptr);
    else if (flag == "--frame-generation" || flag == "--fx" || flag == "--anti-lag" || flag == "--bloom") {
        if (value != "on" && value != "off") throw std::runtime_error(std::string(flag) + " wants on or off");
        (flag == "--fx" ? g.effects : flag == "--anti-lag" ? g.antiLag : flag == "--bloom" ? g.bloom : g.frameGeneration) = value == "on";
    }
    else if (flag == "--rt-lights") {
        if (value != "on" && value != "off") throw std::runtime_error("--rt-lights wants on or off");
        g.rtLights = value == "on";
    }
    else if (flag == "--rt-gi") {
        if (value != "on" && value != "off") throw std::runtime_error("--rt-gi wants on or off");
        g.rtGi = value == "on";
    }
    else if (flag == "--hair-wind" || flag == "--hair-wetness" || flag == "--hair-rt") {
        if (value != "on" && value != "off") throw std::runtime_error(std::string(flag) + " wants on or off");
        (flag == "--hair-wind" ? g.hairWind : flag == "--hair-wetness" ? g.hairWetness : g.hairRt) = value == "on";
    }
    else if (flag == "--hair") g.hair = value;
    else if (flag == "--hair-sim-rate") g.hairSimRate = std::atoi(std::string(value).c_str());
    else if (flag == "--hair-iterations") g.hairIterations = std::atoi(std::string(value).c_str());
    else if (flag == "--hair-thickness") g.hairThickness = std::strtof(std::string(value).c_str(), nullptr);
    else if (flag == "--hair-collision") g.hairCollision = value;
    else if (flag == "--hair-transparency") g.hairTransparency = value;
    else if (flag == "--hair-shadows") g.hairShadows = value;
    else if (flag == "--hair-budget") g.hairBudgetMs = std::strtof(std::string(value).c_str(), nullptr);
    else if (flag == "--hair-style") g.hairStyle = value;
    else if (flag == "--culling") g.culling = value;
    else if (flag == "--cull-distance") g.cullDistance = std::strtof(std::string(value).c_str(), nullptr);
    else if (flag == "--cull-pixels") g.cullPixels = std::strtof(std::string(value).c_str(), nullptr);
    else if (flag == "--ao") g.ao = value;
    else if (flag == "--ao-quality") g.aoQuality = value;
    else if (flag == "--time-of-day") g.timeOfDay = value;
    else if (flag == "--day-length") g.dayLength = std::strtof(std::string(value).c_str(), nullptr);
    else return false;
    return true;
}

const std::vector<std::string>& bindableActions() {
    static const std::vector<std::string> a = {"forward", "back", "left", "right", "walk", "sprint", "jump", "drop", "interact",
                                               "draw", "fire", "aim", "switch", "weapon", "heal", "grapple", "save", "load", "hint", "answer", "pda",
                                               "light", "grenade", "recenter", "camera", "pause", "menu_up", "menu_down", "menu_left",
                                               "menu_right", "menu_accept", "menu_back", "menu_delete", "menu_alt", "manual_aim"};
    return a;
}

// tru.exe's defaults (0x487710 Input_SetDefaultBindings: virtual pad button -> key; docs/GAMEPLAY.md "Controls" has the full table). Keys of
// actions the original lacks (draw, switch, save, load, hint, answer) are ours.
InputConfig::InputConfig()
    : bindings{{"forward", {"W", "Up"}},
               {"back", {"S", "Down"}},
               {"left", {"A", "Left"}},
               {"right", {"D", "Right"}},
               {"walk", {"Left Alt"}},                         // button 20; pads walk by a light stick
               {"sprint", {"Left Shift", "Pad leftshoulder"}}, // button 6 (LB)
               {"jump", {"Space", "Pad a"}},                   // 3 (A)
               {"drop", {"Left Ctrl", "Pad b"}},               // 2 (B)
               {"interact", {"E", "Pad y"}},                   // 0 (Y)
               {"draw", {"X"}},                                // none: target lock draws
               {"fire", {"Mouse Left", "H", "Pad righttrigger"}},  // 5 (RT)
               {"aim", {"Mouse Right", "G", "Pad lefttrigger"}},   // 4 (LT), target lock
               {"switch", {}},                                 // none: the original has no change-target button
               {"manual_aim", {"Z", "Pad rightstick"}},        // 9 (RS click): manual aim; with a lock, focused fire
               {"weapon", {"R", "Pad dpright"}},               // 15
               {"heal", {"V", "Pad dpup"}},                    // 12
               {"grapple", {"Q", "Pad x"}},                    // 1 (X)
               {"save", {"F5"}},
               {"load", {"F9"}},
               {"hint", {"F2"}}, // PDA Hint / Answer (help on demand, locals.bin 168/169)
               {"answer", {"F3"}},
               {"pda", {"Tab", "Pad back"}},                   // 11
               {"light", {"F", "Pad dpleft"}},                 // 14
               {"grenade", {"CapsLock", "Pad rightshoulder"}},  // 7 (RB)
               {"recenter", {"Q", "Pad leftstick"}},           // 8 (LS click; patch 1.1, Q as the grapple)
               {"camera", {"T", "Pad dpdown"}},                // 13: the field camera
               {"pause", {"Escape", "Pad start"}},             // 10
               // Menus: tru.exe's arrows / Return / Escape / BackSpace (prompt keys 25..27) and the pad's d-pad / A / B / Y [O];
               // WASD and Space as ou-game had them, E / pad X the PDA's second prompt (TASK) [I].
               {"menu_up", {"Up", "W", "Pad dpup"}},
               {"menu_down", {"Down", "S", "Pad dpdown"}},
               {"menu_left", {"Left", "A", "Pad dpleft"}},
               {"menu_right", {"Right", "D", "Pad dpright"}},
               {"menu_accept", {"Return", "Keypad Enter", "Space", "Pad a"}},
               {"menu_back", {"Escape", "Pad b", "Pad start"}},
               {"menu_delete", {"Backspace", "Delete", "Pad y"}},
               {"menu_alt", {"E", "Pad x"}}} {}

namespace {
// Defaults before 0.12 (Shift walked, Alt sprinted): a config that still holds one of these gets today's default.
const std::map<std::string, std::vector<std::string>, std::less<>> kOldDefaults = {
    {"walk", {"Left Shift", "Right Shift", "Pad leftshoulder"}}, {"sprint", {"Left Alt", "Pad leftstick"}},
    {"drop", {"Left Ctrl", "Right Ctrl", "C", "Pad b"}}, {"interact", {"E", "Pad x"}}, {"draw", {"F", "Pad y"}},
    {"fire", {"Mouse Left", "Pad righttrigger"}}, {"aim", {"Mouse Right", "Pad lefttrigger"}},
    {"switch", {"Q", "Pad rightstick"}}, {"weapon", {"X", "Pad dpright"}}, {"heal", {"H", "Pad dpup"}},
    {"grapple", {"G", "Pad rightshoulder"}}, {"hint", {"T"}}, {"answer", {"Y"}}, {"pda", {"Tab"}},
    {"light", {"L", "Pad dpleft"}}, {"grenade", {"R", "Pad dpdown"}}};
bool oldDefault(const std::string& action, const std::vector<std::string>& inputs) {
    const auto o = kOldDefaults.find(action);
    // Before manual aim existed `switch` held its key (Z / right stick click): such a config hands it over.
    if (action == "switch" && inputs == std::vector<std::string>{"Z", "Pad rightstick"}) return true;
    return (o != kOldDefaults.end() && o->second == inputs) || (action == "pda" && inputs == std::vector<std::string>{"1"});
}

// The JSON document's settings; `where` prefixes the errors. Throws std::runtime_error on a bad value.
Config fromJson(const nlohmann::json& j, const fs::path& where) {
    Config c;
    try {
        if (!j.is_object()) throw std::runtime_error("not a JSON object");
        c.gameDir = j.value("game_dir", c.gameDir);
        c.drm = j.value("drm", c.drm);
        c.renderer = j.value("renderer", c.renderer);
        c.width = j.value("width", c.width);
        c.height = j.value("height", c.height);
        c.fullscreen = j.value("fullscreen", c.fullscreen);
        if (const float fov = j.value("fov", 60.0f); fov != 60.0f) c.fov = fov; // 60: the old always-written default
        c.vsync = j.value("vsync", c.vsync);
        if (auto u = j.find("updates"); u != j.end()) {
            c.updatesEnabled = u->value("enabled", c.updatesEnabled);
            c.updateChannel = u->value("channel", c.updateChannel);
            c.updateManifestUrl = u->value("manifest_url", c.updateManifestUrl);
        }
        if (auto g = j.find("graphics"); g != j.end()) {
            c.graphics.preset = g->value("preset", c.graphics.preset);
            c.graphics.msaa = g->value("msaa", c.graphics.msaa);
            for (auto [key, field] : {std::pair{"shadows", &c.graphics.shadows}, std::pair{"fxaa", &c.graphics.fxaa}, std::pair{"hdr", &c.graphics.hdr}})
                if (g->contains(key)) *field = g->at(key).get<bool>();
            c.graphics.rt = g->value("rt", c.graphics.rt);
            c.graphics.water = g->value("water", c.graphics.water);
            c.graphics.waterDetail = g->value("water_detail", c.graphics.waterDetail);
            c.graphics.waterColor = g->value("water_color", c.graphics.waterColor);
            c.graphics.ocean = g->value("ocean", c.graphics.ocean);
            c.graphics.atmosphere = g->value("atmosphere", c.graphics.atmosphere);
            c.graphics.weather = g->value("weather", c.graphics.weather);
            if (g->contains("light_shafts")) c.graphics.lightShafts = g->at("light_shafts").get<bool>();
            if (g->contains("cine_dof")) c.graphics.cineDof = g->at("cine_dof").get<bool>();
            if (g->contains("snow_accumulation")) c.graphics.snowAccumulation = g->at("snow_accumulation").get<bool>();
            c.graphics.rtQuality = g->value("rt_quality", c.graphics.rtQuality);
            c.graphics.rtProfile = g->value("rt_profile", c.graphics.rtProfile);
            if (g->contains("rt_lights")) c.graphics.rtLights = g->at("rt_lights").get<bool>();
            if (g->contains("rt_reflections")) c.graphics.rtReflections = g->at("rt_reflections").get<bool>();
            c.graphics.ao = g->value("ao", c.graphics.ao); // the old rt_ao key is ignored
            c.graphics.aoQuality = g->value("ao_quality", c.graphics.aoQuality);
            if (g->contains("rt_gi")) c.graphics.rtGi = g->at("rt_gi").get<bool>();
            if (g->contains("original_shaders")) c.graphics.originalShaders = g->at("original_shaders").get<bool>();
            c.graphics.brightness = g->value("brightness", c.graphics.brightness);
            c.graphics.tonemap = g->value("tonemap", c.graphics.tonemap);
            c.graphics.upscaler = g->value("upscaler", c.graphics.upscaler);
            c.graphics.fsrQuality = g->value("fsr_quality", c.graphics.fsrQuality);
            c.graphics.sharpness = g->value("sharpness", c.graphics.sharpness);
            c.graphics.frameGeneration = g->value("frame_generation", c.graphics.frameGeneration);
            c.graphics.effects = g->value("effects", c.graphics.effects);
            c.graphics.antiLag = g->value("anti_lag", c.graphics.antiLag);
            c.graphics.bloom = g->value("bloom", c.graphics.bloom);
            c.graphics.timeOfDay = g->value("time_of_day", c.graphics.timeOfDay);
            c.graphics.dayLength = g->value("day_length", c.graphics.dayLength);
            c.graphics.hair = g->value("hair", c.graphics.hair);
            c.graphics.hairSimRate = g->value("hair_sim_rate", c.graphics.hairSimRate);
            c.graphics.hairIterations = g->value("hair_iterations", c.graphics.hairIterations);
            c.graphics.hairThickness = g->value("hair_thickness", c.graphics.hairThickness);
            c.graphics.hairCollision = g->value("hair_collision", c.graphics.hairCollision);
            c.graphics.hairTransparency = g->value("hair_transparency", c.graphics.hairTransparency);
            c.graphics.hairShadows = g->value("hair_shadows", c.graphics.hairShadows);
            if (g->contains("hair_wind")) c.graphics.hairWind = g->at("hair_wind").get<bool>();
            if (g->contains("hair_wetness")) c.graphics.hairWetness = g->at("hair_wetness").get<bool>();
            if (g->contains("hair_rt")) c.graphics.hairRt = g->at("hair_rt").get<bool>();
            c.graphics.hairBudgetMs = g->value("hair_budget_ms", c.graphics.hairBudgetMs);
            c.graphics.hairStyle = g->value("hair_style", c.graphics.hairStyle);
            c.graphics.culling = g->value("culling", c.graphics.culling);
            c.graphics.cullDistance = g->value("cull_distance", c.graphics.cullDistance);
            if (g->contains("cull_pixels")) c.graphics.cullPixels = g->at("cull_pixels").get<float>();
        }
        if (auto in = j.find("controls"); in != j.end()) {
            c.controls.mouseSensitivity = in->value("mouse_sensitivity", c.controls.mouseSensitivity);
            c.controls.invertY = in->value("invert_y", c.controls.invertY);
            c.controls.invertX = in->value("invert_x", c.controls.invertX);
            c.controls.vibration = in->value("vibration", c.controls.vibration);
            c.controls.moveStick = in->value("move_stick", c.controls.moveStick);
            c.controls.lookStick = in->value("look_stick", c.controls.lookStick);
            if (!validStick(c.controls.moveStick) || !validStick(c.controls.lookStick))
                throw std::runtime_error("controls.move_stick / look_stick must be left, right or none");
            if (auto b = in->find("bindings"); b != in->end())
                for (const auto& [action, inputs] : b->items()) { // missing actions keep their defaults
                    if (!c.controls.bindings.contains(action)) throw std::runtime_error("unknown control action " + action);
                    auto v = inputs.get<std::vector<std::string>>();
                    if (!oldDefault(action, v)) c.controls.bindings[action] = std::move(v);
                }
        }
        if (auto g = j.find("game"); g != j.end()) {
            for (auto [key, field] : {std::pair{"sfx_volume", &c.game.sfxVolume}, std::pair{"music_volume", &c.game.musicVolume},
                                      std::pair{"cinematic_volume", &c.game.cinematicVolume}}) {
                *field = g->value(key, *field);
                if (*field < 0 || *field > 10) throw std::runtime_error(std::string("game.") + key + " must be 0..10");
            }
            for (auto [key, field] : {std::pair{"subtitles", &c.game.subtitles}, std::pair{"reticles", &c.game.reticles},
                                      std::pair{"helper_buttons", &c.game.helperButtons}, std::pair{"training_text", &c.game.trainingText}})
                *field = g->value(key, *field);
            c.game.language = g->value("language", c.game.language);
            c.game.tailoring = g->value("tailoring", c.game.tailoring);
            for (const int level : c.game.tailoring)
                if (level < 0 || level > 2) throw std::runtime_error("game.tailoring levels must be 0..2");
            c.game.traversal = g->value("traversal", c.game.traversal);
            if (c.game.traversal != "legacy" && c.game.traversal != "chart") throw std::runtime_error("game.traversal must be legacy or chart");
            c.game.camera = g->value("camera", c.game.camera);
            if (c.game.camera != "assisted" && c.game.camera != "original") throw std::runtime_error("game.camera must be assisted or original");
        }
        if (auto l = j.find("launcher"); l != j.end()) c.gameArgs = l->value("game_args", c.gameArgs);
    } catch (const std::exception& e) {
        throw std::runtime_error(where.string() + ": " + e.what());
    }
    const std::string path = where.string();
    if (c.renderer != "auto" && c.renderer != "opengl" && c.renderer != "vulkan")
        throw std::runtime_error(path + ": renderer must be auto, opengl or vulkan");
    if (c.width <= 0 || c.height <= 0 || (c.fov && (*c.fov <= 1.0f || *c.fov >= 179.0f)))
        throw std::runtime_error(path + ": bad width/height/fov");
    if (!(c.controls.mouseSensitivity >= 0.1f && c.controls.mouseSensitivity <= 10.0f))
        throw std::runtime_error(path + ": controls.mouse_sensitivity must be 0.1..10");
    try {
        resolve(c.graphics);
    } catch (const std::exception& e) {
        throw std::runtime_error(path + ": " + e.what());
    }
    return c;
}

nlohmann::json toJson(const Config& c) {
    nlohmann::json j = {
        {"game_dir", c.gameDir}, {"drm", c.drm}, {"renderer", c.renderer}, {"width", c.width},
        {"height", c.height}, {"fullscreen", c.fullscreen}, {"vsync", c.vsync},
        {"updates", {{"enabled", c.updatesEnabled}, {"channel", c.updateChannel}, {"manifest_url", c.updateManifestUrl}}},
    };
    auto& g = j["graphics"] = {{"preset", c.graphics.preset}, {"msaa", c.graphics.msaa}, {"rt", c.graphics.rt},
                               {"water", c.graphics.water}, {"water_detail", c.graphics.waterDetail}, {"ocean", c.graphics.ocean},
                               {"water_color", c.graphics.waterColor},
                               {"atmosphere", c.graphics.atmosphere}, {"weather", c.graphics.weather},
                               {"rt_quality", c.graphics.rtQuality}, {"rt_profile", c.graphics.rtProfile}, {"ao", c.graphics.ao}, {"ao_quality", c.graphics.aoQuality},
                               {"brightness", c.graphics.brightness}, {"tonemap", c.graphics.tonemap},
                               {"upscaler", c.graphics.upscaler}, {"fsr_quality", c.graphics.fsrQuality},
                               {"sharpness", c.graphics.sharpness}, {"frame_generation", c.graphics.frameGeneration},
                               {"effects", c.graphics.effects}, {"bloom", c.graphics.bloom}, {"anti_lag", c.graphics.antiLag},
                               {"time_of_day", c.graphics.timeOfDay}, {"day_length", c.graphics.dayLength},
                               {"hair", c.graphics.hair}, {"hair_sim_rate", c.graphics.hairSimRate},
                               {"hair_iterations", c.graphics.hairIterations}, {"hair_thickness", c.graphics.hairThickness},
                               {"hair_collision", c.graphics.hairCollision}, {"hair_transparency", c.graphics.hairTransparency},
                               {"hair_shadows", c.graphics.hairShadows}, {"hair_budget_ms", c.graphics.hairBudgetMs},
                               {"hair_style", c.graphics.hairStyle}, {"culling", c.graphics.culling},
                               {"cull_distance", c.graphics.cullDistance}};
    for (auto [key, field] : {std::pair{"shadows", &c.graphics.shadows}, std::pair{"fxaa", &c.graphics.fxaa}, std::pair{"hdr", &c.graphics.hdr}})
        if (*field) g[key] = **field;
    if (c.fov) j["fov"] = *c.fov; // unset: the preset's default (defaultFov)
    if (c.graphics.originalShaders) g["original_shaders"] = *c.graphics.originalShaders;
    if (c.graphics.rtGi) g["rt_gi"] = *c.graphics.rtGi;
    if (c.graphics.lightShafts) g["light_shafts"] = *c.graphics.lightShafts;
    if (c.graphics.cineDof) g["cine_dof"] = *c.graphics.cineDof;
    if (c.graphics.snowAccumulation) g["snow_accumulation"] = *c.graphics.snowAccumulation;
    if (c.graphics.rtLights) g["rt_lights"] = *c.graphics.rtLights;
    if (c.graphics.rtReflections) g["rt_reflections"] = *c.graphics.rtReflections;
    if (c.graphics.hairWind) g["hair_wind"] = *c.graphics.hairWind;
    if (c.graphics.hairWetness) g["hair_wetness"] = *c.graphics.hairWetness;
    if (c.graphics.hairRt) g["hair_rt"] = *c.graphics.hairRt;
    if (c.graphics.cullPixels) g["cull_pixels"] = *c.graphics.cullPixels;
    j["controls"] = {{"mouse_sensitivity", c.controls.mouseSensitivity}, {"invert_y", c.controls.invertY},
                     {"invert_x", c.controls.invertX}, {"vibration", c.controls.vibration}, {"move_stick", c.controls.moveStick},
                     {"look_stick", c.controls.lookStick}, {"bindings", c.controls.bindings}};
    j["game"] = {{"sfx_volume", c.game.sfxVolume}, {"music_volume", c.game.musicVolume}, {"cinematic_volume", c.game.cinematicVolume},
                 {"subtitles", c.game.subtitles}, {"reticles", c.game.reticles}, {"helper_buttons", c.game.helperButtons},
                 {"training_text", c.game.trainingText}, {"language", c.game.language}, {"tailoring", c.game.tailoring},
                 {"traversal", c.game.traversal}, {"camera", c.game.camera}};
    j["launcher"] = {{"game_args", c.gameArgs}};
    return j;
}

void writeAtomic(const fs::path& path, const nlohmann::json& j) {
    if (path.has_parent_path()) fs::create_directories(path.parent_path());
    fs::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::trunc);
        f << j.dump(2) << '\n';
        if (!f.flush()) throw std::runtime_error("cannot write " + tmp.string());
    }
    fs::rename(tmp, path);
}

// Copies onto `disk` every leaf where `edited` differs from `base` (objects recurse; arrays and scalars are leaves) and
// erases the keys `edited` dropped. Everything else in `disk`, including keys no Config field knows, stays as it is.
void applyChanges(nlohmann::json& disk, const nlohmann::json& base, const nlohmann::json& edited) {
    static const nlohmann::json kEmpty = nlohmann::json::object();
    for (const auto& [key, value] : edited.items()) {
        const auto b = base.find(key);
        if (b != base.end() && *b == value) continue;
        if (value.is_object()) {
            nlohmann::json& d = disk[key];
            if (!d.is_object()) d = nlohmann::json::object();
            applyChanges(d, b != base.end() && b->is_object() ? *b : kEmpty, value);
        } else {
            disk[key] = value;
        }
    }
    for (const auto& [key, value] : base.items())
        if (!edited.contains(key)) disk.erase(key);
}

// The file as JSON: missing -> an empty object. Throws on unreadable or malformed files.
nlohmann::json readJson(const fs::path& path) {
    std::ifstream f(path);
    if (!f) {
        if (!fs::exists(path)) return nlohmann::json::object();
        throw std::runtime_error("cannot read " + path.string());
    }
    try {
        return nlohmann::json::parse(f);
    } catch (const std::exception& e) {
        throw std::runtime_error(path.string() + ": " + e.what());
    }
}
} // namespace

Config load(const fs::path& path) { return fromJson(readJson(path), path); }

void save(const fs::path& path, const Config& c) { writeAtomic(path, toJson(c)); }

Config saveChanges(const fs::path& path, const Config& base, const Config& edited) {
    if (!fs::exists(path)) { // nothing to keep: every key, so the file lists them for hand edits
        Config merged = fromJson(toJson(edited), path);
        save(path, edited);
        return merged;
    }
    nlohmann::json disk = readJson(path);
    if (!disk.is_object()) throw std::runtime_error(path.string() + ": not a JSON object");
    applyChanges(disk, toJson(base), toJson(edited));
    Config merged = fromJson(disk, path); // nothing is written when the result would not load
    writeAtomic(path, disk);
    return merged;
}

} // namespace ou::config
