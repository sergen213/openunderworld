// Shared user configuration ($XDG_CONFIG_HOME/openunderworld/config.json), written by ou-launcher
// and read by ou-game/ou-viewer --config. Unknown keys are ignored; missing keys keep their defaults.
#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <map>
#include <vector>

namespace ou::config {

namespace fs = std::filesystem;

// GraphicsConfig::waterColor spellings; the index is GraphicsSettings::waterColor.
inline constexpr std::array<std::string_view, 8> kWaterColors{"auto",         "original",       "emerald", "coral_lagoon",
                                                               "pelagic_cobalt", "mineral_jade", "subpolar_slate", "clear"};
// GraphicsConfig::timeOfDay spellings; the index is GraphicsSettings::timeOfDay (= render::TimeOfDay).
inline constexpr std::array<std::string_view, 4> kTimesOfDay{"default", "day", "night", "cycle"};
// GraphicsConfig::hair spellings; the index is GraphicsSettings::hair (= hair::Quality).
inline constexpr std::array<std::string_view, 7> kHairQualities{"original", "low", "medium", "high", "ultra", "cinematic", "adaptive"};
// GraphicsConfig::culling spellings; the index is GraphicsSettings::culling.
inline constexpr std::array<std::string_view, 3> kCullings{"off", "basic", "full"};
// GraphicsConfig::hairStyle spellings; the index is GraphicsSettings::hairStyle (docs/hair/BRAID.md).
inline constexpr std::array<std::string_view, 2> kHairStyles{"ponytail", "braid"};

// Graphics preset plus per-feature overrides. "enhanced" (default) = 4x MSAA + directional sun shadows + TRU's
// translated shaders, plus ray-traced sun shadows where the Vulkan device supports ray queries (rt "auto");
// FXAA and HDR stay off because the HDR tonemap compresses the original shaders' LDR output.
// "original" = purist, as close to tru.exe as evidence allows (no MSAA, no shadow map, no post, no RT).
struct GraphicsConfig {
    std::string preset = "enhanced";       // "enhanced" | "original"
    int msaa = 0;                           // 0 = preset default, else 1, 2, 4 or 8 samples
    std::optional<bool> shadows, fxaa, hdr; // unset = preset default
    std::string rt = "auto";                // "auto" (enhanced -> shadows, original -> off) | "off" | "shadows" | "full"
                                            // (Vulkan ray queries; explicit shadows/full need the enhanced preset)
    std::string rtQuality = "medium";       // "low" | "medium" | "high": 1, 2, 4 shadow rays per pixel
    std::string rtProfile = "quality";      // RT budget tier: "quality" (4K/60) | "balanced" (4K/120) | "high_refresh" (4K/240)
    std::optional<bool> rtLights;           // RT shadows of the point / spot shadow lights (flashlight, fixtures); unset = on with rt "full"
    std::optional<bool> rtReflections;      // ray-traced water reflections (replace SSR); unset = on with rt "full"
    std::optional<bool> rtGi;               // RT one-bounce sun GI; unset = on with rt "full"
    // Ambient occlusion (docs/RENDERING.md "Ambient occlusion"): "auto" (enhanced -> cortao, original -> off) | "off" |
    // "cortao" (screen-space, both renderers) | "rt" (ray traced, Vulkan RT; CORTAO without RT).
    std::string ao = "auto";
    std::string aoQuality = "medium";       // CORTAO sample count: "low" 8 | "medium" 12 | "high" 16 | "ultra" 32
    std::optional<bool> originalShaders;    // TRU's translated shaders (docs/formats/SHADERS.md); unset = preset default (on)
    std::string water = "auto";             // "auto" (enhanced -> enhanced, original -> original) | "original" | "enhanced"
    // Enhanced water / atmosphere / weather (docs/RENDERING.md); "auto" = on for the enhanced preset, off for original.
    std::string waterDetail = "auto";       // "auto" | "standard" | "high" (swell, flow, glitter, sun-occluded glint,
                                            // thickness-tested reflections, lamp reflections, geometry swell)
    // Enhanced water's colour (docs/RENDERING.md "Water colour"): "auto" (each chapter its own type) | "original" (the
    // unit's own water colours) | one of NeuralSpecOcean's palettes "emerald" | "coral_lagoon" | "pelagic_cobalt" |
    // "mineral_jade" | "subpolar_slate" | "clear" (a pool). kWaterColors order = GraphicsSettings::waterColor.
    std::string waterColor = "auto";
    std::string ocean = "fft";              // Enhanced water open seas: "fft" (FFT ocean, render/Ocean.hpp) | "procedural"
                                            // (afl_ext's waves)
    std::string atmosphere = "auto";        // "auto" (enhanced -> medium) | "off" | "low" (height fog) | "medium"
                                            // (+ sun shafts, 24 taps) | "high" (48 taps)
    std::optional<bool> lightShafts;        // sun shafts of medium / high; unset = on
    std::optional<bool> cineDof;            // cutscene depth of field (cameras' focus; retail draws none); unset = off
    std::string weather = "auto";           // "auto" (enhanced -> the unit's own rain / snow) | "off" | "rain" | "snow"
    std::optional<bool> snowAccumulation;   // Enhanced weather: snow builds up on surfaces and on Lara; unset = on
    float brightness = 1.0f;                // 0.5..2.0, post-pass gamma (out = in^(1/brightness)); 1 = neutral
    // Global tone mapping in the post pass (docs/RENDERING.md "Tone mapping"): "original" = the scene as drawn (with hdr:
    // the ACES fit) | "agx" = Oklab gamut compression + hue-constant highlight desaturation + AgX-style display curve.
    std::string tonemap = "original";
    // AMD FSR (Vulkan only, docs/RENDERING.md "FSR"): temporal upscaling from a lower render resolution (MSAA / FXAA off),
    // optionally with frame generation (one generated frame between real ones).
    std::string upscaler = "off";           // "off" | "fsr" (FSR 3.1) | "fsr4" (FSR 4.1 INT8; FSR 3.1 where unsupported)
    std::string fsrQuality = "quality";     // "native" (AA only) | "quality" (1.5x) | "balanced" (1.7x) | "performance" (2x)
                                            // | "ultra_performance" (3x)
    float sharpness = 0.5f;                 // FSR sharpening 0..1, 0 = off
    bool frameGeneration = false;           // needs upscaler "fsr" or "fsr4"
    bool effects = true;                    // the original particle effects (src/fx: particles, ribbons, lightning,
                                            // glows, effect lights, screen filters); false = none (sounds stay)
    bool bloom = true;                      // the soft glow around bright areas: the screen filters' and Enhanced under water's
    bool antiLag = false;                   // AMD Anti-Lag (VK_AMD_anti_lag, Vulkan only; docs/RENDERING.md "Anti-Lag")
    // Time of day in the outdoor units (render/TimeOfDay.hpp; docs/RENDERING.md "Time of day"): "default" (the game's
    // own lighting) | "day" | "night" | "cycle" (a running day-night cycle of dayLength real minutes per 24 hours).
    // Indoor units (Croft Manor, caves, tombs, ship interiors) always keep their own lighting.
    std::string timeOfDay = "default";
    float dayLength = 24.0f;                // real minutes per in-game day with "cycle", 1..240
    // Strand hair for Lara (Vulkan; docs/RENDERING.md "Strand hair", docs/hair/ENGINE_ARCHITECTURE.md §2.8): "original"
    // = the game's hair cards, no hair work; the others pick a preset whose fields the overrides below replace.
    std::string hair = "original";          // kHairQualities
    int hairSimRate = 0;                    // 0 = preset, else 60 | 120 | 240 Hz
    int hairIterations = 0;                 // 0 = preset, else 1..20 local-shape iterations
    float hairThickness = 1.0f;             // 0.25..4.0 strand width scale
    std::string hairCollision = "auto";     // "auto" | "capsules" | "sdf"
    std::string hairTransparency = "auto";  // "auto" | "opaque" | "blended"
    std::string hairShadows = "auto";       // "auto" | "off" | "map" | "deep"
    std::optional<bool> hairWind;           // unset = on
    std::optional<bool> hairWetness;        // unset = on
    std::optional<bool> hairRt;             // unset = preset; needs rt on (silently off without it)
    float hairBudgetMs = 0;                 // 0 = preset, else 0.1..5.0 (adaptive's GPU time target)
    std::string hairStyle = "ponytail";     // kHairStyles: Lara's Underworld ponytail or a classic braid (cosmetic only)
    // Camera culling (docs/RENDERING.md "Culling"): "off" | "basic" (view frustum, cullDistance, cullPixels) | "full" (basic
    // + occlusion, triangle clusters and triangles, where the renderer has them).
    std::string culling = "basic";          // kCullings
    float cullDistance = 0;                 // meshes farther than this many world units are not drawn; 0 = no limit
    std::optional<float> cullPixels;        // meshes smaller than this many pixels are not drawn, 0 = no limit; unset =
                                            // preset default (enhanced 1, original 0: its picture stays the game's)
};
struct GraphicsSettings {
    int msaa = 1;
    bool shadows = false, fxaa = false, hdr = false;
    int rt = 0;     // 0 off, 1 shadows, 2 full (= render::RayTracing)
    int rtRays = 2;
    bool originalShaders = true; // TRU's translated shaders (docs/formats/SHADERS.md)
    int water = 0;      // render::WaterQuality: 0 original (TRU's own water shaders), 1 enhanced (ours)
    float brightness = 1.0f;
    bool waterDetail = false;
    int atmosphere = 0; // render::Atmosphere: 0 off .. 3 high
    bool lightShafts = true;
    int weather = 0;    // 0 off, 1 the unit's weather (game::unitWeather), 2 rain, 3 snow
    bool fsr = false;   // either FSR upscaler; fsr4 below picks which
    int fsrQuality = 1; // 0 native .. 4 ultra performance (= render::FrameOptions::fsrQuality)
    float sharpness = 0.5f;
    bool frameGeneration = false;
    bool effects = true;
    bool rtLights = false; // RT shadows of local shadow lights (= render::FrameOptions::rtLights); last: tests brace-init the rest
    bool rtReflections = false; // ray-traced water reflections (render::FrameOptions::rtReflections); needs rt > 0
    // Last, so positional initialisers of the fields above keep working.
    bool rtGi = false; // RT sun bounce (rt on; unset = rt full)
    bool antiLag = false; // AMD Anti-Lag (render::FrameOptions::antiLag); last, like the fields above
    bool cineDof = false; // cutscene depth of field (app::CineView::depthOfField); last, like the fields above
    bool pssm = false;    // tru.exe's sun shadows (render::FrameOptions::pssm): the original preset's `shadows`; last, as above
    int waterColor = 0;   // kWaterColors index (0 auto, 1 original, 2.. presets = render::WaterColor(index - 1)); last, as above
    int tonemap = 0;      // render::Tonemap: 0 original, 1 agx (render::FrameOptions::tonemap); last, as above
    bool oceanFft = true; // the FFT ocean on Enhanced open seas (render::FrameOptions::oceanFft); last, as above
    int ao = 0;           // render::AmbientOcclusion: 0 off, 1 cortao, 2 rt (render::FrameOptions::ao); last, as above
    int aoSamples = 12;   // CORTAO sample count 8 / 12 / 16 / 32 (render::FrameOptions::aoSamples); last, as above
    int timeOfDay = 0;    // render::TimeOfDay: 0 default, 1 day, 2 night, 3 cycle; last, as above
    float dayLength = 24; // real minutes per cycle day (render::TimeOfDay::Cycle); last, as above
    bool snowAccumulation = true; // Enhanced snow builds up (render::FrameOptions::snow, fx::SnowCoat); last, as above
    int rtProfile = 0;    // render::RtProfile: 0 quality, 1 balanced, 2 high refresh (render::FrameOptions::rtProfile); last, as above
    // Strand hair (hair::Frame via app::applyGraphicsSettings); last, as above. Preset fields resolved, overrides applied.
    int hair = 0;               // hair::Quality: 0 original 1 low 2 medium 3 high 4 ultra 5 cinematic 6 adaptive
    int hairSimRate = 120;      // Hz
    int hairIterations = 2;
    float hairThickness = 1;
    int hairCollision = 0;      // 0 capsules, 1 sdf
    int hairTransparency = 0;   // 0 opaque, 1 blended
    int hairShadows = 1;        // 0 off, 1 map, 2 deep
    bool hairWind = true, hairWetness = true, hairRt = false;
    float hairBudgetMs = 0.8f;
    int hairStyle = 0;          // 0 ponytail 1 braid (kHairStyles; docs/hair/BRAID.md); last, as above
    bool fsr4 = false;          // with fsr: the FSR 4.1 INT8 upscaler (render::Upscaler::Fsr4); last, as above
    bool bloom = true;          // render::FrameOptions::bloom; last, as above
    int culling = 1;            // kCullings index (render::cullingLevel); last, as above
    float cullDistance = 0, cullPixels = 0; // render::Culling::maxDistance / minPixels; last, as above
    bool operator==(const GraphicsSettings&) const = default;
};
// Throws std::runtime_error on an unknown preset, msaa, rt, rtQuality, rtProfile, ao, aoQuality, upscaler, fsrQuality, tonemap or
// timeOfDay value, explicit rt without the enhanced preset, frame generation without FSR, brightness outside [0.5, 2.0],
// sharpness outside [0, 1] or dayLength outside [1, 240], on an unknown hair value or an out-of-range hair number, and on
// an unknown culling value or a culling limit outside [0, 1e6].
GraphicsSettings resolve(const GraphicsConfig& g);
// Play camera vertical field of view (degrees) when the player has not chosen one: the original preset uses tru.exe's
// 45 [O] (camera DTP 0x14 +0x64), enhanced 60. Cutscene cameras carry their own FOV.
inline float defaultFov(std::string_view preset) { return preset == "original" ? 45.0f : 60.0f; }
// Command-line graphics flags shared by the apps: --preset, --msaa, --shadows/--fxaa/--hdr on|off, --shaders original|generic,
// --rt, --rt-quality, --rt-profile quality|balanced|high_refresh, --rt-lights / --rt-reflections / --rt-gi on|off, --ao off|cortao|rt, --ao-quality low|medium|high|ultra,
// --water original|enhanced, --water-detail, --water-color, --ocean fft|procedural,
// --atmosphere, --shafts on|off, --weather, --brightness, --upscaler off|fsr|fsr4, --fsr-quality, --sharpness, --frame-generation on|off, --fx on|off,
// --bloom on|off, --anti-lag on|off, --tonemap original|agx, --time-of-day default|day|night|cycle, --day-length MINUTES, --hair QUALITY,
// --hair-sim-rate N, --hair-iterations N, --hair-thickness X, --hair-collision / --hair-transparency / --hair-shadows V,
// --hair-wind / --hair-wetness / --hair-rt on|off, --hair-budget MS, --hair-style ponytail|braid,
// --culling off|basic|full, --cull-distance UNITS, --cull-pixels PIXELS. false = not a
// graphics flag. Throws std::runtime_error on a bad value (on/off flags
// only; the rest via resolve()).
bool applyGraphicsFlag(GraphicsConfig& g, std::string_view flag, std::string_view value);
// Control bindings: action -> inputs, any of which triggers it. Input names (case-insensitive): SDL scancode
// names ("W", "Space", "Left Shift", "F5"), "Mouse Left" / "Mouse Right" / "Mouse Middle", or "Pad <button>"
// with SDL gamepad button names ("Pad a", "Pad dpright", "Pad leftshoulder", "Pad leftstick", "Pad paddle1" .. "Pad
// paddle4" for Steam Deck / Elite back buttons, "Pad misc1") plus "Pad lefttrigger" / "Pad righttrigger" (pressed past
// half). Pad buttons are positional (SDL's a/b/x/y = south/east/west/north on every layout). The sticks: moveStick /
// lookStick ("left" | "right" | "none"; the same stick may do both). The menu_* actions navigate the menus.
// Names are checked by ou::platform::parseInput (SDL); this layer only stores them.
struct InputConfig {
    std::map<std::string, std::vector<std::string>> bindings; // every bindableActions() entry
    float mouseSensitivity = 1.0f; // multiplier, 0.1..10
    bool invertY = false;          // mouse and look stick
    std::string moveStick = "left", lookStick = "right";
    bool invertX = false;          // mouse and look stick
    bool vibration = true;         // pad rumble (GAMEPAD CONFIGURATION > VIBRATION; tru.exe registry "Vibration", on)
    InputConfig();                 // default bindings
    bool operator==(const InputConfig&) const = default;
};
// Bindable actions in display order: forward, back, left, right, walk, sprint, jump, drop, interact, draw, fire,
// aim, switch, weapon, heal, grapple, save, load, hint, answer, pda, light, grenade, recenter, camera, pause, then the menu
// navigation menu_up, menu_down, menu_left, menu_right, menu_accept, menu_back, menu_delete, menu_alt (ui::Nav order),
// and last manual_aim.
const std::vector<std::string>& bindableActions();
// The stick names moveStick / lookStick accept.
inline bool validStick(const std::string& s) { return s == "left" || s == "right" || s == "none"; }

// In-game menu settings (ou-game GAME OPTIONS / AUDIO/VISUAL / VOLUME SETTINGS write them back to the config they were
// started with). Y inversion is InputConfig::invertY, brightness GraphicsConfig::brightness.
struct GameConfig {
    int sfxVolume = 8, musicVolume = 8, cinematicVolume = 8; // 0..10
    bool subtitles = true, reticles = true, helperButtons = true, trainingText = true;
    // Text, voice and subtitle language: a locale::languageCode of locale::kInstallLanguages (ou-game rejects others).
    std::string language = "en";
    // PLAYER TAILORING levels a game starts with (0 lenient .. 2 hard; 1 = the original's defaults): enemy health,
    // ammunition capacity, damage to Lara, time for saving grabs. ou-game's menus write the player's choice back.
    std::array<int, 4> tailoring{1, 1, 1, 1};
    // Who decides Lara's traversal: "legacy" (the hand-written controller, Player::tick) or "chart" (her lara.drm state
    // chart, docs/re/PLAYER_CHART.md "Drive mode"); read when the game starts (ou-game --traversal overrides it).
    std::string traversal = "legacy";
    // The on-foot camera a wall holds nearer than 300 and not behind Lara: "assisted" turns it back behind her by itself
    // once both sticks rest (ours, World::setCameraAssist); "original" leaves it there until she moves, as tru.exe does.
    // ou-game --camera-rule overrides it; its scripted runs (--input-script, --replay-input, --autopilot, --self-test)
    // use "original" unless told.
    std::string camera = "assisted";
    bool operator==(const GameConfig&) const = default;
};

struct Config {
    std::string gameDir;
    std::string drm;                // start level, e.g. "pc-w\\lara.drm"; empty = placeholder scene
    std::string renderer = "auto"; // "auto" (Vulkan, else OpenGL) | "opengl" | "vulkan"
    int width = 1280, height = 720;
    bool fullscreen = false;
    // Play camera vertical FOV in degrees; unset = defaultFov(graphics.preset). Written only when set. A saved 60 loads
    // as unset: configs before the preset default always wrote the old default 60.
    std::optional<float> fov;
    bool vsync = true;
    bool updatesEnabled = true;
    std::string updateChannel = "stable";
    // Signed manifest of the newest GitHub release (manifest.json.sig next to it); empty = no update source.
    std::string updateManifestUrl = "https://github.com/sergen213/openunderworld/releases/latest/download/manifest.json";
    GraphicsConfig graphics;
    InputConfig controls;
    GameConfig game;
    // Launcher "Launch options" (launcher.game_args): extra ou-game arguments, split like a shell command line
    // (quotes group words) and appended after --config when the launcher starts the game.
    std::string gameArgs;
};

fs::path configHome(); // $XDG_CONFIG_HOME or ~/.config
fs::path dataHome();   // $XDG_DATA_HOME or ~/.local/share
fs::path stateHome();  // $XDG_STATE_HOME or ~/.local/state
fs::path defaultConfigPath(); // configHome()/openunderworld/config.json

// Missing file -> defaults. Throws std::runtime_error on unreadable/malformed JSON or bad values.
Config load(const fs::path& path);
// Atomic (write temp + rename); creates parent directories. Writes every field and drops keys Config does not know:
// tools that update an existing file use saveChanges.
void save(const fs::path& path, const Config& c);
// Writes only what `edited` changed relative to `base` (the caller's last view of the file) into the file as it is on
// disk now; every other key, including ones no Config field knows and edits made by hand or by another program since,
// is kept. Returns the resulting file's settings. Throws std::runtime_error, writing nothing, when the file on disk is
// unreadable or malformed or when the result would not load.
Config saveChanges(const fs::path& path, const Config& base, const Config& edited);

} // namespace ou::config
